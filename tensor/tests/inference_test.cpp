#include "mulang_tensor/backend.h"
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
  Tensor(std::vector<int64_t> shape, std::vector<double> values)
      : dims(shape), strides(shape.size()), data(values) {
    int64_t size = 1;
    for (size_t i = dims.size(); i > 0; --i) {
      strides[i - 1] = size;
      size *= dims[i - 1];
    }
    if (data.empty())
      data.resize(size);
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
    void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(lib, "dlopen");
    auto entry = reinterpret_cast<const MLGTensorBackendV1 *(*)()>(
        dlsym(lib, "mulang_tensor_backend_v1"));
    check(entry, "entry");
    const auto *api = entry();
    check(api->struct_size >= sizeof(*api) && api->apply, "inference API");
    Tensor x({1, 1, 3, 3}, {1, 2, 3, 4, 5, 6, 7, 8, 9}),
        w({1, 1, 2, 2}, {1, 0, 0, -1}), b({1}, {1}), y({1, 1, 2, 2}, {});
    MLGTensorView inputs[] = {x.view(), w.view(), b.view()};
    MLGTensorApplyRequest r{};
    r.struct_size = sizeof(r);
    r.input_count = 3;
    r.inputs = inputs;
    r.output = y.view();
    MLGTensorError error{};
    check(api->apply(&r, &error) == 0, error.message);
    for (double v : y.data)
      check(v == -3, "convolution");
    r.integers[0] = -1;
    check(api->apply(&r, &error) == MLG_TENSOR_INVALID,
          "negative padding rejected");
    for (double v : y.data)
      check(v == -3, "atomic convolution failure");
    Tensor a({1, 2}, {-1, 2}), scale({2}, {2, 3}), bias({2}, {1, -1}),
        mean({2}, {1, 1}), variance({2}, {4, 9});
    MLGTensorView norm[] = {a.view(), scale.view(), bias.view(), mean.view(),
                            variance.view()};
    r.operation = MLG_TENSOR_APPLY_BATCH_NORM;
    r.input_count = 5;
    r.inputs = norm;
    r.output = a.view();
    r.reals[0] = 1e-5;
    check(api->apply(&r, &error) == 0, error.message);
    check(std::abs(a.data[0] + 1) < 1e-5 && std::abs(a.data[1]) < 1e-5,
          "batch norm in place");
    const auto before = a.data;
    variance.data[1] = -1;
    check(api->apply(&r, &error) == MLG_TENSOR_INVALID, "bad variance");
    check(a.data == before, "atomic normalization failure");
    Tensor logits({1, 3}, {1000, 1001, 1002});
    auto view = logits.view();
    r.operation = MLG_TENSOR_APPLY_LOG_SOFTMAX;
    r.input_count = 1;
    r.inputs = &view;
    r.output = view;
    check(api->apply(&r, &error) == 0, error.message);
    double sum = 0;
    for (double v : logits.data)
      sum += std::exp(v);
    check(std::abs(sum - 1) < 1e-12, "stable log softmax");
    r.device = MLG_TENSOR_GPU;
    check(api->apply(&r, &error) == MLG_TENSOR_UNSUPPORTED, "CPU only");
    r.device = MLG_TENSOR_CPU;
    r.operation = 99;
    check(api->apply(&r, &error) == MLG_TENSOR_INVALID, "unknown operation");
    r.struct_size = 0;
    check(api->apply(&r, &error) == MLG_TENSOR_INVALID, "bad request size");
    dlclose(lib);
    std::cout << "PASS inference kernels and atomic failures\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
