#include "device.hpp"
#include "resident_gpu.hpp"
#include "profile.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
namespace mulang_tensor {
namespace {
using Shape = std::vector<int64_t>;
void require(bool yes, const char *text) {
  if (!yes)
    throw std::invalid_argument(text);
}
void checked(uint32_t status, const MLGTensorError &error) {
  if (status == MLG_TENSOR_OK)
    return;
  if (status == MLG_TENSOR_UNSUPPORTED)
    throw DeviceUnavailable(error.message);
  if (status == MLG_TENSOR_INVALID)
    throw std::invalid_argument(error.message);
  if (status == MLG_TENSOR_NO_MEMORY)
    throw std::bad_alloc();
  throw std::runtime_error(error.message);
}
const ResidentGpuV1 *gpu_api() {
  static const auto *api = []() -> const ResidentGpuV1 * {
    ProfileScope timing("resident.load_gpu_plugin");
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&mulang_tensor_backend_v1), &info) ||
        !info.dli_fname)
      return nullptr;
    const auto path = std::filesystem::path(info.dli_fname).parent_path() /
                      "libmulang_tensor_mudnn.so.1";
    void *library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library)
      return nullptr;
    auto entry = reinterpret_cast<const ResidentGpuV1 *(*)()>(
        dlsym(library, "mulang_tensor_resident_gpu_v1"));
    if (!entry)
      return nullptr;
    const auto *p = entry();
    return p && p->struct_size >= sizeof(*p) ? p : nullptr;
  }();
  return api;
}
struct Context {
  uint32_t device;
  int32_t index;
  const ResidentGpuV1 *gpu = nullptr;
  void *token = nullptr;
  ~Context() {
    if (gpu)
      gpu->close(token);
  }
  void sync() {
    if (gpu) {
      MLGTensorError e{};
      checked(gpu->synchronize(token, &e), e);
    }
  }
};
std::atomic<uint64_t> next_storage_id{1};
struct Storage {
  const uint64_t identity = next_storage_id.fetch_add(1);
  bool frozen = false;
  std::shared_ptr<Context> context;
  std::vector<float> cpu;
  void *token = nullptr;
  float *data = nullptr;
  size_t count;
  Storage(std::shared_ptr<Context> c, size_t n, bool persistent)
      : context(std::move(c)), count(n) {
    if (context->gpu) {
      MLGTensorError e{};
      checked(context->gpu->allocate(context->token, n * 4, persistent, &token,
                                     &data, &e),
              e);
    } else {
      cpu.resize(n);
      data = cpu.data();
    }
  }
  ~Storage() {
    if (context->gpu)
      context->gpu->release(token);
  }
};
struct Value {
  std::shared_ptr<Storage> storage;
  Shape dims, strides;
  uint64_t offset = 0;
  uint64_t region = 0;
  MLGTensorView host() const {
    return {MLG_TENSOR_F32, uint32_t(dims.size()), dims.data(),  strides.data(),
            offset,         storage->count,        storage->data};
  }
  ResidentDeviceView device() const {
    ResidentDeviceView v{};
    v.data = storage->data;
    v.rank = dims.size();
    v.offset = offset;
    std::copy(dims.begin(), dims.end(), v.dims);
    std::copy(strides.begin(), strides.end(), v.strides);
    return v;
  }
};
struct Arena {
  std::shared_ptr<Context> context;
  bool persistent;
  std::vector<uint64_t> values;
  std::vector<std::shared_ptr<void>> dependencies;
  uint64_t id = 0;
  size_t pins = 0;
  bool deferred = false;
};
struct Registry {
  std::unordered_map<uint64_t, Arena> arenas;
  std::unordered_map<uint64_t, Value> values;
  ~Registry() {
    for (auto &item : arenas)
      try {
        item.second.context->sync();
      } catch (...) {
      }
    values.clear();
    arenas.clear();
  }
};
Registry &registry() {
  static Registry value;
  return value;
}
std::recursive_mutex registry_mutex;
std::atomic<uint64_t> next_id{1};
uint64_t id() {
  auto n = next_id.fetch_add(1);
  require(n <= INT64_MAX, "resident handle overflow");
  return n;
}
Arena &arena(uint64_t n) {
  auto &map = registry().arenas;
  auto found = map.find(n);
  require(found != map.end(), "unknown or closed resident region");
  return found->second;
}
Value &value(uint64_t n) {
  auto &map = registry().values;
  auto found = map.find(n);
  require(found != map.end(), "unknown or released resident Tensor handle");
  return found->second;
}
uint64_t count(const Shape &dims, Shape *strides = nullptr) {
  require(dims.size() <= resident_max_rank,
          "resident Tensor rank exceeds eight");
  if (strides)
    strides->resize(dims.size());
  uint64_t n = 0;
  MLGTensorError e{};
  checked(mulang_tensor_backend_v1()->layout(
              dims.size(), dims.data(), strides ? strides->data() : nullptr, &n,
              &e),
          e);
  require(n <= SIZE_MAX / 4, "resident Tensor byte size overflow");
  return n;
}
Shape requested_shape(const MLGTensorResidentRequest &r) {
  require(r.rank <= resident_max_rank && (!r.rank || r.shape),
          "invalid resident shape");
  return r.rank ? Shape(r.shape, r.shape + r.rank) : Shape{};
}
Value make(Arena &a, const Shape &shape) {
  Shape strides;
  auto n = count(shape, &strides);
  return {std::make_shared<Storage>(a.context, n, a.persistent), shape,
          std::move(strides), 0};
}
uint64_t save(Arena &a, Value v) {
  auto key = id();
  a.values.push_back(key);
  try {
    v.region = a.id;
    registry().values.emplace(key, std::move(v));
  } catch (...) {
    a.values.pop_back();
    throw;
  }
  return key;
}
void compatible(const Arena &a, const Value &v) {
  require(a.context->device == v.storage->context->device &&
              a.context->index == v.storage->context->index,
          "resident device mismatch");
}
size_t offset(const MLGTensorView &v, size_t i) {
  size_t p = v.offset;
  for (size_t j = v.rank; j > 0; --j) {
    p += (i % v.dims[j - 1]) * v.strides[j - 1];
    i /= v.dims[j - 1];
  }
  return p;
}
float read(const MLGTensorView &v, size_t i) {
  float x;
  std::memcpy(&x, static_cast<const char *>(v.data) + offset(v, i) * 4, 4);
  return x;
}
bool contiguous(const Value &v) {
  size_t stride = 1;
  for (size_t i = v.dims.size(); i > 0; --i) {
    if (v.dims[i - 1] > 1 && uint64_t(v.strides[i - 1]) != stride)
      return false;
    stride *= v.dims[i - 1];
  }
  return true;
}
void cpu_apply(uint32_t op, const std::vector<Value> &input, Value &out,
               const MLGTensorResidentRequest &r) {
  std::vector<MLGTensorView> views;
  for (const auto &v : input)
    views.push_back(v.host());
  MLGTensorApplyRequest q{};
  q.struct_size = sizeof(q);
  q.device = MLG_TENSOR_CPU;
  q.operation = op;
  q.input_count = views.size();
  q.inputs = views.data();
  q.output = out.host();
  std::copy(r.integers, r.integers + 2, q.integers);
  std::copy(r.reals, r.reals + 2, q.reals);
  MLGTensorError e{};
  checked(mulang_tensor_backend_v1()->apply(&q, &e), e);
}
int64_t execute(const MLGTensorResidentRequest &r) {
  if (r.operation == MLG_RESIDENT_OPEN) {
    ProfileScope timing("resident.open_region");
    validate_device(r.device, r.device_index, true);
    auto c = std::make_shared<Context>();
    c->device = MLG_TENSOR_CPU;
    c->index = 0;
    if (r.device != MLG_TENSOR_CPU && runtime_api()->gpu_count() > 0) {
      const auto *gpu = gpu_api();
      if (gpu) {
        MLGTensorError e{};
        void *token = nullptr;
        auto code = gpu->open(r.device_index, &token, &e);
        if (code == MLG_TENSOR_OK) {
          c->device = MLG_TENSOR_GPU;
          c->index = r.device_index;
          c->gpu = gpu;
          c->token = token;
        } else if (r.device == MLG_TENSOR_GPU || code != MLG_TENSOR_UNSUPPORTED)
          checked(code, e);
      }
    }
    if (r.device == MLG_TENSOR_GPU && !c->gpu)
      throw DeviceUnavailable("resident MUSA operators unavailable; build "
                              "muDNN plugin with mcc support");
    auto key = id();
    registry().arenas.emplace(key, Arena{c, r.integers[0] != 0, {}, {}, key});
    return key;
  }
  auto &a = arena(r.arena);
  if (r.operation == MLG_RESIDENT_DEVICE_KIND)
    return a.context->device;
  if (r.operation == MLG_RESIDENT_DEVICE_INDEX)
    return a.context->index;
  if (r.operation == MLG_RESIDENT_SYNCHRONIZE) {
    a.context->sync();
    return 0;
  }
  if (r.operation == MLG_RESIDENT_CLOSE) {
    require(a.pins == 0, "ResourceBusy: resident region has owning capabilities");
    std::exception_ptr failure;
    try {
      a.context->sync();
    } catch (...) {
      failure = std::current_exception();
    }
    for (auto key : a.values)
      registry().values.erase(key);
    registry().arenas.erase(r.arena);
    if (failure)
      std::rethrow_exception(failure);
    return 0;
  }
  if (r.operation == MLG_RESIDENT_UPLOAD || r.operation == MLG_RESIDENT_EMPTY) {
    Shape dims;
    if (r.operation == MLG_RESIDENT_UPLOAD) {
      require(r.host, "resident upload Tensor missing");
      validate_view(*r.host);
      require(r.host->dtype == MLG_TENSOR_F32, "resident upload requires F32");
      dims = r.host->rank ? Shape(r.host->dims, r.host->dims + r.host->rank)
                          : Shape{};
    } else
      dims = requested_shape(r);
    auto out = make(a, dims);
    if (a.context->gpu) {
      MLGTensorError e{};
      auto d = out.device();
      if (r.operation == MLG_RESIDENT_UPLOAD)
        checked(a.context->gpu->transfer(a.context->token, r.operation, &d,
                                         r.host, &e),
                e);
      else if (r.integers[0])
        checked(a.context->gpu->run(a.context->token, MLG_RESIDENT_EMPTY, 0,
                                    nullptr, &d, nullptr, r.integers, r.reals,
                                    nullptr, &e),
                e);
    } else if (r.operation == MLG_RESIDENT_UPLOAD) {
      for (size_t i = 0, n = count(dims); i < n; ++i)
        out.storage->data[i] = read(*r.host, i);
    }
    return save(a, std::move(out));
  }
  auto x = value(r.inputs[0]);
  compatible(a, x);
  if (r.operation == MLG_RESIDENT_RETAIN)
    return save(a, std::move(x));
  if (r.operation == MLG_RESIDENT_DOWNLOAD) {
    require(r.host, "resident download Tensor missing");
    validate_view(*r.host);
    require(r.host->dtype == MLG_TENSOR_F32 && r.host->rank == x.dims.size(),
            "resident download dtype/rank mismatch");
    require(std::equal(x.dims.begin(), x.dims.end(), r.host->dims),
            "resident download shape mismatch");
    if (a.context->gpu) {
      MLGTensorError e{};
      auto d = x.device();
      checked(a.context->gpu->transfer(a.context->token, r.operation, &d,
                                       r.host, &e),
              e);
    } else {
      auto v = x.host();
      std::vector<float> staged(count(x.dims));
      for (size_t i = 0; i < staged.size(); ++i)
        staged[i] = read(v, i);
      for (size_t i = 0; i < staged.size(); ++i)
        std::memcpy(static_cast<char *>(r.host->data) + offset(*r.host, i) * 4,
                    &staged[i], 4);
    }
    return 0;
  }
  if (r.operation == MLG_RESIDENT_RESHAPE) {
    auto dims = requested_shape(r);
    require(contiguous(x) && count(dims) == count(x.dims),
            "resident reshape requires contiguous storage and equal elements");
    count(dims, &x.strides);
    x.dims = std::move(dims);
    return save(a, std::move(x));
  }
  if (r.operation == MLG_RESIDENT_SLICE_ROWS) {
    require(!x.dims.empty() && r.integers[0] >= 0 && r.integers[1] >= 0 &&
                r.integers[0] <= x.dims[0] &&
                r.integers[1] <= x.dims[0] - r.integers[0],
            "resident slice range out of bounds");
    x.offset += r.integers[0] * x.strides[0];
    x.dims[0] = r.integers[1];
    return save(a, std::move(x));
  }
  if (r.operation == MLG_RESIDENT_ARGMAX) {
    require(count(x.dims) > 0, "resident argmax requires nonempty Tensor");
    if (a.context->gpu) {
      MLGTensorError e{};
      auto d = x.device();
      int64_t n;
      checked(a.context->gpu->run(a.context->token, r.operation, 1, &d, nullptr,
                                  nullptr, r.integers, r.reals, &n, &e),
              e);
      return n;
    }
    auto v = x.host();
    int64_t best = 0;
    float max = read(v, 0);
    for (size_t i = 1, n = count(x.dims); i < n; ++i) {
      float z = read(v, i);
      if (!std::isnan(max) && (std::isnan(z) || z > max)) {
        max = z;
        best = i;
      }
    }
    return best;
  }
  std::vector<Value> inputs{x};
  Shape dims = x.dims;
  std::unique_ptr<PackedMatrixView> weight;
  if (r.operation == MLG_RESIDENT_LINEAR ||
      r.operation == MLG_RESIDENT_EMBEDDING) {
    weight = std::make_unique<PackedMatrixView>(packed_matrix_view(r.weight));
    require(weight->device == a.context->device &&
                weight->index == a.context->index,
            "resident matrix device mismatch");
    if (r.operation == MLG_RESIDENT_LINEAR) {
      require(x.dims.size() == 2 && x.dims[1] == weight->columns,
              "resident linear shape mismatch");
      dims = {x.dims[0], weight->rows};
    }
  } else if (r.operation == MLG_RESIDENT_RMS_NORM ||
             r.operation == MLG_RESIDENT_MULTIPLY ||
             r.operation == MLG_RESIDENT_ADD ||
             r.operation == MLG_RESIDENT_CONV2D ||
             r.operation == MLG_RESIDENT_AFFINE ||
             r.operation == MLG_RESIDENT_BATCH_NORM ||
             r.operation == MLG_RESIDENT_COPY_ROWS ||
             r.operation == MLG_RESIDENT_SDPA) {
    auto y = value(r.inputs[1]);
    compatible(a, y);
    inputs.push_back(y);
  }
  if (r.operation == MLG_RESIDENT_CONV2D || r.operation == MLG_RESIDENT_AFFINE) {
    auto bias = value(r.inputs[2]);
    compatible(a, bias);
    inputs.push_back(bias);
    const auto &w = inputs[1];
    require(bias.dims.size() == 1, "resident bias must be a vector");
    if (r.operation == MLG_RESIDENT_CONV2D) {
      require(x.dims.size() == 4 && w.dims.size() == 4 &&
                  x.dims[1] == w.dims[1] && w.dims[0] == bias.dims[0] &&
                  w.dims[0] > 0 && w.dims[1] > 0 &&
                  w.dims[2] > 0 && w.dims[3] > 0,
              "resident conv2d expects NCHW/OIHW and matching channels");
      require(r.integers[0] >= 0 && r.integers[0] <= INT32_MAX,
              "resident conv2d invalid padding");
      for (auto d : x.dims) require(d <= INT32_MAX, "resident conv2d dimension exceeds int32");
      for (auto d : w.dims) require(d <= INT32_MAX, "resident conv2d dimension exceeds int32");
      const auto h = x.dims[2] + 2 * r.integers[0] - w.dims[2] + 1;
      const auto width = x.dims[3] + 2 * r.integers[0] - w.dims[3] + 1;
      require(h > 0 && width > 0 && h <= INT32_MAX && width <= INT32_MAX,
              "resident conv2d kernel/padding produces invalid output");
      dims = {x.dims[0], w.dims[0], h, width};
    } else {
      require(x.dims.size() == 2 && w.dims.size() == 2 &&
                  x.dims[1] == w.dims[1] && w.dims[0] == bias.dims[0] &&
                  w.dims[0] > 0 && w.dims[1] > 0 && contiguous(w),
              "resident affine expects [N,I], contiguous [O,I] and [O]");
      dims = {x.dims[0], w.dims[0]};
    }
  } else if (r.operation == MLG_RESIDENT_BATCH_NORM) {
    require(x.dims.size() >= 2 && x.dims[1] > 0 &&
                inputs[1].dims == Shape{4, x.dims[1]} &&
                std::isfinite(r.reals[0]) && r.reals[0] > 0,
            "resident batch_norm expects [N,C,...], [4,C] statistics and positive epsilon");
  } else if (r.operation == MLG_RESIDENT_SOFTMAX) {
    require(x.dims.size() == 2 && x.dims[1] > 0,
            "resident softmax expects nonempty [N,C] features");
  } else if (r.operation == MLG_RESIDENT_RMS_NORM) {
    require(x.dims.size() >= 1 && x.dims.back() > 0 &&
                inputs[1].dims == Shape{x.dims.back()},
            "resident RMSNorm shape mismatch");
    require(std::isfinite(r.reals[0]) && r.reals[0] > 0,
            "resident RMSNorm invalid epsilon");
  } else if (r.operation == MLG_RESIDENT_MULTIPLY ||
             r.operation == MLG_RESIDENT_ADD)
    require(x.dims == inputs[1].dims, "resident elementwise shape mismatch");
  else if (r.operation == MLG_RESIDENT_ROPE)
    require(x.dims.size() == 3 && x.dims[2] > 0 && x.dims[2] % 2 == 0 &&
                r.integers[0] >= 0 && r.integers[0] <= INT32_MAX - x.dims[0] &&
                std::isfinite(r.reals[0]) && r.reals[0] > 0,
            "resident RoPE invalid shape/position/base");
  else if (r.operation == MLG_RESIDENT_SDPA) {
    auto v = value(r.inputs[2]);
    compatible(a, v);
    inputs.push_back(v);
    const auto &k = inputs[1];
    require(x.dims.size() == 3 && k.dims.size() == 3 && k.dims == v.dims &&
                x.dims[2] > 0 && x.dims[1] > 0 && k.dims[1] > 0 &&
                x.dims[1] % k.dims[1] == 0 && x.dims[2] == k.dims[2],
            "resident attention shape mismatch");
    require(r.integers[0] >= x.dims[0] && r.integers[0] <= k.dims[0] &&
                (r.integers[1] == 0 || r.integers[1] == 1),
            "resident attention invalid length/mask");
  } else if (r.operation == MLG_RESIDENT_COPY_ROWS) {
    auto &dest = inputs[1];
    require(
        x.dims.size() >= 1 && x.dims.size() == dest.dims.size() &&
            std::equal(x.dims.begin() + 1, x.dims.end(), dest.dims.begin() + 1),
        "resident copy_rows shape mismatch");
    require(r.integers[0] >= 0 && r.integers[0] <= dest.dims[0] &&
                x.dims[0] <= dest.dims[0] - r.integers[0],
            "resident copy_rows range out of bounds");
  } else
    require(r.operation == MLG_RESIDENT_LINEAR ||
                r.operation == MLG_RESIDENT_RELU ||
                r.operation == MLG_RESIDENT_TANH ||
                r.operation == MLG_RESIDENT_SILU,
            "unknown resident operation");
  if (r.operation == MLG_RESIDENT_COPY_ROWS)
    require(!inputs[1].storage->frozen, "ResourceAccessDenied: shared resident storage is read-only");
  Value out = r.operation == MLG_RESIDENT_COPY_ROWS ? inputs[1] : make(a, dims);
  if (a.context->gpu) {
    std::vector<ResidentDeviceView> views;
    for (const auto &input : inputs)
      views.push_back(input.device());
    ResidentDeviceView w{};
    if (weight) {
      w.rank = 2;
      w.data = const_cast<float *>(weight->data);
      w.dims[0] = weight->rows;
      w.dims[1] = weight->columns;
      w.strides[0] = weight->columns;
      w.strides[1] = 1;
    }
    auto output = out.device();
    MLGTensorError e{};
    checked(a.context->gpu->run(a.context->token, r.operation, views.size(),
                                views.data(), &output, weight ? &w : nullptr,
                                r.integers, r.reals, nullptr, &e),
            e);
  } else if (r.operation == MLG_RESIDENT_LINEAR) {
    auto in = x.host(), output = out.host();
    MLGTensorPackedRequest q{};
    q.struct_size = sizeof(q);
    q.operation = MLG_PACKED_LINEAR;
    q.handle = r.weight;
    q.input = &in;
    q.output = &output;
    uint64_t n;
    MLGTensorError e{};
    checked(packed_api()->execute(&q, &n, &e), e);
  } else if (r.operation == MLG_RESIDENT_BATCH_NORM) {
    std::vector<Value> parameters{x};
    for (unsigned row = 0; row < 4; ++row) {
      auto parameter = inputs[1];
      parameter.offset += row * parameter.strides[0];
      parameter.dims = {x.dims[1]};
      parameter.strides = {parameter.strides[1]};
      parameters.push_back(std::move(parameter));
    }
    cpu_apply(MLG_TENSOR_APPLY_BATCH_NORM, parameters, out, r);
  } else if (r.operation == MLG_RESIDENT_AFFINE) {
    auto transposed = inputs[1];
    std::swap(transposed.dims[0], transposed.dims[1]);
    std::swap(transposed.strides[0], transposed.strides[1]);
    cpu_apply(MLG_TENSOR_APPLY_MATMUL, {x, transposed}, out, r);
    const auto bias = inputs[2].host();
    for (size_t i = 0, n = count(dims); i < n; ++i)
      out.storage->data[i] += read(bias, i % dims[1]);
  } else if (r.operation == MLG_RESIDENT_SOFTMAX) {
    cpu_apply(MLG_TENSOR_APPLY_LOG_SOFTMAX, inputs, out, r);
    for (size_t i = 0, n = count(dims); i < n; ++i)
      out.storage->data[i] = std::exp(out.storage->data[i]);
  } else if (r.operation == MLG_RESIDENT_ADD) {
    auto left = x.host(), right = inputs[1].host();
    for (size_t i = 0, n = count(dims); i < n; ++i)
      out.storage->data[i] = read(left, i) + read(right, i);
  } else {
    uint32_t op =
        r.operation == MLG_RESIDENT_RMS_NORM   ? MLG_TENSOR_APPLY_RMS_NORM
        : r.operation == MLG_RESIDENT_CONV2D   ? MLG_TENSOR_APPLY_CONV2D
        : r.operation == MLG_RESIDENT_RELU     ? MLG_TENSOR_APPLY_RELU
        : r.operation == MLG_RESIDENT_TANH     ? MLG_TENSOR_APPLY_TANH
        : r.operation == MLG_RESIDENT_SILU     ? MLG_TENSOR_APPLY_SILU
        : r.operation == MLG_RESIDENT_MULTIPLY ? MLG_TENSOR_APPLY_MULTIPLY
        : r.operation == MLG_RESIDENT_ROPE     ? MLG_TENSOR_APPLY_ROPE
        : r.operation == MLG_RESIDENT_SDPA     ? MLG_TENSOR_APPLY_SDPA
                                               : MLG_TENSOR_APPLY_COPY_ROWS;
    auto read_inputs = inputs;
    if (r.operation == MLG_RESIDENT_COPY_ROWS)
      read_inputs.resize(1);
    cpu_apply(op, read_inputs, out, r);
  }
  if (weight)
    a.dependencies.push_back(weight->owner);
  if (r.operation == MLG_RESIDENT_COPY_ROWS)
    return 0;
  return save(a, std::move(out));
}
uint32_t dispatch(const MLGTensorResidentRequest *r, int64_t *result,
                  MLGTensorError *error) {
  std::lock_guard<std::recursive_mutex> lock(registry_mutex);
  if (error)
    error->message[0] = 0;
  if (result)
    *result = 0;
  try {
    require(r && r->struct_size >= sizeof(*r) && result,
            "resident request ABI mismatch");
    // Embedding takes Host I64 indices rather than an activation handle.
    if (r->operation == MLG_RESIDENT_EMBEDDING) {
      auto &a = arena(r->arena);
      require(r->host, "resident embedding indices missing");
      validate_view(*r->host);
      require(r->host->dtype == MLG_TENSOR_I64 && r->host->rank == 1,
              "resident embedding requires I64 vector");
      auto w = packed_matrix_view(r->weight);
      require(w.device == a.context->device && w.index == a.context->index,
              "resident embedding device mismatch");
      auto out = make(a, {r->host->dims[0], w.columns});
      if (a.context->gpu) {
        ResidentDeviceView weight{};
        weight.data = const_cast<float *>(w.data);
        weight.rank = 2;
        weight.dims[0] = w.rows;
        weight.dims[1] = w.columns;
        weight.strides[0] = w.columns;
        weight.strides[1] = 1;
        // Validate indices before any launch; upload only the small ID vector.
        std::vector<int64_t> ids(r->host->dims[0]);
        for (size_t i = 0; i < ids.size(); ++i) {
          std::memcpy(&ids[i],
                      static_cast<const char *>(r->host->data) +
                          offset(*r->host, i) * 8,
                      8);
          require(ids[i] >= 0 && ids[i] < w.rows,
                  "resident embedding index out of bounds");
        }
        MLGTensorView host = *r->host;
        Shape d{int64_t(ids.size())}, steps{1};
        host.dims = d.data();
        host.strides = steps.data();
        host.offset = 0;
        host.storage_elements = ids.size();
        host.data = ids.data();
        auto output = out.device();
        // transfer(EMBEDDING) receives the read-only matrix as device view.
        // output pointer/shape is supplied through a two-view descriptor array.
        ResidentDeviceView pair[]{weight, output};
        MLGTensorError e{};
        checked(a.context->gpu->transfer(
                    a.context->token, MLG_RESIDENT_EMBEDDING, pair, &host, &e),
                e);
      } else {
        auto output = out.host();
        MLGTensorPackedRequest q{};
        q.struct_size = sizeof(q);
        q.operation = MLG_PACKED_GATHER;
        q.handle = r->weight;
        q.input = r->host;
        q.output = &output;
        uint64_t n;
        MLGTensorError e{};
        checked(packed_api()->execute(&q, &n, &e), e);
      }
      a.dependencies.push_back(w.owner);
      *result = save(a, std::move(out));
    } else
      *result = execute(*r);
    // One ordered operation at a time. Complete device work before publishing
    // results or releasing the registry lock, including cross-thread users.
    const auto key = r->operation == MLG_RESIDENT_OPEN ? uint64_t(*result) : r->arena;
    const auto current = registry().arenas.find(key);
    if (current != registry().arenas.end()) current->second.context->sync();
    return MLG_TENSOR_OK;
  } catch (const DeviceUnavailable &e) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_UNSUPPORTED;
  } catch (const std::bad_alloc &) {
    if (error)
      std::snprintf(error->message, sizeof(error->message),
                    "resident allocation failed");
    return MLG_TENSOR_NO_MEMORY;
  } catch (const std::invalid_argument &e) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_INVALID;
  } catch (const std::exception &e) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_INTERNAL;
  }
}
uint32_t stats(uint64_t key, MLGTensorResidentStats *out,
               MLGTensorError *error) {
  std::lock_guard<std::recursive_mutex> lock(registry_mutex);
  try {
    require(out && out->struct_size >= sizeof(*out),
            "resident statistics ABI mismatch");
    auto &a = arena(key);
    *out = {sizeof(*out), 0, 0, 0, 0, 0, 0};
    if (a.context->gpu)
      a.context->gpu->stats(a.context->token, out);
    return MLG_TENSOR_OK;
  } catch (const std::exception &e) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_INVALID;
  }
}
struct Pin { uint64_t region; };
uint32_t info(uint64_t key, MLGTensorResidentInfo* out, MLGTensorError* error) {
  std::lock_guard<std::recursive_mutex> lock(registry_mutex);
  try {
    require(out && out->struct_size >= sizeof(*out), "resident info ABI mismatch");
    const auto& v = value(key);
    *out = {sizeof(*out), v.storage->context->device, v.storage->context->index,
            v.region, v.storage->identity, v.storage->count * sizeof(float)};
    return MLG_TENSOR_OK;
  } catch (const std::exception& e) {
    if (error) std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_INVALID;
  }
}
uint32_t pin(uint64_t key, void** out, MLGTensorError* error) {
  std::lock_guard<std::recursive_mutex> lock(registry_mutex);
  try {
    require(out, "resident pin output missing"); *out = nullptr;
    const auto& v = value(key); auto& a = arena(v.region);
    a.context->sync(); v.storage->context->sync();
    auto token = std::make_unique<Pin>(Pin{v.region});
    ++a.pins; *out = token.release(); return MLG_TENSOR_OK;
  } catch (const std::exception& e) {
    if (error) std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_INVALID;
  }
}
void close_deferred(uint64_t key) {
  std::lock_guard<std::recursive_mutex> lock(registry_mutex);
  const auto found = registry().arenas.find(key);
  if (found == registry().arenas.end()) return;
  auto& a = found->second; a.deferred = true;
  if (a.pins) return;
  try { a.context->sync(); } catch (...) {}
  for (auto id : a.values) registry().values.erase(id);
  registry().arenas.erase(found);
}
void unpin(void* raw) {
  if (!raw) return;
  std::unique_ptr<Pin> token(static_cast<Pin*>(raw));
  std::lock_guard<std::recursive_mutex> lock(registry_mutex);
  const auto found = registry().arenas.find(token->region);
  if (found == registry().arenas.end()) return;
  auto& a = found->second;
  if (a.pins) --a.pins;
  if (!a.pins && a.deferred) close_deferred(token->region);
}
uint32_t freeze(uint64_t key, MLGTensorError* error) {
  std::lock_guard<std::recursive_mutex> lock(registry_mutex);
  try { auto& v = value(key); v.storage->context->sync(); v.storage->frozen = true; return MLG_TENSOR_OK; }
  catch (const std::exception& e) {
    if (error) std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_INVALID;
  }
}
void release_value(uint64_t key) {
  std::lock_guard<std::recursive_mutex> lock(registry_mutex);
  const auto found = registry().values.find(key);
  if (found == registry().values.end()) return;
  const auto origin = found->second.region;
  try { found->second.storage->context->sync(); } catch (...) {}
  const auto a = registry().arenas.find(origin);
  if (a != registry().arenas.end()) {
    auto& ids = a->second.values;
    ids.erase(std::remove(ids.begin(), ids.end(), key), ids.end());
  }
  registry().values.erase(found);
}
const MLGTensorResidentV1 api{sizeof(MLGTensorResidentV1), dispatch, stats, info, pin, unpin, freeze, close_deferred, release_value};
} // namespace
const MLGTensorResidentV1 *resident_api() { return &api; }
} // namespace mulang_tensor
