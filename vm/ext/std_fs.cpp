#include "mulang_vm/external_abi.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <algorithm>
#include <vector>
#include <cstdlib>

namespace {

thread_local std::string g_string_result;

bool fail(MLGExtError* out_error, const char* message) {
  if (out_error != nullptr) {
    out_error->message = message;
  }
  return false;
}

bool fail_message(MLGExtError* out_error, const std::string& message) {
  g_string_result = message;
  if (out_error != nullptr) {
    out_error->message = g_string_result.c_str();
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
    std::string* out_value,
    MLGExtError* out_error,
    const char* type_message) {
  if (index >= argc) {
    return fail(out_error, "argument index out of range");
  }
  if (args[index].tag != MLG_EXT_STRING) {
    return fail(out_error, type_message);
  }
  out_value->assign(args[index].as.string.data, args[index].as.string.length);
  return true;
}

bool read_path_arg(
    const MLGExtValue* args,
    uint32_t argc,
    uint32_t index,
    std::filesystem::path* out_path,
    MLGExtError* out_error) {
  std::string value;
  if (!read_string_arg(args, argc, index, &value, out_error, "expected String path")) {
    return false;
  }
  if (value.find('\0') != std::string::npos) {
    return fail(out_error, "path must not contain NUL bytes");
  }
  *out_path = std::filesystem::path(value);
  return true;
}

bool write_bool_result(MLGExtValue* out_result, bool value) {
  out_result->tag = MLG_EXT_BOOL;
  out_result->as.boolean = value ? 1 : 0;
  return true;
}

bool write_unit_result(MLGExtValue* out_result) {
  out_result->tag = MLG_EXT_UNIT;
  return true;
}

bool write_string_result(MLGExtValue* out_result, std::string value) {
  g_string_result = std::move(value);
  out_result->tag = MLG_EXT_STRING;
  out_result->as.string.data = g_string_result.empty() ? "" : g_string_result.data();
  out_result->as.string.length = static_cast<uint32_t>(g_string_result.size());
  return true;
}

bool ext_exists(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::filesystem::path path;
  if (!expect_argc(argc, 1, out_error) || !read_path_arg(args, argc, 0, &path, out_error)) {
    return false;
  }
  std::error_code ec;
  const bool exists = std::filesystem::exists(path, ec);
  if (ec) {
    return fail_message(out_error, "exists failed: " + ec.message());
  }
  return write_bool_result(out_result, exists);
}

bool ext_read_text(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  std::filesystem::path path;
  if (!expect_argc(argc, 1, out_error) || !read_path_arg(args, argc, 0, &path, out_error)) {
    return false;
  }

  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return fail_message(out_error, "read_text failed to open file");
  }

  std::string content(
      (std::istreambuf_iterator<char>(input)),
      std::istreambuf_iterator<char>());
  if (!input.good() && !input.eof()) {
    return fail_message(out_error, "read_text failed while reading file");
  }
  return write_string_result(out_result, std::move(content));
}

bool write_text_file(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    std::ios::openmode mode,
    const char* operation_name) {
  std::filesystem::path path;
  std::string content;
  if (!expect_argc(argc, 2, out_error)
      || !read_path_arg(args, argc, 0, &path, out_error)
      || !read_string_arg(args, argc, 1, &content, out_error, "expected String content")) {
    return false;
  }

  std::ofstream output(path, std::ios::binary | mode);
  if (!output) {
    return fail_message(out_error, std::string(operation_name) + " failed to open file");
  }

  output.write(content.data(), static_cast<std::streamsize>(content.size()));
  if (!output) {
    return fail_message(out_error, std::string(operation_name) + " failed while writing file");
  }
  output.close();
  if (!output) {
    return fail_message(out_error, std::string(operation_name) + " failed while closing file");
  }
  return write_unit_result(out_result);
}

bool ext_write_text(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return write_text_file(args, argc, out_result, out_error, std::ios::trunc, "write_text");
}

bool ext_append_text(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  return write_text_file(args, argc, out_result, out_error, std::ios::app, "append_text");
}

bool ext_is_directory(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  std::filesystem::path path;
  if (!expect_argc(argc, 1, error) || !read_path_arg(args, argc, 0, &path, error)) { return false; }
  std::error_code ec; const bool value = std::filesystem::is_directory(path, ec);
  if (ec == std::errc::no_such_file_or_directory) { ec.clear(); }
  return ec ? fail_message(error, "is_directory failed: " + ec.message()) : write_bool_result(result, value);
}
bool ext_absolute(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  std::filesystem::path path;
  if (!expect_argc(argc, 1, error) || !read_path_arg(args, argc, 0, &path, error)) { return false; }
  std::error_code ec; const auto absolute = std::filesystem::absolute(path, ec);
  if (ec) { return fail_message(error, "absolute failed: " + ec.message()); }
  const auto value = std::filesystem::weakly_canonical(absolute, ec);
  return ec ? fail_message(error, "absolute failed: " + ec.message()) : write_string_result(result, value.string());
}
bool ext_create_directories(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  std::filesystem::path path;
  if (!expect_argc(argc, 1, error) || !read_path_arg(args, argc, 0, &path, error)) { return false; }
  std::error_code ec; std::filesystem::create_directories(path, ec);
  return ec ? fail_message(error, "create_directories failed: " + ec.message()) : write_unit_result(result);
}
bool ext_entries(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  std::filesystem::path path;
  if (!expect_argc(argc, 1, error) || !read_path_arg(args, argc, 0, &path, error)) { return false; }
  std::error_code ec; std::vector<std::string> names;
  std::filesystem::directory_iterator it(path, ec), end;
  while (!ec && it != end) { names.push_back(it->path().filename().string()); it.increment(ec); }
  if (ec) { return fail_message(error, "entries failed: " + ec.message()); }
  std::sort(names.begin(), names.end());
  const auto field = [](const std::string& s) { return std::to_string(s.size()) + "\n" + s; };
  std::string value = field(std::to_string(names.size()));
  for (const auto& name : names) { value += field(name); }
  return write_string_result(result, std::move(value));
}
bool ext_remove_tree(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  std::filesystem::path path;
  if (!expect_argc(argc, 1, error) || !read_path_arg(args, argc, 0, &path, error)) { return false; }
  const auto normalized = path.lexically_normal();
  if (path.empty() || normalized == path.root_path() || normalized == "." || normalized == "..") {
    return fail(error, "remove_tree refuses an empty, root, or current directory path");
  }
  std::error_code ec; std::filesystem::remove_all(path, ec);
  return ec ? fail_message(error, "remove_tree failed: " + ec.message()) : write_unit_result(result);
}

bool ext_temporary_directory(const MLGExtValue*, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (!expect_argc(argc, 0, error)) { return false; }
  std::error_code ec; const auto directory = std::filesystem::temp_directory_path(ec);
  if (ec) { return fail_message(error, "temporary_directory failed: " + ec.message()); }
  const std::string pattern = (directory / "mulang_dir_XXXXXX").string();
  std::vector<char> path(pattern.begin(), pattern.end()); path.push_back('\0');
  if (!mkdtemp(path.data())) { return fail(error, "cannot create temporary directory"); }
  return write_string_result(result, path.data());
}

MLGExtValueTag kUnaryStringArgs[] = { MLG_EXT_STRING };
MLGExtValueTag kBinaryStringArgs[] = { MLG_EXT_STRING, MLG_EXT_STRING };

MLGExtFunctionDecl kFunctions[] = {
    { "exists", 1, MLG_EXT_BOOL, kUnaryStringArgs, ext_exists, "exists(path)" },
    { "read_text", 1, MLG_EXT_STRING, kUnaryStringArgs, ext_read_text, "read_text(path)" },
    { "write_text", 2, MLG_EXT_UNIT, kBinaryStringArgs, ext_write_text, "write_text(path, content)" },
    { "append_text", 2, MLG_EXT_UNIT, kBinaryStringArgs, ext_append_text, "append_text(path, content)" },
    { "is_directory", 1, MLG_EXT_BOOL, kUnaryStringArgs, ext_is_directory, "is_directory(path)" },
    { "absolute", 1, MLG_EXT_STRING, kUnaryStringArgs, ext_absolute, "canonical absolute path, including missing suffixes" },
    { "create_directories", 1, MLG_EXT_UNIT, kUnaryStringArgs, ext_create_directories, "create_directories(path)" },
    { "entries", 1, MLG_EXT_STRING, kUnaryStringArgs, ext_entries, "sorted length-framed entry names" },
    { "remove_tree", 1, MLG_EXT_UNIT, kUnaryStringArgs, ext_remove_tree, "remove_tree(path); does not follow symlinks" },
    { "temporary_directory", 0, MLG_EXT_STRING, nullptr, ext_temporary_directory, "create an owned temporary directory" },
};

MLGExtModule kModule = {
    MLG_EXT_ABI_VERSION,
    "std.fs",
    kFunctions,
    sizeof(kFunctions) / sizeof(kFunctions[0]),
};

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &kModule;
}
