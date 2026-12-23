#pragma once
#include "mulang_vm/heap.hpp"
#include "mulang_vm/format.hpp"
#include <cstring>
#include <memory>

struct MLGTensorView;

namespace mulang_vm {
enum class TensorDType : std::uint8_t { F32, F64, I64, Bool };
struct DTypeInfo { TensorDType id; const char* name; ObjectKind scalar; std::size_t bytes; };
const DTypeInfo& dtype_info(TensorDType dtype);
TensorDType tensor_dtype(ObjPtr value);
// Caller must hold NativeScope until all descriptor pointers are discarded.
MLGTensorView tensor_borrow(ObjPtr value);

// Numeric bytes live outside the GC heap. The GC object is only a small
// descriptor; moving the descriptor preserves the shared buffer and data
// pointer.
struct TensorBuffer {
  std::size_t bytes = 0;
  std::unique_ptr<std::uint8_t[]> data;
  // All Tensor views, including views created before sharing, use this bit.
  std::atomic<bool> frozen{false};
  std::shared_ptr<ResourceState> access;
  explicit TensorBuffer(std::size_t size) : bytes(size), data(size ? new std::uint8_t[size]() : nullptr) {}
};

struct TensorStorageObj final : Obj {
  TensorStorageObj(TensorDType d, ObjPtr tag, std::size_t count, std::shared_ptr<TensorBuffer> buffer_value)
      : Obj(ObjectKind::TensorStorage), dtype(d), dtype_value(tag), elements(count), buffer(std::move(buffer_value)) {}
  TensorDType dtype;
  HeapRef dtype_value;
  std::size_t elements;
  std::uint64_t version = 0;
  std::shared_ptr<TensorBuffer> buffer;
  std::uint8_t* data() { return buffer && buffer->data ? buffer->data.get() : nullptr; }
  const std::uint8_t* data() const { return buffer && buffer->data ? buffer->data.get() : nullptr; }
  std::size_t heap_size() const override { return sizeof(*this); }
  RefSpan references() override { return {&dtype_value, 1}; }
  void oops_do(OopClosure* closure) override { closure->do_heap_oop(&dtype_value); }
};
struct TensorObj final : Obj {
  TensorObj(ObjPtr value, std::vector<std::int64_t> shape, std::vector<std::int64_t> steps,
            std::size_t start = 0)
      : Obj(ObjectKind::Tensor), storage(value), dims(std::move(shape)), strides(std::move(steps)), offset(start) {}
  HeapRef storage;
  std::vector<std::int64_t> dims, strides;
  std::size_t offset;
  std::size_t heap_size() const override { return sizeof(*this) + (dims.size() + strides.size()) * sizeof(std::int64_t); }
  RefSpan references() override { return {&storage, 1}; }
  void oops_do(OopClosure* closure) override { closure->do_heap_oop(&storage); }
};
std::size_t tensor_elements(const std::vector<std::int64_t>& dims);
std::vector<std::int64_t> tensor_strides(const std::vector<std::int64_t>& dims);
ObjPtr tensor_construct(Heap& heap, ObjPtr dtype, const std::vector<std::int64_t>& dims,
                        ObjPtr input, unsigned mode);
ObjPtr tensor_clone(Heap& heap, ObjPtr value);
ObjPtr make_tensor_type(MetadataSpace& metadata, const BytecodeImage& image);
int tensor_native_arity(NativeFunction function, ObjPtr receiver);
struct TensorNativeMethod { const char* name; NativeFunction function; int arity; };
const std::vector<TensorNativeMethod>& tensor_numeric_methods();
std::string tensor_to_string(const TensorObj& tensor);
}
