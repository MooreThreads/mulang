#include "mulang_tensor/backend.h"
#include "mulang_tensor/packed.h"
#include <cmath>
#include <dlfcn.h>
#include <iostream>
#include <stdexcept>
#include <vector>

void check(bool yes, const char *message) {
  if (!yes)
    throw std::runtime_error(message);
}
struct Tensor {
  std::vector<int64_t> dims, strides;
  std::vector<double> data;
  Tensor(std::vector<int64_t> shape, std::vector<double> values = {})
      : dims(shape), strides(shape.size()), data(values) {
    int64_t n = 1;
    for (size_t i = dims.size(); i > 0; --i) {
      strides[i - 1] = n;
      n *= dims[i - 1];
    }
    if (data.empty())
      data.resize(n);
  }
  MLGTensorView view() {
    return {MLG_TENSOR_F64,
            uint32_t(dims.size()),
            dims.data(),
            strides.data(),
            0,
            data.size(),
            data.data()};
  }
};
int main(int argc, char **argv) {
  try {
    check(argc == 2, "backend path required");
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(library, "dlopen");
    auto entry = reinterpret_cast<const MLGTensorBackendV1 *(*)()>(
        dlsym(library, "mulang_tensor_backend_v1"));
    check(entry, "entry");
    auto *api = entry();
    check(api->struct_size >= sizeof(*api) && api->packed, "packed ABI");
    MLGTensorError error{};
    MLGTensorApplyRequest r{};
    r.struct_size = sizeof(r);
    r.device = MLG_TENSOR_CPU;
    auto apply = [&](unsigned op, std::vector<MLGTensorView> inputs,
                     Tensor &output) {
      r.operation = op;
      r.input_count = inputs.size();
      r.inputs = inputs.data();
      r.output = output.view();
      return api->apply(&r, &error);
    };
    Tensor x({2, 4}, {1, 2, 3, 4, -1, -2, -3, -4}), gamma({4}, {1, 2, 3, 4}),
        y({2, 4});
    r.reals[0] = 1e-6;
    check(!apply(MLG_TENSOR_APPLY_RMS_NORM, {x.view(), gamma.view()}, y),
          error.message);
    for (size_t i = 0; i < 8; ++i)
      check(std::abs(y.data[i] - x.data[i] * gamma.data[i % 4] /
                                     std::sqrt(7.5 + 1e-6)) < 1e-12,
            "RMSNorm value");
    const auto before = y.data;
    r.reals[0] = -1;
    check(apply(MLG_TENSOR_APPLY_RMS_NORM, {x.view(), gamma.view()}, y) ==
              MLG_TENSOR_INVALID,
          "invalid epsilon");
    check(before == y.data, "RMSNorm failure atomicity");
    check(!apply(MLG_TENSOR_APPLY_SILU, {x.view()}, y), error.message);
    for (size_t i = 0; i < 8; ++i)
      check(std::abs(y.data[i] - x.data[i] / (1 + std::exp(-x.data[i]))) <
                1e-12,
            "SiLU value");
    check(!apply(MLG_TENSOR_APPLY_MULTIPLY, {x.view(), x.view()}, x),
          error.message);
    check(x.data[7] == 16, "aliased multiply");
    Tensor rotary({2, 1, 4}, {1, 2, 3, 4, 5, 6, 7, 8});
    r.reals[0] = 1e6;
    r.integers[0] = 0;
    const auto original = rotary.data;
    check(!apply(MLG_TENSOR_APPLY_ROPE, {rotary.view()}, rotary),
          error.message);
    for (size_t i = 0; i < 4; ++i)
      check(rotary.data[i] == original[i], "zero position RoPE");
    check(std::abs(rotary.data[4] - (5 * std::cos(1.f) - 7 * std::sin(1.f))) <
              1e-6,
          "split-half RoPE");
    Tensor cache({5, 1, 4});
    r.integers[0] = 2;
    check(!apply(MLG_TENSOR_APPLY_COPY_ROWS, {rotary.view()}, cache),
          error.message);
    check(cache.data[8] == 1 && cache.data[15] == rotary.data[7],
          "cache offset copy");
    auto saved = cache.data;
    r.integers[0] = 4;
    check(apply(MLG_TENSOR_APPLY_COPY_ROWS, {rotary.view()}, cache) ==
              MLG_TENSOR_INVALID,
          "cache overflow");
    check(saved == cache.data, "cache failure atomicity");
    Tensor q({2, 2, 2}, {0, 0, 0, 0, 0, 0, 0, 0}), k({4, 1, 2}),
        v({4, 1, 2}, {2, 4, 6, 8, 10, 12, 100, 100}), out({2, 2, 2});
    r.integers[0] = 2;
    r.integers[1] = 1;
    check(!apply(MLG_TENSOR_APPLY_SDPA, {q.view(), k.view(), v.view()}, out),
          error.message);
    check(out.data == std::vector<double>({2, 4, 2, 4, 4, 6, 4, 6}),
          "GQA causal prefill");
    Tensor single({1, 2, 2}), decoded({1, 2, 2});
    r.integers[0] = 3;
    check(!apply(MLG_TENSOR_APPLY_SDPA, {single.view(), k.view(), v.view()},
                 decoded),
          error.message);
    check(decoded.data == std::vector<double>({6, 8, 6, 8}),
          "cached causal decode offset");
    Tensor empty({0, 2, 2});
    r.integers[0] = 0;
    check(!apply(MLG_TENSOR_APPLY_SDPA, {empty.view(), k.view(), v.view()},
                 empty),
          error.message);
    const auto unchanged = out.data;
    r.integers[0] = 5;
    check(apply(MLG_TENSOR_APPLY_SDPA, {q.view(), k.view(), v.view()}, out) ==
              MLG_TENSOR_INVALID,
          "invalid key length");
    check(out.data == unchanged, "attention failure atomicity");
    MLGTensorPackedRequest p{};
    p.struct_size = sizeof(p);
    p.operation = MLG_PACKED_RELEASE;
    p.handle = 123;
    uint64_t handle = 0;
    check(api->packed->execute(&p, &handle, &error) == MLG_TENSOR_INVALID,
          "invalid resource handle");
    dlclose(library);
    std::cout << "PASS native Transformer kernels, causal cache, aliasing and "
                 "atomic failures\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
