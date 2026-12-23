#include "mulang_tensor/resident.h"
#include "mulang_vm/external_abi.h"
#include <climits>
#include <stdexcept>
#include <string>
namespace {
thread_local std::string message;
using Tag = MLGExtValueTag;
int64_t integer(const MLGExtValue *a, unsigned i) {
  if (a[i].tag != MLG_EXT_I64)
    throw std::invalid_argument("resident argument must be Int");
  return a[i].as.i64;
}
bool boolean(const MLGExtValue *a, unsigned i) {
  if (a[i].tag != MLG_EXT_BOOL)
    throw std::invalid_argument("resident argument must be Bool");
  return a[i].as.boolean;
}
double real(const MLGExtValue *a, unsigned i) {
  if (a[i].tag != MLG_EXT_F64)
    throw std::invalid_argument("resident argument must be Double");
  return a[i].as.f64;
}
const MLGTensorView *tensor(const MLGExtValue *a, unsigned i,
                            bool write = false) {
  if (a[i].tag != (write ? MLG_EXT_MUT_TENSOR : MLG_EXT_TENSOR) ||
      !a[i].as.tensor)
    throw std::invalid_argument(
        "resident argument must be a borrowed Host Tensor");
  return a[i].as.tensor;
}
const MLGTensorResidentV1 *api() {
  auto *p = mulang_tensor_backend_v1();
  if (p->struct_size < sizeof(*p) || !p->resident)
    throw std::runtime_error("resident Tensor ABI unavailable");
  return p->resident;
}
template <unsigned Op, unsigned Arity>
bool call(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
          MLGExtError *error) {
  try {
    if (count != Arity)
      throw std::invalid_argument("resident argument count mismatch");
    MLGTensorResidentRequest r{};
    r.struct_size = sizeof(r);
    r.operation = Op;
    if constexpr (Op == MLG_RESIDENT_OPEN) {
      auto kind = integer(args, 0), index = integer(args, 1);
      if (kind < 0 || kind > 2 || index < 0 || index > INT_MAX)
        throw std::invalid_argument("resident device invalid");
      r.device = kind;
      r.device_index = index;
      r.integers[0] = boolean(args, 2);
    } else {
      r.arena = integer(args, 0);
      if constexpr (Op == MLG_RESIDENT_UPLOAD)
        r.host = tensor(args, 1);
      else if constexpr (Op == MLG_RESIDENT_EMPTY ||
                         Op == MLG_RESIDENT_RESHAPE) {
        unsigned index = 1;
        if constexpr (Op == MLG_RESIDENT_RESHAPE) {
          r.inputs[0] = integer(args, 1);
          index = 2;
        }
        auto *witness = tensor(args, index);
        if (witness->dtype != MLG_TENSOR_F32 || witness->rank < 1 ||
            witness->dims[0] != 0)
          throw std::invalid_argument("invalid resident shape witness");
        r.rank = witness->rank - 1;
        r.shape = witness->dims + 1;
        if constexpr (Op == MLG_RESIDENT_EMPTY)
          r.integers[0] = boolean(args, 2);
      } else if constexpr (Op == MLG_RESIDENT_LINEAR) {
        r.weight = integer(args, 1);
        r.inputs[0] = integer(args, 2);
      } else if constexpr (Op == MLG_RESIDENT_EMBEDDING) {
        r.weight = integer(args, 1);
        r.host = tensor(args, 2);
      } else if constexpr (Arity >= 2) {
        r.inputs[0] = integer(args, 1);
        if constexpr (Op == MLG_RESIDENT_DOWNLOAD)
          r.host = tensor(args, 2, true);
        else if constexpr (Op == MLG_RESIDENT_SLICE_ROWS) {
          r.integers[0] = integer(args, 2);
          r.integers[1] = integer(args, 3);
        } else if constexpr (Op == MLG_RESIDENT_RMS_NORM || Op == MLG_RESIDENT_BATCH_NORM) {
          r.inputs[1] = integer(args, 2);
          r.reals[0] = real(args, 3);
        } else if constexpr (Op == MLG_RESIDENT_ROPE) {
          r.integers[0] = integer(args, 2);
          r.reals[0] = real(args, 3);
        } else if constexpr (Op == MLG_RESIDENT_ADD ||
                             Op == MLG_RESIDENT_MULTIPLY)
          r.inputs[1] = integer(args, 2);
        else if constexpr (Op == MLG_RESIDENT_CONV2D || Op == MLG_RESIDENT_AFFINE) {
          r.inputs[1] = integer(args, 2);
          r.inputs[2] = integer(args, 3);
          if constexpr (Op == MLG_RESIDENT_CONV2D)
            r.integers[0] = integer(args, 4);
        }
        else if constexpr (Op == MLG_RESIDENT_COPY_ROWS) {
          r.inputs[1] = integer(args, 2);
          r.integers[0] = integer(args, 3);
        } else if constexpr (Op == MLG_RESIDENT_SDPA) {
          r.inputs[1] = integer(args, 2);
          r.inputs[2] = integer(args, 3);
          r.integers[0] = integer(args, 4);
          r.integers[1] = boolean(args, 5);
        }
      }
    }
    MLGTensorError failure{};
    int64_t value = 0;
    if (api()->execute(&r, &value, &failure))
      throw std::runtime_error(failure.message);
    if constexpr (Op == MLG_RESIDENT_CLOSE || Op == MLG_RESIDENT_DOWNLOAD ||
                  Op == MLG_RESIDENT_COPY_ROWS ||
                  Op == MLG_RESIDENT_SYNCHRONIZE)
      out->tag = MLG_EXT_UNIT;
    else {
      out->tag = MLG_EXT_I64;
      out->as.i64 = value;
    }
    return true;
  } catch (const std::exception &e) {
    message = e.what();
    error->message = message.c_str();
    return false;
  }
}
bool stats(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
           MLGExtError *error) {
  try {
    if (count != 2)
      throw std::invalid_argument("resident stats arguments");
    auto field = integer(args, 1);
    MLGTensorResidentStats result{};
    result.struct_size = sizeof(result);
    MLGTensorError failure{};
    if (api()->stats(integer(args, 0), &result, &failure))
      throw std::runtime_error(failure.message);
    uint64_t values[]{
        result.host_to_device_bytes,   result.device_to_host_bytes,
        result.device_to_device_bytes, result.synchronizations,
        result.active_bytes,           result.peak_bytes};
    if (field < 0 || field > 5 || values[field] > INT64_MAX)
      throw std::invalid_argument("resident stats field invalid");
    out->tag = MLG_EXT_I64;
    out->as.i64 = values[field];
    return true;
  } catch (const std::exception &e) {
    message = e.what();
    error->message = message.c_str();
    return false;
  }
}
const Tag i[] = {MLG_EXT_I64}, ii[] = {MLG_EXT_I64, MLG_EXT_I64},
          iii[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64},
          iiii[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64},
          iiiii[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64},
          iib[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_BOOL},
          it[] = {MLG_EXT_I64, MLG_EXT_TENSOR},
          itm[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_MUT_TENSOR},
          itb[] = {MLG_EXT_I64, MLG_EXT_TENSOR, MLG_EXT_BOOL},
          iit[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_TENSOR},
          iiid[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_F64},
          iiiiib[] = {MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_I64,
                      MLG_EXT_I64, MLG_EXT_I64, MLG_EXT_BOOL};
const MLGExtFunctionDecl functions[] = {
    {"_open", 3, MLG_EXT_I64, iib, call<MLG_RESIDENT_OPEN, 3>,
     "Open tensor region."},
    {"_close", 1, MLG_EXT_UNIT, i, call<MLG_RESIDENT_CLOSE, 1>,
     "Synchronize and release a region."},
    {"_kind", 1, MLG_EXT_I64, i, call<MLG_RESIDENT_DEVICE_KIND, 1>,
     "Region device kind."},
    {"_index", 1, MLG_EXT_I64, i, call<MLG_RESIDENT_DEVICE_INDEX, 1>,
     "Region device index."},
    {"_upload", 2, MLG_EXT_I64, it, call<MLG_RESIDENT_UPLOAD, 2>,
     "Copy Host values into region."},
    {"_download", 3, MLG_EXT_UNIT, itm, call<MLG_RESIDENT_DOWNLOAD, 3>,
     "Copy region values to Host."},
    {"_allocate", 3, MLG_EXT_I64, itb, call<MLG_RESIDENT_EMPTY, 3>,
     "Allocate region tensor."},
    {"_reshape", 3, MLG_EXT_I64, iit, call<MLG_RESIDENT_RESHAPE, 3>,
     "Create shared-storage reshape."},
    {"_retain", 2, MLG_EXT_I64, ii, call<MLG_RESIDENT_RETAIN, 2>,
     "Retain shared storage in another region."},
    {"_slice", 4, MLG_EXT_I64, iiii, call<MLG_RESIDENT_SLICE_ROWS, 4>,
     "Create shared-storage row slice."},
    {"_linear", 3, MLG_EXT_I64, iii, call<MLG_RESIDENT_LINEAR, 3>,
     "Packed linear."},
    {"_embedding", 3, MLG_EXT_I64, iit, call<MLG_RESIDENT_EMBEDDING, 3>,
     "Embedding from token IDs."},
    {"_norm", 4, MLG_EXT_I64, iiid, call<MLG_RESIDENT_RMS_NORM, 4>, "RMSNorm."},
    {"_batch_norm", 4, MLG_EXT_I64, iiid, call<MLG_RESIDENT_BATCH_NORM, 4>, "Inference batch normalization."},
    {"_silu", 2, MLG_EXT_I64, ii, call<MLG_RESIDENT_SILU, 2>, "SiLU."},
    {"_relu", 2, MLG_EXT_I64, ii, call<MLG_RESIDENT_RELU, 2>, "ReLU."},
    {"_tanh", 2, MLG_EXT_I64, ii, call<MLG_RESIDENT_TANH, 2>, "Tanh."},
    {"_softmax", 2, MLG_EXT_I64, ii, call<MLG_RESIDENT_SOFTMAX, 2>, "Row softmax."},
    {"_conv2d", 5, MLG_EXT_I64, iiiii, call<MLG_RESIDENT_CONV2D, 5>, "NCHW convolution with bias."},
    {"_affine", 4, MLG_EXT_I64, iiii, call<MLG_RESIDENT_AFFINE, 4>, "Resident weight linear with bias."},
    {"_multiply", 3, MLG_EXT_I64, iii, call<MLG_RESIDENT_MULTIPLY, 3>,
     "Elementwise multiply."},
    {"_add", 3, MLG_EXT_I64, iii, call<MLG_RESIDENT_ADD, 3>,
     "Elementwise add."},
    {"_rope", 4, MLG_EXT_I64, iiid, call<MLG_RESIDENT_ROPE, 4>,
     "Rotary position encoding."},
    {"_copy_rows", 4, MLG_EXT_UNIT, iiii, call<MLG_RESIDENT_COPY_ROWS, 4>,
     "Generic row update."},
    {"_attention", 6, MLG_EXT_I64, iiiiib, call<MLG_RESIDENT_SDPA, 6>,
     "Grouped-query attention."},
    {"_argmax", 2, MLG_EXT_I64, ii, call<MLG_RESIDENT_ARGMAX, 2>,
     "Read scalar argmax."},
    {"_sync", 1, MLG_EXT_UNIT, i, call<MLG_RESIDENT_SYNCHRONIZE, 1>,
     "Wait for region device work."},
    {"_stats", 2, MLG_EXT_I64, ii, stats, "Transfer and allocation counters."}};
const MLGExtModule module{MLG_EXT_ABI_VERSION, "std.tensor.resident", functions,
                          sizeof(functions) / sizeof(functions[0])};
} // namespace
extern "C" const MLGExtModule *mulang_ext_init_v1() { return &module; }
