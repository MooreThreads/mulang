#include "resident_gpu.hpp"
#include "resident_kernels.hpp"
#include "scratch_pool.hpp"
#include "profile.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mublas_v2.h>
#include <mudnncxx/mudnn.h>
#include <stdexcept>
#include <unordered_map>
#include <vector>
namespace {
namespace dnn = ::musa::dnn;
using namespace mulang_tensor;
struct Unsupported : std::runtime_error {
  using std::runtime_error::runtime_error;
};
void check(musaError_t status, const char *what) {
  if (status == musaErrorNoKernelImageForDevice ||
      status == musaErrorInvalidDeviceFunction)
    throw Unsupported(std::string(what) +
                      ": no compatible resident kernel image");
  if (status != musaSuccess)
    throw std::runtime_error(std::string(what) + ": " +
                             musaGetErrorString(status));
}
void check(mublasStatus status, const char *what) {
  if (status == MUBLAS_STATUS_NOT_SUPPORTED ||
      status == MUBLAS_STATUS_ARCH_MISMATCH)
    throw Unsupported(what);
  if (status != MUBLAS_STATUS_SUCCESS)
    throw std::runtime_error(std::string(what) + ": muBLAS status " +
                             std::to_string(status));
}
void check(dnn::Status status, const char *what) {
  if (status == dnn::Status::NOT_SUPPORTED ||
      status == dnn::Status::ARCH_MISMATCH)
    throw Unsupported(what);
  if (status != dnn::Status::SUCCESS)
    throw std::runtime_error(std::string(what) + ": muDNN status " +
                             std::to_string(int(status)));
}
struct Guard {
  int previous = -1;
  explicit Guard(int index) {
    check(musaGetDevice(&previous), "get device");
    if (previous != index)
      check(musaSetDevice(index), "set device");
  }
  ~Guard() {
    if (previous >= 0)
      musaSetDevice(previous);
  }
};
void *device_allocate(size_t n) {
  ProfileScope timing("resident.device_allocate");
  void *p = nullptr;
  check(musaMalloc(&p, n), "resident GPU allocation");
  return p;
}
void device_free(void *p) { musaFree(p); }
void *host_allocate(size_t n) {
  ProfileScope timing("resident.host_allocate");
  void *p = nullptr;
  check(musaMallocHost(&p, n), "resident pinned allocation");
  return p;
}
void host_free(void *p) { musaFreeHost(p); }
struct Context {
  int index;
  std::unique_ptr<dnn::Handle> dnn_handle;
  mublasHandle_t blas = nullptr;
  musaStream_t stream = nullptr;
  ScratchPool device_pool{device_allocate, device_free, 64u << 20},
      host_pool{host_allocate, host_free, 8u << 20};
  std::vector<ScratchPool::Lease> uploads;
  bool pending = false, failed = false;
  MLGTensorResidentStats counters{
      sizeof(MLGTensorResidentStats), 0, 0, 0, 0, 0, 0};
  explicit Context(int id) : index(id) {
    ProfileScope timing("resident.context");
    try {
      check(musaStreamCreate(&stream), "resident stream");
      check(mlg_resident_probe(stream), "resident kernel architecture");
      check(musaStreamSynchronize(stream),
            "resident kernel architecture completion");
      dnn_handle = std::make_unique<dnn::Handle>(id);
      check(mublasCreate(&blas), "resident BLAS handle");
      check(mublasSetStream(blas, stream), "resident BLAS stream");
      check(mublasSetMathMode(blas, MUBLAS_PEDANTIC_MATH),
            "resident BLAS precision");
      check(mublasSetPointerMode(blas, MUBLAS_POINTER_MODE_HOST),
            "resident BLAS scalars");
      check(dnn_handle->SetStream(stream), "resident DNN stream");
      check(dnn_handle->SetAllowTF32(false), "resident DNN precision");
    } catch (...) {
      if (blas)
        mublasDestroy(blas);
      if (stream)
        musaStreamDestroy(stream);
      throw;
    }
  }
  void ensure() {
    if (failed)
      throw std::runtime_error(
          "resident GPU context failed; close its regions before retrying");
  }
  void finish() {
    if (!pending)
      return;
    ProfileScope timing("resident.stream_wait");
    auto status = musaStreamSynchronize(stream);
    if (status != musaSuccess) {
      failed = true;
      musaDeviceSynchronize();
    }
    pending = false;
    for (auto p : uploads)
      host_pool.give(p);
    uploads.clear();
    ++counters.synchronizations;
    check(status, "resident stream completion");
  }
  void drain() noexcept {
    try {
      finish();
    } catch (...) {
    }
  }
  ~Context() {
    int previous = -1;
    musaGetDevice(&previous);
    musaSetDevice(index);
    drain();
    device_pool.clear();
    host_pool.clear();
    if (blas)
      mublasDestroy(blas);
    dnn_handle.reset();
    if (stream)
      musaStreamDestroy(stream);
    if (previous >= 0)
      musaSetDevice(previous);
  }
};
using ContextRef = std::shared_ptr<Context>;
ContextRef &token(void *p) { return *static_cast<ContextRef *>(p); }
ContextRef context(int index) {
  thread_local std::unordered_map<int, ContextRef> contexts;
  auto &c = contexts[index];
  if (!c)
    c = std::make_shared<Context>(index);
  return c;
}
struct Temporary {
  Context &ctx;
  ScratchPool::Lease lease;
  Temporary(Context &c, size_t bytes)
      : ctx(c), lease(c.device_pool.take(bytes)) {}
  ~Temporary() { ctx.device_pool.give(lease); }
  float *data() const { return static_cast<float *>(lease.pointer); }
};
struct Allocation {
  ContextRef ctx;
  ScratchPool::Lease lease;
  float *data;
  uint64_t bytes;
  bool persistent;
};
uint64_t elements(const ResidentDeviceView &v) {
  uint64_t n = 1;
  for (unsigned i = 0; i < v.rank; ++i) {
    if (v.dims[i] && n > SIZE_MAX / 4 / uint64_t(v.dims[i]))
      throw std::invalid_argument("resident GPU shape overflow");
    n *= v.dims[i];
  }
  return n;
}
uint64_t bytes(std::initializer_list<int64_t> dims) {
  uint64_t n = 4;
  for (auto d : dims) {
    if (d < 0 || uint64_t(d) > SIZE_MAX / std::max<uint64_t>(n, 1))
      throw std::invalid_argument("resident GPU scratch overflow");
    n *= d;
  }
  return n;
}
dnn::Tensor tensor(const ResidentDeviceView &view) {
  dnn::Tensor t;
  check(t.SetType(dnn::Tensor::Type::FLOAT), "resident dtype");
  if (view.rank)
    check(t.SetNdInfo(int(view.rank), view.dims, view.strides),
          "resident descriptor");
  else
    check(t.SetNdInfo({1}), "resident scalar");
  check(t.SetAddr(view.data ? view.data + view.offset : nullptr),
        "resident address");
  return t;
}
dnn::Tensor dense(float *data, std::initializer_list<int64_t> dims) {
  dnn::Tensor t;
  check(t.SetType(dnn::Tensor::Type::FLOAT), "resident dtype");
  check(t.SetNdInfo(dims), "resident dense descriptor");
  check(t.SetAddr(data), "resident dense address");
  return t;
}
dnn::MemoryHandler workspace(Context &c, size_t n) {
  auto p = c.device_pool.take(n);
  try {
    return dnn::MemoryHandler(p.pointer,
                              [&c, p](void *) { c.device_pool.give(p); });
  } catch (...) {
    c.device_pool.give(p);
    throw;
  }
}
size_t host_at(const MLGTensorView &v, size_t i) {
  size_t p = v.offset;
  for (unsigned a = v.rank; a > 0; --a) {
    p += (i % v.dims[a - 1]) * v.strides[a - 1];
    i /= v.dims[a - 1];
  }
  return p;
}
ResidentDeviceView flat(float *p, uint64_t n) {
  ResidentDeviceView v{};
  v.data = p;
  v.rank = 1;
  v.dims[0] = n;
  v.strides[0] = 1;
  return v;
}
void *upload(Context &c, const MLGTensorView &host, void *output, size_t n,
             size_t item_bytes) {
  ProfileScope timing("resident.upload_stage_and_enqueue");
  auto p = c.host_pool.take(n * item_bytes);
  try {
    c.uploads.push_back(p);
  } catch (...) {
    c.host_pool.give(p);
    throw;
  }
  for (size_t i = 0; i < n; ++i)
    std::memcpy(static_cast<char *>(p.pointer) + i * item_bytes,
                static_cast<const char *>(host.data) +
                    host_at(host, i) * item_bytes,
                item_bytes);
  c.pending = true;
  check(musaMemcpyAsync(output, p.pointer, n * item_bytes,
                        musaMemcpyHostToDevice, c.stream),
        "resident upload");
  c.counters.host_to_device_bytes += n * item_bytes;
  return output;
}
void linear(Context &c, const ResidentDeviceView &input,
            const ResidentDeviceView &output, const ResidentDeviceView &w) {
  ProfileScope timing("resident.linear_launch");
  const int64_t m = input.dims[0], n = w.dims[0], k = w.dims[1];
  if (!m)
    return;
  if (m > INT32_MAX || n > INT32_MAX || k > INT32_MAX)
    throw std::invalid_argument("resident BLAS dimensions exceed Int32");
  const float one = 1, zero = 0;
  const float *x = input.data + input.offset;
  std::unique_ptr<Temporary> packed;
  int64_t row_stride = input.strides[0];
  if (input.strides[1] != 1) {
    packed = std::make_unique<Temporary>(c, bytes({m, k}));
    check(
        mlg_resident_copy(c.stream, input, flat(packed->data(), m * k), m * k),
        "resident linear pack");
    x = packed->data();
    row_stride = k;
  }
  c.pending = true;
  bool matrix = true;
  if (m == 1) {
    auto status =
        mublasSgemv(c.blas, MUBLAS_OP_T, k, n, &one, w.data + w.offset, k, x, 1,
                    &zero, output.data + output.offset, 1);
    if (status != MUBLAS_STATUS_NOT_SUPPORTED &&
        status != MUBLAS_STATUS_ARCH_MISMATCH) {
      check(status, "resident GEMV");
      matrix = false;
    }
  }
  if (matrix)
    check(mublasSgemm(c.blas, MUBLAS_OP_T, MUBLAS_OP_N, n, m, k, &one,
                      w.data + w.offset, k, x, row_stride, &zero,
                      output.data + output.offset, n),
          "resident GEMM");
}
void attention(Context &c, const ResidentDeviceView *input,
               const ResidentDeviceView &output, int64_t length, bool causal) {
  const auto t = input[0].dims[0], h = input[0].dims[1], d = input[0].dims[2];
  Temporary q(c, bytes({h, t, d})), k(c, bytes({h, length, d})),
      v(c, bytes({h, length, d})), out(c, bytes({h, t, d})),
      prob(c, bytes({h, t, length})), mask(c, bytes({t, length}));
  c.pending = true;
  check(mlg_resident_pack_heads(c.stream, input[0], q.data(), h, t),
        "resident query heads");
  check(mlg_resident_pack_heads(c.stream, input[1], k.data(), h, length),
        "resident grouped keys");
  check(mlg_resident_pack_heads(c.stream, input[2], v.data(), h, length),
        "resident grouped values");
  check(mlg_resident_mask(c.stream, mask.data(), t, length, causal),
        "resident causal mask");
  auto query = dense(q.data(), {1, h, t, d}),
       key = dense(k.data(), {1, h, length, d}),
       value = dense(v.data(), {1, h, length, d}),
       result = dense(out.data(), {1, h, t, d}),
       probability = dense(prob.data(), {1, h, t, length}),
       bias = dense(mask.data(), {1, 1, t, length}),
       dropout = dense(nullptr, {0});
  dnn::ScaledDotProductAttention op;
  check(op.SetComputeMode(dnn::ScaledDotProductAttention::ComputeMode::SCALAR),
        "resident attention precision");
  check(op.SetEmbedDim(h * d), "resident attention embed");
  check(op.SetHeadsNum(h), "resident attention heads");
  check(op.SetBatchSize(1), "resident attention batch");
  check(op.SetDropoutP(0), "resident attention dropout");
  check(op.SetTraining(false), "resident attention inference");
  check(op.SetMaskMode(false), "resident attention mask");
  check(op.SetCausal(false), "resident attention explicit mask");
  check(op.SetScale(1.0 / std::sqrt(double(d))), "resident attention scale");
  check(op.RunMath(*c.dnn_handle, result, probability, query, key, value, bias,
                   dropout, [&c](size_t n) { return workspace(c, n); }),
        "resident attention");
  check(mlg_resident_unpack_heads(c.stream, out.data(),
                                  output.data + output.offset, t, h, d),
        "resident attention output");
}
template <class Function>
uint32_t protect(MLGTensorError *error, Function function) {
  if (error)
    error->message[0] = 0;
  try {
    function();
    return MLG_TENSOR_OK;
  } catch (const Unsupported &e) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_UNSUPPORTED;
  } catch (const std::bad_alloc &) {
    if (error)
      std::snprintf(error->message, sizeof(error->message),
                    "resident MUSA allocation failed");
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
uint32_t open(int32_t index, void **output, MLGTensorError *error) {
  return protect(error, [&] {
    Guard guard(index);
    *output = new ContextRef(context(index));
  });
}
void close(void *p) { delete static_cast<ContextRef *>(p); }
uint32_t allocate(void *p, uint64_t n, bool persistent, void **allocation,
                  float **data, MLGTensorError *error) {
  return protect(error, [&] {
    auto c = token(p);
    Guard guard(c->index);
    c->ensure();
    auto a = std::make_unique<Allocation>();
    a->ctx = c;
    a->bytes = n;
    a->persistent = persistent;
    a->data = nullptr;
    if (n) {
      if (persistent)
        a->data = static_cast<float *>(device_allocate(n));
      else {
        a->lease = c->device_pool.take(n);
        a->data = static_cast<float *>(a->lease.pointer);
      }
    }
    *data = a->data;
    *allocation = a.release();
    c->counters.active_bytes += n;
    c->counters.peak_bytes =
        std::max(c->counters.peak_bytes, c->counters.active_bytes);
  });
}
void release(void *p) {
  if (!p)
    return;
  std::unique_ptr<Allocation> a(static_cast<Allocation *>(p));
  auto c = a->ctx;
  int previous = -1;
  musaGetDevice(&previous);
  musaSetDevice(c->index);
  if (a->persistent) {
    c->drain();
    if (a->data)
      musaFree(a->data);
  } else
    c->device_pool.give(a->lease);
  c->counters.active_bytes -= a->bytes;
  if (previous >= 0)
    musaSetDevice(previous);
}
uint32_t transfer(void *p, uint32_t op, const ResidentDeviceView *device,
                  const MLGTensorView *host, MLGTensorError *error) {
  return protect(error, [&] {
    auto &c = *token(p);
    Guard guard(c.index);
    c.ensure();
    try {
      if (op == MLG_RESIDENT_UPLOAD) {
        auto n = elements(*device);
        if (n)
          upload(c, *host, device->data + device->offset, n, 4);
      } else if (op == MLG_RESIDENT_EMBEDDING) {
        const auto n = host->dims[0];
        if (n) {
          Temporary ids(c, size_t(n) * 8);
          upload(c, *host, ids.data(), n, 8);
          c.pending = true;
          check(mlg_resident_gather(c.stream, device[0],
                                    static_cast<const int64_t *>(
                                        static_cast<void *>(ids.data())),
                                    device[1].data + device[1].offset,
                                    uint64_t(n) * device[0].dims[1]),
                "resident embedding");
        }
      } else {
        auto n = elements(*device);
        if (!n)
          return;
        Temporary contiguous(c, n * 4);
        auto dst = flat(contiguous.data(), n);
        c.pending = true;
        check(mlg_resident_copy(c.stream, *device, dst, n),
              "resident download layout");
        auto staging = c.host_pool.take(n * 4);
        try {
          check(musaMemcpyAsync(staging.pointer, contiguous.data(), n * 4,
                                musaMemcpyDeviceToHost, c.stream),
                "resident download");
          c.counters.device_to_host_bytes += n * 4;
          c.finish();
          for (size_t i = 0; i < n; ++i)
            std::memcpy(static_cast<char *>(host->data) + host_at(*host, i) * 4,
                        static_cast<const char *>(staging.pointer) + i * 4, 4);
        } catch (...) {
          c.drain();
          c.host_pool.give(staging);
          throw;
        }
        c.host_pool.give(staging);
      }
    } catch (...) {
      c.drain();
      throw;
    }
  });
}
uint32_t run(void *p, uint32_t op, uint32_t, const ResidentDeviceView *input,
             const ResidentDeviceView *output, const ResidentDeviceView *weight,
             const int64_t *ints, const double *reals, int64_t *scalar,
             MLGTensorError *error) {
  return protect(error, [&] {
    auto &c = *token(p);
    Guard guard(c.index);
    c.ensure();
    try {
      const auto n = output ? elements(*output) : elements(input[0]);
      if (!n)
        return;
      c.pending = true;
      if (op == MLG_RESIDENT_EMPTY) {
        check(
            musaMemsetAsync(output->data + output->offset, 0, n * 4, c.stream),
            "resident zeros");
        return;
      }
      if (op == MLG_RESIDENT_LINEAR) {
        linear(c, input[0], *output, *weight);
        return;
      }
      if (op == MLG_RESIDENT_AFFINE) {
        linear(c, input[0], *output, input[1]);
        auto result = tensor(*output), bias = tensor(input[2]);
        dnn::Binary add;
        check(add.SetMode(dnn::Binary::Mode::ADD), "resident affine bias mode");
        check(add.Run(*c.dnn_handle, result, result, bias), "resident affine bias");
        return;
      }
      if (op == MLG_RESIDENT_CONV2D) {
        ProfileScope timing("resident.conv2d_launch");
        auto x = tensor(input[0]), w = tensor(input[1]), result = tensor(*output);
        check(x.SetFormat(dnn::Tensor::Format::NCHW), "resident convolution input format");
        check(w.SetFormat(dnn::Tensor::Format::NCHW), "resident convolution weight format");
        check(result.SetFormat(dnn::Tensor::Format::NCHW), "resident convolution output format");
        Temporary scratch(c, n * 4);
        auto intermediate = tensor(*output);
        check(intermediate.SetFormat(dnn::Tensor::Format::NCHW), "resident convolution temporary format");
        check(intermediate.SetAddr(scratch.data()), "resident convolution temporary address");
        auto bias_view = input[2];
        bias_view.rank = 4;
        bias_view.dims[0] = 1; bias_view.dims[1] = input[2].dims[0];
        bias_view.dims[2] = 1; bias_view.dims[3] = 1;
        bias_view.strides[0] = input[2].dims[0] * input[2].strides[0];
        bias_view.strides[1] = input[2].strides[0];
        bias_view.strides[2] = bias_view.strides[3] = 1;
        auto bias = tensor(bias_view);
        dnn::Convolution operation;
        const int pad = int(ints[0]);
        check(operation.SetNdInfo({pad, pad}, {1, 1}, {1, 1}), "resident convolution geometry");
        check(operation.SetGroups(1), "resident convolution groups");
        check(operation.SetComputeMode(dnn::Convolution::ComputeMode::SCALAR), "resident convolution precision");
        {
          ProfileScope call("resident.conv2d_run");
          check(operation.Run(*c.dnn_handle, intermediate, x, w,
                              dnn::Convolution::Algorithm::IMPLICIT_GEMM,
                              [&c](size_t size) { return workspace(c, size); }),
                "resident muDNN convolution");
        }
        dnn::Binary add;
        check(add.SetMode(dnn::Binary::Mode::ADD), "resident convolution bias mode");
        {
          ProfileScope call("resident.conv2d_bias_run");
          check(add.Run(*c.dnn_handle, result, intermediate, bias), "resident convolution bias");
        }
        return;
      }
      if (op == MLG_RESIDENT_ROPE) {
        check(mlg_resident_rope(c.stream, input[0],
                                output->data + output->offset, ints[0],
                                float(reals[0]), n),
              "resident RoPE");
        return;
      }
      if (op == MLG_RESIDENT_COPY_ROWS) {
        auto target = *output;
        target.offset += ints[0] * target.strides[0];
        target.dims[0] = input[0].dims[0];
        auto length = elements(input[0]);
        if (input[0].data == target.data) {
          Temporary stage(c, length * 4);
          auto flat_view = flat(stage.data(), length);
          check(mlg_resident_copy(c.stream, input[0], flat_view, length),
                "resident overlapping copy stage");
          check(mlg_resident_copy(c.stream, flat_view, target, length),
                "resident overlapping copy commit");
        } else
          check(mlg_resident_copy(c.stream, input[0], target, length),
                "resident row copy");
        c.counters.device_to_device_bytes += length * 4;
        return;
      }
      if (op == MLG_RESIDENT_SDPA) {
        attention(c, input, *output, ints[0], ints[1]);
        return;
      }
      if (op == MLG_RESIDENT_ARGMAX) {
        auto blocks = std::min<uint64_t>(1024, (n + 255) / 256);
        Temporary values(c, blocks * 4), indices(c, blocks * 8), result(c, 8);
        check(mlg_resident_argmax(
                  c.stream, input[0], n, values.data(),
                  static_cast<int64_t *>(static_cast<void *>(indices.data())),
                  static_cast<int64_t *>(static_cast<void *>(result.data()))),
              "resident argmax");
        auto staging = c.host_pool.take(8);
        try {
          check(musaMemcpyAsync(staging.pointer, result.data(), 8,
                                musaMemcpyDeviceToHost, c.stream),
                "resident token download");
          c.counters.device_to_host_bytes += 8;
          c.finish();
          std::memcpy(scalar, staging.pointer, 8);
        } catch (...) {
          c.drain();
          c.host_pool.give(staging);
          throw;
        }
        c.host_pool.give(staging);
        return;
      }
      auto x = tensor(input[0]), out = tensor(*output);
      if (op == MLG_RESIDENT_RMS_NORM) {
        auto gamma = tensor(input[1]);
        std::vector<int64_t> dims(input[0].dims,
                                  input[0].dims + input[0].rank - 1);
        if (dims.empty())
          dims.push_back(1);
        uint64_t rows = n / input[0].dims[input[0].rank - 1];
        Temporary inverse(c, rows * 4);
        dnn::Tensor inv;
        check(inv.SetType(dnn::Tensor::Type::FLOAT),
              "resident RMSNorm inverse type");
        check(inv.SetNdInfo(int(dims.size()), dims.data()),
              "resident RMSNorm inverse shape");
        check(inv.SetAddr(inverse.data()), "resident RMSNorm inverse address");
        dnn::RMSNorm operation;
        int axis = input[0].rank - 1;
        check(operation.SetAxis(1, &axis), "resident RMSNorm axis");
        check(operation.SetEpsilon(reals[0]), "resident RMSNorm epsilon");
        check(operation.Run(*c.dnn_handle, out, inv, x, gamma),
              "resident RMSNorm");
      } else if (op == MLG_RESIDENT_BATCH_NORM) {
        ProfileScope timing("resident.batch_norm_launch");
        std::vector<dnn::Tensor> parameters;
        parameters.reserve(4);
        for (unsigned row = 0; row < 4; ++row) {
          auto parameter = input[1];
          parameter.offset += row * parameter.strides[0];
          parameter.rank = 1;
          parameter.dims[0] = input[0].dims[1];
          parameter.strides[0] = input[1].strides[1];
          parameters.push_back(tensor(parameter));
        }
        dnn::BatchNorm operation;
        check(operation.SetTraining(false), "resident batch norm inference");
        check(operation.SetEpsilon(reals[0]), "resident batch norm epsilon");
        {
          ProfileScope call("resident.batch_norm_run");
          check(operation.RunPure(*c.dnn_handle, out, x, parameters[2], parameters[3],
                                  parameters[0], parameters[1]), "resident batch norm");
        }
      } else if (op == MLG_RESIDENT_SOFTMAX) {
        ProfileScope timing("resident.softmax_launch");
        dnn::Softmax operation;
        check(operation.SetDim(1), "resident softmax axis");
        check(operation.SetAlgorithm(dnn::Softmax::Algorithm::ACCURATE), "resident softmax algorithm");
        check(operation.SetMode(dnn::Softmax::Mode::SOFTMAX), "resident softmax mode");
        check(operation.Run(*c.dnn_handle, out, x,
                            [&c](size_t size) { return workspace(c, size); }), "resident softmax");
      } else if (op == MLG_RESIDENT_SILU || op == MLG_RESIDENT_RELU || op == MLG_RESIDENT_TANH) {
        ProfileScope timing("resident.activation_launch");
        dnn::Unary operation;
        const auto mode = op == MLG_RESIDENT_RELU ? dnn::Unary::Mode::RELU
                          : op == MLG_RESIDENT_TANH ? dnn::Unary::Mode::TANH
                                                   : dnn::Unary::Mode::SILU;
        check(operation.SetMode(mode), "resident activation mode");
        {
          ProfileScope call("resident.activation_run");
          check(operation.Run(*c.dnn_handle, out, x), "resident activation");
        }
      } else if (op == MLG_RESIDENT_ADD || op == MLG_RESIDENT_MULTIPLY) {
        ProfileScope timing("resident.binary_launch");
        auto y = tensor(input[1]);
        dnn::Binary operation;
        check(operation.SetMode(op == MLG_RESIDENT_ADD
                                    ? dnn::Binary::Mode::ADD
                                    : dnn::Binary::Mode::MUL),
              "resident binary mode");
        check(operation.Run(*c.dnn_handle, out, x, y), "resident binary");
      } else
        throw Unsupported("resident GPU operation unregistered");
    } catch (...) {
      c.drain();
      throw;
    }
  });
}
uint32_t synchronize(void *p, MLGTensorError *error) {
  return protect(error, [&] {
    auto &c = *token(p);
    Guard guard(c.index);
    c.ensure();
    c.finish();
  });
}
void stats(void *p, MLGTensorResidentStats *out) { *out = token(p)->counters; }
const ResidentGpuV1 api{
    sizeof(ResidentGpuV1), open, close, allocate, release, transfer, run,
    synchronize,           stats};
} // namespace
extern "C" __attribute__((visibility("default")))
const mulang_tensor::ResidentGpuV1 *
mulang_tensor_resident_gpu_v1() {
  return &api;
}
