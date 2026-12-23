#include <musa_runtime.h>
#include <cmath>
#include <cstddef>

extern "C" __global__ void add_kernel(
    const float* x,
    const float* y,
    float* out,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v196 = x[i];
    const float v197 = y[i];
    const float out_value = v196 + v197;
    out[i] = out_value;
  }
  return;
}
extern "C" __global__ void shift_kernel(
    const float* x,
    float* out,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v207 = x[i];
    const float v17_value = static_cast<float>(1.0);
    const float out_value = v207 + v17_value;
    out[i] = out_value;
  }
  return;
}
extern "C" __global__ void square_kernel(
    const float* x,
    float* out,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v218 = x[i];
    const float out_value = v218 * v218;
    out[i] = out_value;
  }
  return;
}
extern "C" __global__ void identity_kernel(
    const float* x,
    float* x_out,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v228 = x[i];
    x_out[i] = v228;
  }
  return;
}
extern "C" __global__ void add__dsae_55_17_kernel(
    const float* x,
    const float* y,
    float* out,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v238 = x[i];
    const float v239 = y[i];
    const float out_value = v238 + v239;
    out[i] = out_value;
  }
  return;
}
extern "C" __global__ void square__dsae_56_20_kernel(
    const float* x,
    const float* y,
    float* out,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v250 = x[i];
    const float v251 = y[i];
    const float v73_value = v250 + v251;
    const float out_value = v73_value * v73_value;
    out[i] = out_value;
  }
  return;
}
extern "C" __global__ void identity__dsae_57_21_kernel(
    const float* x,
    float* out,
    int N) {
  const int tile = static_cast<int>(blockIdx.x);
  const int lane = static_cast<int>(threadIdx.x);
  const int block = 128;
  const int i = tile * block + lane;
  const bool valid = i < N;
  if (valid) {
    const float v262 = x[i];
    const float v89_value = static_cast<float>(3);
    const float out_value = v262 + v89_value;
    out[i] = out_value;
  }
  return;
}

extern "C" int mulang_device_launch_add_kernel(const void* const* host_buffers, int n) {
  if (!host_buffers || n < 0) return 1;
  if (n == 0) return 0;
  const float* host_0 = static_cast<const float*>(const_cast<void*>(host_buffers[0]));
  float* device_0 = nullptr;
  const float* host_1 = static_cast<const float*>(const_cast<void*>(host_buffers[1]));
  float* device_1 = nullptr;
  float* host_2 = static_cast<float*>(const_cast<void*>(host_buffers[2]));
  float* device_2 = nullptr;
  auto cleanup = [&]() {
    if (device_0) musaFree(device_0);
    if (device_1) musaFree(device_1);
    if (device_2) musaFree(device_2);
  };
  if (musaMalloc(&device_0, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMalloc(&device_1, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMalloc(&device_2, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMemcpy(device_0, host_0, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyHostToDevice) != musaSuccess) { cleanup(); return 3; }
  if (musaMemcpy(device_1, host_1, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyHostToDevice) != musaSuccess) { cleanup(); return 3; }
  add_kernel<<<1 + (n - 1) / 128, 128>>> (device_0, device_1, device_2, n);
  if (musaDeviceSynchronize() != musaSuccess) { cleanup(); return 4; }
  if (musaMemcpy(host_2, device_2, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyDeviceToHost) != musaSuccess) { cleanup(); return 5; }
  cleanup();
  return 0;
}

extern "C" int mulang_device_launch_shift_kernel(const void* const* host_buffers, int n) {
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
  shift_kernel<<<1 + (n - 1) / 128, 128>>> (device_0, device_1, n);
  if (musaDeviceSynchronize() != musaSuccess) { cleanup(); return 4; }
  if (musaMemcpy(host_1, device_1, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyDeviceToHost) != musaSuccess) { cleanup(); return 5; }
  cleanup();
  return 0;
}

extern "C" int mulang_device_launch_square_kernel(const void* const* host_buffers, int n) {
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
  square_kernel<<<1 + (n - 1) / 128, 128>>> (device_0, device_1, n);
  if (musaDeviceSynchronize() != musaSuccess) { cleanup(); return 4; }
  if (musaMemcpy(host_1, device_1, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyDeviceToHost) != musaSuccess) { cleanup(); return 5; }
  cleanup();
  return 0;
}

extern "C" int mulang_device_launch_identity_kernel(const void* const* host_buffers, int n) {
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
  identity_kernel<<<1 + (n - 1) / 128, 128>>> (device_0, device_1, n);
  if (musaDeviceSynchronize() != musaSuccess) { cleanup(); return 4; }
  if (musaMemcpy(host_1, device_1, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyDeviceToHost) != musaSuccess) { cleanup(); return 5; }
  cleanup();
  return 0;
}

extern "C" int mulang_device_launch_add__dsae_55_17_kernel(const void* const* host_buffers, int n) {
  if (!host_buffers || n < 0) return 1;
  if (n == 0) return 0;
  const float* host_0 = static_cast<const float*>(const_cast<void*>(host_buffers[0]));
  float* device_0 = nullptr;
  const float* host_1 = static_cast<const float*>(const_cast<void*>(host_buffers[1]));
  float* device_1 = nullptr;
  float* host_2 = static_cast<float*>(const_cast<void*>(host_buffers[2]));
  float* device_2 = nullptr;
  auto cleanup = [&]() {
    if (device_0) musaFree(device_0);
    if (device_1) musaFree(device_1);
    if (device_2) musaFree(device_2);
  };
  if (musaMalloc(&device_0, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMalloc(&device_1, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMalloc(&device_2, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMemcpy(device_0, host_0, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyHostToDevice) != musaSuccess) { cleanup(); return 3; }
  if (musaMemcpy(device_1, host_1, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyHostToDevice) != musaSuccess) { cleanup(); return 3; }
  add__dsae_55_17_kernel<<<1 + (n - 1) / 128, 128>>> (device_0, device_1, device_2, n);
  if (musaDeviceSynchronize() != musaSuccess) { cleanup(); return 4; }
  if (musaMemcpy(host_2, device_2, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyDeviceToHost) != musaSuccess) { cleanup(); return 5; }
  cleanup();
  return 0;
}

extern "C" int mulang_device_launch_square__dsae_56_20_kernel(const void* const* host_buffers, int n) {
  if (!host_buffers || n < 0) return 1;
  if (n == 0) return 0;
  const float* host_0 = static_cast<const float*>(const_cast<void*>(host_buffers[0]));
  float* device_0 = nullptr;
  const float* host_1 = static_cast<const float*>(const_cast<void*>(host_buffers[1]));
  float* device_1 = nullptr;
  float* host_2 = static_cast<float*>(const_cast<void*>(host_buffers[2]));
  float* device_2 = nullptr;
  auto cleanup = [&]() {
    if (device_0) musaFree(device_0);
    if (device_1) musaFree(device_1);
    if (device_2) musaFree(device_2);
  };
  if (musaMalloc(&device_0, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMalloc(&device_1, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMalloc(&device_2, static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) { cleanup(); return 2; }
  if (musaMemcpy(device_0, host_0, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyHostToDevice) != musaSuccess) { cleanup(); return 3; }
  if (musaMemcpy(device_1, host_1, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyHostToDevice) != musaSuccess) { cleanup(); return 3; }
  square__dsae_56_20_kernel<<<1 + (n - 1) / 128, 128>>> (device_0, device_1, device_2, n);
  if (musaDeviceSynchronize() != musaSuccess) { cleanup(); return 4; }
  if (musaMemcpy(host_2, device_2, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyDeviceToHost) != musaSuccess) { cleanup(); return 5; }
  cleanup();
  return 0;
}

extern "C" int mulang_device_launch_identity__dsae_57_21_kernel(const void* const* host_buffers, int n) {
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
  identity__dsae_57_21_kernel<<<1 + (n - 1) / 128, 128>>> (device_0, device_1, n);
  if (musaDeviceSynchronize() != musaSuccess) { cleanup(); return 4; }
  if (musaMemcpy(host_1, device_1, static_cast<std::size_t>(n) * sizeof(float), musaMemcpyDeviceToHost) != musaSuccess) { cleanup(); return 5; }
  cleanup();
  return 0;
}
