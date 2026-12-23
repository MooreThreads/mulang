#include "device.hpp"
#include "profile.hpp"
#include "scratch_pool.hpp"
#include <atomic>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>
#ifdef MLG_TENSOR_HAS_CBLAS
#include <cblas.h>
#endif
#ifdef MLG_TENSOR_HAS_MUBLAS
#include <dlfcn.h>
#include <fcntl.h>
#include <mublas_v2.h>
#include <unistd.h>
#endif

namespace mulang_tensor {
namespace {
std::atomic<uint64_t> calls{0};
#ifdef MLG_TENSOR_HAS_MUBLAS
struct Api {
  void *runtime = nullptr;
  void *blas = nullptr;
  decltype(&musaGetDeviceCount) count = nullptr;
  decltype(&musaGetDeviceProperties) properties = nullptr;
  decltype(&musaGetDevice) get_device = nullptr;
  decltype(&musaSetDevice) set_device = nullptr;
  musaError_t (*allocate)(void **, size_t) = nullptr;
  decltype(&musaFree) free = nullptr;
  decltype(&musaMemcpy) copy = nullptr;
  decltype(&musaMemcpyAsync) copy_async = nullptr;
  musaError_t (*allocate_host)(void **, size_t) = nullptr;
  decltype(&musaFreeHost) free_host = nullptr;
  decltype(&musaGetErrorString) error_string = nullptr;
  decltype(&musaStreamCreate) stream_create = nullptr;
  decltype(&musaStreamDestroy) stream_destroy = nullptr;
  decltype(&musaStreamSynchronize) synchronize = nullptr;
  decltype(&mublasCreate) create = nullptr;
  decltype(&mublasDestroy) destroy = nullptr;
  decltype(&mublasSetStream) set_stream = nullptr;
  decltype(&mublasSetMathMode) math_mode = nullptr;
  decltype(&mublasSetPointerMode) pointer_mode = nullptr;
  decltype(&mublasSgemm) sgemm = nullptr;
  decltype(&mublasSgemv) sgemv = nullptr;
  decltype(&mublasDgemm) dgemm = nullptr;
  std::vector<std::string> names;
  std::string status;
  static void *library(const char *name, const char *version) {
    // Honor the normal loader path first, then SDK paths. No hard dependency.
    for (const auto *soname : {name, version})
      if (void *p = dlopen(soname, RTLD_NOW | RTLD_LOCAL))
        return p;
    std::vector<std::string> directories;
    if (const char *home = std::getenv("MUSA_HOME"))
      directories.push_back(std::string(home) + "/lib");
    directories.emplace_back(MLG_MUSA_LIBRARY_DIR);
    for (const auto &directory : directories)
      for (const auto *soname : {name, version})
        if (void *p = dlopen((directory + "/" + soname).c_str(),
                             RTLD_NOW | RTLD_LOCAL))
          return p;
    throw DeviceUnavailable(std::string("could not load ") + name);
  }
  template <class T>
  static void symbol(void *library, T &value, const char *name) {
    value = reinterpret_cast<T>(dlsym(library, name));
    if (!value)
      throw DeviceUnavailable(std::string("missing MUSA/muBLAS symbol: ") +
                              name);
  }
  Api() {
    ProfileScope timing("device.runtime_discovery");
    try {
      // On Linux the SDK prints a platform initialization error to stdout if
      // no driver nodes are visible (for example in a CPU-only container).
      // Check visibility first; never redirect process-wide stdout to probe.
      bool visible = false;
      std::error_code error;
      for (const auto &entry :
           std::filesystem::directory_iterator("/dev", error)) {
        const auto name = entry.path().filename().string();
        if ((name.rfind("mtgpu", 0) == 0 || name.rfind("musa", 0) == 0) &&
            entry.is_character_file(error)) {
          const int descriptor =
              ::open(entry.path().c_str(), O_RDWR | O_CLOEXEC);
          if (descriptor >= 0) {
            ::close(descriptor);
            visible = true;
            break;
          }
        }
      }
      if (!visible)
        throw DeviceUnavailable("no accessible MUSA GPU device nodes");
      runtime = library("libmusart.so", "libmusart.so.5");
#define MUSA(member, name) symbol(runtime, member, name)
      MUSA(count, "musaGetDeviceCount");
      MUSA(properties, "musaGetDeviceProperties_v2");
      MUSA(get_device, "musaGetDevice");
      MUSA(set_device, "musaSetDevice");
      MUSA(allocate, "musaMalloc");
      MUSA(free, "musaFree");
      MUSA(copy, "musaMemcpy");
      MUSA(copy_async, "musaMemcpyAsync");
      MUSA(allocate_host, "musaMallocHost");
      MUSA(free_host, "musaFreeHost");
      MUSA(error_string, "musaGetErrorString");
      MUSA(stream_create, "musaStreamCreate");
      MUSA(stream_destroy, "musaStreamDestroy");
      MUSA(synchronize, "musaStreamSynchronize");
#undef MUSA
      int n = 0;
      auto code = count(&n);
      if (code != musaSuccess)
        throw DeviceUnavailable(std::string("MUSA device probe: ") +
                                error_string(code));
      if (n <= 0)
        throw DeviceUnavailable("no MUSA GPU devices available");
      blas = library("libmublas.so", "libmublas.so.1");
#define BLAS(member, name) symbol(blas, member, name)
      BLAS(create, "mublasCreate");
      BLAS(destroy, "mublasDestroy");
      BLAS(set_stream, "mublasSetStream");
      BLAS(math_mode, "mublasSetMathMode");
      BLAS(pointer_mode, "mublasSetPointerMode");
      BLAS(sgemm, "mublasSgemm");
      BLAS(sgemv, "mublasSgemv");
      BLAS(dgemm, "mublasDgemm");
#undef BLAS
      for (int i = 0; i < n; ++i) {
        musaDeviceProp p{};
        code = properties(&p, i);
        if (code != musaSuccess)
          throw DeviceUnavailable("MUSA device properties unavailable");
        names.emplace_back(p.name);
      }
      status = "MUSA/muBLAS available";
    } catch (const std::exception &error) {
      names.clear();
      status = error.what();
    }
  }
};
// Process-lifetime library handles outlive every thread-local execution
// context.
Api &api() {
  static auto *value = new Api;
  return *value;
}
void runtime_check(musaError_t code, const char *operation) {
  if (code != musaSuccess)
    throw std::runtime_error(std::string(operation) + ": " +
                             api().error_string(code));
}
void blas_check(mublasStatus code, const char *operation) {
  if (code == MUBLAS_STATUS_ARCH_MISMATCH ||
      code == MUBLAS_STATUS_NOT_SUPPORTED)
    throw DeviceUnavailable(std::string(operation) +
                            ": unsupported GPU operation (muBLAS status " +
                            std::to_string(code) + ")");
  if (code != MUBLAS_STATUS_SUCCESS)
    throw std::runtime_error(std::string(operation) + ": muBLAS status " +
                             std::to_string(code));
}
struct DeviceScope {
  int previous = -1;
  explicit DeviceScope(int index) {
    runtime_check(api().get_device(&previous), "musaGetDevice");
    runtime_check(api().set_device(index), "musaSetDevice");
  }
  ~DeviceScope() {
    if (previous >= 0)
      api().set_device(previous);
  }
};
void *scratch_device_allocate(size_t bytes) {
  ProfileScope timing("pool.device_malloc");
  void *pointer = nullptr;
  runtime_check(api().allocate(&pointer, bytes), "musaMalloc scratch");
  return pointer;
}
void scratch_device_free(void *pointer) { api().free(pointer); }
void *scratch_host_allocate(size_t bytes) {
  ProfileScope timing("pool.host_malloc");
  void *pointer = nullptr;
  runtime_check(api().allocate_host(&pointer, bytes), "musaMallocHost scratch");
  return pointer;
}
void scratch_host_free(void *pointer) { api().free_host(pointer); }
struct Context {
  ScratchPool device_pool{scratch_device_allocate, scratch_device_free,
                          32u << 20};
  ScratchPool host_pool{scratch_host_allocate, scratch_host_free, 8u << 20};
  int index;
  musaStream_t stream = nullptr;
  mublasHandle_t handle = nullptr;
  explicit Context(int device) : index(device) {
    runtime_check(api().stream_create(&stream), "musaStreamCreate");
    try {
      blas_check(api().create(&handle), "mublasCreate");
      blas_check(api().set_stream(handle, stream), "mublasSetStream");
      blas_check(api().pointer_mode(handle, MUBLAS_POINTER_MODE_HOST),
                 "mublasSetPointerMode");
      // Ordinary F32/F64 computation; do not silently opt into TF32/FP16 math.
      blas_check(api().math_mode(handle, MUBLAS_PEDANTIC_MATH),
                 "mublasSetMathMode");
    } catch (...) {
      if (handle)
        api().destroy(handle);
      api().stream_destroy(stream);
      throw;
    }
  }
  ~Context() {
    int previous = -1;
    api().get_device(&previous);
    api().set_device(index);
    api().synchronize(stream);
    device_pool.clear();
    host_pool.clear();
    api().destroy(handle);
    api().stream_destroy(stream);
    if (previous >= 0)
      api().set_device(previous);
  }
};
Context &context(int index) {
  thread_local std::unordered_map<int, std::unique_ptr<Context>> contexts;
  auto &item = contexts[index];
  if (!item)
    item = std::make_unique<Context>(index);
  return *item;
}
struct Buffer {
  ScratchPool *pool = nullptr;
  ScratchPool::Lease lease;
  void *pointer = nullptr;
  Buffer(ScratchPool &source, size_t bytes)
      : pool(&source), lease(source.take(bytes)), pointer(lease.pointer) {}
  Buffer(const Buffer &) = delete;
  Buffer &operator=(const Buffer &) = delete;
  explicit Buffer(size_t bytes) {
    ProfileScope timing("blas.malloc");
    runtime_check(api().allocate(&pointer, bytes), "musaMalloc");
  }
  ~Buffer() {
    ProfileScope timing("blas.free");
    if (pool)
      pool->give(lease);
    else if (pointer)
      api().free(pointer);
  }
};
#endif
int32_t gpu_count() {
#ifdef MLG_TENSOR_HAS_MUBLAS
  return static_cast<int32_t>(api().names.size());
#else
  return 0;
#endif
}
const char *gpu_name(int32_t index) {
#ifdef MLG_TENSOR_HAS_MUBLAS
  if (index >= 0 && index < gpu_count())
    return api().names[index].c_str();
#endif
  (void)index;
  return nullptr;
}
const char *status() {
#ifdef MLG_TENSOR_HAS_MUBLAS
  return api().status.c_str();
#else
  return "Tensor backend built without MUSA/muBLAS support";
#endif
}
uint64_t gpu_calls() { return calls.load(std::memory_order_relaxed); }
const MLGTensorRuntimeV1 runtime{sizeof(MLGTensorRuntimeV1), gpu_count,
                                 gpu_name, status, gpu_calls};
} // namespace
const MLGTensorRuntimeV1 *runtime_api() { return &runtime; }
void validate_device(uint32_t device, int32_t index, bool gpu_operation) {
  if (device > MLG_TENSOR_GPU || index < 0 ||
      (device != MLG_TENSOR_GPU && index != 0))
    throw DeviceUnavailable("invalid Tensor execution device or index");
  if (device == MLG_TENSOR_GPU) {
    if (index >= gpu_count())
      throw DeviceUnavailable(std::string("Tensor GPU device unavailable: ") +
                              status());
    if (!gpu_operation)
      throw DeviceUnavailable(
          "Tensor operation has no GPU device implementation");
  }
}
bool gpu_candidate(uint32_t device, int32_t index, size_t m, size_t n,
                   size_t k) {
  validate_device(device, index, true);
  if (device == MLG_TENSOR_CPU || !m || !n || !k)
    return false;
  if (device == MLG_TENSOR_AUTO &&
      (!gpu_count() || double(m) * double(n) * double(k) < 1048576.0))
    return false;
  if (m > INT_MAX || n > INT_MAX || k > INT_MAX) {
    if (device == MLG_TENSOR_GPU)
      throw DeviceUnavailable("muBLAS matrix dimensions must fit Int32");
    return false;
  }
  return true;
}
bool gpu_gemm(uint32_t device, int32_t index, uint32_t dtype, size_t m,
              size_t n, size_t k, const void *a, const void *b, void *c) {
  if (!gpu_candidate(device, index, m, n, k))
    return false;
#ifdef MLG_TENSOR_HAS_MUBLAS
  try {
    DeviceScope scope(index);
    auto &execution = context(index);
    const size_t bytes = dtype == MLG_TENSOR_F32 ? 4 : 8;
    if (m > SIZE_MAX / bytes / k || k > SIZE_MAX / bytes / n ||
        m > SIZE_MAX / bytes / n)
      throw std::invalid_argument("muBLAS byte size overflow");
    Buffer left(m * k * bytes), right(k * n * bytes), output(m * n * bytes);
    struct Complete {
      Context &execution;
      ~Complete() { api().synchronize(execution.stream); }
    } complete{execution};
    runtime_check(
        api().copy(left.pointer, a, m * k * bytes, musaMemcpyHostToDevice),
        "musaMemcpy input A");
    runtime_check(
        api().copy(right.pointer, b, k * n * bytes, musaMemcpyHostToDevice),
        "musaMemcpy input B");
    // Row-major C=A*B is column-major C^T=B^T*A^T. Swap A/B and m/n;
    // host payload stays in row-major order without transposing or boxing.
    if (dtype == MLG_TENSOR_F32) {
      const float one = 1, zero = 0;
      blas_check(api().sgemm(execution.handle, MUBLAS_OP_N, MUBLAS_OP_N, n, m,
                             k, &one, static_cast<const float *>(right.pointer),
                             n, static_cast<const float *>(left.pointer), k,
                             &zero, static_cast<float *>(output.pointer), n),
                 "mublasSgemm");
    } else {
      const double one = 1, zero = 0;
      blas_check(api().dgemm(execution.handle, MUBLAS_OP_N, MUBLAS_OP_N, n, m,
                             k, &one,
                             static_cast<const double *>(right.pointer), n,
                             static_cast<const double *>(left.pointer), k,
                             &zero, static_cast<double *>(output.pointer), n),
                 "mublasDgemm");
    }
    runtime_check(api().synchronize(execution.stream), "musaStreamSynchronize");
    runtime_check(
        api().copy(c, output.pointer, m * n * bytes, musaMemcpyDeviceToHost),
        "musaMemcpy output");
    calls.fetch_add(1, std::memory_order_relaxed);
    return true;
  } catch (const DeviceUnavailable &) {
    if (device == MLG_TENSOR_GPU)
      throw;
    return false;
  }
#else
  (void)dtype;
  (void)a;
  (void)b;
  (void)c;
  return false;
#endif
}

namespace {
void packed_require(bool yes, const char *message) {
  if (!yes)
    throw std::invalid_argument(message);
}
size_t packed_count(const MLGTensorView &v) {
  uint64_t n = 0;
  MLGTensorError e{};
  if (mulang_tensor_backend_v1()->layout(v.rank, v.dims, nullptr, &n, &e))
    throw std::invalid_argument(e.message);
  return n;
}
size_t packed_offset(const MLGTensorView &v, size_t i) {
  size_t p = v.offset;
  for (size_t a = v.rank; a > 0; --a) {
    p += (i % v.dims[a - 1]) * v.strides[a - 1];
    i /= v.dims[a - 1];
  }
  return p;
}
template <class T> T packed_get(const MLGTensorView &v, size_t i) {
  T x;
  std::memcpy(
      &x, static_cast<const char *>(v.data) + packed_offset(v, i) * sizeof(T),
      sizeof(T));
  return x;
}
void packed_commit(const std::vector<float> &data, const MLGTensorView &v) {
  for (size_t i = 0; i < data.size(); ++i)
    std::memcpy(static_cast<char *>(v.data) + packed_offset(v, i) * 4, &data[i],
                4);
}
struct PackedMatrix {
  int64_t rows, columns;
  uint32_t device;
  int32_t index;
  size_t bytes;
  void *mapping = MAP_FAILED;
#ifdef MLG_TENSOR_HAS_MUBLAS
  void *gpu = nullptr;
#endif
  PackedMatrix(int64_t r, int64_t c, uint32_t d, int32_t i)
      : rows(r), columns(c), device(d), index(i),
        bytes(size_t(r) * size_t(c) * 4) {}
  ~PackedMatrix() {
#ifdef MLG_TENSOR_HAS_MUBLAS
    if (gpu) {
      int previous = -1;
      api().get_device(&previous);
      api().set_device(index);
      api().free(gpu);
      if (previous >= 0)
        api().set_device(previous);
    }
#endif
    if (mapping != MAP_FAILED)
      munmap(mapping, bytes);
  }
};
std::atomic<uint64_t> next_packed{1};
thread_local std::unordered_map<uint64_t, std::shared_ptr<PackedMatrix>>
    packed_handles;
thread_local std::unordered_map<std::string, std::weak_ptr<PackedMatrix>>
    packed_cache;
std::string packed_path(const MLGTensorPackedRequest &r) {
  packed_require(r.path && r.path_size > 0 && r.path_size <= 4096,
                 "invalid packed matrix path");
  std::string p(r.path, r.path_size);
  packed_require(p.find('\0') == std::string::npos, "packed path contains NUL");
  return std::filesystem::canonical(p).string();
}
std::shared_ptr<PackedMatrix> packed_load(const MLGTensorPackedRequest &r) {
  packed_require(r.rows > 0 && r.columns > 0 && r.rows <= INT_MAX &&
                     r.columns <= INT_MAX,
                 "packed matrix dimensions must be positive Int32");
  packed_require(uint64_t(r.rows) <= SIZE_MAX / 4 / uint64_t(r.columns),
                 "packed matrix size overflow");
  validate_device(r.device, r.device_index, true);
  uint32_t device = r.device;
  if (device == MLG_TENSOR_AUTO)
    device = gpu_count() > 0 ? MLG_TENSOR_GPU : MLG_TENSOR_CPU;
  const auto path = packed_path(r);
  const auto key = path + ":" + std::to_string(r.rows) + ":" +
                   std::to_string(r.columns) + ":" + std::to_string(device) +
                   ":" + std::to_string(r.device_index);
  auto &cached = packed_cache[key];
  if (auto result = cached.lock())
    return result;
  auto result =
      std::make_shared<PackedMatrix>(r.rows, r.columns, device, r.device_index);
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  packed_require(fd >= 0, "cannot open packed matrix");
  struct stat st {};
  const bool valid = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
                     uint64_t(st.st_size) == result->bytes;
  if (!valid) {
    ::close(fd);
    throw std::invalid_argument("packed matrix file size does not match shape");
  }
  result->mapping = mmap(nullptr, result->bytes, PROT_READ, MAP_PRIVATE, fd, 0);
  ::close(fd);
  packed_require(result->mapping != MAP_FAILED, "cannot map packed matrix");
#ifdef MLG_TENSOR_HAS_MUBLAS
  if (device == MLG_TENSOR_GPU) {
    DeviceScope scope(r.device_index);
    runtime_check(api().allocate(&result->gpu, result->bytes),
                  "musaMalloc packed weight");
    runtime_check(api().copy(result->gpu, result->mapping, result->bytes,
                             musaMemcpyHostToDevice),
                  "upload packed weight");
    munmap(result->mapping, result->bytes);
    result->mapping = MAP_FAILED;
  }
#endif
  cached = result;
  return result;
}
void packed_linear(PackedMatrix &weight, const MLGTensorView &x,
                   const MLGTensorView &y) {
  ProfileScope timing("packed.linear");
  validate_view(x);
  validate_view(y);
  packed_require(x.dtype == MLG_TENSOR_F32 && y.dtype == MLG_TENSOR_F32 &&
                     x.rank == 2 && y.rank == 2,
                 "packed linear requires F32 matrices");
  packed_require(x.dims[1] == weight.columns && y.dims[0] == x.dims[0] &&
                     y.dims[1] == weight.rows,
                 "packed linear shape mismatch");
  const auto m = x.dims[0], n = weight.rows, k = weight.columns;
  packed_require(m <= INT_MAX, "packed batch dimension too large");
  std::vector<float> input(packed_count(x)), result(packed_count(y), 0.0f);
  for (size_t i = 0; i < input.size(); ++i)
    input[i] = packed_get<float>(x, i);
  if (m == 0)
    return;
#ifdef MLG_TENSOR_HAS_MUBLAS
  if (weight.device == MLG_TENSOR_GPU) {
    DeviceScope scope(weight.index);
    auto &execution = context(weight.index);
    Buffer source(execution.device_pool, input.size() * 4),
        destination(execution.device_pool, result.size() * 4);
    Buffer host_input(execution.host_pool, input.size() * 4),
        host_output(execution.host_pool, result.size() * 4);
    struct Complete {
      Context &c;
      bool pending = false;
      ~Complete() {
        if (pending)
          api().synchronize(c.stream);
      }
    } complete{execution};
    std::memcpy(host_input.pointer, input.data(), input.size() * 4);
    complete.pending = true;
    {
      ProfileScope transfer("packed.upload");
      runtime_check(api().copy_async(source.pointer, host_input.pointer,
                                     input.size() * 4, musaMemcpyHostToDevice,
                                     execution.stream),
                    "upload linear input");
    }
    {
      ProfileScope compute(m == 1 ? "packed.gemv_launch"
                                  : "packed.gemm_launch");
      const float one = 1, zero = 0;
      // A one-token decode is a matrix-vector product. GEMV avoids the GEMM
      // kernel's small-batch overhead while retaining the original F32 weights.
      bool matrix = true;
      if (m == 1) {
        const auto status =
            api().sgemv(execution.handle, MUBLAS_OP_T, k, n, &one,
                        static_cast<const float *>(weight.gpu), k,
                        static_cast<const float *>(source.pointer), 1, &zero,
                        static_cast<float *>(destination.pointer), 1);
        if (status != MUBLAS_STATUS_NOT_SUPPORTED &&
            status != MUBLAS_STATUS_ARCH_MISMATCH) {
          blas_check(status, "packed mublasSgemv");
          matrix = false;
        }
      }
      if (matrix)
        blas_check(api().sgemm(execution.handle, MUBLAS_OP_T, MUBLAS_OP_N, n, m,
                               k, &one, static_cast<const float *>(weight.gpu),
                               k, static_cast<const float *>(source.pointer), k,
                               &zero, static_cast<float *>(destination.pointer),
                               n),
                   "packed mublasSgemm");
    }
    {
      ProfileScope transfer("packed.download_queue");
      runtime_check(api().copy_async(host_output.pointer, destination.pointer,
                                     result.size() * 4, musaMemcpyDeviceToHost,
                                     execution.stream),
                    "download linear output");
    }
    {
      ProfileScope wait("packed.stream_wait");
      runtime_check(api().synchronize(execution.stream),
                    "packed linear synchronize");
    }
    complete.pending = false;
    std::memcpy(result.data(), host_output.pointer, result.size() * 4);
    calls.fetch_add(1, std::memory_order_relaxed);
  } else
#endif
  {
    const auto *w = static_cast<const float *>(weight.mapping);
#ifdef MLG_TENSOR_HAS_CBLAS
    cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, m, n, k, 1.0f,
                input.data(), k, w, k, 0.0f, result.data(), n);
#else
    for (int64_t row = 0; row < m; ++row)
      for (int64_t out = 0; out < n; ++out) {
        float sum = 0;
        for (int64_t col = 0; col < k; ++col)
          sum += input[row * k + col] * w[out * k + col];
        result[row * n + out] = sum;
      }
#endif
  }
  packed_commit(result, y);
}
void packed_gather(PackedMatrix &weight, const MLGTensorView &ids,
                   const MLGTensorView &y) {
  validate_view(ids);
  validate_view(y);
  packed_require(ids.dtype == MLG_TENSOR_I64 && ids.rank == 1 &&
                     y.dtype == MLG_TENSOR_F32 && y.rank == 2 &&
                     y.dims[0] == ids.dims[0] && y.dims[1] == weight.columns,
                 "packed gather shape or dtype mismatch");
  std::vector<int64_t> indices(packed_count(ids));
  for (size_t i = 0; i < indices.size(); ++i) {
    indices[i] = packed_get<int64_t>(ids, i);
    packed_require(indices[i] >= 0 && indices[i] < weight.rows,
                   "packed gather index out of range");
  }
  std::vector<float> result(packed_count(y));
#ifdef MLG_TENSOR_HAS_MUBLAS
  if (weight.device == MLG_TENSOR_GPU) {
    DeviceScope scope(weight.index);
    for (size_t i = 0; i < indices.size(); ++i)
      runtime_check(api().copy(result.data() + i * weight.columns,
                               static_cast<const float *>(weight.gpu) +
                                   indices[i] * weight.columns,
                               weight.columns * 4, musaMemcpyDeviceToHost),
                    "gather packed embedding");
  } else
#endif
    for (size_t i = 0; i < indices.size(); ++i)
      std::memcpy(result.data() + i * weight.columns,
                  static_cast<const float *>(weight.mapping) +
                      indices[i] * weight.columns,
                  weight.columns * 4);
  packed_commit(result, y);
}
uint32_t packed_execute(const MLGTensorPackedRequest *request, uint64_t *handle,
                        MLGTensorError *error) {
  if (error)
    error->message[0] = 0;
  if (handle)
    *handle = 0;
  try {
    packed_require(request && request->struct_size >= sizeof(*request) &&
                       handle,
                   "packed request ABI mismatch");
    const auto &r = *request;
    if (r.operation == MLG_PACKED_LOAD) {
      auto item = packed_load(r);
      auto id = next_packed.fetch_add(1);
      packed_require(id <= INT64_MAX, "packed handle overflow");
      packed_handles[id] = std::move(item);
      *handle = id;
      return MLG_TENSOR_OK;
    }
    if (r.operation == MLG_PACKED_VECTOR) {
      packed_require(r.output, "packed read output missing");
      validate_view(*r.output);
      packed_require(r.output->dtype == MLG_TENSOR_F32,
                     "raw tensor read requires F32");
      const auto path = packed_path(r);
      const auto n = packed_count(*r.output);
      packed_require(n <= SIZE_MAX / 4 &&
                         std::filesystem::file_size(path) == n * 4,
                     "raw tensor file size mismatch");
      std::vector<float> data(n);
      std::ifstream input(path, std::ios::binary);
      input.read(reinterpret_cast<char *>(data.data()), n * 4);
      packed_require(bool(input), "raw tensor read failed");
      packed_commit(data, *r.output);
      return MLG_TENSOR_OK;
    }
    auto found = packed_handles.find(r.handle);
    packed_require(found != packed_handles.end(),
                   "unknown or released packed tensor handle");
    if (r.operation == MLG_PACKED_RELEASE) {
      packed_handles.erase(found);
      return MLG_TENSOR_OK;
    }
    packed_require(r.input && r.output, "packed input/output missing");
    if (r.operation == MLG_PACKED_LINEAR)
      packed_linear(*found->second, *r.input, *r.output);
    else if (r.operation == MLG_PACKED_GATHER)
      packed_gather(*found->second, *r.input, *r.output);
    else
      throw std::invalid_argument("unknown packed tensor operation");
    return MLG_TENSOR_OK;
  } catch (const DeviceUnavailable &e) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_UNSUPPORTED;
  } catch (const std::bad_alloc &) {
    if (error)
      std::snprintf(error->message, sizeof(error->message),
                    "packed tensor allocation failed");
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
const MLGTensorPackedV1 packed{sizeof(MLGTensorPackedV1), packed_execute};
} // namespace
const MLGTensorPackedV1 *packed_api() { return &packed; }
PackedMatrixView packed_matrix_view(uint64_t handle) {
  auto found=packed_handles.find(handle);
  if(found==packed_handles.end())throw std::invalid_argument("unknown or released packed tensor handle");
  auto p=found->second;const float* data=static_cast<const float*>(p->mapping);
#ifdef MLG_TENSOR_HAS_MUBLAS
  if(p->device==MLG_TENSOR_GPU)data=static_cast<const float*>(p->gpu);
#endif
  return {p,data,p->rows,p->columns,p->device,p->index};
}
} // namespace mulang_tensor
