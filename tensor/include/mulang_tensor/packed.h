#ifndef MULANG_TENSOR_PACKED_H
#define MULANG_TENSOR_PACKED_H
#include "backend.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Immutable F32 matrices. Handles belong to their creating thread and must be
 * released. CPU matrices are memory-mapped; GPU matrices are uploaded once.
 * No VM pointers or borrowed payload survive execute. */
enum MLGTensorPackedOp {
  MLG_PACKED_LOAD = 0,
  MLG_PACKED_LINEAR,
  MLG_PACKED_GATHER,
  MLG_PACKED_VECTOR,
  MLG_PACKED_RELEASE
};
typedef struct MLGTensorPackedRequest {
  uint32_t struct_size, operation, device;
  int32_t device_index;
  uint64_t handle;
  const char *path;
  uint64_t path_size;
  int64_t rows, columns;
  const MLGTensorView *input;
  const MLGTensorView *output;
} MLGTensorPackedRequest;
typedef struct MLGTensorPackedV1 {
  uint32_t struct_size;
  uint32_t (*execute)(const MLGTensorPackedRequest *, uint64_t *handle,
                      MLGTensorError *);
} MLGTensorPackedV1;
#ifdef __cplusplus
}
#endif
#endif
