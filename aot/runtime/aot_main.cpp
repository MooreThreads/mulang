// Minimal AOT launcher for the first vertical slice.  The generated
// assembly exports ml_aot_entry; this file only provides main() and scalar
// print helpers.  It deliberately does not include the interpreter or GC.

#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" std::uint64_t ml_aot_entry();

extern "C" void mlrt_print_i64(std::int64_t value) {
  std::printf("%lld\n", static_cast<long long>(value));
}

extern "C" void mlrt_print_bool(std::int64_t value) {
  std::printf("%s\n", value ? "true" : "false");
}

extern "C" void mlrt_print_unit() {
  std::printf("unit\n");
}

extern "C" [[noreturn]] void mlrt_div_zero() {
  std::fprintf(stderr, "mulang-vm error: Division by zero\n");
  std::fflush(stderr);
  std::exit(2);
}

int main() {
  (void)ml_aot_entry();
  std::fflush(stdout);
  return 0;
}
