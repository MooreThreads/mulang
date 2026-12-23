#include "mulang_vm/external_abi.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
thread_local std::string result_bytes;

bool fail(MLGExtError* error, const char* message) {
  if (error != nullptr) { error->message = message; }
  return false;
}

bool argument(const MLGExtValue* args, uint32_t argc, MLGExtValueTag tag, MLGExtError* error) {
  return (argc == 1 && args[0].tag == tag) || fail(error, "invalid binary conversion argument");
}

bool bytes(MLGExtValue* result, uint64_t value, unsigned width) {
  result_bytes.resize(width);
  for (unsigned i = 0; i < width; ++i) {
    result_bytes[i] = static_cast<char>((value >> (8 * i)) & 0xffU);
  }
  result->tag = MLG_EXT_STRING;
  result->as.string.data = result_bytes.data();
  result->as.string.length = width;
  return true;
}

bool byte(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (!argument(args, argc, MLG_EXT_I64, error)) { return false; }
  if (args[0].as.i64 < 0 || args[0].as.i64 > 255) { return fail(error, "byte value out of range"); }
  return bytes(result, static_cast<uint64_t>(args[0].as.i64), 1);
}

bool int64_le(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (!argument(args, argc, MLG_EXT_I64, error)) { return false; }
  return bytes(result, static_cast<uint64_t>(args[0].as.i64), 8);
}

bool float32_le(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (!argument(args, argc, MLG_EXT_F64, error)) { return false; }
  float value = static_cast<float>(args[0].as.f64);
  uint32_t bits = 0;
  static_assert(sizeof(value) == sizeof(bits));
  std::memcpy(&bits, &value, sizeof(bits));
  return bytes(result, bits, 4);
}

bool float64_le(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (!argument(args, argc, MLG_EXT_F64, error)) { return false; }
  uint64_t bits = 0;
  static_assert(sizeof(bits) == sizeof(args[0].as.f64));
  std::memcpy(&bits, &args[0].as.f64, sizeof(bits));
  return bytes(result, bits, 8);
}

bool float_literal(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (!argument(args, argc, MLG_EXT_STRING, error)) { return false; }
  std::string text(args[0].as.string.data, args[0].as.string.length);
  if (!text.empty() && (text.back() == 'f' || text.back() == 'F' || text.back() == 'd' || text.back() == 'D')) {
    text.pop_back();
  }
  char* end = nullptr;
  const double value = std::strtod(text.c_str(), &end);
  if (text.empty() || end != text.c_str() + text.size()) { return fail(error, "invalid floating literal"); }
  result->tag = MLG_EXT_F64;
  result->as.f64 = value;
  return true;
}

constexpr MLGExtValueTag int_arg[] = {MLG_EXT_I64};
constexpr MLGExtValueTag double_arg[] = {MLG_EXT_F64};
constexpr MLGExtValueTag string_arg[] = {MLG_EXT_STRING};
MLGExtFunctionDecl functions[] = {
  {"byte", 1, MLG_EXT_STRING, int_arg, byte, "byte(value)"},
  {"int64_le", 1, MLG_EXT_STRING, int_arg, int64_le, "int64_le(value)"},
  {"float32_le", 1, MLG_EXT_STRING, double_arg, float32_le, "float32_le(value)"},
  {"float64_le", 1, MLG_EXT_STRING, double_arg, float64_le, "float64_le(value)"},
  {"float_literal", 1, MLG_EXT_F64, string_arg, float_literal, "float_literal(text)"},
};
MLGExtModule module = {MLG_EXT_ABI_VERSION, "std.binary", functions, sizeof(functions) / sizeof(functions[0])};
}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) { return &module; }
