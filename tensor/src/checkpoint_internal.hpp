#pragma once
#include "mulang_tensor/checkpoint.h"
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mulang_tensor::checkpoint {
constexpr uint64_t max_bytes = UINT64_C(1) << 30;
inline void require(bool condition, const char *message) {
  if (!condition)
    throw std::invalid_argument(message);
}
inline size_t width(uint32_t dtype) {
  switch (dtype) {
  case MLG_TENSOR_F32:
    return 4;
  case MLG_TENSOR_F64:
  case MLG_TENSOR_I64:
    return 8;
  case MLG_TENSOR_BOOL:
    return 1;
  default:
    throw std::invalid_argument("checkpoint dtype is unsupported");
  }
}
inline bool little_endian() {
  const uint16_t one = 1;
  return *reinterpret_cast<const uint8_t *>(&one) == 1;
}
inline void append_uint(std::string &out, uint64_t value, size_t bytes) {
  for (size_t i = 0; i < bytes; ++i) {
    out.push_back(static_cast<char>(value & 255));
    value >>= 8;
  }
}
inline uint64_t read_uint(std::string_view input, size_t &position,
                          size_t bytes) {
  require(bytes <= 8 && position <= input.size() &&
              bytes <= input.size() - position,
          "checkpoint is truncated");
  uint64_t result = 0;
  for (size_t i = 0; i < bytes; ++i)
    result |= uint64_t(static_cast<uint8_t>(input[position++])) << (i * 8);
  return result;
}
inline std::string_view take(std::string_view input, size_t &position,
                             uint64_t bytes) {
  require(position <= input.size() && bytes <= input.size() - position,
          "checkpoint is truncated");
  auto result = input.substr(position, static_cast<size_t>(bytes));
  position += bytes;
  return result;
}
inline void reverse_elements(std::string &data, size_t bytes) {
  for (size_t i = 0; i < data.size(); i += bytes)
    for (size_t j = 0; j < bytes / 2; ++j)
      std::swap(data[i + j], data[i + bytes - j - 1]);
}
struct Tensor {
  uint32_t dtype = 0;
  std::vector<int64_t> dims;
  std::string data;
};
struct Entry {
  std::string name;
  Tensor tensor;
};
uint64_t elements(const std::vector<int64_t> &dims);
bool utf8(std::string_view text);
Tensor decode_tensor(std::string_view data);
std::string encode_tensor(const Tensor &tensor);
std::string encode_state(const std::vector<Entry> &entries);
void save_pt(const std::vector<Entry> &entries, const std::string &path);
std::vector<Entry> load_pt(const std::string &path);
} // namespace mulang_tensor::checkpoint
