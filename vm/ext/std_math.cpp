#include "mulang_vm/external_abi.h"

#include <math.h>
#include <stdint.h>

namespace {

constexpr double kPi = 3.14159265358979323846264338327950288;

bool expect_f64_args(
    const MLGExtValue* args,
    uint32_t argc,
    uint32_t expected_argc,
    MLGExtError* out_error) {
  if (argc != expected_argc) {
    out_error->message = "argument count mismatch";
    return false;
  }
  for (uint32_t i = 0; i < argc; ++i) {
    if (args[i].tag != MLG_EXT_F64) {
      out_error->message = "expected Double arguments";
      return false;
    }
  }
  return true;
}

bool unary_f64(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    double (*fn)(double)) {
  if (!expect_f64_args(args, argc, 1, out_error)) {
    return false;
  }
  out_result->tag = MLG_EXT_F64;
  out_result->as.f64 = fn(args[0].as.f64);
  return true;
}

bool binary_f64(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error,
    double (*fn)(double, double)) {
  if (!expect_f64_args(args, argc, 2, out_error)) {
    return false;
  }
  out_result->tag = MLG_EXT_F64;
  out_result->as.f64 = fn(args[0].as.f64, args[1].as.f64);
  return true;
}

#define MLG_UNARY_F64_WRAPPER(name, fn)                                               \
  bool name(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result,          \
            MLGExtError* out_error) {                                                 \
    return unary_f64(args, argc, out_result, out_error, fn);                          \
  }

#define MLG_BINARY_F64_WRAPPER(name, fn)                                              \
  bool name(const MLGExtValue* args, uint32_t argc, MLGExtValue* out_result,          \
            MLGExtError* out_error) {                                                 \
    return binary_f64(args, argc, out_result, out_error, fn);                         \
  }

MLG_UNARY_F64_WRAPPER(ext_sin, sin)
MLG_UNARY_F64_WRAPPER(ext_cos, cos)
MLG_UNARY_F64_WRAPPER(ext_tan, tan)
MLG_UNARY_F64_WRAPPER(ext_asin, asin)
MLG_UNARY_F64_WRAPPER(ext_acos, acos)
MLG_UNARY_F64_WRAPPER(ext_atan, atan)
MLG_BINARY_F64_WRAPPER(ext_atan2, atan2)
MLG_UNARY_F64_WRAPPER(ext_sinh, sinh)
MLG_UNARY_F64_WRAPPER(ext_cosh, cosh)
MLG_UNARY_F64_WRAPPER(ext_tanh, tanh)
MLG_UNARY_F64_WRAPPER(ext_asinh, asinh)
MLG_UNARY_F64_WRAPPER(ext_acosh, acosh)
MLG_UNARY_F64_WRAPPER(ext_atanh, atanh)
MLG_UNARY_F64_WRAPPER(ext_exp, exp)
MLG_UNARY_F64_WRAPPER(ext_exp2, exp2)
MLG_UNARY_F64_WRAPPER(ext_expm1, expm1)
MLG_UNARY_F64_WRAPPER(ext_log, log)
MLG_UNARY_F64_WRAPPER(ext_log10, log10)
MLG_UNARY_F64_WRAPPER(ext_log2, log2)
MLG_UNARY_F64_WRAPPER(ext_log1p, log1p)
MLG_UNARY_F64_WRAPPER(ext_sqrt, sqrt)
MLG_UNARY_F64_WRAPPER(ext_cbrt, cbrt)
MLG_UNARY_F64_WRAPPER(ext_ceil, ceil)
MLG_UNARY_F64_WRAPPER(ext_floor, floor)
MLG_UNARY_F64_WRAPPER(ext_trunc, trunc)
MLG_UNARY_F64_WRAPPER(ext_round, round)
MLG_UNARY_F64_WRAPPER(ext_fabs, fabs)
MLG_BINARY_F64_WRAPPER(ext_fmod, fmod)
MLG_BINARY_F64_WRAPPER(ext_remainder, remainder)
MLG_BINARY_F64_WRAPPER(ext_pow, pow)
MLG_BINARY_F64_WRAPPER(ext_hypot, hypot)
MLG_BINARY_F64_WRAPPER(ext_copysign, copysign)
MLG_BINARY_F64_WRAPPER(ext_fdim, fdim)
MLG_BINARY_F64_WRAPPER(ext_fmax, fmax)
MLG_BINARY_F64_WRAPPER(ext_fmin, fmin)
MLG_UNARY_F64_WRAPPER(ext_erf, erf)
MLG_UNARY_F64_WRAPPER(ext_erfc, erfc)
MLG_UNARY_F64_WRAPPER(ext_gamma, tgamma)
MLG_UNARY_F64_WRAPPER(ext_lgamma, lgamma)
bool ext_radians(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_f64_args(args, argc, 1, out_error)) {
    return false;
  }
  out_result->tag = MLG_EXT_F64;
  out_result->as.f64 = args[0].as.f64 * (kPi / 180.0);
  return true;
}

bool ext_degrees(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_f64_args(args, argc, 1, out_error)) {
    return false;
  }
  out_result->tag = MLG_EXT_F64;
  out_result->as.f64 = args[0].as.f64 * (180.0 / kPi);
  return true;
}

bool ext_isfinite(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_f64_args(args, argc, 1, out_error)) {
    return false;
  }
  out_result->tag = MLG_EXT_BOOL;
  out_result->as.boolean = isfinite(args[0].as.f64) ? 1 : 0;
  return true;
}

bool ext_isinf(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_f64_args(args, argc, 1, out_error)) {
    return false;
  }
  out_result->tag = MLG_EXT_BOOL;
  out_result->as.boolean = isinf(args[0].as.f64) ? 1 : 0;
  return true;
}

bool ext_isnan(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (!expect_f64_args(args, argc, 1, out_error)) {
    return false;
  }
  out_result->tag = MLG_EXT_BOOL;
  out_result->as.boolean = isnan(args[0].as.f64) ? 1 : 0;
  return true;
}

MLGExtValueTag kUnaryF64Args[] = { MLG_EXT_F64 };
MLGExtValueTag kBinaryF64Args[] = { MLG_EXT_F64, MLG_EXT_F64 };

MLGExtFunctionDecl kFunctions[] = {
    { "sin", 1, MLG_EXT_F64, kUnaryF64Args, ext_sin, "sin(x)" },
    { "cos", 1, MLG_EXT_F64, kUnaryF64Args, ext_cos, "cos(x)" },
    { "tan", 1, MLG_EXT_F64, kUnaryF64Args, ext_tan, "tan(x)" },
    { "asin", 1, MLG_EXT_F64, kUnaryF64Args, ext_asin, "asin(x)" },
    { "acos", 1, MLG_EXT_F64, kUnaryF64Args, ext_acos, "acos(x)" },
    { "atan", 1, MLG_EXT_F64, kUnaryF64Args, ext_atan, "atan(x)" },
    { "atan2", 2, MLG_EXT_F64, kBinaryF64Args, ext_atan2, "atan2(y, x)" },
    { "sinh", 1, MLG_EXT_F64, kUnaryF64Args, ext_sinh, "sinh(x)" },
    { "cosh", 1, MLG_EXT_F64, kUnaryF64Args, ext_cosh, "cosh(x)" },
    { "tanh", 1, MLG_EXT_F64, kUnaryF64Args, ext_tanh, "tanh(x)" },
    { "asinh", 1, MLG_EXT_F64, kUnaryF64Args, ext_asinh, "asinh(x)" },
    { "acosh", 1, MLG_EXT_F64, kUnaryF64Args, ext_acosh, "acosh(x)" },
    { "atanh", 1, MLG_EXT_F64, kUnaryF64Args, ext_atanh, "atanh(x)" },
    { "exp", 1, MLG_EXT_F64, kUnaryF64Args, ext_exp, "exp(x)" },
    { "exp2", 1, MLG_EXT_F64, kUnaryF64Args, ext_exp2, "exp2(x)" },
    { "expm1", 1, MLG_EXT_F64, kUnaryF64Args, ext_expm1, "expm1(x)" },
    { "log", 1, MLG_EXT_F64, kUnaryF64Args, ext_log, "log(x)" },
    { "log10", 1, MLG_EXT_F64, kUnaryF64Args, ext_log10, "log10(x)" },
    { "log2", 1, MLG_EXT_F64, kUnaryF64Args, ext_log2, "log2(x)" },
    { "log1p", 1, MLG_EXT_F64, kUnaryF64Args, ext_log1p, "log1p(x)" },
    { "sqrt", 1, MLG_EXT_F64, kUnaryF64Args, ext_sqrt, "sqrt(x)" },
    { "cbrt", 1, MLG_EXT_F64, kUnaryF64Args, ext_cbrt, "cbrt(x)" },
    { "ceil", 1, MLG_EXT_F64, kUnaryF64Args, ext_ceil, "ceil(x)" },
    { "floor", 1, MLG_EXT_F64, kUnaryF64Args, ext_floor, "floor(x)" },
    { "trunc", 1, MLG_EXT_F64, kUnaryF64Args, ext_trunc, "trunc(x)" },
    { "round", 1, MLG_EXT_F64, kUnaryF64Args, ext_round, "round(x)" },
    { "fabs", 1, MLG_EXT_F64, kUnaryF64Args, ext_fabs, "fabs(x)" },
    { "fmod", 2, MLG_EXT_F64, kBinaryF64Args, ext_fmod, "fmod(x, y)" },
    { "remainder", 2, MLG_EXT_F64, kBinaryF64Args, ext_remainder, "remainder(x, y)" },
    { "pow", 2, MLG_EXT_F64, kBinaryF64Args, ext_pow, "pow(x, y)" },
    { "hypot", 2, MLG_EXT_F64, kBinaryF64Args, ext_hypot, "hypot(x, y)" },
    { "copysign", 2, MLG_EXT_F64, kBinaryF64Args, ext_copysign, "copysign(x, y)" },
    { "fdim", 2, MLG_EXT_F64, kBinaryF64Args, ext_fdim, "fdim(x, y)" },
    { "fmax", 2, MLG_EXT_F64, kBinaryF64Args, ext_fmax, "fmax(x, y)" },
    { "fmin", 2, MLG_EXT_F64, kBinaryF64Args, ext_fmin, "fmin(x, y)" },
    { "erf", 1, MLG_EXT_F64, kUnaryF64Args, ext_erf, "erf(x)" },
    { "erfc", 1, MLG_EXT_F64, kUnaryF64Args, ext_erfc, "erfc(x)" },
    { "gamma", 1, MLG_EXT_F64, kUnaryF64Args, ext_gamma, "gamma(x)" },
    { "lgamma", 1, MLG_EXT_F64, kUnaryF64Args, ext_lgamma, "lgamma(x)" },
    { "isfinite", 1, MLG_EXT_BOOL, kUnaryF64Args, ext_isfinite, "isfinite(x)" },
    { "isinf", 1, MLG_EXT_BOOL, kUnaryF64Args, ext_isinf, "isinf(x)" },
    { "isnan", 1, MLG_EXT_BOOL, kUnaryF64Args, ext_isnan, "isnan(x)" },
    { "radians", 1, MLG_EXT_F64, kUnaryF64Args, ext_radians, "radians(x)" },
    { "degrees", 1, MLG_EXT_F64, kUnaryF64Args, ext_degrees, "degrees(x)" },
};

MLGExtModule kModule = {
    MLG_EXT_ABI_VERSION,
    "std.math",
    kFunctions,
    sizeof(kFunctions) / sizeof(kFunctions[0]),
};

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &kModule;
}
