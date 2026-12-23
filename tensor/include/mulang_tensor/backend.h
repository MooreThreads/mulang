#ifndef MULANG_TENSOR_BACKEND_H
#define MULANG_TENSOR_BACKEND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MLG_TENSOR_ABI_VERSION 1u
#define MLG_TENSOR_CAP_HOST_CPU UINT64_C(1)

enum MLGTensorDType {
  MLG_TENSOR_F32 = 0, MLG_TENSOR_F64 = 1,
  MLG_TENSOR_I64 = 2, MLG_TENSOR_BOOL = 3
};
enum MLGTensorDevice { MLG_TENSOR_AUTO = 0, MLG_TENSOR_CPU = 1, MLG_TENSOR_GPU = 2 };
enum MLGTensorStatus {
  MLG_TENSOR_OK = 0, MLG_TENSOR_INVALID = 1, MLG_TENSOR_UNSUPPORTED = 2,
  MLG_TENSOR_NO_MEMORY = 3, MLG_TENSOR_INTERNAL = 4
};
enum MLGTensorOp {
  MLG_TENSOR_ZEROS = 0, MLG_TENSOR_ONES, MLG_TENSOR_FULL, MLG_TENSOR_FROM_ARRAY,
  MLG_TENSOR_RESHAPE, MLG_TENSOR_ASSERT_SHAPE, MLG_TENSOR_COPY,
  MLG_TENSOR_TRANSPOSE, MLG_TENSOR_GET, MLG_TENSOR_SET,
  MLG_TENSOR_MATMUL, MLG_TENSOR_ADD_BIAS, MLG_TENSOR_SIGMOID,
  MLG_TENSOR_SIGMOID_BACKWARD, MLG_TENSOR_SUM_ROWS, MLG_TENSOR_SOFTMAX,
  MLG_TENSOR_CROSS_ENTROPY, MLG_TENSOR_SOFTMAX_GRADIENT, MLG_TENSOR_CORRECT_COUNT,
  MLG_TENSOR_SGD_STEP, MLG_TENSOR_FILL_UNIFORM, MLG_TENSOR_SLICE_ROWS,
  MLG_TENSOR_GATHER_ROWS, MLG_TENSOR_SET_ROW, MLG_TENSOR_FILL_NORMAL,
  MLG_TENSOR_ADD, MLG_TENSOR_FILL_XAVIER_UNIFORM, MLG_TENSOR_ARGMAX,
  MLG_TENSOR_SUM, MLG_TENSOR_MEAN, MLG_TENSOR_CROSS_ENTROPY_TENSOR, MLG_TENSOR_VJP
};
enum MLGTensorResultKind {
  MLG_TENSOR_VALUE = 0, MLG_TENSOR_VIEW, MLG_TENSOR_REAL,
  MLG_TENSOR_INTEGER, MLG_TENSOR_UNIT
};

/* Host memory only. Offsets/strides/storage_elements are in elements, never
 * bytes. Arguments and metadata are borrowed ONLY until execute returns.
 * Inputs are read-only except input 0 for construction/SET/SET_ROW/random fills/SGD_STEP
 * and input 2 (velocity) for SGD_STEP. No VM object/Heap handles cross this ABI. */
typedef struct MLGTensorView {
  uint32_t dtype;
  uint32_t rank;
  const int64_t* dims;
  const int64_t* strides;
  uint64_t offset;
  uint64_t storage_elements;
  void* data;
} MLGTensorView;

typedef struct MLGTensorRequest {
  uint32_t struct_size;
  uint32_t operation;
  uint32_t device;              /* Execution preference, not pointer location. */
  int32_t device_index;
  uint32_t input_count;
  uint32_t output_dtype;        /* Reshape / assert_shape. */
  MLGTensorView inputs[3];
  uint32_t shape_rank;
  const int64_t* shape;
  const int64_t* indices;       /* GET/SET indices, labels, gather rows; VJP slice [start,count]. */
  uint64_t index_count;
  int64_t integers[2];          /* Random seed; slice start/count; set_row row; VJP primal op/edge. */
  double reals[2];              /* Uniform low/high; normal mean/std; SGD rate/momentum. */
} MLGTensorRequest;

/* Functional inference kernels write a caller-owned Tensor. Every input is
 * read-only; output writes are staged and committed only after full validation.
 * Descriptors and buffers are borrowed only for this call. */
enum MLGTensorApplyOp {
  MLG_TENSOR_APPLY_CONV2D = 0, MLG_TENSOR_APPLY_BATCH_NORM,
  MLG_TENSOR_APPLY_RELU, MLG_TENSOR_APPLY_TANH, MLG_TENSOR_APPLY_LOG_SOFTMAX,
  MLG_TENSOR_APPLY_MATMUL, MLG_TENSOR_APPLY_RMS_NORM, MLG_TENSOR_APPLY_SILU,
  MLG_TENSOR_APPLY_MULTIPLY, MLG_TENSOR_APPLY_ROPE, MLG_TENSOR_APPLY_SDPA, MLG_TENSOR_APPLY_COPY_ROWS
};
typedef struct MLGTensorApplyRequest {
  uint32_t struct_size;
  uint32_t operation;
  uint32_t device;
  int32_t device_index;
  uint32_t input_count;
  const MLGTensorView* inputs;
  MLGTensorView output;
  int64_t integers[2];          /* conv2d symmetric padding, stride is one. */
  double reals[2];              /* batch norm epsilon. */
} MLGTensorApplyRequest;

typedef struct MLGTensorError { char message[512]; } MLGTensorError;
typedef struct MLGTensorResult MLGTensorResult;
struct MLGTensorCheckpointV1;
struct MLGTensorPackedV1;
struct MLGTensorResidentV1;

/* VALUE owns independent contiguous data. VIEW owns metadata only and refers
 * to request input 0's storage; tensor.data is NULL for VIEW. REAL/INTEGER/UNIT
 * have no Tensor payload. This info and its bytes last until release(result).
 * Mutators validate/stage the complete update before writing borrowed inputs. */
typedef struct MLGTensorResultInfo {
  uint32_t kind;
  uint32_t device;              /* Actual execution device. */
  MLGTensorView tensor;
  double real;
  int64_t integer;
} MLGTensorResultInfo;

/* Runtime discovery never requires a GPU to be present. Names/status remain
 * valid for the process lifetime. GEMM count includes matrix-vector
 * specializations and reports successful GPU matrix-product dispatches. */
typedef struct MLGTensorRuntimeV1 {
  uint32_t struct_size;
  int32_t (*gpu_count)(void);
  const char* (*gpu_name)(int32_t index);
  const char* (*status)(void);
  uint64_t (*gpu_gemm_calls)(void);
} MLGTensorRuntimeV1;

typedef struct MLGTensorBackendV1 {
  uint32_t abi_version;
  uint32_t struct_size;
  const char* name;
  uint64_t capabilities;
  uint32_t (*layout)(uint32_t rank, const int64_t* dims, int64_t* strides,
                     uint64_t* elements, MLGTensorError* error);
  uint32_t (*execute)(const MLGTensorRequest* request, MLGTensorResult** result,
                      MLGTensorError* error);
  const MLGTensorResultInfo* (*result_info)(const MLGTensorResult* result);
  void (*release)(MLGTensorResult* result);
  const struct MLGTensorCheckpointV1* checkpoint;
  uint32_t (*apply)(const MLGTensorApplyRequest* request, MLGTensorError* error);
  const MLGTensorRuntimeV1* runtime;
  const struct MLGTensorPackedV1* packed;
  const struct MLGTensorResidentV1* resident;
} MLGTensorBackendV1;

#if defined(_WIN32)
# if defined(MLG_TENSOR_BUILD)
#  define MLG_TENSOR_EXPORT __declspec(dllexport)
# else
#  define MLG_TENSOR_EXPORT __declspec(dllimport)
# endif
#else
# define MLG_TENSOR_EXPORT __attribute__((visibility("default")))
#endif

MLG_TENSOR_EXPORT const MLGTensorBackendV1* mulang_tensor_backend_v1(void);

#ifdef __cplusplus
}
#endif
#endif
