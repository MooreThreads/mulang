#pragma once
#include "mulang_vm/tensor.hpp"
#include <functional>
#include <memory>
#include <unordered_map>

namespace mulang_vm {
struct AdLease {
  bool live = true;
};
enum class AdState { Recording, Ready, Backward, Done, Failed, Closed };

// Fixed reference slots keep all graph edges visible to moving GC and CMS.
// Nodes own only operator metadata. Numerical buffers remain ordinary Tensors.
struct AdGraphObj final : Obj {
  enum { Values, Nodes, Target, RefCount };
  explicit AdGraphObj(uint64_t owner_value)
      : Obj(ObjectKind::AdGraph), owner(owner_value),
        lease(std::make_shared<AdLease>()) {}
  AdGraphObj(const AdGraphObj &source)
      : Obj(ObjectKind::AdGraph), refs{HeapRef(source.refs[0].load()),
                                       HeapRef(source.refs[1].load()),
                                       HeapRef(source.refs[2].load())},
        owner(source.owner), state(source.state), nodes(source.nodes),
        bytes(source.bytes), lease(source.lease) {}
  HeapRef refs[RefCount];
  uint64_t owner;
  AdState state = AdState::Recording;
  size_t nodes = 0, bytes = 0;
  std::shared_ptr<AdLease> lease;
  size_t heap_size() const override { return sizeof(*this); }
  RefSpan references() override { return {refs, RefCount}; }
  void oops_do(OopClosure *closure) override {
    for (auto &ref : refs)
      closure->do_heap_oop(&ref);
  }
};
struct AdScopeObj final : Obj {
  explicit AdScopeObj(ObjPtr graph) : Obj(ObjectKind::AdScope), value(graph) {}
  HeapRef value;
  size_t heap_size() const override { return sizeof(*this); }
  RefSpan references() override { return {&value, 1}; }
  void oops_do(OopClosure *closure) override { closure->do_heap_oop(&value); }
};
struct AdValueObj final : Obj {
  enum { Tensor, Next, Gradient, RefCount };
  AdValueObj(ObjPtr tensor, ObjPtr next, uint64_t id_value,
             uint64_t storage_value, uint64_t version_value, bool active_value,
             bool watched_value)
      : Obj(ObjectKind::AdValue), refs{HeapRef(tensor), HeapRef(next),
                                       HeapRef()},
        id(id_value), storage_id(storage_value), version(version_value),
        active(active_value), watched(watched_value) {}
  AdValueObj(const AdValueObj &source)
      : Obj(ObjectKind::AdValue), refs{HeapRef(source.refs[0].load()),
                                       HeapRef(source.refs[1].load()),
                                       HeapRef(source.refs[2].load())},
        id(source.id), storage_id(source.storage_id), version(source.version),
        active(source.active), watched(source.watched), needed(source.needed) {}
  HeapRef refs[RefCount];
  uint64_t id, storage_id, version;
  bool active, watched;
  bool needed = false;
  size_t heap_size() const override { return sizeof(*this); }
  RefSpan references() override { return {refs, RefCount}; }
  void oops_do(OopClosure *closure) override {
    for (auto &ref : refs)
      closure->do_heap_oop(&ref);
  }
};
struct AdNodeObj final : Obj {
  enum { Next, Left, Right, Output, RefCount };
  AdNodeObj(uint32_t operation_value, const std::vector<ObjPtr> &values,
            const std::vector<int64_t> &index_values)
      : Obj(ObjectKind::AdNode), refs{HeapRef(values[0]), HeapRef(values[1]),
                                      HeapRef(values[2]), HeapRef(values[3])},
        operation(operation_value), indices(index_values) {}
  AdNodeObj(const AdNodeObj &source)
      : Obj(ObjectKind::AdNode), refs{HeapRef(source.refs[0].load()),
                                      HeapRef(source.refs[1].load()),
                                      HeapRef(source.refs[2].load()),
                                      HeapRef(source.refs[3].load())},
        operation(source.operation), indices(source.indices) {}
  HeapRef refs[RefCount];
  uint32_t operation;
  std::vector<int64_t> indices;
  size_t heap_size() const override {
    return sizeof(*this) + indices.size() * sizeof(int64_t);
  }
  RefSpan references() override { return {refs, RefCount}; }
  void oops_do(OopClosure *closure) override {
    for (auto &ref : refs)
      closure->do_heap_oop(&ref);
  }
};

// Bound to a task's mutator for the duration of its interpreter invocation.
// No thread-local tape, graph strong registry, or unscanned ObjPtr containers.
class AdContext {
public:
  AdContext(Heap &heap, uint64_t owner,
            std::function<ObjPtr(TensorDType)> tag = {},
            std::function<void()> poll = {});
  ~AdContext();
  Heap &heap;
  uint64_t owner;
  ObjPtr active = nullptr;
  std::function<ObjPtr(TensorDType)> dtype_tag;
  std::function<void()> poll;
  void remember(uint64_t storage, const std::shared_ptr<AdLease> &lease);
  void prune();
  bool member(uint64_t storage) const;

private:
  AdContext *previous_;
  ScopedRoots roots_;
  std::unordered_multimap<uint64_t, std::weak_ptr<AdLease>> members_;
};
ObjPtr ad_begin(Heap &heap);
ObjPtr ad_finish(Heap &heap, ObjPtr scope, ObjPtr output);
ObjPtr ad_dispatch(Heap &heap, unsigned operation, ObjPtr first, ObjPtr second);
void ad_before(Heap &heap, uint32_t operation,
               const std::vector<ObjPtr> &inputs);
void ad_after(Heap &heap, uint32_t operation, const std::vector<ObjPtr> &inputs,
              ObjPtr output, const std::vector<int64_t> &indices = {});
void ad_external(Heap &heap, ObjPtr input, bool writable);
void ad_check_transfer(Heap &heap, ObjPtr input);
ObjPtr ad_dtype_tag(Heap &heap, TensorDType dtype, ObjPtr fallback);
} // namespace mulang_vm
