#pragma once

#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <functional>
#include "mulang_vm/gc_runtime.hpp"
#include "mulang_vm/gc_space.hpp"
#include "mulang_vm/gc_workers.hpp"
#include "mulang_gc/gc_core.hpp"
#include <atomic>
#include <mutex>
#include <memory>
#include <stdexcept>
#include <string>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include "mulang_vm/object.hpp"

namespace mulang_vm {

class MetadataSpace {
 public:
  MetadataSpace() = default;

  MetadataSpace(const MetadataSpace&) = delete;
  MetadataSpace& operator=(const MetadataSpace&) = delete;
  MetadataSpace(MetadataSpace&&) = delete;
  MetadataSpace& operator=(MetadataSpace&&) = delete;

  bool contains(ObjPtr obj) const;
  void reset();

  ObjPtr make_bool(bool value);
  ObjPtr make_record_type(
      std::uint32_t type_id,
      RuntimeKlassKind klass_kind,
      const std::string& type_name,
      std::vector<std::string> field_names,
      std::vector<MethodEntry> method_table);
  ObjPtr make_unit();

 private:
  mutable std::mutex mutex_;
  std::vector<std::unique_ptr<Obj>> objects_;
  std::unordered_map<std::uint32_t, ObjPtr> record_types_;
  std::atomic<ObjPtr> false_{nullptr};
  std::atomic<ObjPtr> true_{nullptr};
  std::atomic<ObjPtr> unit_{nullptr};
};

enum class TensorDType : std::uint8_t;
class AdContext;

class ScopedRoots;
class Heap : public GcCore {
 public:
  using RootProvider = std::function<std::vector<ObjPtr*>()>;

  explicit Heap(MetadataSpace& metadata_space, std::size_t gc_threshold_bytes = 4 * 1024 * 1024);
  Heap(MetadataSpace& metadata_space, const GcOptions& options);
  ~Heap();
  Heap(const Heap&) = delete;
  Heap& operator=(const Heap&) = delete;
  Heap(Heap&&) = delete;
  Heap& operator=(Heap&&) = delete;

  void attach_mutator(RootProvider roots);
  void append_scoped_roots(std::vector<ObjPtr*>& roots);
  void collect_garbage(const std::vector<ObjPtr*>& roots);
  void collect_minor(const std::vector<ObjPtr*>& roots);
  void store(ObjPtr owner, HeapRef& slot, ObjPtr value);
  // Lazily assigns and returns a stable identity that survives collection.
  std::uint64_t identity(ObjPtr object);
  void cms_initial_mark(const std::vector<ObjPtr*>& roots);
  void cms_remark(const std::vector<ObjPtr*>& roots);

  ObjPtr make_int(std::int64_t value);
  ObjPtr make_float(float value);
  ObjPtr make_double(double value);
  ObjPtr make_bool(bool value);
  ObjPtr make_string(const std::string& value);
  ObjPtr make_unit();
  AdContext* autodiff() const;
  AdContext* bind_autodiff(AdContext* context);
  ObjPtr make_ad_graph(std::uint64_t owner);
  ObjPtr make_ad_scope(ObjPtr graph);
  ObjPtr make_ad_value(ObjPtr tensor, ObjPtr next, std::uint64_t id, std::uint64_t storage, std::uint64_t version, bool active, bool watched);
  ObjPtr make_ad_node(std::uint32_t operation, std::vector<ObjPtr> values, const std::vector<std::int64_t>& indices);
  ObjPtr make_tensor_storage(TensorDType dtype, ObjPtr tag, std::size_t count);
  ObjPtr make_tensor_view(ObjPtr storage, std::vector<std::int64_t> dims, std::vector<std::int64_t> strides, std::size_t offset = 0);
  ObjPtr make_cell(ObjPtr value = nullptr);
  ObjPtr make_array(std::vector<ObjPtr> items);
  ObjPtr make_tuple(std::vector<ObjPtr> items);
  ObjPtr make_record(ObjPtr type_obj, std::vector<ObjPtr> fields);
  void clear_capability(ObjPtr value);
  ObjPtr make_capability(ObjPtr type, ObjPtr payload, std::shared_ptr<Capability> capability);
  ObjPtr make_native_handle(std::uint64_t id, std::uint64_t region, NativeRole role,
                            std::shared_ptr<ResourceState> state, std::uint64_t generation,
                            std::shared_ptr<NativeLease> lease = {});
  ObjPtr make_function(std::uint32_t code_id, std::vector<ObjPtr> captures = {});
  ObjPtr make_builtin_function(NativeFunction native_fn, std::vector<ObjPtr> bound_args = {});
  ObjPtr make_external_function(std::uint32_t module_runtime_id, std::uint32_t function_index, const std::string& display_name);
  static ObjPtr clone_at(void* destination, const Obj& source, std::string* string_payload);

 private:
  friend class ScopedRoots;
  friend class Mutator;
  template <typename T, typename... Args> ObjPtr allocate(std::size_t size, Args&&... args);

  friend class GcRuntime;
  AdContext* fallback_autodiff_ = nullptr;
  MetadataSpace& metadata_space_;
};

// Slots must remain at a stable address for the lifetime of this scope. A
// vector registered here must not resize until its scope has been removed.
class ScopedRoots : public GcScopedRoots {
 public:
  ScopedRoots(Heap& heap, ObjPtr* slots, std::size_t count)
      : GcScopedRoots(heap, reinterpret_cast<void**>(slots), count) {}
  ScopedRoots(Heap& heap, std::vector<ObjPtr>& slots)
      : ScopedRoots(heap, slots.data(), slots.size()) {}
};
class Handle {
 public:
  Handle(Heap& heap, ObjPtr value = nullptr) : value_(value), roots_(heap, &value_, 1) {}
  ObjPtr get() const { return value_; }
  void set(ObjPtr value) { value_ = value; }
 private:
  ObjPtr value_;
  ScopedRoots roots_;
};
class MutatorSession {
 public:
  MutatorSession(Heap& heap, std::function<std::vector<ObjPtr*>()> roots)
      : heap_(heap) { heap_.attach_mutator(std::move(roots)); }
  ~MutatorSession() { if (!closed_) { try { heap_.detach_mutator(); } catch (...) {} } }
  ObjPtr finish(ObjPtr value) {
    Handle result(heap_, value);
    heap_.detach_mutator();
    closed_ = true;
    return result.get();
  }
 private:
  Heap& heap_;
  bool closed_ = false;
};
class NativeScope {
 public:
  explicit NativeScope(Heap& heap) : heap_(heap) { heap_.enter_native(); }
  ~NativeScope() { if (!left_) { try { heap_.leave_native(); } catch (...) {} } }
  void finish() { left_ = true; heap_.leave_native(); }
 private:
  Heap& heap_;
  bool left_ = false;
};

ObjPtr make_int(Heap& heap, std::int64_t value);
ObjPtr make_float(Heap& heap, float value);
ObjPtr make_double(Heap& heap, double value);
ObjPtr make_bool(Heap& heap, bool value);
ObjPtr make_string(Heap& heap, const std::string& value);
ObjPtr make_unit(Heap& heap);
ObjPtr make_cell(Heap& heap, ObjPtr value = nullptr);
ObjPtr make_array(Heap& heap, std::vector<ObjPtr> items);
ObjPtr make_tuple(Heap& heap, std::vector<ObjPtr> items);
ObjPtr make_record(
    Heap& heap,
    ObjPtr type_obj,
    std::vector<ObjPtr> fields);
ObjPtr make_function(Heap& heap, std::uint32_t code_id, std::vector<ObjPtr> captures = {});
ObjPtr make_builtin_function(Heap& heap, NativeFunction native_fn, std::vector<ObjPtr> bound_args = {});
ObjPtr make_external_function(
    Heap& heap,
    std::uint32_t module_runtime_id,
    std::uint32_t function_index,
    const std::string& display_name);

}  // namespace mulang_vm
