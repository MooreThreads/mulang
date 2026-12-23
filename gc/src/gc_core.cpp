#include "mulang_gc/gc_core.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <unordered_set>
#include <stdexcept>

namespace mulang_vm {

GcCore::GcCore(const GcOptions& options, std::vector<GcLayout> layouts, GcDestroyFn destroy)
    : GcHost(options),
      eden_(options.eden_bytes, destroy),
      survivor_{std::make_unique<YoungSpace>(options.survivor_bytes, destroy),
                std::make_unique<YoungSpace>(options.survivor_bytes, destroy)},
      old_(options.old_page_bytes, options.old_max_bytes, destroy),
      workers_(options.workers),
      layouts_(std::move(layouts)) {
  validate_options(options);
  kind_offset_ = layouts_.empty() ? 0 : layouts_.front().kind_offset;
  mark_offset_ = layouts_.empty() ? 0 : layouts_.front().mark_offset;
  generation_offset_ = layouts_.empty() ? 0 : layouts_.front().generation_offset;
  size_offset_ = layouts_.empty() ? 0 : layouts_.front().size_offset;
  plan_index_offset_ = layouts_.empty() ? 0 : layouts_.front().plan_index_offset;
  for (const auto& layout : layouts_) {
    if (layout.id >= layouts_.size()) {
      throw std::invalid_argument("GC layout id exceeds layout table");
    }
  }
}
GcCore::~GcCore() { shutdown(); }
void GcCore::validate_options(const GcOptions& options) const {
  if (options.eden_bytes < sizeof(void*) || options.survivor_bytes < sizeof(void*)
      || options.tlab_bytes == 0 || options.promotion_age == 0 ||
      !std::isfinite(options.cms_trigger) || options.cms_trigger <= 0 ||
      options.cms_trigger > 1 || options.old_max_bytes < OldSpace::card_size) {
    throw std::invalid_argument("Invalid GC capacities, promotion age, TLAB size or CMS trigger");
  }
}
GcStats GcCore::stats() const {
  GcStats result;
  {
    std::lock_guard<std::mutex> lock(old_mutex_);
    result = stats_;
  }
  result.allocated_bytes = allocated_bytes_.load(std::memory_order_relaxed);
  return result;
}
std::size_t GcCore::young_used() const {
  return eden_.used() + survivor_[from_survivor_]->used();
}
std::size_t GcCore::old_used() const {
  std::lock_guard<std::mutex> lock(old_mutex_);
  return old_.used();
}
BlockSnapshot GcCore::locate_old(const void* address) const {
  std::lock_guard<std::mutex> lock(old_mutex_);
  return old_.locate(address);
}
bool GcCore::needs_collection() const {
  return allocated_since_gc_.load(std::memory_order_relaxed) >= options_.eden_bytes;
}
const GcLayout& GcCore::layout_of(GcObject object) const {
  if (object == nullptr || kind_offset_ >= 4096) {
    throw std::logic_error("GC object layout lookup failed");
  }
  const auto kind = *reinterpret_cast<const std::uint8_t*>(
      static_cast<const std::byte*>(object) + kind_offset_);
  if (kind >= layouts_.size() || layouts_[kind].scan == nullptr) {
    throw std::logic_error("GC object kind has no registered layout");
  }
  return layouts_[kind];
}
void* GcCore::allocate_raw(std::size_t size, bool& old, bool& tlab) {
  allocation_safepoint(size);
  return reserve_allocation(size, old, tlab);
}
void GcCore::publish_object(GcObject object, bool old, bool tlab) {
  publish(object, old, tlab);
}
void GcCore::scan_object(GcObject object, GcVisitor* visitor) const {
  const GcLayout& layout = layout_of(object);
  layout.scan(layout.user, object, visitor);
}
void GcCore::allocation_safepoint(std::size_t size) {
  if (poisoned()) throw std::runtime_error("GC heap is fatal");
  Mutator* mutator = current_mutator();
  if (mutator == nullptr) return;
  mutator->poll();
  if (options_.stress_allocations ||
      (size < options_.large_object_bytes && size <= eden_.capacity() &&
       size > eden_.capacity() - eden_.used())) {
    wait_gc(request_gc());
  }
}
void* GcCore::tlab_reserve(Mutator& mutator, std::size_t size) {
  Tlab& tlab = mutator.tlab_;
  const auto epoch = eden_epoch_.load(std::memory_order_acquire);
  if (tlab.epoch != epoch) {
    assert(tlab.objects.empty());
    tlab.reset();
  }
  if (tlab.available() >= size) {
    void* result = tlab.top;
    tlab.top += size;
    return result;
  }
  if (tlab.active()) retire_tlab(mutator);
  std::size_t chunk = std::max(size, options_.tlab_bytes);
  const std::size_t quarter = eden_.capacity() / 4;
  if (chunk > quarter) chunk = std::max(size, quarter);
  std::lock_guard<std::mutex> lock(eden_mutex_);
  void* base = eden_.reserve(chunk);
  if (base == nullptr && chunk > size) {
    chunk = size;
    base = eden_.reserve(chunk);
  }
  if (base == nullptr) return nullptr;
  tlab.top = static_cast<std::byte*>(base);
  tlab.limit = tlab.top + chunk;
  tlab.epoch = epoch;
  void* result = tlab.top;
  tlab.top += size;
  return result;
}
void GcCore::retire_tlab(Mutator& mutator) {
  Tlab& tlab = mutator.tlab_;
  const auto epoch = eden_epoch_.load(std::memory_order_acquire);
  if (tlab.epoch == epoch && !tlab.objects.empty()) {
    std::lock_guard<std::mutex> lock(eden_mutex_);
    eden_.adopt(tlab.objects);
  } else if (tlab.epoch != epoch) {
    // A collection cleared eden after this buffer was retired; anything still
    // listed belongs to the old generation of storage and must be dropped.
    assert(tlab.objects.empty());
    tlab.objects.clear();
  }
  tlab.top = nullptr;
  tlab.limit = nullptr;
  tlab.epoch = epoch;
}
void* GcCore::reserve_allocation(std::size_t size, bool& old, bool& tlab) {
  auto failure = allocation_failure_.load(std::memory_order_relaxed);
  while (failure >= 0) {
    const auto next = failure == 0 ? std::int64_t{-1} : failure - 1;
    if (allocation_failure_.compare_exchange_weak(failure, next, std::memory_order_relaxed)) {
      if (failure == 0) throw std::bad_alloc();
      break;
    }
  }
  old = size >= options_.large_object_bytes || size > eden_.capacity();
  tlab = false;
  if (!old) {
    Mutator* mutator = current_mutator();
    if (mutator != nullptr) {
      if (auto* result = tlab_reserve(*mutator, size)) {
        tlab = true;
        return result;
      }
      // A registered mutator that cannot refill falls back to nonmoving old
      // storage rather than exposing an unregistered raw young pointer.
      old = true;
    } else if (runtime_snapshot() != nullptr) {
      // Unregistered host threads must not allocate young while another
      // mutator may trigger a moving collection.
      old = true;
    } else {
      std::lock_guard<std::mutex> lock(eden_mutex_);
      if (auto* result = eden_.reserve(size)) return result;
      old = true;
    }
  }
  std::lock_guard<std::mutex> lock(old_mutex_);
  return old_.reserve(size);
}
void GcCore::publish(GcObject object, bool old, bool tlab) {
  if (old) {
    std::lock_guard<std::mutex> lock(old_mutex_);
    old_.initialize(object);
    record_edges_locked(object);
    old_.publish(object);
    return;
  }
  if (tlab) {
    Mutator* mutator = current_mutator();
    if (mutator == nullptr) {
      throw std::logic_error("TLAB publication requires a registered mutator");
    }
    mutator->tlab_.objects.push_back(object);
    return;
  }
  std::lock_guard<std::mutex> lock(eden_mutex_);
  eden_.commit(object);
}

namespace {
using Clock = std::chrono::steady_clock;
std::uint64_t ns_since(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}
constexpr std::uint64_t kTagMask = 3;
constexpr std::uint64_t kForwarded = 1;
constexpr std::uint64_t kCopying = 2;
constexpr unsigned kAgeShift = 2;
constexpr std::uint64_t kAgeMask = std::uint64_t{0xFF} << kAgeShift;
bool is_normal_mark(std::uint64_t mark) { return (mark & kTagMask) == 0; }
bool is_forwarded_mark(std::uint64_t mark) { return (mark & kTagMask) == kForwarded; }
bool is_copying_mark(std::uint64_t mark) { return (mark & kTagMask) == kCopying; }
std::uint8_t mark_age(std::uint64_t mark) {
  return static_cast<std::uint8_t>((mark & kAgeMask) >> kAgeShift);
}
std::uint64_t with_age(std::uint64_t mark, std::uint8_t age) {
  return (mark & ~kAgeMask) | (std::uint64_t{age} << kAgeShift);
}
std::uint64_t forwarded_mark(GcObject destination) {
  return (reinterpret_cast<std::uint64_t>(destination) & ~kTagMask) | kForwarded;
}
GcObject forwardee(std::uint64_t mark) {
  return reinterpret_cast<GcObject>(mark & ~kTagMask);
}
}  // namespace

void GcCore::write_barrier(GcObject owner, void* slot, GcObject value) {
  std::lock_guard<std::mutex> lock(old_mutex_);
  if (generation_of(owner) == GcGeneration::Old && value &&
      generation_of(value) == GcGeneration::Young) {
    old_.dirty(slot);
  }
  if (cms_phase_.load() == CmsPhase::Mark ||
      cms_phase_.load() == CmsPhase::AwaitRemark) {
    discover_locked(value);
  }
}
void GcCore::record_edge_locked(void* slot) {
  auto* value = *static_cast<GcObject*>(slot);
  if (value && generation_of(value) == GcGeneration::Young) old_.dirty(slot);
  if (cms_phase_.load() == CmsPhase::Mark ||
      cms_phase_.load() == CmsPhase::AwaitRemark) {
    discover_locked(value);
  }
}
void GcCore::visit_edge(void* ctx, void* slot) {
  static_cast<GcCore*>(ctx)->record_edge_locked(slot);
}
void GcCore::record_edges_locked(GcObject object) {
  GcVisitor visitor{this, &GcCore::visit_edge};
  scan_object(object, &visitor);
}
void GcCore::discover_locked(GcObject object) {
  if (!object || generation_of(object) != GcGeneration::Old || cms_overflow_) return;
  auto* block = old_.block(object);
  if (!block || block->state != BlockState::Published) return;
  if (block->mark_epoch == cms_epoch_) return;
  try {
    if (mark_queue_.size() >= cms_queue_limit_) throw std::bad_alloc();
    mark_queue_.push_back(object);
    block->mark_epoch = cms_epoch_;
    ++stats_.cms_marked;
  } catch (const std::bad_alloc&) {
    cms_overflow_ = true;
  }
}
void GcCore::scan_old_targets(GcObject object) {
  GcVisitor visitor{this, &GcCore::visit_edge};
  scan_object(object, &visitor);
}
void GcCore::mark_root_sources(const std::vector<void*>& roots) {
  std::vector<void*> all_roots = roots;
  append_scoped_roots(all_roots);
  {
    std::lock_guard<std::mutex> lock(old_mutex_);
    for (void* root : all_roots) {
      if (root) discover_locked(*static_cast<GcObject*>(root));
    }
  }
  for (GcObject object : eden_.objects()) scan_old_targets(object);
  for (GcObject object : survivor_[from_survivor_]->objects()) scan_old_targets(object);
}
void GcCore::drain_mark_queue() {
  if (cms_scan_object_) scan_old_targets(cms_scan_object_);
  cms_scan_object_ = nullptr;
  for (;;) {
    GcObject object = nullptr;
    {
      std::lock_guard<std::mutex> lock(old_mutex_);
      if (mark_queue_.empty() || cms_overflow_) return;
      object = mark_queue_.back();
      mark_queue_.pop_back();
    }
    scan_old_targets(object);
  }
}
bool GcCore::cms_active() const { return cms_phase_.load() != CmsPhase::Idle; }
bool GcCore::cms_has_work() const {
  const auto phase = cms_phase_.load();
  return phase == CmsPhase::Mark || phase == CmsPhase::Sweep;
}
void GcCore::cms_initial_mark_slots(const std::vector<void*>& roots) {
  if (auto* mutator = current_mutator()) retire_tlab(*mutator);
  if (cms_active() || !options_.cms_enabled) return;
  {
    std::lock_guard<std::mutex> lock(old_mutex_);
    sweep_candidates_ = old_.objects();
    mark_queue_.clear();
    mark_queue_.reserve(sweep_candidates_.size());
    ++cms_epoch_;
    cms_limit_ = old_.last_identity();
    cms_overflow_ = false;
    cms_scan_object_ = nullptr;
    cms_scan_index_ = 0;
    sweep_index_ = 0;
    cms_phase_.store(CmsPhase::Mark);
  }
  mark_root_sources(roots);
  log_event("cms-initial", 0);
}
void GcCore::cms_remark_slots(const std::vector<void*>& roots) {
  if (auto* mutator = current_mutator()) retire_tlab(*mutator);
  if (!cms_active() || cms_phase_.load() == CmsPhase::Sweep) return;
  const auto started = Clock::now();
  mark_root_sources(roots);
  drain_mark_queue();
  bool overflow;
  {
    std::lock_guard<std::mutex> lock(old_mutex_);
    overflow = cms_overflow_;
  }
  if (overflow) {
    full_trace(roots);
    {
      std::lock_guard<std::mutex> lock(old_mutex_);
      ++stats_.pressure_recoveries;
    }
    log_event("cms-overflow-full", ns_since(started));
  } else {
    cms_phase_.store(CmsPhase::Sweep);
    {
      std::lock_guard<std::mutex> lock(old_mutex_);
      stats_.remark_ns += ns_since(started);
    }
    log_event("cms-remark", ns_since(started));
  }
}
bool GcCore::cms_step() {
  const auto phase = cms_phase_.load();
  if (phase == CmsPhase::Mark) {
    if (!cms_scan_object_) {
      std::lock_guard<std::mutex> lock(old_mutex_);
      if (mark_queue_.empty() || cms_overflow_) {
        cms_phase_.store(CmsPhase::AwaitRemark);
        return true;
      }
      cms_scan_object_ = mark_queue_.back();
      mark_queue_.pop_back();
      cms_scan_index_ = 0;
    }
    const std::size_t count =
        layout_of(cms_scan_object_).ref_count(layout_of(cms_scan_object_).user, cms_scan_object_);
    const auto end = std::min(count, cms_scan_index_ + 256);
    struct Context {
      GcCore* core;
    } context{this};
    GcVisitor visitor{&context, [](void* ctx, void* slot) {
                        auto* self = static_cast<Context*>(ctx);
                        std::lock_guard<std::mutex> lock(self->core->old_mutex_);
                        self->core->discover_locked(*static_cast<GcObject*>(slot));
                      },
                      cms_scan_index_, end};
    scan_object(cms_scan_object_, &visitor);
    cms_scan_index_ = end;
    if (cms_scan_index_ == count) cms_scan_object_ = nullptr;
  } else if (phase == CmsPhase::Sweep) {
    std::lock_guard<std::mutex> lock(old_mutex_);
    if (sweep_index_ < sweep_candidates_.size()) {
      GcObject candidate = sweep_candidates_[sweep_index_++];
      auto* block = old_.block(candidate);
      if (block && block->state == BlockState::Published &&
          block->identity <= cms_limit_ && block->mark_epoch != cms_epoch_) {
        old_.release(candidate);
      }
    } else {
      sweep_candidates_.clear();
      mark_queue_.clear();
      ++stats_.cms_count;
      cms_phase_.store(CmsPhase::Idle);
    }
  }
  return false;
}
void GcCore::log_event(const char* reason, std::uint64_t elapsed) const {
  if (!options_.log) return;
  std::lock_guard<std::mutex> lock(old_mutex_);
  std::clog << "gc reason=" << reason << " cms_epoch=" << cms_epoch_
            << " young=" << young_used() << " old=" << old_.used()
            << " committed_old=" << old_.committed()
            << " largest_free=" << old_.largest_free()
            << " copied=" << stats_.copied_objects
            << " promoted=" << stats_.promoted_bytes
            << " cards=" << stats_.cards_scanned
            << " marked=" << stats_.cms_marked
            << " allocated=" << allocated_bytes_.load(std::memory_order_relaxed)
            << " elapsed_ns=" << elapsed << '\n';
}

void GcCore::poll() {
  if (poisoned()) throw std::runtime_error("GC heap is fatal");
  Mutator* mutator = current_mutator();
  if (mutator == nullptr) return;
  mutator->poll();
  if ((++mutator->policy_polls_ & 15) != 0) return;
  bool start;
  {
    std::lock_guard<std::mutex> lock(old_mutex_);
    start = options_.cms_enabled && !cms_active() &&
            old_.used() >= options_.old_max_bytes * options_.cms_trigger;
  }
  if (start && !mutator->runtime_->closing()) mutator->request(GcOperation::InitialMark);
}
void GcCore::collect_garbage_slots(const std::vector<void*>& roots) {
  if (auto* mutator = current_mutator()) retire_tlab(*mutator);
  minor(roots, true);
}
void GcCore::collect_minor_slots(const std::vector<void*>& roots) {
  if (auto* mutator = current_mutator()) retire_tlab(*mutator);
  try {
    minor(roots, false);
  } catch (const GcOutOfMemory&) {
    if (poisoned()) throw;
    {
      std::lock_guard<std::mutex> lock(old_mutex_);
      ++stats_.pressure_recoveries;
    }
    minor(roots, true);
  }
}
void GcCore::collect_garbage_roots(const std::vector<void*>& roots) {
  collect_garbage_slots(roots);
}
void GcCore::collect_minor_roots(const std::vector<void*>& roots) {
  collect_minor_slots(roots);
}
void GcCore::cms_initial_mark_roots(const std::vector<void*>& roots) {
  cms_initial_mark_slots(roots);
}
void GcCore::cms_remark_roots(const std::vector<void*>& roots) {
  cms_remark_slots(roots);
}
std::vector<GcObject> GcCore::full_trace(const std::vector<void*>& roots) {
  std::vector<void*> all_roots = roots;
  append_scoped_roots(all_roots);
  std::unordered_set<GcObject> visited;
  std::vector<GcObject> work;
  std::vector<GcObject> live_young;
  std::function<void(GcObject)> add = [&](GcObject object) {
    if (object && generation_of(object) != GcGeneration::Metadata &&
        visited.insert(object).second) {
      work.push_back(object);
    }
  };
  for (void* root : all_roots) {
    if (root) add(*static_cast<GcObject*>(root));
  }
  struct Context {
    std::function<void(GcObject)>* add;
  } context{&add};
  auto visit = [](void* ctx, void* slot) {
    auto* c = static_cast<Context*>(ctx);
    (*c->add)(*static_cast<GcObject*>(slot));
  };
  for (std::size_t i = 0; i < work.size(); ++i) {
    GcObject object = work[i];
    if (generation_of(object) == GcGeneration::Young) live_young.push_back(object);
    GcVisitor visitor{&context, visit};
    scan_object(object, &visitor);
  }
  std::lock_guard<std::mutex> lock(old_mutex_);
  const auto candidates = old_.objects();
  cms_phase_.store(CmsPhase::Idle);
  mark_queue_.clear();
  sweep_candidates_.clear();
  cms_overflow_ = false;
  cms_scan_object_ = nullptr;
  cms_scan_index_ = 0;
  for (GcObject object : candidates) {
    if (!visited.count(object)) old_.release(object);
  }
  ++stats_.full_count;
  return live_young;
}
void GcCore::minor(const std::vector<void*>& roots, bool pressure) {
  if (poisoned()) throw std::runtime_error("GC heap is fatal");
  const auto started = Clock::now();
  std::vector<void*> all_roots = roots;
  append_scoped_roots(all_roots);
  all_roots.erase(std::remove(all_roots.begin(), all_roots.end(), nullptr),
                  all_roots.end());
  std::sort(all_roots.begin(), all_roots.end(), std::less<void*>{});
  all_roots.erase(std::unique(all_roots.begin(), all_roots.end()), all_roots.end());
  std::vector<GcObject> sources;
  if (pressure) {
    sources = full_trace(all_roots);
  } else {
    sources = eden_.objects();
    const auto& survivors = survivor_[from_survivor_]->objects();
    sources.insert(sources.end(), survivors.begin(), survivors.end());
  }
  auto& target_space = *survivor_[1 - from_survivor_];
  target_space.clear();
  struct Plan {
    GcObject source = nullptr;
    void* destination = nullptr;
    GcObject result = nullptr;
    bool old = false;
    std::string payload;
  };
  std::vector<Plan> plans;
  std::vector<GcTask> initial;
  std::vector<GcObject> remembered;
  std::size_t scanned = 0;
  constexpr std::size_t slice = 256;
  auto tasks_for = [](std::size_t count) { return (count + slice - 1) / slice; };
  std::size_t task_budget = all_roots.size() + 1;
  auto cleanup = [&] {
    std::lock_guard<std::mutex> lock(old_mutex_);
    for (auto& plan : plans) {
      if (plan.old && plan.destination) {
        old_.release(plan.destination);
      } else if (plan.result) {
        const auto& layout = layout_of(plan.result);
        if (layout.destroy) layout.destroy(layout.user, plan.result);
      }
    }
    target_space.clear();
  };
  try {
    plans.reserve(sources.size());
    {
      std::lock_guard<std::mutex> lock(old_mutex_);
      remembered = old_.remembered_objects(scanned);
    }
    if (!pressure) {
      for (GcObject source : sources) plan_index(source) = SIZE_MAX;
      std::vector<GcObject> live;
      live.reserve(sources.size());
      auto discover_young = [&](GcObject object) {
        if (object && generation_of(object) == GcGeneration::Young &&
            plan_index(object) == SIZE_MAX) {
          plan_index(object) = 0;
          live.push_back(object);
        }
      };
      std::function<void(GcObject)> discover_fn = discover_young;
      struct Context {
        std::function<void(GcObject)>* discover;
      } context{&discover_fn};
      auto visit = [](void* ctx, void* slot) {
        auto* c = static_cast<Context*>(ctx);
        (*c->discover)(*static_cast<GcObject*>(slot));
      };
      for (void* root : all_roots) {
        if (root) discover_young(*static_cast<GcObject*>(root));
      }
      for (GcObject object : remembered) {
        GcVisitor visitor{&context, visit};
        scan_object(object, &visitor);
      }
      for (std::size_t j = 0; j < live.size(); ++j) {
        GcVisitor visitor{&context, visit};
        scan_object(live[j], &visitor);
      }
      sources.swap(live);
    }
    for (GcObject object : remembered) {
      task_budget += tasks_for(layout_of(object).ref_count(layout_of(object).user, object));
    }
    for (GcObject source : sources) {
      plan_index(source) = plans.size();
      const auto mark = mark_word(source).load(std::memory_order_acquire);
      if (!is_normal_mark(mark)) {
        throw std::logic_error("live object has a non-normal mark before relocation");
      }
      Plan plan;
      plan.source = source;
      const auto& layout = layout_of(source);
      if (layout.payload) plan.payload = *layout.payload(layout.user, source);
      plan.old = static_cast<unsigned>(mark_age(mark)) + 1 >= options_.promotion_age;
      if (!plan.old) plan.destination = target_space.reserve(object_size_of(source));
      if (!plan.destination) {
        plan.old = true;
        std::lock_guard<std::mutex> lock(old_mutex_);
        plan.destination = old_.reserve(object_size_of(source));
      }
      if (!plan.destination) {
        throw GcOutOfMemory("GC promotion reservation failed before relocation");
      }
      plans.push_back(std::move(plan));
      task_budget += tasks_for(layout.ref_count(layout.user, source));
    }
    initial.reserve(task_budget);
    for (void* root : all_roots) initial.push_back({root});
    for (GcObject object : remembered) {
      const auto size = layout_of(object).ref_count(layout_of(object).user, object);
      for (std::size_t i = 0; i < size; i += slice) {
        initial.push_back({nullptr, object, i, std::min(size, i + slice)});
      }
    }
    workers_.reserve(task_budget);
  } catch (const GcOutOfMemory&) {
    cleanup();
    throw;
  } catch (const std::bad_alloc&) {
    cleanup();
    throw GcOutOfMemory("GC preparation allocation failed before relocation");
  }

  const auto reserve_ns = ns_since(started);
  const auto copying_started = Clock::now();
  std::atomic<std::uint64_t> copied{0};
  std::atomic<std::uint64_t> promoted{0};
  std::function<GcObject(GcObject)> evacuate = [&](GcObject source) -> GcObject {
    if (!source || generation_of(source) != GcGeneration::Young) return source;
    if (target_space.contains(source)) return source;
    auto& mark_ref = mark_word(source);
    std::uint64_t mark = mark_ref.load(std::memory_order_acquire);
    for (;;) {
      if (is_forwarded_mark(mark)) return forwardee(mark);
      if (is_copying_mark(mark)) {
        if (workers_.failed()) throw std::runtime_error("GC forwarding cancelled");
        std::this_thread::yield();
        mark = mark_ref.load(std::memory_order_acquire);
        continue;
      }
      if (!is_normal_mark(mark)) {
        throw std::logic_error("invalid mark word tag during relocation");
      }
      if (mark_ref.compare_exchange_weak(mark, kCopying, std::memory_order_acq_rel,
                                         std::memory_order_acquire)) {
        break;
      }
    }
    auto& plan = plans[plan_index(source)];
    if (plan.source != source) throw std::logic_error("GC source missing from relocation plan");
    if (copy_failure_.load() >= 0 && copy_failure_.fetch_sub(1) == 0) {
      throw std::runtime_error("Injected GC copy failure");
    }
    const auto& layout = layout_of(source);
    GcObject result = layout.clone_at
                          ? layout.clone_at(layout.user, plan.destination, source, &plan.payload)
                          : nullptr;
    if (!result) throw std::logic_error("GC clone callback missing");
    if (layout.after_clone) layout.after_clone(layout.user, result, source);
    mark_word(result).store(with_age(mark, static_cast<std::uint8_t>(
                                           std::min(255u, static_cast<unsigned>(mark_age(mark)) + 1))),
                           std::memory_order_relaxed);
    set_generation(result, plan.old ? GcGeneration::Old : GcGeneration::Young);
    object_size_ref(result) = object_size_of(source);
    plan.result = result;
    if (plan.old) {
      std::lock_guard<std::mutex> lock(old_mutex_);
      old_.initialize(result);
      record_edges_locked(result);
      old_.publish(result);
      promoted.fetch_add(object_size_of(result));
    }
    mark_ref.store(forwarded_mark(result), std::memory_order_release);
    copied.fetch_add(1);
    const auto count = layout.ref_count(layout.user, result);
    for (std::size_t i = 0; i < count; i += slice) {
      workers_.submit({nullptr, result, i, std::min(count, i + slice)});
    }
    return result;
  };
  struct EvacContext {
    std::function<GcObject(GcObject)>* evacuate;
  } evac_context{&evacuate};
  auto visit_evac = [](void* ctx, void* slot) {
    auto* c = static_cast<EvacContext*>(ctx);
    auto* value = static_cast<GcObject*>(slot);
    *value = (*c->evacuate)(*value);
  };
  try {
    workers_.run(initial, [&](const GcTask& task, std::size_t) {
      if (task.root) {
        auto* root = static_cast<GcObject*>(task.root);
        *root = evacuate(*root);
        return;
      }
      GcVisitor visitor{&evac_context, visit_evac, task.begin, task.end};
      scan_object(task.object, &visitor);
    });
  } catch (...) {
    poisoned_.store(true);
    for (auto& plan : plans) {
      if (!plan.old && plan.result) target_space.commit(plan.result);
    }
    throw;
  }
  const auto copy_ns = ns_since(copying_started);
  const auto commit_started = Clock::now();
  for (auto& plan : plans) {
    if (plan.result && !plan.old) target_space.commit(plan.result);
  }
  try {
    {
      std::lock_guard<std::mutex> lock(old_mutex_);
      for (auto& plan : plans) {
        if (!plan.result && plan.old) old_.release(plan.destination);
        else if (plan.result && plan.old) record_edges_locked(plan.result);
      }
      old_.clear_cards();
      for (GcObject object : remembered) record_edges_locked(object);
      for (auto& plan : plans) {
        if (plan.result && plan.old) record_edges_locked(plan.result);
      }
      ++stats_.minor_count;
      stats_.copied_objects += copied.load();
      stats_.promoted_bytes += promoted.load();
      stats_.cards_scanned += scanned;
      stats_.queue_peak = std::max<std::uint64_t>(stats_.queue_peak, workers_.peak());
      stats_.reserve_ns += reserve_ns;
      stats_.copy_ns += copy_ns;
      stats_.collection_ns += ns_since(started);
    }
    eden_.clear();
    survivor_[from_survivor_]->clear();
    from_survivor_ = 1 - from_survivor_;
    allocated_since_gc_.store(0);
    eden_epoch_.fetch_add(1);
    {
      std::lock_guard<std::mutex> lock(old_mutex_);
      stats_.commit_ns += ns_since(commit_started);
    }
    log_event(pressure ? "full" : "minor", ns_since(started));
  } catch (...) {
    poisoned_.store(true);
    throw;
  }
}

void GcCore::reset() {
  std::lock_guard<std::mutex> lock(mutators_mutex_);
  if (runtime_) throw std::logic_error("Cannot reset an attached heap");
  if (fallback_scoped_roots_ != nullptr) {
    throw std::logic_error("Cannot reset a heap with registered handles");
  }
  for (const auto& mutator : mutators_) {
    if (mutator->scoped_roots_ != nullptr) {
      throw std::logic_error("Cannot reset a heap with registered handles");
    }
  }
  if (poisoned()) throw std::runtime_error("Cannot reset a fatal GC heap");
  eden_.clear();
  survivor_[0]->clear();
  survivor_[1]->clear();
  old_.clear();
  from_survivor_ = 0;
  cms_phase_.store(CmsPhase::Idle);
  mark_queue_.clear();
  sweep_candidates_.clear();
  cms_epoch_ = 0;
  allocated_since_gc_.store(0);
  allocated_bytes_.store(0);
  eden_epoch_.fetch_add(1);
  mutators_.clear();
  stats_ = {};
}

}  // namespace mulang_vm
