#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace mulang_vm {

struct GcTask {
  void* root = nullptr;
  void* object = nullptr;
  std::size_t begin = 0;
  std::size_t end = 0;
};

// Bounded, lock based overflow queue. The in-flight count includes executing
// parents, so an empty queue alone can never terminate a collection.
class GcWorkers {
 public:
  explicit GcWorkers(std::size_t count);
  ~GcWorkers();
  void reserve(std::size_t tasks);
  void run(const std::vector<GcTask>& initial,
           std::function<void(const GcTask&, std::size_t)> process);
  void submit(GcTask task);
  bool failed() const { return failed_.load(); }
  std::size_t count() const { return threads_.size(); }
  std::size_t peak() const { return peak_; }
  const std::vector<std::uint64_t>& busy_ns() const { return busy_ns_; }
 private:
  void loop(std::size_t index);
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  std::vector<std::thread> threads_;
  std::vector<GcTask> queue_;
  std::vector<std::uint64_t> busy_ns_;
  std::function<void(const GcTask&, std::size_t)> process_;
  std::atomic<bool> failed_{false};
  std::exception_ptr failure_;
  std::size_t inflight_ = 0;
  std::size_t active_ = 0;
  std::size_t peak_ = 0;
  bool running_ = false;
  bool stopping_ = false;
};

}  // namespace mulang_vm
