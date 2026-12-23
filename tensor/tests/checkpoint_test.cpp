#include "mulang_tensor/checkpoint.h"
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <unistd.h>

namespace {
const MLGTensorCheckpointV1 *api;
void check(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}
struct Value {
  std::string bytes;
  int64_t integer;
};
Value execute(uint32_t operation, std::string_view data = {},
              const MLGTensorView *tensor = nullptr,
              const std::string &path = {}, int64_t index = 0) {
  MLGCheckpointRequest request{};
  request.struct_size = sizeof(request);
  request.operation = operation;
  request.data = data.data();
  request.data_size = data.size();
  request.tensor = tensor;
  request.path = path.data();
  request.path_size = path.size();
  request.index = index;
  MLGCheckpointResult *raw = nullptr;
  MLGTensorError error{};
  if (api->execute(&request, &raw, &error) != MLG_TENSOR_OK)
    throw std::runtime_error(error.message);
  std::unique_ptr<MLGCheckpointResult, void (*)(MLGCheckpointResult *)> result(
      raw, api->release);
  const auto *info = api->info(raw);
  return {std::string(info->data, info->size), info->integer};
}
template <class F> void fails(F operation, const char *text) {
  try {
    operation();
  } catch (const std::exception &error) {
    check(std::strstr(error.what(), text), "incorrect checkpoint diagnostic");
    return;
  }
  throw std::runtime_error("checkpoint failure expected");
}
std::string frame(const std::string &value) {
  return std::to_string(value.size()) + "\n" + value;
}
std::string read(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}
} // namespace
int main(int argc, char **argv) {
  void *library = nullptr;
  std::string path;
  try {
    check(argc == 2, "expected Tensor backend path");
    library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    check(library, "cannot load Tensor backend");
    auto entry = reinterpret_cast<const MLGTensorBackendV1 *(*)()>(
        dlsym(library, "mulang_tensor_backend_v1"));
    check(entry, "backend entry point missing");
    api = entry()->checkpoint;
    check(api && api->struct_size >= sizeof(*api), "checkpoint ABI missing");
    const int64_t dims[] = {3, 2}, steps[] = {1, 3};
    double input[] = {1, 2, 3, 4, 5, 6};
    MLGTensorView source{MLG_TENSOR_F64, 2, dims, steps, 0, 6, input};
    auto snapshot = execute(MLG_CHECKPOINT_SNAPSHOT, {}, &source).bytes;
    float destination[6] = {};
    const int64_t contiguous[] = {2, 1};
    MLGTensorView target{MLG_TENSOR_F32, 2, dims, contiguous, 0, 6,
                         destination};
    execute(MLG_CHECKPOINT_VALIDATE, snapshot, &target);
    check(destination[0] == 0, "validation mutated target");
    execute(MLG_CHECKPOINT_COPY, snapshot, &target);
    const float expected[] = {1, 4, 2, 5, 3, 6};
    check(std::memcmp(destination, expected, sizeof(expected)) == 0,
          "F64 to F32 or strided snapshot failed");
    double restored[6] = {};
    MLGTensorView strided{MLG_TENSOR_F64, 2, dims, steps, 0, 6, restored};
    execute(MLG_CHECKPOINT_COPY, snapshot, &strided);
    check(std::memcmp(input, restored, sizeof(input)) == 0,
          "strided destination restore");
    const int64_t wrong_dims[] = {2, 3};
    auto wrong = target;
    wrong.dims = wrong_dims;
    fails([&] { execute(MLG_CHECKPOINT_COPY, snapshot, &wrong); },
          "shape mismatch");
    check(std::memcmp(destination, expected, sizeof(expected)) == 0,
          "invalid shape partially committed");
    fails(
        [&] {
          execute(MLG_CHECKPOINT_COPY, snapshot.substr(0, snapshot.size() - 1),
                  &target);
        },
        "truncated");
    check(std::memcmp(destination, expected, sizeof(expected)) == 0,
          "truncated tensor partially committed");
    const int64_t vector_dims[] = {2}, vector_steps[] = {1};
    int64_t exact[] = {INT64_MAX, INT64_MIN}, exact_copy[2] = {};
    MLGTensorView integers{MLG_TENSOR_I64, 1, vector_dims, vector_steps, 0, 2,
                           exact},
        integer_target = integers;
    integer_target.data = exact_copy;
    auto encoded = execute(MLG_CHECKPOINT_SNAPSHOT, {}, &integers).bytes;
    execute(MLG_CHECKPOINT_COPY, encoded, &integer_target);
    check(std::memcmp(exact, exact_copy, sizeof(exact)) == 0,
          "checkpoint lost I64 precision");
    uint8_t flags[] = {1, 0}, flags_copy[] = {0, 0};
    MLGTensorView boolean{
        MLG_TENSOR_BOOL, 1, vector_dims, vector_steps, 0, 2, flags},
        bool_target = boolean;
    bool_target.data = flags_copy;
    auto bool_bytes = execute(MLG_CHECKPOINT_SNAPSHOT, {}, &boolean).bytes;
    execute(MLG_CHECKPOINT_COPY, bool_bytes, &bool_target);
    check(std::memcmp(flags, flags_copy, 2) == 0, "BOOL snapshot failed");
    fails([&] { execute(MLG_CHECKPOINT_COPY, bool_bytes, &integer_target); },
          "dtype mismatch");
    const int64_t empty_dims[] = {0, 3}, empty_steps[] = {3, 1};
    MLGTensorView empty{MLG_TENSOR_F32, 2, empty_dims, empty_steps, 0, 0,
                        nullptr};
    auto empty_bytes = execute(MLG_CHECKPOINT_SNAPSHOT, {}, &empty).bytes;
    execute(MLG_CHECKPOINT_COPY, empty_bytes, &empty);
    double scalar = std::numeric_limits<double>::quiet_NaN(), scalar_copy = 0;
    MLGTensorView zero{MLG_TENSOR_F64, 0, nullptr, nullptr, 0, 1, &scalar},
        zero_target = zero;
    zero_target.data = &scalar_copy;
    execute(MLG_CHECKPOINT_COPY,
            execute(MLG_CHECKPOINT_SNAPSHOT, {}, &zero).bytes, &zero_target);
    check(std::memcmp(&scalar, &scalar_copy, sizeof(scalar)) == 0,
          "scalar NaN payload changed");
    const std::string state = "3\n" + frame("weight") + frame(snapshot) +
                              frame("count") + frame(encoded) + frame("flag") +
                              frame(bool_bytes);
    check(execute(MLG_CHECKPOINT_COUNT, state).integer == 3, "state count");
    check(execute(MLG_CHECKPOINT_NAME, state, nullptr, {}, 1).bytes == "count",
          "state key");
    check(execute(MLG_CHECKPOINT_TENSOR, state, nullptr, {}, 1).bytes ==
              encoded,
          "state tensor");
    path = (std::filesystem::temp_directory_path() /
            std::filesystem::path("mulang-checkpoint-" +
                                  std::to_string(getpid()) + ".pt"))
               .string();
    execute(MLG_CHECKPOINT_SAVE, state, nullptr, path);
    auto restored_state = execute(MLG_CHECKPOINT_LOAD, {}, nullptr, path).bytes;
    check(restored_state == state, "PyTorch ZIP round trip");
    const auto before = read(path);
    const auto duplicate = "2\n" + frame("weight") + frame(snapshot) +
                           frame("weight") + frame(snapshot);
    fails([&] { execute(MLG_CHECKPOINT_SAVE, duplicate, nullptr, path); },
          "duplicate");
    check(before == read(path), "invalid save replaced checkpoint");
    fails([&] { execute(MLG_CHECKPOINT_NAME, state, nullptr, {}, 3); },
          "out of range");
    fails([&] { execute(MLG_CHECKPOINT_COUNT, state + "extra"); },
          "trailing bytes");
    std::filesystem::remove(path);
    dlclose(library);
    std::cout << "PASS: PyTorch checkpoint ABI, all dtypes, views, exact "
                 "values, staged copies and file round trips\n";
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    if (!path.empty())
      std::filesystem::remove(path);
    if (library)
      dlclose(library);
    return 1;
  }
}
