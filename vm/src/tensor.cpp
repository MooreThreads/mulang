#include "mulang_vm/tensor.hpp"
#include "mulang_vm/autodiff.hpp"
#include "mulang_vm/vm.hpp"
#include "mulang_tensor/backend.h"
#include <algorithm>
#include <memory>
#include <sstream>

// VM adapter only: boxing, identity, versioning and GC ownership stay here.
// Layout, views, initialization and CPU kernels live in mulang_tensor.
namespace mulang_vm {
namespace {
using Args = const std::vector<ObjPtr>&;
constexpr DTypeInfo formats[] = {
  {TensorDType::F32,"F32",ObjectKind::Float,4},
  {TensorDType::F64,"F64",ObjectKind::Double,8},
  {TensorDType::I64,"I64",ObjectKind::Int,8},
  {TensorDType::Bool,"BOOL",ObjectKind::Bool,1}
};
static_assert(static_cast<unsigned>(TensorDType::F32) == MLG_TENSOR_F32 &&
              static_cast<unsigned>(TensorDType::F64) == MLG_TENSOR_F64 &&
              static_cast<unsigned>(TensorDType::I64) == MLG_TENSOR_I64 &&
              static_cast<unsigned>(TensorDType::Bool) == MLG_TENSOR_BOOL, "Tensor dtype ABI mapping");
const MLGTensorBackendV1& backend() {
  static const auto* api = [] {
    const auto* result = mulang_tensor_backend_v1();
    if (!result || result->abi_version != MLG_TENSOR_ABI_VERSION || result->struct_size < sizeof(MLGTensorBackendV1) ||
        !result->layout || !result->execute || !result->result_info || !result->release)
      throw VmError("Tensor backend ABI mismatch");
    return result;
  }();
  return *api;
}
void checked(uint32_t status, const MLGTensorError& error) {
  if (status != MLG_TENSOR_OK) throw VmError(error.message[0] ? error.message : "Tensor backend call failed");
}
using BackendResult = std::unique_ptr<MLGTensorResult, void(*)(MLGTensorResult*)>;
BackendResult execute(const MLGTensorRequest& request) {
  MLGTensorResult* result = nullptr; MLGTensorError error{};
  checked(backend().execute(&request, &result, &error), error);
  if (!result) throw VmError("Tensor backend returned no result");
  return BackendResult(result, backend().release);
}
MLGTensorRequest request(uint32_t operation) {
  MLGTensorRequest result{}; result.struct_size = sizeof(result); result.operation = operation;
  result.device = MLG_TENSOR_AUTO; return result;
}
TensorObj& tensor(ObjPtr value) {
  check_read(value);
  if (!value || value->kind != ObjectKind::Tensor) throw VmError("Expected Tensor value");
  return *static_cast<TensorObj*>(value);
}
TensorStorageObj& storage(const TensorObj& value) { return *static_cast<TensorStorageObj*>(value.storage.load()); }
MLGTensorView describe(const TensorObj& value) {
  auto& bytes = storage(value);
  return {static_cast<uint32_t>(bytes.dtype), static_cast<uint32_t>(value.dims.size()), value.dims.data(),
          value.strides.data(), value.offset, bytes.elements, bytes.data()};
}
std::vector<int64_t> dimensions(const MLGTensorView& value) {
  return value.rank ? std::vector<int64_t>(value.dims, value.dims + value.rank) : std::vector<int64_t>{};
}
int64_t integer(ObjPtr value) {
  if (!value || value->kind != ObjectKind::Int) throw VmError("Tensor argument must be Int");
  return static_cast<IntObj*>(value)->value;
}
double real(ObjPtr value) {
  if (!value || value->kind != ObjectKind::Double) throw VmError("Tensor scalar argument must be Double");
  return static_cast<DoubleObj*>(value)->value;
}
ArrayObj& array(ObjPtr value) {
  if (!value || value->kind != ObjectKind::Array) throw VmError("Tensor argument must be Array");
  return *static_cast<ArrayObj*>(value);
}
void encode(TensorDType dtype, uint8_t* out, ObjPtr value, const char* message) {
  if (!value || value->kind != dtype_info(dtype).scalar) throw VmError(message);
  switch (dtype) {
    case TensorDType::F32: { const auto x = static_cast<FloatObj*>(value)->value; std::memcpy(out, &x, sizeof(x)); break; }
    case TensorDType::F64: { const auto x = static_cast<DoubleObj*>(value)->value; std::memcpy(out, &x, sizeof(x)); break; }
    case TensorDType::I64: { const auto x = static_cast<IntObj*>(value)->value; std::memcpy(out, &x, sizeof(x)); break; }
    case TensorDType::Bool: *out = static_cast<BoolObj*>(value)->value ? 1 : 0; break;
  }
}
std::vector<uint8_t> encode_array(TensorDType dtype, ObjPtr input, const char* message) {
  const auto& items = array(input).items; const auto bytes = dtype_info(dtype).bytes;
  if (items.size() > SIZE_MAX / bytes) throw VmError("Tensor byte size overflow");
  std::vector<uint8_t> result(items.size() * bytes);
  for (size_t i = 0; i < items.size(); ++i) encode(dtype, result.data() + i * bytes, items[i], message);
  return result;
}
std::vector<int64_t> integers(ObjPtr input) {
  const auto& items = array(input).items; std::vector<int64_t> result; result.reserve(items.size());
  for (size_t i = 0; i < items.size(); ++i) result.push_back(integer(items[i]));
  return result;
}
template<class T> T read(const uint8_t* bytes) { T result; std::memcpy(&result, bytes, sizeof(T)); return result; }
ObjPtr decode(Heap& heap, TensorDType dtype, const uint8_t* bytes) {
  switch (dtype) {
    case TensorDType::F32: return heap.make_float(read<float>(bytes));
    case TensorDType::F64: return heap.make_double(read<double>(bytes));
    case TensorDType::I64: return heap.make_int(read<int64_t>(bytes));
    case TensorDType::Bool: return heap.make_bool(*bytes != 0);
  }
  throw VmError("Invalid Tensor dtype");
}
ObjPtr materialize(Heap& heap, const MLGTensorResultInfo& result, ObjPtr tag, ObjPtr source) {
  if (result.kind == MLG_TENSOR_UNIT) return heap.make_unit();
  if (result.kind == MLG_TENSOR_REAL) return heap.make_double(result.real);
  if (result.kind == MLG_TENSOR_INTEGER) return heap.make_int(result.integer);
  const auto& value = result.tensor; const auto dims = dimensions(value);
  const auto steps = value.rank ? std::vector<int64_t>(value.strides, value.strides + value.rank) : std::vector<int64_t>{};
  if (result.kind == MLG_TENSOR_VIEW) return heap.make_tensor_view(tensor(source).storage, dims, steps, value.offset);
  if (result.kind != MLG_TENSOR_VALUE) throw VmError("Invalid Tensor backend result kind");
  const auto dtype = static_cast<TensorDType>(value.dtype);
  Handle rooted_tag(heap, tag);
  Handle bytes(heap, heap.make_tensor_storage(dtype, rooted_tag.get(), value.storage_elements));
  const auto size = value.storage_elements * dtype_info(dtype).bytes;
  if (size) std::memcpy(static_cast<TensorStorageObj*>(bytes.get())->data(), value.data, size);
  return heap.make_tensor_view(bytes.get(), dims, steps);
}

template<uint32_t Op> ObjPtr apply(Heap& heap, ObjPtr self, Args args) {
  if constexpr (Op == MLG_TENSOR_SET || Op == MLG_TENSOR_SET_ROW || Op == MLG_TENSOR_FILL_UNIFORM ||
                Op == MLG_TENSOR_FILL_NORMAL || Op == MLG_TENSOR_SGD_STEP) check_write(self);
  if constexpr (Op == MLG_TENSOR_SGD_STEP) check_write(args.at(1));
  Handle source(heap, self); std::vector<ObjPtr> rooted_args(args); ScopedRoots roots(heap, rooted_args);
  std::vector<ObjPtr> ad_inputs{source.get()};
  for (auto arg:rooted_args) if (arg && arg->kind==ObjectKind::Tensor) ad_inputs.push_back(arg);
  ScopedRoots ad_roots(heap,ad_inputs); ad_before(heap,Op,ad_inputs);
  NativeScope native(heap);
  auto call = request(Op); call.inputs[0] = describe(tensor(source.get())); call.input_count = 1;
  std::vector<int64_t> indices; std::vector<uint8_t> packed;
  int64_t packed_dim = 0, packed_stride = 1;
  if constexpr (Op == MLG_TENSOR_MATMUL || Op == MLG_TENSOR_ADD_BIAS || Op == MLG_TENSOR_SIGMOID_BACKWARD || Op == MLG_TENSOR_ADD) {
    call.inputs[1] = describe(tensor(rooted_args.at(0))); call.input_count = 2;
  } else if constexpr (Op == MLG_TENSOR_GET || Op == MLG_TENSOR_SET) {
    if constexpr (Op == MLG_TENSOR_SET) if (rooted_args.empty()) throw VmError("Tensor.set needs a value");
    const auto count = Op == MLG_TENSOR_SET ? rooted_args.size() - 1 : rooted_args.size();
    for (size_t i = 0; i < count; ++i) indices.push_back(integer(rooted_args[i]));
    if constexpr (Op == MLG_TENSOR_SET) {
      const auto dtype = storage(tensor(source.get())).dtype; packed.resize(dtype_info(dtype).bytes);
      encode(dtype, packed.data(), rooted_args.back(), "Tensor.set requires the exact canonical scalar type");
      call.inputs[1] = {static_cast<uint32_t>(dtype), 0, nullptr, nullptr, 0, 1, packed.data()}; call.input_count = 2;
    }
  } else if constexpr (Op == MLG_TENSOR_CROSS_ENTROPY || Op == MLG_TENSOR_CROSS_ENTROPY_TENSOR || Op == MLG_TENSOR_CORRECT_COUNT ||
                       Op == MLG_TENSOR_SOFTMAX_GRADIENT || Op == MLG_TENSOR_GATHER_ROWS) {
    indices = integers(rooted_args.at(0));
  } else if constexpr (Op == MLG_TENSOR_SGD_STEP) {
    call.inputs[1] = describe(tensor(rooted_args.at(0))); call.inputs[2] = describe(tensor(rooted_args.at(1))); call.input_count = 3;
    const auto a = tensor(source.get()).storage.load(), b = tensor(rooted_args[0]).storage.load(), c = tensor(rooted_args[1]).storage.load();
    if (a == b || a == c || b == c) throw VmError("Tensor SGD buffers must have independent storage");
    call.reals[0] = real(rooted_args.at(2)); call.reals[1] = real(rooted_args.at(3));
  } else if constexpr (Op == MLG_TENSOR_FILL_UNIFORM || Op == MLG_TENSOR_FILL_NORMAL) {
    call.integers[0] = integer(rooted_args.at(0)); call.reals[0] = real(rooted_args.at(1)); call.reals[1] = real(rooted_args.at(2));
  } else if constexpr (Op == MLG_TENSOR_SLICE_ROWS) {
    call.integers[0] = integer(rooted_args.at(0)); call.integers[1] = integer(rooted_args.at(1));
  } else if constexpr (Op == MLG_TENSOR_SET_ROW) {
    call.integers[0] = integer(rooted_args.at(0)); const auto dtype = storage(tensor(source.get())).dtype;
    packed = encode_array(dtype, rooted_args.at(1), "Tensor set_row scalar type mismatch");
    packed_dim = static_cast<int64_t>(array(rooted_args[1]).items.size());
    call.inputs[1] = {static_cast<uint32_t>(dtype), 1, &packed_dim, &packed_stride, 0, static_cast<uint64_t>(packed_dim), packed.data()};
    call.input_count = 2;
  }
  call.indices = indices.data(); call.index_count = indices.size();
  const auto result = execute(call);
  if constexpr (Op == MLG_TENSOR_SET || Op == MLG_TENSOR_SET_ROW || Op == MLG_TENSOR_FILL_UNIFORM || Op == MLG_TENSOR_FILL_NORMAL || Op == MLG_TENSOR_SGD_STEP)
    ++storage(tensor(source.get())).version;
  if constexpr (Op == MLG_TENSOR_SGD_STEP) ++storage(tensor(rooted_args[1])).version;
  native.finish(); // May move the heap. Only backend-owned data survives this point.
  const auto& value = *backend().result_info(result.get());
  if constexpr (Op == MLG_TENSOR_GET) return decode(heap, static_cast<TensorDType>(value.tensor.dtype), static_cast<const uint8_t*>(value.tensor.data));
  Handle tag(heap,storage(tensor(source.get())).dtype_value);
  if constexpr (Op == MLG_TENSOR_CROSS_ENTROPY_TENSOR) tag.set(ad_dtype_tag(heap,TensorDType::F64,tag.get()));
  Handle output(heap,materialize(heap,value,tag.get(),source.get()));
  if constexpr (Op == MLG_TENSOR_SLICE_ROWS) indices={call.integers[0],call.integers[1]};
  ad_after(heap,Op,ad_inputs,output.get(),indices);
  return output.get();
}
template<uint32_t Op> ObjPtr invoke(Heap& heap, MetadataSpace&, const BytecodeImage&, ObjPtr self, Args args) { return apply<Op>(heap, self, args); }
ObjPtr rank(Heap& heap, MetadataSpace&, const BytecodeImage&, ObjPtr self, Args) { return heap.make_int(tensor(self).dims.size()); }
ObjPtr size(Heap& heap, MetadataSpace&, const BytecodeImage&, ObjPtr self, Args) { return heap.make_int(tensor_elements(tensor(self).dims)); }
ObjPtr dtype(Heap&, MetadataSpace&, const BytecodeImage&, ObjPtr self, Args) { return storage(tensor(self)).dtype_value; }
ObjPtr shape(Heap& heap, MetadataSpace&, const BytecodeImage&, ObjPtr self, Args) {
  const auto dims = tensor(self).dims; std::vector<ObjPtr> items(dims.size(), nullptr); ScopedRoots roots(heap, items);
  for (size_t i = 0; i < dims.size(); ++i) items[i] = heap.make_int(dims[i]);
  return heap.make_array(std::move(items));
}
ObjPtr to_array(Heap& heap, MetadataSpace&, const BytecodeImage&, ObjPtr self, Args) {
  Handle source(heap, self); ad_before(heap,MLG_TENSOR_GET,{source.get()});
  NativeScope native(heap); auto call = request(MLG_TENSOR_COPY);
  call.inputs[0] = describe(tensor(source.get())); call.input_count = 1;
  const auto result = execute(call); native.finish(); const auto& value = backend().result_info(result.get())->tensor;
  const auto dtype = static_cast<TensorDType>(value.dtype); const auto bytes = dtype_info(dtype).bytes;
  std::vector<ObjPtr> items(value.storage_elements, nullptr); ScopedRoots roots(heap, items);
  for (size_t i = 0; i < items.size(); ++i) items[i] = decode(heap, dtype, static_cast<const uint8_t*>(value.data) + i * bytes);
  return heap.make_array(std::move(items));
}
const TensorNativeMethod methods[] = {
  {"get",invoke<MLG_TENSOR_GET>,-1}, {"set",invoke<MLG_TENSOR_SET>,-1},
  {"rank",rank,0}, {"size",size,0}, {"shape",shape,0}, {"dtype",dtype,0},
  {"clone",invoke<MLG_TENSOR_COPY>,0}, {"transpose",invoke<MLG_TENSOR_TRANSPOSE>,0}, {"to_array",to_array,0}
};
}

const DTypeInfo& dtype_info(TensorDType dtype) {
  const auto id = static_cast<unsigned>(dtype);
  if (id >= sizeof(formats)/sizeof(formats[0])) throw VmError("Unsupported Tensor dtype");
  return formats[id];
}
MLGTensorView tensor_borrow(ObjPtr value) { return describe(tensor(value)); }
TensorDType tensor_dtype(ObjPtr value) {
  if (value && value->kind == ObjectKind::String) {
    for (const auto &info : formats)
      if (static_cast<StringObj *>(value)->value == info.name)
        return info.id;
  }
  throw VmError("Tensor dtype descriptor must be a canonical String");
}
size_t tensor_elements(const std::vector<int64_t>& dims) {
  uint64_t count = 0; MLGTensorError error{};
  checked(backend().layout(dims.size(), dims.data(), nullptr, &count, &error), error); return count;
}
std::vector<int64_t> tensor_strides(const std::vector<int64_t>& dims) {
  std::vector<int64_t> result(dims.size()); uint64_t count = 0; MLGTensorError error{};
  checked(backend().layout(dims.size(), dims.data(), result.data(), &count, &error), error); return result;
}
ObjPtr tensor_clone(Heap& heap, ObjPtr value) { return apply<MLG_TENSOR_COPY>(heap, value, {}); }
ObjPtr tensor_construct(Heap& heap, ObjPtr tag_value, const std::vector<int64_t>& dims, ObjPtr input, unsigned mode) {
  Handle tag(heap, tag_value), source(heap, input); const auto dtype = tensor_dtype(tag_value);
  const auto count = tensor_elements(dims); const auto steps = tensor_strides(dims);
  if (mode == 4 || mode == 5) {
    const auto op=mode == 4 ? MLG_TENSOR_RESHAPE : MLG_TENSOR_ASSERT_SHAPE;
    ad_before(heap,op,{source.get()});
    NativeScope native(heap); auto call = request(op);
    call.inputs[0] = describe(tensor(source.get())); call.input_count = 1;
    call.output_dtype = static_cast<uint32_t>(dtype); call.shape_rank = dims.size(); call.shape = dims.data();
    const auto result = execute(call); native.finish();
    Handle output(heap,materialize(heap,*backend().result_info(result.get()),tag.get(),source.get()));
    ad_after(heap,op,{source.get()},output.get()); return output.get();
  }
  if (mode > 8) throw VmError("Invalid Tensor construction mode");
  const bool random = mode >= 6;
  const auto seed = random ? integer(source.get()) : 0;
  std::vector<uint8_t> packed; int64_t packed_dim = count, packed_stride = 1;
  if (mode == 2) {
    packed.resize(dtype_info(dtype).bytes); encode(dtype, packed.data(), source.get(), "Tensor full requires the exact canonical scalar type");
  } else if (mode == 3) {
    if (!input || input->kind != ObjectKind::Array || array(input).items.size() != count) throw VmError("Tensor from_array element count mismatch");
    packed = encode_array(dtype, source.get(), "Tensor.set requires the exact canonical scalar type");
  }
  Handle bytes(heap, heap.make_tensor_storage(dtype, tag.get(), count));
  NativeScope native(heap); auto call = request(mode);
  if (random) {
    call.operation = mode == 6 ? MLG_TENSOR_FILL_UNIFORM : mode == 7 ? MLG_TENSOR_FILL_NORMAL : MLG_TENSOR_FILL_XAVIER_UNIFORM;
    call.integers[0] = seed; call.reals[1] = 1.0;
  }
  call.input_count = !random && mode >= 2 ? 2 : 1;
  call.inputs[0] = {static_cast<uint32_t>(dtype), static_cast<uint32_t>(dims.size()), dims.data(), steps.data(), 0, count,
                    static_cast<TensorStorageObj*>(bytes.get())->data()};
  if (!random && mode >= 2) call.inputs[1] = {static_cast<uint32_t>(dtype), mode == 2 ? 0u : 1u, &packed_dim, &packed_stride, 0,
                                 mode == 2 ? 1 : count, packed.data()};
  const auto result = execute(call); native.finish();
  return heap.make_tensor_view(bytes.get(), dims, steps);
}
const std::vector<TensorNativeMethod>& tensor_numeric_methods() {
  static const std::vector<TensorNativeMethod> result{
    {"__add__",invoke<MLG_TENSOR_ADD>,1},
    {"sum",invoke<MLG_TENSOR_SUM>,0}, {"mean",invoke<MLG_TENSOR_MEAN>,0},
    {"cross_entropy_tensor",invoke<MLG_TENSOR_CROSS_ENTROPY_TENSOR>,1},
    {"matmul",invoke<MLG_TENSOR_MATMUL>,1}, {"add_bias",invoke<MLG_TENSOR_ADD_BIAS>,1}, {"sigmoid",invoke<MLG_TENSOR_SIGMOID>,0},
    {"sigmoid_backward",invoke<MLG_TENSOR_SIGMOID_BACKWARD>,1}, {"sum_rows",invoke<MLG_TENSOR_SUM_ROWS>,0},
    {"softmax",invoke<MLG_TENSOR_SOFTMAX>,0}, {"cross_entropy",invoke<MLG_TENSOR_CROSS_ENTROPY>,1},
    {"softmax_gradient",invoke<MLG_TENSOR_SOFTMAX_GRADIENT>,1}, {"correct_count",invoke<MLG_TENSOR_CORRECT_COUNT>,1},
    {"sgd_step",invoke<MLG_TENSOR_SGD_STEP>,4}, {"fill_uniform",invoke<MLG_TENSOR_FILL_UNIFORM>,3}, {"fill_normal",invoke<MLG_TENSOR_FILL_NORMAL>,3},
    {"slice_rows",invoke<MLG_TENSOR_SLICE_ROWS>,2}, {"gather_rows",invoke<MLG_TENSOR_GATHER_ROWS>,1}, {"set_row",invoke<MLG_TENSOR_SET_ROW>,2}
  };
  return result;
}
ObjPtr make_tensor_type(MetadataSpace& metadata, const BytecodeImage& image) {
  std::vector<MethodEntry> table;
  auto append = [&](const TensorNativeMethod& method) {
    for (size_t i = 0; i < image.strings.size(); ++i)
      if (image.strings[i] == method.name) table.emplace_back(static_cast<uint32_t>(i), 0, method.function);
  };
  for (const auto& method : methods) append(method);
  for (const auto& method : tensor_numeric_methods()) append(method);
  return metadata.make_record_type(0xfffffffdu, RuntimeKlassKind::Record, "Tensor", {}, std::move(table));
}
int tensor_native_arity(NativeFunction function, ObjPtr receiver) {
  if (!receiver || receiver->kind != ObjectKind::Tensor) return -1;
  if (function == invoke<MLG_TENSOR_GET>) return tensor(receiver).dims.size();
  if (function == invoke<MLG_TENSOR_SET>) return tensor(receiver).dims.size() + 1;
  for (const auto& method : methods) if (function == method.function) return method.arity;
  for (const auto& method : tensor_numeric_methods()) if (function == method.function) return method.arity;
  return -1;
}
std::string tensor_to_string(const TensorObj& value) {
  std::ostringstream out; out << "Tensor[" << dtype_info(storage(value).dtype).name;
  for (auto dim : value.dims) out << ", " << dim;
  out << "](";
  auto call = request(MLG_TENSOR_GET); call.inputs[0] = describe(value); call.input_count = 1;
  const auto count = tensor_elements(value.dims); std::vector<int64_t> indices(value.dims.size());
  for (size_t i = 0; i < std::min<size_t>(count, 8); ++i) {
    if (i) out << ", ";
    auto linear = i;
    for (auto axis = indices.size(); axis > 0; --axis) { indices[axis-1] = linear % value.dims[axis-1]; linear /= value.dims[axis-1]; }
    call.indices = indices.data(); call.index_count = indices.size();
    const auto result = execute(call); const auto* bytes = static_cast<const uint8_t*>(backend().result_info(result.get())->tensor.data);
    switch (storage(value).dtype) {
      case TensorDType::F32: out << read<float>(bytes); break;
      case TensorDType::F64: out << read<double>(bytes); break;
      case TensorDType::I64: out << read<int64_t>(bytes); break;
      case TensorDType::Bool: out << (*bytes ? "true" : "false"); break;
    }
  }
  if (count > 8) out << ", ...";
  out << ")"; return out.str();
}
}
