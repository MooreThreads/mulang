#include "mulang_vm/tensor.hpp"
#include "mulang_vm/autodiff.hpp"
#include "mulang_vm/heap.hpp"
#include "mulang_vm/resource.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace mulang_vm {
namespace {
// Process-wide lazily assigned identities.  Production uses one shared heap,
// but a process-wide counter also keeps identities distinct across test heaps.
std::atomic<std::uint64_t> next_object_identity{1};
}  // namespace

bool MetadataSpace::contains(ObjPtr obj) const {
  std::lock_guard<std::mutex> lock(mutex_);
  for (const std::unique_ptr<Obj>& metadata_obj : objects_) {
    if (metadata_obj.get() == obj) {
      return true;
    }
  }
  return false;
}

void MetadataSpace::reset() {
  std::lock_guard<std::mutex> lock(mutex_);
  objects_.clear();
  record_types_.clear();
  false_.store(nullptr, std::memory_order_release);
  true_.store(nullptr, std::memory_order_release);
  unit_.store(nullptr, std::memory_order_release);
}

ObjPtr MetadataSpace::make_bool(bool value) {
  std::atomic<ObjPtr>& slot = value ? true_ : false_;
  if (ObjPtr existing = slot.load(std::memory_order_acquire)) return existing;
  std::lock_guard<std::mutex> lock(mutex_);
  ObjPtr existing = slot.load(std::memory_order_relaxed);
  if (existing == nullptr) {
    auto boolean = std::make_unique<BoolObj>(value);
    existing = boolean.get();
    objects_.push_back(std::move(boolean));
    slot.store(existing, std::memory_order_release);
  }
  return existing;
}

ObjPtr MetadataSpace::make_record_type(
    std::uint32_t type_id,
    RuntimeKlassKind klass_kind,
    const std::string& type_name,
    std::vector<std::string> field_names,
    std::vector<MethodEntry> method_table) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = record_types_.find(type_id);
  if (it != record_types_.end()) {
    return it->second;
  }
  std::unique_ptr<Obj> type =
      std::make_unique<TypeObj>(type_id, klass_kind, type_name, std::move(field_names), std::move(method_table));
  ObjPtr type_ptr = type.get();
  record_types_[type_id] = type_ptr;
  objects_.push_back(std::move(type));
  return type_ptr;
}

ObjPtr MetadataSpace::make_unit() {
  if (ObjPtr existing = unit_.load(std::memory_order_acquire)) return existing;
  std::lock_guard<std::mutex> lock(mutex_);
  ObjPtr existing = unit_.load(std::memory_order_relaxed);
  if (existing == nullptr) {
    auto unit = std::make_unique<UnitObj>();
    existing = unit.get();
    objects_.push_back(std::move(unit));
    unit_.store(existing, std::memory_order_release);
  }
  return existing;
}

namespace {
std::size_t object_size(std::size_t base, std::size_t slots) {
  if (slots > (SIZE_MAX - base - gc_alignment) / sizeof(HeapRef)) throw GcOutOfMemory("GC object size overflow");
  return aligned_size(base + slots * sizeof(HeapRef));
}
void destroy_gc_object(void* object) {
  if (object) static_cast<Obj*>(object)->~Obj();
}
void destroy_layout_gc_object(void*, void* object) {
  destroy_gc_object(object);
}
void scan_gc_object(void*, void* object, GcVisitor* visitor) {
  auto* value = static_cast<Obj*>(object);
  const auto refs = value->references();
  const std::size_t begin = std::min(visitor->begin, refs.size);
  const std::size_t end = std::min(visitor->end, refs.size);
  for (std::size_t i = begin; i < end; ++i) {
    visitor->visit(visitor->ctx, const_cast<HeapRef*>(refs.data + i));
  }
}
std::size_t ref_count_gc_object(void*, void* object) {
  return static_cast<Obj*>(object)->references().size;
}
const std::string* string_payload_gc_object(void*, void* object) {
  return &static_cast<StringObj*>(object)->value;
}
const std::string* external_payload_gc_object(void*, void* object) {
  return &static_cast<ExternalFunctionObj*>(object)->display_name;
}
void after_clone_gc_object(void*, void* destination, void* source) {
  auto* target = static_cast<Obj*>(destination);
  auto* original = static_cast<Obj*>(source);
  target->frozen.store(original->frozen.load());
  target->access = std::atomic_load(&original->access);
  target->access_generation = original->access_generation;
  target->has_access.store(original->has_access.load(std::memory_order_relaxed),
                           std::memory_order_release);
}
void* clone_gc_object(void*, void* destination, void* source, void* aux) {
  return Heap::clone_at(destination, *static_cast<Obj*>(source),
                        static_cast<std::string*>(aux));
}
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
std::vector<GcLayout> gc_layouts() {
  constexpr std::size_t count = static_cast<std::size_t>(ObjectKind::NativeHandle) + 1;
  std::vector<GcLayout> layouts(count);
  for (std::size_t i = 0; i < count; ++i) {
    GcLayout layout;
    layout.id = static_cast<std::uint32_t>(i);
    layout.kind_offset = offsetof(Obj, kind);
    layout.mark_offset = offsetof(Obj, mark);
    layout.generation_offset = offsetof(Obj, generation);
    layout.size_offset = offsetof(Obj, allocation_size);
    layout.plan_index_offset = offsetof(Obj, plan_index);
    layout.scan = scan_gc_object;
    layout.ref_count = ref_count_gc_object;
    layout.clone_at = clone_gc_object;
    layout.after_clone = after_clone_gc_object;
    layout.destroy = destroy_layout_gc_object;
    if (i == static_cast<std::size_t>(ObjectKind::String)) {
      layout.payload = string_payload_gc_object;
    } else if (i == static_cast<std::size_t>(ObjectKind::ExternalFunction)) {
      layout.payload = external_payload_gc_object;
    }
    layouts[i] = layout;
  }
  return layouts;
}
#pragma GCC diagnostic pop
GcOptions threshold_options(std::size_t threshold) {
  GcOptions options;
  options.eden_bytes = std::max(threshold, aligned_size(sizeof(IntObj)));
  options.survivor_bytes = options.eden_bytes / 2;
  return options;
}
}
Heap::Heap(MetadataSpace& metadata, std::size_t threshold) : Heap(metadata, threshold_options(threshold)) {}
Heap::Heap(MetadataSpace& metadata, const GcOptions& options)
    : GcCore(options, gc_layouts(), destroy_gc_object), metadata_space_(metadata) {}
Heap::~Heap() { shutdown(); }
void Heap::attach_mutator(RootProvider roots) {
  GcHost::attach_root_provider([roots = std::move(roots)]() {
    std::vector<void*> raw;
    auto typed = roots();
    raw.reserve(typed.size());
    for (ObjPtr* slot : typed) raw.push_back(slot);
    return raw;
  });
}
void Heap::append_scoped_roots(std::vector<ObjPtr*>& roots) {
  std::vector<void*> raw;
  GcHost::append_scoped_roots(raw);
  for (void* slot : raw) roots.push_back(static_cast<ObjPtr*>(slot));
}
template <typename T, typename... Args>
ObjPtr Heap::allocate(std::size_t size, Args&&... args) {
  size = aligned_size(size);
  allocation_safepoint(size);
  for (int attempt = 0; attempt < 3; ++attempt) {
    bool old = false;
    bool tlab = false;
    void* memory = nullptr;
    try {
      memory = reserve_allocation(size, old, tlab);
      if (!memory) throw std::bad_alloc();
      ObjPtr object = new (memory) T(std::forward<Args>(args)...);
      object->allocation_size = size;
      object->generation = old ? Obj::Generation::Old : Obj::Generation::Young;
      publish(object, old, tlab);
      allocated_since_gc_.fetch_add(size, std::memory_order_relaxed);
      allocated_bytes_.fetch_add(size, std::memory_order_relaxed);
      return object;
    } catch (const std::bad_alloc&) {
      if (old && memory) { std::lock_guard<std::mutex> lock(old_mutex_); old_.release(memory); }
      if (current_mutator() == nullptr || attempt == 2) {
        throw GcOutOfMemory("GC allocation failed: capacity or contiguous old block unavailable");
      }
      wait_gc(request_gc(attempt == 0 ? GcOperation::Minor : GcOperation::Full));
    }
  }
  throw GcOutOfMemory("GC allocation failed");
}
ObjPtr Heap::make_int(std::int64_t value) { return allocate<IntObj>(sizeof(IntObj), value); }
ObjPtr Heap::make_float(float value) { return allocate<FloatObj>(sizeof(FloatObj), value); }
ObjPtr Heap::make_double(double value) { return allocate<DoubleObj>(sizeof(DoubleObj), value); }
ObjPtr Heap::make_bool(bool value) { return metadata_space_.make_bool(value); }
ObjPtr Heap::make_unit() { return metadata_space_.make_unit(); }
ObjPtr Heap::make_string(const std::string& value) {
  // The caller may pass storage belonging to a young StringObj. Copy before
  // any safepoint; the constructor then receives stable host-owned bytes.
  std::string stable(value);
  return allocate<StringObj>(object_size(sizeof(StringObj), (stable.size() + sizeof(HeapRef)) / sizeof(HeapRef)), stable);
}
std::uint64_t Heap::identity(ObjPtr object) {
  if (object == nullptr) throw std::invalid_argument("Cannot assign an identity to a null object");
  mark_word::Value mark = object->mark.load(std::memory_order_acquire);
  for (;;) {
    if (!mark_word::is_normal(mark)) {
      // Running code must never hold a forwarded pointer; a stale pointer here
      // is a missing root or a missing safepoint, so fail loudly.
      throw std::logic_error("Identity requested for an object whose mark is not normal");
    }
    const auto existing = mark_word::identity(mark);
    if (existing != 0) return existing;
    const auto id = next_object_identity.fetch_add(1, std::memory_order_relaxed) & mark_word::kIdentityMax;
    if (id == 0) continue;
    const auto desired = mark_word::with_identity(mark, id);
    if (object->mark.compare_exchange_weak(mark, desired, std::memory_order_acq_rel,
                                           std::memory_order_acquire)) {
      return id;
    }
  }
}
AdContext* Heap::autodiff() const {
  auto* mutator = current_mutator(); return mutator ? mutator->autodiff_ : fallback_autodiff_;
}
AdContext* Heap::bind_autodiff(AdContext* context) {
  auto* mutator = current_mutator(); auto*& slot = mutator ? mutator->autodiff_ : fallback_autodiff_;
  auto* previous=slot; slot=context; return previous;
}
ObjPtr Heap::make_ad_graph(std::uint64_t owner) { return allocate<AdGraphObj>(sizeof(AdGraphObj),owner); }
ObjPtr Heap::make_ad_scope(ObjPtr graph) {
  ScopedRoots roots(*this,&graph,1); return allocate<AdScopeObj>(sizeof(AdScopeObj),graph);
}
ObjPtr Heap::make_ad_value(ObjPtr tensor, ObjPtr next, std::uint64_t id, std::uint64_t storage, std::uint64_t version, bool active, bool watched) {
  std::vector<ObjPtr> values{tensor,next}; ScopedRoots roots(*this,values);
  return allocate<AdValueObj>(sizeof(AdValueObj),values[0],values[1],id,storage,version,active,watched);
}
ObjPtr Heap::make_ad_node(std::uint32_t operation, std::vector<ObjPtr> values, const std::vector<std::int64_t>& indices) {
  ScopedRoots roots(*this,values);
  return allocate<AdNodeObj>(sizeof(AdNodeObj)+indices.size()*sizeof(std::int64_t),operation,values,indices);
}
ObjPtr Heap::make_tensor_storage(TensorDType dtype, ObjPtr tag, std::size_t count) {
  const auto width = dtype_info(dtype).bytes;
  if (count > SIZE_MAX / width) throw std::overflow_error("Tensor byte size overflow");
  ScopedRoots roots(*this, &tag, 1);
  auto buffer = std::make_shared<TensorBuffer>(count * width);
  return allocate<TensorStorageObj>(sizeof(TensorStorageObj), dtype, tag, count, std::move(buffer));
}
ObjPtr Heap::make_tensor_view(ObjPtr storage, std::vector<std::int64_t> dims,
                             std::vector<std::int64_t> strides, std::size_t offset) {
  if (dims.size() != strides.size()) throw std::invalid_argument("Tensor rank/stride mismatch");
  ScopedRoots roots(*this, &storage, 1);
  const auto size = sizeof(TensorObj) + (dims.size() + strides.size()) * sizeof(std::int64_t);
  auto result = allocate<TensorObj>(size, storage, std::move(dims), std::move(strides), offset);
  const auto state = resource_state(storage);
  if (state) result->access_generation = state->generation.load();
  return result;
}
ObjPtr Heap::make_cell(ObjPtr value) {
  ScopedRoots roots(*this, &value, 1);
  return allocate<CellObj>(sizeof(CellObj), value);
}
ObjPtr Heap::make_array(std::vector<ObjPtr> items) {
  ScopedRoots roots(*this, items);
  return allocate<ArrayObj>(object_size(sizeof(ArrayObj), items.size()), items);
}
ObjPtr Heap::make_tuple(std::vector<ObjPtr> items) {
  ScopedRoots roots(*this, items);
  return allocate<TupleObj>(object_size(sizeof(TupleObj), items.size()), items);
}
ObjPtr Heap::make_record(ObjPtr type, std::vector<ObjPtr> fields) {
  if (!type || type->generation != Obj::Generation::Metadata || type->kind != ObjectKind::Type)
    throw std::invalid_argument("Record descriptor must be nonmoving metadata");
  ScopedRoots roots(*this, fields);
  return allocate<RecordObj>(object_size(sizeof(RecordObj), fields.size()), type, fields);
}
ObjPtr Heap::make_function(std::uint32_t code, std::vector<ObjPtr> captures) {
  ScopedRoots roots(*this, captures);
  return allocate<FunctionObj>(object_size(sizeof(FunctionObj), captures.size()), code, captures);
}
ObjPtr Heap::make_builtin_function(NativeFunction native, std::vector<ObjPtr> args) {
  ScopedRoots roots(*this, args);
  return allocate<BuiltinFunctionObj>(object_size(sizeof(BuiltinFunctionObj), args.size()), native, args);
}
ObjPtr Heap::make_external_function(std::uint32_t module, std::uint32_t index, const std::string& name) {
  std::string stable(name);
  return allocate<ExternalFunctionObj>(object_size(sizeof(ExternalFunctionObj), (stable.size() + sizeof(HeapRef)) / sizeof(HeapRef)), module, index, stable);
}
void Heap::clear_capability(ObjPtr value) { static_cast<RecordObj*>(value)->resource_payload.store_gc(nullptr); }
ObjPtr Heap::make_capability(ObjPtr type, ObjPtr payload, std::shared_ptr<Capability> capability) {
  Handle root(*this, payload);
  auto result = make_record(type, {});
  auto& record = static_cast<RecordObj&>(*result);
  record.capability = std::move(capability);
  record.resource_payload.store_gc(root.get());
  // A freshly allocated object may already be old. Preserve its write barrier.
  store(result, record.resource_payload, root.get());
  result->frozen.store(true);
  return result;
}
ObjPtr Heap::make_native_handle(std::uint64_t id, std::uint64_t region, NativeRole role,
                               std::shared_ptr<ResourceState> state, std::uint64_t generation,
                               std::shared_ptr<NativeLease> lease) {
  auto result = allocate<NativeHandleObj>(sizeof(NativeHandleObj), id, region, role, std::move(state), generation);
  static_cast<NativeHandleObj*>(result)->lease = std::move(lease);
  return result;
}
void Heap::store(ObjPtr owner, HeapRef& slot, ObjPtr value) {
  check_write(owner);
  const bool hidden_resource = owner && owner->kind == ObjectKind::Record &&
      static_cast<RecordObj*>(owner)->capability && &slot == &static_cast<RecordObj*>(owner)->resource_payload;
  if (!hidden_resource) check_read(value);
  // The store and its barrier form one mutator operation, with no safepoint.
  slot.store_gc(value);
  write_barrier(owner, &slot, value);
}

ObjPtr Heap::clone_at(void* memory, const Obj& object, std::string* payload) {
  switch (object.kind) {
    case ObjectKind::NativeHandle: {
      const auto& native = static_cast<const NativeHandleObj&>(object);
      auto result = new (memory) NativeHandleObj(native.id, native.region, native.role, native.access, native.access_generation);
      result->lease = native.lease;
      return result;
    }
    case ObjectKind::AdGraph: return new (memory) AdGraphObj(static_cast<const AdGraphObj&>(object));
    case ObjectKind::AdScope: return new (memory) AdScopeObj(static_cast<const AdScopeObj&>(object).value);
    case ObjectKind::AdValue: return new (memory) AdValueObj(static_cast<const AdValueObj&>(object));
    case ObjectKind::AdNode: return new (memory) AdNodeObj(static_cast<const AdNodeObj&>(object));
    case ObjectKind::Tensor: {
      const auto& tensor = static_cast<const TensorObj&>(object);
      return new (memory) TensorObj(tensor.storage, tensor.dims, tensor.strides, tensor.offset);
    }
    case ObjectKind::TensorStorage: {
      const auto& storage = static_cast<const TensorStorageObj&>(object);
      auto* copy = new (memory) TensorStorageObj(
          storage.dtype, storage.dtype_value, storage.elements, storage.buffer);
      copy->version = storage.version;
      return copy;
    }
    case ObjectKind::Int: return new (memory) IntObj(static_cast<const IntObj&>(object).value);
    case ObjectKind::Float: return new (memory) FloatObj(static_cast<const FloatObj&>(object).value);
    case ObjectKind::Double: return new (memory) DoubleObj(static_cast<const DoubleObj&>(object).value);
    case ObjectKind::String: return new (memory) StringObj(std::move(*payload));
    case ObjectKind::Cell: return new (memory) CellObj(static_cast<const CellObj&>(object).value);
    case ObjectKind::Array: return new (memory) ArrayObj(static_cast<const ArrayObj&>(object).items);
    case ObjectKind::Tuple: return new (memory) TupleObj(static_cast<const TupleObj&>(object).items);
    case ObjectKind::Record: {
      const auto& record = static_cast<const RecordObj&>(object);
      auto* copy = new (memory) RecordObj(record.type_obj, record.fields);
      copy->endpoint = record.endpoint;
      copy->capability = record.capability;
      copy->resource_payload.store_gc(record.resource_payload);
      return copy;
    }
    case ObjectKind::Function: {
      const auto& function = static_cast<const FunctionObj&>(object);
      return new (memory) FunctionObj(function.code_id, function.captures);
    }
    case ObjectKind::BuiltinFunction: {
      const auto& function = static_cast<const BuiltinFunctionObj&>(object);
      return new (memory) BuiltinFunctionObj(function.native_fn, function.bound_args);
    }
    case ObjectKind::ExternalFunction: {
      const auto& function = static_cast<const ExternalFunctionObj&>(object);
      return new (memory) ExternalFunctionObj(function.module_runtime_id, function.function_index, std::move(*payload));
    }
    case ObjectKind::Bool: case ObjectKind::Unit: case ObjectKind::Type:
      throw std::logic_error("Metadata cannot be evacuated");
  }
  throw std::logic_error("Unknown object kind");
}

void Heap::collect_garbage(const std::vector<ObjPtr*>& roots) {
  std::vector<void*> slots;
  slots.reserve(roots.size());
  for (ObjPtr* root : roots) slots.push_back(root);
  collect_garbage_slots(slots);
}
void Heap::collect_minor(const std::vector<ObjPtr*>& roots) {
  std::vector<void*> slots;
  slots.reserve(roots.size());
  for (ObjPtr* root : roots) slots.push_back(root);
  collect_minor_slots(slots);
}
void Heap::cms_initial_mark(const std::vector<ObjPtr*>& roots) {
  std::vector<void*> slots;
  slots.reserve(roots.size());
  for (ObjPtr* root : roots) slots.push_back(root);
  cms_initial_mark_slots(slots);
}
void Heap::cms_remark(const std::vector<ObjPtr*>& roots) {
  std::vector<void*> slots;
  slots.reserve(roots.size());
  for (ObjPtr* root : roots) slots.push_back(root);
  cms_remark_slots(slots);
}
ObjPtr make_int(Heap& heap, std::int64_t value) {
  return heap.make_int(value);
}

ObjPtr make_float(Heap& heap, float value) {
  return heap.make_float(value);
}

ObjPtr make_double(Heap& heap, double value) {
  return heap.make_double(value);
}

ObjPtr make_bool(Heap& heap, bool value) {
  return heap.make_bool(value);
}

ObjPtr make_string(Heap& heap, const std::string& value) {
  return heap.make_string(value);
}

ObjPtr make_unit(Heap& heap) {
  return heap.make_unit();
}

ObjPtr make_cell(Heap& heap, ObjPtr value) {
  return heap.make_cell(value);
}

ObjPtr make_array(Heap& heap, std::vector<ObjPtr> items) {
  return heap.make_array(std::move(items));
}

ObjPtr make_tuple(Heap& heap, std::vector<ObjPtr> items) {
  return heap.make_tuple(std::move(items));
}

ObjPtr make_record(
    Heap& heap,
    ObjPtr type_obj,
    std::vector<ObjPtr> fields) {
  return heap.make_record(type_obj, std::move(fields));
}

ObjPtr make_function(Heap& heap, std::uint32_t code_id, std::vector<ObjPtr> captures) {
  return heap.make_function(code_id, std::move(captures));
}

ObjPtr make_builtin_function(Heap& heap, NativeFunction native_fn, std::vector<ObjPtr> bound_args) {
  return heap.make_builtin_function(native_fn, std::move(bound_args));
}

ObjPtr make_external_function(
    Heap& heap,
    std::uint32_t module_runtime_id,
    std::uint32_t function_index,
    const std::string& display_name) {
  return heap.make_external_function(module_runtime_id, function_index, display_name);
}


}  // namespace mulang_vm
