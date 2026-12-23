#include "mulang_aot/runtime.h"

#include "mulang_vm/heap.hpp"
#include "mulang_vm/object.hpp"

#include <cstring>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

namespace {

thread_local std::string g_last_error;

void set_error(const std::exception& error) { g_last_error = error.what(); }
void set_error(const char* message) { g_last_error = message ? message : ""; }

}  // namespace

struct MlAotRuntime {
  mulang_vm::MetadataSpace metadata;
  mulang_vm::Heap heap;
  std::vector<mulang_vm::ObjPtr*> roots;
  bool attached = false;

  MlAotRuntime()
      : heap(metadata, mulang_vm::GcOptions::from_environment()) {}
  ~MlAotRuntime() {
    if (attached) {
      try {
        heap.detach_mutator();
      } catch (...) {
      }
    }
  }
};

extern "C" {

const char* mlrt_last_error(void) { return g_last_error.c_str(); }

MlAotRuntime* mlrt_create(void) {
  try {
    auto* runtime = new MlAotRuntime();
    runtime->heap.attach_mutator([runtime] { return runtime->roots; });
    runtime->attached = true;
    set_error("");
    return runtime;
  } catch (const std::exception& error) {
    set_error(error);
    return nullptr;
  }
}

void mlrt_destroy(MlAotRuntime* runtime) {
  if (!runtime) return;
  delete runtime;
}

void* mlrt_make_int(MlAotRuntime* runtime, int64_t value) {
  if (!runtime) {
    set_error("runtime is null");
    return nullptr;
  }
  try {
    auto* object = runtime->heap.make_int(value);
    set_error("");
    return object;
  } catch (const std::exception& error) {
    set_error(error);
    return nullptr;
  }
}

void* mlrt_make_string(MlAotRuntime* runtime, const char* bytes, size_t length) {
  if (!runtime || (!bytes && length != 0)) {
    set_error("invalid string");
    return nullptr;
  }
  try {
    auto* object = runtime->heap.make_string(std::string(bytes ? bytes : "", length));
    set_error("");
    return object;
  } catch (const std::exception& error) {
    set_error(error);
    return nullptr;
  }
}

void mlrt_print(MlAotRuntime* runtime, void* value) {
  if (!runtime) return;
  try {
    std::cout << mulang_vm::object_to_string(static_cast<mulang_vm::ObjPtr>(value))
              << '\n';
    set_error("");
  } catch (const std::exception& error) {
    set_error(error);
  }
}

void mlrt_root_push(MlAotRuntime* runtime, void** slot) {
  if (runtime && slot) runtime->roots.push_back(reinterpret_cast<mulang_vm::ObjPtr*>(slot));
}

void mlrt_root_pop(MlAotRuntime* runtime) {
  if (runtime && !runtime->roots.empty()) runtime->roots.pop_back();
}

void mlrt_collect(MlAotRuntime* runtime, int full) {
  if (!runtime) return;
  try {
    if (full) {
      runtime->heap.collect_garbage(runtime->roots);
    } else {
      runtime->heap.collect_minor(runtime->roots);
    }
    set_error("");
  } catch (const std::exception& error) {
    set_error(error);
  }
}

}  // extern "C"
