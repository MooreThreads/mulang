#ifndef MULANG_TENSOR_CHECKPOINT_H
#define MULANG_TENSOR_CHECKPOINT_H
#include "backend.h"
#ifdef __cplusplus
extern "C" {
#endif
enum MLGCheckpointOp {
  MLG_CHECKPOINT_SNAPSHOT = 0,
  MLG_CHECKPOINT_VALIDATE,
  MLG_CHECKPOINT_COPY,
  MLG_CHECKPOINT_COUNT,
  MLG_CHECKPOINT_NAME,
  MLG_CHECKPOINT_TENSOR,
  MLG_CHECKPOINT_SAVE,
  MLG_CHECKPOINT_LOAD
};
typedef struct MLGCheckpointRequest {
  uint32_t struct_size, operation;
  const MLGTensorView *tensor;
  const char *data;
  uint64_t data_size;
  const char *path;
  uint64_t path_size;
  int64_t index;
} MLGCheckpointRequest;
typedef struct MLGCheckpointResult MLGCheckpointResult;
typedef struct MLGCheckpointInfo {
  const char *data;
  uint64_t size;
  int64_t integer;
} MLGCheckpointInfo;
/* All inputs are borrowed until execute returns. COPY alone mutates tensor
 * data, after complete validation/staging. Results are owned until release. */
typedef struct MLGTensorCheckpointV1 {
  uint32_t struct_size;
  uint32_t (*execute)(const MLGCheckpointRequest *, MLGCheckpointResult **,
                      MLGTensorError *);
  const MLGCheckpointInfo *(*info)(const MLGCheckpointResult *);
  void (*release)(MLGCheckpointResult *);
} MLGTensorCheckpointV1;
#ifdef __cplusplus
}
#endif
#endif
