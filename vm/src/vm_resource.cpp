#include "mulang_vm/vm.hpp"
#include "mulang_vm/tensor.hpp"
#include "mulang_vm/autodiff.hpp"
#include "mulang_tensor/resident.h"
#include <unordered_set>
#include <algorithm>

namespace mulang_vm {
namespace {
const MLGTensorResidentV1& resident() {
  const auto* api = mulang_tensor_backend_v1()->resident;
  if (!api || api->struct_size < sizeof(*api)) throw VmError("ResourceError: resident capability ABI unavailable");
  return *api;
}
void checked(std::uint32_t status, const MLGTensorError& error) {
  if (status) throw VmError(error.message);
}
RecordObj& capability(ObjPtr value) {
  if (!value || value->kind != ObjectKind::Record || !static_cast<RecordObj*>(value)->capability)
    throw VmError("InvalidResourceHandle: expected a VM-issued Resource");
  auto& result = static_cast<RecordObj&>(*value);
  check_capability(*result.capability);
  return result;
}
NativeHandleObj* native_value(ObjPtr value) {
  if (!value || value->kind != ObjectKind::Record) return nullptr;
  const auto& record = static_cast<RecordObj&>(*value);
  if (!record.type_obj || record.type_obj->kind != ObjectKind::Type ||
      static_cast<TypeObj*>(record.type_obj)->type_name != "__mod_std__tensor__resident__Value") return nullptr;
  const auto& fields = record.fields;
  if (fields.size() != 3 || !fields[0] || fields[0]->kind != ObjectKind::NativeHandle ||
      !fields[1] || fields[1]->kind != ObjectKind::Record || !fields[2] || fields[2]->kind != ObjectKind::Array)
    throw VmError("InvalidResourceHandle: malformed resident Value");
  auto* result = static_cast<NativeHandleObj*>(fields[0].load());
  const auto& region = static_cast<RecordObj*>(fields[1].load())->fields;
  if (result->role != NativeRole::Value || region.size() != 2 || !region[0] || region[0]->kind != ObjectKind::NativeHandle ||
      !region[1] || region[1]->kind != ObjectKind::Record)
    throw VmError("InvalidResourceHandle: malformed resident region");
  const auto& handle = static_cast<NativeHandleObj&>(*region[0].load());
  if (handle.role == NativeRole::Value || handle.id != result->region || handle.access->runtime != result->access->runtime)
    throw VmError("InvalidResourceHandle: resident Value belongs to another region");
  return result;
}
}

void VM::pin_resident(ResourceState& state, const NativeHandleObj& value, bool shared) {
  const auto& api = resident(); MLGTensorError error{};
  std::lock_guard<std::mutex> lock(state.native_mutex);
  if (!state.native_pins.count(value.region)) {
    void* pin = nullptr; checked(api.pin(value.id, &pin, &error), error);
    std::shared_ptr<void> lease(pin, api.unpin);
    state.native_pins.emplace(value.region, std::move(lease));
  }
  if (shared) checked(api.freeze(value.id, &error), error);
}

ObjPtr VM::make_resource(Runtime& runtime, Task& task, ObjPtr value, bool shared) {
  check_read(value);
  Handle root(heap_, value);
  const RecordType* type = nullptr;
  for (const auto& candidate : runtime.image->record_types)
    if (runtime.image->strings[candidate.name_sid] == "__mod_std__task__Resource") { type = &candidate; break; }
  if (!type) throw VmError("std.task.Resource type is missing");
  const auto descriptor = metadata_space_.make_record_type(type->type_id, RuntimeKlassKind::Record,
      runtime.image->strings[type->name_sid], {}, {});
  std::shared_ptr<ResourceState> state;
  if (value && value->kind == ObjectKind::Tensor) {
    ad_check_transfer(heap_, value);
    auto buffer = static_cast<TensorStorageObj*>(static_cast<TensorObj*>(value)->storage.load())->buffer;
    state = std::atomic_load(&buffer->access);
    if (!state) {
      state = std::make_shared<ResourceState>(runtime.epoch, task.id, ResourceKind::Tensor, buffer->bytes, runtime.resources);
      state->tensor_buffer = buffer; track_resource(runtime, state);
      std::atomic_store(&buffer->access, state);
    }
    if (!shared && state->shared.load()) throw VmError("ResourceReadOnly: shared storage cannot become unique");
    if (shared) { state->shared.store(true); buffer->frozen.store(true); }
  } else if (auto* native = native_value(value)) {
    state = native->access;
    if (!shared && state->shared.load()) throw VmError("ResourceReadOnly: shared storage cannot become unique");
    pin_resident(*state, *native, shared);
    if (shared) state->shared.store(true);
    // Shape/device metadata are immutable too. The region control endpoint
    // stays owned by its creator; get() issues a restricted context view.
    const auto& fields = static_cast<RecordObj*>(value)->fields;
    if (fields.size() >= 3) freeze_task_initial(fields[2]);
    if (fields.size() >= 2 && fields[1] && fields[1]->kind == ObjectKind::Record) {
      const auto& region = static_cast<RecordObj*>(fields[1].load())->fields;
      if (region.size() >= 2) freeze_task_initial(region[1]);
    }
  } else {
    if (!shared) throw VmError("ResourceTypeError: unique ownership requires a Tensor or resident Value");
    std::vector<ObjPtr> graph{value}; std::unordered_set<ObjPtr> seen;
    std::unordered_set<TensorBuffer*> buffers;
    std::size_t bytes = 0;
    for (std::size_t i = 0; i < graph.size(); ++i) {
      const auto object = graph[i];
      if (!object || !seen.insert(object).second) continue;
      check_read(object);
      const auto size = object->heap_size();
      if (size > runtime.resources->max_bytes || bytes > runtime.resources->max_bytes - size)
        throw VmError("ResourceBudgetExceeded: shared graph exceeds resource budget");
      bytes += size;
      if (object->kind == ObjectKind::Tensor) {
        ad_check_transfer(heap_, object);
        const auto buffer = static_cast<TensorStorageObj*>(static_cast<TensorObj*>(object)->storage.load())->buffer;
        if (!resource_state(object) && buffers.insert(buffer.get()).second) {
          if (buffer->bytes > runtime.resources->max_bytes - bytes) throw VmError("ResourceBudgetExceeded: shared graph exceeds resource budget");
          bytes += buffer->bytes;
        }
        continue;
      }
      if (object->kind == ObjectKind::Record) {
        const auto& record = static_cast<RecordObj&>(*object);
        if (record.endpoint || record.capability) throw VmError("Unsupported shared payload: control or resource capability");
      } else if (object->kind != ObjectKind::Array && object->kind != ObjectKind::Tuple && object->kind != ObjectKind::Cell &&
                 object->kind != ObjectKind::Int && object->kind != ObjectKind::Float && object->kind != ObjectKind::Double &&
                 object->kind != ObjectKind::Bool && object->kind != ObjectKind::Unit && object->kind != ObjectKind::String)
        throw VmError("Unsupported shared payload: functions and native capabilities require explicit resources");
      const auto refs = object->references();
      for (std::size_t j = 0; j < refs.size; ++j) graph.push_back(refs.data[j].load());
    }
    state = std::make_shared<ResourceState>(runtime.epoch, task.id, ResourceKind::Graph, bytes, runtime.resources);
    state->shared.store(true); track_resource(runtime, state);
    for (const auto object : seen) {
      object->frozen.store(true);
      if ((object->kind == ObjectKind::Record || object->kind == ObjectKind::Array || object->kind == ObjectKind::Tuple ||
           object->kind == ObjectKind::Cell || object->kind == ObjectKind::String) && !resource_state(object)) {
        std::atomic_store(&object->access, state); object->access_generation = 0;
        object->has_access.store(true, std::memory_order_release);
      }
      if (object->kind == ObjectKind::Tensor) {
        auto buffer = static_cast<TensorStorageObj*>(static_cast<TensorObj*>(object)->storage.load())->buffer;
        auto existing = std::atomic_load(&buffer->access);
        if (existing) existing->shared.store(true);
        else std::atomic_store(&buffer->access, state);
        buffer->frozen.store(true);
      }
    }
  }
  auto token = std::make_shared<Capability>(state, state->generation.load());
  return heap_.make_capability(descriptor, root.get(), std::move(token));
}

ObjPtr VM::resource_get(ObjPtr value) {
  auto& record = capability(value);
  const auto state = record.capability->state;
  Handle root(heap_, record.resource_payload);
  if (state->kind == ResourceKind::Tensor) {
    const auto& tensor = static_cast<TensorObj&>(*root.get());
    const auto dims = tensor.dims, strides = tensor.strides; const auto offset = tensor.offset;
    return heap_.make_tensor_view(tensor.storage, dims, strides, offset);
  }
  if (state->kind == ResourceKind::Resident) {
    const auto& source = static_cast<RecordObj&>(*root.get());
    const auto* original = static_cast<NativeHandleObj*>(source.fields[0].load());
    const auto id = original->id, region_id = original->region;
    const auto lease = original->lease;
    Handle region_root(heap_, source.fields[1]);
    auto& region = static_cast<RecordObj&>(*region_root.get());
    const auto region_type = region.type_obj;
    Handle device(heap_, region.fields[1]);
    Handle handle(heap_, heap_.make_native_handle(region_id, region_id, NativeRole::RegionView, state, state->generation.load()));
    Handle proxy(heap_, heap_.make_record(region_type, {handle.get(), device.get()}));
    proxy.get()->access = state; proxy.get()->access_generation = state->generation.load(); proxy.get()->has_access.store(true, std::memory_order_release); proxy.get()->frozen.store(true);
    handle.set(heap_.make_native_handle(id, region_id, NativeRole::Value, state, state->generation.load(), lease));
    const auto& updated = static_cast<RecordObj&>(*root.get());
    auto result = heap_.make_record(updated.type_obj, {handle.get(), proxy.get(), updated.fields[2]});
    result->access = state; result->access_generation = state->generation.load(); result->has_access.store(true, std::memory_order_release); result->frozen.store(true);
    return result;
  }
  return root.get();
}
ObjPtr VM::resource_copy(ObjPtr value) {
  auto& source = capability(value);
  const auto& cap = *source.capability;
  if (!cap.state->shared.load() && !cap.moving) throw VmError("ResourceMoveRequired: unique resources require task.move");
  auto generation = cap.generation + (cap.state->shared.load() ? 0 : 1);
  auto token = std::make_shared<Capability>(cap.state, generation);
  return heap_.make_capability(source.type_obj, source.resource_payload, std::move(token));
}
std::vector<std::shared_ptr<Capability>> VM::resource_moves(ObjPtr value) {
  std::vector<ObjPtr> graph{value}; std::unordered_set<ObjPtr> seen;
  std::vector<std::shared_ptr<Capability>> moves;
  std::unordered_set<ResourceState*> unique;
  for (std::size_t i = 0; i < graph.size(); ++i) {
    const auto node = graph[i]; if (!node || !seen.insert(node).second) continue;
    if (node->kind == ObjectKind::Record && static_cast<RecordObj*>(node)->capability) {
      auto cap = static_cast<RecordObj*>(node)->capability; check_capability(*cap);
      if (cap->state->kind == ResourceKind::Tensor) {
        const auto payload = static_cast<RecordObj*>(node)->resource_payload.load();
        const auto storage = static_cast<TensorObj*>(payload)->storage.load();
        if (auto* context = heap_.autodiff(); context && context->member(heap_.identity(storage)))
          throw VmError("ResourceInUse: cannot transfer a Tensor belonging to a live autodiff graph");
      }
      if (!cap->state->shared.load() && !cap->moving) throw VmError("ResourceMoveRequired: unique resources require task.move");
      if (cap->moving) {
        if (!cap->state->shared.load() && !unique.insert(cap->state.get()).second)
          throw VmError("ResourceAliasConflict: multiple move tickets for one resource");
        moves.push_back(std::move(cap));
      }
      continue;
    }
    if (node->kind == ObjectKind::Tensor) continue;
    const auto refs = node->references();
    for (std::size_t j = 0; j < refs.size; ++j) graph.push_back(refs.data[j].load());
  }
  return moves;
}
void VM::commit_resources(const std::vector<std::shared_ptr<Capability>>& moves, std::uint64_t owner) {
  // Validate every move before changing any state. The sending task owns all
  // unique inputs, so no other mutator can concurrently commit them.
  for (const auto& cap : moves) check_capability(*cap);
  for (const auto& cap : moves) {
    const auto state = cap->state;
    if (!state->shared.load()) { state->owner.store(owner); state->generation.fetch_add(1); }
    if (cap->source) { cap->source->moved.store(true); cap->source->close(); }
    cap->moved.store(true); cap->close();
  }
}
ObjPtr VM::resident_result(Runtime& runtime, Task& task, const std::string& name, std::uint64_t id) {
  const auto& api = resident();
  if (name == "_open") {
    auto state = std::make_shared<ResourceState>(runtime.epoch, task.id, ResourceKind::Region, 0, runtime.resources);
    state->finalizer = [id] { resident().close_deferred(id); };
    track_resource(runtime, state);
    return heap_.make_native_handle(id, id, NativeRole::Region, state, 0);
  }
  MLGTensorResidentInfo info{}; info.struct_size = sizeof(info); MLGTensorError error{};
  checked(api.info(id, &info, &error), error);
  std::shared_ptr<ResourceState> state;
  {
    std::lock_guard<std::mutex> lock(runtime.resources_mutex);
    if (++runtime.native_allocations % 64 == 0) {
      for (auto it = runtime.native_states.begin(); it != runtime.native_states.end();) {
        auto state = it->second.lock();
        if (!state || state->closed.load()) it = runtime.native_states.erase(it); else ++it;
      }
    }
    state = runtime.native_states[info.storage].lock();
    if (!state) {
      try { state = std::make_shared<ResourceState>(runtime.epoch, task.id, ResourceKind::Resident, info.bytes, runtime.resources); }
      catch (...) { api.release_value(id); throw; }
      runtime.native_states[info.storage] = state;
      runtime.owned_resources.push_back(state);
    }
  }
  auto lease = std::make_shared<NativeLease>([id] { resident().release_value(id); });
  {
    std::lock_guard<std::mutex> lock(runtime.resources_mutex);
    auto& ids = state->native_ids;
    if (ids.size() % 64 == 0) ids.erase(std::remove_if(ids.begin(), ids.end(), [](const auto& weak) { return weak.expired(); }), ids.end());
    ids.push_back(lease);
  }
  return heap_.make_native_handle(id, info.region, NativeRole::Value, state, state->generation.load(), std::move(lease));
}
void VM::track_resource(Runtime& runtime, const std::shared_ptr<ResourceState>& state) {
  std::lock_guard<std::mutex> lock(runtime.resources_mutex);
  auto& resources = runtime.owned_resources;
  if (resources.size() % 64 == 0) {
    resources.erase(std::remove_if(resources.begin(), resources.end(), [](const auto& weak) { auto state = weak.lock(); return !state || state->closed.load(); }), resources.end());
  }
  resources.push_back(state);
}
void VM::finish_resources(Runtime& runtime, std::uint64_t owner) {
  std::vector<std::shared_ptr<ResourceState>> abandoned;
  { std::lock_guard<std::mutex> lock(runtime.resources_mutex);
    for (auto it = runtime.owned_resources.begin(); it != runtime.owned_resources.end();) {
      auto state = it->lock();
      if (!state || state->closed.load()) { it = runtime.owned_resources.erase(it); continue; }
      if (!state->shared.load() && state->owner.load() == owner) abandoned.push_back(std::move(state));
      ++it;
    }
  }
  for (const auto& state : abandoned) state->close();
}
void VM::discard_resources(ObjPtr value) {
  std::vector<ObjPtr> graph{value}; std::unordered_set<ObjPtr> seen;
  for (std::size_t i=0; i<graph.size(); ++i) {
    const auto object = graph[i]; if (!object || !seen.insert(object).second) continue;
    if (object->kind == ObjectKind::Record && static_cast<RecordObj*>(object)->capability) {
      auto& record = *static_cast<RecordObj*>(object);
      const auto cap = record.capability;
      if (cap->closed.load()) continue;
      const auto state = cap->state;
      if (!state->shared.load() && cap->generation == state->generation.load()) state->close();
      cap->close(); heap_.clear_capability(object);
      continue;
    }
    if (object->kind == ObjectKind::Tensor) continue;
    const auto refs = object->references();
    for (std::size_t j=0;j<refs.size;++j) graph.push_back(refs.data[j].load());
  }
}

}
