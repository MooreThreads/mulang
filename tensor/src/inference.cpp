#include "device.hpp"
#include "mulang_tensor/backend.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>
#ifdef MLG_TENSOR_HAS_CBLAS
#include <cblas.h>
#endif

namespace mulang_tensor {
namespace {
void require(bool yes, const char *message) {
  if (!yes)
    throw std::invalid_argument(message);
}
using Shape = std::vector<int64_t>;
Shape shape(const MLGTensorView &v) {
  require(!v.rank || v.dims, "Tensor shape pointer is null");
  return v.rank ? Shape(v.dims, v.dims + v.rank) : Shape{};
}
uint64_t count(const Shape &dims) {
  uint64_t n = 0;
  MLGTensorError error{};
  if (mulang_tensor_backend_v1()->layout(dims.size(), dims.data(), nullptr, &n,
                                         &error) != MLG_TENSOR_OK)
    throw std::invalid_argument(error.message);
  return n;
}
using Result = std::unique_ptr<MLGTensorResult, void (*)(MLGTensorResult *)>;
Result execute(uint32_t op, const MLGTensorView &v) {
  MLGTensorRequest r{};
  r.struct_size = sizeof(r);
  r.operation = op;
  r.input_count = 1;
  r.inputs[0] = v;
  r.output_dtype = v.dtype;
  r.shape_rank = v.rank;
  r.shape = v.dims;
  const auto *api = mulang_tensor_backend_v1();
  MLGTensorResult *out = nullptr;
  MLGTensorError error{};
  if (api->execute(&r, &out, &error) != MLG_TENSOR_OK)
    throw std::invalid_argument(error.message);
  return Result(out, api->release);
}
void validate(const MLGTensorView &v) {
  // Reuse the core view/bounds validation without reading or copying payload.
  auto checked = execute(MLG_TENSOR_ASSERT_SHAPE, v);
}
size_t offset(const MLGTensorView &v, size_t linear) {
  uint64_t at = v.offset;
  for (size_t axis = v.rank; axis > 0; --axis) {
    at += (linear % v.dims[axis - 1]) * v.strides[axis - 1];
    linear /= v.dims[axis - 1];
  }
  return at;
}
template <class T> T get(const MLGTensorView &v, size_t i) {
  T value;
  std::memcpy(&value,
              static_cast<const char *>(v.data) + offset(v, i) * sizeof(T),
              sizeof(T));
  return value;
}
template <class T>
void commit(const std::vector<T> &values, const MLGTensorView &output) {
  for (size_t i = 0; i < values.size(); ++i)
    std::memcpy(static_cast<char *>(output.data) +
                    offset(output, i) * sizeof(T),
                &values[i], sizeof(T));
}
struct Dense {
  MLGTensorView view;
  Result owned{nullptr, mulang_tensor_backend_v1()->release};
  explicit Dense(const MLGTensorView &input) : view(input) {
    int64_t step = 1;
    bool contiguous = true;
    for (size_t axis = input.rank; axis > 0; --axis) {
      if (input.dims[axis - 1] > 1 && input.strides[axis - 1] != step)
        contiguous = false;
      require(input.dims[axis - 1] == 0 ||
                  step <= INT64_MAX / input.dims[axis - 1],
              "Tensor stride overflow");
      step *= input.dims[axis - 1];
    }
    if (!contiguous) {
      owned = execute(MLG_TENSOR_COPY, input);
      view = mulang_tensor_backend_v1()->result_info(owned.get())->tensor;
    }
  }
  template <class T> const T *data() const {
    return view.data ? static_cast<const T *>(view.data) + view.offset
                     : nullptr;
  }
};
void output(const MLGTensorApplyRequest &r, const Shape &dims) {
  require(shape(r.output) == dims, "Tensor inference output shape mismatch");
  require(r.output.dtype == r.inputs[0].dtype,
          "Tensor inference output dtype mismatch");
  require(count(dims) <= SIZE_MAX / (r.output.dtype == MLG_TENSOR_F32 ? 4 : 8),
          "Tensor inference output size overflow");
}
template <class T> void convolution(const MLGTensorApplyRequest &r) {
  require(r.input_count == 3, "conv2d expects input, weight and bias");
  const auto &x = r.inputs[0];
  const auto &w = r.inputs[1];
  const auto &b = r.inputs[2];
  require(x.rank == 4 && w.rank == 4 && b.rank == 1,
          "conv2d expects NCHW input, OIHW weight and vector bias");
  require(x.dims[1] == w.dims[1] && w.dims[0] == b.dims[0],
          "conv2d channel mismatch");
  const auto pad = r.integers[0];
  require(pad >= 0 && pad <= INT32_MAX && x.dims[2] <= INT32_MAX &&
              x.dims[3] <= INT32_MAX && w.dims[2] > 0 && w.dims[3] > 0,
          "conv2d invalid padding or kernel dimensions");
  const int64_t oh = x.dims[2] + 2 * pad - w.dims[2] + 1,
                ow = x.dims[3] + 2 * pad - w.dims[3] + 1;
  require(oh > 0 && ow > 0, "conv2d kernel exceeds padded input");
  const Shape dims{x.dims[0], w.dims[0], oh, ow};
  output(r, dims);
  const auto spatial = count({oh, ow}),
             inner = count({w.dims[1], w.dims[2], w.dims[3]}),
             channels = static_cast<size_t>(w.dims[0]);
  require(inner <= SIZE_MAX / sizeof(T) && spatial <= SIZE_MAX / sizeof(T) &&
              (!inner || spatial <= SIZE_MAX / sizeof(T) / inner),
          "conv2d temporary size overflow");
  std::vector<T> result(count(dims), T(0));
  if (result.empty())
    return;
  std::vector<T> columns(inner * spatial);
  Dense input(x), weights(w);
  const auto *source = input.data<T>();
  const auto *kernel = weights.data<T>();
  for (int64_t batch = 0; batch < x.dims[0]; ++batch) {
    size_t k = 0;
    for (int64_t channel = 0; channel < x.dims[1]; ++channel)
      for (int64_t ky = 0; ky < w.dims[2]; ++ky)
        for (int64_t kx = 0; kx < w.dims[3]; ++kx, ++k) {
          auto *row = columns.data() + k * spatial;
          for (int64_t y = 0; y < oh; ++y)
            for (int64_t z = 0; z < ow; ++z) {
              const auto iy = y + ky - pad, ix = z + kx - pad;
              row[y * ow + z] =
                  (iy < 0 || ix < 0 || iy >= x.dims[2] || ix >= x.dims[3])
                      ? T(0)
                      : source[((batch * x.dims[1] + channel) * x.dims[2] +
                                iy) *
                                   x.dims[3] +
                               ix];
            }
        }
    auto *destination = result.data() + batch * channels * spatial;
    bool blas = gpu_gemm(r.device, r.device_index, x.dtype, channels, spatial,
                         inner, kernel, columns.data(), destination);
#ifdef MLG_TENSOR_HAS_CBLAS
    if (!blas && channels && inner && channels <= INT32_MAX &&
        spatial <= INT32_MAX && inner <= INT32_MAX) {
      if constexpr (sizeof(T) == 4)
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, channels,
                    spatial, inner, 1.0f,
                    reinterpret_cast<const float *>(kernel), inner,
                    reinterpret_cast<const float *>(columns.data()), spatial,
                    0.0f, reinterpret_cast<float *>(destination), spatial);
      else
        cblas_dgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, channels,
                    spatial, inner, 1.0,
                    reinterpret_cast<const double *>(kernel), inner,
                    reinterpret_cast<const double *>(columns.data()), spatial,
                    0.0, reinterpret_cast<double *>(destination), spatial);
      blas = true;
    }
#endif
    if (!blas)
      for (size_t channel = 0; channel < channels; ++channel)
        for (size_t i = 0; i < inner; ++i) {
          const auto factor = kernel[channel * inner + i];
          auto *target = destination + channel * spatial;
          const auto *row = columns.data() + i * spatial;
          for (size_t p = 0; p < spatial; ++p)
            target[p] += factor * row[p];
        }
    for (size_t channel = 0; channel < channels; ++channel) {
      const auto bias = get<T>(b, channel);
      for (size_t p = 0; p < spatial; ++p)
        destination[channel * spatial + p] += bias;
    }
  }
  commit(result, r.output);
}
template <class T> void matmul(const MLGTensorApplyRequest &r) {
  require(r.input_count == 2, "matmul expects two inputs");
  const auto &a = r.inputs[0];
  const auto &b = r.inputs[1];
  require(a.rank == 2 && b.rank == 2, "matmul expects matrices");
  require(a.dims[1] == b.dims[0], "matmul inner dimension mismatch");
  output(r, {a.dims[0], b.dims[1]});
  MLGTensorRequest request{};
  request.struct_size = sizeof(request);
  request.operation = MLG_TENSOR_MATMUL;
  request.device = r.device;
  request.device_index = r.device_index;
  request.input_count = 2;
  request.inputs[0] = a;
  request.inputs[1] = b;
  const auto *api = mulang_tensor_backend_v1();
  MLGTensorResult *raw = nullptr;
  MLGTensorError error{};
  const auto code = api->execute(&request, &raw, &error);
  if (code == MLG_TENSOR_UNSUPPORTED)
    throw DeviceUnavailable(error.message);
  if (code != MLG_TENSOR_OK)
    throw std::runtime_error(error.message);
  Result result(raw, api->release);
  const auto &data = api->result_info(raw)->tensor;
  std::vector<T> values(count(shape(data)));
  for (size_t i = 0; i < values.size(); ++i)
    values[i] = get<T>(data, i);
  commit(values, r.output);
}
template <class T> void normalize(const MLGTensorApplyRequest &r) {
  require(r.input_count == 5,
          "batch_norm_eval expects input, weight, bias, mean and variance");
  const auto &x = r.inputs[0];
  require(x.rank >= 2, "batch_norm_eval expects a channel axis at dimension 1");
  const auto channels = x.dims[1];
  for (unsigned i = 1; i < 5; ++i)
    require(r.inputs[i].rank == 1 && r.inputs[i].dims[0] == channels,
            "batch_norm_eval channel mismatch");
  const double eps = r.reals[0];
  require(std::isfinite(eps) && eps > 0,
          "batch_norm_eval epsilon must be positive and finite");
  const auto dims = shape(x);
  output(r, dims);
  std::vector<T> result(count(dims));
  Shape trailing(dims.begin() + 2, dims.end());
  const auto spatial = count(trailing);
  for (int64_t channel = 0; channel < channels; ++channel) {
    const auto variance = get<T>(r.inputs[4], channel);
    require(std::isfinite(variance) && variance >= 0,
            "batch_norm_eval variance must be finite and nonnegative");
    const T invstd = T(1.0 / std::sqrt(double(variance) + eps));
    const T scale = get<T>(r.inputs[1], channel) * invstd;
    const T shift =
        get<T>(r.inputs[2], channel) - get<T>(r.inputs[3], channel) * scale;
    for (int64_t batch = 0; batch < x.dims[0]; ++batch)
      for (size_t i = 0; i < spatial; ++i) {
        const auto at = (batch * channels + channel) * spatial + i;
        result[at] = get<T>(x, at) * scale + shift;
      }
  }
  commit(result, r.output);
}
template <class T> void unary(const MLGTensorApplyRequest &r) {
  require(r.input_count == 1, "Tensor activation expects one input");
  const auto &x = r.inputs[0];
  const auto dims = shape(x);
  output(r, dims);
  std::vector<T> result(count(dims));
  if (r.operation == MLG_TENSOR_APPLY_LOG_SOFTMAX) {
    require(x.rank == 2 && x.dims[1] > 0,
            "log_softmax expects a matrix with nonempty classes");
    for (int64_t row = 0; row < x.dims[0]; ++row) {
      double maximum = -std::numeric_limits<double>::infinity();
      for (int64_t col = 0; col < x.dims[1]; ++col) {
        const auto v = get<T>(x, row * x.dims[1] + col);
        require(std::isfinite(v), "log_softmax input must be finite");
        maximum = std::max(maximum, double(v));
      }
      double total = 0;
      for (int64_t col = 0; col < x.dims[1]; ++col)
        total += std::exp(double(get<T>(x, row * x.dims[1] + col)) - maximum);
      for (int64_t col = 0; col < x.dims[1]; ++col)
        result[row * x.dims[1] + col] =
            T(double(get<T>(x, row * x.dims[1] + col)) - maximum -
              std::log(total));
    }
  } else
    for (size_t i = 0; i < result.size(); ++i) {
      const auto v = get<T>(x, i);
      result[i] = r.operation == MLG_TENSOR_APPLY_RELU ? (v < T(0) ? T(0) : v)
                                                       : T(std::tanh(v));
    }
  commit(result, r.output);
}
} // namespace
void validate_view(const MLGTensorView &value) { validate(value); }
uint32_t inference_apply(const MLGTensorApplyRequest *request,
                         MLGTensorError *error) noexcept {
  if (error)
    error->message[0] = 0;
  try {
    require(request && request->struct_size >= sizeof(*request),
            "Tensor inference request ABI size mismatch");
    const auto &r = *request;
    require(r.inputs && r.input_count > 0 && r.input_count <= 5,
            "Tensor inference input count mismatch");
    validate_device(r.device, r.device_index,
                    r.operation == MLG_TENSOR_APPLY_CONV2D ||
                        r.operation == MLG_TENSOR_APPLY_MATMUL ||
                        r.operation == MLG_TENSOR_APPLY_RMS_NORM ||
                        r.operation == MLG_TENSOR_APPLY_SILU ||
                        r.operation == MLG_TENSOR_APPLY_MULTIPLY ||
                        r.operation == MLG_TENSOR_APPLY_SDPA);
    require(r.inputs[0].dtype == MLG_TENSOR_F32 ||
                r.inputs[0].dtype == MLG_TENSOR_F64,
            "Tensor inference requires F32 or F64");
    validate(r.output);
    for (unsigned i = 0; i < r.input_count; ++i) {
      validate(r.inputs[i]);
      require(r.inputs[i].dtype == r.inputs[0].dtype,
              "Tensor inference dtype mismatch");
    }
    auto run = [&](auto type) {
      using T = decltype(type);
      switch (r.operation) {
      case MLG_TENSOR_APPLY_MATMUL:
        matmul<T>(r);
        break;
      case MLG_TENSOR_APPLY_CONV2D:
        convolution<T>(r);
        break;
      case MLG_TENSOR_APPLY_BATCH_NORM:
        normalize<T>(r);
        break;
      case MLG_TENSOR_APPLY_RELU:
      case MLG_TENSOR_APPLY_TANH:
      case MLG_TENSOR_APPLY_LOG_SOFTMAX:
        unary<T>(r);
        break;
      default:
        transformer_apply(r);
        break;
      }
    };
    if (r.inputs[0].dtype == MLG_TENSOR_F32)
      run(float{});
    else
      run(double{});
    return MLG_TENSOR_OK;
  } catch (const DeviceUnavailable &failure) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s",
                    failure.what());
    return MLG_TENSOR_UNSUPPORTED;
  } catch (const std::bad_alloc &) {
    if (error)
      std::snprintf(error->message, sizeof(error->message),
                    "Tensor inference allocation failed");
    return MLG_TENSOR_NO_MEMORY;
  } catch (const std::invalid_argument &failure) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s",
                    failure.what());
    return MLG_TENSOR_INVALID;
  } catch (const std::exception &failure) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s",
                    failure.what());
    return MLG_TENSOR_INTERNAL;
  } catch (...) {
    if (error)
      std::snprintf(error->message, sizeof(error->message),
                    "Tensor inference internal failure");
    return MLG_TENSOR_INTERNAL;
  }
}
} // namespace mulang_tensor
