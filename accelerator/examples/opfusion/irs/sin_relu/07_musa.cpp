#include <musa_runtime.h>
#include <cmath>
#include <cstddef>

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

extern "C" int mulang_device_launch(const void* const* host_buffers, int n) {
  if (!host_buffers || n < 0) return 1;
  if (n == 0) return 0;
  const float* host_0 = static_cast<const float*>(const_cast<void*>(host_buffers[0]));
  float* device_0 = nullptr;
  float* host_1 = static_cast<float*>(const_cast<void*>(host_buffers[1]));
  float* device_1 = nullptr;
  auto cleanup = [&]() {
    if (device_0) musaFree(device_0);
    if (device_1) musaFree(device_1);
  };
  if (musaMalloc(&device_0, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMalloc(&device_1, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMemcpy(device_0, host_0, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyHostToDevice) != musaSuccess) { cleanup(); return 3; }
  fused_sin_relu_kernel<<<1 + (n - 1) / 128, 128>>> (device_0, device_1, n);
  if (musaDeviceSynchronize() != musaSuccess) { cleanup(); return 4; }
  if (musaMemcpy(host_1, device_1, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyDeviceToHost) != musaSuccess) { cleanup(); return 5; }
  cleanup();
  return 0;
}
