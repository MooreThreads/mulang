#include "mulang_vm/external_abi.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace {

thread_local std::string g_string_result;

constexpr MLGExtValueTag kUnaryStringArgs[] = { MLG_EXT_STRING };
constexpr MLGExtValueTag kStringIntArgs[] = { MLG_EXT_STRING, MLG_EXT_I64 };
constexpr MLGExtValueTag kSubstringArgs[] = { MLG_EXT_STRING, MLG_EXT_I64, MLG_EXT_I64 };
constexpr MLGExtValueTag kIndexOfFromArgs[] = { MLG_EXT_STRING, MLG_EXT_STRING, MLG_EXT_I64 };
constexpr MLGExtValueTag kBinaryStringArgs[] = { MLG_EXT_STRING, MLG_EXT_STRING };

bool fail(MLGExtError* out_error, const char* message) {
  if (out_error != nullptr) {
    out_error->message = message;
  }
  return false;
}

bool expect_argc(uint32_t argc, uint32_t expected, MLGExtError* out_error) {
  if (argc == expected) {
    return true;
  }
  return fail(out_error, "argument count mismatch");
}

bool read_string_arg(
    const MLGExtValue* args,
    uint32_t argc,
    uint32_t index,
    std::string_view* out_value,
    MLGExtError* out_error) {
  if (index >= argc || args[index].tag != MLG_EXT_STRING) {
    return fail(out_error, "expected String argument");
  }
  out_value->operator=(std::string_view(args[index].as.string.data, args[index].as.string.length));
  return true;
}

bool read_int_arg(
    const MLGExtValue* args,
    uint32_t argc,
    uint32_t index,
    std::int64_t* out_value,
    MLGExtError* out_error) {
  if (index >= argc || args[index].tag != MLG_EXT_I64) {
    return fail(out_error, "expected Int argument");
  }
  *out_value = args[index].as.i64;
  return true;
}

bool write_int(MLGExtValue* out_result, std::int64_t value) {
  out_result->tag = MLG_EXT_I64;
  out_result->as.i64 = value;
  return true;
}

bool write_bool(MLGExtValue* out_result, bool value) {
  out_result->tag = MLG_EXT_BOOL;
  out_result->as.boolean = value ? 1 : 0;
  return true;
}

bool write_string(MLGExtValue* out_result, std::string value) {
  g_string_result = std::move(value);
  out_result->tag = MLG_EXT_STRING;
  out_result->as.string.data = g_string_result.empty() ? "" : g_string_result.data();
  out_result->as.string.length = static_cast<std::uint32_t>(g_string_result.size());
  return true;
}

bool ext_length(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  std::string_view value;
  if (!expect_argc(argc, 1, out_error) || !read_string_arg(args, argc, 0, &value, out_error)) {
    return false;
  }
  return write_int(out_result, static_cast<std::int64_t>(value.size()));
}

bool ext_byte_at(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  std::string_view value;
  std::int64_t index = 0;
  if (!expect_argc(argc, 2, out_error)
      || !read_string_arg(args, argc, 0, &value, out_error)
      || !read_int_arg(args, argc, 1, &index, out_error)) {
    return false;
  }
  if (index < 0 || index >= static_cast<std::int64_t>(value.size())) {
    return fail(out_error, "byte_at index out of range");
  }
  return write_int(out_result, static_cast<unsigned char>(value[static_cast<std::size_t>(index)]));
}

bool ext_substring(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  std::string_view value;
  std::int64_t start = 0;
  std::int64_t length = 0;
  if (!expect_argc(argc, 3, out_error)
      || !read_string_arg(args, argc, 0, &value, out_error)
      || !read_int_arg(args, argc, 1, &start, out_error)
      || !read_int_arg(args, argc, 2, &length, out_error)) {
    return false;
  }
  if (start < 0 || length < 0 || start > static_cast<std::int64_t>(value.size())) {
    return fail(out_error, "substring range out of bounds");
  }
  const std::int64_t available = static_cast<std::int64_t>(value.size()) - start;
  const std::int64_t clipped = std::min(length, available);
  return write_string(out_result, std::string(value.substr(static_cast<std::size_t>(start), static_cast<std::size_t>(clipped))));
}

bool ext_index_of_from(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  std::string_view value;
  std::string_view needle;
  std::int64_t start = 0;
  if (!expect_argc(argc, 3, out_error)
      || !read_string_arg(args, argc, 0, &value, out_error)
      || !read_string_arg(args, argc, 1, &needle, out_error)
      || !read_int_arg(args, argc, 2, &start, out_error)) {
    return false;
  }
  if (start < 0) {
    start = 0;
  }
  if (start > static_cast<std::int64_t>(value.size())) {
    return write_int(out_result, -1);
  }
  const std::size_t found = value.find(needle, static_cast<std::size_t>(start));
  return write_int(out_result, found == std::string::npos ? -1 : static_cast<std::int64_t>(found));
}

bool ext_starts_with(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  std::string_view value;
  std::string_view prefix;
  if (!expect_argc(argc, 2, out_error)
      || !read_string_arg(args, argc, 0, &value, out_error)
      || !read_string_arg(args, argc, 1, &prefix, out_error)) {
    return false;
  }
  return write_bool(out_result, value.rfind(prefix, 0) == 0);
}

bool ext_ends_with(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  std::string_view value;
  std::string_view suffix;
  if (!expect_argc(argc, 2, out_error)
      || !read_string_arg(args, argc, 0, &value, out_error)
      || !read_string_arg(args, argc, 1, &suffix, out_error)) {
    return false;
  }
  return write_bool(
      out_result,
      value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0);
}

bool is_space(unsigned char ch) {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

bool ext_trim(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result, MLGExtError* out_error) {
  std::string_view value;
  if (!expect_argc(argc, 1, out_error) || !read_string_arg(args, argc, 0, &value, out_error)) {
    return false;
  }
  std::size_t start = 0;
  while (start < value.size() && is_space(static_cast<unsigned char>(value[start]))) {
    ++start;
  }
  std::size_t end = value.size();
  while (end > start && is_space(static_cast<unsigned char>(value[end - 1]))) {
    --end;
  }
  return write_string(out_result, std::string(value.substr(start, end - start)));
}

MLGExtFunctionDecl kFunctions[] = {
    { "length", 1, MLG_EXT_I64, kUnaryStringArgs, ext_length, "length(value)" },
    { "byte_at", 2, MLG_EXT_I64, kStringIntArgs, ext_byte_at, "byte_at(value, index)" },
    { "substring", 3, MLG_EXT_STRING, kSubstringArgs, ext_substring, "substring(value, start, length)" },
    { "index_of_from", 3, MLG_EXT_I64, kIndexOfFromArgs, ext_index_of_from, "index_of_from(value, needle, start)" },
    { "starts_with", 2, MLG_EXT_BOOL, kBinaryStringArgs, ext_starts_with, "starts_with(value, prefix)" },
    { "ends_with", 2, MLG_EXT_BOOL, kBinaryStringArgs, ext_ends_with, "ends_with(value, suffix)" },
    { "trim", 1, MLG_EXT_STRING, kUnaryStringArgs, ext_trim, "trim(value)" },
};

MLGExtModule kModule = {
    MLG_EXT_ABI_VERSION,
    "std.string",
    kFunctions,
    sizeof(kFunctions) / sizeof(kFunctions[0]),
};

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &kModule;
}
