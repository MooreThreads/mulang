#include "mulang_tensor/backend.h"
#include <dlfcn.h>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
const MLGTensorBackendV1* api;
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
MLGTensorRequest request(uint32_t op) {
  MLGTensorRequest value{}; value.struct_size = sizeof(value); value.operation = op; return value;
}
using Result = std::unique_ptr<MLGTensorResult, void(*)(MLGTensorResult*)>;
Result execute(const MLGTensorRequest& call) {
  MLGTensorResult* value = nullptr; MLGTensorError error{};
  if (api->execute(&call, &value, &error) != MLG_TENSOR_OK) throw std::runtime_error(error.message);
  check(value, "backend result is null"); return Result(value, api->release);
}
void fails(const MLGTensorRequest& call, uint32_t status, const char* fragment) {
  MLGTensorResult* value = nullptr; MLGTensorError error{};
  check(api->execute(&call, &value, &error) == status, "incorrect backend failure status");
  check(!value, "failed backend call published a result");
  check(std::strstr(error.message, fragment), "incorrect backend error message");
}
struct Buffer {
  uint32_t dtype;
  std::vector<int64_t> dims, strides;
  std::vector<uint8_t> bytes;
  Buffer(uint32_t format, std::vector<int64_t> shape) : dtype(format), dims(std::move(shape)), strides(dims.size()) {
    uint64_t count = 0; MLGTensorError error{};
    check(api->layout(dims.size(), dims.data(), strides.data(), &count, &error) == MLG_TENSOR_OK, "backend layout failed");
    bytes.resize(count * (dtype == MLG_TENSOR_F32 ? 4 : dtype == MLG_TENSOR_BOOL ? 1 : 8));
  }
  MLGTensorView view() { return {dtype, static_cast<uint32_t>(dims.size()), dims.data(), strides.data(), 0,
                               bytes.size() / (dtype == MLG_TENSOR_F32 ? 4 : dtype == MLG_TENSOR_BOOL ? 1 : 8), bytes.data()}; }
  template<class T> void set(std::initializer_list<T> values) {
    check(bytes.size() == values.size() * sizeof(T), "test buffer size");
    std::memcpy(bytes.data(), values.begin(), bytes.size());
  }
};
template<class T> std::vector<T> values(const MLGTensorView& view) {
  std::vector<T> result(view.storage_elements);
  if (!result.empty()) std::memcpy(result.data(), view.data, result.size() * sizeof(T)); return result;
}
void near(const std::vector<double>& actual, std::initializer_list<double> expected) {
  check(actual.size() == expected.size(), "backend result length"); size_t index = 0;
  for (auto value : expected) check(std::fabs(actual[index++] - value) < 1e-12, "backend result value");
}
void verify() {
  MLGTensorError error{}; uint64_t count = 0;
  check(api->layout(0, nullptr, nullptr, &count, &error) == MLG_TENSOR_OK && count == 1, "rank zero layout");
  const int64_t negative[] = {-1}, overflow[] = {INT64_MAX, 2}, empty[] = {0, 3};
  check(api->layout(1, negative, nullptr, &count, &error) == MLG_TENSOR_INVALID, "negative shape");
  check(api->layout(2, overflow, nullptr, &count, &error) == MLG_TENSOR_INVALID, "overflow shape");
  check(api->layout(2, empty, nullptr, &count, &error) == MLG_TENSOR_OK && count == 0, "empty shape");
  auto call = request(MLG_TENSOR_COPY); call.struct_size = 0; fails(call, MLG_TENSOR_INVALID, "ABI size");
  call = request(UINT32_MAX); fails(call, MLG_TENSOR_UNSUPPORTED, "operation");
  Buffer a(MLG_TENSOR_F64, {2, 3}), b(MLG_TENSOR_F64, {3, 2});
  a.set<double>({1,2,3,4,5,6}); b.set<double>({7,8,9,10,11,12});
  call = request(MLG_TENSOR_MATMUL); call.input_count = 2; call.inputs[0] = a.view(); call.inputs[1] = b.view();
  auto product = execute(call); const auto* info = api->result_info(product.get());
  check(info->kind == MLG_TENSOR_VALUE && info->device == MLG_TENSOR_CPU, "actual backend device");
  near(values<double>(info->tensor), {58,64,139,154});
  a.set<double>({0,0,0,0,0,0}); near(values<double>(info->tensor), {58,64,139,154});
  a.set<double>({1,2,3,4,5,6});
  call.device = MLG_TENSOR_GPU; fails(call, MLG_TENSOR_UNSUPPORTED, "device");
  call.device = MLG_TENSOR_CPU; call.device_index = 1; fails(call, MLG_TENSOR_UNSUPPORTED, "device");
  call.device_index = 0; call.inputs[0].storage_elements = 1; fails(call, MLG_TENSOR_INVALID, "bounds");
  call.inputs[0] = a.view(); call.inputs[0].strides = nullptr; fails(call, MLG_TENSOR_INVALID, "stride");
  call = request(MLG_TENSOR_TRANSPOSE); call.input_count = 1; call.inputs[0] = a.view();
  auto transposed = execute(call); auto view = api->result_info(transposed.get())->tensor;
  check(api->result_info(transposed.get())->kind == MLG_TENSOR_VIEW && !view.data, "view borrows no data after call");
  check(view.dims[0] == 3 && view.dims[1] == 2 && view.strides[0] == 1 && view.strides[1] == 3, "transposed metadata");
  view.data = a.bytes.data(); call = request(MLG_TENSOR_COPY); call.input_count = 1; call.inputs[0] = view;
  auto copied = execute(call); near(values<double>(api->result_info(copied.get())->tensor), {1,4,2,5,3,6});
  const int64_t rows[] = {2,0,2}; call = request(MLG_TENSOR_GATHER_ROWS); call.input_count = 1;
  call.inputs[0] = view; call.indices = rows; call.index_count = 3;
  auto gathered = execute(call); near(values<double>(api->result_info(gathered.get())->tensor), {3,6,1,4,3,6});
  Buffer exact(MLG_TENSOR_I64, {2}); exact.set<int64_t>({INT64_MAX, INT64_MIN});
  call = request(MLG_TENSOR_COPY); call.input_count = 1; call.inputs[0] = exact.view();
  auto exact_copy = execute(call);
  check(values<int64_t>(api->result_info(exact_copy.get())->tensor) == std::vector<int64_t>({INT64_MAX,INT64_MIN}), "integer copy loses precision");
  Buffer reduce(MLG_TENSOR_F64, {2,3}); reduce.set<double>({1,2,9,4,5,6});
  call = request(MLG_TENSOR_ARGMAX); call.input_count = 1; call.inputs[0] = reduce.view();
  auto maximum = execute(call);
  check(api->result_info(maximum.get())->kind == MLG_TENSOR_INTEGER && api->result_info(maximum.get())->integer == 2, "global argmax result");
  const int64_t reduce_dims[] = {3,2}, reduce_steps[] = {1,3};
  call.inputs[0].dims = reduce_dims; call.inputs[0].strides = reduce_steps;
  auto strided_maximum = execute(call);
  check(api->result_info(strided_maximum.get())->integer == 4, "argmax uses logical order for strided input");
  const int64_t row_dims[] = {1,3}; call.inputs[0] = reduce.view(); call.inputs[0].dims = row_dims; call.inputs[0].offset = 3;
  auto offset_maximum = execute(call);
  check(api->result_info(offset_maximum.get())->integer == 2, "argmax ignores storage outside view");
  Buffer tied(MLG_TENSOR_F32, {3}); tied.set<float>({-1,9,9}); call.inputs[0] = tied.view();
  auto first_maximum = execute(call); check(api->result_info(first_maximum.get())->integer == 1, "argmax first tie");
  tied.set<float>({-INFINITY,INFINITY,INFINITY});
  auto infinite_maximum = execute(call); check(api->result_info(infinite_maximum.get())->integer == 1, "argmax infinity tie");
  tied.set<float>({1,NAN,NAN}); auto nan_maximum = execute(call);
  check(api->result_info(nan_maximum.get())->integer == 1, "argmax first NaN");
  tied.set<float>({NAN,INFINITY,0}); auto initial_nan = execute(call);
  check(api->result_info(initial_nan.get())->integer == 0, "argmax preserves initial NaN");
  Buffer scalar(MLG_TENSOR_I64, {}); scalar.set<int64_t>({INT64_MIN}); call.inputs[0] = scalar.view();
  auto scalar_maximum = execute(call); check(api->result_info(scalar_maximum.get())->integer == 0, "scalar argmax");
  exact.set<int64_t>({INT64_MAX-1,INT64_MAX}); call.inputs[0] = exact.view();
  auto exact_maximum = execute(call); check(api->result_info(exact_maximum.get())->integer == 1, "argmax preserves I64 precision");
  exact.set<int64_t>({INT64_MAX, INT64_MIN});
  Buffer empty_reduce(MLG_TENSOR_F64, {2,0}); call.inputs[0] = empty_reduce.view();
  fails(call, MLG_TENSOR_INVALID, "nonempty");
  Buffer boolean(MLG_TENSOR_BOOL, {2}); boolean.set<uint8_t>({0,0});
  call.inputs[0] = boolean.view(); fails(call, MLG_TENSOR_INVALID, "F32, F64 or I64");
  call = request(MLG_TENSOR_ONES); call.input_count = 1; call.inputs[0] = boolean.view(); execute(call);
  check(boolean.bytes == std::vector<uint8_t>({1,1}), "BOOL ones");
  Buffer zero(MLG_TENSOR_F32, {1,1}), infinity(MLG_TENSOR_F32, {1,1});
  zero.set<float>({0}); infinity.set<float>({std::numeric_limits<float>::infinity()});
  call = request(MLG_TENSOR_MATMUL); call.input_count = 2; call.inputs[0] = zero.view(); call.inputs[1] = infinity.view();
  auto undefined = execute(call); check(std::isnan(values<float>(api->result_info(undefined.get())->tensor)[0]), "zero times infinity");
  Buffer empty_a(MLG_TENSOR_F64, {2,0}), empty_b(MLG_TENSOR_F64, {0,3});
  call.inputs[0] = empty_a.view(); call.inputs[1] = empty_b.view(); auto zeros = execute(call);
  near(values<double>(api->result_info(zeros.get())->tensor), {0,0,0,0,0,0});
  Buffer w(MLG_TENSOR_F64, {2}), g(MLG_TENSOR_F64, {2}), v(MLG_TENSOR_F64, {2});
  w.set<double>({1,-1}); g.set<double>({0.5,-0.25});
  call = request(MLG_TENSOR_SGD_STEP); call.input_count = 3;
  call.inputs[0] = w.view(); call.inputs[1] = g.view(); call.inputs[2] = v.view(); call.reals[0] = 0.1; call.reals[1] = 0.9;
  execute(call); execute(call); near(values<double>(w.view()), {0.855,-0.9275});
  const auto before_w = w.bytes, before_v = v.bytes; g.set<double>({1,std::numeric_limits<double>::quiet_NaN()});
  fails(call, MLG_TENSOR_INVALID, "non-finite"); check(before_w == w.bytes && before_v == v.bytes, "SGD partially committed");
  call.inputs[1] = w.view(); fails(call, MLG_TENSOR_INVALID, "independent");
  call = request(MLG_TENSOR_FILL_UNIFORM); call.input_count = 1; call.inputs[0] = w.view();
  call.integers[0] = 42; call.reals[0] = -0.1; call.reals[1] = 0.1;
  execute(call); const auto seeded = w.bytes; execute(call); check(seeded == w.bytes, "uniform reproducibility");
  call.device = MLG_TENSOR_GPU; fails(call, MLG_TENSOR_UNSUPPORTED, "device"); check(seeded == w.bytes, "unavailable device modified input");
  Buffer bias(MLG_TENSOR_F64, {2}); bias.set<double>({10,20});
  const auto addition_left = a.bytes, addition_right = bias.bytes;
  call = request(MLG_TENSOR_ADD); call.input_count = 2; call.inputs[0] = view; call.inputs[1] = bias.view();
  auto added = execute(call); near(values<double>(api->result_info(added.get())->tensor), {11,24,12,25,13,26});
  check(api->result_info(added.get())->tensor.rank == 2, "broadcast result rank");
  check(a.bytes == addition_left && bias.bytes == addition_right, "addition modified inputs");
  call.inputs[0] = bias.view(); call.inputs[1] = view;
  auto reverse_added = execute(call); near(values<double>(api->result_info(reverse_added.get())->tensor), {11,24,12,25,13,26});
  Buffer empty_sum(MLG_TENSOR_F64, {0,2}); call.inputs[0] = empty_sum.view(); call.inputs[1] = bias.view();
  auto empty_added = execute(call); check(api->result_info(empty_added.get())->tensor.storage_elements == 0, "empty broadcasting");
  call.inputs[0] = a.view(); fails(call, MLG_TENSOR_INVALID, "broadcast dimension");
  Buffer ones(MLG_TENSOR_I64, {2}); ones.set<int64_t>({1,1});
  call.inputs[0] = exact.view(); call.inputs[1] = ones.view();
  auto integer_sum = execute(call);
  check(values<int64_t>(api->result_info(integer_sum.get())->tensor) == std::vector<int64_t>({INT64_MIN,INT64_MIN+1}), "I64 addition precision and wraparound");
  Buffer normal(MLG_TENSOR_F64, {10001});
  call = request(MLG_TENSOR_FILL_NORMAL); call.input_count = 1; call.inputs[0] = normal.view();
  call.integers[0] = 42; call.reals[0] = 2; call.reals[1] = 3;
  execute(call); const auto normal_seeded = normal.bytes; execute(call);
  check(normal.bytes == normal_seeded, "normal initialization reproducibility");
  double mean = 0, variance = 0;
  for (auto value : values<double>(normal.view())) { mean += value / 10001; variance += (value - 2) * (value - 2) / 10001; }
  check(std::fabs(mean - 2) < 0.1 && std::fabs(variance - 9) < 0.4, "normal distribution moments");
  call.reals[1] = -1; fails(call, MLG_TENSOR_INVALID, "parameters invalid");
  check(normal.bytes == normal_seeded, "invalid normal initialization modified input");
  call.reals[0] = std::numeric_limits<double>::max(); call.reals[1] = std::numeric_limits<double>::max();
  fails(call, MLG_TENSOR_INVALID, "overflow"); check(normal.bytes == normal_seeded, "overflowing normal initialization partially committed");
  call.inputs[0] = view; call.reals[0] = 7; call.reals[1] = 0; execute(call);
  near(values<double>(a.view()), {7,7,7,7,7,7});
  call = request(MLG_TENSOR_FILL_XAVIER_UNIFORM); call.input_count = 1; call.inputs[0] = a.view(); call.integers[0] = 42;
  execute(call); const auto xavier = a.bytes;
  call.operation = MLG_TENSOR_FILL_UNIFORM; call.reals[1] = std::sqrt(6.0/5.0); call.reals[0] = -call.reals[1]; execute(call);
  check(a.bytes == xavier, "Xavier fan initialization");
  // Calls on independent buffers/results are reentrant; no VM or global state.
  std::thread first([] { Buffer input(MLG_TENSOR_F64, {1}); input.set<double>({0});
    auto call = request(MLG_TENSOR_SIGMOID); call.input_count = 1; call.inputs[0] = input.view();
    for (int i = 0; i < 100; ++i) { auto output = execute(call); near(values<double>(api->result_info(output.get())->tensor), {0.5}); }
  });
  std::thread second([] { Buffer input(MLG_TENSOR_F64, {1}); input.set<double>({0});
    auto call = request(MLG_TENSOR_SIGMOID); call.input_count = 1; call.inputs[0] = input.view();
    for (int i = 0; i < 100; ++i) { auto output = execute(call); near(values<double>(api->result_info(output.get())->tensor), {0.5}); }
  });
  first.join(); second.join();
}
}
int main(int argc, char** argv) {
  try {
    check(argc == 2, "expected shared library path");
    std::unique_ptr<void, int(*)(void*)> library(dlopen(argv[1], RTLD_NOW | RTLD_LOCAL), dlclose);
    if (!library) throw std::runtime_error(dlerror());
    auto init = reinterpret_cast<const MLGTensorBackendV1*(*)()>(dlsym(library.get(), "mulang_tensor_backend_v1"));
    check(init, "missing backend entry point"); api = init();
    check(api && api->abi_version == MLG_TENSOR_ABI_VERSION && api->struct_size >= sizeof(*api), "backend ABI");
    check(api->capabilities == MLG_TENSOR_CAP_HOST_CPU && std::strcmp(api->name,"mulang.host.cpu") == 0, "backend capabilities");
    verify(); std::cout << "PASS: standalone Tensor C ABI, dlopen, kernels, layouts, errors, device hints and concurrent calls\n";
  } catch (const std::exception& error) { std::cerr << error.what() << "\n"; return 1; }
}
