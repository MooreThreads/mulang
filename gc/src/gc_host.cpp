#include "mulang_gc/gc_runtime.hpp"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>

namespace mulang_vm {
namespace {
// The mutator registered by the calling thread, if any.
thread_local Mutator* t_current_mutator = nullptr;
}  // namespace

GcOptions GcOptions::from_environment() {
  GcOptions options;
  auto number = [](const char* name, std::size_t& target) {
    if (const char* value = std::getenv(name)) {
      if (*value == '-' || *value == '\0') {
        throw std::invalid_argument(std::string("Invalid ") + name);
      }
      char* end = nullptr;
      errno = 0;
      const auto parsed = std::strtoull(value, &end, 10);
      if (errno || *end || parsed > SIZE_MAX || parsed == 0) {
        throw std::invalid_argument(std::string("Invalid ") + name);
      }
      target = static_cast<std::size_t>(parsed);
    }
  };
  number("MULANG_GC_EDEN_BYTES", options.eden_bytes);
  number("MULANG_GC_SURVIVOR_BYTES", options.survivor_bytes);
  number("MULANG_GC_OLD_MAX_BYTES", options.old_max_bytes);
  number("MULANG_GC_LARGE_BYTES", options.large_object_bytes);
  number("MULANG_GC_TLAB_BYTES", options.tlab_bytes);
  number("MULANG_GC_WORKERS", options.workers);
  std::size_t age = options.promotion_age;
  number("MULANG_GC_PROMOTION_AGE", age);
  if (age > 255) throw std::invalid_argument("Invalid MULANG_GC_PROMOTION_AGE");
  options.promotion_age = static_cast<std::uint8_t>(age);
  if (const char* value = std::getenv("MULANG_GC_CMS_TRIGGER")) {
    char* end = nullptr;
    options.cms_trigger = std::strtod(value, &end);
    if (!*value || *end) throw std::invalid_argument("Invalid MULANG_GC_CMS_TRIGGER");
  }
  options.log = std::getenv("MULANG_GC_LOG") != nullptr;
  options.stress_allocations = std::getenv("MULANG_GC_STRESS") != nullptr;
  options.cms_enabled = std::getenv("MULANG_GC_NO_CMS") == nullptr;
  return options;
}

GcHost::GcHost(const GcOptions& options) : options_(options) {}
GcHost::~GcHost() {
  try {
    shutdown();
  } catch (...) {
  }
}
void GcHost::shutdown() {
  std::shared_ptr<GcRuntime> runtime;
  {
    std::lock_guard<std::mutex> lock(mutators_mutex_);
    runtime = runtime_;
  }
  if (runtime) {
    runtime->close();
    std::lock_guard<std::mutex> lock(mutators_mutex_);
    runtime_.reset();
    mutators_.clear();
    runtime_users_ = 0;
    runtime_closing_ = false;
    runtime_changed_.notify_all();
  }
}
GcScopedRoots::GcScopedRoots(GcHost& host, void** slots, std::size_t count)
    : host_(host), mutator_(host.current_mutator()), slots_(slots), count_(count), previous_(nullptr) {
  if (mutator_ != nullptr) {
    previous_ = mutator_->scoped_roots_;
    mutator_->scoped_roots_ = this;
  } else {
    std::lock_guard<std::mutex> lock(host_.fallback_roots_mutex_);
    previous_ = host_.fallback_scoped_roots_;
    host_.fallback_scoped_roots_ = this;
  }
}
GcScopedRoots::~GcScopedRoots() {
  if (mutator_ != nullptr) {
    assert(mutator_->scoped_roots_ == this);
    mutator_->scoped_roots_ = previous_;
  } else {
    std::lock_guard<std::mutex> lock(host_.fallback_roots_mutex_);
    assert(host_.fallback_scoped_roots_ == this);
    host_.fallback_scoped_roots_ = previous_;
  }
}
Mutator* GcHost::current_mutator() const {
  Mutator* mutator = t_current_mutator;
  return mutator != nullptr && &mutator->host_ == this ? mutator : nullptr;
}
void GcHost::append_scoped_roots(std::vector<void*>& roots) {
  // Registration may grow the owner table while a collection is executing.
  // No caller holds this mutex while waiting for a runtime safepoint.
  std::lock_guard<std::mutex> mutators_lock(mutators_mutex_);
  for (const auto& owned : mutators_) {
    Mutator& mutator = *owned;
    if (!mutator.active_.load(std::memory_order_acquire)) continue;
    for (auto* scope = mutator.scoped_roots_; scope; scope = scope->previous_) {
      for (std::size_t i = 0; i < scope->count_; ++i) roots.push_back(static_cast<void*>(scope->slots_ + i));
    }
  }
  std::lock_guard<std::mutex> lock(fallback_roots_mutex_);
  for (auto* scope = fallback_scoped_roots_; scope; scope = scope->previous_) {
    for (std::size_t i = 0; i < scope->count_; ++i) roots.push_back(static_cast<void*>(scope->slots_ + i));
  }
}
void GcHost::attach_root_provider(Roots roots) {
  if (poisoned()) throw std::runtime_error("GC heap is fatal and cannot execute again");
  if (current_mutator() != nullptr) throw std::logic_error("Thread already has an attached mutator");
  auto owned = std::make_unique<Mutator>(*this, std::move(roots));
  Mutator* mutator = owned.get();
  std::shared_ptr<GcRuntime> runtime;
  {
    std::unique_lock<std::mutex> lock(mutators_mutex_);
    runtime_changed_.wait(lock, [&] { return !runtime_closing_; });
    mutators_.push_back(std::move(owned));
    if (!runtime_) {
      // Publish a fresh runtime only after its first root provider is present.
      // It has no requests yet, so this first attach cannot wait for a GC.
      try {
        runtime = std::make_shared<GcRuntime>(*this);
        runtime->attach(mutator);
      } catch (...) {
        mutators_.pop_back();
        throw;
      }
      runtime_ = runtime;
      ++runtime_users_;
      t_current_mutator = mutator;
      return;
    }
    runtime = runtime_;
    ++runtime_users_;
  }
  try {
    runtime->attach(mutator);
  } catch (...) {
    const auto failure = std::current_exception();
    {
      std::lock_guard<std::mutex> lock(mutators_mutex_);
      mutators_.erase(std::find_if(mutators_.begin(), mutators_.end(),
                                   [&](const auto& item) { return item.get() == mutator; }));
    }
    try {
      release_runtime(runtime);
    } catch (...) {
    }
    std::rethrow_exception(failure);
  }
  t_current_mutator = mutator;
}
std::shared_ptr<GcRuntime> GcHost::runtime_snapshot() const {
  std::lock_guard<std::mutex> lock(mutators_mutex_);
  return runtime_;
}
void GcHost::release_runtime(const std::shared_ptr<GcRuntime>& runtime) {
  {
    std::lock_guard<std::mutex> lock(mutators_mutex_);
    assert(runtime_ == runtime && runtime_users_ > 0);
    if (--runtime_users_ != 0) return;
    runtime_closing_ = true;
  }
  // Last-detach shutdown may wait for CMS or a pending GC. Keep the runtime
  // alive, but let requests and root scanning acquire the owner-table mutex.
  std::exception_ptr failure;
  try {
    runtime->close();
  } catch (...) {
    failure = std::current_exception();
  }
  {
    std::lock_guard<std::mutex> lock(mutators_mutex_);
    runtime_.reset();
    runtime_closing_ = false;
    runtime_changed_.notify_all();
  }
  if (failure) std::rethrow_exception(failure);
}
void GcHost::detach_mutator() {
  Mutator* mutator = current_mutator();
  if (mutator == nullptr) return;
  const auto runtime = runtime_snapshot();
  std::exception_ptr failure;
  try {
    runtime->detach(mutator);
  } catch (...) {
    failure = std::current_exception();
  }
  t_current_mutator = nullptr;
  try {
    release_runtime(runtime);
  } catch (...) {
    if (!failure) failure = std::current_exception();
  }
  if (failure) std::rethrow_exception(failure);
}
std::uint64_t GcHost::request_gc(GcOperation operation) {
  const auto runtime = runtime_snapshot();
  if (runtime == nullptr) throw std::logic_error("GC requests require a registered mutator");
  return runtime->request(operation);
}
void GcHost::wait_gc(std::uint64_t epoch) {
  Mutator* mutator = current_mutator();
  if (mutator != nullptr) mutator->wait(epoch);
}
void GcHost::enter_native() {
  Mutator* mutator = current_mutator();
  if (mutator != nullptr) mutator->enter_native();
}
void GcHost::leave_native() {
  Mutator* mutator = current_mutator();
  if (mutator != nullptr) mutator->leave_native();
}
MutatorState GcHost::mutator_state() const {
  Mutator* mutator = current_mutator();
  if (mutator != nullptr) return mutator->state();
  std::shared_ptr<GcRuntime> runtime;
  Mutator* only = nullptr;
  std::size_t active = 0;
  {
    std::lock_guard<std::mutex> lock(mutators_mutex_);
    runtime = runtime_;
    for (const auto& item : mutators_) {
      if (!item->active_.load(std::memory_order_acquire)) continue;
      only = item.get();
      ++active;
    }
  }
  if (runtime != nullptr && active == 1) return runtime->state(*only);
  return MutatorState::Detached;
}
GcStats GcHost::stats() const {
  std::lock_guard<std::mutex> lock(old_mutex_);
  return stats_;
}

}  // namespace mulang_vm
