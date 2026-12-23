#include "mulang_gc/gc_runtime.hpp"
#include <algorithm>
#include <iostream>

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace mulang_vm {
namespace {
using Clock = std::chrono::steady_clock;
unsigned bit(GcOperation operation) { return 1u << static_cast<unsigned>(operation); }
std::uint64_t elapsed_ns(Clock::time_point start) {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}
}  // namespace

Mutator::Mutator(GcHost& host, Roots roots) : host_(host), roots_(std::move(roots)) {}
Mutator::~Mutator() = default;

std::uint64_t Mutator::request(GcOperation operation) {
  if (runtime_ == nullptr) throw std::logic_error("GC requests require a registered mutator");
  return runtime_->request(operation);
}

void Mutator::poll() {
  if (runtime_ != nullptr) runtime_->park(*this);
}

void Mutator::wait(std::uint64_t epoch) {
  if (runtime_ == nullptr) throw std::logic_error("GC waits require a registered mutator");
  runtime_->wait(*this, epoch);
}

void Mutator::enter_native() {
  if (runtime_ != nullptr) runtime_->enter_native(*this);
}

void Mutator::leave_native() {
  if (runtime_ != nullptr) runtime_->leave_native(*this);
}

MutatorState Mutator::state() const {
  return runtime_ != nullptr ? runtime_->state(*this) : MutatorState::Detached;
}

GcRuntime::GcRuntime(GcHost& host) : host_(host) {
  coordinator_ = std::thread(&GcRuntime::coordinate, this);
  try {
    cms_ = std::thread(&GcRuntime::cms_loop, this);
  } catch (...) {
    { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; changed_.notify_all(); }
    coordinator_.join();
    throw;
  }
}

GcRuntime::~GcRuntime() {
  // close() must be called by the last mutator while its root containers
  // still exist.
  { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; changed_.notify_all(); }
  if (coordinator_.joinable()) coordinator_.join();
  if (cms_.joinable()) cms_.join();
}

void GcRuntime::attach(Mutator* mutator) {
  if (mutator == nullptr) throw std::invalid_argument("Cannot attach a null mutator");
  std::unique_lock<std::mutex> lock(mutex_);
  while (!failure_ && !stopping_ && (executing_ || requested_.load() > completed_)) {
    changed_.wait(lock, [&] {
      return failure_ || stopping_ || (!executing_ && requested_.load() == completed_);
    });
  }
  if (failure_) std::rethrow_exception(failure_);
  if (stopping_) throw std::logic_error("GC runtime is closing");
  mutator->runtime_ = this;
  mutator->ack_epoch_ = completed_;
  mutator->delay_ns_ = 0;
  mutator->policy_polls_ = 0;
  mutator->native_depth_ = 0;
  mutator->state_ = MutatorState::Running;
  mutator->tlab_.reset();
  mutator->active_.store(true, std::memory_order_release);
  try {
    mutators_.push_back(mutator);
  } catch (...) {
    mutator->runtime_ = nullptr;
    mutator->active_.store(false, std::memory_order_release);
    mutator->state_ = MutatorState::Detached;
    throw;
  }
  changed_.notify_all();
}

void GcRuntime::detach(Mutator* mutator) {
  if (mutator == nullptr) return;
  std::unique_lock<std::mutex> lock(mutex_);
  if (std::find(mutators_.begin(), mutators_.end(), mutator) == mutators_.end()) {
    mutator->runtime_ = nullptr;
    mutator->active_.store(false, std::memory_order_release);
    mutator->state_ = MutatorState::Detached;
    return;
  }
  for (;;) {
    if (failure_) break;
    if (stopping_) break;
    if (requested_.load() > mutator->ack_epoch_) {
      const auto epoch = requested_.load();
      mutator->state_ = MutatorState::SafepointParked;
      host_.retire_tlab(*mutator);
      mutator->delay_ns_ = requested_at_ > Clock::time_point{}
                               ? elapsed_ns(requested_at_)
                               : 0;
      mutator->ack_epoch_ = epoch;
      changed_.notify_all();
      changed_.wait(lock, [&] {
        return completed_ >= epoch || failure_ || stopping_;
      });
      continue;
    }
    if (executing_) {
      changed_.wait(lock, [&] { return !executing_ || failure_ || stopping_; });
      continue;
    }
    // Retire even when no cycle is pending: unmerged TLAB objects are invisible
    // to the collector and can still be referenced by surviving old objects.
    host_.retire_tlab(*mutator);
    break;
  }
  mutator->active_.store(false, std::memory_order_release);
  mutator->state_ = MutatorState::Detached;
  mutator->runtime_ = nullptr;
  // Waiting releases mutex_: another detach can erase an earlier entry, and
  // a new registration can reallocate the vector. Do not retain an iterator.
  mutators_.erase(std::find(mutators_.begin(), mutators_.end(), mutator));
  changed_.notify_all();
  if (failure_) std::rethrow_exception(failure_);
}

bool GcRuntime::empty() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return mutators_.empty();
}

std::uint64_t GcRuntime::request(GcOperation operation) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (failure_) std::rethrow_exception(failure_);
  if (stopping_ || (closing_ && operation == GcOperation::InitialMark)) return completed_;
  pending_ |= bit(operation);
  if (!executing_ && requested_.load() == completed_) {
    requested_at_ = Clock::now();
    requested_.store(completed_ + 1);
  }
  changed_.notify_all();
  return requested_.load() + (executing_ ? 1 : 0);
}

void GcRuntime::park(Mutator& mutator) {
  if (requested_.load(std::memory_order_acquire) == completed_fast_.load(std::memory_order_acquire)
      && !failed_fast_.load(std::memory_order_acquire)) {
    return;
  }
  std::unique_lock<std::mutex> lock(mutex_);
  while (requested_.load() > mutator.ack_epoch_ && !failure_ && !stopping_) {
    const auto epoch = requested_.load();
    mutator.state_ = MutatorState::SafepointParked;
    // Objects in a TLAB are invisible to the collector until they are merged
    // into eden, so retire before acknowledging the pause.
    host_.retire_tlab(mutator);
    mutator.delay_ns_ = requested_at_ > Clock::time_point{} ? elapsed_ns(requested_at_) : 0;
    mutator.ack_epoch_ = epoch;
    changed_.notify_all();
    changed_.wait(lock, [&] {
      return completed_ >= epoch || failure_ || stopping_;
    });
    if (stopping_) break;
  }
  mutator.state_ = mutator.native_depth_ ? MutatorState::NativeUnsafe : MutatorState::Running;
  if (failure_) std::rethrow_exception(failure_);
}

void GcRuntime::wait(Mutator& mutator, std::uint64_t epoch) {
  for (;;) {
    park(mutator);
    std::unique_lock<std::mutex> lock(mutex_);
    if (failure_) std::rethrow_exception(failure_);
    if (completed_ >= epoch) return;
    changed_.wait(lock, [&] {
      return requested_.load() > completed_ || failure_ || completed_ >= epoch;
    });
  }
}

void GcRuntime::enter_native(Mutator& mutator) {
  std::lock_guard<std::mutex> lock(mutex_);
  ++mutator.native_depth_;
  mutator.state_ = MutatorState::NativeUnsafe;
}

void GcRuntime::leave_native(Mutator& mutator) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mutator.native_depth_ > 0) --mutator.native_depth_;
    if (mutator.native_depth_ == 0) mutator.state_ = MutatorState::Running;
  }
  park(mutator);
}

MutatorState GcRuntime::state(const Mutator& mutator) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return mutator.state_;
}

bool GcRuntime::closing() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return closing_;
}

void GcRuntime::close() {
  std::exception_ptr failure;
  {
    std::unique_lock<std::mutex> lock(mutex_);
    closing_ = true;
    changed_.notify_all();
    while (!failure_ && (pending_ != 0 || executing_ || host_.cms_active())) {
      changed_.wait(lock, [&] {
        return failure_ || (!executing_ && pending_ == 0 && !host_.cms_active());
      });
    }
    stopping_ = true;
    failure = failure_;
    changed_.notify_all();
  }
  // A replacement runtime must not start using the Heap until both old
  // threads have stopped, even if an observer still retains a shared owner.
  if (coordinator_.joinable()) coordinator_.join();
  if (cms_.joinable()) cms_.join();
  if (failure) std::rethrow_exception(failure);
}

bool GcRuntime::all_acknowledged(std::uint64_t epoch) const {
  for (auto* mutator : mutators_) {
    if (mutator->ack_epoch_ < epoch) return false;
  }
  return true;
}

void GcRuntime::coordinate() {
  std::unique_lock<std::mutex> lock(mutex_);
  while (!stopping_) {
    changed_.wait(lock, [&] { return stopping_ || pending_ != 0; });
    if (stopping_) break;
    const auto epoch = requested_.load();
    const auto pause_started = Clock::now();
    cms_pause_ = true;
    changed_.notify_all();
    changed_.wait(lock, [&] {
      return stopping_ || (cms_parked_ && all_acknowledged(epoch));
    });
    if (stopping_) break;
    const auto cms_delay = cms_ack_at_ > pause_started ? elapsed_ns(cms_ack_at_) : 0;
    std::uint64_t mutator_delay = 0;
    for (auto* mutator : mutators_) {
      mutator_delay = std::max(mutator_delay, mutator->delay_ns_);
      mutator->delay_ns_ = 0;
    }
    const unsigned operations = pending_;
    pending_ = 0;
    executing_ = true;
    std::vector<void*> roots;
    try {
      for (auto* mutator : mutators_) {
        auto chunk = mutator->roots_();
        roots.insert(roots.end(), chunk.begin(), chunk.end());
      }
    } catch (...) {
      host_.poisoned_.store(true);
      failure_ = std::current_exception();
      failed_fast_.store(true);
      stopping_ = true;
      changed_.notify_all();
      break;
    }
    lock.unlock();
    try {
      const auto root_start = Clock::now();
      {
        std::lock_guard<std::mutex> stats_lock(host_.old_mutex_);
        ++host_.stats_.safepoints;
        host_.stats_.mutator_wait_ns += mutator_delay;
        host_.stats_.cms_wait_ns += cms_delay;
        host_.stats_.roots_ns += elapsed_ns(root_start);
        if (host_.options_.log) {
          std::clog << "gc safepoint_epoch=" << epoch << " mutators=" << mutators_.size()
                    << " mutator_wait_ns=" << mutator_delay << " cms_wait_ns=" << cms_delay << '\n';
        }
      }
      if (operations & bit(GcOperation::Full)) host_.collect_garbage_roots(roots);
      else if (operations & bit(GcOperation::Minor)) host_.collect_minor_roots(roots);
      if (operations & bit(GcOperation::InitialMark)) host_.cms_initial_mark_roots(roots);
      if (operations & bit(GcOperation::Remark)) host_.cms_remark_roots(roots);
    } catch (const GcOutOfMemory&) {
      // A reservation failure leaves a valid heap. Deliver the operation error
      // to its requesting mutator and close this execution, retaining a valid heap.
      lock.lock();
      failure_ = std::current_exception();
      failed_fast_.store(true);
      stopping_ = true;
      changed_.notify_all();
      break;
    } catch (...) {
      host_.poisoned_.store(true);
      lock.lock();
      failure_ = std::current_exception();
      failed_fast_.store(true);
      stopping_ = true;
      changed_.notify_all();
      break;
    }
    lock.lock();
    completed_ = epoch;
    completed_fast_.store(epoch);
    executing_ = false;
    if (pending_) {
      requested_at_ = Clock::now();
      requested_.store(epoch + 1);
    }
    cms_pause_ = false;
    changed_.notify_all();
  }
}

void GcRuntime::cms_loop() {
  std::unique_lock<std::mutex> lock(mutex_);
  while (!stopping_) {
    if (cms_pause_ || !host_.cms_has_work()) {
      cms_parked_ = true;
      cms_ack_at_ = Clock::now();
      changed_.notify_all();
      changed_.wait(lock, [&] { return stopping_ || (!cms_pause_ && host_.cms_has_work()); });
      continue;
    }
    cms_parked_ = false;
    lock.unlock();
    bool remark = false;
    try {
      remark = host_.cms_step();
    } catch (...) {
      host_.poisoned_.store(true);
      lock.lock();
      failure_ = std::current_exception();
      failed_fast_.store(true);
      stopping_ = true;
      changed_.notify_all();
      break;
    }
    lock.lock();
    if (remark) {
      pending_ |= bit(GcOperation::Remark);
      if (!executing_ && requested_.load() == completed_) {
        requested_at_ = Clock::now();
        requested_.store(completed_ + 1);
      }
      cms_parked_ = true;
    }
    changed_.notify_all();
  }
  cms_parked_ = true;
  changed_.notify_all();
}
}  // namespace mulang_vm
