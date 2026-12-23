#include "mulang_tensor/backend.h"
#include "profile.hpp"
#include "scratch_pool.hpp"
using mulang_tensor::ProfileScope;
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <mudnncxx/mudnn.h>
#include <stdexcept>
#include <unordered_map>
#include <vector>
namespace {
namespace dnn = ::musa::dnn;
struct Unsupported : std::runtime_error {
  using std::runtime_error::runtime_error;
};
void check(musaError_t s, const char *name) {
  if (s != musaSuccess)
    throw std::runtime_error(std::string(name) + ": " + musaGetErrorString(s));
}
void check(dnn::Status s, const char *name) {
  if (s != dnn::Status::SUCCESS)
    musaDeviceSynchronize();
  if (s == dnn::Status::NOT_SUPPORTED || s == dnn::Status::ARCH_MISMATCH)
    throw Unsupported(std::string(name) + ": muDNN unsupported");
  if (s != dnn::Status::SUCCESS)
    throw std::runtime_error(std::string(name) + ": muDNN status " +
                             std::to_string(int(s)));
}
struct Scope {
  int previous = -1;
  explicit Scope(int id) {
    check(musaGetDevice(&previous), "get device");
    check(musaSetDevice(id), "set device");
  }
  ~Scope() {
    if (previous >= 0)
      musaSetDevice(previous);
  }
};
void *device_allocate(size_t bytes) {
  ProfileScope timing("pool.device_malloc");
  void *p = nullptr;
  check(musaMalloc(&p, bytes), "muDNN scratch allocation");
  return p;
}
void device_free(void *p) { musaFree(p); }
void *host_allocate(size_t bytes) {
  ProfileScope timing("pool.host_malloc");
  void *p = nullptr;
  check(musaMallocHost(&p, bytes), "muDNN pinned allocation");
  return p;
}
void host_free(void *p) { musaFreeHost(p); }
struct Context {
  int index;
  dnn::Handle handle;
  musaStream_t stream = nullptr;
  bool pending = false;
  mulang_tensor::ScratchPool device_pool{device_allocate, device_free,
                                         32u << 20};
  mulang_tensor::ScratchPool host_pool{host_allocate, host_free, 8u << 20};
  // Workspace leases can return before completion, but every consumer is
  // ordered on this context's stream. Never reuse them for Host DMA payloads.
  mulang_tensor::ScratchPool workspace_pool{device_allocate, device_free,
                                            32u << 20};
  explicit Context(int id) : index(id), handle(id) {
    check(musaStreamCreate(&stream), "create muDNN stream");
    try {
      check(handle.SetStream(stream), "muDNN stream");
      check(handle.SetAllowTF32(false), "muDNN precision");
    } catch (...) {
      musaStreamDestroy(stream);
      throw;
    }
  }
  void complete() {
    check(musaStreamSynchronize(stream), "muDNN stream completion");
    pending = false;
  }
  void drain() noexcept {
    if (pending) {
      if (musaStreamSynchronize(stream) != musaSuccess)
        musaDeviceSynchronize();
      pending = false;
    }
  }
  ~Context() {
    int previous = -1;
    musaGetDevice(&previous);
    musaSetDevice(index);
    musaStreamSynchronize(stream);
    device_pool.clear();
    host_pool.clear();
    workspace_pool.clear();
    musaStreamDestroy(stream);
    if (previous >= 0)
      musaSetDevice(previous);
  }
};
Context &context(int id) {
  thread_local std::unordered_map<int, std::unique_ptr<Context>> contexts;
  auto &p = contexts[id];
  if (!p)
    p = std::make_unique<Context>(id);
  return *p;
}
size_t elements(const std::vector<int64_t> &shape) {
  size_t n = 1;
  for (auto d : shape)
    n *= size_t(d);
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
float read(const MLGTensorView &v, size_t i) {
  float value;
  std::memcpy(&value, static_cast<const char *>(v.data) + offset(v, i) * 4, 4);
  return value;
}
std::vector<float> host(const MLGTensorView &v) {
  size_t n = 1;
  for (size_t i = 0; i < v.rank; ++i)
    n *= v.dims[i];
  std::vector<float> out(n);
  for (size_t i = 0; i < n; ++i)
    out[i] = read(v, i);
  return out;
}
struct Payload {
  Context &ctx;
  std::vector<int64_t> shape;
  mulang_tensor::ScratchPool::Lease device, host_buffer;
  void *data = nullptr;
  dnn::Tensor tensor;
  Payload(Context &c, std::vector<int64_t> dims)
      : ctx(c), shape(std::move(dims)) {
    device = ctx.device_pool.take(elements(shape) * 4);
    data = device.pointer;
    try {
      check(tensor.SetType(dnn::Tensor::Type::FLOAT), "muDNN tensor dtype");
      check(tensor.SetNdInfo(int(shape.size()), shape.data()), "muDNN shape");
      check(tensor.SetAddr(data), "muDNN address");
    } catch (...) {
      ctx.device_pool.give(device);
      throw;
    }
  }
  Payload(Context &c, const MLGTensorView &v)
      : Payload(c, std::vector<int64_t>(v.dims, v.dims + v.rank)) {
    upload(host(v));
  }
  Payload(const Payload &) = delete;
  Payload &operator=(const Payload &) = delete;
  ~Payload() {
    ProfileScope timing("dnn.free");
    ctx.drain();
    ctx.host_pool.give(host_buffer);
    ctx.device_pool.give(device);
  }
  void pinned() {
    if (!host_buffer.pointer)
      host_buffer = ctx.host_pool.take(elements(shape) * 4);
  }
  void upload(const std::vector<float> &values) {
    ProfileScope timing("dnn.upload");
    if (values.empty())
      return;
    pinned();
    std::memcpy(host_buffer.pointer, values.data(), values.size() * 4);
    ctx.pending = true;
    check(musaMemcpyAsync(data, host_buffer.pointer, values.size() * 4,
                          musaMemcpyHostToDevice, ctx.stream),
          "muDNN upload");
  }
  std::vector<float> download() {
    ProfileScope timing("dnn.download");
    std::vector<float> result(elements(shape));
    if (result.empty())
      return result;
    pinned();
    ctx.pending = true;
    check(musaMemcpyAsync(host_buffer.pointer, data, result.size() * 4,
                          musaMemcpyDeviceToHost, ctx.stream),
          "muDNN download");
    ctx.complete();
    std::memcpy(result.data(), host_buffer.pointer, result.size() * 4);
    return result;
  }
};
dnn::MemoryHandler workspace(Context &ctx, size_t bytes) {
  const auto buffer = ctx.workspace_pool.take(bytes);
  try {
    return dnn::MemoryHandler(buffer.pointer, [&ctx, buffer](void *) {
      ctx.workspace_pool.give(buffer);
    });
  } catch (...) {
    ctx.workspace_pool.give(buffer);
    throw;
  }
}
std::vector<float> sdpa(const MLGTensorApplyRequest &r, Context &ctx) {
  const auto &qv = r.inputs[0];
  const auto &kv = r.inputs[1];
  const auto &vv = r.inputs[2];
  const auto t = qv.dims[0], h = qv.dims[1], d = qv.dims[2], g = kv.dims[1],
             length = r.integers[0];
  std::vector<float> q(t * h * d), k(length * h * d), v(length * h * d),
      mask(t * length, 0);
  for (int64_t head = 0; head < h; ++head) {
    const auto group = head / (h / g);
    for (int64_t i = 0; i < t; ++i)
      for (int64_t z = 0; z < d; ++z)
        q[(head * t + i) * d + z] = read(qv, (i * h + head) * d + z);
    for (int64_t i = 0; i < length; ++i)
      for (int64_t z = 0; z < d; ++z) {
        k[(head * length + i) * d + z] = read(kv, (i * g + group) * d + z);
        v[(head * length + i) * d + z] = read(vv, (i * g + group) * d + z);
      }
  }
  if (r.integers[1])
    for (int64_t i = 0; i < t; ++i)
      for (int64_t j = length - t + i + 1; j < length; ++j)
        mask[i * length + j] = -std::numeric_limits<float>::infinity();
  Payload query(ctx, {1, h, t, d}), keys(ctx, {1, h, length, d}),
      values(ctx, {1, h, length, d}), out(ctx, {1, h, t, d}),
      probabilities(ctx, {1, h, t, length}), bias(ctx, {1, 1, t, length}),
      dropout(ctx, std::vector<int64_t>{0});
  query.upload(q);
  keys.upload(k);
  values.upload(v);
  bias.upload(mask);
  dnn::ScaledDotProductAttention op;
  check(op.SetComputeMode(dnn::ScaledDotProductAttention::ComputeMode::SCALAR),
        "SDPA precision");
  check(op.SetEmbedDim(h * d), "SDPA embed size");
  check(op.SetHeadsNum(h), "SDPA heads");
  check(op.SetBatchSize(1), "SDPA batch");
  check(op.SetDropoutP(0), "SDPA dropout");
  check(op.SetTraining(false), "SDPA inference");
  check(op.SetMaskMode(false), "SDPA mask");
  check(op.SetCausal(false), "SDPA explicit mask");
  check(op.SetScale(1.0 / std::sqrt(double(d))), "SDPA scale");
  ctx.pending = true;
  check(op.RunMath(ctx.handle, out.tensor, probabilities.tensor, query.tensor,
                   keys.tensor, values.tensor, bias.tensor, dropout.tensor,
                   [&ctx](size_t bytes) { return workspace(ctx, bytes); }),
        "muDNN SDPA math");
  const auto packed = out.download();
  std::vector<float> result(t * h * d);
  for (int64_t i = 0; i < t; ++i)
    for (int64_t head = 0; head < h; ++head)
      for (int64_t z = 0; z < d; ++z)
        result[(i * h + head) * d + z] = packed[(head * t + i) * d + z];
  return result;
}
} // namespace
extern "C" __attribute__((visibility("default"))) uint32_t
mulang_tensor_mudnn_apply_v1(const MLGTensorApplyRequest *request,
                             MLGTensorError *error) {
  if (error)
    error->message[0] = 0;
  try {
    if (!request || request->struct_size < sizeof(*request))
      throw std::invalid_argument("muDNN request ABI mismatch");
    const auto &r = *request;
    ProfileScope total(r.operation == MLG_TENSOR_APPLY_RMS_NORM ? "dnn.rms_norm"
                       : r.operation == MLG_TENSOR_APPLY_SILU   ? "dnn.silu"
                       : r.operation == MLG_TENSOR_APPLY_MULTIPLY
                           ? "dnn.multiply"
                           : "dnn.sdpa");
    Scope scope(r.device_index);
    auto &ctx = context(r.device_index);
    std::vector<float> result;
    if (r.operation == MLG_TENSOR_APPLY_SDPA)
      result = sdpa(r, ctx);
    else {
      Payload input(ctx, r.inputs[0]);
      Payload out(ctx, std::vector<int64_t>(r.output.dims,
                                            r.output.dims + r.output.rank));
      std::unique_ptr<Payload> auxiliary, inverse;
      if (r.operation == MLG_TENSOR_APPLY_RMS_NORM) {
        auxiliary = std::make_unique<Payload>(ctx, r.inputs[1]);
        auto dims = input.shape;
        dims.pop_back();
        inverse = std::make_unique<Payload>(ctx, dims);
        dnn::RMSNorm op;
        const int axis = input.shape.size() - 1;
        check(op.SetAxis(1, &axis), "RMSNorm axis");
        check(op.SetEpsilon(r.reals[0]), "RMSNorm epsilon");
        ctx.pending = true;
        check(op.Run(ctx.handle, out.tensor, inverse->tensor, input.tensor,
                     auxiliary->tensor),
              "muDNN RMSNorm");
      } else if (r.operation == MLG_TENSOR_APPLY_SILU) {
        dnn::Unary op;
        check(op.SetMode(dnn::Unary::Mode::SILU), "SiLU mode");
        ctx.pending = true;
        check(op.Run(ctx.handle, out.tensor, input.tensor), "muDNN SiLU");
      } else if (r.operation == MLG_TENSOR_APPLY_MULTIPLY) {
        auxiliary = std::make_unique<Payload>(ctx, r.inputs[1]);
        dnn::Binary op;
        check(op.SetMode(dnn::Binary::Mode::MUL), "multiply mode");
        ctx.pending = true;
        check(op.Run(ctx.handle, out.tensor, input.tensor, auxiliary->tensor),
              "muDNN multiply");
      } else
        throw Unsupported("muDNN operation not registered");
      result = out.download();
    }
    // All host writes occur after successful GPU execution and transfer.
    for (size_t i = 0; i < result.size(); ++i)
      std::memcpy(static_cast<char *>(r.output.data) + offset(r.output, i) * 4,
                  &result[i], 4);
    return MLG_TENSOR_OK;
  } catch (const Unsupported &e) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_UNSUPPORTED;
  } catch (const std::bad_alloc &) {
    if (error)
      std::snprintf(error->message, sizeof(error->message),
                    "muDNN allocation failed");
    return MLG_TENSOR_NO_MEMORY;
  } catch (const std::exception &e) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s", e.what());
    return MLG_TENSOR_INTERNAL;
  }
}
