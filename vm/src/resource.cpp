#include "mulang_vm/resource.hpp"
#include "mulang_vm/tensor.hpp"

namespace mulang_vm {
namespace { thread_local TaskAccess current_access; }
ResourceState::ResourceState(std::uint64_t runtime, std::uint64_t owner, ResourceKind kind,
                             std::size_t bytes, std::shared_ptr<ResourceBudget> budget)
    : runtime(runtime), kind(kind), bytes(bytes), budget(std::move(budget)), owner(owner) {
  const auto old = this->budget->bytes.fetch_add(bytes);
  if (bytes > this->budget->max_bytes || old > this->budget->max_bytes - bytes) {
    this->budget->bytes.fetch_sub(bytes);
    throw std::runtime_error("ResourceBudgetExceeded: Runtime resource bytes exhausted");
  }
}
void ResourceState::close() {
  if (closed.exchange(true)) return;
  if (const auto buffer = tensor_buffer.lock()) { buffer->data.reset(); buffer->bytes = 0; }
  std::lock_guard<std::mutex> lock(native_mutex);
  native_pins.clear();
  for (const auto& weak : native_ids) if (auto id = weak.lock()) id->close();
  native_ids.clear();
  if (finalizer) { try { finalizer(); } catch (...) {} finalizer = {}; }
  if (charged.exchange(false)) budget->bytes.fetch_sub(bytes);
}
ResourceState::~ResourceState() { close(); }
Capability::Capability(std::shared_ptr<ResourceState> state, std::uint64_t generation, bool moving)
    : state(std::move(state)), budget(this->state->budget), generation(generation), moving(moving) {
  const auto old = this->state->budget->handles.fetch_add(1);
  if (old >= this->state->budget->max_handles) {
    this->state->budget->handles.fetch_sub(1);
    throw std::runtime_error("ResourceBudgetExceeded: Runtime resource handles exhausted");
  }
  charged.store(true);
}
Capability::~Capability() { close(); }
void Capability::close() {
  closed.store(true);
  if (charged.exchange(false)) budget->handles.fetch_sub(1);
  state.reset();
}
TaskAccessScope::TaskAccessScope(std::uint64_t runtime, std::uint64_t task) : previous_(current_access) {
  current_access = {runtime, task};
}
TaskAccessScope::~TaskAccessScope() { current_access = previous_; }
TaskAccess task_access() { return current_access; }
std::shared_ptr<ResourceState> resource_state(ObjPtr value) {
  if (!value) return {};
  if (value->kind == ObjectKind::Tensor) value = static_cast<TensorObj*>(value)->storage;
  if (value->kind == ObjectKind::TensorStorage)
    return std::atomic_load(&static_cast<TensorStorageObj*>(value)->buffer->access);
  // Most values (Int, Bool, Unit, functions, plain cells/records) never carry
  // a resource state. Avoid the atomic shared_ptr load and its control-block
  // lock on that overwhelmingly common path.
  if (!value->has_access.load(std::memory_order_acquire)) return {};
  return std::atomic_load(&value->access);
}
namespace {
void access(const ResourceState& state, std::uint64_t generation) {
  if (generation != state.generation.load()) throw std::runtime_error("ResourceMoved: stale resource generation");
  if (state.closed.load()) throw std::runtime_error("ResourceClosed: resource has been closed");
  if (!current_access.runtime) return; // trusted embedding calls
  if (state.runtime != current_access.runtime) throw std::runtime_error("ResourceAccessDenied: wrong Runtime");
  if (!state.shared.load() && state.owner.load() != current_access.task)
    throw std::runtime_error("ResourceMoved: task no longer owns the resource");
}
}
void check_read_slow(ObjPtr value) {
  const auto state = resource_state(value);
  if (state) access(*state, value->kind == ObjectKind::TensorStorage ? state->generation.load() : value->access_generation);
}
void check_capability(const Capability& cap) {
  if (cap.closed.load()) {
    if (cap.moved.load()) throw std::runtime_error("ResourceMoved: capability ownership was transferred");
    throw std::runtime_error("ResourceClosed: capability has been released");
  }
  access(*cap.state, cap.generation);
}
}
