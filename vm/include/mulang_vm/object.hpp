#pragma once

#include <atomic>
#include <new>
#include <cstddef>
#include <cstdint>
#include <string>
#include <memory>
#include <vector>

namespace mulang_vm {

class Heap;
class MetadataSpace;
struct BytecodeImage;
struct ResourceState;
struct Capability;
struct NativeLease;

enum class ObjectKind : std::uint8_t {
  Int,
  Float,
  Double,
  Bool,
  String,
  Unit,
  Type,
  Cell,
  Array,
  Tuple,
  Record,
  Function,
  BuiltinFunction,
  ExternalFunction,
  Tensor,
  TensorStorage,
  AdGraph,
  AdScope,
  AdValue,
  AdNode,
  NativeHandle,
};

struct Obj;
using ObjPtr = Obj*;

void check_read(ObjPtr value);
void check_write(ObjPtr value);
using NativeFunction =
    ObjPtr (*)(Heap& heap, MetadataSpace& metadata_space, const BytecodeImage& image, ObjPtr receiver,
               const std::vector<ObjPtr>& args);

// Heap references are always atomic, including STW collector accesses.
// Mutations are private to Heap so language/runtime writes cannot omit barriers.
class HeapRef {
 public:
  explicit HeapRef(ObjPtr value = nullptr) : value_(value) {}
  HeapRef(const HeapRef&) = delete;
  HeapRef& operator=(const HeapRef&) = delete;
  ObjPtr load() const { return value_.load(); }
  operator ObjPtr() const { return load(); }
  ObjPtr operator->() const { return load(); }
  Obj& operator*() const { return *load(); }
 private:
  friend class Heap;
  friend class OopClosure;
  void store_gc(ObjPtr value) { value_.store(value); }
  std::atomic<ObjPtr> value_;
};

// A view into fixed length, inline reference storage allocated with its object.
class RefArray {
 public:
  template <class Slots>
  RefArray(void* storage, const Slots& values) : slots_(static_cast<HeapRef*>(storage)), count_(values.size()) {
    for (std::size_t i = 0; i < count_; ++i) new (slots_ + i) HeapRef(static_cast<ObjPtr>(values[i]));
  }
  ~RefArray() { for (std::size_t i = 0; i < count_; ++i) slots_[i].~HeapRef(); }
  RefArray(const RefArray&) = delete;
  RefArray& operator=(const RefArray&) = delete;
  std::size_t size() const { return count_; }
  bool empty() const { return count_ == 0; }
  HeapRef& operator[](std::size_t i) { return slots_[i]; }
  const HeapRef& operator[](std::size_t i) const { return slots_[i]; }
  HeapRef* data() const { return slots_; }
 private:
  HeapRef* slots_;
  std::size_t count_;
};
struct RefSpan {
  HeapRef* data = nullptr;
  std::size_t size = 0;
};
class OopClosure {
 public:
  virtual ~OopClosure() = default;
  virtual void do_oop(ObjPtr* slot) = 0;
  virtual void do_heap_oop(HeapRef* slot) {
    ObjPtr value = slot->load();
    do_oop(&value);
    slot->store_gc(value);
  }
};
class OopIterator {
 public:
  virtual ~OopIterator() = default;
  virtual void oops_do(OopClosure* closure) = 0;
};

enum class MethodKind : std::uint8_t {
  Bytecode = 1,
  Native = 2,
};

enum class RuntimeKlassKind : std::uint8_t {
  Record = 1,
  VariantConstructor = 2,
};

// 64-bit mark word, modelled on HotSpot's object header.  Layout:
//
//   bits 1..0   tag: 00 normal, 01 forwarded, 10 copying, 11 reserved
//   bits 9..2   age (8 bits, 0..255)
//   bits 63..10 identity (54 bits, 0 = unassigned)
//
// A forwarded mark stores the destination pointer with the low two bits
// tagged.  Heap objects are aligned to at least 4 bytes, so those bits are
// always free.
namespace mark_word {
using Value = std::uint64_t;
constexpr Value kTagMask = 0x3;
constexpr unsigned kAgeShift = 2;
constexpr Value kAgeMask = Value{0xFF} << kAgeShift;
constexpr unsigned kIdentityShift = 10;
constexpr unsigned kIdentityBits = 54;
constexpr Value kIdentityMax = (Value{1} << kIdentityBits) - 1;
constexpr Value kIdentityMask = kIdentityMax << kIdentityShift;
constexpr Value kNormal = 0;
constexpr Value kForwarded = 1;
constexpr Value kCopying = 2;
constexpr Value kReserved = 3;

inline Value tag(Value value) { return value & kTagMask; }
inline bool is_normal(Value value) { return tag(value) == kNormal; }
inline bool is_forwarded(Value value) { return tag(value) == kForwarded; }
inline bool is_copying(Value value) { return tag(value) == kCopying; }
inline std::uint8_t age(Value value) {
  return static_cast<std::uint8_t>((value & kAgeMask) >> kAgeShift);
}
inline Value with_age(Value value, std::uint8_t next_age) {
  return (value & ~kAgeMask) | (Value{next_age} << kAgeShift);
}
inline Value identity(Value value) {
  return (value & kIdentityMask) >> kIdentityShift;
}
inline Value with_identity(Value value, Value id) {
  return (value & ~kIdentityMask) | ((id & kIdentityMax) << kIdentityShift);
}
inline Value forwarded(ObjPtr destination) {
  return (reinterpret_cast<Value>(destination) & ~kTagMask) | kForwarded;
}
inline ObjPtr forwardee(Value value) {
  return reinterpret_cast<ObjPtr>(value & ~kTagMask);
}
}  // namespace mark_word

static_assert(sizeof(std::uintptr_t) == sizeof(std::uint64_t),
              "the 64-bit mark word stores tagged heap pointers");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "the mark word must be lock-free");
static_assert(alignof(std::max_align_t) >= 4,
              "tagged pointers need at least two free low bits");

struct Obj : OopIterator {
  explicit Obj(ObjectKind kind_value) : kind(kind_value) {}
  virtual ~Obj() = default;

  virtual std::size_t heap_size() const = 0;
  virtual RefSpan references() { return {}; }
  void oops_do(OopClosure* closure) override;

  ObjectKind kind;
  enum class Generation : std::uint8_t { Metadata, Young, Old };
  Generation generation = Generation::Metadata;
  // Lazy identity, tenuring age and GC forwarding state.  A newborn object is
  // all zeroes: normal tag, age 0, identity unassigned.
  std::atomic<mark_word::Value> mark{0};
  std::size_t allocation_size = 0;
  std::size_t plan_index = 0; // only assigned while stopped
  // Monotonic deep freeze for owning shared graphs. GC preserves this bit.
  std::atomic<bool> frozen{false};
  std::shared_ptr<ResourceState> access;
  std::uint64_t access_generation = 0;
  // Fast negative path for resource access checks. Set after publishing
  // `access`; checked before the atomic shared_ptr load.
  std::atomic<bool> has_access{false};
};

struct IntObj final : Obj {
  explicit IntObj(std::int64_t value_value) : Obj(ObjectKind::Int), value(value_value) {}

  std::size_t heap_size() const override { return sizeof(IntObj); }

  std::int64_t value;
};

struct FloatObj final : Obj {
  explicit FloatObj(float value_value) : Obj(ObjectKind::Float), value(value_value) {}

  std::size_t heap_size() const override { return sizeof(FloatObj); }

  float value;
};

struct DoubleObj final : Obj {
  explicit DoubleObj(double value_value) : Obj(ObjectKind::Double), value(value_value) {}

  std::size_t heap_size() const override { return sizeof(DoubleObj); }

  double value;
};

struct BoolObj final : Obj {
  explicit BoolObj(bool value_value) : Obj(ObjectKind::Bool), value(value_value) {}

  std::size_t heap_size() const override { return sizeof(BoolObj); }

  bool value;
};

struct StringObj final : Obj {
  explicit StringObj(std::string value_value) : Obj(ObjectKind::String), value(std::move(value_value)) {}

  std::size_t heap_size() const override { return sizeof(StringObj) + value.capacity(); }

  const std::string value;
};

struct UnitObj final : Obj {
  UnitObj() : Obj(ObjectKind::Unit) {}

  std::size_t heap_size() const override { return sizeof(UnitObj); }
};

struct MethodEntry {
  MethodEntry(
      std::uint32_t name_sid_value,
      std::uint32_t overload_key_value,
      std::uint32_t code_id_value)
      : name_sid(name_sid_value),
        overload_key(overload_key_value),
        kind(MethodKind::Bytecode),
        code_id(code_id_value),
        native_fn(nullptr) {}

  MethodEntry(
      std::uint32_t name_sid_value,
      std::uint32_t overload_key_value,
      NativeFunction native_fn_value)
      : name_sid(name_sid_value),
        overload_key(overload_key_value),
        kind(MethodKind::Native),
        code_id(0),
        native_fn(native_fn_value) {}

  std::uint32_t name_sid;
  std::uint32_t overload_key;
  MethodKind kind;
  std::uint32_t code_id;
  NativeFunction native_fn;
};

struct TypeObj final : Obj {
  TypeObj(
      std::uint32_t type_id_value,
      RuntimeKlassKind klass_kind_value,
      std::string type_name_value,
      std::vector<std::string> field_names_value,
      std::vector<MethodEntry> method_table_value)
      : Obj(ObjectKind::Type),
        type_id(type_id_value),
        klass_kind(klass_kind_value),
        type_name(std::move(type_name_value)),
        field_names(std::move(field_names_value)),
        method_table(std::move(method_table_value)) {}

  std::size_t heap_size() const override;

  std::uint32_t type_id;
  RuntimeKlassKind klass_kind;
  std::string type_name;
  std::vector<std::string> field_names;
  std::vector<MethodEntry> method_table;
};

struct CellObj final : Obj {
  explicit CellObj(ObjPtr value_value) : Obj(ObjectKind::Cell), value(value_value) {}

  std::size_t heap_size() const override { return sizeof(CellObj); }
  void oops_do(OopClosure* closure) override;

  RefSpan references() override { return {&value, 1}; }
  HeapRef value;
};

struct ArrayObj final : Obj {
  template <class Slots>
  explicit ArrayObj(const Slots& values) : Obj(ObjectKind::Array), items(this + 1, values) {}

  std::size_t heap_size() const override { return sizeof(ArrayObj) + items.size() * sizeof(ObjPtr); }
  void oops_do(OopClosure* closure) override;

  RefSpan references() override { return {items.data(), items.size()}; }
  RefArray items;
};

struct TupleObj final : Obj {
  template <class Slots>
  explicit TupleObj(const Slots& values) : Obj(ObjectKind::Tuple), items(this + 1, values) {}

  std::size_t heap_size() const override { return sizeof(TupleObj) + items.size() * sizeof(ObjPtr); }
  void oops_do(OopClosure* closure) override;

  RefSpan references() override { return {items.data(), items.size()}; }
  RefArray items;
};

struct RecordObj final : Obj {
  template <class Slots>
  RecordObj(ObjPtr type_obj_value, const Slots& fields_value)
      : Obj(ObjectKind::Record),
        type_obj(type_obj_value),
        fields(this + 1, fields_value) {}

  std::size_t heap_size() const override;
  void oops_do(OopClosure* closure) override;

  const ObjPtr type_obj;
  struct Endpoint {
    std::uint64_t runtime, task, owner;
    bool context;
    mutable std::atomic<bool> released{false};
    std::shared_ptr<std::atomic<std::size_t>> leases;
    Endpoint(std::uint64_t runtime, std::uint64_t task, std::uint64_t owner, bool context,
             std::shared_ptr<std::atomic<std::size_t>> leases = {})
        : runtime(runtime), task(task), owner(owner), context(context), leases(std::move(leases)) {
      if (this->leases) ++*this->leases;
    }
    void release() const { if (!released.exchange(true) && leases) --*leases; }
    ~Endpoint() { release(); }
  };
  std::shared_ptr<const Endpoint> endpoint;
  std::shared_ptr<Capability> capability;
  HeapRef resource_payload;
  RefSpan references() override { return capability ? RefSpan{&resource_payload, 1} : RefSpan{fields.data(), fields.size()}; }
  RefArray fields;
};

enum class NativeRole { Region, Value, RegionView };
struct NativeHandleObj final : Obj {
  NativeHandleObj(std::uint64_t id, std::uint64_t region, NativeRole role,
                  std::shared_ptr<ResourceState> state, std::uint64_t generation)
      : Obj(ObjectKind::NativeHandle), id(id), region(region), role(role) {
    access = std::move(state); access_generation = generation;
    has_access.store(static_cast<bool>(access), std::memory_order_release);
  }
  const std::uint64_t id, region;
  const NativeRole role;
  std::shared_ptr<NativeLease> lease;
  std::size_t heap_size() const override { return sizeof(*this); }
};

struct FunctionObj final : Obj {
  template <class Slots>
  FunctionObj(std::uint32_t code_id_value, const Slots& captures_value)
      : Obj(ObjectKind::Function), code_id(code_id_value), captures(this + 1, captures_value) {}

  std::size_t heap_size() const override { return sizeof(FunctionObj) + captures.size() * sizeof(ObjPtr); }
  void oops_do(OopClosure* closure) override;

  std::uint32_t code_id;
  RefSpan references() override { return {captures.data(), captures.size()}; }
  RefArray captures;
};

struct BuiltinFunctionObj final : Obj {
  template <class Slots>
  BuiltinFunctionObj(NativeFunction native_fn_value, const Slots& bound_args_value)
      : Obj(ObjectKind::BuiltinFunction),
        native_fn(native_fn_value),
        bound_args(this + 1, bound_args_value) {}

  std::size_t heap_size() const override {
    return sizeof(BuiltinFunctionObj) + bound_args.size() * sizeof(ObjPtr);
  }
  void oops_do(OopClosure* closure) override;

  NativeFunction native_fn;
  RefSpan references() override { return {bound_args.data(), bound_args.size()}; }
  RefArray bound_args;
};

struct ExternalFunctionObj final : Obj {
  ExternalFunctionObj(
      std::uint32_t module_runtime_id_value,
      std::uint32_t function_index_value,
      std::string display_name_value)
      : Obj(ObjectKind::ExternalFunction),
        module_runtime_id(module_runtime_id_value),
        function_index(function_index_value),
        display_name(std::move(display_name_value)) {}

  std::size_t heap_size() const override {
    return sizeof(ExternalFunctionObj) + display_name.capacity();
  }

  std::uint32_t module_runtime_id;
  std::uint32_t function_index;
  const std::string display_name;
};

std::string object_to_string(ObjPtr obj);

}  // namespace mulang_vm
