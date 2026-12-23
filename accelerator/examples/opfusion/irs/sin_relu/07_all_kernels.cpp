#include <musa_runtime.h>
#include <cmath>

extern "C" __global__ void wave_kernel(
    const float* x,
    float* ot,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v75 = x[i];
    const float ot_value = sinf(v75);
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void positive_kernel(
    const float* x,
    float* ot,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v85 = x[i];
    const float v14_value = static_cast<float>(0.0);
    const bool v15_value = v85 > v14_value;
    float ot_value;
    if (v15_value) {
      ot_value = v85;
    } else {
      const float v17_value = static_cast<float>(0.0);
      ot_value = v17_value;
    }
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void manual_sin_relu_kernel(
    const float* x,
    float* ot,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v98 = x[i];
    const float temp_value = sinf(v98);
    const float v31_value = static_cast<float>(0.0);
    const bool v32_value = temp_value > v31_value;
    float ot_value;
    if (v32_value) {
      ot_value = temp_value;
    } else {
      const float v34_value = static_cast<float>(0.0);
      ot_value = v34_value;
    }
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void fused_sin_relu_kernel(
    const float* x,
    float* ot_1,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v112 = x[i];
    const float ot_value = sinf(v112);
    const float v14_value = static_cast<float>(0.0);
    const bool v15_value = ot_value > v14_value;
    float ot_1_value;
    if (v15_value) {
      ot_1_value = ot_value;
    } else {
      const float v17_value = static_cast<float>(0.0);
      ot_1_value = v17_value;
    }
    ot_1[i] = ot_1_value;
  }
  return;
}
