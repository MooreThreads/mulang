#include "mulang_tensor/backend.h"
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
const MLGTensorBackendV1 *api;
void check(bool okay, const char *message) {
  if (!okay)
    throw std::runtime_error(message);
}
using Result = std::unique_ptr<MLGTensorResult, void (*)(MLGTensorResult *)>;
MLGTensorRequest request(uint32_t op) {
  MLGTensorRequest r{};
  r.struct_size = sizeof(r);
  r.operation = op;
  return r;
}
Result execute(const MLGTensorRequest &r) {
  MLGTensorResult *out = nullptr;
  MLGTensorError error{};
  if (api->execute(&r, &out, &error) != MLG_TENSOR_OK)
    throw std::runtime_error(error.message);
  return Result(out, api->release);
}
struct Buffer {
  uint32_t dtype;
  std::vector<int64_t> dims, steps;
  std::vector<uint8_t> data;
  Buffer(uint32_t type, std::vector<int64_t> shape)
      : dtype(type), dims(std::move(shape)), steps(dims.size()) {
    uint64_t count;
    MLGTensorError error{};
    check(api->layout(dims.size(), dims.data(), steps.data(), &count, &error) ==
              0,
          "test layout");
    data.resize(count * (dtype == MLG_TENSOR_F32 ? 4 : 8));
    for (size_t i = 0; i < count; ++i)
      set(i, 0.13 * (static_cast<double>(i % 7) - 3.0));
  }
  MLGTensorView view() {
    return {dtype,       static_cast<uint32_t>(dims.size()),
            dims.data(), steps.data(),
            0,           data.size() / (dtype == MLG_TENSOR_F32 ? 4 : 8),
            data.data()};
  }
  double get(size_t i) const {
    if (dtype == MLG_TENSOR_F32) {
      float x;
      std::memcpy(&x, data.data() + i * 4, 4);
      return x;
    }
    double x;
    std::memcpy(&x, data.data() + i * 8, 8);
    return x;
  }
  void set(size_t i, double x) {
    if (dtype == MLG_TENSOR_F32) {
      const float f = x;
      std::memcpy(data.data() + i * 4, &f, 4);
    } else
      std::memcpy(data.data() + i * 8, &x, 8);
  }
};
std::vector<double> numbers(const MLGTensorView &view) {
  auto r = request(MLG_TENSOR_COPY);
  r.input_count = 1;
  r.inputs[0] = view;
  auto copy = execute(r);
  const auto &v = api->result_info(copy.get())->tensor;
  std::vector<double> result(v.storage_elements);
  for (size_t i = 0; i < result.size(); ++i) {
    if (v.dtype == MLG_TENSOR_F32) {
      float x;
      std::memcpy(&x, static_cast<const char *>(v.data) + i * 4, 4);
      result[i] = x;
    } else
      std::memcpy(&result[i], static_cast<const char *>(v.data) + i * 8, 8);
  }
  return result;
}
Result forward(uint32_t op, Buffer &a, Buffer &b,
               const std::vector<int64_t> &indices,
               const std::vector<int64_t> &output_shape) {
  auto r = request(op);
  r.input_count = op == MLG_TENSOR_MATMUL || op == MLG_TENSOR_ADD ||
                          op == MLG_TENSOR_ADD_BIAS
                      ? 2
                      : 1;
  r.inputs[0] = a.view();
  r.inputs[1] = b.view();
  r.indices = indices.data();
  r.index_count = indices.size();
  r.output_dtype = a.dtype;
  r.shape_rank = output_shape.size();
  r.shape = output_shape.data();
  if (op == MLG_TENSOR_SLICE_ROWS) {
    r.integers[0] = indices[0];
    r.integers[1] = indices[1];
  }
  auto out = execute(r);
  auto view = api->result_info(out.get())->tensor;
  if (api->result_info(out.get())->kind == MLG_TENSOR_VIEW) {
    view.data = a.data.data();
    auto copy = request(MLG_TENSOR_COPY);
    copy.input_count = 1;
    copy.inputs[0] = view;
    return execute(copy);
  }
  return out;
}
void finite(uint32_t op, uint32_t dtype, std::vector<int64_t> adims,
            std::vector<int64_t> bdims = {}, std::vector<int64_t> indices = {},
            std::vector<int64_t> output_shape = {}) {
  Buffer a(dtype, adims), b(dtype, bdims);
  auto out = forward(op, a, b, indices, output_shape);
  const auto &y = api->result_info(out.get())->tensor;
  Buffer seed(y.dtype, std::vector<int64_t>(y.dims, y.dims + y.rank));
  for (size_t i = 0; i < seed.view().storage_elements; ++i)
    seed.set(i, 0.2 + 0.09 * i);
  const auto seed_values = numbers(seed.view());
  const unsigned edges = op == MLG_TENSOR_MATMUL || op == MLG_TENSOR_ADD ||
                                 op == MLG_TENSOR_ADD_BIAS
                             ? 2
                             : 1;
  auto objective = [&] {
    auto current = forward(op, a, b, indices, output_shape);
    const auto values = numbers(api->result_info(current.get())->tensor);
    double sum = 0;
    for (size_t i = 0; i < values.size(); ++i)
      sum += values[i] * seed_values[i];
    return sum;
  };
  for (unsigned edge = 0; edge < edges; ++edge) {
    auto &operand = edge ? b : a;
    auto &other = edge ? a : b;
    auto r = request(MLG_TENSOR_VJP);
    r.input_count = 3;
    r.inputs[0] = operand.view();
    r.inputs[1] = other.view();
    r.inputs[2] = seed.view();
    if (op == MLG_TENSOR_SIGMOID || op == MLG_TENSOR_SOFTMAX)
      r.inputs[1] = y;
    r.integers[0] = op;
    r.integers[1] = edge;
    r.indices = indices.data();
    r.index_count = indices.size();
    auto derivative = execute(r);
    const auto &gradient_view = api->result_info(derivative.get())->tensor;
    check(gradient_view.dtype == dtype, "gradient dtype changed");
    check(std::vector<int64_t>(gradient_view.dims,
                               gradient_view.dims + gradient_view.rank) ==
              operand.dims,
          "gradient shape changed");
    const auto gradient = numbers(gradient_view);
    for (size_t i = 0; i < gradient.size(); ++i) {
      const auto old = operand.get(i),
                 step = dtype == MLG_TENSOR_F32 ? 0.002 : 1e-6;
      operand.set(i, old + step);
      const auto hi = operand.get(i), plus = objective();
      operand.set(i, old - step);
      const auto lo = operand.get(i), minus = objective();
      operand.set(i, old);
      const auto expected = (plus - minus) / (hi - lo),
                 tol = dtype == MLG_TENSOR_F32 ? 2e-4 : 1e-8;
      if (std::fabs(gradient[i] - expected) > tol * (1 + std::fabs(expected))) {
        std::cerr << "op=" << op << " edge=" << edge << " dtype=" << dtype
                  << " element=" << i << " analytic=" << gradient[i]
                  << " finite=" << expected << "\n";
        throw std::runtime_error("finite difference VJP mismatch");
      }
    }
  }
}
void verify() {
  for (auto dtype : {MLG_TENSOR_F32, MLG_TENSOR_F64}) {
    finite(MLG_TENSOR_MATMUL, dtype, {2, 3}, {3, 4});
    finite(MLG_TENSOR_ADD_BIAS, dtype, {2, 3}, {3});
    finite(MLG_TENSOR_ADD, dtype, {2, 1, 3}, {1, 4, 1});
    finite(MLG_TENSOR_ADD, dtype, {}, {2, 3});
    for (auto op : {MLG_TENSOR_SIGMOID, MLG_TENSOR_SOFTMAX, MLG_TENSOR_SUM_ROWS,
                    MLG_TENSOR_SUM, MLG_TENSOR_MEAN, MLG_TENSOR_TRANSPOSE,
                    MLG_TENSOR_COPY})
      finite(op, dtype, {2, 3});
    finite(MLG_TENSOR_RESHAPE, dtype, {2, 3}, {}, {}, {3, 2});
    finite(MLG_TENSOR_ASSERT_SHAPE, dtype, {2, 3}, {}, {}, {2, 3});
    finite(MLG_TENSOR_SLICE_ROWS, dtype, {4, 3}, {}, {1, 2});
    finite(MLG_TENSOR_GATHER_ROWS, dtype, {4, 3}, {}, {2, 0, 2});
    finite(MLG_TENSOR_CROSS_ENTROPY_TENSOR, dtype, {2, 3}, {}, {2, 1});
    finite(MLG_TENSOR_SUM, dtype, {0, 3});
    finite(MLG_TENSOR_SUM, dtype, {});
  }
  Buffer empty(MLG_TENSOR_F64, {0, 3});
  auto r = request(MLG_TENSOR_MEAN);
  r.input_count = 1;
  r.inputs[0] = empty.view();
  MLGTensorResult *out = nullptr;
  MLGTensorError error{};
  check(api->execute(&r, &out, &error) == MLG_TENSOR_INVALID && !out,
        "empty mean accepted");
  Buffer a(MLG_TENSOR_F64, {2, 3}), seed(MLG_TENSOR_F64, {1});
  r = request(MLG_TENSOR_VJP);
  r.input_count = 3;
  r.inputs[0] = a.view();
  r.inputs[1] = a.view();
  r.inputs[2] = seed.view();
  r.integers[0] = MLG_TENSOR_SIGMOID;
  check(api->execute(&r, &out, &error) == MLG_TENSOR_INVALID && !out,
        "malformed VJP shape accepted");
}
} // namespace
int main(int argc, char **argv) {
  void *library = nullptr;
  try {
    check(argc == 2, "backend path required");
    library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(library, "dlopen backend");
    auto init = reinterpret_cast<const MLGTensorBackendV1 *(*)()>(
        dlsym(library, "mulang_tensor_backend_v1"));
    check(init, "backend entry missing");
    api = init();
    verify();
    dlclose(library);
    std::cout << "PASS F32/F64 VJPs against central finite differences\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << "\n";
    if (library)
      dlclose(library);
    return 1;
  }
}
