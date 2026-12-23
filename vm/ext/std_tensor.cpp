#include "mulang_tensor/backend.h"
#include "mulang_tensor/checkpoint.h"
#include "mulang_vm/external_abi.h"
#include <climits>
#include <atomic>
#include <algorithm>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {
thread_local std::string message;
thread_local std::string result_bytes;
bool fail(MLGExtError *error, const char *text) {
  message = text;
  error->message = message.c_str();
  return false;
}
bool argmax(const MLGExtValue *args, uint32_t count, MLGExtValue *output,
            MLGExtError *error) {
  if (count != 1 || args[0].tag != MLG_EXT_TENSOR || !args[0].as.tensor)
    return fail(error, "argmax expects one Tensor argument");
  MLGTensorRequest request{};
  request.struct_size = sizeof(request);
  request.operation = MLG_TENSOR_ARGMAX;
  request.input_count = 1;
  request.inputs[0] = *args[0].as.tensor;
  const auto *backend = mulang_tensor_backend_v1();
  MLGTensorResult *result = nullptr;
  MLGTensorError failure{};
  if (backend->execute(&request, &result, &failure) != MLG_TENSOR_OK)
    return fail(error, failure.message);
  const auto *info = backend->result_info(result);
  const bool integer = info && info->kind == MLG_TENSOR_INTEGER;
  if (integer) {
    output->tag = MLG_EXT_I64;
    output->as.i64 = info->integer;
  }
  backend->release(result);
  return integer ? true : fail(error, "argmax backend result must be INTEGER");
}
const MLGExtValueTag tensor_arg[] = {MLG_EXT_TENSOR};
const MLGExtValueTag string_arg[] = {MLG_EXT_STRING};
const MLGExtValueTag two_strings[] = {MLG_EXT_STRING, MLG_EXT_STRING};
const MLGExtValueTag string_index[] = {MLG_EXT_STRING, MLG_EXT_I64};
const MLGExtValueTag string_tensor[] = {MLG_EXT_STRING, MLG_EXT_TENSOR};
const MLGExtValueTag string_mut_tensor[] = {MLG_EXT_STRING, MLG_EXT_MUT_TENSOR};
template <uint32_t Op>
bool checkpoint(const MLGExtValue *args, uint32_t count, MLGExtValue *output,
                MLGExtError *error) {
  try {
    MLGCheckpointRequest request{};
    request.struct_size = sizeof(request);
    request.operation = Op;
    const auto *backend = mulang_tensor_backend_v1();
    if (backend->struct_size < sizeof(*backend) || !backend->checkpoint)
      return fail(error, "Tensor checkpoint ABI unavailable");
    const auto *api = backend->checkpoint;
    if constexpr (Op == MLG_CHECKPOINT_SNAPSHOT) {
      if (count != 1 || args[0].tag != MLG_EXT_TENSOR || !args[0].as.tensor)
        return fail(error, "snapshot expects a Tensor");
      request.tensor = args[0].as.tensor;
    } else if constexpr (Op == MLG_CHECKPOINT_LOAD) {
      if (count != 1 || args[0].tag != MLG_EXT_STRING)
        return fail(error, "load expects a path");
      request.path = args[0].as.string.data;
      request.path_size = args[0].as.string.length;
    } else {
      constexpr bool one = Op == MLG_CHECKPOINT_COUNT;
      if (count != (one ? 1u : 2u) || args[0].tag != MLG_EXT_STRING)
        return fail(error, "checkpoint argument mismatch");
      request.data = args[0].as.string.data;
      request.data_size = args[0].as.string.length;
      if constexpr (Op == MLG_CHECKPOINT_VALIDATE ||
                    Op == MLG_CHECKPOINT_COPY) {
        constexpr auto tag =
            Op == MLG_CHECKPOINT_COPY ? MLG_EXT_MUT_TENSOR : MLG_EXT_TENSOR;
        if (args[1].tag != tag || !args[1].as.tensor)
          return fail(error, "checkpoint expects a Tensor destination");
        request.tensor = args[1].as.tensor;
      } else if constexpr (Op == MLG_CHECKPOINT_SAVE) {
        if (args[1].tag != MLG_EXT_STRING)
          return fail(error, "save expects a path");
        request.path = args[1].as.string.data;
        request.path_size = args[1].as.string.length;
      } else if constexpr (!one) {
        if (args[1].tag != MLG_EXT_I64)
          return fail(error, "checkpoint expects an index");
        request.index = args[1].as.i64;
      }
    }
    MLGCheckpointResult *raw = nullptr;
    MLGTensorError failure{};
    if (api->execute(&request, &raw, &failure) != MLG_TENSOR_OK)
      return fail(error, failure.message);
    std::unique_ptr<MLGCheckpointResult, void (*)(MLGCheckpointResult *)>
        result(raw, api->release);
    const auto *info = api->info(raw);
    if constexpr (Op == MLG_CHECKPOINT_COUNT) {
      output->tag = MLG_EXT_I64;
      output->as.i64 = info->integer;
    } else if constexpr (Op == MLG_CHECKPOINT_VALIDATE ||
                         Op == MLG_CHECKPOINT_COPY ||
                         Op == MLG_CHECKPOINT_SAVE) {
      output->tag = MLG_EXT_UNIT;
    } else {
      result_bytes.assign(info->data, info->size);
      output->tag = MLG_EXT_STRING;
      output->as.string = {result_bytes.data(),
                           static_cast<uint32_t>(result_bytes.size())};
    }
    return true;
  } catch (const std::exception &failure) {
    return fail(error, failure.what());
  }
}
// All shape/dtype validation and numerical work belong to the Tensor backend.
const MLGExtValueTag activation_args[] = {MLG_EXT_TENSOR, MLG_EXT_MUT_TENSOR};
const MLGExtValueTag conv_args[] = {MLG_EXT_TENSOR, MLG_EXT_TENSOR,
                                    MLG_EXT_TENSOR, MLG_EXT_I64,
                                    MLG_EXT_MUT_TENSOR};
const MLGExtValueTag norm_args[] = {
    MLG_EXT_TENSOR, MLG_EXT_TENSOR, MLG_EXT_TENSOR,    MLG_EXT_TENSOR,
    MLG_EXT_TENSOR, MLG_EXT_F64,    MLG_EXT_MUT_TENSOR};
template <uint32_t Op, uint32_t Inputs, bool Placed = false>
bool apply(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
           MLGExtError *error) {
  constexpr bool scalar =
      Op == MLG_TENSOR_APPLY_CONV2D || Op == MLG_TENSOR_APPLY_BATCH_NORM;
  if (count != Inputs + 1 + scalar + (Placed ? 2 : 0))
    return fail(error, "Tensor inference argument count mismatch");
  MLGTensorView inputs[Inputs];
  for (uint32_t i = 0; i < Inputs; ++i) {
    if (args[i].tag != MLG_EXT_TENSOR || !args[i].as.tensor)
      return fail(error, "Tensor inference expects a Tensor");
    inputs[i] = *args[i].as.tensor;
  }
  if (args[count - 1].tag != MLG_EXT_MUT_TENSOR || !args[count - 1].as.tensor)
    return fail(error, "Tensor inference expects a mutable output");
  MLGTensorApplyRequest request{};
  request.struct_size = sizeof(request);
  request.operation = Op;
  request.input_count = Inputs;
  request.inputs = inputs;
  if constexpr (Placed) {
    constexpr uint32_t position = Inputs + scalar;
    if (args[position].tag != MLG_EXT_I64 ||
        args[position + 1].tag != MLG_EXT_I64 || args[position].as.i64 < 0 ||
        args[position].as.i64 > MLG_TENSOR_GPU ||
        args[position + 1].as.i64 < 0 || args[position + 1].as.i64 > INT_MAX)
      return fail(error, "invalid Tensor execution device or index");
    request.device = static_cast<uint32_t>(args[position].as.i64);
    request.device_index = static_cast<int32_t>(args[position + 1].as.i64);
  }
  request.output = *args[count - 1].as.tensor;
  if constexpr (Op == MLG_TENSOR_APPLY_CONV2D) {
    if (args[Inputs].tag != MLG_EXT_I64)
      return fail(error, "conv2d expects integer padding");
    request.integers[0] = args[Inputs].as.i64;
  }
  if constexpr (Op == MLG_TENSOR_APPLY_BATCH_NORM) {
    if (args[Inputs].tag != MLG_EXT_F64)
      return fail(error, "batch_norm_eval expects epsilon");
    request.reals[0] = args[Inputs].as.f64;
  }
  const auto *backend = mulang_tensor_backend_v1();
  if (backend->struct_size < sizeof(*backend) || !backend->apply)
    return fail(error, "Tensor inference ABI unavailable");
  MLGTensorError failure{};
  if (backend->apply(&request, &failure) != MLG_TENSOR_OK)
    return fail(error, failure.message);
  out->tag = MLG_EXT_UNIT;
  return true;
}
const MLGExtValueTag matmul_on_args[] = {MLG_EXT_TENSOR, MLG_EXT_TENSOR,
                                         MLG_EXT_I64, MLG_EXT_I64,
                                         MLG_EXT_MUT_TENSOR};
const MLGExtValueTag conv_on_args[] = {
    MLG_EXT_TENSOR, MLG_EXT_TENSOR, MLG_EXT_TENSOR,    MLG_EXT_I64,
    MLG_EXT_I64,    MLG_EXT_I64,    MLG_EXT_MUT_TENSOR};
const MLGExtValueTag integer_arg[] = {MLG_EXT_I64};

// Workers own only native bytes. VM objects and resident device handles stay
// on the calling thread; acquire/release publishes the completed checkpoint.
struct LoadState {
  std::atomic<int> status{0}; // 0 running, 1 ready, 2 failed
  std::string data, error;
};
struct LoadJob {
  std::shared_ptr<LoadState> state = std::make_shared<LoadState>();
  std::thread worker;
  ~LoadJob() { if (worker.joinable()) worker.join(); }
};
struct LoadJobs {
  std::unordered_map<int64_t, std::unique_ptr<LoadJob>> active;
  std::vector<std::unique_ptr<LoadJob>> abandoned;
  void reap() {
    abandoned.erase(std::remove_if(abandoned.begin(), abandoned.end(),
        [](const auto &job) { return job->state->status.load(std::memory_order_acquire) != 0; }), abandoned.end());
  }
};
// Releasing an unfinished handle never waits on file I/O. Keep its worker
// until completion, and join remaining workers at thread teardown so neither
// the extension nor its backend can unload while they still execute.
thread_local LoadJobs load_jobs;
std::atomic<int64_t> next_load_job{1};
enum class LoadOp { Begin, Poll, Result, Error, Release };
template <LoadOp Op>
bool background_load(const MLGExtValue *args, uint32_t count,
                     MLGExtValue *out, MLGExtError *error) {
  try {
    load_jobs.reap();
    if constexpr (Op == LoadOp::Begin) {
      if (count != 1 || args[0].tag != MLG_EXT_STRING)
        return fail(error, "load_bg expects a checkpoint path");
      const std::string path(args[0].as.string.data, args[0].as.string.length);
      const auto *backend = mulang_tensor_backend_v1();
      if (backend->struct_size < sizeof(*backend) || !backend->checkpoint)
        return fail(error, "Tensor checkpoint ABI unavailable");
      const auto *api = backend->checkpoint;
      auto job = std::make_unique<LoadJob>();
      const auto state = job->state;
      job->worker = std::thread([state, path, api]() {
        try {
          MLGCheckpointRequest request{};
          request.struct_size = sizeof(request);
          request.operation = MLG_CHECKPOINT_LOAD;
          request.path = path.data(); request.path_size = path.size();
          MLGCheckpointResult *raw = nullptr;
          MLGTensorError failure{};
          const auto status = api->execute(&request, &raw, &failure);
          std::unique_ptr<MLGCheckpointResult, void (*)(MLGCheckpointResult *)> result(raw, api->release);
          if (status != MLG_TENSOR_OK) {
            state->error = failure.message;
            state->status.store(2, std::memory_order_release);
            return;
          }
          const auto *info = api->info(raw);
          state->data.assign(info->data, info->size);
          state->status.store(1, std::memory_order_release);
        } catch (const std::exception &failure) {
          try { state->error = failure.what(); } catch (...) {}
          state->status.store(2, std::memory_order_release);
        } catch (...) {
          state->status.store(2, std::memory_order_release);
        }
      });
      const auto id = next_load_job.fetch_add(1);
      load_jobs.active.emplace(id, std::move(job));
      out->tag = MLG_EXT_I64; out->as.i64 = id;
    } else {
      if (count != 1 || args[0].tag != MLG_EXT_I64)
        return fail(error, "background load expects a job handle");
      const auto found = load_jobs.active.find(args[0].as.i64);
      if constexpr (Op == LoadOp::Release) {
        if (found != load_jobs.active.end()) {
          load_jobs.abandoned.push_back(std::move(found->second));
          load_jobs.active.erase(found);
          load_jobs.reap();
        }
        out->tag = MLG_EXT_UNIT;
      } else {
        if (found == load_jobs.active.end())
          return fail(error, "unknown or finished background load job");
        auto &state = *found->second->state;
        const auto status = state.status.load(std::memory_order_acquire);
        if constexpr (Op == LoadOp::Poll) {
          out->tag = MLG_EXT_I64; out->as.i64 = status;
        } else {
          if constexpr (Op == LoadOp::Result) {
            if (status != 1) return fail(error, "background checkpoint is not ready");
            result_bytes = std::move(state.data);
            load_jobs.active.erase(found);
          } else {
            result_bytes = status == 2 ? (state.error.empty() ? "checkpoint loading failed" : state.error) : "";
          }
          out->tag = MLG_EXT_STRING;
          out->as.string = {result_bytes.data(), static_cast<uint32_t>(result_bytes.size())};
        }
      }
    }
    return true;
  } catch (const std::exception &failure) {
    return fail(error, failure.what());
  }
}

const MLGTensorRuntimeV1 *runtime(MLGExtError *error) {
  const auto *backend = mulang_tensor_backend_v1();
  if (backend->struct_size < sizeof(*backend) || !backend->runtime ||
      backend->runtime->struct_size < sizeof(MLGTensorRuntimeV1) ||
      !backend->runtime->gpu_count || !backend->runtime->gpu_name ||
      !backend->runtime->status) {
    fail(error, "Tensor runtime discovery ABI unavailable");
    return nullptr;
  }
  return backend->runtime;
}
bool device_count(const MLGExtValue *, uint32_t, MLGExtValue *out,
                  MLGExtError *error) {
  const auto *api = runtime(error);
  if (!api)
    return false;
  out->tag = MLG_EXT_I64;
  out->as.i64 = api->gpu_count();
  return true;
}
bool device_status(const MLGExtValue *, uint32_t, MLGExtValue *out,
                   MLGExtError *error) {
  const auto *api = runtime(error);
  if (!api)
    return false;
  result_bytes = api->status();
  out->tag = MLG_EXT_STRING;
  out->as.string = {result_bytes.data(),
                    static_cast<uint32_t>(result_bytes.size())};
  return true;
}
bool device_name(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
                 MLGExtError *error) {
  if (count != 1 || args[0].tag != MLG_EXT_I64 || args[0].as.i64 < 0 ||
      args[0].as.i64 > INT_MAX)
    return fail(error, "invalid GPU device index");
  const auto *api = runtime(error);
  if (!api)
    return false;
  const auto *name = api->gpu_name(args[0].as.i64);
  if (!name)
    return fail(error, "GPU device unavailable");
  result_bytes = name;
  out->tag = MLG_EXT_STRING;
  out->as.string = {result_bytes.data(),
                    static_cast<uint32_t>(result_bytes.size())};
  return true;
}
const MLGExtFunctionDecl functions[] = {
    {"argmax", 1, MLG_EXT_I64, tensor_arg, argmax,
     "First global maximum index in logical row-major order."},
    {"_snapshot", 1, MLG_EXT_STRING, tensor_arg,
     checkpoint<MLG_CHECKPOINT_SNAPSHOT>, "Tensor snapshot."},
    {"_validate_tensor", 2, MLG_EXT_UNIT, string_tensor,
     checkpoint<MLG_CHECKPOINT_VALIDATE>, "Validate a state tensor."},
    {"_copy_tensor", 2, MLG_EXT_UNIT, string_mut_tensor,
     checkpoint<MLG_CHECKPOINT_COPY>, "Restore a validated state tensor."},
    {"_state_count", 1, MLG_EXT_I64, string_arg,
     checkpoint<MLG_CHECKPOINT_COUNT>, "State entry count."},
    {"_state_name", 2, MLG_EXT_STRING, string_index,
     checkpoint<MLG_CHECKPOINT_NAME>, "State entry key."},
    {"_state_tensor", 2, MLG_EXT_STRING, string_index,
     checkpoint<MLG_CHECKPOINT_TENSOR>, "State entry value."},
    {"_save", 2, MLG_EXT_UNIT, two_strings, checkpoint<MLG_CHECKPOINT_SAVE>,
     "Write a PyTorch state_dict ZIP."},
    {"_load", 1, MLG_EXT_STRING, string_arg, checkpoint<MLG_CHECKPOINT_LOAD>,
     "Read a PyTorch state_dict ZIP."},
    {"load_bg", 1, MLG_EXT_I64, string_arg, background_load<LoadOp::Begin>, "Read and parse a checkpoint on a worker thread."},
    {"load_poll", 1, MLG_EXT_I64, integer_arg, background_load<LoadOp::Poll>, "Background load: 0 running, 1 ready, 2 failed."},
    {"_load_result", 1, MLG_EXT_STRING, integer_arg, background_load<LoadOp::Result>, "Collect a ready checkpoint; consumes its job."},
    {"load_error", 1, MLG_EXT_STRING, integer_arg, background_load<LoadOp::Error>, "Background checkpoint error, or empty before failure."},
    {"load_release", 1, MLG_EXT_UNIT, integer_arg, background_load<LoadOp::Release>, "Discard a load job without waiting for I/O."},
    {"_conv2d", 5, MLG_EXT_UNIT, conv_args, apply<MLG_TENSOR_APPLY_CONV2D, 3>,
     "NCHW convolution."},
    {"_batch_norm_eval", 7, MLG_EXT_UNIT, norm_args,
     apply<MLG_TENSOR_APPLY_BATCH_NORM, 5>, "Inference batch normalization."},
    {"_relu", 2, MLG_EXT_UNIT, activation_args, apply<MLG_TENSOR_APPLY_RELU, 1>,
     "ReLU."},
    {"_tanh", 2, MLG_EXT_UNIT, activation_args, apply<MLG_TENSOR_APPLY_TANH, 1>,
     "Tanh."},
    {"_log_softmax", 2, MLG_EXT_UNIT, activation_args,
     apply<MLG_TENSOR_APPLY_LOG_SOFTMAX, 1>, "Row log-softmax."},
    {"_matmul_on", 5, MLG_EXT_UNIT, matmul_on_args,
     apply<MLG_TENSOR_APPLY_MATMUL, 2, true>,
     "Matrix multiplication on a selected device."},
    {"_conv2d_on", 7, MLG_EXT_UNIT, conv_on_args,
     apply<MLG_TENSOR_APPLY_CONV2D, 3, true>,
     "Convolution on a selected device."},
    {"gpu_device_count", 0, MLG_EXT_I64, nullptr, device_count,
     "Available MUSA/muBLAS devices."},
    {"gpu_device_name", 1, MLG_EXT_STRING, integer_arg, device_name,
     "GPU device name."},
    {"gpu_status", 0, MLG_EXT_STRING, nullptr, device_status,
     "GPU runtime probe result."}};
const MLGExtModule module{MLG_EXT_ABI_VERSION, "std.tensor", functions,
                          sizeof(functions) / sizeof(functions[0])};
} // namespace
extern "C" const MLGExtModule *mulang_ext_init_v1() { return &module; }
