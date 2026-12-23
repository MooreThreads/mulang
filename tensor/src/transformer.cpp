#include "device.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <vector>
#ifdef MLG_TENSOR_HAS_CBLAS
#include <cblas.h>
#endif
namespace mulang_tensor {
namespace {
void require(bool value, const char *message) {
  if (!value)
    throw std::invalid_argument(message);
}
using Shape = std::vector<int64_t>;
Shape shape(const MLGTensorView &v) {
  return v.rank ? Shape(v.dims, v.dims + v.rank) : Shape{};
}
size_t count(const MLGTensorView &v) {
  uint64_t n = 0;
  MLGTensorError error{};
  if (mulang_tensor_backend_v1()->layout(v.rank, v.dims, nullptr, &n, &error))
    throw std::invalid_argument(error.message);
  return n;
}
size_t offset(const MLGTensorView &v, size_t i) {
  size_t p = v.offset;
  for (size_t a = v.rank; a > 0; --a) {
    p += (i % v.dims[a - 1]) * v.strides[a - 1];
    i /= v.dims[a - 1];
  }
  return p;
}
template <class T> T get(const MLGTensorView &v, size_t i) {
  T x;
  std::memcpy(&x, static_cast<const char *>(v.data) + offset(v, i) * sizeof(T),
              sizeof(T));
  return x;
}
template <class T> std::vector<T> values(const MLGTensorView &v) {
  std::vector<T> data(count(v));
  for (size_t i = 0; i < data.size(); ++i)
    data[i] = get<T>(v, i);
  return data;
}
template <class T>
void commit(const std::vector<T> &data, const MLGTensorView &v,
            size_t start = 0) {
  for (size_t i = 0; i < data.size(); ++i)
    std::memcpy(static_cast<char *>(v.data) + offset(v, start + i) * sizeof(T),
                &data[i], sizeof(T));
}
void same_output(const MLGTensorApplyRequest &r) {
  require(shape(r.output) == shape(r.inputs[0]),
          "Transformer output shape mismatch");
  require(r.output.dtype == r.inputs[0].dtype,
          "Transformer output dtype mismatch");
}
using DnnApply = uint32_t (*)(const MLGTensorApplyRequest *, MLGTensorError *);
DnnApply dnn_plugin() {
  static auto function = []() -> DnnApply {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&mulang_tensor_backend_v1), &info) ||
        !info.dli_fname)
      return nullptr;
    const auto path = std::filesystem::path(info.dli_fname).parent_path() /
                      "libmulang_tensor_mudnn.so.1";
    void *library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library)
      return nullptr;
    return reinterpret_cast<DnnApply>(
        dlsym(library, "mulang_tensor_mudnn_apply_v1"));
  }();
  return function;
}
bool try_dnn(const MLGTensorApplyRequest &r, size_t elements) {
  if (r.device == MLG_TENSOR_CPU)
    return false;
  // With Host-backed activations, tiny kernels cost more to transfer/launch
  // than to compute locally. Explicit GPU continues to use muDNN.
  if (r.device == MLG_TENSOR_AUTO) {
    const double work = r.operation == MLG_TENSOR_APPLY_SDPA
                            ? double(elements) * double(r.integers[0])
                            : double(elements);
    const double minimum =
        r.operation == MLG_TENSOR_APPLY_SDPA ? 1048576.0 : 16384.0;
    if (work < minimum)
      return false;
  }
  if (r.device == MLG_TENSOR_AUTO &&
      mulang_tensor_backend_v1()->runtime->gpu_count() == 0)
    return false;
  if (r.inputs[0].dtype != MLG_TENSOR_F32) {
    if (r.device == MLG_TENSOR_GPU)
      throw DeviceUnavailable(
          "muDNN Transformer kernels currently require F32");
    return false;
  }
  const auto call = dnn_plugin();
  if (!call) {
    if (r.device == MLG_TENSOR_GPU)
      throw DeviceUnavailable("muDNN operator plugin unavailable");
    return false;
  }
  MLGTensorError error{};
  const auto code = call(&r, &error);
  if (code == MLG_TENSOR_UNSUPPORTED && r.device == MLG_TENSOR_AUTO)
    return false;
  if (code == MLG_TENSOR_UNSUPPORTED)
    throw DeviceUnavailable(error.message);
  if (code != MLG_TENSOR_OK)
    throw std::runtime_error(error.message);
  return true;
}
template <class T> void run(const MLGTensorApplyRequest &r) {
  const auto &x = r.inputs[0];
  const auto dims = shape(x);
  const auto n = count(x);
  if (r.operation == MLG_TENSOR_APPLY_COPY_ROWS) {
    require(r.input_count == 1 && x.rank >= 1 && r.output.rank == x.rank &&
                r.output.dtype == x.dtype,
            "copy_rows rank or dtype mismatch");
    for (size_t i = 1; i < x.rank; ++i)
      require(x.dims[i] == r.output.dims[i],
              "copy_rows feature shape mismatch");
    require(r.integers[0] >= 0 && r.integers[0] <= r.output.dims[0] &&
                x.dims[0] <= r.output.dims[0] - r.integers[0],
            "copy_rows range out of bounds");
    const auto data = values<T>(x);
    size_t width = 1;
    for (size_t i = 1; i < x.rank; ++i)
      width *= x.dims[i];
    commit(data, r.output, size_t(r.integers[0]) * width);
    return;
  }
  same_output(r);
  if (r.operation == MLG_TENSOR_APPLY_RMS_NORM) {
    require(r.input_count == 2 && x.rank >= 1 && x.dims[x.rank - 1] > 0,
            "rms_norm requires nonempty feature dimension");
    const auto width = x.dims[x.rank - 1];
    require(r.inputs[1].rank == 1 && r.inputs[1].dims[0] == width,
            "rms_norm weight shape mismatch");
    require(std::isfinite(r.reals[0]) && r.reals[0] > 0,
            "rms_norm epsilon must be positive and finite");
    if (n && try_dnn(r, n))
      return;
    auto out = values<T>(x);
    const auto gamma = values<T>(r.inputs[1]);
    for (size_t row = 0; row < n / width; ++row) {
      T sum = 0;
      for (int64_t j = 0; j < width; ++j) {
        const auto v = out[row * width + j];
        sum += v * v;
      }
      const T scale = T(1) / std::sqrt(sum / T(width) + T(r.reals[0]));
      for (int64_t j = 0; j < width; ++j)
        out[row * width + j] = (out[row * width + j] * scale) * gamma[j];
    }
    commit(out, r.output);
    return;
  }
  if (r.operation == MLG_TENSOR_APPLY_SILU ||
      r.operation == MLG_TENSOR_APPLY_MULTIPLY) {
    if (r.operation == MLG_TENSOR_APPLY_SILU)
      require(r.input_count == 1, "silu expects one input");
    else
      require(r.input_count == 2 && shape(r.inputs[1]) == dims,
              "multiply requires identical shapes");
    if (n && try_dnn(r, n))
      return;
    auto out = values<T>(x);
    for (size_t i = 0; i < n; ++i) {
      if (r.operation == MLG_TENSOR_APPLY_MULTIPLY)
        out[i] *= get<T>(r.inputs[1], i);
      else {
        const auto v = out[i];
        out[i] = v >= 0 ? v / (T(1) + std::exp(-v))
                        : v * std::exp(v) / (T(1) + std::exp(v));
      }
    }
    commit(out, r.output);
    return;
  }
  if (r.operation == MLG_TENSOR_APPLY_ROPE) {
    require(r.input_count == 1 && x.rank == 3 && x.dims[2] > 0 &&
                x.dims[2] % 2 == 0,
            "rope expects [tokens,heads,even_head_dim]");
    require(r.integers[0] >= 0 && r.integers[0] <= INT32_MAX - x.dims[0] &&
                std::isfinite(r.reals[0]) && r.reals[0] > 0,
            "rope invalid position or base");
    if (r.device == MLG_TENSOR_GPU)
      throw DeviceUnavailable(
          "rope uses the Host path; GPU rope not yet registered");
    auto out = values<T>(x);
    const auto width = x.dims[2], heads = x.dims[1], half = width / 2;
    for (int64_t t = 0; t < x.dims[0]; ++t)
      for (int64_t h = 0; h < heads; ++h)
        for (int64_t j = 0; j < half; ++j) {
          const float inv =
              1.0f / std::pow(float(r.reals[0]), float(2 * j) / float(width));
          const float angle = float(r.integers[0] + t) * inv;
          const T c = T(std::cos(angle)), s = T(std::sin(angle));
          const auto base = (t * heads + h) * width;
          const T a = get<T>(x, base + j), b = get<T>(x, base + j + half);
          out[base + j] = a * c - b * s;
          out[base + j + half] = b * c + a * s;
        }
    commit(out, r.output);
    return;
  }
  if (r.operation == MLG_TENSOR_APPLY_SDPA) {
    require(r.input_count == 3 && x.rank == 3 && r.inputs[1].rank == 3 &&
                r.inputs[2].rank == 3,
            "sdpa expects [tokens,heads,head_dim] inputs");
    const auto &k = r.inputs[1];
    const auto &v = r.inputs[2];
    const auto t = x.dims[0], h = x.dims[1], d = x.dims[2], g = k.dims[1],
               length = r.integers[0];
    require(d > 0 && h > 0 && g > 0 && h % g == 0 && k.dims[2] == d &&
                shape(k) == shape(v),
            "sdpa head/feature shape mismatch");
    require(length >= t && length <= k.dims[0] &&
                (r.integers[1] == 0 || r.integers[1] == 1),
            "sdpa invalid key length or causal flag");
    if (!n)
      return;
    require(t <= INT32_MAX && length <= INT32_MAX && h <= INT32_MAX / d &&
                g <= INT32_MAX / d,
            "sdpa matrix dimensions must fit Int32");
    if (try_dnn(r, n))
      return;
    const auto query = values<T>(x), keys = values<T>(k), value = values<T>(v);
    std::vector<T> out(n, 0), scores(t * length);
    const T scale = T(1) / std::sqrt(T(d));
    for (int64_t head = 0; head < h; ++head) {
      const auto group = head / (h / g);
#ifdef MLG_TENSOR_HAS_CBLAS
      if constexpr (sizeof(T) == 4)
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, t, length, d, 1,
                    query.data() + head * d, h * d, keys.data() + group * d,
                    g * d, 0, scores.data(), length);
      else
        cblas_dgemm(CblasRowMajor, CblasNoTrans, CblasTrans, t, length, d, 1,
                    query.data() + head * d, h * d, keys.data() + group * d,
                    g * d, 0, scores.data(), length);
#else
      for (int64_t i = 0; i < t; ++i)
        for (int64_t j = 0; j < length; ++j) {
          T sum = 0;
          for (int64_t z = 0; z < d; ++z)
            sum +=
                query[(i * h + head) * d + z] * keys[(j * g + group) * d + z];
          scores[i * length + j] = sum;
        }
#endif
      for (int64_t i = 0; i < t; ++i) {
        const auto limit = r.integers[1] ? length - t + i + 1 : length;
        T maximum = -std::numeric_limits<T>::infinity();
        for (int64_t j = 0; j < limit; ++j) {
          scores[i * length + j] *= scale;
          maximum = std::max(maximum, scores[i * length + j]);
        }
        T total = 0;
        for (int64_t j = 0; j < limit; ++j) {
          scores[i * length + j] = std::exp(scores[i * length + j] - maximum);
          total += scores[i * length + j];
        }
        for (int64_t j = 0; j < length; ++j)
          scores[i * length + j] =
              j < limit ? scores[i * length + j] / total : T(0);
      }
#ifdef MLG_TENSOR_HAS_CBLAS
      if constexpr (sizeof(T) == 4)
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, t, d, length, 1,
                    scores.data(), length, value.data() + group * d, g * d, 0,
                    out.data() + head * d, h * d);
      else
        cblas_dgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, t, d, length, 1,
                    scores.data(), length, value.data() + group * d, g * d, 0,
                    out.data() + head * d, h * d);
#else
      for (int64_t i = 0; i < t; ++i)
        for (int64_t z = 0; z < d; ++z) {
          T sum = 0;
          for (int64_t j = 0; j < length; ++j)
            sum += scores[i * length + j] * value[(j * g + group) * d + z];
          out[(i * h + head) * d + z] = sum;
        }
#endif
    }
    commit(out, r.output);
    return;
  }
  throw std::invalid_argument("unknown Tensor inference operation");
}
} // namespace
void transformer_apply(const MLGTensorApplyRequest &r) {
  if (r.inputs[0].dtype == MLG_TENSOR_F32)
    run<float>(r);
  else
    run<double>(r);
}
} // namespace mulang_tensor
