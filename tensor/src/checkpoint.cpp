#include "checkpoint_internal.hpp"
#include "profile.hpp"
#include <algorithm>
#include <cstdio>
#include <limits>
#include <memory>
#include <unordered_set>

struct MLGCheckpointResult {
  std::string data;
  MLGCheckpointInfo info{};
};
namespace mulang_tensor::checkpoint {
uint64_t elements(const std::vector<int64_t> &dims) {
  require(dims.size() <= 64, "checkpoint rank exceeds 64");
  uint64_t count = 0;
  MLGTensorError error{};
  require(mulang_tensor_backend_v1()->layout(dims.size(), dims.data(), nullptr,
                                             &count, &error) == MLG_TENSOR_OK,
          error.message);
  require(count <= max_bytes, "checkpoint tensor is too large");
  return count;
}
bool utf8(std::string_view text) {
  size_t i = 0;
  while (i < text.size()) {
    auto c = static_cast<uint8_t>(text[i++]);
    if (c < 128)
      continue;
    uint32_t value = 0, minimum = 0;
    size_t remaining = 0;
    if (c >= 0xc2 && c <= 0xdf) {
      value = c & 31;
      minimum = 128;
      remaining = 1;
    } else if (c >= 0xe0 && c <= 0xef) {
      value = c & 15;
      minimum = 2048;
      remaining = 2;
    } else if (c >= 0xf0 && c <= 0xf4) {
      value = c & 7;
      minimum = 65536;
      remaining = 3;
    } else
      return false;
    if (remaining > text.size() - i)
      return false;
    while (remaining--) {
      c = static_cast<uint8_t>(text[i++]);
      if ((c & 0xc0) != 0x80)
        return false;
      value = (value << 6) | (c & 63);
    }
    if (value < minimum || value > 0x10ffff ||
        (value >= 0xd800 && value <= 0xdfff))
      return false;
  }
  return true;
}
Tensor decode_tensor(std::string_view input) {
  size_t p = 0;
  require(take(input, p, 6) == std::string_view("MLGT1\0", 6),
          "invalid tensor snapshot");
  Tensor value;
  value.dtype = read_uint(input, p, 4);
  const auto rank = read_uint(input, p, 4);
  require(rank <= 64, "checkpoint rank exceeds 64");
  for (size_t i = 0; i < rank; ++i) {
    auto dim = read_uint(input, p, 8);
    require(dim <= INT64_MAX, "invalid tensor dimension");
    value.dims.push_back(dim);
  }
  const auto count = elements(value.dims), bytes = width(value.dtype);
  require(count <= max_bytes / bytes, "checkpoint tensor is too large");
  value.data = std::string(take(input, p, count * bytes));
  require(p == input.size(), "tensor snapshot has trailing bytes");
  return value;
}
std::string encode_tensor(const Tensor &value) {
  require(value.data.size() == elements(value.dims) * width(value.dtype),
          "tensor snapshot byte count mismatch");
  std::string out("MLGT1\0", 6);
  append_uint(out, value.dtype, 4);
  append_uint(out, value.dims.size(), 4);
  for (auto dim : value.dims)
    append_uint(out, dim, 8);
  out += value.data;
  return out;
}
std::string frame(std::string_view data) {
  return std::to_string(data.size()) + "\n" + std::string(data);
}
std::string encode_state(const std::vector<Entry> &entries) {
  std::string out = std::to_string(entries.size()) + "\n";
  for (const auto &entry : entries) {
    out += frame(entry.name);
    out += frame(encode_tensor(entry.tensor));
    require(out.size() <= max_bytes, "checkpoint is too large");
  }
  return out;
}
namespace {
uint64_t number(std::string_view data, size_t &position) {
  uint64_t value = 0;
  size_t digits = 0;
  while (position < data.size() && data[position] != '\n') {
    const auto c = data[position++];
    require(c >= '0' && c <= '9' &&
                value <= (max_bytes - uint64_t(c - '0')) / 10,
            "invalid checkpoint framing");
    value = value * 10 + c - '0';
    ++digits;
  }
  require(digits > 0 && position < data.size(), "checkpoint is truncated");
  ++position;
  return value;
}
struct EntryView {
  std::string_view name, data;
};
std::vector<EntryView> parse_state(std::string_view data) {
  size_t p = 0;
  const auto count = number(data, p);
  require(count <= 100000, "too many checkpoint entries");
  std::vector<EntryView> result;
  std::unordered_set<std::string_view> names;
  for (size_t i = 0; i < count; ++i) {
    const auto name_size = number(data, p);
    const auto name = take(data, p, name_size);
    require(utf8(name), "checkpoint key must be UTF-8");
    require(names.insert(name).second, "duplicate checkpoint key");
    const auto size = number(data, p);
    result.push_back({name, take(data, p, size)});
  }
  require(p == data.size(), "checkpoint has trailing bytes");
  return result;
}
using Result = std::unique_ptr<MLGTensorResult, void (*)(MLGTensorResult *)>;
Result copy_view(const MLGTensorView &view) {
  const auto *api = mulang_tensor_backend_v1();
  MLGTensorRequest request{};
  request.struct_size = sizeof(request);
  request.operation = MLG_TENSOR_COPY;
  request.input_count = 1;
  request.inputs[0] = view;
  MLGTensorResult *result = nullptr;
  MLGTensorError error{};
  require(api->execute(&request, &result, &error) == MLG_TENSOR_OK,
          error.message);
  return Result(result, api->release);
}
Tensor snapshot(const MLGTensorView &input) {
  require(input.rank <= 64 && (!input.rank || input.dims),
          "invalid checkpoint Tensor shape");
  std::vector<int64_t> dims;
  if (input.rank)
    dims.assign(input.dims, input.dims + input.rank);
  require(elements(dims) <= max_bytes / width(input.dtype),
          "checkpoint tensor is too large");
  auto result = copy_view(input);
  const auto &view =
      mulang_tensor_backend_v1()->result_info(result.get())->tensor;
  Tensor tensor;
  tensor.dtype = view.dtype;
  if (view.rank)
    tensor.dims.assign(view.dims, view.dims + view.rank);
  const auto bytes = view.storage_elements * width(view.dtype);
  require(bytes <= max_bytes, "checkpoint tensor is too large");
  if (bytes)
    tensor.data.assign(static_cast<const char *>(view.data), bytes);
  if (!little_endian())
    reverse_elements(tensor.data, width(tensor.dtype));
  return tensor;
}
template <class T> T read_number(const char *data) {
  char bytes[sizeof(T)];
  std::memcpy(bytes, data, sizeof(T));
  if (!little_endian())
    std::reverse(bytes, bytes + sizeof(T));
  T value;
  std::memcpy(&value, bytes, sizeof(T));
  return value;
}
void restore(std::string_view data, const MLGTensorView &target, bool write) {
  auto source = decode_tensor(data);
  require(source.dims.size() == target.rank, "state_dict tensor rank mismatch");
  require(!target.rank || target.dims, "state_dict target shape is null");
  for (size_t i = 0; i < source.dims.size(); ++i)
    require(source.dims[i] == target.dims[i],
            "state_dict tensor shape mismatch");
  auto checked = copy_view(target);
  const bool floating_source =
      source.dtype == MLG_TENSOR_F32 || source.dtype == MLG_TENSOR_F64;
  const bool floating_target =
      target.dtype == MLG_TENSOR_F32 || target.dtype == MLG_TENSOR_F64;
  require(source.dtype == target.dtype || (floating_source && floating_target),
          "state_dict tensor dtype mismatch");
  if (!write)
    return;
  const auto count = elements(source.dims), bytes = width(target.dtype),
             source_bytes = width(source.dtype);
  std::string staged(count * bytes, '\0');
  if (source.dtype == target.dtype) {
    staged = std::move(source.data);
    if (!little_endian())
      reverse_elements(staged, bytes);
  } else
    for (size_t i = 0; i < count; ++i) {
      const auto value =
          source.dtype == MLG_TENSOR_F32
              ? read_number<float>(source.data.data() + i * source_bytes)
              : read_number<double>(source.data.data() + i * source_bytes);
      if (target.dtype == MLG_TENSOR_F32) {
        const float f = value;
        std::memcpy(staged.data() + i * bytes, &f, bytes);
      } else
        std::memcpy(staged.data() + i * bytes, &value, bytes);
    }
  for (size_t i = 0; i < count; ++i) {
    uint64_t at = target.offset;
    size_t linear = i;
    for (size_t axis = target.rank; axis > 0; --axis) {
      at += (linear % target.dims[axis - 1]) * target.strides[axis - 1];
      linear /= target.dims[axis - 1];
    }
    std::memcpy(static_cast<char *>(target.data) + at * bytes,
                staged.data() + i * bytes, bytes);
  }
}
std::string path(const MLGCheckpointRequest &request) {
  require(request.path && request.path_size > 0 &&
              request.path_size <= SIZE_MAX,
          "checkpoint path is required");
  std::string value(request.path, request.path_size);
  require(value.find('\0') == std::string::npos,
          "checkpoint path contains NUL");
  return value;
}
uint32_t execute(const MLGCheckpointRequest *request,
                 MLGCheckpointResult **output, MLGTensorError *error) noexcept {
  if (output)
    *output = nullptr;
  if (error)
    error->message[0] = 0;
  try {
    require(request && output && request->struct_size >= sizeof(*request),
            "checkpoint request ABI mismatch");
    require(request->data_size <= max_bytes &&
                (!request->data_size || request->data),
            "checkpoint input is too large or null");
    std::string_view data(request->data ? request->data : "",
                          request->data_size);
    auto result = std::make_unique<MLGCheckpointResult>();
    switch (request->operation) {
    case MLG_CHECKPOINT_SNAPSHOT:
      require(request->tensor, "Tensor argument is required");
      result->data = encode_tensor(snapshot(*request->tensor));
      break;
    case MLG_CHECKPOINT_VALIDATE:
    case MLG_CHECKPOINT_COPY:
      require(request->tensor, "Tensor argument is required");
      restore(data, *request->tensor,
              request->operation == MLG_CHECKPOINT_COPY);
      break;
    case MLG_CHECKPOINT_COUNT:
    case MLG_CHECKPOINT_NAME:
    case MLG_CHECKPOINT_TENSOR: {
      const auto entries = parse_state(data);
      result->info.integer = entries.size();
      if (request->operation != MLG_CHECKPOINT_COUNT) {
        require(request->index >= 0 &&
                    uint64_t(request->index) < entries.size(),
                "checkpoint entry index out of range");
        const auto &entry = entries[request->index];
        result->data =
            std::string(request->operation == MLG_CHECKPOINT_NAME ? entry.name
                                                                  : entry.data);
      }
      break;
    }
    case MLG_CHECKPOINT_SAVE: {
      const auto encoded = parse_state(data);
      std::vector<Entry> entries;
      for (const auto &entry : encoded)
        entries.push_back({std::string(entry.name), decode_tensor(entry.data)});
      save_pt(entries, path(*request));
      break;
    }
    case MLG_CHECKPOINT_LOAD: {
      ProfileScope timing("checkpoint.load");
      const auto entries = load_pt(path(*request));
      {
        ProfileScope encoding("checkpoint.encode_state");
        result->data = encode_state(entries);
      }
      break;
    }
    default:
      throw std::invalid_argument("unsupported checkpoint operation");
    }
    result->info.data = result->data.data();
    result->info.size = result->data.size();
    *output = result.release();
    return MLG_TENSOR_OK;
  } catch (const std::bad_alloc &) {
    if (error)
      std::snprintf(error->message, sizeof(error->message),
                    "checkpoint allocation failed");
    return MLG_TENSOR_NO_MEMORY;
  } catch (const std::exception &failure) {
    if (error)
      std::snprintf(error->message, sizeof(error->message), "%s",
                    failure.what());
    return MLG_TENSOR_INVALID;
  } catch (...) {
    if (error)
      std::snprintf(error->message, sizeof(error->message),
                    "checkpoint internal failure");
    return MLG_TENSOR_INTERNAL;
  }
}
const MLGCheckpointInfo *info(const MLGCheckpointResult *result) {
  return result ? &result->info : nullptr;
}
void release(MLGCheckpointResult *result) { delete result; }
const MLGTensorCheckpointV1 api{sizeof(MLGTensorCheckpointV1), execute, info,
                                release};
} // namespace
} // namespace mulang_tensor::checkpoint
namespace mulang_tensor {
const MLGTensorCheckpointV1 *checkpoint_api() { return &checkpoint::api; }
} // namespace mulang_tensor
