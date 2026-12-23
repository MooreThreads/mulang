#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace mulang_vm {

class GcHost;
class Heap;
class Mutator;
class GcRuntime;
class GcScopedRoots;
class AdContext;

enum class GcOperation { Minor, Full, InitialMark, Remark };
enum class MutatorState { Detached, Running, SafepointParked, NativeUnsafe };

struct GcOptions {
  std::size_t eden_bytes = 4 * 1024 * 1024;
  std::size_t survivor_bytes = 2 * 1024 * 1024;
  std::size_t old_page_bytes = 64 * 1024;
  std::size_t old_max_bytes = 256 * 1024 * 1024;
  std::size_t large_object_bytes = 256 * 1024;
  std::size_t workers = 1;
  std::size_t tlab_bytes = 64 * 1024;
  std::uint8_t promotion_age = 2;
  double cms_trigger = 0.65;
  bool cms_enabled = true;
  bool log = false;
  bool stress_allocations = false;
  static GcOptions from_environment();
};

struct GcStats {
  std::uint64_t minor_count = 0;
  std::uint64_t full_count = 0;
  std::uint64_t cms_count = 0;
  std::uint64_t copied_objects = 0;
  std::uint64_t promoted_bytes = 0;
  std::uint64_t cards_scanned = 0;
  std::uint64_t cms_marked = 0;
  std::uint64_t pressure_recoveries = 0;
  std::uint64_t queue_peak = 0;
  std::uint64_t collection_ns = 0;
  std::uint64_t allocated_bytes = 0;
  std::uint64_t safepoints = 0;
  std::uint64_t mutator_wait_ns = 0;
  std::uint64_t cms_wait_ns = 0;
  std::uint64_t roots_ns = 0;
  std::uint64_t reserve_ns = 0;
  std::uint64_t copy_ns = 0;
  std::uint64_t commit_ns = 0;
  std::uint64_t remark_ns = 0;
};

class GcOutOfMemory : public std::runtime_error {
 public:
  explicit GcOutOfMemory(const std::string& message) : std::runtime_error(message) {}
};

// A thread-local bump buffer inside eden. Objects are published into the
// space when the buffer is retired, which happens before a mutator
// acknowledges a safepoint.
struct Tlab {
  std::byte* top = nullptr;
  std::byte* limit = nullptr;
  std::uint64_t epoch = 0;
  std::vector<void*> objects;

  bool active() const { return top != nullptr && top < limit; }
  std::size_t available() const {
    return active() ? static_cast<std::size_t>(limit - top) : 0;
  }
  void reset() { top = nullptr; limit = nullptr; epoch = 0; objects.clear(); }
};

// One registered interpreter/AOT thread. Every mutator owns its stack roots,
// scoped handles and TLAB; the runtime coordinates all of them at a safepoint.
class Mutator {
 public:
  using Roots = std::function<std::vector<void*>()>;

  Mutator(GcHost& host, Roots roots);
  ~Mutator();
  Mutator(const Mutator&) = delete;
  Mutator& operator=(const Mutator&) = delete;
  Mutator(Mutator&&) = delete;
  Mutator& operator=(Mutator&&) = delete;

  std::uint64_t request(GcOperation operation);
  void poll();
  void wait(std::uint64_t epoch);
  void enter_native();
  void leave_native();
  MutatorState state() const;

 private:
  friend class GcHost;
  friend class GcRuntime;
  friend class GcScopedRoots;
  friend class GcCore;
  friend class Heap;

  GcHost& host_;
  GcRuntime* runtime_ = nullptr;
  Roots roots_;
  GcScopedRoots* scoped_roots_ = nullptr;
  AdContext* autodiff_ = nullptr;
  Tlab tlab_;
  std::uint64_t ack_epoch_ = 0;
  std::uint64_t delay_ns_ = 0;
  std::uint64_t policy_polls_ = 0;
  std::atomic<bool> active_{false};
  MutatorState state_ = MutatorState::Detached;
  unsigned native_depth_ = 0;
};

// The VM/runtime side of the GC contract.  Heap implements the collector
// entry points; the GC library owns thread registration and the pause epoch.
class GcHost {
 public:
  using Roots = Mutator::Roots;

  explicit GcHost(const GcOptions& options);
  virtual ~GcHost();
  GcHost(const GcHost&) = delete;
  GcHost& operator=(const GcHost&) = delete;

  void attach_root_provider(Roots roots);
  void detach_mutator();
  Mutator* current_mutator() const;
  void append_scoped_roots(std::vector<void*>& roots);
  void shutdown();

  std::uint64_t request_gc(GcOperation operation = GcOperation::Minor);
  void wait_gc(std::uint64_t epoch);
  void enter_native();
  void leave_native();
  MutatorState mutator_state() const;

  const GcOptions& options() const { return options_; }
  GcStats stats() const;
  bool poisoned() const { return poisoned_.load(); }

 protected:
  friend class GcRuntime;
  friend class Mutator;
  friend class GcScopedRoots;

  virtual void retire_tlab(Mutator& mutator) = 0;
  virtual void collect_garbage_roots(const std::vector<void*>& roots) = 0;
  virtual void collect_minor_roots(const std::vector<void*>& roots) = 0;
  virtual void cms_initial_mark_roots(const std::vector<void*>& roots) = 0;
  virtual void cms_remark_roots(const std::vector<void*>& roots) = 0;
  virtual bool cms_active() const = 0;
  virtual bool cms_has_work() const = 0;
  virtual bool cms_step() = 0;

  std::shared_ptr<GcRuntime> runtime_snapshot() const;
  void release_runtime(const std::shared_ptr<GcRuntime>& runtime);

  mutable std::mutex mutators_mutex_;
  std::condition_variable runtime_changed_;
  std::vector<std::unique_ptr<Mutator>> mutators_;
  // Counts both registered mutators and registrations waiting for a safepoint.
  std::size_t runtime_users_ = 0;
  bool runtime_closing_ = false;
  GcScopedRoots* fallback_scoped_roots_ = nullptr;
  std::mutex fallback_roots_mutex_;
  GcOptions options_;
  mutable std::mutex old_mutex_;
  GcStats stats_;
  std::atomic<bool> poisoned_{false};
  std::shared_ptr<GcRuntime> runtime_;
};

// Scoped root slots use void* addresses so the GC library does not depend on
// the VM object type.  The VM supplies a thin typed wrapper.
class GcScopedRoots {
 public:
  GcScopedRoots(GcHost& host, void** slots, std::size_t count);
  ~GcScopedRoots();
  GcScopedRoots(const GcScopedRoots&) = delete;
  GcScopedRoots& operator=(const GcScopedRoots&) = delete;
 private:
  friend class GcHost;
  friend class Mutator;
  GcHost& host_;
  Mutator* mutator_;
  void** slots_;
  std::size_t count_;
  GcScopedRoots* previous_;
};

// One coordinator and one CMS thread per host.  Only the coordinator calls
// root providers, after every registered mutator has acknowledged the epoch.
class GcRuntime {
 public:
  explicit GcRuntime(GcHost& host);
  ~GcRuntime();
  GcRuntime(const GcRuntime&) = delete;
  GcRuntime& operator=(const GcRuntime&) = delete;

  void attach(Mutator* mutator);
  void detach(Mutator* mutator);
  bool empty() const;
  std::uint64_t request(GcOperation operation);
  void wait(Mutator& mutator, std::uint64_t epoch);
  void close();
  bool closing() const;

 private:
  friend class Mutator;
  friend class GcHost;
  void park(Mutator& mutator);
  void enter_native(Mutator& mutator);
  void leave_native(Mutator& mutator);
  MutatorState state(const Mutator& mutator) const;
  bool all_acknowledged(std::uint64_t epoch) const;

  void coordinate();
  void cms_loop();

  GcHost& host_;
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  std::vector<Mutator*> mutators_;
  std::atomic<std::uint64_t> requested_{0};
  std::atomic<std::uint64_t> completed_fast_{0};
  std::atomic<bool> failed_fast_{false};
  std::uint64_t completed_ = 0;
  // Requests are coalesced by kind; an operation requested during a pause
  // belongs to the next epoch. No dynamically allocated request queue.
  unsigned pending_ = 0;
  std::chrono::steady_clock::time_point requested_at_;
  std::chrono::steady_clock::time_point cms_ack_at_;
  bool executing_ = false;
  bool closing_ = false;
  bool stopping_ = false;
  bool cms_pause_ = false;
  bool cms_parked_ = true;
  std::exception_ptr failure_;
  std::thread coordinator_;
  std::thread cms_;
};

}  // namespace mulang_vm
