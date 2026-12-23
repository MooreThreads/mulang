#include "mulang_vm/autodiff.hpp"
#include "mulang_tensor/backend.h"
#include "mulang_vm/vm.hpp"
#include <algorithm>
#include <cstdlib>
#include <limits>

namespace mulang_vm {
namespace {
void require(bool condition, const char *message) {
  if (!condition)
    throw VmError(message);
}
TensorObj &tensor(ObjPtr value) {
  check_read(value);
  require(value && value->kind == ObjectKind::Tensor,
          "autodiff expects a Tensor");
  return *static_cast<TensorObj *>(value);
}
TensorStorageObj &storage(ObjPtr value) {
  return *static_cast<TensorStorageObj *>(tensor(value).storage.load());
}
AdGraphObj &graph(ObjPtr value) {
  require(value && value->kind == ObjectKind::AdGraph,
          "invalid autodiff graph");
  return *static_cast<AdGraphObj *>(value);
}
AdValueObj &val(ObjPtr value) { return *static_cast<AdValueObj *>(value); }
AdNodeObj &node(ObjPtr value) { return *static_cast<AdNodeObj *>(value); }
AdContext &context(Heap &heap) {
  auto *ctx = heap.autodiff();
  require(ctx, "autodiff requires a task context");
  return *ctx;
}
void floating(ObjPtr value) {
  const auto dtype = storage(value).dtype;
  require(dtype == TensorDType::F32 || dtype == TensorDType::F64,
          "autodiff requires F32 or F64");
}
ObjPtr find(ObjPtr tape, uint64_t id) {
  for (ObjPtr item = graph(tape).refs[AdGraphObj::Values]; item;
       item = val(item).refs[AdValueObj::Next])
    if (val(item).id == id)
      return item;
  return nullptr;
}
bool contains_storage(ObjPtr tape, uint64_t id) {
  for (ObjPtr item = graph(tape).refs[AdGraphObj::Values]; item;
       item = val(item).refs[AdValueObj::Next])
    if (val(item).storage_id == id)
      return true;
  return false;
}
ObjPtr input_value(Heap &heap, ObjPtr tape, ObjPtr input, bool aliases = true) {
  const auto id = heap.identity(input);
  auto *found = find(tape, id);
  if (!found && aliases &&
      contains_storage(tape, heap.identity(tensor(input).storage)))
    throw VmError("autodiff view created outside recording; create the view "
                  "inside record or use stop_gradient");
  return found;
}
size_t limit(const char *name, size_t fallback) {
  const auto *text = std::getenv(name);
  if (!text || !*text)
    return fallback;
  char *end = nullptr;
  const auto value = std::strtoull(text, &end, 10);
  require(end != text && !*end && value > 0 && value <= SIZE_MAX,
          "invalid autodiff graph limit");
  return value;
}
void charge(ObjPtr tape, size_t bytes, bool is_node) {
  auto &g = graph(tape);
  const auto max_bytes = limit("MULANG_AD_MAX_BYTES", 32 * 1024 * 1024),
             max_nodes = limit("MULANG_AD_MAX_NODES", 100000);
  require(bytes <= max_bytes && g.bytes <= max_bytes - bytes,
          "autodiff graph metadata budget exceeded");
  require(!is_node || g.nodes < max_nodes,
          "autodiff graph node limit exceeded");
  g.bytes += bytes;
  if (is_node)
    ++g.nodes;
}
void put(Heap &heap, ObjPtr owner, HeapRef &slot, ObjPtr value) {
  heap.store(owner, slot, value);
}
void release(Heap &heap, ObjPtr tape, AdState state) {
  auto &g = graph(tape);
  g.state = state;
  g.lease->live = false;
  for (auto &ref : g.refs)
    put(heap, tape, ref, nullptr);
}
ObjPtr add_value(Heap &heap, ObjPtr tape, ObjPtr input, bool active,
                 bool watched) {
  Handle g(heap, tape), value(heap, input);
  const auto id = heap.identity(value.get()),
             sid = heap.identity(tensor(value.get()).storage),
             version = storage(value.get()).version;
  charge(g.get(), sizeof(AdValueObj) + 128,
         false); // includes weak membership index overhead
  context(heap).remember(sid, graph(g.get()).lease);
  Handle item(heap, heap.make_ad_value(value.get(),
                                       graph(g.get()).refs[AdGraphObj::Values],
                                       id, sid, version, active, watched));
  put(heap, g.get(), graph(g.get()).refs[AdGraphObj::Values], item.get());
  return item.get();
}
bool rule(uint32_t op) {
  switch (op) {
  case MLG_TENSOR_ADD:
  case MLG_TENSOR_MATMUL:
  case MLG_TENSOR_ADD_BIAS:
  case MLG_TENSOR_SIGMOID:
  case MLG_TENSOR_SOFTMAX:
  case MLG_TENSOR_SUM_ROWS:
  case MLG_TENSOR_SUM:
  case MLG_TENSOR_MEAN:
  case MLG_TENSOR_CROSS_ENTROPY_TENSOR:
  case MLG_TENSOR_TRANSPOSE:
  case MLG_TENSOR_RESHAPE:
  case MLG_TENSOR_ASSERT_SHAPE:
  case MLG_TENSOR_COPY:
  case MLG_TENSOR_SLICE_ROWS:
  case MLG_TENSOR_GATHER_ROWS:
    return true;
  default:
    return false;
  }
}
bool writes(uint32_t op) {
  return op == MLG_TENSOR_SET || op == MLG_TENSOR_SET_ROW ||
         op == MLG_TENSOR_SGD_STEP || op == MLG_TENSOR_FILL_UNIFORM ||
         op == MLG_TENSOR_FILL_NORMAL || op == MLG_TENSOR_FILL_XAVIER_UNIFORM;
}
// Executes a numerical kernel without recording another graph. The C ABI owns
// its result until it is copied into GC-accounted Tensor storage.
ObjPtr kernel(Heap &heap, uint32_t op, std::vector<ObjPtr> inputs,
              const std::vector<int64_t> &indices = {}, int64_t primal = 0,
              int64_t edge = 0) {
  ScopedRoots roots(heap, inputs);
  NativeScope native(heap);
  MLGTensorRequest request{};
  request.struct_size = sizeof(request);
  request.operation = op;
  request.input_count = inputs.size();
  for (size_t i = 0; i < inputs.size(); ++i)
    request.inputs[i] = tensor_borrow(inputs[i]);
  request.indices = indices.data();
  request.index_count = indices.size();
  request.integers[0] = primal;
  request.integers[1] = edge;
  const auto *api = mulang_tensor_backend_v1();
  MLGTensorResult *raw = nullptr;
  MLGTensorError error{};
  if (api->execute(&request, &raw, &error) != MLG_TENSOR_OK)
    throw VmError(error.message);
  std::unique_ptr<MLGTensorResult, void (*)(MLGTensorResult *)> result(
      raw, api->release);
  native.finish();
  const auto &view = api->result_info(raw)->tensor;
  const auto dtype = static_cast<TensorDType>(view.dtype);
  Handle tag(heap, storage(inputs[0]).dtype_value);
  Handle buffer(
      heap, heap.make_tensor_storage(dtype, tag.get(), view.storage_elements));
  const auto bytes = view.storage_elements * dtype_info(dtype).bytes;
  if (bytes)
    std::memcpy(static_cast<TensorStorageObj *>(buffer.get())->data(),
                view.data, bytes);
  std::vector<int64_t> dims, steps;
  if (view.rank) {
    dims.assign(view.dims, view.dims + view.rank);
    steps.assign(view.strides, view.strides + view.rank);
  }
  return heap.make_tensor_view(buffer.get(), std::move(dims), std::move(steps));
}
ObjPtr filled(Heap &heap, ObjPtr input, bool one) {
  Handle value(heap, input);
  const auto dims = tensor(value.get()).dims;
  return tensor_construct(heap, storage(value.get()).dtype_value, dims, nullptr,
                          one ? 1 : 0);
}
ObjPtr recording(Heap &heap, ObjPtr pass) {
  require(pass && pass->kind == ObjectKind::Record,
          "autodiff expects a Recording");
  auto &record = *static_cast<RecordObj *>(pass);
  require(record.fields.size() == 2 &&
              static_cast<TypeObj *>(record.type_obj)->type_name ==
                  "__mod_std__autodiff__Recording",
          "autodiff expects a Recording");
  const auto tape = record.fields[0].load();
  auto &g = graph(tape);
  require(g.owner == context(heap).owner,
          "autodiff graph belongs to another task");
  if (g.state != AdState::Closed && g.state != AdState::Failed) {
    require(
        g.refs[AdGraphObj::Target] &&
            val(g.refs[AdGraphObj::Target]).refs[AdValueObj::Tensor].load() ==
                record.fields[1].load(),
        "Recording target does not match its graph");
  }
  return tape;
}
void watch(Heap &heap, ObjPtr scope, ObjPtr input) {
  require(scope && scope->kind == ObjectKind::AdScope,
          "autodiff expects a Tape capability");
  auto tape = static_cast<AdScopeObj *>(scope)->value.load();
  require(tape && context(heap).active == tape &&
              graph(tape).state == AdState::Recording,
          "Tape.watch is only valid inside its recording callback");
  floating(input);
  if (auto *existing = find(tape, heap.identity(input))) {
    require(val(existing).watched, "watch must precede recorded operations");
    return;
  }
  require(graph(tape).nodes == 0, "watch must precede recorded operations");
  const auto &t = tensor(input);
  require(t.offset == 0 && tensor_elements(t.dims) == storage(input).elements &&
              t.strides == tensor_strides(t.dims),
          "watch requires a full contiguous Tensor");
  require(!contains_storage(tape, heap.identity(t.storage)),
          "watch parameters must not share storage");
  add_value(heap, tape, input, true, true);
}
void backward(Heap &heap, ObjPtr tape, ObjPtr seed) {
  Handle g(heap, tape), supplied(heap, seed);
  require(!context(heap).active, "backward cannot run inside record");
  require(graph(g.get()).state == AdState::Ready,
          "backward requires a ready Recording and is allowed only once");
  try {
    Handle target(heap, graph(g.get()).refs[AdGraphObj::Target]);
    Handle output(heap, val(target.get()).refs[AdValueObj::Tensor]);
    if (supplied.get()) {
      floating(supplied.get());
      require(storage(output.get()).dtype == storage(supplied.get()).dtype &&
                  tensor(output.get()).dims == tensor(supplied.get()).dims,
              "backward seed dtype or shape mismatch");
    } else
      require(
          tensor(output.get()).dims.empty(),
          "backward requires a scalar Tensor; use backward_with for a seed");
    graph(g.get()).state = AdState::Backward;
    // Mark only nodes reaching this target, including their saved constants.
    val(target.get()).needed = true;
    for (ObjPtr it = graph(g.get()).refs[AdGraphObj::Nodes]; it;
         it = node(it).refs[AdNodeObj::Next]) {
      auto &n = node(it);
      if (!val(n.refs[AdNodeObj::Output]).needed)
        continue;
      for (unsigned slot : {AdNodeObj::Left, AdNodeObj::Right})
        if (n.refs[slot])
          val(n.refs[slot]).needed = true;
    }
    for (ObjPtr it = graph(g.get()).refs[AdGraphObj::Values]; it;
         it = val(it).refs[AdValueObj::Next]) {
      auto &v = val(it);
      if (!v.needed && !v.watched)
        continue;
      require(storage(v.refs[AdValueObj::Tensor]).version == v.version,
              "autodiff saved Tensor was modified in place after forward");
    }
    Handle initial(heap, supplied.get()
                             ? kernel(heap, MLG_TENSOR_COPY, {supplied.get()})
                             : filled(heap, output.get(), true));
    put(heap, target.get(), val(target.get()).refs[AdValueObj::Gradient],
        initial.get());
    Handle current(heap, graph(g.get()).refs[AdGraphObj::Nodes]);
    while (current.get()) {
      Handle out(heap, node(current.get()).refs[AdNodeObj::Output]);
      if (val(out.get()).refs[AdValueObj::Gradient]) {
        const auto op = node(current.get()).operation;
        const auto indices = node(current.get()).indices;
        for (unsigned edge = 0; edge < 2; ++edge) {
          Handle operand(
              heap, node(current.get())
                        .refs[edge == 0 ? AdNodeObj::Left : AdNodeObj::Right]);
          if (!operand.get() || !val(operand.get()).active)
            continue;
          Handle other(
              heap, node(current.get())
                        .refs[edge == 0 ? AdNodeObj::Right : AdNodeObj::Left]);
          if (op == MLG_TENSOR_SIGMOID || op == MLG_TENSOR_SOFTMAX)
            other.set(out.get());
          if (!other.get())
            other.set(operand.get());
          Handle contribution(
              heap, kernel(heap, MLG_TENSOR_VJP,
                           {val(operand.get()).refs[AdValueObj::Tensor],
                            val(other.get()).refs[AdValueObj::Tensor],
                            val(out.get()).refs[AdValueObj::Gradient]},
                           indices, op, edge));
          if (val(operand.get()).refs[AdValueObj::Gradient])
            contribution.set(
                kernel(heap, MLG_TENSOR_ADD,
                       {val(operand.get()).refs[AdValueObj::Gradient],
                        contribution.get()}));
          put(heap, operand.get(),
              val(operand.get()).refs[AdValueObj::Gradient],
              contribution.get());
        }
      }
      current.set(node(current.get()).refs[AdNodeObj::Next]);
      if (context(heap).poll)
        context(heap).poll();
      else
        heap.poll();
    }
    // Keep only watched values and final gradients. Ordinary output tensors do
    // not keep any reverse edges or saved activations alive.
    Handle kept(heap, nullptr),
        item(heap, graph(g.get()).refs[AdGraphObj::Values]);
    while (item.get()) {
      Handle next(heap, val(item.get()).refs[AdValueObj::Next]);
      if (val(item.get()).watched) {
        put(heap, item.get(), val(item.get()).refs[AdValueObj::Next],
            kept.get());
        kept.set(item.get());
      }
      item.set(next.get());
    }
    put(heap, g.get(), graph(g.get()).refs[AdGraphObj::Values], kept.get());
    put(heap, g.get(), graph(g.get()).refs[AdGraphObj::Nodes], nullptr);
    // Target is retained for Recording validation, but never keeps a node list.
    if (!val(target.get()).watched) {
      put(heap, target.get(), val(target.get()).refs[AdValueObj::Next],
          nullptr);
      put(heap, target.get(), val(target.get()).refs[AdValueObj::Gradient],
          nullptr);
    }
    graph(g.get()).state = AdState::Done;
    graph(g.get()).lease->live = false;
  } catch (...) {
    release(heap, g.get(), AdState::Failed);
    throw;
  }
}
} // namespace

AdContext::AdContext(Heap &value, uint64_t id,
                     std::function<ObjPtr(TensorDType)> tag,
                     std::function<void()> check)
    : heap(value), owner(id), dtype_tag(std::move(tag)), poll(std::move(check)),
      previous_(heap.bind_autodiff(this)), roots_(heap, &active, 1) {}
AdContext::~AdContext() {
  try {
    if (active)
      release(heap, active, AdState::Failed);
  } catch (...) {
  }
  active = nullptr;
  heap.bind_autodiff(previous_);
}
void AdContext::remember(uint64_t storage,
                         const std::shared_ptr<AdLease> &lease) {
  auto range = members_.equal_range(storage);
  for (auto it = range.first; it != range.second; ++it)
    if (it->second.lock() == lease)
      return;
  require(members_.size() < 1000000,
          "autodiff graph membership budget exceeded");
  members_.emplace(storage, lease);
}
void AdContext::prune() {
  for (auto it = members_.begin(); it != members_.end();) {
    auto lease = it->second.lock();
    if (!lease || !lease->live)
      it = members_.erase(it);
    else
      ++it;
  }
}
bool AdContext::member(uint64_t storage) const {
  const auto range = members_.equal_range(storage);
  for (auto it = range.first; it != range.second; ++it) {
    auto lease = it->second.lock();
    if (lease && lease->live)
      return true;
  }
  return false;
}
ObjPtr ad_dtype_tag(Heap &heap, TensorDType dtype, ObjPtr fallback) {
  if (fallback && tensor_dtype(fallback) == dtype)
    return fallback;
  return heap.make_string(dtype_info(dtype).name);
}
ObjPtr ad_begin(Heap &heap) {
  auto &ctx = context(heap);
  require(!ctx.active, "nested autodiff recordings are unsupported");
  ctx.prune();
  ctx.active = heap.make_ad_graph(ctx.owner);
  return heap.make_ad_scope(ctx.active);
}
ObjPtr ad_finish(Heap &heap, ObjPtr scope, ObjPtr output) {
  Handle capability(heap, scope), target(heap, output);
  require(scope && scope->kind == ObjectKind::AdScope, "invalid Tape scope");
  Handle g(heap, static_cast<AdScopeObj *>(capability.get())->value);
  require(g.get() && context(heap).active == g.get(),
          "recording scope is no longer active");
  floating(target.get());
  const auto value = input_value(heap, g.get(), target.get());
  require(value && val(value).active,
          "recording output is not connected to a watched Tensor");
  put(heap, g.get(), graph(g.get()).refs[AdGraphObj::Target], value);
  graph(g.get()).state = AdState::Ready;
  context(heap).active = nullptr;
  put(heap, capability.get(),
      static_cast<AdScopeObj *>(capability.get())->value, nullptr);
  return g.get();
}
ObjPtr ad_dispatch(Heap &heap, unsigned operation, ObjPtr first,
                   ObjPtr second) {
  Handle a(heap, first), b(heap, second);
  if (operation == 1) {
    watch(heap, a.get(), b.get());
    return heap.make_unit();
  }
  if (operation == 7) {
    floating(a.get());
    const auto dims = tensor(a.get()).dims, steps = tensor(a.get()).strides;
    const auto offset = tensor(a.get()).offset;
    Handle result(heap, heap.make_tensor_view(tensor(a.get()).storage, dims,
                                              steps, offset));
    if (context(heap).active)
      add_value(heap, context(heap).active, result.get(), false, false);
    return result.get();
  }
  require(!context(heap).active,
          "Recording operations cannot run inside record");
  Handle g(heap, recording(heap, a.get()));
  if (operation == 2 || operation == 3) {
    backward(heap, g.get(), operation == 3 ? b.get() : nullptr);
    return heap.make_unit();
  }
  if (operation == 6) {
    if (graph(g.get()).state != AdState::Closed)
      release(heap, g.get(), AdState::Closed);
    return heap.make_unit();
  }
  require(operation == 4 || operation == 5, "unknown autodiff operation");
  require(graph(g.get()).state == AdState::Done,
          "grad requires successful backward on an open Recording");
  const auto value = find(g.get(), heap.identity(b.get()));
  require(value && val(value).watched,
          "grad expects a Tensor watched by this Recording");
  if (operation == 5)
    return heap.make_bool(val(value).refs[AdValueObj::Gradient].load() !=
                          nullptr);
  Handle watched(heap, value);
  const auto gradient = val(watched.get()).refs[AdValueObj::Gradient].load();
  return gradient
             ? kernel(heap, MLG_TENSOR_COPY, {gradient})
             : filled(heap, val(watched.get()).refs[AdValueObj::Tensor], false);
}
void ad_before(Heap &heap, uint32_t operation,
               const std::vector<ObjPtr> &inputs) {
  auto *ctx = heap.autodiff();
  if (!ctx || !ctx->active)
    return;
  bool active = false;
  for (auto input : inputs) {
    if (!input || input->kind != ObjectKind::Tensor)
      continue;
    if (writes(operation) &&
        contains_storage(ctx->active, heap.identity(tensor(input).storage)))
      throw VmError(
          "in-place modification of autodiff saved storage during recording");
    const auto value = input_value(heap, ctx->active, input);
    if (value && val(value).active)
      active = true;
  }
  if (active && !rule(operation))
    throw VmError("Tensor operation has no autodiff rule; use stop_gradient to "
                  "read or detach it");
}
void ad_after(Heap &heap, uint32_t operation, const std::vector<ObjPtr> &inputs,
              ObjPtr output, const std::vector<int64_t> &indices) {
  auto *ctx = heap.autodiff();
  if (!ctx || !ctx->active || !output || output->kind != ObjectKind::Tensor ||
      !rule(operation))
    return;
  std::vector<ObjPtr> values(inputs);
  values.push_back(output);
  ScopedRoots roots(heap, values);
  Handle g(heap, ctx->active);
  bool active = false;
  for (size_t i = 0; i < inputs.size(); ++i) {
    const auto item = input_value(heap, g.get(), values[i]);
    if (item && val(item).active)
      active = true;
  }
  if (!active)
    return;
  require(inputs.size() <= 2, "autodiff operation has too many inputs");
  std::vector<ObjPtr> edges(4, nullptr);
  ScopedRoots edge_roots(heap, edges);
  for (size_t i = 0; i < inputs.size(); ++i) {
    edges[i + 1] = input_value(heap, g.get(), values[i]);
    if (!edges[i + 1])
      edges[i + 1] = add_value(heap, g.get(), values[i], false, false);
  }
  edges[3] = add_value(heap, g.get(), values.back(), true, false);
  edges[0] = graph(g.get()).refs[AdGraphObj::Nodes];
  require(indices.size() <= (32 * 1024 * 1024) / sizeof(int64_t),
          "autodiff indices exceed graph budget");
  charge(g.get(), sizeof(AdNodeObj) + indices.size() * sizeof(int64_t), true);
  Handle n(heap, heap.make_ad_node(operation, edges, indices));
  put(heap, g.get(), graph(g.get()).refs[AdGraphObj::Nodes], n.get());
}
void ad_external(Heap &heap, ObjPtr input, bool writable) {
  auto *ctx = heap.autodiff();
  if (!ctx || !ctx->active)
    return;
  if (writable &&
      contains_storage(ctx->active, heap.identity(tensor(input).storage)))
    throw VmError("in-place external write to autodiff saved storage");
  const auto value = input_value(heap, ctx->active, input);
  if (value && val(value).active)
    throw VmError(
        "external Tensor function has no autodiff rule; use stop_gradient");
}
void ad_check_transfer(Heap &heap, ObjPtr input) {
  auto *ctx = heap.autodiff();
  if (ctx && ctx->member(heap.identity(tensor(input).storage)))
    throw VmError("cannot transfer a Tensor belonging to a live autodiff graph "
                  "to another task");
}
} // namespace mulang_vm
