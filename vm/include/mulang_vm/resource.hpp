#pragma once

#include "mulang_vm/object.hpp"
#include <functional>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

namespace mulang_vm {
struct TensorBuffer;
struct ResourceBudget {
  std::atomic<std::size_t> bytes{0}, handles{0};
  std::size_t max_bytes = 512 * 1024 * 1024, max_handles = 16384;
};
struct NativeLease {
  std::atomic<bool> released{false};
  std::function<void()> release;
  explicit NativeLease(std::function<void()> release) : release(std::move(release)) {}
  ~NativeLease() { close(); }
  void close() { if (!released.exchange(true)) { try { release(); } catch (...) {} } }
};
enum class ResourceKind { Graph, Tensor, Resident, Region };
struct ResourceState {
  const std::uint64_t runtime;
  const ResourceKind kind;
  const std::size_t bytes;
  const std::shared_ptr<ResourceBudget> budget;
  std::atomic<std::uint64_t> owner, generation{0};
  std::atomic<bool> shared{false}, closed{false}, charged{true};
  std::vector<std::weak_ptr<NativeLease>> native_ids;
  std::mutex native_mutex;
  std::unordered_map<std::uint64_t, std::shared_ptr<void>> native_pins;
  std::weak_ptr<TensorBuffer> tensor_buffer;
  std::function<void()> finalizer;
  ResourceState(std::uint64_t runtime, std::uint64_t owner, ResourceKind kind,
                std::size_t bytes, std::shared_ptr<ResourceBudget> budget);
  ~ResourceState();
  void close();
};
struct Capability {
  std::shared_ptr<ResourceState> state;
  const std::shared_ptr<ResourceBudget> budget;
  const std::uint64_t generation;
  const bool moving;
  std::shared_ptr<Capability> source;
  std::atomic<bool> closed{false}, moved{false};
  std::atomic<bool> charged{false};
  Capability(std::shared_ptr<ResourceState> state, std::uint64_t generation, bool moving = false);
  ~Capability();
  void close();
};
struct TaskAccess { std::uint64_t runtime = 0, task = 0; };
class TaskAccessScope {
 public:
  TaskAccessScope(std::uint64_t runtime, std::uint64_t task);
  ~TaskAccessScope();
 private:
  TaskAccess previous_;
};
TaskAccess task_access();
std::shared_ptr<ResourceState> resource_state(ObjPtr value);
// Cheap negative test used on the interpreter's hot read/write paths.
inline bool may_have_resource(ObjPtr value) {
  if (!value) return false;
  if (value->kind == ObjectKind::Tensor || value->kind == ObjectKind::TensorStorage) {
    return true;
  }
  return value->has_access.load(std::memory_order_acquire);
}
void check_read_slow(ObjPtr value);
inline void check_read(ObjPtr value) {
  if (!may_have_resource(value)) return;
  check_read_slow(value);
}
void check_write_slow(ObjPtr value);
inline void check_write(ObjPtr value) {
  if (!value) return;
  if (!may_have_resource(value) && !value->frozen.load(std::memory_order_relaxed)) return;
  check_write_slow(value);
}
void check_capability(const Capability& capability);
}
