#include "mulang_vm/external_abi.h"

#include <iostream>
#include <iterator>
#include <string>

namespace {

thread_local std::string g_result;

bool read_all(const MLGExtValue*, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 0) {
    if (error != nullptr) { error->message = "read_all expects no arguments"; }
    return false;
  }
  g_result.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
  if (std::cin.bad()) {
    if (error != nullptr) { error->message = "read_all failed while reading stdin"; }
    return false;
  }
  result->tag = MLG_EXT_STRING;
  result->as.string.data = g_result.data();
  result->as.string.length = static_cast<uint32_t>(g_result.size());
  return true;
}

bool write_all(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_STRING) {
    if (error != nullptr) { error->message = "write_all expects a String argument"; }
    return false;
  }
  std::cout.write(args[0].as.string.data, args[0].as.string.length);
  std::cout.flush();
  if (!std::cout) {
    if (error != nullptr) { error->message = "write_all failed while writing stdout"; }
    return false;
  }
  result->tag = MLG_EXT_UNIT;
  return true;
}

bool read_line(const MLGExtValue*, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 0) {
    if (error != nullptr) { error->message = "read_line expects no arguments"; }
    return false;
  }
  g_result.clear();
  if (std::getline(std::cin,g_result)) { g_result.push_back('\n'); }
  else if (std::cin.bad()) {
    if (error != nullptr) { error->message = "read_line failed while reading stdin"; }
    return false;
  }
  result->tag = MLG_EXT_STRING;
  result->as.string.data = g_result.data();
  result->as.string.length = static_cast<uint32_t>(g_result.size());
  return true;
}

constexpr MLGExtValueTag string_arg[] = {MLG_EXT_STRING};
bool write_error(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_STRING) {
    if (error != nullptr) { error->message = "write_error expects a String argument"; }
    return false;
  }
  std::cerr.write(args[0].as.string.data, args[0].as.string.length);
  std::cerr.flush();
  if (!std::cerr) {
    if (error != nullptr) { error->message = "write_error failed while writing stderr"; }
    return false;
  }
  result->tag = MLG_EXT_UNIT;
  return true;
}
MLGExtFunctionDecl kFunctions[] = {
    { "read_all", 0, MLG_EXT_STRING, nullptr, read_all, "read_all()" },
    { "read_line", 0, MLG_EXT_STRING, nullptr, read_line, "read_line()" },
    { "write_all", 1, MLG_EXT_UNIT, string_arg, write_all, "write_all(value)" },
    { "write_error", 1, MLG_EXT_UNIT, string_arg, write_error, "write_error(value)" },
};

MLGExtModule kModule = { MLG_EXT_ABI_VERSION, "std.io", kFunctions, 4 };

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &kModule;
}
