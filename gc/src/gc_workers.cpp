#include "mulang_gc/gc_workers.hpp"
#include <algorithm>
#include <chrono>
#include <stdexcept>
namespace mulang_vm {
GcWorkers::GcWorkers(std::size_t count) {
  if (count == 0 || count > 64) throw std::invalid_argument("GC workers must be in [1, 64]");
  threads_.reserve(count);
  busy_ns_.resize(count);
  try { for (std::size_t i = 0; i < count; ++i) threads_.emplace_back(&GcWorkers::loop, this, i); }
  catch (...) {
    { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; changed_.notify_all(); }
    for (auto& thread : threads_) thread.join();
    throw;
  }
}
GcWorkers::~GcWorkers() {
  { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; changed_.notify_all(); }
  for (auto& thread : threads_) thread.join();
}
void GcWorkers::reserve(std::size_t tasks) { queue_.reserve(tasks); }
void GcWorkers::submit(GcTask task) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (failed_.load()) throw std::runtime_error("GC worker cancelled");
  if (queue_.size() == queue_.capacity()) throw std::logic_error("GC task reservation exhausted");
  queue_.push_back(task);
  ++inflight_;
  peak_ = std::max(peak_, queue_.size());
  changed_.notify_one();
}
void GcWorkers::run(const std::vector<GcTask>& initial, std::function<void(const GcTask&, std::size_t)> process) {
  std::unique_lock<std::mutex> lock(mutex_);
  process_ = std::move(process);
  queue_.assign(initial.begin(), initial.end());
  inflight_ = queue_.size(); peak_ = queue_.size(); active_ = 0;
  std::fill(busy_ns_.begin(), busy_ns_.end(), 0);
  failure_ = nullptr; failed_.store(false); running_ = true;
  changed_.notify_all();
  changed_.wait(lock, [&] { return (inflight_ == 0 || failed_.load()) && active_ == 0; });
  running_ = false;
  queue_.clear();
  process_ = {};
  if (failure_) std::rethrow_exception(failure_);
}
void GcWorkers::loop(std::size_t index) {
  std::unique_lock<std::mutex> lock(mutex_);
  for (;;) {
    changed_.wait(lock, [&] { return stopping_ || (running_ && !failed_.load() && !queue_.empty()); });
    if (stopping_) return;
    const auto task = queue_.back(); queue_.pop_back(); ++active_;
    lock.unlock();
    const auto started = std::chrono::steady_clock::now();
    std::exception_ptr error;
    try { process_(task, index); } catch (...) { error = std::current_exception(); }
    lock.lock();
    busy_ns_[index] += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count();
    --active_;
    if (error && !failure_) { failure_ = error; failed_.store(true); }
    if (!failed_.load()) --inflight_;
    changed_.notify_all();
  }
}
}  // namespace mulang_vm
