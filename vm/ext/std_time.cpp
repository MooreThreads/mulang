#include "mulang_vm/external_abi.h"

#include <chrono>
#include <cstdint>
#include <ctime>
#include <thread>

namespace {

struct LocalTimeParts {
  std::int64_t hour;
  std::int64_t minute;
  std::int64_t second;
  std::int64_t millisecond;
};

bool expect_no_args(uint32_t argc, MLGExtError* out_error) {
  if (argc == 0) {
    return true;
  }
  out_error->message = "expected no arguments";
  return false;
}

LocalTimeParts read_local_time() {
  using namespace std::chrono;
  const auto now = system_clock::now();
  const auto time = system_clock::to_time_t(now);
  std::tm local_tm{};
#if defined(_WIN32)
  localtime_s(&local_tm, &time);
#else
  localtime_r(&time, &local_tm);
#endif
  const auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
  return LocalTimeParts{
      static_cast<std::int64_t>(local_tm.tm_hour),
      static_cast<std::int64_t>(local_tm.tm_min),
      static_cast<std::int64_t>(local_tm.tm_sec),
      static_cast<std::int64_t>(ms.count()),
  };
}

bool write_i64_result(MLGExtValue* out_result, std::int64_t value) {
  out_result->tag = MLG_EXT_I64;
  out_result->as.i64 = value;
  return true;
}

bool ext_hour(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_no_args(argc, out_error)) {
    return false;
  }
  return write_i64_result(out_result, read_local_time().hour);
}

bool ext_minute(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_no_args(argc, out_error)) {
    return false;
  }
  return write_i64_result(out_result, read_local_time().minute);
}

bool ext_second(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_no_args(argc, out_error)) {
    return false;
  }
  return write_i64_result(out_result, read_local_time().second);
}

bool ext_millisecond(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  (void)args;
  if (!expect_no_args(argc, out_error)) {
    return false;
  }
  return write_i64_result(out_result, read_local_time().millisecond);
}

bool ext_monotonic(const MLGExtValue*, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (!expect_no_args(argc, error)) return false;
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return write_i64_result(result, std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}
bool ext_sleep(const MLGExtValue* args, uint32_t argc, MLGExtValue* result, MLGExtError* error) {
  if (argc != 1 || args[0].tag != MLG_EXT_I64 || args[0].as.i64 < 0) {
    error->message = "sleep_ms expects nonnegative milliseconds"; return false;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(args[0].as.i64));
  result->tag = MLG_EXT_UNIT; return true;
}
const MLGExtValueTag kMilliseconds[] = {MLG_EXT_I64};
MLGExtFunctionDecl kFunctions[] = {
    { "monotonic_ns", 0, MLG_EXT_I64, nullptr, ext_monotonic, "Monotonic nanoseconds" },
    { "sleep_ms", 1, MLG_EXT_UNIT, kMilliseconds, ext_sleep, "Sleep for milliseconds" },
    { "hour_raw", 0, MLG_EXT_I64, nullptr, ext_hour, "Current local hour" },
    { "minute_raw", 0, MLG_EXT_I64, nullptr, ext_minute, "Current local minute" },
    { "second_raw", 0, MLG_EXT_I64, nullptr, ext_second, "Current local second" },
    { "millisecond_raw", 0, MLG_EXT_I64, nullptr, ext_millisecond, "Current local millisecond" },
};

MLGExtModule kModule = {
    MLG_EXT_ABI_VERSION,
    "std.time",
    kFunctions,
    sizeof(kFunctions) / sizeof(kFunctions[0]),
};

}  // namespace

extern "C" const MLGExtModule* mulang_ext_init_v1(void) {
  return &kModule;
}
