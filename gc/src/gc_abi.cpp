#include "mulang_gc/gc.h"

#include "mulang_gc/gc_core.hpp"

#include <cstring>
#include <exception>
#include <string>
#include <utility>
#include <vector>

struct MlGcHeap {
  mulang_vm::GcCore* core = nullptr;
  std::vector<MlGcLayout> c_layouts;
  std::vector<mulang_vm::GcLayout> layouts;
};

struct MlGcThread {
  MlGcHeap* heap = nullptr;
  mulang_vm::Mutator* mutator = nullptr;
};

namespace {

thread_local std::string g_last_error;

void set_error(const char* message) {
  g_last_error = message ? message : "";
}
void set_error(const std::exception& error) {
  g_last_error = error.what();
}

void visit_root(void* ctx, void* slot) {
  static_cast<std::vector<void*>*>(ctx)->push_back(slot);
}

void trampoline_scan(void* user, void* object, mulang_vm::GcVisitor* visitor) {
  auto* layout = static_cast<MlGcLayout*>(user);
  if (!layout || !layout->scan) return;
  MlGcVisitor c_visitor{visitor->ctx, visitor->visit, visitor->begin, visitor->end};
  layout->scan(object, &c_visitor);
}
std::size_t trampoline_ref_count(void* user, void* object) {
  auto* layout = static_cast<MlGcLayout*>(user);
  return layout && layout->ref_count ? layout->ref_count(object) : 0;
}
void* trampoline_clone(void* user, void* destination, void* source, void* aux) {
  auto* layout = static_cast<MlGcLayout*>(user);
  return layout && layout->clone_at ? layout->clone_at(destination, source, aux)
                                    : nullptr;
}
void trampoline_after_clone(void* user, void* destination, void* source) {
  auto* layout = static_cast<MlGcLayout*>(user);
  if (layout && layout->after_clone) layout->after_clone(destination, source);
}
void trampoline_destroy(void* user, void* object) {
  auto* layout = static_cast<MlGcLayout*>(user);
  if (layout && layout->destroy) layout->destroy(object);
}

mulang_vm::GcOptions to_options(const MlGcOptions* options) {
  mulang_vm::GcOptions result;
  if (!options) return result;
  result.eden_bytes = options->eden_bytes;
  result.survivor_bytes = options->survivor_bytes;
  result.old_page_bytes = options->old_page_bytes;
  result.old_max_bytes = options->old_max_bytes;
  result.large_object_bytes = options->large_object_bytes;
  result.workers = options->workers;
  result.tlab_bytes = options->tlab_bytes;
  result.promotion_age = options->promotion_age;
  result.cms_trigger = options->cms_trigger;
  result.cms_enabled = options->cms_enabled != 0;
  result.log = options->log != 0;
  result.stress_allocations = options->stress_allocations != 0;
  return result;
}

}  // namespace

extern "C" {

uint32_t ml_gc_abi_version(void) { return MLG_ABI_VERSION; }

const char* ml_gc_last_error(void) { return g_last_error.c_str(); }

MlGcHeap* ml_gc_create(const MlGcOptions* options, const MlGcLayout* layouts,
                       size_t layout_count, void (*destroy)(MlGcObject)) {
  try {
    auto heap = std::make_unique<MlGcHeap>();
    if (layout_count == 0 || layouts == nullptr) {
      set_error("GC layout table is empty");
      return nullptr;
    }
    heap->c_layouts.assign(layouts, layouts + layout_count);
    heap->layouts.resize(layout_count);
    for (size_t i = 0; i < layout_count; ++i) {
      const MlGcLayout& source = heap->c_layouts[i];
      mulang_vm::GcLayout& target = heap->layouts[i];
      target.id = source.id;
      target.kind_offset = source.kind_offset;
      target.mark_offset = source.mark_offset;
      target.generation_offset = source.generation_offset;
      target.size_offset = source.size_offset;
      target.plan_index_offset = source.plan_index_offset;
      target.scan = trampoline_scan;
      target.ref_count = trampoline_ref_count;
      target.clone_at = trampoline_clone;
      target.after_clone = trampoline_after_clone;
      target.payload = nullptr;
      target.destroy = trampoline_destroy;
      target.user = &heap->c_layouts[i];
    }
    heap->core = new mulang_vm::GcCore(
        to_options(options), heap->layouts,
        destroy ? destroy : [](MlGcObject) {});
    set_error("");
    return heap.release();
  } catch (const std::exception& error) {
    set_error(error);
    return nullptr;
  }
}

void ml_gc_destroy(MlGcHeap* heap) {
  if (!heap) return;
  try {
    delete heap->core;
  } catch (const std::exception& error) {
    set_error(error);
  }
  delete heap;
}

MlGcThread* ml_gc_attach(MlGcHeap* heap, MlGcRootsFn roots, void* user) {
  if (!heap || !roots) {
    set_error("GC attach requires a heap and root provider");
    return nullptr;
  }
  try {
    heap->core->attach_root_provider([roots, user] {
      std::vector<void*> slots;
      roots(user, visit_root, &slots);
      return slots;
    });
    auto* mutator = heap->core->current_mutator();
    if (mutator == nullptr) {
      set_error("GC mutator registration failed");
      return nullptr;
    }
    set_error("");
    return new MlGcThread{heap, mutator};
  } catch (const std::exception& error) {
    set_error(error);
    return nullptr;
  }
}

void ml_gc_detach(MlGcThread* thread) {
  if (!thread) return;
  try {
    thread->heap->core->detach_mutator();
    delete thread;
    set_error("");
  } catch (const std::exception& error) {
    set_error(error);
    delete thread;
  }
}

void ml_gc_poll(MlGcThread* thread) {
  if (!thread) return;
  try {
    thread->mutator->poll();
    set_error("");
  } catch (const std::exception& error) {
    set_error(error);
  }
}

void* ml_gc_alloc(MlGcThread* thread, size_t size, int* old, int* tlab) {
  if (!thread) {
    set_error("GC allocation requires a thread");
    return nullptr;
  }
  try {
    bool is_old = false;
    bool is_tlab = false;
    void* memory = thread->heap->core->allocate_raw(size, is_old, is_tlab);
    if (old) *old = is_old ? 1 : 0;
    if (tlab) *tlab = is_tlab ? 1 : 0;
    if (!memory) set_error("GC allocation returned null");
    else set_error("");
    return memory;
  } catch (const std::exception& error) {
    set_error(error);
    return nullptr;
  }
}

void ml_gc_publish(MlGcThread* thread, MlGcObject object, int old, int tlab) {
  if (!thread || !object) return;
  try {
    thread->heap->core->publish_object(object, old != 0, tlab != 0);
    set_error("");
  } catch (const std::exception& error) {
    set_error(error);
  }
}

void ml_gc_write_barrier(MlGcThread* thread, MlGcObject owner, void* slot,
                         MlGcObject value) {
  if (!thread) return;
  try {
    thread->heap->core->write_barrier(owner, slot, value);
    set_error("");
  } catch (const std::exception& error) {
    set_error(error);
  }
}

MlGcObject ml_gc_load_ref(MlGcThread*, void* slot) {
  return slot ? *static_cast<MlGcObject*>(slot) : nullptr;
}

void ml_gc_collect(MlGcThread* thread, int operation) {
  if (!thread) return;
  try {
    const auto epoch =
        thread->mutator->request(static_cast<mulang_vm::GcOperation>(operation));
    thread->mutator->wait(epoch);
    set_error("");
  } catch (const std::exception& error) {
    set_error(error);
  }
}

}  // extern "C"
