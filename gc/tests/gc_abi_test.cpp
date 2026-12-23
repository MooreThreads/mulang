#include "mulang_gc/gc.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <new>
#include <stdexcept>

namespace {

struct FakeObject {
  std::atomic<std::uint64_t> mark{0};
  std::uint8_t generation = 1;
  std::size_t size = 0;
  std::size_t plan_index = 0;
  std::uint8_t kind = 1;
  FakeObject* refs[2] = {nullptr, nullptr};
};

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void scan_fake(MlGcObject object, MlGcVisitor* visitor) {
  auto* value = static_cast<FakeObject*>(object);
  const std::size_t begin = visitor->begin < 2 ? visitor->begin : 2;
  const std::size_t end = visitor->end < 2 ? visitor->end : 2;
  for (std::size_t i = begin; i < end; ++i) {
    visitor->visit(visitor->ctx, &value->refs[i]);
  }
}

std::size_t refs_fake(MlGcObject) { return 2; }

MlGcObject clone_fake(void* destination, MlGcObject source, void*) {
  auto* original = static_cast<FakeObject*>(source);
  auto* copy = new (destination) FakeObject();
  copy->generation = original->generation;
  copy->size = original->size;
  copy->plan_index = original->plan_index;
  copy->kind = original->kind;
  copy->refs[0] = original->refs[0];
  copy->refs[1] = original->refs[1];
  return copy;
}

void destroy_fake(MlGcObject object) {
  static_cast<FakeObject*>(object)->~FakeObject();
}

FakeObject** g_root = nullptr;

void roots_fake(void*, MlGcRootVisitor visit, void* ctx) {
  visit(ctx, g_root);
}

FakeObject* allocate(MlGcThread* thread, std::size_t size) {
  int old = 0;
  int tlab = 0;
  void* memory = ml_gc_alloc(thread, size, &old, &tlab);
  require(memory != nullptr, ml_gc_last_error());
  auto* object = new (memory) FakeObject();
  object->size = size;
  object->generation = old ? 2 : 1;
  ml_gc_publish(thread, object, old, tlab);
  require(ml_gc_last_error()[0] == '\0', ml_gc_last_error());
  return object;
}

}  // namespace

int main() {
  require(ml_gc_abi_version() == MLG_ABI_VERSION, "GC ABI version mismatch");

  MlGcLayout layouts[2]{};
  for (std::size_t i = 0; i < 2; ++i) {
    layouts[i].id = static_cast<std::uint32_t>(i);
    layouts[i].kind_offset = offsetof(FakeObject, kind);
    layouts[i].mark_offset = offsetof(FakeObject, mark);
    layouts[i].generation_offset = offsetof(FakeObject, generation);
    layouts[i].size_offset = offsetof(FakeObject, size);
    layouts[i].plan_index_offset = offsetof(FakeObject, plan_index);
    layouts[i].scan = scan_fake;
    layouts[i].ref_count = refs_fake;
    layouts[i].clone_at = clone_fake;
    layouts[i].destroy = destroy_fake;
  }

  MlGcOptions options{};
  options.eden_bytes = 4096;
  options.survivor_bytes = 4096;
  options.old_page_bytes = 4096;
  options.old_max_bytes = 65536;
  options.large_object_bytes = 32768;
  options.workers = 1;
  options.tlab_bytes = 1024;
  options.promotion_age = 2;
  options.cms_trigger = 0.65;
  options.cms_enabled = 0;

  MlGcHeap* heap = ml_gc_create(&options, layouts, 2, destroy_fake);
  require(heap != nullptr, ml_gc_last_error());
  FakeObject* root = nullptr;
  g_root = &root;
  MlGcThread* thread = ml_gc_attach(heap, roots_fake, nullptr);
  require(thread != nullptr, ml_gc_last_error());

  FakeObject* child = allocate(thread, sizeof(FakeObject));
  FakeObject* parent = allocate(thread, sizeof(FakeObject));
  parent->refs[0] = child;
  root = parent;
  ml_gc_write_barrier(thread, parent, &parent->refs[0], child);
  require(ml_gc_last_error()[0] == '\0', ml_gc_last_error());

  FakeObject* before_parent = root;
  FakeObject* before_child = root->refs[0];
  ml_gc_collect(thread, MLG_COLLECT_MINOR);
  require(ml_gc_last_error()[0] == '\0', ml_gc_last_error());
  require(root != nullptr, "root survives minor GC");
  require(root->refs[0] != nullptr, "child survives minor GC");
  (void)before_parent;
  (void)before_child;

  ml_gc_collect(thread, MLG_COLLECT_FULL);
  require(ml_gc_last_error()[0] == '\0', ml_gc_last_error());
  require(root != nullptr && root->refs[0] != nullptr, "roots survive full GC");

  ml_gc_detach(thread);
  ml_gc_destroy(heap);
  std::cout << "PASS gc-abi\n";
  return 0;
}
