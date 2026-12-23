#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "mulang_gc/gc_runtime.hpp"
#include "mulang_gc/gc_space.hpp"
#include "mulang_gc/gc_workers.hpp"

namespace mulang_vm {

struct GcVisitor {
  void* ctx = nullptr;
  void (*visit)(void* ctx, void* slot) = nullptr;
  std::size_t begin = 0;
  std::size_t end = std::numeric_limits<std::size_t>::max();
};

enum class GcGeneration : std::uint8_t {
  Metadata = 0,
  Young = 1,
  Old = 2,
};

// The GC-visible part of an object.  The VM registers one descriptor per
// ObjectKind; the core never includes object.hpp.
struct GcLayout {
  std::uint32_t id = 0;
  std::size_t kind_offset = 0;
  std::size_t mark_offset = 0;
  std::size_t generation_offset = 0;
  std::size_t size_offset = 0;
  std::size_t plan_index_offset = 0;
  void (*scan)(void* user, GcObject object, GcVisitor* visitor) = nullptr;
  std::size_t (*ref_count)(void* user, GcObject object) = nullptr;
  GcObject (*clone_at)(void* user, void* destination, GcObject source,
                       void* aux) = nullptr;
  void (*after_clone)(void* user, GcObject destination, GcObject source) = nullptr;
  const std::string* (*payload)(void* user, GcObject object) = nullptr;
  void (*destroy)(void* user, GcObject object) = nullptr;
  void* user = nullptr;
};

// Allocation/space layer shared by the VM Heap and future AOT runtime.
class GcCore : public GcHost {
 public:
  GcCore(const GcOptions& options, std::vector<GcLayout> layouts, GcDestroyFn destroy);
  ~GcCore() override;
  GcCore(const GcCore&) = delete;
  GcCore& operator=(const GcCore&) = delete;

  GcStats stats() const;
  std::size_t young_used() const;
  std::size_t old_used() const;
  BlockSnapshot locate_old(const void* address) const;
  bool needs_collection() const;
  void fail_allocation_after(std::int64_t count) { allocation_failure_.store(count); }
  void fail_copy_after(std::int64_t count) { copy_failure_.store(count); }
  void limit_cms_queue_for_test(std::size_t count) { cms_queue_limit_ = count; }

  void* allocate_raw(std::size_t size, bool& old, bool& tlab);
  void publish_object(GcObject object, bool old, bool tlab);
  void scan_object(GcObject object, GcVisitor* visitor) const;
  const GcLayout& layout_of(GcObject object) const;
  GcGeneration generation_of(GcObject object) const;
  void set_generation(GcObject object, GcGeneration generation) const;
  std::size_t object_size_of(GcObject object) const;
  std::size_t& object_size_ref(GcObject object) const;
  std::size_t& plan_index(GcObject object) const;
  std::atomic<std::uint64_t>& mark_word(GcObject object) const;
  void write_barrier(GcObject owner, void* slot, GcObject value);

  void collect_garbage_slots(const std::vector<void*>& roots);
  void collect_minor_slots(const std::vector<void*>& roots);
  void cms_initial_mark_slots(const std::vector<void*>& roots);
  void cms_remark_slots(const std::vector<void*>& roots);
  void poll();
  void reset();
  bool cms_active() const override;
  bool cms_has_work() const override;
  bool cms_step() override;

 protected:
  void retire_tlab(Mutator& mutator) override;
  void collect_garbage_roots(const std::vector<void*>& roots) override;
  void collect_minor_roots(const std::vector<void*>& roots) override;
  void cms_initial_mark_roots(const std::vector<void*>& roots) override;
  void cms_remark_roots(const std::vector<void*>& roots) override;
  void* reserve_allocation(std::size_t size, bool& old, bool& tlab);
  void* tlab_reserve(Mutator& mutator, std::size_t size);
  void allocation_safepoint(std::size_t size);
  void publish(GcObject object, bool old, bool tlab);

  YoungSpace eden_;
  std::unique_ptr<YoungSpace> survivor_[2];
  unsigned from_survivor_ = 0;
  OldSpace old_;
  GcWorkers workers_;
  std::mutex eden_mutex_;
  std::atomic<std::uint64_t> allocated_since_gc_{0};
  std::atomic<std::uint64_t> allocated_bytes_{0};
  // Incremented whenever eden is cleared; TLABs from an older epoch are dead.
  std::atomic<std::uint64_t> eden_epoch_{0};
  std::atomic<std::int64_t> allocation_failure_{-1};
  std::atomic<std::int64_t> copy_failure_{-1};
  std::vector<GcLayout> layouts_;
  std::size_t kind_offset_ = 0;
  std::size_t mark_offset_ = 0;
  std::size_t generation_offset_ = 0;
  std::size_t size_offset_ = 0;
  std::size_t plan_index_offset_ = 0;

  enum class CmsPhase { Idle, Mark, AwaitRemark, Sweep };
  std::atomic<CmsPhase> cms_phase_{CmsPhase::Idle};
  std::uint64_t cms_epoch_ = 0;
  std::uint64_t cms_limit_ = 0;
  bool cms_overflow_ = false;
  std::size_t cms_queue_limit_ = SIZE_MAX;
  std::vector<GcObject> mark_queue_;
  std::vector<GcObject> sweep_candidates_;
  std::size_t sweep_index_ = 0;
  GcObject cms_scan_object_ = nullptr;
  std::size_t cms_scan_index_ = 0;

  void record_edges_locked(GcObject object);
  void record_edge_locked(void* slot);
  static void visit_edge(void* ctx, void* slot);
  void discover_locked(GcObject object);
  void scan_old_targets(GcObject object);
  void mark_root_sources(const std::vector<void*>& roots);
  void drain_mark_queue();
  std::vector<GcObject> full_trace(const std::vector<void*>& roots);
  void minor(const std::vector<void*>& roots, bool pressure);
  void log_event(const char* reason, std::uint64_t elapsed) const;
  void validate_options(const GcOptions& options) const;
};

inline GcGeneration GcCore::generation_of(GcObject object) const {
  return static_cast<GcGeneration>(
      *reinterpret_cast<const std::uint8_t*>(static_cast<const std::byte*>(object) +
                                             generation_offset_));
}
inline void GcCore::set_generation(GcObject object, GcGeneration generation) const {
  *reinterpret_cast<std::uint8_t*>(static_cast<std::byte*>(object) + generation_offset_) =
      static_cast<std::uint8_t>(generation);
}
inline std::size_t GcCore::object_size_of(GcObject object) const {
  return *reinterpret_cast<const std::size_t*>(static_cast<const std::byte*>(object) +
                                               size_offset_);
}
inline std::size_t& GcCore::object_size_ref(GcObject object) const {
  return *reinterpret_cast<std::size_t*>(static_cast<std::byte*>(object) + size_offset_);
}
inline std::size_t& GcCore::plan_index(GcObject object) const {
  return *reinterpret_cast<std::size_t*>(static_cast<std::byte*>(object) + plan_index_offset_);
}
inline std::atomic<std::uint64_t>& GcCore::mark_word(GcObject object) const {
  return *reinterpret_cast<std::atomic<std::uint64_t>*>(
      static_cast<std::byte*>(object) + mark_offset_);
}

}  // namespace mulang_vm
