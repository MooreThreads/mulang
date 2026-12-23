#include "mulang_aot/runtime.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}
}  // namespace

int main() {
  MlAotRuntime* runtime = mlrt_create();
  require(runtime != nullptr, mlrt_last_error());
  void* number = nullptr;
  void* text = nullptr;
  mlrt_root_push(runtime, &number);
  mlrt_root_push(runtime, &text);
  number = mlrt_make_int(runtime, 42);
  require(number != nullptr, mlrt_last_error());
  const std::string content = "hello";
  text = mlrt_make_string(runtime, content.data(), content.size());
  require(text != nullptr, mlrt_last_error());
  mlrt_print(runtime, number);
  mlrt_print(runtime, text);
  mlrt_collect(runtime, 0);
  require(mlrt_last_error()[0] == '\0', mlrt_last_error());
  mlrt_collect(runtime, 1);
  require(number != nullptr && text != nullptr, "roots survive full GC");
  mlrt_print(runtime, number);
  mlrt_print(runtime, text);
  mlrt_root_pop(runtime);
  mlrt_root_pop(runtime);
  mlrt_destroy(runtime);
  std::cout << "PASS runtime-objects\n";
  return 0;
}
