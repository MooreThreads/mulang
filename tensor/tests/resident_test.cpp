#include "mulang_tensor/resident.h"
#include <cmath>
#include <dlfcn.h>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <thread>
#include <exception>
namespace {
void require(bool yes, const char *text) {
  if (!yes)
    throw std::runtime_error(text);
}
struct Host {
  std::vector<int64_t> dims, strides;
  std::vector<float> values;
  Host(std::vector<int64_t> shape, std::vector<float> input = {})
      : dims(shape), strides(shape.size()), values(input) {
    size_t n = 1;
    for (size_t i = dims.size(); i > 0; --i) {
      strides[i - 1] = n;
      n *= dims[i - 1];
    }
    if (values.empty())
      values.resize(n);
  }
  MLGTensorView view() {
    return {
        MLG_TENSOR_F32, uint32_t(dims.size()), dims.data(), strides.data(), 0,
        values.size(),  values.data()};
  }
};
} // namespace
int main(int argc, char **argv) {
  try {
    require(argc == 2, "backend path required");
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    require(library, "dlopen");
    auto entry = reinterpret_cast<const MLGTensorBackendV1 *(*)()>(
        dlsym(library, "mulang_tensor_backend_v1"));
    require(entry, "backend entry");
    const auto *backend = entry();
    require(backend->struct_size >= sizeof(*backend) && backend->resident,
            "resident ABI");
    auto *api = backend->resident;
    MLGTensorResidentRequest r{};
    r.struct_size = sizeof(r);
    r.device = MLG_TENSOR_CPU;
    MLGTensorError error{};
    int64_t result = 0;
    auto call = [&](unsigned op) {
      r.operation = op;
      auto status = api->execute(&r, &result, &error);
      require(status == 0, error.message);
      return uint64_t(result);
    };
    auto model = call(MLG_RESIDENT_OPEN);
    r.integers[0] = 0;
    auto work = call(MLG_RESIDENT_OPEN);
    r.arena = work;
    Host input({2, 2}, {1, 2, 3, 4}), scale({2}, {1, 1}), output({2, 2});
    auto in = input.view();
    r.host = &in;
    auto x = call(MLG_RESIDENT_UPLOAD);
    auto gamma = scale.view();
    r.host = &gamma;
    auto g = call(MLG_RESIDENT_UPLOAD);
    r.inputs[0] = x;
    r.inputs[1] = g;
    r.reals[0] = 1e-6;
    auto y = call(MLG_RESIDENT_RMS_NORM);
    r.inputs[0] = y;
    auto out = output.view();
    r.host = &out;
    call(MLG_RESIDENT_DOWNLOAD);
    require(std::abs(output.values[0] - 1 / std::sqrt(2.5 + 1e-6)) < 1e-6,
            "RMSNorm result");
    r.inputs[0] = x;
    r.inputs[1] = x;
    auto sum = call(MLG_RESIDENT_ADD);
    r.inputs[0] = sum;
    r.host = &out;
    call(MLG_RESIDENT_DOWNLOAD);
    require(output.values == std::vector<float>({2, 4, 6, 8}),
            "elementwise add");
    // CNN operators remain available in a standalone, SDK/Python-free build.
    auto upload = [&](Host &host) {
      auto view = host.view(); r.host = &view;
      return call(MLG_RESIDENT_UPLOAD);
    };
    Host image({1,1,3,3}, std::vector<float>(9, 1)),
         kernel({1,1,3,3}, std::vector<float>(9, 1)), bias({1}, {1});
    auto image_id = upload(image), kernel_id = upload(kernel), bias_id = upload(bias);
    r.inputs[0] = image_id; r.inputs[1] = kernel_id; r.inputs[2] = bias_id;
    r.integers[0] = 0;
    auto convolution = call(MLG_RESIDENT_CONV2D);
    Host convolution_result({1,1,1,1}); auto convolution_view = convolution_result.view();
    r.inputs[0] = convolution; r.host = &convolution_view;
    call(MLG_RESIDENT_DOWNLOAD);
    require(convolution_result.values[0] == 10, "convolution plus bias");
    std::vector<int64_t> matrix_shape{1,1}; r.rank = 2; r.shape = matrix_shape.data();
    auto features = call(MLG_RESIDENT_RESHAPE);
    Host matrix({2,1}, {2,-1}), offset({2}, {0,0});
    auto matrix_id = upload(matrix), offset_id = upload(offset);
    r.inputs[0] = features; r.inputs[1] = matrix_id; r.inputs[2] = offset_id;
    auto affine = call(MLG_RESIDENT_AFFINE);
    Host affine_result({1,2}); auto affine_view = affine_result.view();
    r.inputs[0] = affine; r.host = &affine_view; call(MLG_RESIDENT_DOWNLOAD);
    require(affine_result.values == std::vector<float>({20,-10}), "resident affine");
    auto probability = call(MLG_RESIDENT_SOFTMAX);
    r.inputs[0] = probability;
    require(call(MLG_RESIDENT_ARGMAX) == 0, "resident stable softmax");
    std::vector<int64_t> shape{3, 1, 2};
    r.arena = model;
    r.rank = shape.size();
    r.shape = shape.data();
    r.integers[0] = 1;
    auto cache = call(MLG_RESIDENT_EMPTY);
    shape = {2, 1, 2};
    r.arena = work;
    r.inputs[0] = x;
    auto rows = call(MLG_RESIDENT_RESHAPE);
    r.inputs[0] = rows;
    r.inputs[1] = cache;
    r.integers[0] = 1;
    call(MLG_RESIDENT_COPY_ROWS);
    Host cached({3, 1, 2});
    auto cached_view = cached.view();
    r.inputs[0] = cache;
    r.host = &cached_view;
    call(MLG_RESIDENT_DOWNLOAD);
    require(cached.values == std::vector<float>({0, 0, 1, 2, 3, 4}),
            "row copy into persistent storage");
    r.inputs[0] = cache;
    r.integers[0] = 1;
    r.integers[1] = 2;
    auto slice = call(MLG_RESIDENT_SLICE_ROWS);
    r.inputs[0] = slice;
    require(call(MLG_RESIDENT_ARGMAX) == 3, "slice logical argmax");
    r.inputs[0] = cache;
    r.inputs[1] = cache;
    r.integers[0] = 2;
    r.operation = MLG_RESIDENT_COPY_ROWS;
    require(api->execute(&r, &result, &error) == MLG_TENSOR_INVALID,
            "bounds validation");
    r.inputs[0] = cache;
    r.host = &cached_view;
    call(MLG_RESIDENT_DOWNLOAD);
    require(cached.values == std::vector<float>({0, 0, 1, 2, 3, 4}),
            "invalid copy is atomic");
    // Views in another region retain storage after the allocating region
    // closes.
    r.arena = work;
    r.inputs[0] = cache;
    shape = {6};
    r.rank = 1;
    r.shape = shape.data();
    auto shared = call(MLG_RESIDENT_RESHAPE);
    r.arena = model;
    call(MLG_RESIDENT_CLOSE);
    r.arena = work;
    r.inputs[0] = shared;
    Host flat({6});
    auto flat_view = flat.view();
    r.host = &flat_view;
    call(MLG_RESIDENT_DOWNLOAD);
    require(flat.values == cached.values, "cross-region view ownership");
    r.inputs[0] = cache;
    r.operation = MLG_RESIDENT_ARGMAX;
    require(api->execute(&r, &result, &error) == MLG_TENSOR_INVALID,
            "closed region handle invalidation");
    // An owning capability prevents close and survives use from another OS
    // thread. Every request has its own descriptor; only the registry is shared.
    void* lease = nullptr;
    require(api->pin(shared, &lease, &error) == MLG_TENSOR_OK, "pin resident value");
    r.operation = MLG_RESIDENT_CLOSE;
    require(api->execute(&r, &result, &error) == MLG_TENSOR_INVALID, "pinned region close rejected");
    std::exception_ptr worker_error;
    std::thread worker([&] {
      try {
        MLGTensorResidentRequest request{}; request.struct_size = sizeof(request);
        request.device = MLG_TENSOR_CPU; request.operation = MLG_RESIDENT_OPEN;
        MLGTensorError failure{}; int64_t created = 0;
        require(api->execute(&request, &created, &failure) == 0, failure.message);
        const auto region = uint64_t(created); request.arena = region;
        request.inputs[0] = shared; request.operation = MLG_RESIDENT_RETAIN;
        require(api->execute(&request, &created, &failure) == 0, failure.message);
        Host host({6}); auto view = host.view(); request.host = &view;
        request.inputs[0] = created; request.operation = MLG_RESIDENT_DOWNLOAD;
        require(api->execute(&request, &created, &failure) == 0, failure.message);
        require(host.values == flat.values, "cross-thread retained storage");
        request.operation = MLG_RESIDENT_CLOSE;
        require(api->execute(&request, &created, &failure) == 0, failure.message);
      } catch (...) { worker_error = std::current_exception(); }
    });
    worker.join(); if (worker_error) std::rethrow_exception(worker_error);
    require(api->freeze(shared, &error) == 0, "freeze resident storage");
    r.inputs[0] = shared; r.inputs[1] = shared; r.integers[0] = 0;
    r.operation = MLG_RESIDENT_COPY_ROWS;
    require(api->execute(&r, &result, &error) == MLG_TENSOR_INVALID, "shared aliases cannot write");
    api->unpin(lease);
    call(MLG_RESIDENT_CLOSE);
    r.operation = MLG_RESIDENT_CLOSE;
    require(api->execute(&r, &result, &error) == MLG_TENSOR_INVALID,
            "double close rejected");
    r.struct_size = 0;
    require(api->execute(&r, &result, &error) == MLG_TENSOR_INVALID,
            "request ABI validation");
    dlclose(library);
    std::cout << "PASS resident regions, numerical operations, shared views, "
                 "range checks and release\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
