#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MLG_ABI_VERSION 1

#define MLG_COLLECT_MINOR 0
#define MLG_COLLECT_FULL 1

typedef void* MlGcObject;
typedef struct MlGcHeap MlGcHeap;
typedef struct MlGcThread MlGcThread;

typedef struct MlGcVisitor {
  void* ctx;
  void (*visit)(void* ctx, void* slot);
  size_t begin;
  size_t end;
} MlGcVisitor;

typedef struct MlGcLayout {
  uint32_t id;
  size_t kind_offset;
  size_t mark_offset;
  size_t generation_offset;
  size_t size_offset;
  size_t plan_index_offset;
  void (*scan)(MlGcObject object, MlGcVisitor* visitor);
  size_t (*ref_count)(MlGcObject object);
  MlGcObject (*clone_at)(void* destination, MlGcObject source, void* aux);
  void (*after_clone)(MlGcObject destination, MlGcObject source);
  void (*destroy)(MlGcObject object);
} MlGcLayout;

typedef struct MlGcOptions {
  size_t eden_bytes;
  size_t survivor_bytes;
  size_t old_page_bytes;
  size_t old_max_bytes;
  size_t large_object_bytes;
  size_t workers;
  size_t tlab_bytes;
  uint8_t promotion_age;
  double cms_trigger;
  int cms_enabled;
  int log;
  int stress_allocations;
} MlGcOptions;

typedef void (*MlGcRootVisitor)(void* ctx, void* slot);
typedef void (*MlGcRootsFn)(void* user, MlGcRootVisitor visit, void* ctx);

uint32_t ml_gc_abi_version(void);

MlGcHeap* ml_gc_create(const MlGcOptions* options, const MlGcLayout* layouts,
                       size_t layout_count, void (*destroy)(MlGcObject object));
void ml_gc_destroy(MlGcHeap* heap);

MlGcThread* ml_gc_attach(MlGcHeap* heap, MlGcRootsFn roots, void* user);
void ml_gc_detach(MlGcThread* thread);

void ml_gc_poll(MlGcThread* thread);
void* ml_gc_alloc(MlGcThread* thread, size_t size, int* old, int* tlab);
void ml_gc_publish(MlGcThread* thread, MlGcObject object, int old, int tlab);
void ml_gc_write_barrier(MlGcThread* thread, MlGcObject owner, void* slot,
                         MlGcObject value);
MlGcObject ml_gc_load_ref(MlGcThread* thread, void* slot);
void ml_gc_collect(MlGcThread* thread, int operation);

const char* ml_gc_last_error(void);

#ifdef __cplusplus
}
#endif
