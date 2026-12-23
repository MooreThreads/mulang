#pragma once
#include "mulang_tensor/backend.h"
#include "mulang_tensor/packed.h"
#include "mulang_tensor/resident.h"
#include <cstddef>
#include <memory>
#include <stdexcept>

namespace mulang_tensor {
struct DeviceUnavailable : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// Host-backed synchronous offload. Returns false only for AUTO/CPU fallback;
// explicit GPU requests throw on unavailability or unsupported execution.
bool gpu_candidate(uint32_t device, int32_t index, size_t m, size_t n,
                   size_t k);
bool gpu_gemm(uint32_t device, int32_t index, uint32_t dtype, size_t m,
              size_t n, size_t k, const void *a, const void *b, void *c);
void validate_device(uint32_t device, int32_t index, bool gpu_operation);
const MLGTensorRuntimeV1 *runtime_api();
const MLGTensorPackedV1 *packed_api();
const MLGTensorResidentV1 *resident_api();
struct PackedMatrixView {
  std::shared_ptr<void> owner;
  const float *data;
  int64_t rows, columns;
  uint32_t device;
  int32_t index;
};
PackedMatrixView packed_matrix_view(uint64_t handle);
void transformer_apply(const MLGTensorApplyRequest &request);
void validate_view(const MLGTensorView &value);
} // namespace mulang_tensor
