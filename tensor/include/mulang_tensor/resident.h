#ifndef MULANG_TENSOR_RESIDENT_H
#define MULANG_TENSOR_RESIDENT_H
#include "backend.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Explicit, synchronized tensor regions. Every result belongs to request.arena.
 * Closing a region invalidates its handles and releases its owned allocations;
 * views in other regions retain shared storage. Device operations are ordered
 * on one stream. Host upload data is copied before returning. Downloads,
 * argmax and synchronize wait for completion. No VM pointers are retained. */
enum MLGTensorResidentOp {
  MLG_RESIDENT_OPEN = 0,
  MLG_RESIDENT_CLOSE,
  MLG_RESIDENT_UPLOAD,
  MLG_RESIDENT_DOWNLOAD,
  MLG_RESIDENT_EMPTY,
  MLG_RESIDENT_RESHAPE,
  MLG_RESIDENT_SLICE_ROWS,
  MLG_RESIDENT_LINEAR,
  MLG_RESIDENT_EMBEDDING,
  MLG_RESIDENT_RMS_NORM,
  MLG_RESIDENT_SILU,
  MLG_RESIDENT_MULTIPLY,
  MLG_RESIDENT_ADD,
  MLG_RESIDENT_ROPE,
  MLG_RESIDENT_COPY_ROWS,
  MLG_RESIDENT_SDPA,
  MLG_RESIDENT_ARGMAX,
  MLG_RESIDENT_SYNCHRONIZE,
  MLG_RESIDENT_DEVICE_KIND,
  MLG_RESIDENT_DEVICE_INDEX,
  MLG_RESIDENT_RETAIN,
  MLG_RESIDENT_CONV2D,
  MLG_RESIDENT_AFFINE,
  MLG_RESIDENT_RELU,
  MLG_RESIDENT_TANH,
  MLG_RESIDENT_SOFTMAX,
  MLG_RESIDENT_BATCH_NORM
};
typedef struct MLGTensorResidentRequest {
  uint32_t struct_size, operation, device;
  int32_t device_index;
  uint64_t arena, inputs[3], weight;
  const MLGTensorView *host;
  uint32_t rank;
  const int64_t *shape;
  int64_t integers[2];
  double reals[2];
} MLGTensorResidentRequest;
typedef struct MLGTensorResidentStats {
  uint32_t struct_size;
  uint64_t host_to_device_bytes, device_to_host_bytes, device_to_device_bytes;
  uint64_t synchronizations, active_bytes, peak_bytes;
} MLGTensorResidentStats;
typedef struct MLGTensorResidentInfo {
  uint32_t struct_size, device;
  int32_t device_index;
  uint64_t region, storage, bytes;
} MLGTensorResidentInfo;
typedef struct MLGTensorResidentV1 {
  uint32_t struct_size;
  uint32_t (*execute)(const MLGTensorResidentRequest *, int64_t *,
                      MLGTensorError *);
  uint32_t (*stats)(uint64_t, MLGTensorResidentStats *, MLGTensorError *);
  uint32_t (*info)(uint64_t, MLGTensorResidentInfo *, MLGTensorError *);
  uint32_t (*pin)(uint64_t, void **, MLGTensorError *);
  void (*unpin)(void *);
  uint32_t (*freeze)(uint64_t, MLGTensorError *);
  void (*close_deferred)(uint64_t);
  void (*release_value)(uint64_t);
} MLGTensorResidentV1;
#ifdef __cplusplus
}
#endif
#endif
