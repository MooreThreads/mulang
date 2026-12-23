#include <musa_runtime.h>
#include <cmath>

extern "C" __global__ void affine_kernel(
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
    const float v1_value = static_cast<float>(1.5);
    const float v2_value = v75 * v1_value;
    const float v3_value = static_cast<float>(0.25);
    const float ot_value = v2_value - v3_value;
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void square_kernel(
    const float* x,
    float* ot,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v88 = x[i];
    const float ot_value = v88 * v88;
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void manual_affine_square_kernel(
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
    const float v30_value = static_cast<float>(1.5);
    const float v31_value = v98 * v30_value;
    const float v32_value = static_cast<float>(0.25);
    const float temp_value = v31_value - v32_value;
    const float ot_value = temp_value * temp_value;
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void fused_affine_square_kernel(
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
    const float v1_value = static_cast<float>(1.5);
    const float v2_value = v112 * v1_value;
    const float v3_value = static_cast<float>(0.25);
    const float ot_value = v2_value - v3_value;
    const float ot_1_value = ot_value * ot_value;
    ot_1[i] = ot_1_value;
  }
  return;
}
