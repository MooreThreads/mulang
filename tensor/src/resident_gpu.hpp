#pragma once
#include "mulang_tensor/resident.h"
// Private GPU-only descriptors. Never pass a device pointer in MLGTensorView.
namespace mulang_tensor {
constexpr unsigned resident_max_rank = 8;
struct ResidentDeviceView {
  float *data = nullptr;
  uint32_t rank = 0;
  int64_t dims[resident_max_rank]{}, strides[resident_max_rank]{};
  uint64_t offset = 0;
};
struct ResidentGpuV1 {
  uint32_t struct_size;
  uint32_t (*open)(int32_t, void **, MLGTensorError *);
  void (*close)(void *);
  uint32_t (*allocate)(void *, uint64_t, bool, void **, float **,
                       MLGTensorError *);
  void (*release)(void *);
  uint32_t (*transfer)(void *, uint32_t, const ResidentDeviceView *,
                       const MLGTensorView *, MLGTensorError *);
  uint32_t (*run)(void *, uint32_t, uint32_t, const ResidentDeviceView *,
                  const ResidentDeviceView *, const ResidentDeviceView *,
                  const int64_t *, const double *, int64_t *, MLGTensorError *);
  uint32_t (*synchronize)(void *, MLGTensorError *);
  void (*stats)(void *, MLGTensorResidentStats *);
};
} // namespace mulang_tensor
