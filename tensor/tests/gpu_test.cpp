#include "mulang_tensor/backend.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

void check(bool ok, const char *message) {
  if (!ok)
    throw std::runtime_error(message);
}
struct Tensor {
  uint32_t dtype;
  std::vector<int64_t> dims, strides;
  std::vector<uint8_t> bytes;
  uint64_t offset = 0;
  Tensor(uint32_t kind, int64_t rows, int64_t cols, bool transpose = false)
      : dtype(kind), dims{rows, cols}, strides{cols, 1},
        bytes((rows * cols + 7) * (kind == MLG_TENSOR_F32 ? 4 : 8)), offset(3) {
    if (transpose)
      strides = {1, rows};
    for (size_t i = 0; i < bytes.size() / (kind == MLG_TENSOR_F32 ? 4 : 8);
         ++i) {
      const double v = (int(i % 19) - 9) / 8.0;
      if (kind == MLG_TENSOR_F32) {
        const float x = v;
        std::memcpy(bytes.data() + 4 * i, &x, 4);
      } else
        std::memcpy(bytes.data() + 8 * i, &v, 8);
    }
  }
  MLGTensorView view() {
    return {dtype,       2,
            dims.data(), strides.data(),
            offset,      bytes.size() / (dtype == MLG_TENSOR_F32 ? 4 : 8),
            bytes.data()};
  }
};
using Result = std::unique_ptr<MLGTensorResult, void (*)(MLGTensorResult *)>;
Result run(const MLGTensorBackendV1 *api, Tensor &a, Tensor &b,
           uint32_t device) {
  MLGTensorRequest r{};
  r.struct_size = sizeof(r);
  r.operation = MLG_TENSOR_MATMUL;
  r.device = device;
  r.input_count = 2;
  r.inputs[0] = a.view();
  r.inputs[1] = b.view();
  MLGTensorResult *result = nullptr;
  MLGTensorError error{};
  check(api->execute(&r, &result, &error) == 0, error.message);
  return Result(result, api->release);
}
void matmul(const MLGTensorBackendV1 *api, uint32_t dtype, int m, int n, int k,
            bool transpose, uint32_t device) {
  Tensor a(dtype, m, k, transpose), b(dtype, k, n, !transpose);
  const auto left = a.bytes, right = b.bytes;
  const auto before = api->runtime->gpu_gemm_calls();
  auto cpu = run(api, a, b, MLG_TENSOR_CPU), gpu = run(api, a, b, device);
  const auto *expected = api->result_info(cpu.get());
  const auto *actual = api->result_info(gpu.get());
  check(actual->device == MLG_TENSOR_GPU,
        "actual execution device must be GPU");
  check(api->runtime->gpu_gemm_calls() == before + 1,
        "muBLAS GEMM must execute");
  for (int i = 0; i < m * n; ++i) {
    double x, y;
    if (dtype == MLG_TENSOR_F32) {
      float p, q;
      std::memcpy(&p, static_cast<const char *>(expected->tensor.data) + i * 4,
                  4);
      std::memcpy(&q, static_cast<const char *>(actual->tensor.data) + i * 4,
                  4);
      x = p;
      y = q;
    } else {
      std::memcpy(&x, static_cast<const char *>(expected->tensor.data) + i * 8,
                  8);
      std::memcpy(&y, static_cast<const char *>(actual->tensor.data) + i * 8,
                  8);
    }
    check(std::abs(x - y) <
              (dtype == MLG_TENSOR_F32 ? 1e-4 : 1e-10) * (1 + std::abs(x)),
          "CPU/muBLAS matrix result mismatch");
  }
  check(a.bytes == left && b.bytes == right,
        "GPU offload must not modify inputs");
}
int main(int argc, char **argv) {
  try {
    check(argc == 2, "backend path required");
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(library, "backend dlopen failed");
    auto init = reinterpret_cast<const MLGTensorBackendV1 *(*)()>(
        dlsym(library, "mulang_tensor_backend_v1"));
    check(init, "backend entry point");
    const auto *api = init();
    check(api->struct_size >= sizeof(*api) && api->runtime, "runtime API");
    if (!api->runtime->gpu_count()) {
      std::cout << "SKIP GPU: " << api->runtime->status() << '\n';
      return 77;
    }
    std::cout << "GPU: " << api->runtime->gpu_name(0) << '\n';
    for (auto dtype : {MLG_TENSOR_F32, MLG_TENSOR_F64}) {
      matmul(api, dtype, 5, 7, 13, false, MLG_TENSOR_GPU);
      matmul(api, dtype, 9, 4, 11, true, MLG_TENSOR_GPU);
      matmul(api, dtype, 128, 128, 128, false, MLG_TENSOR_AUTO);
    }
    // Independent per-thread handles/streams; all payloads remain call-owned.
    std::exception_ptr failure;
    std::thread worker([&] {
      try {
        matmul(api, MLG_TENSOR_F32, 17, 19, 23, true, MLG_TENSOR_GPU);
      } catch (...) {
        failure = std::current_exception();
      }
    });
    worker.join();
    if (failure)
      std::rethrow_exception(failure);
    Tensor a(MLG_TENSOR_F32, 2, 3), b(MLG_TENSOR_F32, 3, 2);
    MLGTensorRequest bad{};
    bad.struct_size = sizeof(bad);
    bad.operation = MLG_TENSOR_MATMUL;
    bad.device = MLG_TENSOR_GPU;
    bad.device_index = api->runtime->gpu_count();
    bad.input_count = 2;
    bad.inputs[0] = a.view();
    bad.inputs[1] = b.view();
    MLGTensorResult *result = nullptr;
    MLGTensorError error{};
    check(api->execute(&bad, &result, &error) == MLG_TENSOR_UNSUPPORTED &&
              !result,
          "bad GPU index must fail");
    std::cout << "PASS real muBLAS F32/F64, AUTO dispatch, offsets/transposes, "
                 "ownership and thread contexts\n";
    // The backend holds process-lifetime runtime handles for TLS teardown.
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
