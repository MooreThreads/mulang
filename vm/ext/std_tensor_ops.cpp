#include "mulang_tensor/backend.h"
#include "mulang_tensor/packed.h"
#include "mulang_vm/external_abi.h"
#include <climits>
#include <string>
#include <vector>
namespace {
thread_local std::string message;
bool fail(MLGExtError *error, const char *text) {
  message = text;
  error->message = message.c_str();
  return false;
}
using Tag = MLGExtValueTag;
const Tag load_tags[] = {MLG_EXT_STRING, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
                         MLG_EXT_I64};
const Tag handle_tensor_out[] = {MLG_EXT_I64, MLG_EXT_TENSOR,
                                 MLG_EXT_MUT_TENSOR};
const Tag read_tags[] = {MLG_EXT_STRING, MLG_EXT_MUT_TENSOR};
const Tag handle_tags[] = {MLG_EXT_I64};
const Tag norm_tags[] = {MLG_EXT_TENSOR, MLG_EXT_TENSOR, MLG_EXT_F64,
                         MLG_EXT_I64,    MLG_EXT_I64,    MLG_EXT_MUT_TENSOR};
const Tag unary_tags[] = {MLG_EXT_TENSOR, MLG_EXT_I64, MLG_EXT_I64,
                          MLG_EXT_MUT_TENSOR};
const Tag binary_tags[] = {MLG_EXT_TENSOR, MLG_EXT_TENSOR, MLG_EXT_I64,
                           MLG_EXT_I64, MLG_EXT_MUT_TENSOR};
const Tag rope_tags[] = {MLG_EXT_TENSOR, MLG_EXT_I64, MLG_EXT_F64,
                         MLG_EXT_MUT_TENSOR};
const Tag copy_tags[] = {MLG_EXT_TENSOR, MLG_EXT_I64, MLG_EXT_MUT_TENSOR};
const Tag attention_tags[] = {MLG_EXT_TENSOR, MLG_EXT_TENSOR,    MLG_EXT_TENSOR,
                              MLG_EXT_I64,    MLG_EXT_BOOL,      MLG_EXT_I64,
                              MLG_EXT_I64,    MLG_EXT_MUT_TENSOR};
template <uint32_t Op>
bool packed(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
            MLGExtError *error) {
  const auto *api = mulang_tensor_backend_v1();
  if (api->struct_size < sizeof(*api) || !api->packed)
    return fail(error, "packed Tensor ABI unavailable");
  MLGTensorPackedRequest r{};
  r.struct_size = sizeof(r);
  r.operation = Op;
  if constexpr (Op == MLG_PACKED_LOAD) {
    if (count != 5 || args[0].tag != MLG_EXT_STRING)
      return fail(error, "packed load arguments");
    for (unsigned i = 1; i < 5; ++i)
      if (args[i].tag != MLG_EXT_I64)
        return fail(error, "packed load expects integer metadata");
    if (args[1].as.i64 < 0 || args[1].as.i64 > 2 || args[2].as.i64 < 0 ||
        args[2].as.i64 > INT_MAX)
      return fail(error, "invalid packed device");
    r.path = args[0].as.string.data;
    r.path_size = args[0].as.string.length;
    r.device = args[1].as.i64;
    r.device_index = args[2].as.i64;
    r.rows = args[3].as.i64;
    r.columns = args[4].as.i64;
  } else if constexpr (Op == MLG_PACKED_VECTOR) {
    if (count != 2 || args[0].tag != MLG_EXT_STRING ||
        args[1].tag != MLG_EXT_MUT_TENSOR)
      return fail(error, "raw Tensor read arguments");
    r.path = args[0].as.string.data;
    r.path_size = args[0].as.string.length;
    r.output = args[1].as.tensor;
  } else {
    if (!count || args[0].tag != MLG_EXT_I64 || args[0].as.i64 <= 0)
      return fail(error, "invalid packed tensor handle");
    r.handle = args[0].as.i64;
    if constexpr (Op != MLG_PACKED_RELEASE) {
      if (count != 3 || args[1].tag != MLG_EXT_TENSOR ||
          args[2].tag != MLG_EXT_MUT_TENSOR)
        return fail(error, "packed operation arguments");
      r.input = args[1].as.tensor;
      r.output = args[2].as.tensor;
    } else if (count != 1)
      return fail(error, "packed release arguments");
  }
  uint64_t handle = 0;
  MLGTensorError failure{};
  if (api->packed->execute(&r, &handle, &failure))
    return fail(error, failure.message);
  if constexpr (Op == MLG_PACKED_LOAD) {
    out->tag = MLG_EXT_I64;
    out->as.i64 = handle;
  } else
    out->tag = MLG_EXT_UNIT;
  return true;
}
template <uint32_t Op, unsigned Inputs>
bool kernel(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
            MLGExtError *error) {
  if (count < Inputs + 1)
    return fail(error, "Tensor operator argument count");
  std::vector<MLGTensorView> inputs;
  for (unsigned i = 0; i < Inputs; ++i) {
    if (args[i].tag != MLG_EXT_TENSOR || !args[i].as.tensor)
      return fail(error, "Tensor operator expects input Tensor");
    inputs.push_back(*args[i].as.tensor);
  }
  if (args[count - 1].tag != MLG_EXT_MUT_TENSOR || !args[count - 1].as.tensor)
    return fail(error, "Tensor operator expects output Tensor");
  MLGTensorApplyRequest r{};
  r.struct_size = sizeof(r);
  r.operation = Op;
  r.input_count = Inputs;
  r.inputs = inputs.data();
  r.output = *args[count - 1].as.tensor;
  r.device = MLG_TENSOR_CPU;
  unsigned location = Inputs;
  if constexpr (Op == MLG_TENSOR_APPLY_RMS_NORM) {
    if (count != 6 || args[2].tag != MLG_EXT_F64)
      return fail(error, "RMSNorm arguments");
    r.reals[0] = args[2].as.f64;
    location = 3;
  }
  if constexpr (Op == MLG_TENSOR_APPLY_ROPE) {
    if (count != 4 || args[1].tag != MLG_EXT_I64 || args[2].tag != MLG_EXT_F64)
      return fail(error, "RoPE arguments");
    r.integers[0] = args[1].as.i64;
    r.reals[0] = args[2].as.f64;
  } else if constexpr (Op == MLG_TENSOR_APPLY_COPY_ROWS) {
    if (count != 3 || args[1].tag != MLG_EXT_I64)
      return fail(error, "copy_rows arguments");
    r.integers[0] = args[1].as.i64;
  } else {
    if constexpr (Op == MLG_TENSOR_APPLY_SDPA) {
      if (count != 8 || args[3].tag != MLG_EXT_I64 ||
          args[4].tag != MLG_EXT_BOOL)
        return fail(error, "attention arguments");
      r.integers[0] = args[3].as.i64;
      r.integers[1] = args[4].as.boolean;
      location = 5;
    }
    if (count != location + 3 || args[location].tag != MLG_EXT_I64 ||
        args[location + 1].tag != MLG_EXT_I64 || args[location].as.i64 < 0 ||
        args[location].as.i64 > 2 || args[location + 1].as.i64 < 0 ||
        args[location + 1].as.i64 > INT_MAX)
      return fail(error, "invalid Tensor operator device");
    r.device = args[location].as.i64;
    r.device_index = args[location + 1].as.i64;
  }
  MLGTensorError failure{};
  if (mulang_tensor_backend_v1()->apply(&r, &failure))
    return fail(error, failure.message);
  out->tag = MLG_EXT_UNIT;
  return true;
}
const MLGExtFunctionDecl functions[] = {
    {"_load", 5, MLG_EXT_I64, load_tags, packed<MLG_PACKED_LOAD>,
     "Load immutable packed F32 matrix."},
    {"_linear", 3, MLG_EXT_UNIT, handle_tensor_out, packed<MLG_PACKED_LINEAR>,
     "Prepacked linear without bias."},
    {"_embedding", 3, MLG_EXT_UNIT, handle_tensor_out,
     packed<MLG_PACKED_GATHER>, "Gather immutable matrix rows."},
    {"_read", 2, MLG_EXT_UNIT, read_tags, packed<MLG_PACKED_VECTOR>,
     "Read F32 values into a Tensor."},
    {"_release", 1, MLG_EXT_UNIT, handle_tags, packed<MLG_PACKED_RELEASE>,
     "Release a packed tensor."},
    {"_rms_norm", 6, MLG_EXT_UNIT, norm_tags,
     kernel<MLG_TENSOR_APPLY_RMS_NORM, 2>, "Last-dimension RMSNorm."},
    {"_silu", 4, MLG_EXT_UNIT, unary_tags, kernel<MLG_TENSOR_APPLY_SILU, 1>,
     "SiLU activation."},
    {"_multiply", 5, MLG_EXT_UNIT, binary_tags,
     kernel<MLG_TENSOR_APPLY_MULTIPLY, 2>, "Elementwise multiply."},
    {"_rope", 4, MLG_EXT_UNIT, rope_tags, kernel<MLG_TENSOR_APPLY_ROPE, 1>,
     "Split-half rotary position encoding."},
    {"_copy_rows", 3, MLG_EXT_UNIT, copy_tags,
     kernel<MLG_TENSOR_APPLY_COPY_ROWS, 1>, "Copy token rows into KV cache."},
    {"_attention", 8, MLG_EXT_UNIT, attention_tags,
     kernel<MLG_TENSOR_APPLY_SDPA, 3>,
     "Grouped-query scaled dot-product attention."}};
const MLGExtModule module{MLG_EXT_ABI_VERSION, "std.tensor.ops", functions,
                          sizeof(functions) / sizeof(functions[0])};
} // namespace
extern "C" const MLGExtModule *mulang_ext_init_v1() { return &module; }
