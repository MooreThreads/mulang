#include <musa_runtime.h>
#include <cmath>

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
    const float v66 = x[i];
    const float ot_value = v66 * v66;
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void log_one_plus_kernel(
    const float* x,
    float* ot,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v76 = x[i];
    const float ot_value = log1pf(v76);
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void manual_square_log1p_kernel(
    const float* x,
    float* ot,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v86 = x[i];
    const float temp_value = v86 * v86;
    const float ot_value = log1pf(temp_value);
    ot[i] = ot_value;
  }
  return;
}
extern "C" __global__ void fused_square_log1p_kernel(
    const float* x,
    float* ot_1,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v97 = x[i];
    const float ot_value = v97 * v97;
    const float ot_1_value = log1pf(ot_value);
    ot_1[i] = ot_1_value;
  }
  return;
}
