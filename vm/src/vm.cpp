#include "mulang_vm/autodiff.hpp"
#include "mulang_vm/tensor.hpp"
#include "mulang_tensor/backend.h"
#include "mulang_vm/vm.hpp"

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <unistd.h>
#include <unordered_set>

namespace mulang_vm {

namespace {

std::atomic<std::uint64_t> next_runtime_epoch{1};
struct TaskCancelled {};
struct TaskFailure {
  std::string kind;
  std::string message;
};

constexpr std::size_t k_make_closure_header_size = 8;
constexpr std::size_t k_make_record_header_size = 8;
constexpr std::size_t k_make_array_header_size = 4;
constexpr std::size_t k_make_tuple_header_size = 4;
constexpr std::size_t k_bind_method_header_size = 12;
constexpr std::uint32_t k_array_type_id = 0xfffffff0u;
constexpr const char* k_array_type_name = "Array";
constexpr const char* k_builtin_array_iter_type_name = "__builtin_ArrayIter";

ObjPtr native_callable_arity(
    Heap&, MetadataSpace&, const BytecodeImage&, ObjPtr receiver,
    const std::vector<ObjPtr>& args) {
  if (!args.empty() || !receiver || receiver->kind != ObjectKind::Int) {
    throw VmError("Callable arity query expects no arguments");
  }
  return receiver;
}

class RootCollectorClosure final : public OopClosure {
 public:
  explicit RootCollectorClosure(std::vector<ObjPtr*>& roots) : roots_(roots) {}

  void do_oop(ObjPtr* slot) override {
    roots_.push_back(slot);
  }

 private:
  std::vector<ObjPtr*>& roots_;
};

template <typename T>
T read_inst(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + sizeof(T) > bytes.size()) {
    throw VmError("Instruction stream truncated");
  }
  T value{};
  std::memcpy(&value, bytes.data() + offset, sizeof(T));
  return value;
}

std::uint16_t read_u16(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 2 > bytes.size()) {
    throw VmError("Instruction stream truncated");
  }
  return static_cast<std::uint16_t>(bytes[offset])
      | (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
}

std::uint8_t read_u8(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 1 > bytes.size()) {
    throw VmError("Instruction stream truncated");
  }
  return bytes[offset];
}

std::int32_t read_i32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 4 > bytes.size()) {
    throw VmError("Instruction stream truncated");
  }
  return static_cast<std::int32_t>(
      static_cast<std::uint32_t>(bytes[offset])
      | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8)
      | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16)
      | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24));
}

std::uint32_t read_u32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 4 > bytes.size()) {
    throw VmError("Instruction stream truncated");
  }
  return static_cast<std::uint32_t>(bytes[offset])
      | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8)
      | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16)
      | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

std::optional<std::uint32_t> find_string_sid(const BytecodeImage& image, const std::string& value) {
  for (std::uint32_t i = 0; i < image.strings.size(); ++i) {
    if (image.strings[i] == value) {
      return i;
    }
  }
  return std::nullopt;
}

const RecordType& require_record_type_by_name(const BytecodeImage& image, const std::string& type_name) {
  for (const RecordType& record_type : image.record_types) {
    if (record_type.name_sid >= image.strings.size()) {
      throw VmError("Record type name string index out of range");
    }
    if (image.strings[record_type.name_sid] == type_name) {
      return record_type;
    }
  }
  throw VmError("Builtin runtime type missing: " + type_name);
}

const RecordType* find_record_type_by_name(const BytecodeImage& image, const std::string& type_name) {
  for (const RecordType& record_type : image.record_types) {
    if (record_type.name_sid < image.strings.size() && image.strings[record_type.name_sid] == type_name) {
      return &record_type;
    }
  }
  return nullptr;
}

std::int64_t expect_native_int(ObjPtr obj, const char* context) {
  if (!obj || obj->kind != ObjectKind::Int) {
    throw VmError(context);
  }
  return static_cast<const IntObj&>(*obj).value;
}

RuntimeKlassKind runtime_klass_kind(KlassKind kind) {
  switch (kind) {
    case KlassKind::Record:
      return RuntimeKlassKind::Record;
    case KlassKind::VariantConstructor:
      return RuntimeKlassKind::VariantConstructor;
  }
  throw VmError("Unknown klass kind");
}

ObjPtr make_runtime_record_type(MetadataSpace& metadata_space, const BytecodeImage& image, const RecordType& record_type);
ObjPtr make_array_type(MetadataSpace& metadata_space, const BytecodeImage& image);

ObjPtr native_array_iter(
    Heap& heap,
    MetadataSpace& metadata_space,
    const BytecodeImage& image,
    ObjPtr receiver,
    const std::vector<ObjPtr>& args) {
  if (!args.empty()) {
    throw VmError("Array.iter argument count mismatch");
  }
  if (!receiver || receiver->kind != ObjectKind::Array) {
    throw VmError("Array.iter expects an array receiver");
  }
  const RecordType& iter_type = require_record_type_by_name(image, k_builtin_array_iter_type_name);
  Handle receiver_root(heap, receiver);
  ObjPtr index = make_int(heap, 0);
  return make_record(heap, make_runtime_record_type(metadata_space, image, iter_type), {receiver_root.get(), index});
}

ObjPtr native_array_length(
    Heap& heap,
    MetadataSpace&,
    const BytecodeImage&,
    ObjPtr receiver,
    const std::vector<ObjPtr>& args) {
  if (!args.empty()) {
    throw VmError("Array.length argument count mismatch");
  }
  if (!receiver || receiver->kind != ObjectKind::Array) {
    throw VmError("Array.length expects an array receiver");
  }
  const ArrayObj& array = static_cast<const ArrayObj&>(*receiver);
  return make_int(heap, static_cast<std::int64_t>(array.items.size()));
}

ObjPtr native_array_iter_has_next(
    Heap& heap,
    MetadataSpace&,
    const BytecodeImage&,
    ObjPtr receiver,
    const std::vector<ObjPtr>& args) {
  if (!args.empty()) {
    throw VmError("Array iterator has_next argument count mismatch");
  }
  if (!receiver || receiver->kind != ObjectKind::Record) {
    throw VmError("Array iterator has_next expects a record receiver");
  }
  const RecordObj& iter = static_cast<const RecordObj&>(*receiver);
  if (iter.fields.size() < 2 || !iter.fields[0] || iter.fields[0]->kind != ObjectKind::Array) {
    throw VmError("Array iterator state is invalid");
  }
  const ArrayObj& array = static_cast<const ArrayObj&>(*iter.fields[0]);
  const std::int64_t index = expect_native_int(iter.fields[1], "Array iterator index is invalid");
  return make_bool(heap, index >= 0 && static_cast<std::size_t>(index) < array.items.size());
}

ObjPtr native_array_iter_next(
    Heap& heap,
    MetadataSpace&,
    const BytecodeImage&,
    ObjPtr receiver,
    const std::vector<ObjPtr>& args) {
  if (!args.empty()) {
    throw VmError("Array iterator next argument count mismatch");
  }
  if (!receiver || receiver->kind != ObjectKind::Record) {
    throw VmError("Array iterator next expects a record receiver");
  }
  RecordObj& iter = static_cast<RecordObj&>(*receiver);
  if (iter.fields.size() < 2 || !iter.fields[0] || iter.fields[0]->kind != ObjectKind::Array) {
    throw VmError("Array iterator state is invalid");
  }
  ArrayObj& array = static_cast<ArrayObj&>(*iter.fields[0]);
  const std::int64_t index = expect_native_int(iter.fields[1], "Array iterator index is invalid");
  if (index < 0 || static_cast<std::size_t>(index) >= array.items.size()) {
    throw VmError("Array iterator exhausted");
  }
  Handle iter_root(heap, receiver);
  Handle value_root(heap, array.items[static_cast<std::size_t>(index)]);
  ObjPtr new_index = make_int(heap, index + 1);
  auto& updated_iter = static_cast<RecordObj&>(*iter_root.get());
  heap.store(iter_root.get(), updated_iter.fields[1], new_index);
  return value_root.get();
}

ObjPtr make_runtime_record_type(MetadataSpace& metadata_space, const BytecodeImage& image, const RecordType& record_type) {
  std::vector<std::string> field_names;
  field_names.reserve(record_type.field_name_sids.size());
  for (const std::uint32_t field_name_sid : record_type.field_name_sids) {
    if (field_name_sid >= image.strings.size()) {
      throw VmError("Record field name string index out of range");
    }
    field_names.push_back(image.strings[field_name_sid]);
  }

  std::vector<MethodEntry> method_table;
  method_table.reserve(record_type.method_table.size() + 2);
  for (const MethodDefinitionRaw& method : record_type.method_table) {
    if (method.name_sid >= image.strings.size()) {
      throw VmError("Record method name string index out of range");
    }
    method_table.emplace_back(method.name_sid, method.overload_key, method.code_id);
  }

  if (record_type.name_sid >= image.strings.size()) {
    throw VmError("Record type name string index out of range");
  }
  const std::string& type_name = image.strings[record_type.name_sid];
  if (type_name == k_builtin_array_iter_type_name) {
    if (const auto has_next_sid = find_string_sid(image, "has_next")) {
      method_table.emplace_back(*has_next_sid, 0, native_array_iter_has_next);
    }
    if (const auto next_sid = find_string_sid(image, "next")) {
      method_table.emplace_back(*next_sid, 0, native_array_iter_next);
    }
  }

  return metadata_space.make_record_type(
      record_type.type_id,
      runtime_klass_kind(record_type.klass_kind),
      type_name,
      std::move(field_names),
      std::move(method_table));
}

ObjPtr make_array_type(MetadataSpace& metadata_space, const BytecodeImage& image) {
  std::vector<MethodEntry> method_table;
  if (const auto iter_sid = find_string_sid(image, "iter")) {
    method_table.emplace_back(*iter_sid, 0, native_array_iter);
  }
  if (const auto length_sid = find_string_sid(image, "length")) {
    method_table.emplace_back(*length_sid, 0, native_array_length);
  }
  return metadata_space.make_record_type(
      k_array_type_id,
      RuntimeKlassKind::Record,
      k_array_type_name,
      {},
      std::move(method_table));
}

}  // namespace

VM::VM() : VM(GcOptions::from_environment()) {}

VM::VM(const GcOptions& options)
    : metadata_space_(), heap_(metadata_space_, options) {}

void VM::Frame::oops_do(OopClosure* closure) {
  closure->do_oop(&ad_scope);
  for (ObjPtr& reg : registers) {
    closure->do_oop(&reg);
  }
}

ObjPtr VM::run_code(Runtime& runtime, Task& task, std::uint32_t code_id, std::vector<ObjPtr> args) {
  TaskAccessScope access(runtime.epoch, task.id);
  const BytecodeImage& image = *runtime.image;
  const auto& code_map = runtime.code_map;
  const auto& record_type_map = runtime.record_type_map;
  auto endpoint = [&](ObjPtr value, bool context = false) {
    return TaskHandle{task_id_of(runtime, task, value, context), runtime.epoch,
                      static_cast<RecordObj*>(value)->endpoint};
  };
  AdContext autodiff(heap_,task.id,[&](TensorDType dtype)->ObjPtr {
    const auto name=std::string("__mod_std__tensor__")+dtype_info(dtype).name;
    for (size_t i=0;i<image.record_types.size();++i) if (image.strings[image.record_types[i].name_sid]==name) return runtime.constructor_singletons[i];
    throw VmError("Tensor dtype constructor is missing: "+name);
  },[&] { if (task.cancel_requested.load(std::memory_order_relaxed)) throw TaskCancelled{}; heap_.poll(); });

  auto materialize_const = [&](const BytecodeImage& image_ref, const ConstValue& constant) {
    return VM::materialize_const(heap_, image_ref, constant);
  };
  auto make_default_value = [&](DefaultValueKind kind) {
    return VM::make_default_value(heap_, kind);
  };
  auto make_int = [&](std::int64_t value) { return mulang_vm::make_int(heap_, value); };
  auto make_float = [&](float value) { return mulang_vm::make_float(heap_, value); };
  auto make_double = [&](double value) { return mulang_vm::make_double(heap_, value); };
  auto make_bool = [&](bool value) { return mulang_vm::make_bool(heap_, value); };
  auto make_string = [&](const std::string& value) { return mulang_vm::make_string(heap_, value); };
  auto make_unit = [&]() { return mulang_vm::make_unit(heap_); };
  auto make_cell = [&](ObjPtr value = nullptr) { return mulang_vm::make_cell(heap_, value); };
  auto make_array = [&](std::vector<ObjPtr> items) { return mulang_vm::make_array(heap_, std::move(items)); };
  auto make_tuple = [&](std::vector<ObjPtr> items) { return mulang_vm::make_tuple(heap_, std::move(items)); };
  auto make_record = [&](ObjPtr type_obj, std::vector<ObjPtr> fields) {
    return mulang_vm::make_record(heap_, type_obj, std::move(fields));
  };
  auto make_function = [&](std::uint32_t code_id, std::vector<ObjPtr> captures = {}) {
    return mulang_vm::make_function(heap_, code_id, std::move(captures));
  };
  auto make_builtin_function = [&](NativeFunction native_fn, std::vector<ObjPtr> bound_args = {}) {
    return mulang_vm::make_builtin_function(heap_, native_fn, std::move(bound_args));
  };
  auto receiver_type_obj = [&](ObjPtr receiver) -> ObjPtr {
    check_read(receiver);
    if (receiver == nullptr) {
      throw VmError("Method receiver is null");
    }
    if (receiver->kind == ObjectKind::Record) {
      const RecordObj& record = static_cast<const RecordObj&>(*receiver);
      if (!record.type_obj || record.type_obj->kind != ObjectKind::Type) {
        throw VmError("Method receiver record is missing metadata");
      }
      return record.type_obj;
    }
    if (receiver->kind == ObjectKind::Tensor) { return make_tensor_type(metadata_space_, image); }
    if (receiver->kind == ObjectKind::Array) {
      return mulang_vm::make_array_type(metadata_space_, image);
    }
    throw VmError("Method receiver does not support method dispatch");
  };
  auto bind_method = [&](ObjPtr receiver, const MethodEntry& method) -> ObjPtr {
    if (method.kind == MethodKind::Bytecode) {
      ObjPtr self_cell = make_cell(receiver);
      return make_function(method.code_id, {self_cell});
    }
    return make_builtin_function(method.native_fn, {receiver});
  };
  auto call_builtin = [&](BuiltinFunctionObj& function, const std::vector<ObjPtr>& args) -> ObjPtr {
    if (function.bound_args.empty()) {
      throw VmError("Builtin function binding is invalid");
    }
    if (function.native_fn == nullptr) {
      throw VmError("Native function binding is invalid");
    }
    auto native_fn = function.native_fn;
    Handle receiver(heap_, function.bound_args[0]);
    check_read(receiver.get());
    std::vector<ObjPtr> rooted_args;
    for (std::size_t i=1;i<function.bound_args.size();++i) rooted_args.push_back(function.bound_args[i]);
    rooted_args.insert(rooted_args.end(),args.begin(),args.end());
    ScopedRoots arg_roots(heap_, rooted_args);
    const auto arity = tensor_native_arity(native_fn, receiver.get());
    if (arity >= 0 && rooted_args.size() < static_cast<std::size_t>(arity)) {
      std::vector<ObjPtr> bound{receiver.get()};
      bound.insert(bound.end(),rooted_args.begin(),rooted_args.end());
      return make_builtin_function(native_fn,std::move(bound));
    }
    if (arity >= 0 && rooted_args.size() != static_cast<std::size_t>(arity)) throw VmError("Tensor method argument count mismatch");
    NativeScope native(heap_);
    Handle result(heap_, native_fn(heap_, metadata_space_, image, receiver.get(), rooted_args));
    native.finish();
    return result.get();
  };
  auto call_external = [&](ExternalFunctionObj& function, const std::vector<ObjPtr>& args) -> ObjPtr {
    const bool resident_call = function.display_name.rfind("std.tensor.resident.", 0) == 0;
    if (!task.is_main && !external_modules_.isolated_allowed(function.module_runtime_id, function.function_index))
      throw VmError("NativeAccessDenied: isolated task cannot call " + function.display_name);
    const MLGExtFunctionDecl& decl =
        external_modules_.function(function.module_runtime_id, function.function_index);
    const std::string native_name = decl.name;
    auto handle_argument = [&](std::size_t index) {
      if (!resident_call || native_name == "_open") return false;
      if (index == 0) return true;
      if (index == 1) return native_name != "_stats" && native_name != "_linear" && native_name != "_embedding";
      if (index == 2) return native_name == "_linear" || native_name == "_norm" || native_name == "_batch_norm" ||
          native_name == "_multiply" || native_name == "_add" || native_name == "_copy_rows" ||
          native_name == "_conv2d" || native_name == "_affine" || native_name == "_attention";
      return index == 3 && (native_name == "_conv2d" || native_name == "_affine" || native_name == "_attention");
    };
    if (decl.arity != args.size()) {
      throw VmError("External function argument count mismatch");
    }
    std::vector<MLGExtValue> external_args(decl.arity);
    // The external ABI borrows string bytes for the duration of the call.  A
    // concurrent mutator can trigger a moving collection, so keep the bytes in
    // stable host storage instead of pointing into a StringObj.
    std::vector<std::string> string_args(args.size());
    std::vector<MLGTensorView> tensor_args(args.size());
    for (std::size_t i = 0; i < args.size(); ++i) {
      const ObjPtr arg = args[i];
      check_read(arg);
      external_args[i].tag = decl.param_tags[i];
      switch (decl.param_tags[i]) {
        case MLG_EXT_TENSOR: case MLG_EXT_MUT_TENSOR:
          // CALL holds a NativeScope, so borrowed Host storage cannot move.
          if (decl.param_tags[i] == MLG_EXT_MUT_TENSOR) check_write(arg);
          ad_external(heap_,arg,decl.param_tags[i]==MLG_EXT_MUT_TENSOR);
          tensor_args[i] = tensor_borrow(arg);
          external_args[i].as.tensor = &tensor_args[i];
          break;
        case MLG_EXT_UNIT:
          if (!arg || arg->kind != ObjectKind::Unit) {
            throw VmError("External function expects a Unit argument");
          }
          break;
        case MLG_EXT_BOOL:
          if (!arg || arg->kind != ObjectKind::Bool) {
            throw VmError("External function expects a Bool argument");
          }
          external_args[i].as.boolean = static_cast<const BoolObj&>(*arg).value ? 1 : 0;
          break;
        case MLG_EXT_I64:
          if (handle_argument(i)) {
            if (!arg || arg->kind != ObjectKind::NativeHandle) throw VmError("InvalidResourceHandle: resident ID is not a capability");
            const auto& handle = static_cast<const NativeHandleObj&>(*arg);
            if ((i == 0 && handle.role == NativeRole::Value) || (i != 0 && handle.role != NativeRole::Value))
              throw VmError("InvalidResourceHandle: wrong resident endpoint role");
            if (native_name == "_close" && handle.role != NativeRole::Region)
              throw VmError("ResourceAccessDenied: resource view cannot close its owning region");
            if (native_name == "_copy_rows" && i == 2) check_write(arg);
            external_args[i].as.i64 = handle.id;
            break;
          }
          if (!arg || arg->kind != ObjectKind::Int) {
            throw VmError("External function expects an Int argument");
          }
          external_args[i].as.i64 = static_cast<const IntObj&>(*arg).value;
          break;
        case MLG_EXT_F64:
          if (!arg || arg->kind != ObjectKind::Double) {
            throw VmError("External function expects a Double argument");
          }
          external_args[i].as.f64 = static_cast<const DoubleObj&>(*arg).value;
          break;
        case MLG_EXT_STRING:
          if (!arg || arg->kind != ObjectKind::String) {
            throw VmError("External function expects a String argument");
          }
          string_args[i] = static_cast<const StringObj&>(*arg).value;
          external_args[i].as.string.data = string_args[i].data();
          external_args[i].as.string.length = static_cast<std::uint32_t>(string_args[i].size());
          break;
      }
    }

    MLGExtValue result{};
    MLGExtError error{nullptr};
    if (!decl.call(external_args.data(), static_cast<std::uint32_t>(external_args.size()), &result, &error)) {
      throw VmError(
          "External call failed: "
          + function.display_name
          + (error.message != nullptr ? ": " + std::string(error.message) : ""));
    }
    if (resident_call && native_name == "_close") static_cast<NativeHandleObj*>(args[0])->access->close();
    // Mutable Tensor arguments are explicit in the extern declaration. Native
    // code must stage/validate before writing and leave buffers intact on error.
    std::vector<TensorStorageObj*> updated;
    for (std::size_t i = 0; i < args.size(); ++i) if (decl.param_tags[i] == MLG_EXT_MUT_TENSOR) {
      auto* bytes = static_cast<TensorStorageObj*>(static_cast<TensorObj*>(args[i])->storage.load());
      if (std::find(updated.begin(), updated.end(), bytes) == updated.end()) { ++bytes->version; updated.push_back(bytes); }
    }
    switch (result.tag) {
      case MLG_EXT_TENSOR: case MLG_EXT_MUT_TENSOR:
        throw VmError("External Tensor results are not supported");
      case MLG_EXT_UNIT:
        return make_unit();
      case MLG_EXT_BOOL:
        return make_bool(result.as.boolean != 0);
      case MLG_EXT_I64:
        if (resident_call && native_name != "_kind" && native_name != "_index" && native_name != "_stats" && native_name != "_argmax")
          return resident_result(runtime, task, native_name, static_cast<std::uint64_t>(result.as.i64));
        return make_int(result.as.i64);
      case MLG_EXT_F64:
        return make_double(result.as.f64);
      case MLG_EXT_STRING:
        return make_string(std::string(result.as.string.data, result.as.string.length));
    }
    throw VmError("External function returned an unknown value tag");
  };

  const CodeObject& entry = require_code(image, code_map, code_id);
  if (args.size() != entry.param_count) throw VmError("Task entry argument count mismatch");
  task.frames.push_back(Frame{&entry, 0, std::vector<ObjPtr>(entry.register_count), 0});
  for (std::size_t i = 0; i < args.size(); ++i) task.frames.back().registers[i] = args[i];
  if (!task.is_main) {
    std::lock_guard<std::mutex> lock(runtime.pending_mutex);
    auto& pending = runtime.pending_roots;
    pending.erase(std::remove(pending.begin(), pending.end(), &task.initial), pending.end());
    task.initial = nullptr;
  }

  auto invoke_device = [&](std::uint32_t kernel_index,
                           const std::vector<ObjPtr> &arguments) -> ObjPtr {
    if (kernel_index >= image.device_kernels.size()) {
      throw VmError("DEVICE_CALL kernel index out of range");
    }
    const DeviceKernel &kernel = image.device_kernels[kernel_index];
    if (kernel.target != "musa") {
      throw VmError("Unsupported device target: " + kernel.target);
    }
    if (kernel.arguments.empty()) {
      throw VmError("Device kernel has no ABI arguments");
    }

    std::size_t input_count = 0;
    std::size_t output_count = 0;
    for (std::size_t i = 0; i < kernel.arguments.size(); ++i) {
      const auto direction = kernel.arguments[i].direction;
      if (direction == DeviceArgDirection::Output) {
        ++output_count;
      } else {
        ++input_count;
      }
    }
    if (input_count != arguments.size() || output_count != 1) {
      throw VmError("Device kernel argument ABI does not match call");
    }

    std::vector<ObjPtr> input_values;
    input_values.reserve(arguments.size());
    std::size_t argument_index = 0;
    for (const auto &metadata : kernel.arguments) {
      if (metadata.direction == DeviceArgDirection::Output)
        continue;
      const ObjPtr value = arguments[argument_index++];
      if (!value || value->kind != ObjectKind::Tensor) {
        throw VmError("MUSA DeviceCall expects Tensor arguments");
      }
      auto *tensor_value = static_cast<TensorObj *>(value);
      auto *storage = static_cast<TensorStorageObj *>(tensor_value->storage.load());
      if (metadata.kind != DeviceArgKind::Tensor ||
          storage->dtype != TensorDType::F32 || tensor_value->offset != 0) {
        throw VmError("First MUSA DeviceCall supports contiguous F32 tensors");
      }
      const auto expected = tensor_strides(tensor_value->dims);
      if (expected != tensor_value->strides) {
        throw VmError("MUSA DeviceCall requires contiguous tensors");
      }
      input_values.push_back(value);
    }

    auto *input_tensor = static_cast<TensorObj *>(input_values.front());
    auto *input_storage =
        static_cast<TensorStorageObj *>(input_tensor->storage.load());
    Handle output(heap_, tensor_construct(heap_,
                                          input_storage->dtype_value.load(),
                                          input_tensor->dims, nullptr, 1));
    const auto element_count = tensor_elements(input_tensor->dims);
    if (element_count > static_cast<std::size_t>(INT32_MAX)) {
      throw VmError("MUSA DeviceCall tensor is too large");
    }
    if (element_count == 0) {
      return output.get();
    }

    auto module = runtime.device_modules.find(kernel_index);
    if (module == runtime.device_modules.end()) {
      if (kernel.artifact.empty()) {
        throw VmError("Device kernel has no compiled artifact: " + kernel.name);
      }
      std::string pattern =
          "/tmp/mulang-device-XXXXXX";
      std::vector<char> path(pattern.begin(), pattern.end());
      path.push_back('\0');
      const int fd = mkstemp(path.data());
      if (fd < 0) {
        throw VmError("Cannot create temporary MUSA device artifact");
      }
      std::size_t written = 0;
      while (written < kernel.artifact.size()) {
        const ssize_t count = write(fd, kernel.artifact.data() + written,
                                    kernel.artifact.size() - written);
        if (count < 0 && errno == EINTR)
          continue;
        if (count <= 0) {
          close(fd);
          unlink(path.data());
          throw VmError("Cannot write temporary MUSA device artifact");
        }
        written += static_cast<std::size_t>(count);
      }
      close(fd);
      void *handle = dlopen(path.data(), RTLD_NOW | RTLD_LOCAL);
      unlink(path.data());
      if (!handle) {
        const char *load_error = dlerror();
        throw VmError("Cannot load MUSA device artifact: " +
                      std::string(load_error ? load_error : "unknown error"));
      }
      dlerror();
      auto launch = reinterpret_cast<Runtime::DeviceLaunch>(
          dlsym(handle, "mulang_device_launch"));
      const char *symbol_error = dlerror();
      if (symbol_error || !launch) {
        dlclose(handle);
        throw VmError("MUSA device artifact has no launch entry point");
      }
      Runtime::DeviceModule loaded;
      loaded.handle = handle;
      loaded.launch = launch;
      module = runtime.device_modules.emplace(kernel_index, loaded).first;
    }

    std::vector<const void *> host_buffers(kernel.arguments.size(), nullptr);
    argument_index = 0;
    for (std::size_t i = 0; i < kernel.arguments.size(); ++i) {
      if (kernel.arguments[i].direction == DeviceArgDirection::Output) {
        host_buffers[i] = tensor_borrow(output.get()).data;
      } else {
        host_buffers[i] = tensor_borrow(input_values[argument_index++]).data;
      }
    }
    const int status = module->second.launch(
        host_buffers.data(), static_cast<int>(element_count));
    if (status != 0) {
      throw VmError("MUSA kernel launch failed for " + kernel.name +
                    " (status " + std::to_string(status) + ")");
    }
    return output.get();
  };

  std::size_t instruction_count = 0;
  constexpr std::size_t kPollInterval = 64;
  while (!task.frames.empty()) {
    ++instruction_count;
    if ((instruction_count & (kPollInterval - 1)) == 0) maybe_collect(heap_, runtime.globals, task.frames);
    if ((instruction_count & 255) == 0) reap_tasks(runtime);
    if (task.cancel_requested.load(std::memory_order_relaxed)) throw TaskCancelled{};
    Frame& frame = task.frames.back();
    if (frame.pc >= frame.code->instructions.size()) {
      return make_unit();
    }

    const Opcode opcode = static_cast<Opcode>(frame.code->instructions[frame.pc]);
    ++frame.pc;

    switch (opcode) {
      case Opcode::LoadConst: {
        const LoadConstInst inst = read_inst<LoadConstInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(LoadConstInst);
        if (inst.dst >= frame.registers.size() || inst.const_index >= frame.code->const_refs.size()) {
          throw VmError("LOAD_CONST operand out of range");
        }
        const std::uint32_t global_const_id = frame.code->const_refs[inst.const_index];
        if (global_const_id >= image.consts.size()) {
          throw VmError("Const table index out of range");
        }
        frame.registers[inst.dst] = materialize_const(image, image.consts[global_const_id]);
        break;
      }
      case Opcode::LoadGlobal: {
        const LoadGlobalInst inst = read_inst<LoadGlobalInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(LoadGlobalInst);
        if (inst.dst >= frame.registers.size() || inst.global_index >= runtime.globals.size()) {
          throw VmError("LOAD_GLOBAL operand out of range");
        }
        if (!task.is_main && runtime.global_kinds[inst.global_index] == GlobalSlotKind::Data) {
          throw VmError("GlobalAccessDenied: isolated task cannot read global " + image.strings[image.globals[inst.global_index].name_sid]);
        }
        if (!runtime.globals[inst.global_index]) {
          throw VmError("Global used before initialization");
        }
        frame.registers[inst.dst] = runtime.globals[inst.global_index];
        break;
      }
      case Opcode::StoreGlobal: {
        const StoreGlobalInst inst = read_inst<StoreGlobalInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(StoreGlobalInst);
        if (inst.src >= frame.registers.size() || inst.global_index >= runtime.globals.size()) {
          throw VmError("STORE_GLOBAL operand out of range");
        }
        if (!task.is_main) {
          throw VmError("GlobalAccessDenied: isolated task cannot write global " + image.strings[image.globals[inst.global_index].name_sid]);
        }
        runtime.globals[inst.global_index] = frame.registers[inst.src];
        break;
      }
      case Opcode::Spawn: case Opcode::SpawnWith: case Opcode::SpawnShared:
      case Opcode::SpawnResult: case Opcode::SpawnWithResult: case Opcode::SpawnSharedResult: {
        const bool options = opcode == Opcode::SpawnWith || opcode == Opcode::SpawnWithResult;
        const bool shared = opcode == Opcode::SpawnShared || opcode == Opcode::SpawnSharedResult;
        const bool structured = opcode == Opcode::SpawnResult || opcode == Opcode::SpawnWithResult || opcode == Opcode::SpawnSharedResult;
        const auto dst = read_u16(frame.code->instructions, frame.pc);
        const auto entry_reg = read_u16(frame.code->instructions, frame.pc+2);
        const auto initial_reg = read_u16(frame.code->instructions, frame.pc+4);
        const std::uint16_t option_reg = options ? read_u16(frame.code->instructions, frame.pc+6) : 0;
        frame.pc += options ? sizeof(SpawnOptionsInst) : sizeof(SpawnInst);
        if (dst >= frame.registers.size() || entry_reg >= frame.registers.size() || initial_reg >= frame.registers.size() ||
            (options && option_reg >= frame.registers.size())) throw VmError("SPAWN operand out of range");
        try {
          const auto entry = frame.registers[entry_reg];
          if (!entry || entry->kind != ObjectKind::Function) throw VmError("InvalidTaskEntry: expected a function");
          const auto& closure = static_cast<FunctionObj&>(*entry);
          if (!closure.captures.empty()) throw VmError("InvalidTaskEntry: task entry must not capture");
          const auto code = closure.code_id;
          const auto limits = options ? channel_limits(runtime, frame.registers[option_reg]) : ChannelLimits{};
          auto child = spawn_task(runtime, &task, code, frame.registers[initial_reg], !shared, limits);
          try {
            Handle handle(heap_, make_task_record(runtime, child->id));
            frame.registers[dst] = structured ? make_task_variant(runtime, "TaskStarted", {handle.get()}) : handle.get();
            start_task(*child, true);
          } catch (...) { start_task(*child, false); throw; }
        } catch (const TaskCancelled&) { throw; }
          catch (const std::exception& error) {
            if (!structured) throw;
            std::string message = error.what();
            auto end = message.find(':');
            std::string kind = end != std::string::npos && message.substr(0,end).find(' ') == std::string::npos ? message.substr(0,end) : "TaskStartError";
            frame.registers[dst] = make_task_variant(runtime, "TaskStartFailed", {make_task_error(runtime, kind, message)});
          }
        break;
      }
      case Opcode::ResourceOwn: case Opcode::ResourceShare: case Opcode::ResourceMove:
      case Opcode::ResourceGet: case Opcode::ResourceClose: case Opcode::TaskRelease: {
        const auto inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc); frame.pc += sizeof(inst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) throw VmError("RESOURCE operand out of range");
        const auto value = frame.registers[inst.task];
        if (opcode == Opcode::ResourceOwn || opcode == Opcode::ResourceShare)
          frame.registers[inst.dst] = make_resource(runtime, task, value, opcode == Opcode::ResourceShare);
        else if (opcode == Opcode::ResourceGet) frame.registers[inst.dst] = resource_get(value);
        else if (opcode == Opcode::TaskRelease) {
          release_task(runtime, endpoint(value)); frame.registers[inst.dst] = make_unit();
        } else {
          if (!value || value->kind != ObjectKind::Record || !static_cast<RecordObj*>(value)->capability)
            throw VmError("InvalidResourceHandle: expected an opaque Resource");
          auto& record = static_cast<RecordObj&>(*value);
          const auto cap = record.capability;
          if (opcode == Opcode::ResourceClose && cap->closed.load()) { frame.registers[inst.dst] = make_unit(); break; }
          check_capability(*cap);
          if (opcode == Opcode::ResourceMove) {
            if (cap->moving) throw VmError("ResourceMovePending: cannot move a pending ticket");
            auto ticket = std::make_shared<Capability>(cap->state, cap->generation, true); ticket->source = cap;
            frame.registers[inst.dst] = heap_.make_capability(record.type_obj, record.resource_payload, std::move(ticket));
          } else {
            const auto state = cap->state;
            if (!cap->moving && !state->shared.load()) state->close();
            cap->close(); heap_.clear_capability(value); frame.registers[inst.dst] = make_unit();
          }
        }
        break;
      }
      case Opcode::TaskSendResult:
      case Opcode::TaskTrySendResult:
      case Opcode::TaskEmitResult:
      case Opcode::TaskTryEmitResult: {
        const TaskSendInst inst = read_inst<TaskSendInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskSendInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()
            || inst.value >= frame.registers.size()) {
          throw VmError("TASK_SEND_RESULT operand out of range");
        }
        const bool blocking = opcode == Opcode::TaskSendResult || opcode == Opcode::TaskEmitResult;
        const bool outbound = opcode == Opcode::TaskEmitResult || opcode == Opcode::TaskTryEmitResult;
        const auto handle = endpoint(frame.registers[inst.task], outbound);
        try {
          const auto outcome = send_message(handle, frame.registers[inst.value], blocking, outbound, &task);
          if (outcome == SendOutcome::Ok) {
            frame.registers[inst.dst] = make_task_variant(runtime, "SendOk", {});
          } else if (outcome == SendOutcome::WouldBlock) {
            frame.registers[inst.dst] = make_task_variant(runtime, "SendWouldBlock", {});
          } else if (outcome == SendOutcome::Closed) {
            frame.registers[inst.dst] = make_task_variant(runtime, "SendClosed", {});
          } else {
            frame.registers[inst.dst] = make_task_variant(runtime, "SendCancelled", {});
          }
        } catch (const TaskCancelled&) {
          frame.registers[inst.dst] = make_task_variant(runtime, "SendCancelled", {});
        } catch (const std::exception& error) {
          const std::string message = error.what();
          const std::string kind = message.rfind("MessageTooLarge:", 0) == 0 ? "MessageTooLarge" : "MessageError";
          frame.registers[inst.dst] = make_task_variant(
              runtime, "SendFailed", {make_task_error(runtime, kind, message)});
        }
        break;
      }
      case Opcode::TaskReceiveResult:
      case Opcode::TaskTryReceiveResult:
      case Opcode::TaskRecvResult:
      case Opcode::TaskTryRecvResult: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_RECEIVE_RESULT operand out of range");
        }
        const bool blocking = opcode == Opcode::TaskReceiveResult || opcode == Opcode::TaskRecvResult;
        const bool outbound = opcode == Opcode::TaskRecvResult || opcode == Opcode::TaskTryRecvResult;
        const auto handle = endpoint(frame.registers[inst.task], !outbound);
        try {
          const auto result = receive_message(handle, blocking, outbound, &task);
          Handle value(heap_, result.value);
          if (blocking) {
            if (result.kind == MessageResult::Kind::Message) {
              frame.registers[inst.dst] = make_task_variant(runtime, "TaskReceived", {value.get()});
            } else if (result.kind == MessageResult::Kind::Closed) {
              frame.registers[inst.dst] = make_task_variant(runtime, "TaskReceiveClosed", {});
            } else {
              frame.registers[inst.dst] = make_task_variant(runtime, "TaskReceiveCancelled", {});
            }
          } else {
            if (result.kind == MessageResult::Kind::Message) {
              frame.registers[inst.dst] = make_task_variant(runtime, "TaskMessage", {value.get()});
            } else if (result.kind == MessageResult::Kind::Empty) {
              frame.registers[inst.dst] = make_task_variant(runtime, "TaskEmpty", {});
            } else if (result.kind == MessageResult::Kind::Closed) {
              frame.registers[inst.dst] = make_task_variant(runtime, "TaskOutputClosed", {});
            } else {
              frame.registers[inst.dst] = make_task_variant(runtime, "TaskPollCancelled", {});
            }
          }
        } catch (const TaskCancelled&) {
          frame.registers[inst.dst] = make_task_variant(
              runtime, blocking ? "TaskReceiveCancelled" : "TaskPollCancelled", {});
        }
        break;
      }
      case Opcode::TaskJoinResult: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_JOIN_RESULT operand out of range");
        }
        const auto result = join_task(runtime, endpoint(frame.registers[inst.task]), &task);
        frame.registers[inst.dst] = make_join_result(runtime, result);
        break;
      }
      case Opcode::TaskTryJoin: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_TRY_JOIN operand out of range");
        }
        auto target = find_task(runtime, endpoint(frame.registers[inst.task]).id);
        if (target == nullptr) throw VmError("Unknown task handle");
        TaskResult result;
        bool running = false;
        {
          std::lock_guard<std::mutex> lock(target->mutex);
          switch (target->state.load()) {
            case TaskState::Running: running = true; break;
            case TaskState::Completed: result.status = TaskStatus::Completed; break;
            case TaskState::Cancelled: result.status = TaskStatus::Cancelled; break;
            case TaskState::Failed: result.status = TaskStatus::Failed; break;
          }
          result.error = target->error;
          result.error_kind = target->error_kind;
        }
        if (running) {
          frame.registers[inst.dst] = make_task_variant(runtime, "TaskRunning", {});
        } else {
          frame.registers[inst.dst] = make_task_variant(
              runtime, "TaskFinished", {make_join_result(runtime, result)});
        }
        break;
      }
      case Opcode::TaskFail: {
        const TaskSendInst inst = read_inst<TaskSendInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskSendInst);
        if (inst.task >= frame.registers.size() || inst.value >= frame.registers.size()) {
          throw VmError("TASK_FAIL operand out of range");
        }
        (void)endpoint(frame.registers[inst.task], true);
        const ObjPtr error_obj = frame.registers[inst.value];
        if (!error_obj || error_obj->kind != ObjectKind::Record) throw VmError("TASK_FAIL expects TaskError");
        const auto& record = static_cast<const RecordObj&>(*error_obj);
        if (record.fields.size() < 2) throw VmError("TASK_FAIL expects TaskError");
        const ObjPtr kind_obj = record.fields[0].load();
        const ObjPtr message_obj = record.fields[1].load();
        if (!kind_obj || kind_obj->kind != ObjectKind::String
            || !message_obj || message_obj->kind != ObjectKind::String) {
          throw VmError("TASK_FAIL expects TaskError");
        }
        const std::string kind = static_cast<const StringObj&>(*kind_obj).value;
        const std::string message = static_cast<const StringObj&>(*message_obj).value;
        if (task.is_main) throw VmError(kind + ": " + message);
        throw TaskFailure{kind, message};
      }
      case Opcode::TaskJoin: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_JOIN operand out of range");
        }
        const auto result = join_task(runtime, endpoint(frame.registers[inst.task]), &task);
        int status = 2;
        if (result.status == TaskStatus::Completed) status = 0;
        else if (result.status == TaskStatus::Cancelled) status = 1;
        frame.registers[inst.dst] = make_int(status);
        break;
      }
      case Opcode::TaskCancel: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_CANCEL operand out of range");
        }
        cancel(endpoint(frame.registers[inst.task]));
        frame.registers[inst.dst] = make_unit();
        break;
      }
      case Opcode::TaskCancelled: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_CANCELLED operand out of range");
        }
        frame.registers[inst.dst] = make_bool(cancelled(endpoint(frame.registers[inst.task], true)));
        break;
      }
      case Opcode::TaskError: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_ERROR operand out of range");
        }
        frame.registers[inst.dst] = make_string(task_error(endpoint(frame.registers[inst.task])));
        break;
      }
      case Opcode::TaskSend:
      case Opcode::TaskTrySend:
      case Opcode::TaskEmit:
      case Opcode::TaskTryEmit: {
        const TaskSendInst inst = read_inst<TaskSendInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskSendInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()
            || inst.value >= frame.registers.size()) {
          throw VmError("TASK_SEND operand out of range");
        }
        const bool blocking = opcode == Opcode::TaskSend || opcode == Opcode::TaskEmit;
        const bool outbound = opcode == Opcode::TaskEmit || opcode == Opcode::TaskTryEmit;
        const auto handle = endpoint(frame.registers[inst.task], outbound);
        const bool ok = send_message(handle, frame.registers[inst.value], blocking, outbound, &task) == SendOutcome::Ok;
        frame.registers[inst.dst] = make_bool(ok);
        break;
      }
      case Opcode::TaskReceive:
      case Opcode::TaskTryReceive:
      case Opcode::TaskRecv:
      case Opcode::TaskTryRecv: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_RECEIVE operand out of range");
        }
        const bool blocking = opcode == Opcode::TaskReceive || opcode == Opcode::TaskRecv;
        const bool outbound = opcode == Opcode::TaskRecv || opcode == Opcode::TaskTryRecv;
        const auto handle = endpoint(frame.registers[inst.task], !outbound);
        const auto result = receive_message(handle, blocking, outbound, &task);
        Handle value(heap_, result.value);
        frame.registers[inst.dst] = make_message_record(runtime, result.kind, value.get());
        break;
      }
      case Opcode::TaskCloseInput: {
        const TaskBinaryInst inst = read_inst<TaskBinaryInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(TaskBinaryInst);
        if (inst.dst >= frame.registers.size() || inst.task >= frame.registers.size()) {
          throw VmError("TASK_CLOSE_INPUT operand out of range");
        }
        close_input(endpoint(frame.registers[inst.task]));
        frame.registers[inst.dst] = make_unit();
        break;
      }
      case Opcode::Fail: {
        const auto message =
            read_inst<std::uint32_t>(frame.code->instructions, frame.pc);
        frame.pc += 4;
        if (message >= image.strings.size())
          throw VmError("FAIL message out of range");
        throw VmError(image.strings[message]);
      }
      case Opcode::TestType: {
        const auto inst =
            read_inst<MovInst>(frame.code->instructions, frame.pc);
        const auto kind =
            read_inst<std::uint8_t>(frame.code->instructions, frame.pc + 4);
        const auto layout =
            read_inst<std::uint32_t>(frame.code->instructions, frame.pc + 5);
        frame.pc += 9;
        if (inst.dst >= frame.registers.size() ||
            inst.src >= frame.registers.size())
          throw VmError("TEST_TYPE operand out of range");
        const auto value = frame.registers[inst.src];
        check_read(value);
        ObjectKind expected;
        switch (static_cast<RuntimeTypeKind>(kind)) {
          case RuntimeTypeKind::Int:
            expected = ObjectKind::Int;
            break;
          case RuntimeTypeKind::Float:
            expected = ObjectKind::Float;
            break;
          case RuntimeTypeKind::Double:
            expected = ObjectKind::Double;
            break;
          case RuntimeTypeKind::Bool:
            expected = ObjectKind::Bool;
            break;
          case RuntimeTypeKind::String:
            expected = ObjectKind::String;
            break;
          case RuntimeTypeKind::Unit:
            expected = ObjectKind::Unit;
            break;
          case RuntimeTypeKind::Record:
            expected = ObjectKind::Record;
            break;
          case RuntimeTypeKind::Tuple:
            expected = ObjectKind::Tuple;
            break;
          default:
            throw VmError("Invalid TEST_TYPE selector");
        }
        if (expected != ObjectKind::Record && layout != 0)
          throw VmError("Unexpected TEST_TYPE nominal id");
        bool matches = value && value->kind == expected;
        if (matches && expected == ObjectKind::Record) {
          const auto& record = static_cast<const RecordObj&>(*value);
          if (!record.type_obj || record.type_obj->kind != ObjectKind::Type)
            throw VmError("TEST_TYPE expects record metadata");
          matches =
              static_cast<const TypeObj&>(*record.type_obj).type_id == layout;
        }
        frame.registers[inst.dst] = make_bool(matches);
        break;
      }
      case Opcode::LoadTypeId: {
        const MovInst inst = read_inst<MovInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(MovInst);
        if (inst.dst >= frame.registers.size() || inst.src >= frame.registers.size()) {
          throw VmError("LOAD_TYPE_ID operand out of range");
        }
        const ObjPtr& record_obj = frame.registers[inst.src]; check_read(record_obj);
        if (!record_obj || record_obj->kind != ObjectKind::Record) {
          throw VmError("LOAD_TYPE_ID expects a record object");
        }
        const RecordObj& record = static_cast<const RecordObj&>(*record_obj);
        if (!record.type_obj || record.type_obj->kind != ObjectKind::Type) {
          throw VmError("LOAD_TYPE_ID expects record metadata");
        }
        frame.registers[inst.dst] = make_int(static_cast<std::int64_t>(static_cast<const TypeObj&>(*record.type_obj).type_id));
        break;
      }
      case Opcode::Mov: {
        const MovInst inst = read_inst<MovInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(MovInst);
        if (inst.dst >= frame.registers.size() || inst.src >= frame.registers.size()) {
          throw VmError("MOV operand out of range");
        }
        frame.registers[inst.dst] = frame.registers[inst.src];
        break;
      }
      case Opcode::CvtInt:
      case Opcode::CvtFloat:
      case Opcode::CvtDouble: {
        const MovInst inst = read_inst<MovInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(MovInst);
        if (inst.dst >= frame.registers.size() || inst.src >= frame.registers.size()) {
          throw VmError("CVT operand out of range");
        }
        const ObjPtr& src = frame.registers[inst.src];
        switch (opcode) {
          case Opcode::CvtInt:
            if (!src) {
              throw VmError("CVT_INT expects a numeric object");
            }
            if (src->kind == ObjectKind::Int) {
              frame.registers[inst.dst] = src;
            } else if (src->kind == ObjectKind::Float) {
              frame.registers[inst.dst] = make_int(static_cast<std::int64_t>(static_cast<const FloatObj&>(*src).value));
            } else if (src->kind == ObjectKind::Double) {
              frame.registers[inst.dst] = make_int(static_cast<std::int64_t>(static_cast<const DoubleObj&>(*src).value));
            } else {
              throw VmError("CVT_INT expects a numeric object");
            }
            break;
          case Opcode::CvtFloat:
            if (!src) {
              throw VmError("CVT_FLOAT expects a numeric object");
            }
            if (src->kind == ObjectKind::Int) {
              frame.registers[inst.dst] = make_float(static_cast<float>(static_cast<const IntObj&>(*src).value));
            } else if (src->kind == ObjectKind::Float) {
              frame.registers[inst.dst] = src;
            } else if (src->kind == ObjectKind::Double) {
              frame.registers[inst.dst] = make_float(static_cast<float>(static_cast<const DoubleObj&>(*src).value));
            } else {
              throw VmError("CVT_FLOAT expects a numeric object");
            }
            break;
          case Opcode::CvtDouble:
            if (!src) {
              throw VmError("CVT_DOUBLE expects a numeric object");
            }
            if (src->kind == ObjectKind::Int) {
              frame.registers[inst.dst] = make_double(static_cast<double>(static_cast<const IntObj&>(*src).value));
            } else if (src->kind == ObjectKind::Float) {
              frame.registers[inst.dst] = make_double(static_cast<double>(static_cast<const FloatObj&>(*src).value));
            } else if (src->kind == ObjectKind::Double) {
              frame.registers[inst.dst] = src;
            } else {
              throw VmError("CVT_DOUBLE expects a numeric object");
            }
            break;
          default:
            throw VmError("Unexpected conversion opcode");
        }
        break;
      }
      case Opcode::AllocCell: {
        const std::uint16_t dst = read_inst<std::uint16_t>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(std::uint16_t);
        if (dst >= frame.registers.size()) {
          throw VmError("ALLOC_CELL operand out of range");
        }
        frame.registers[dst] = make_cell();
        break;
      }
      case Opcode::LoadCell: {
        const std::uint16_t dst = read_u16(frame.code->instructions, frame.pc);
        const std::uint16_t cell = read_u16(frame.code->instructions, frame.pc + 2);
        frame.pc += 4;
        if (dst >= frame.registers.size() || cell >= frame.registers.size()) {
          throw VmError("LOAD_CELL operand out of range");
        }
        const ObjPtr& cell_obj = frame.registers[cell]; check_read(cell_obj);
        if (!cell_obj || cell_obj->kind != ObjectKind::Cell) {
          throw VmError("LOAD_CELL expects a cell object");
        }
        frame.registers[dst] = static_cast<const CellObj&>(*cell_obj).value;
        check_read(frame.registers[dst]);
        break;
      }
      case Opcode::StoreCell: {
        const std::uint16_t cell = read_u16(frame.code->instructions, frame.pc);
        const std::uint16_t src = read_u16(frame.code->instructions, frame.pc + 2);
        frame.pc += 4;
        if (cell >= frame.registers.size() || src >= frame.registers.size()) {
          throw VmError("STORE_CELL operand out of range");
        }
        const ObjPtr& cell_obj = frame.registers[cell]; check_read(cell_obj);
        if (!cell_obj || cell_obj->kind != ObjectKind::Cell) {
          throw VmError("STORE_CELL expects a cell object");
        }
        heap_.store(cell_obj, static_cast<CellObj&>(*cell_obj).value, frame.registers[src]);
        break;
      }
      case Opcode::BitNotI: {
        const MovInst inst = read_inst<MovInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(MovInst);
        if (inst.dst >= frame.registers.size() || inst.src >= frame.registers.size()) {
          throw VmError("BIT_NOT_I operand out of range");
        }
        frame.registers[inst.dst] = make_int(~expect_int(frame.registers[inst.src]));
        break;
      }
      case Opcode::Cmp: {
        const CmpKind kind = static_cast<CmpKind>(read_u8(frame.code->instructions, frame.pc));
        const std::uint16_t dst = read_u16(frame.code->instructions, frame.pc + 1);
        const std::uint16_t lhs_reg = read_u16(frame.code->instructions, frame.pc + 3);
        const std::uint16_t rhs_reg = read_u16(frame.code->instructions, frame.pc + 5);
        frame.pc += 7;
        if (dst >= frame.registers.size() || lhs_reg >= frame.registers.size() || rhs_reg >= frame.registers.size()) {
          throw VmError("CMP operand out of range");
        }

        const ObjPtr lhs = frame.registers[lhs_reg];
        check_read(lhs); check_read(frame.registers[rhs_reg]);
        const ObjPtr rhs = frame.registers[rhs_reg];
        bool result = false;
        if (kind != CmpKind::Lt && kind != CmpKind::Le && kind != CmpKind::Gt && kind != CmpKind::Ge
            && kind != CmpKind::Eq && kind != CmpKind::Ne) {
          throw VmError("Unknown CMP kind");
        }
        if (kind == CmpKind::Eq || kind == CmpKind::Ne) {
          bool equal = false;
          if (!lhs || !rhs) {
            equal = lhs == rhs;
          } else if (lhs->kind != rhs->kind) {
            equal = false;
          } else {
            switch (lhs->kind) {
              case ObjectKind::Int:
                equal = static_cast<const IntObj&>(*lhs).value == static_cast<const IntObj&>(*rhs).value;
                break;
              case ObjectKind::Float:
                equal = static_cast<const FloatObj&>(*lhs).value == static_cast<const FloatObj&>(*rhs).value;
                break;
              case ObjectKind::Double:
                equal = static_cast<const DoubleObj&>(*lhs).value == static_cast<const DoubleObj&>(*rhs).value;
                break;
              case ObjectKind::Bool:
                equal = static_cast<const BoolObj&>(*lhs).value == static_cast<const BoolObj&>(*rhs).value;
                break;
              case ObjectKind::String:
                equal = static_cast<const StringObj&>(*lhs).value == static_cast<const StringObj&>(*rhs).value;
                break;
              case ObjectKind::Unit:
                equal = true;
                break;
              case ObjectKind::Cell:
              case ObjectKind::Array:
              case ObjectKind::Tuple:
              case ObjectKind::Record:
              case ObjectKind::Tensor:
              case ObjectKind::TensorStorage:
              case ObjectKind::NativeHandle:
              case ObjectKind::AdGraph: case ObjectKind::AdScope: case ObjectKind::AdValue: case ObjectKind::AdNode:
              case ObjectKind::Function:
              case ObjectKind::Type:
              case ObjectKind::BuiltinFunction:
              case ObjectKind::ExternalFunction:
                equal = lhs == rhs;
                break;
            }
          }
          result = kind == CmpKind::Eq ? equal : !equal;
        } else {
          if (!lhs || !rhs || lhs->kind != rhs->kind) {
            throw VmError("CMP expects operands of the same numeric runtime type");
          }
          switch (lhs->kind) {
            case ObjectKind::Int: {
              const std::int64_t left = static_cast<const IntObj&>(*lhs).value;
              const std::int64_t right = static_cast<const IntObj&>(*rhs).value;
              result = kind == CmpKind::Lt ? left < right
                  : kind == CmpKind::Le ? left <= right
                  : kind == CmpKind::Gt ? left > right
                                        : left >= right;
              break;
            }
            case ObjectKind::Float: {
              const float left = static_cast<const FloatObj&>(*lhs).value;
              const float right = static_cast<const FloatObj&>(*rhs).value;
              result = kind == CmpKind::Lt ? left < right
                  : kind == CmpKind::Le ? left <= right
                  : kind == CmpKind::Gt ? left > right
                                        : left >= right;
              break;
            }
            case ObjectKind::Double: {
              const double left = static_cast<const DoubleObj&>(*lhs).value;
              const double right = static_cast<const DoubleObj&>(*rhs).value;
              result = kind == CmpKind::Lt ? left < right
                  : kind == CmpKind::Le ? left <= right
                  : kind == CmpKind::Gt ? left > right
                                        : left >= right;
              break;
            }
            default:
              throw VmError("CMP expects numeric operands for ordered comparison");
          }
        }
        frame.registers[dst] = make_bool(result);
        break;
      }
      case Opcode::AddI:
      case Opcode::SubI:
      case Opcode::MulI:
      case Opcode::DivI:
      case Opcode::ModI:
      case Opcode::BitAndI:
      case Opcode::BitOrI:
      case Opcode::BitXorI:
      case Opcode::ShlI:
      case Opcode::ShrI:
      case Opcode::AddF:
      case Opcode::SubF:
      case Opcode::MulF:
      case Opcode::DivF:
      case Opcode::AddD:
      case Opcode::SubD:
      case Opcode::MulD:
      case Opcode::DivD:
      case Opcode::AddS:
      case Opcode::AddAny:
      case Opcode::MulAny:
      case Opcode::FormatString: {
        const AbcInst inst = read_inst<AbcInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(AbcInst);
        if (inst.dst >= frame.registers.size() || inst.lhs >= frame.registers.size() || inst.rhs >= frame.registers.size()) {
          throw VmError("Arithmetic operand out of range");
        }
        const ObjPtr lhs = frame.registers[inst.lhs];
        check_read(lhs); check_read(frame.registers[inst.rhs]);
        const ObjPtr rhs = frame.registers[inst.rhs];
        switch (opcode) {
          case Opcode::AddI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            frame.registers[inst.dst] = make_int(left + right);
            break;
          }
          case Opcode::SubI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            frame.registers[inst.dst] = make_int(left - right);
            break;
          }
          case Opcode::MulI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            frame.registers[inst.dst] = make_int(left * right);
            break;
          }
          case Opcode::DivI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            if (right == 0) {
              throw VmError("Division by zero");
            }
            frame.registers[inst.dst] = make_int(left / right);
            break;
          }
          case Opcode::ModI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            if (right == 0) {
              throw VmError("Modulo by zero");
            }
            frame.registers[inst.dst] = make_int(left % right);
            break;
          }
          case Opcode::BitAndI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            frame.registers[inst.dst] = make_int(left & right);
            break;
          }
          case Opcode::BitOrI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            frame.registers[inst.dst] = make_int(left | right);
            break;
          }
          case Opcode::BitXorI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            frame.registers[inst.dst] = make_int(left ^ right);
            break;
          }
          case Opcode::ShlI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            if (right < 0 || right >= 64) {
              throw VmError("Shift count out of range");
            }
            frame.registers[inst.dst] = make_int(left << static_cast<int>(right));
            break;
          }
          case Opcode::ShrI: {
            const std::int64_t left = expect_int(lhs);
            const std::int64_t right = expect_int(rhs);
            if (right < 0 || right >= 64) {
              throw VmError("Shift count out of range");
            }
            frame.registers[inst.dst] = make_int(left >> static_cast<int>(right));
            break;
          }
          case Opcode::AddF: {
            frame.registers[inst.dst] = make_float(expect_float(lhs) + expect_float(rhs));
            break;
          }
          case Opcode::SubF: {
            frame.registers[inst.dst] = make_float(expect_float(lhs) - expect_float(rhs));
            break;
          }
          case Opcode::MulF: {
            frame.registers[inst.dst] = make_float(expect_float(lhs) * expect_float(rhs));
            break;
          }
          case Opcode::DivF: {
            const float right = expect_float(rhs);
            if (right == 0.0f) {
              throw VmError("Division by zero");
            }
            frame.registers[inst.dst] = make_float(expect_float(lhs) / right);
            break;
          }
          case Opcode::AddD: {
            frame.registers[inst.dst] = make_double(expect_double(lhs) + expect_double(rhs));
            break;
          }
          case Opcode::SubD: {
            frame.registers[inst.dst] = make_double(expect_double(lhs) - expect_double(rhs));
            break;
          }
          case Opcode::MulD: {
            frame.registers[inst.dst] = make_double(expect_double(lhs) * expect_double(rhs));
            break;
          }
          case Opcode::DivD: {
            const double right = expect_double(rhs);
            if (right == 0.0) {
              throw VmError("Division by zero");
            }
            frame.registers[inst.dst] = make_double(expect_double(lhs) / right);
            break;
          }
          case Opcode::AddS:
            frame.registers[inst.dst] = make_string(expect_string(lhs) + expect_string(rhs));
            break;
          case Opcode::AddAny:
            if (!lhs || !rhs) {
              throw VmError("ADD_ANY expects non-null operands");
            }
            if (lhs->kind != rhs->kind) {
              throw VmError("ADD_ANY expects operands of the same runtime type");
            }
            switch (lhs->kind) {
              case ObjectKind::Int:
                frame.registers[inst.dst] =
                    make_int(static_cast<const IntObj&>(*lhs).value + static_cast<const IntObj&>(*rhs).value);
                break;
              case ObjectKind::Float:
                frame.registers[inst.dst] =
                    make_float(static_cast<const FloatObj&>(*lhs).value + static_cast<const FloatObj&>(*rhs).value);
                break;
              case ObjectKind::Double:
                frame.registers[inst.dst] =
                    make_double(static_cast<const DoubleObj&>(*lhs).value + static_cast<const DoubleObj&>(*rhs).value);
                break;
              case ObjectKind::String:
                frame.registers[inst.dst] =
                    make_string(static_cast<const StringObj&>(*lhs).value + static_cast<const StringObj&>(*rhs).value);
                break;
              case ObjectKind::Bool:
              case ObjectKind::Unit:
              case ObjectKind::Type:
              case ObjectKind::Cell:
              case ObjectKind::Array:
              case ObjectKind::Tuple:
              case ObjectKind::Record:
              case ObjectKind::Tensor:
              case ObjectKind::TensorStorage:
              case ObjectKind::NativeHandle:
              case ObjectKind::AdGraph: case ObjectKind::AdScope: case ObjectKind::AdValue: case ObjectKind::AdNode:
              case ObjectKind::Function:
              case ObjectKind::BuiltinFunction:
              case ObjectKind::ExternalFunction:
                throw VmError("ADD_ANY does not support this runtime type");
            }
            break;
          case Opcode::MulAny:
            if (!lhs || !rhs) {
              throw VmError("MUL_ANY expects non-null operands");
            }
            if (lhs->kind != rhs->kind) {
              throw VmError("MUL_ANY expects operands of the same runtime type");
            }
            switch (lhs->kind) {
              case ObjectKind::Int:
                frame.registers[inst.dst] =
                    make_int(static_cast<const IntObj&>(*lhs).value * static_cast<const IntObj&>(*rhs).value);
                break;
              case ObjectKind::Float:
                frame.registers[inst.dst] =
                    make_float(static_cast<const FloatObj&>(*lhs).value * static_cast<const FloatObj&>(*rhs).value);
                break;
              case ObjectKind::Double:
                frame.registers[inst.dst] =
                    make_double(static_cast<const DoubleObj&>(*lhs).value * static_cast<const DoubleObj&>(*rhs).value);
                break;
              case ObjectKind::String:
              case ObjectKind::Bool:
              case ObjectKind::Unit:
              case ObjectKind::Type:
              case ObjectKind::Cell:
              case ObjectKind::Array:
              case ObjectKind::Tuple:
              case ObjectKind::Record:
              case ObjectKind::Tensor:
              case ObjectKind::TensorStorage:
              case ObjectKind::NativeHandle:
              case ObjectKind::AdGraph: case ObjectKind::AdScope: case ObjectKind::AdValue: case ObjectKind::AdNode:
              case ObjectKind::Function:
              case ObjectKind::BuiltinFunction:
              case ObjectKind::ExternalFunction:
                throw VmError("MUL_ANY does not support this runtime type");
            }
            break;
          case Opcode::FormatString:
            frame.registers[inst.dst] = make_string(format_percent_string(lhs, rhs));
            break;
          default:
            throw VmError("Unexpected opcode in arithmetic dispatch");
        }
        break;
      }
      case Opcode::Jmp: {
        const std::int32_t offset = read_i32(frame.code->instructions, frame.pc);
        frame.pc += 4;
        const std::int64_t next_pc = static_cast<std::int64_t>(frame.pc) + offset;
        if (next_pc < 0 || static_cast<std::size_t>(next_pc) > frame.code->instructions.size()) {
          throw VmError("Jump target out of range");
        }
        frame.pc = static_cast<std::size_t>(next_pc);
        break;
      }
      case Opcode::JmpIfFalse: {
        const std::uint16_t cond = read_u16(frame.code->instructions, frame.pc);
        const std::int32_t offset = read_i32(frame.code->instructions, frame.pc + 2);
        frame.pc += 6;
        if (cond >= frame.registers.size()) {
          throw VmError("JMP_IF_FALSE operand out of range");
        }
        if (!is_truthy(frame.registers[cond])) {
          const std::int64_t next_pc = static_cast<std::int64_t>(frame.pc) + offset;
          if (next_pc < 0 || static_cast<std::size_t>(next_pc) > frame.code->instructions.size()) {
            throw VmError("Conditional jump target out of range");
          }
          frame.pc = static_cast<std::size_t>(next_pc);
        }
        break;
      }
      case Opcode::Print: {
        const PrintInst inst = read_inst<PrintInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(PrintInst);
        if (inst.src >= frame.registers.size()) {
          throw VmError("PRINT operand out of range");
        }
        std::cout << object_to_string(frame.registers[inst.src]) << '\n';
        break;
      }
      case Opcode::LoadTrue: {
        const std::uint16_t dst = read_inst<std::uint16_t>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(std::uint16_t);
        if (dst >= frame.registers.size()) {
          throw VmError("LOAD_TRUE operand out of range");
        }
        frame.registers[dst] = make_bool(true);
        break;
      }
      case Opcode::LoadFalse: {
        const std::uint16_t dst = read_inst<std::uint16_t>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(std::uint16_t);
        if (dst >= frame.registers.size()) {
          throw VmError("LOAD_FALSE operand out of range");
        }
        frame.registers[dst] = make_bool(false);
        break;
      }
      case Opcode::LoadUnit: {
        const std::uint16_t dst = read_inst<std::uint16_t>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(std::uint16_t);
        if (dst >= frame.registers.size()) {
          throw VmError("LOAD_UNIT operand out of range");
        }
        frame.registers[dst] = make_unit();
        break;
      }
      case Opcode::MakeClosure: {
        const std::uint16_t dst = read_u16(frame.code->instructions, frame.pc);
        const std::uint32_t code_id = read_u32(frame.code->instructions, frame.pc + 2);
        const std::uint16_t capture_count = read_u16(frame.code->instructions, frame.pc + 6);
        frame.pc += k_make_closure_header_size;
        if (dst >= frame.registers.size()) {
          throw VmError("MAKE_CLOSURE operand out of range");
        }
        if (frame.pc + static_cast<std::size_t>(capture_count) * sizeof(std::uint16_t) > frame.code->instructions.size()) {
          throw VmError("MAKE_CLOSURE capture list truncated");
        }
        const CodeObject& closure_code = require_code(image, code_map, code_id);
        if (capture_count != closure_code.capture_count) {
          throw VmError("MAKE_CLOSURE capture count mismatch");
        }
        std::vector<ObjPtr> captures;
        captures.reserve(capture_count);
        for (std::uint16_t i = 0; i < capture_count; ++i) {
          const std::uint16_t capture_reg = read_u16(frame.code->instructions, frame.pc);
          frame.pc += sizeof(std::uint16_t);
          if (capture_reg >= frame.registers.size()) {
            throw VmError("MAKE_CLOSURE capture register out of range");
          }
          captures.push_back(frame.registers[capture_reg]);
        }
        frame.registers[dst] = make_function(code_id, std::move(captures));
        break;
      }
      case Opcode::MakeRecord: {
        const std::uint16_t dst = read_u16(frame.code->instructions, frame.pc);
        const std::uint32_t type_id = read_u32(frame.code->instructions, frame.pc + 2);
        const std::uint16_t field_count = read_u16(frame.code->instructions, frame.pc + 6);
        frame.pc += k_make_record_header_size;
        if (dst >= frame.registers.size()) {
          throw VmError("MAKE_RECORD operand out of range");
        }
        if (frame.pc + static_cast<std::size_t>(field_count) * sizeof(std::uint16_t) > frame.code->instructions.size()) {
          throw VmError("MAKE_RECORD field list truncated");
        }
        const RecordType& record_type = require_record_type(image, record_type_map, type_id);
        const auto& nominal=image.strings[record_type.name_sid];
        if (nominal == "__mod_std__task__Task" || nominal == "__mod_std__task__Context" || nominal == "std.task.Task" || nominal == "std.task.Context" || nominal == "__mod_std__task__Resource") throw VmError("Task endpoints are created only by the runtime");
        if (nominal=="__mod_std__autodiff__Tape" || nominal=="__mod_std__autodiff__Graph") throw VmError("autodiff capabilities are created only by record");
        if (field_count != record_type.field_name_sids.size()) {
          throw VmError("MAKE_RECORD field count mismatch");
        }
        std::vector<ObjPtr> fields;
        fields.reserve(field_count);
        for (std::uint16_t i = 0; i < field_count; ++i) {
          const std::uint16_t field_reg = read_u16(frame.code->instructions, frame.pc);
          frame.pc += sizeof(std::uint16_t);
          if (field_reg >= frame.registers.size()) {
            throw VmError("MAKE_RECORD field register out of range");
          }
          fields.push_back(frame.registers[field_reg]);
        }
        if (field_count == 0) {
          const auto index = static_cast<std::size_t>(&record_type - image.record_types.data());
          frame.registers[dst] = runtime.constructor_singletons.at(index);
        } else {
          const ObjPtr type_obj = make_runtime_record_type(metadata_space_, image, record_type);
          frame.registers[dst] = make_record(type_obj, std::move(fields));
          auto result = frame.registers[dst];
          auto& actual = static_cast<RecordObj&>(*result);
          if (!actual.fields.empty() && actual.fields[0] && actual.fields[0]->kind == ObjectKind::NativeHandle) {
            const auto native = actual.fields[0].load(); result->access = native->access;
            result->access_generation = native->access_generation;
            result->has_access.store(native->has_access.load(std::memory_order_relaxed),
                                     std::memory_order_release);
            result->frozen.store(true);
          }
        }
        break;
      }
      case Opcode::LoadField: {
        const LoadFieldInst inst = read_inst<LoadFieldInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(LoadFieldInst);
        if (inst.dst >= frame.registers.size() || inst.record >= frame.registers.size()) {
          throw VmError("LOAD_FIELD operand out of range");
        }
        const ObjPtr& record_obj = frame.registers[inst.record]; check_read(record_obj);
        // MLBC 1.3 also projects statically checked tuple components. The
        // instruction keeps its immediate field index and register layout.
        if (record_obj && record_obj->kind == ObjectKind::Tuple) {
          const auto& tuple = static_cast<const TupleObj&>(*record_obj);
          if (inst.field_index >= tuple.items.size()) {
            throw VmError("LOAD_FIELD tuple index out of range");
          }
          frame.registers[inst.dst] = tuple.items[inst.field_index];
          break;
        }
        if (!record_obj || record_obj->kind != ObjectKind::Record) {
          throw VmError("LOAD_FIELD expects a record object");
        }
        const RecordObj& record = static_cast<const RecordObj&>(*record_obj);
        if (!record.type_obj || record.type_obj->kind != ObjectKind::Type) {
          throw VmError("LOAD_FIELD expects record metadata");
        }
        const TypeObj& record_type = static_cast<const TypeObj&>(*record.type_obj);
        if (inst.field_index >= record.fields.size() || inst.field_index >= record_type.field_names.size()) {
          throw VmError("LOAD_FIELD field index out of range");
        }
        frame.registers[inst.dst] = record.fields[inst.field_index]; check_read(frame.registers[inst.dst]);
        break;
      }
      case Opcode::BindMethod: {
        const BindMethodInstHeader inst = read_inst<BindMethodInstHeader>(frame.code->instructions, frame.pc);
        frame.pc += k_bind_method_header_size;
        if (inst.dst >= frame.registers.size() || inst.recv >= frame.registers.size()) {
          throw VmError("BIND_METHOD operand out of range");
        }
        const ObjPtr receiver = frame.registers[inst.recv];
        // Compiler-internal reflection; CALL itself retains its exact-arity ABI.
        // Partial application and staged calls are emitted by the compiler.
        if (receiver && inst.method_name_sid < image.strings.size()
            && image.strings[inst.method_name_sid] == "__arity__" && inst.overload_key == 0
            && (receiver->kind == ObjectKind::Function
                || receiver->kind == ObjectKind::BuiltinFunction
                || receiver->kind == ObjectKind::ExternalFunction)) {
          std::uint32_t arity = 0;
          if (receiver->kind == ObjectKind::Function) {
            const auto& function = static_cast<const FunctionObj&>(*receiver);
            arity = require_code(image,code_map,function.code_id).param_count;
          } else if (receiver->kind == ObjectKind::ExternalFunction) {
            const auto& function = static_cast<const ExternalFunctionObj&>(*receiver);
            arity = external_modules_.function(function.module_runtime_id,function.function_index).arity;
          }
          // The current builtin methods (array/iterator operations) are nullary.
          frame.registers[inst.dst] = make_builtin_function(native_callable_arity,{make_int(arity)});
          break;
        }
        const ObjPtr type_obj = receiver_type_obj(receiver);
        if (!type_obj || type_obj->kind != ObjectKind::Type) {
          throw VmError("BIND_METHOD expects receiver metadata");
        }
        const TypeObj& receiver_type = static_cast<const TypeObj&>(*type_obj);
        const MethodEntry* method = find_method(receiver_type, inst.method_name_sid, inst.overload_key);
        if (method == nullptr) {
          throw VmError("BIND_METHOD target missing on receiver type");
        }
        frame.registers[inst.dst] = bind_method(receiver, *method);
        break;
      }
      case Opcode::StoreField: {
        const AbcInst inst = read_inst<AbcInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(AbcInst);
        if (inst.dst >= frame.registers.size() || inst.rhs >= frame.registers.size()) {
          throw VmError("STORE_FIELD operand out of range");
        }
        const ObjPtr& record_obj = frame.registers[inst.dst];
        if (!record_obj || record_obj->kind != ObjectKind::Record) {
          throw VmError("STORE_FIELD expects a record object");
        }
        RecordObj& record = static_cast<RecordObj&>(*record_obj);
        if (inst.lhs >= record.fields.size()) {
          throw VmError("STORE_FIELD field index out of range");
        }
        heap_.store(record_obj, record.fields[inst.lhs], frame.registers[inst.rhs]);
        break;
      }
      case Opcode::NewTensor: {
        const auto dst=read_u16(frame.code->instructions,frame.pc);
        const auto tag=read_u16(frame.code->instructions,frame.pc+2);
        const auto shape=read_u16(frame.code->instructions,frame.pc+4);
        const auto expected=read_u16(frame.code->instructions,frame.pc+6);
        const auto input=read_u16(frame.code->instructions,frame.pc+8);
        const auto mode=read_u16(frame.code->instructions,frame.pc+10);
        frame.pc+=12;
        if(dst>=frame.registers.size() || tag>=frame.registers.size() || shape>=frame.registers.size() || input>=frame.registers.size() || expected>=frame.registers.size()) throw VmError("NEW_TENSOR register out of range");
        const auto dimensions=frame.registers[shape];
        if(!dimensions || dimensions->kind!=ObjectKind::Array) throw VmError("Tensor shape must be Array[Int]");
        std::vector<std::int64_t> dims;
        for(std::size_t i=0;i<static_cast<ArrayObj*>(dimensions)->items.size();++i) {
          const auto value=static_cast<ArrayObj*>(dimensions)->items[i].load();
          if(!value || value->kind!=ObjectKind::Int) throw VmError("Tensor dimensions must be Int");
          dims.push_back(static_cast<IntObj*>(value)->value);
        }
        const auto pattern=frame.registers[expected];
        if(!pattern || pattern->kind!=ObjectKind::Array || static_cast<ArrayObj*>(pattern)->items.size()!=dims.size()) throw VmError("Tensor runtime shape rank mismatch");
        for(std::size_t i=0;i<dims.size();++i) {
          const auto value=static_cast<ArrayObj*>(pattern)->items[i].load();
          if(!value || value->kind!=ObjectKind::Int) throw VmError("Invalid Tensor shape descriptor");
          const auto fixed=static_cast<IntObj*>(value)->value;
          if(fixed < -1 || (fixed>=0 && fixed!=dims[i])) throw VmError("Tensor runtime shape does not match static dimensions");
        }
        frame.registers[dst]=tensor_construct(heap_,frame.registers[tag],dims,frame.registers[input],mode);
        break;
      }
      case Opcode::NewArray: {
        const NewArrayInst inst = read_inst<NewArrayInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(NewArrayInst);
        if (inst.dst >= frame.registers.size() || inst.size >= frame.registers.size()) {
          throw VmError("NEW_ARRAY operand out of range");
        }
        const std::int64_t size = expect_int(frame.registers[inst.size]);
        if (size < 0) {
          throw VmError("Array size cannot be negative");
        }
        std::vector<ObjPtr> items(static_cast<std::size_t>(size));
        ScopedRoots item_roots(heap_, items);
        for (std::int64_t i = 0; i < size; ++i) {
          items[static_cast<std::size_t>(i)] = make_default_value(static_cast<DefaultValueKind>(inst.default_kind));
        }
        frame.registers[inst.dst] = make_array(std::move(items));
        break;
      }
      case Opcode::ArrayGet: {
        const ArrayGetInst inst = read_inst<ArrayGetInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(ArrayGetInst);
        if (inst.dst >= frame.registers.size() || inst.array >= frame.registers.size() || inst.index >= frame.registers.size()) {
          throw VmError("ARRAY_GET operand out of range");
        }
        const ObjPtr& array_obj = frame.registers[inst.array];
        check_read(array_obj);
        if (!array_obj || array_obj->kind != ObjectKind::Array) {
          throw VmError("ARRAY_GET expects an array object");
        }
        const std::int64_t index = expect_int(frame.registers[inst.index]);
        const ArrayObj& array = static_cast<const ArrayObj&>(*array_obj);
        if (index < 0 || static_cast<std::size_t>(index) >= array.items.size()) {
          throw VmError("Array index out of range");
        }
        frame.registers[inst.dst] = array.items[static_cast<std::size_t>(index)]; check_read(frame.registers[inst.dst]);
        break;
      }
      case Opcode::ArraySet: {
        const ArraySetInst inst = read_inst<ArraySetInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(ArraySetInst);
        if (inst.array >= frame.registers.size() || inst.index >= frame.registers.size() || inst.src >= frame.registers.size()) {
          throw VmError("ARRAY_SET operand out of range");
        }
        const ObjPtr& array_obj = frame.registers[inst.array];
        check_read(array_obj);
        if (!array_obj || array_obj->kind != ObjectKind::Array) {
          throw VmError("ARRAY_SET expects an array object");
        }
        const std::int64_t index = expect_int(frame.registers[inst.index]);
        ArrayObj& array = static_cast<ArrayObj&>(*array_obj);
        if (index < 0 || static_cast<std::size_t>(index) >= array.items.size()) {
          throw VmError("Array index out of range");
        }
        heap_.store(array_obj, array.items[static_cast<std::size_t>(index)], frame.registers[inst.src]);
        break;
      }
      case Opcode::MakeArray: {
        const std::uint16_t dst = read_u16(frame.code->instructions, frame.pc);
        const std::uint16_t item_count = read_u16(frame.code->instructions, frame.pc + 2);
        frame.pc += k_make_array_header_size;
        if (dst >= frame.registers.size()) {
          throw VmError("MAKE_ARRAY operand out of range");
        }
        if (frame.pc + static_cast<std::size_t>(item_count) * sizeof(std::uint16_t) > frame.code->instructions.size()) {
          throw VmError("MAKE_ARRAY item list truncated");
        }
        std::vector<ObjPtr> items;
        items.reserve(item_count);
        for (std::uint16_t i = 0; i < item_count; ++i) {
          const std::uint16_t item_reg = read_u16(frame.code->instructions, frame.pc);
          frame.pc += sizeof(std::uint16_t);
          if (item_reg >= frame.registers.size()) {
            throw VmError("MAKE_ARRAY item register out of range");
          }
          items.push_back(frame.registers[item_reg]);
        }
        frame.registers[dst] = make_array(std::move(items));
        break;
      }
      case Opcode::MakeTuple: {
        const std::uint16_t dst = read_u16(frame.code->instructions, frame.pc);
        const std::uint16_t item_count = read_u16(frame.code->instructions, frame.pc + 2);
        frame.pc += k_make_tuple_header_size;
        if (dst >= frame.registers.size()) {
          throw VmError("MAKE_TUPLE operand out of range");
        }
        if (frame.pc + static_cast<std::size_t>(item_count) * sizeof(std::uint16_t) > frame.code->instructions.size()) {
          throw VmError("MAKE_TUPLE item list truncated");
        }
        std::vector<ObjPtr> items;
        items.reserve(item_count);
        for (std::uint16_t i = 0; i < item_count; ++i) {
          const std::uint16_t item_reg = read_u16(frame.code->instructions, frame.pc);
          frame.pc += sizeof(std::uint16_t);
          if (item_reg >= frame.registers.size()) {
            throw VmError("MAKE_TUPLE item register out of range");
          }
          items.push_back(frame.registers[item_reg]);
        }
        frame.registers[dst] = make_tuple(std::move(items));
        break;
      }
      case Opcode::Autodiff: {
        const auto dst=read_u16(frame.code->instructions,frame.pc),mode=read_u16(frame.code->instructions,frame.pc+2);
        const auto first=read_u16(frame.code->instructions,frame.pc+4),second=read_u16(frame.code->instructions,frame.pc+6); frame.pc+=8;
        if (dst>=frame.registers.size() || first>=frame.registers.size() || second>=frame.registers.size()) throw VmError("AUTODIFF operand out of range");
        if (mode!=0) { frame.registers[dst]=ad_dispatch(heap_,mode,frame.registers[first],frame.registers[second]); break; }
        Handle body(heap_,frame.registers[first]);
        if (!body.get() || body.get()->kind!=ObjectKind::Function) throw VmError("record expects a Mulang callback");
        const auto& closure=*static_cast<FunctionObj*>(body.get());
        const auto& callback=require_code(image,code_map,closure.code_id);
        if (callback.param_count!=1 || callback.capture_count!=closure.captures.size()) throw VmError("invalid recording callback signature");
        Handle scope(heap_,ad_begin(heap_));
        Frame continuation{&callback,0,std::vector<ObjPtr>(callback.register_count),dst};
        continuation.registers[0]=scope.get(); continuation.ad_scope=scope.get();
        const auto& rooted_closure=*static_cast<FunctionObj*>(body.get());
        for (size_t i=0;i<callback.capture_count;++i) continuation.registers[callback.param_count+i]=rooted_closure.captures[i];
        task.frames.push_back(std::move(continuation)); break;
      }
      case Opcode::Call: {
        const std::uint16_t dst = read_u16(frame.code->instructions, frame.pc);
        const std::uint16_t callee = read_u16(frame.code->instructions, frame.pc + 2);
        const std::uint16_t arg_count = read_u16(frame.code->instructions, frame.pc + 4);
        frame.pc += sizeof(CallInstHeader);
        if (dst >= frame.registers.size() || callee >= frame.registers.size()) {
          throw VmError("CALL operand out of range");
        }
        if (frame.pc + static_cast<std::size_t>(arg_count) * sizeof(std::uint16_t) > frame.code->instructions.size()) {
          throw VmError("CALL argument list truncated");
        }

        std::vector<ObjPtr> args;
        args.reserve(arg_count);
        for (std::uint16_t i = 0; i < arg_count; ++i) {
          const std::uint16_t arg_reg = read_u16(frame.code->instructions, frame.pc);
          frame.pc += sizeof(std::uint16_t);
          if (arg_reg >= frame.registers.size()) {
            throw VmError("CALL argument register out of range");
          }
          check_read(frame.registers[arg_reg]);
          args.push_back(frame.registers[arg_reg]);
        }

        const ObjPtr& callee_obj = frame.registers[callee];
        if (!callee_obj) {
          throw VmError("CALL expects a callable object at register " + std::to_string(callee) + " pc " + std::to_string(frame.pc));
        }
        if (callee_obj->kind == ObjectKind::Function) {
          const FunctionObj& closure = static_cast<const FunctionObj&>(*callee_obj);
          const std::uint32_t code_id = closure.code_id;
          const CodeObject& callee_code = require_code(image, code_map, code_id);
          if (arg_count != callee_code.param_count) {
            throw VmError("CALL argument count mismatch");
          }
          if (closure.captures.size() != callee_code.capture_count) {
            throw VmError("CALL closure capture count mismatch");
          }

          Frame callee_frame{&callee_code, 0, std::vector<ObjPtr>(callee_code.register_count), dst};
          for (std::uint16_t i = 0; i < arg_count; ++i) {
            callee_frame.registers[i] = args[i];
          }
          for (std::uint16_t i = 0; i < callee_code.capture_count; ++i) {
            callee_frame.registers[callee_code.param_count + i] = closure.captures[i];
          }
          task.frames.push_back(std::move(callee_frame));
        } else if (callee_obj->kind == ObjectKind::BuiltinFunction) {
          BuiltinFunctionObj& function = static_cast<BuiltinFunctionObj&>(*callee_obj);
          frame.registers[dst] = call_builtin(function, args);
        } else if (callee_obj->kind == ObjectKind::ExternalFunction) {
          ExternalFunctionObj& function = static_cast<ExternalFunctionObj&>(*callee_obj);
          NativeScope native(heap_);
          frame.registers[dst] = call_external(function, args);
          native.finish();
        } else {
          throw VmError("CALL expects a callable object at register " + std::to_string(callee) + " pc " + std::to_string(frame.pc));
        }
        break;
      }
      case Opcode::DeviceCall: {
        const std::uint16_t dst = read_u16(frame.code->instructions, frame.pc);
        const std::uint16_t kernel_index =
            read_u16(frame.code->instructions, frame.pc + 2);
        const std::uint16_t arg_count =
            read_u16(frame.code->instructions, frame.pc + 4);
        frame.pc += sizeof(DeviceCallInstHeader);
        if (dst >= frame.registers.size()) {
          throw VmError("DEVICE_CALL destination out of range");
        }
        if (frame.pc + static_cast<std::size_t>(arg_count) * sizeof(std::uint16_t) >
            frame.code->instructions.size()) {
          throw VmError("DEVICE_CALL argument list truncated");
        }
        std::vector<ObjPtr> arguments;
        arguments.reserve(arg_count);
        for (std::uint16_t i = 0; i < arg_count; ++i) {
          const std::uint16_t argument =
              read_u16(frame.code->instructions, frame.pc);
          frame.pc += sizeof(std::uint16_t);
          if (argument >= frame.registers.size()) {
            throw VmError("DEVICE_CALL argument out of range");
          }
          check_read(frame.registers[argument]);
          arguments.push_back(frame.registers[argument]);
        }
        frame.registers[dst] = invoke_device(kernel_index, arguments);
        break;
      }
      case Opcode::Return: {
        const ReturnInst inst = read_inst<ReturnInst>(frame.code->instructions, frame.pc);
        frame.pc += sizeof(ReturnInst);
        if (inst.src >= frame.registers.size()) {
          throw VmError("RETURN operand out of range");
        }
        Handle result(heap_,frame.registers[inst.src]);
        if (frame.ad_scope) {
          Handle g(heap_,ad_finish(heap_,frame.ad_scope,result.get()));
          const auto* type=find_record_type_by_name(image,"__mod_std__autodiff__Recording");
          if (!type) throw VmError("std.autodiff.Recording type is missing");
          const auto descriptor=make_runtime_record_type(metadata_space_,image,*type);
          result.set(make_record(descriptor,{g.get(),result.get()}));
        }
        if (task.frames.size() == 1) {
          return result.get();
        }
        const std::uint16_t return_dst = frame.return_dst;
        task.frames.pop_back();
        Frame& caller = task.frames.back();
        if (return_dst >= caller.registers.size()) {
          throw VmError("CALL destination out of range");
        }
        caller.registers[return_dst] = result.get();
        break;
      }
    }
  }

  return make_unit();
}

void VM::initialize_globals(Runtime& runtime) {
  const BytecodeImage& image = *runtime.image;
  runtime.globals.assign(image.globals.size(), nullptr);
  runtime.global_kinds.assign(image.globals.size(), GlobalSlotKind::Data);
  for (std::size_t i = 0; i < image.globals.size(); ++i) {
    const GlobalDefinition& global = image.globals[i];
    switch (global.init_kind) {
      case GlobalInitKind::Uninitialized:
        runtime.global_kinds[i] = GlobalSlotKind::Data;
        break;
      case GlobalInitKind::Const:
        runtime.global_kinds[i] = GlobalSlotKind::Data;
        if (global.init_ref >= image.consts.size()) throw VmError("Global const index out of range");
        runtime.globals[i] = materialize_const(heap_, image, image.consts[global.init_ref]);
        break;
      case GlobalInitKind::CodeObject:
        runtime.global_kinds[i] = GlobalSlotKind::Code;
        runtime.globals[i] = make_function(heap_, global.init_ref);
        break;
      case GlobalInitKind::ExternalFunction: {
        runtime.global_kinds[i] = GlobalSlotKind::External;
        if (global.init_ref >= image.external_functions.size()) {
          throw VmError("Global external function index out of range");
        }
        const ResolvedExternalFunction resolved =
            external_modules_.resolve(image, image.external_functions[global.init_ref]);
        runtime.globals[i] =
            make_external_function(heap_, resolved.module_runtime_id, resolved.function_index, resolved.display_name);
        break;
      }
    }
  }
}

void VM::begin(const BytecodeImage& image) {
  if (runtime_) throw std::logic_error("VM execution is already active");
  heap_.reset();
  metadata_space_.reset();
  auto runtime = std::make_unique<Runtime>();
  runtime->epoch = next_runtime_epoch.fetch_add(1);
  for (const auto& setting : {std::pair<const char*, std::size_t*>{"MULANG_RESOURCE_BYTES", &runtime->resources->max_bytes},
                             {"MULANG_RESOURCE_HANDLES", &runtime->resources->max_handles}}) {
    if (const auto* text = std::getenv(setting.first)) {
      char* end = nullptr; const auto count = std::strtoull(text, &end, 10);
      if (!*text || *text == '-' || *end || !count || count > INT64_MAX) throw VmError(std::string("Invalid ")+setting.first);
      *setting.second = count;
    }
  }
  if (const auto* text = std::getenv("MULANG_TASK_LIMIT")) {
    char* end = nullptr; const auto count = std::strtoull(text, &end, 10);
    if (!*text || *text == '-' || *end || count == 0 || count > 65536) throw VmError("Invalid MULANG_TASK_LIMIT");
    runtime->max_tasks = count;
  }
  runtime->image = &image;
  runtime->code_map.reserve(image.codes.size());
  for (const CodeObject& code : image.codes) runtime->code_map[code.code_id] = &code;
  runtime->record_type_map.reserve(image.record_types.size());
  for (const RecordType& type : image.record_types) runtime->record_type_map[type.type_id] = &type;
  initialize_globals(*runtime);
  runtime->constructor_singletons.assign(image.record_types.size(), nullptr);
  runtime->main_task = std::make_shared<Task>();
  runtime->main_task->id = 0;
  runtime->main_task->is_main = true;
  runtime_ = std::move(runtime);
  runtime_->main_access = std::make_unique<TaskAccessScope>(runtime_->epoch, 0);
  runtime_->main_session = std::make_unique<MutatorSession>(heap_, [this] {
    Runtime& current = *runtime_;
    return task_roots(current, *current.main_task);
  });
  for (std::size_t i = 0; i < image.record_types.size(); ++i) {
    const auto& type = image.record_types[i];
    if (type.field_name_sids.empty()) {
      const ObjPtr descriptor = make_runtime_record_type(metadata_space_, image, type);
      runtime_->constructor_singletons[i] = make_record(heap_, descriptor, {});
    }
  }
}

ObjPtr VM::run_main() {
  if (!runtime_) throw std::logic_error("VM execution is not active");
  Task& task = *runtime_->main_task;
  if (task.state.load() != TaskState::Running) throw std::logic_error("main task is not runnable");
  try {
    Handle result(heap_, run_code(*runtime_, task, runtime_->image->entry.entry_code_id, {}));
    finish_children(*runtime_, task);
    task.state.store(TaskState::Completed);
    return result.get();
  } catch (...) {
    finish_children(*runtime_, task);
    task.state.store(TaskState::Failed);
    throw;
  }
}

ObjPtr VM::execute(const BytecodeImage& image) {
  try {
    begin(image);
    Handle result(heap_, run_main());
    end();
    return result.get();
  } catch (...) {
    if (runtime_) {
      try {
        end();
      } catch (...) {
      }
    }
    throw;
  }
}

VM::TaskHandle VM::spawn(std::uint32_t code_id, ObjPtr initial) {
  if (!runtime_) throw std::logic_error("VM execution is not active");
  auto task = spawn_task(*runtime_, nullptr, code_id, initial, true);
  try {
    TaskHandle handle{task->id, runtime_->epoch,
        std::make_shared<RecordObj::Endpoint>(runtime_->epoch, task->id, 0, false, task->leases)};
    task->published.store(true);
    start_task(*task, true);
    return handle;
  } catch (...) { start_task(*task, false); throw; }
}

ObjPtr VM::copy_task_initial(ObjPtr value) {
  if (value == nullptr) return make_unit(heap_);
  std::size_t bytes = 0;
  return copy_message(value, bytes);
}

void VM::freeze_task_initial(ObjPtr value) {
  // Validate the complete graph before freezing anything. No GC allocation or
  // safepoint is allowed between this traversal and publication. Previously
  // shared aliases are already frozen; ordinary task inputs are isolated copies.
  std::vector<ObjPtr> graph{value};
  std::unordered_set<ObjPtr> seen;
  for (std::size_t i = 0; i < graph.size(); ++i) {
    auto object = graph[i];
    if (!object || !seen.insert(object).second) continue;
    switch (object->kind) {
      case ObjectKind::Int: case ObjectKind::Float: case ObjectKind::Double:
      case ObjectKind::Bool: case ObjectKind::Unit: case ObjectKind::String:
        break;
      case ObjectKind::Tensor:
        ad_check_transfer(heap_, object);
        break;
      case ObjectKind::Record:
        if (static_cast<RecordObj*>(object)->endpoint || static_cast<RecordObj*>(object)->capability)
          throw VmError("Unsupported shared payload: Task or Context");
        [[fallthrough]];
      case ObjectKind::Cell: case ObjectKind::Array: case ObjectKind::Tuple: {
        const auto refs = object->references();
        for (std::size_t j = 0; j < refs.size; ++j) graph.push_back(refs.data[j].load());
        break;
      }
      default: throw VmError("Unsupported shared payload: functions and capabilities cannot be shared");
    }
  }
  for (auto object : seen) {
    object->frozen.store(true);
    if (object->kind == ObjectKind::Tensor) {
      const auto storage = static_cast<TensorObj*>(object)->storage.load();
      static_cast<TensorStorageObj*>(storage)->buffer->frozen.store(true);
    }
  }
}

ObjPtr VM::make_task_record(Runtime& runtime, std::uint64_t id) {
  const RecordType* type = find_record_type_by_name(*runtime.image, "__mod_std__task__Task");
  if (!type) type = find_record_type_by_name(*runtime.image, "std.task.Task");
  const ObjPtr descriptor = type ? make_runtime_record_type(metadata_space_, *runtime.image, *type)
      : metadata_space_.make_record_type(0xffffffe0u, RuntimeKlassKind::Record, "std.task.Task", {"id"}, {});
  Handle value(heap_, make_int(heap_, static_cast<std::int64_t>(id)));
  auto result = make_record(heap_, descriptor, {value.get()});
  const auto task = find_task(runtime, id);
  static_cast<RecordObj*>(result)->endpoint = std::make_shared<RecordObj::Endpoint>(
      runtime.epoch, id, task->parent, false, task->leases);
  result->frozen.store(true);
  task->published.store(true);
  return result;
}
ObjPtr VM::make_task_context(Runtime& runtime, std::uint64_t id) {
  const RecordType* type = find_record_type_by_name(*runtime.image, "__mod_std__task__Context");
  if (!type) type = find_record_type_by_name(*runtime.image, "std.task.Context");
  const ObjPtr descriptor = type ? make_runtime_record_type(metadata_space_, *runtime.image, *type)
      : metadata_space_.make_record_type(0xffffffe1u, RuntimeKlassKind::Record, "std.task.Context", {"id"}, {});
  Handle value(heap_, make_int(heap_, static_cast<std::int64_t>(id)));
  auto result = make_record(heap_, descriptor, {value.get()});
  static_cast<RecordObj*>(result)->endpoint = std::make_shared<RecordObj::Endpoint>(runtime.epoch, id, id, true);
  result->frozen.store(true);
  return result;
}
std::uint64_t VM::task_id_of(Runtime& runtime, Task& caller, ObjPtr value, bool context) {
  if (!value || value->kind != ObjectKind::Record) throw VmError("InvalidTaskHandle: expected an opaque task endpoint");
  const auto& token = static_cast<const RecordObj&>(*value).endpoint;
  if (!token || token->released.load() || token->runtime != runtime.epoch || token->context != context)
    throw VmError("InvalidTaskHandle: forged, stale or wrong endpoint role");
  if (token->owner != caller.id || (context && token->task != caller.id))
    throw VmError("TaskAccessDenied: endpoint belongs to another task");
  return token->task;
}
void VM::validate_handle(TaskHandle handle) const {
  if (!runtime_) throw std::logic_error("VM execution is not active");
  if (handle.runtime != runtime_->epoch || !handle.lease ||
      handle.lease->released.load() || handle.lease->runtime != handle.runtime || handle.lease->task != handle.id)
    throw VmError("InvalidTaskHandle: forged or stale Runtime endpoint");
}

std::shared_ptr<VM::Task> VM::spawn_task(
    Runtime& runtime, Task* parent, std::uint32_t code_id, ObjPtr initial, bool copy_initial,
    const ChannelLimits& limits) {
  Handle source(heap_, initial);
  reap_tasks(runtime);
  const CodeObject& code = require_code(*runtime.image, runtime.code_map, code_id);
  if (code.param_count != 2) throw VmError("Task entry must take Context and initial");
  auto task = std::make_shared<Task>();
  task->code_id = code_id;
  task->parent = parent ? parent->id : 0;
  task->inbox = std::make_shared<Channel>();
  task->outbox = std::make_shared<Channel>();
  task->inbox->capacity = limits.inbox_capacity;
  task->outbox->capacity = limits.outbox_capacity;
  task->inbox->max_bytes = limits.max_queued_bytes;
  task->outbox->max_bytes = limits.max_queued_bytes;
  task->inbox->max_message_bytes = limits.max_message_bytes;
  task->outbox->max_message_bytes = limits.max_message_bytes;
  if (!copy_initial) source.set(make_resource(runtime, parent ? *parent : *runtime.main_task, source.get(), true));
  task->unwrap_initial = !copy_initial;
  task->start_moves = source.get() ? resource_moves(source.get()) : std::vector<std::shared_ptr<Capability>>{};
  task->initial = copy_task_initial(source.get());
  {
    std::lock_guard<std::mutex> lock(runtime.tasks_mutex);
    if (runtime.closing) throw VmError("Cannot spawn a task while the runtime is closing");
    if (runtime.active_tasks >= runtime.max_tasks) throw VmError("TaskLimitExceeded: too many active tasks");
    task->id = runtime.next_task_id++;
    runtime.tasks[task->id] = task;
    if (parent) parent->children.push_back(task->id);
    ++runtime.active_tasks;
  }
  {
    std::lock_guard<std::mutex> lock(runtime.pending_mutex);
    runtime.pending_roots.push_back(&task->initial);
  }
  try {
    std::lock_guard<std::mutex> join_lock(task->join_mutex);
    task->thread = std::thread([this, &runtime, task] {
      { std::unique_lock<std::mutex> lock(task->start_mutex);
        task->start_changed.wait(lock, [&] { return task->ready; }); }
      TaskState state = TaskState::Completed;
      std::string error_message, error_kind;
      try {
        MutatorSession session(heap_, [this, &runtime, task] {
          return task_roots(runtime, *task);
        });
        try {
          ObjPtr context = make_task_context(runtime, task->id);
          ObjPtr initial_value;
          { std::lock_guard<std::mutex> lock(runtime.pending_mutex); initial_value = task->initial; }
          Handle ctx(heap_, context);
          Handle init(heap_, initial_value);
          if (task->unwrap_initial) init.set(resource_get(init.get()));
          (void)run_code(runtime, *task, task->code_id, {ctx.get(), init.get()});
        } catch (const TaskCancelled&) { state = TaskState::Cancelled; }
          catch (const TaskFailure& failure) {
            state = TaskState::Failed; error_message = failure.message; error_kind = failure.kind;
          } catch (const std::exception& error) {
            state = TaskState::Failed; error_message = error.what();
          }
        finish_children(runtime, *task);
        // Remove unused input while still registered. GC roots must never
        // point into a deque being destroyed by an already detached thread.
        { std::lock_guard<std::mutex> lock(task->inbox->mutex);
          task->inbox->closed = true;
          for (const auto& entry : task->inbox->messages) discard_resources(entry.value);
          task->inbox->messages.clear(); task->inbox->bytes = 0; }
        finish_resources(runtime, task->id);
        { std::lock_guard<std::mutex> lock(runtime.pending_mutex);
          auto& pending = runtime.pending_roots;
          pending.erase(std::remove(pending.begin(), pending.end(), &task->initial), pending.end());
          task->initial = nullptr; }
        task->frames.clear();
      } catch (const std::exception& error) {
        state = TaskState::Failed; error_message = error.what();
      }
      // Terminal state means the mutator has detached. A joiner can then use
      // std::thread::join without blocking a safepoint needed by this task.
      finalize_task(runtime, *task, state, error_message, error_kind);
    });
  } catch (...) {
    {
      std::lock_guard<std::mutex> lock(runtime.pending_mutex);
      auto& pending = runtime.pending_roots;
      pending.erase(std::remove(pending.begin(), pending.end(), &task->initial), pending.end());
      task->initial = nullptr;
    }
    std::lock_guard<std::mutex> lock(runtime.tasks_mutex);
    runtime.tasks.erase(task->id);
    if (parent) {
      auto& children = parent->children;
      children.erase(std::remove(children.begin(), children.end(), task->id), children.end());
    }
    --runtime.active_tasks;
    throw;
  }
  return task;
}

void VM::start_task(Task& task, bool publish) {
  if (publish) {
    const auto parent = task.parent == 0 ? runtime_->main_task : find_task(*runtime_, task.parent);
    if (parent && parent->cancel_requested.load(std::memory_order_acquire)) throw TaskCancelled{};
    commit_resources(task.start_moves, task.id);
  } else task.cancel_requested.store(true);
  task.start_moves.clear();
  { std::lock_guard<std::mutex> lock(task.start_mutex); task.ready = true; }
  task.start_changed.notify_all();
  if (!publish) { join_thread(task); task.published.store(true); }
}

void VM::release_task(Runtime& runtime, TaskHandle handle) {
  validate_handle(handle);
  auto task = find_task(runtime, handle.id);
  if (!task) throw VmError("InvalidTaskHandle: released task");
  task->cancel_requested.store(true); close_channel(*task->inbox); task->outbox->changed.notify_all();
  join_thread(*task);
  for (auto* channel : {task->inbox.get(), task->outbox.get()}) {
    std::lock_guard<std::mutex> lock(channel->mutex);
    for (const auto& entry : channel->messages) discard_resources(entry.value);
    channel->messages.clear(); channel->bytes = 0;
  }
  handle.lease->release();
  reap_tasks(runtime);
}

void VM::finalize_task(Runtime& runtime, Task& task, TaskState state, const std::string& error, const std::string& error_kind) {
  close_channel(*task.inbox);
  close_channel(*task.outbox);
  {
    std::scoped_lock lock(runtime.tasks_mutex, task.mutex);
    task.error = error;
    task.error_kind = error_kind;
    --runtime.active_tasks;
    task.state.store(state);
  }
  task.done.notify_all();
}

void VM::finish_children(Runtime& runtime, Task& parent) {
  std::vector<std::shared_ptr<Task>> children;
  { std::lock_guard<std::mutex> lock(runtime.tasks_mutex);
    for (auto id : parent.children) {
      const auto found = runtime.tasks.find(id);
      if (found != runtime.tasks.end()) children.push_back(found->second);
    }
  }
  for (const auto& child : children) {
    child->cancel_requested.store(true);
    close_channel(*child->inbox);
    child->outbox->changed.notify_all();
  }
  // Cleanup ignores the parent's cancellation flag, but continues polling GC.
  for (const auto& child : children) join_thread(*child);
}
void VM::reap_tasks(Runtime& runtime) {
  std::vector<std::shared_ptr<Task>> completed;
  { std::lock_guard<std::mutex> lock(runtime.tasks_mutex);
    for (const auto& entry : runtime.tasks) {
      const auto& task = entry.second;
      if (task->published.load() && task->state.load() != TaskState::Running && task->leases->load() == 0)
        completed.push_back(task);
    }
  }
  for (const auto& task : completed) {
    join_thread(*task);
    std::lock_guard<std::mutex> lock(runtime.tasks_mutex);
    if (task->leases->load() == 0) {
      for (auto* channel : {task->inbox.get(), task->outbox.get()}) {
        std::lock_guard<std::mutex> channel_lock(channel->mutex);
        for (const auto& entry : channel->messages) discard_resources(entry.value);
        channel->messages.clear(); channel->bytes = 0;
      }
      { std::lock_guard<std::mutex> pending_lock(runtime.pending_mutex);
        auto& pending = runtime.pending_roots;
        pending.erase(std::remove(pending.begin(), pending.end(), &task->initial), pending.end()); }
      auto parent = task->parent == 0 ? runtime.main_task :
          (runtime.tasks.count(task->parent) ? runtime.tasks.at(task->parent) : nullptr);
      if (parent) {
        auto& children = parent->children;
        children.erase(std::remove(children.begin(), children.end(), task->id), children.end());
      }
      runtime.tasks.erase(task->id);
    }
  }
}

void VM::append_pending_roots(Runtime& runtime, std::vector<ObjPtr*>& roots) {
  std::lock_guard<std::mutex> lock(runtime.pending_mutex);
  roots.insert(roots.end(), runtime.pending_roots.begin(), runtime.pending_roots.end());
}

void VM::append_channel_roots(Runtime& runtime, std::vector<ObjPtr*>& roots) {
  std::vector<std::shared_ptr<Task>> tasks;
  {
    std::lock_guard<std::mutex> lock(runtime.tasks_mutex);
    tasks.reserve(runtime.tasks.size());
    for (const auto& entry : runtime.tasks) tasks.push_back(entry.second);
  }
  for (const auto& task : tasks) {
    for (Channel* channel : {task->inbox.get(), task->outbox.get()}) {
      if (channel == nullptr) continue;
      std::lock_guard<std::mutex> lock(channel->mutex);
      for (auto& entry : channel->messages) roots.push_back(&entry.value);
    }
  }
}

std::vector<ObjPtr*> VM::task_roots(Runtime& runtime, Task& task) {
  std::vector<ObjPtr*> roots = collect_roots(runtime.globals, task.frames);
  for (ObjPtr& singleton : runtime.constructor_singletons) roots.push_back(&singleton);
  append_pending_roots(runtime, roots);
  append_channel_roots(runtime, roots);
  return roots;
}

std::shared_ptr<VM::Task> VM::find_task(Runtime& runtime, std::uint64_t id) {
  std::lock_guard<std::mutex> lock(runtime.tasks_mutex);
  const auto it = runtime.tasks.find(id);
  return it == runtime.tasks.end() ? nullptr : it->second;
}

void VM::join_thread(Task& task, Task* caller) {
  if (caller == &task) throw VmError("A task cannot join itself");
  std::unique_lock<std::mutex> wait_lock(task.mutex);
  while (task.state.load() == TaskState::Running) {
    wait_lock.unlock();
    if (caller != nullptr && caller->cancel_requested.load(std::memory_order_acquire)) {
      throw TaskCancelled{};
    }
    // Every joiner must keep polling; none owns the join mutex while the
    // target is still attached to the GC runtime.
    heap_.poll();
    wait_lock.lock();
    // Older TSan runtimes do not intercept the steady-clock timed wait used
    // by libstdc++'s wait_for. Use the portable condition-variable wait here.
    if (task.done.wait_until(wait_lock, std::chrono::system_clock::now() + std::chrono::milliseconds(2),
                           [&] { return task.state.load() != TaskState::Running; })) {
      break;
    }
  }
  wait_lock.unlock();
  std::lock_guard<std::mutex> join_lock(task.join_mutex);
  if (task.thread.joinable()) task.thread.join();
}

VM::TaskResult VM::join(TaskHandle handle) {
  validate_handle(handle);
  if (!runtime_) throw std::logic_error("VM execution is not active");
  return join_task(*runtime_, handle, nullptr);
}

VM::TaskResult VM::join_task(Runtime& runtime, TaskHandle handle, Task* caller) {
  auto task = find_task(runtime, handle.id);
  if (task == nullptr) throw VmError("Unknown task handle");
  join_thread(*task, caller);
  TaskResult result;
  {
    std::lock_guard<std::mutex> lock(task->mutex);
    switch (task->state.load()) {
      case TaskState::Completed: result.status = TaskStatus::Completed; break;
      case TaskState::Cancelled: result.status = TaskStatus::Cancelled; break;
      case TaskState::Failed: result.status = TaskStatus::Failed; break;
      case TaskState::Running: throw VmError("Task did not finish");
    }
    result.error = task->error;
    result.error_kind = task->error_kind;
  }
  return result;
}

std::string VM::task_error(TaskHandle handle) {
  validate_handle(handle);
  if (!runtime_) throw std::logic_error("VM execution is not active");
  auto task = find_task(*runtime_, handle.id);
  if (task == nullptr) throw VmError("Unknown task handle");
  std::lock_guard<std::mutex> lock(task->mutex);
  return task->error;
}

void VM::cancel(TaskHandle handle) {
  validate_handle(handle);
  if (!runtime_) throw std::logic_error("VM execution is not active");
  auto task = find_task(*runtime_, handle.id);
  if (task == nullptr) throw VmError("Unknown task handle");
  task->cancel_requested.store(true, std::memory_order_release);
  if (task->inbox) close_channel(*task->inbox);
}

bool VM::cancelled(TaskHandle handle) {
  validate_handle(handle);
  if (!runtime_) return false;
  auto task = find_task(*runtime_, handle.id);
  return task != nullptr && task->cancel_requested.load(std::memory_order_acquire);
}

bool VM::send(TaskHandle handle, ObjPtr value, bool blocking) {
  return send_message(handle, value, blocking, false, nullptr) == SendOutcome::Ok;
}

bool VM::emit(TaskHandle handle, ObjPtr value, bool blocking) {
  return send_message(handle, value, blocking, true, nullptr) == SendOutcome::Ok;
}

VM::MessageResult VM::receive(TaskHandle handle, bool blocking) {
  return receive_message(handle, blocking, false, nullptr);
}

VM::MessageResult VM::recv(TaskHandle handle, bool blocking) {
  return receive_message(handle, blocking, true, nullptr);
}

VM::SendOutcome VM::send_message(TaskHandle handle, ObjPtr value, bool blocking, bool outbound, Task* caller) {
  validate_handle(handle);
  if (!runtime_) throw std::logic_error("VM execution is not active");
  auto task = find_task(*runtime_, handle.id);
  if (task == nullptr) throw VmError("Unknown task handle");
  const auto& channel = outbound ? task->outbox : task->inbox;
  if (!channel) throw VmError("Unknown task handle");
  return channel_send(*task, *channel, value, blocking, caller);
}

VM::MessageResult VM::receive_message(TaskHandle handle, bool blocking, bool outbound, Task* caller) {
  validate_handle(handle);
  if (!runtime_) throw std::logic_error("VM execution is not active");
  auto task = find_task(*runtime_, handle.id);
  if (task == nullptr) throw VmError("Unknown task handle");
  const auto& channel = outbound ? task->outbox : task->inbox;
  if (!channel) throw VmError("Unknown task handle");
  return channel_receive(*task, *channel, blocking, caller);
}

void VM::close_input(TaskHandle handle) {
  validate_handle(handle);
  if (!runtime_) throw std::logic_error("VM execution is not active");
  auto task = find_task(*runtime_, handle.id);
  if (task == nullptr || !task->inbox) throw VmError("Unknown task handle");
  close_channel(*task->inbox);
}

void VM::close_channel(Channel& channel) {
  std::lock_guard<std::mutex> lock(channel.mutex);
  channel.closed = true;
  channel.changed.notify_all();
}

VM::SendOutcome VM::channel_send(Task& task, Channel& channel, ObjPtr value, bool blocking, Task* caller) {
  Handle source(heap_, value);
  if (caller && caller->cancel_requested.load(std::memory_order_acquire)) throw TaskCancelled{};
  {
    std::lock_guard<std::mutex> lock(channel.mutex);
    if (channel.closed) return SendOutcome::Closed;
    if (task.cancel_requested.load(std::memory_order_acquire)) return SendOutcome::Cancelled;
  }
  const auto limit = std::min(channel.max_message_bytes, channel.max_bytes);
  const auto bytes = message_size(source.get(), limit);
  const auto moves = resource_moves(source.get());
  std::unique_lock<std::mutex> lock(channel.mutex);
  auto available = [&] {
    return channel.messages.size() + channel.reserved < channel.capacity &&
        bytes <= channel.max_bytes - channel.bytes - channel.reserved_bytes;
  };
  for (;;) {
    if (caller && caller->cancel_requested.load(std::memory_order_acquire)) throw TaskCancelled{};
    if (channel.closed) return SendOutcome::Closed;
    if (task.cancel_requested.load(std::memory_order_acquire)) return SendOutcome::Cancelled;
    if (available()) break;
    if (!blocking) return SendOutcome::WouldBlock;
    lock.unlock();
    heap_.poll();
    lock.lock();
    channel.changed.wait_until(lock, std::chrono::system_clock::now() + std::chrono::milliseconds(2), [&] {
      return channel.closed || available();
    });
  }
  // Reserve before allocating. Concurrent senders and in-flight copies count
  // against both limits; a full nonblocking send never makes a snapshot.
  ++channel.reserved;
  channel.reserved_bytes += bytes;
  lock.unlock();
  Handle copy(heap_);
  try {
    std::size_t copied_bytes = 0;
    copy.set(copy_message(source.get(), copied_bytes, limit));
  } catch (...) {
    lock.lock();
    --channel.reserved; channel.reserved_bytes -= bytes;
    channel.changed.notify_all();
    throw;
  }
  lock.lock();
  --channel.reserved; channel.reserved_bytes -= bytes;
  channel.changed.notify_all();
  if (caller && caller->cancel_requested.load(std::memory_order_acquire)) throw TaskCancelled{};
  if (channel.closed) return SendOutcome::Closed;
  if (task.cancel_requested.load(std::memory_order_acquire)) return SendOutcome::Cancelled;
  channel.messages.push_back(Channel::Entry{copy.get(), bytes});
  try { commit_resources(moves, &channel == task.inbox.get() ? task.id : task.parent); }
  catch (...) { channel.messages.pop_back(); throw; }
  channel.bytes += bytes;
  return SendOutcome::Ok;
}

VM::MessageResult VM::channel_receive(Task& task, Channel& channel, bool blocking, Task* caller) {
  std::unique_lock<std::mutex> lock(channel.mutex);
  for (;;) {
    if (caller && caller->cancel_requested.load(std::memory_order_acquire)) throw TaskCancelled{};
    if (!channel.messages.empty()) {
      Channel::Entry entry = std::move(channel.messages.front());
      channel.messages.pop_front();
      channel.bytes -= entry.bytes;
      lock.unlock();
      channel.changed.notify_all();
      MessageResult result;
      result.kind = MessageResult::Kind::Message;
      result.value = entry.value;
      return result;
    }
    if (channel.closed) {
      MessageResult result;
      result.kind = MessageResult::Kind::Closed;
      return result;
    }
    if (task.cancel_requested.load(std::memory_order_acquire)) {
      MessageResult result;
      result.kind = MessageResult::Kind::Cancelled;
      return result;
    }
    if (!blocking) {
      MessageResult result;
      result.kind = MessageResult::Kind::Empty;
      return result;
    }
    lock.unlock();
    heap_.poll();
    lock.lock();
    channel.changed.wait_until(lock, std::chrono::system_clock::now() + std::chrono::milliseconds(2), [&] {
      return !channel.messages.empty() || channel.closed;
    });
  }
}

ObjPtr VM::make_empty_payload(Runtime& runtime) {
  const RecordType* type = find_record_type_by_name(*runtime.image, "__mod_std__task__Payload");
  if (type == nullptr) type = find_record_type_by_name(*runtime.image, "std.task.Payload");
  if (type == nullptr) throw VmError("std.task.Payload type is missing");
  Handle left(heap_, make_array(heap_, std::vector<ObjPtr>{}));
  Handle right(heap_, make_array(heap_, std::vector<ObjPtr>{}));
  std::vector<ObjPtr> fields{left.get(), right.get()};
  return make_record(heap_, make_runtime_record_type(metadata_space_, *runtime.image, *type), std::move(fields));
}

ObjPtr VM::make_message_record(Runtime& runtime, MessageResult::Kind kind, ObjPtr value) {
  Handle payload(heap_, kind == MessageResult::Kind::Message ? value : make_empty_payload(runtime));
  const RecordType* type = find_record_type_by_name(*runtime.image, "__mod_std__task__Message");
  if (type == nullptr) type = find_record_type_by_name(*runtime.image, "std.task.Message");
  if (type == nullptr) throw VmError("std.task.Message type is missing");
  int code = 1;
  if (kind == MessageResult::Kind::Message) code = 0;
  if (kind == MessageResult::Kind::Closed) code = 2;
  if (kind == MessageResult::Kind::Cancelled) code = 3;
  Handle kind_code(heap_, make_int(heap_, code));
  std::vector<ObjPtr> fields{payload.get(), kind_code.get()};
  return make_record(heap_, make_runtime_record_type(metadata_space_, *runtime.image, *type), std::move(fields));
}

ObjPtr VM::make_task_variant(Runtime& runtime, const std::string& name, std::vector<ObjPtr> fields) {
  const RecordType* type = find_record_type_by_name(*runtime.image, "__mod_std__task__" + name);
  if (type == nullptr) type = find_record_type_by_name(*runtime.image, "std.task." + name);
  if (type == nullptr) {
    for (const RecordType& candidate : runtime.image->record_types) {
      const std::string& candidate_name = runtime.image->strings[candidate.name_sid];
      if (candidate_name == name) { type = &candidate; break; }
    }
  }
  if (type == nullptr) throw VmError("std.task result type is missing: " + name);
  if (fields.empty()) {
    const auto index = static_cast<std::size_t>(type - runtime.image->record_types.data());
    return runtime.constructor_singletons.at(index);
  }
  return make_record(heap_, make_runtime_record_type(metadata_space_, *runtime.image, *type), std::move(fields));
}

ObjPtr VM::make_task_error(Runtime& runtime, const std::string& kind, const std::string& message) {
  const RecordType* type = find_record_type_by_name(*runtime.image, "__mod_std__task__TaskError");
  if (type == nullptr) type = find_record_type_by_name(*runtime.image, "std.task.TaskError");
  if (type == nullptr) throw VmError("std.task.TaskError type is missing");
  Handle kind_value(heap_, make_string(heap_, kind));
  Handle message_value(heap_, make_string(heap_, message));
  return make_record(heap_, make_runtime_record_type(metadata_space_, *runtime.image, *type), {kind_value.get(), message_value.get()});
}

ObjPtr VM::make_join_result(Runtime& runtime, const TaskResult& result) {
  if (result.status == TaskStatus::Completed) return make_task_variant(runtime, "TaskCompleted", {});
  if (result.status == TaskStatus::Cancelled) return make_task_variant(runtime, "TaskCancelled", {});
  const std::string kind = result.error_kind.empty() ? "TaskFailed" : result.error_kind;
  return make_task_variant(runtime, "TaskFailed", {make_task_error(runtime, kind, result.error)});
}

ChannelLimits VM::channel_limits(Runtime& runtime, ObjPtr options) {
  (void)runtime;
  ChannelLimits limits;
  if (options == nullptr) return limits;
  if (options->kind != ObjectKind::Record) throw VmError("TaskOptions must be a record");
  const auto& record = static_cast<const RecordObj&>(*options);
  if (!record.type_obj || record.type_obj->kind != ObjectKind::Type) {
    throw VmError("TaskOptions has no type metadata");
  }
  const auto& type = static_cast<const TypeObj&>(*record.type_obj);
  auto value = [&](const std::string& name, std::size_t fallback) -> std::size_t {
    for (std::size_t i = 0; i < type.field_names.size() && i < record.fields.size(); ++i) {
      if (type.field_names[i] != name) continue;
      const ObjPtr field = record.fields[i].load();
      if (!field || field->kind != ObjectKind::Int) throw VmError("TaskOptions fields must be Int");
      const auto number = static_cast<const IntObj&>(*field).value;
      if (number <= 0) throw VmError("TaskOptions limits must be positive");
      return static_cast<std::size_t>(number);
    }
    return fallback;
  };
  limits.inbox_capacity = value("inbox_capacity", limits.inbox_capacity);
  limits.outbox_capacity = value("outbox_capacity", limits.outbox_capacity);
  limits.max_message_bytes = value("max_message_bytes", limits.max_message_bytes);
  limits.max_queued_bytes = value("max_queued_bytes", limits.max_queued_bytes);
  return limits;
}

std::size_t VM::message_size(ObjPtr value, std::size_t limit) {
  if (!value) throw VmError("Message value is null");
  std::size_t bytes = 0;
  std::vector<ObjPtr> graph{value};
  std::unordered_set<ObjPtr> seen;
  for (std::size_t i = 0; i < graph.size(); ++i) {
    const auto source = graph[i];
    if (!source || !seen.insert(source).second) continue;
    check_read(source);
    if (seen.size() > 65536) throw VmError("MessageTooLarge: too many objects");
    std::size_t size = source->heap_size();
    switch (source->kind) {
      case ObjectKind::Tensor: {
        ad_check_transfer(heap_, source);
        const auto count = tensor_elements(static_cast<TensorObj*>(source)->dims);
        const auto storage = static_cast<TensorObj*>(source)->storage.load();
        const auto width = dtype_info(static_cast<TensorStorageObj*>(storage)->dtype).bytes;
        if (count > limit / width) throw VmError("MessageTooLarge: byte budget exceeded");
        size += count * width + sizeof(TensorStorageObj);
        break;
      }
      case ObjectKind::Record: {
        const auto& record = static_cast<RecordObj&>(*source);
        if (record.capability) {
          check_capability(*record.capability);
          if (!record.capability->state->shared.load() && !record.capability->moving)
            throw VmError("ResourceMoveRequired: unique resources require task.move");
          break;
        }
        if (record.endpoint) throw VmError("Unsupported message payload: Task or Context");
        if (!record.type_obj || record.type_obj->kind != ObjectKind::Type)
          throw VmError("Unsupported message payload: invalid record");
        const auto& name = static_cast<TypeObj*>(record.type_obj)->type_name;
        if (name == "__mod_std__task__Task" || name == "std.task.Task" ||
            name == "__mod_std__task__Context" || name == "std.task.Context")
          throw VmError("Unsupported message payload: Task or Context");
        [[fallthrough]];
      }
      case ObjectKind::Cell: case ObjectKind::Array: case ObjectKind::Tuple: {
        const auto refs = source->references();
        for (std::size_t j = 0; j < refs.size; ++j) graph.push_back(refs.data[j].load());
        break;
      }
      case ObjectKind::String: case ObjectKind::Int: case ObjectKind::Float:
      case ObjectKind::Double: case ObjectKind::Bool: case ObjectKind::Unit:
        break;
      default: throw VmError("Unsupported message payload");
    }
    if (size > limit || bytes > limit - size) throw VmError("MessageTooLarge: byte budget exceeded");
    bytes += size;
  }
  return bytes;
}

ObjPtr VM::copy_message(ObjPtr value, std::size_t& bytes, std::size_t limit) {
  bytes = message_size(value, limit);
  auto shared = [](ObjPtr object) {
    return object != nullptr
        && (object->kind == ObjectKind::Int || object->kind == ObjectKind::Float
            || object->kind == ObjectKind::Double || object->kind == ObjectKind::Bool
            || object->kind == ObjectKind::Unit);
  };
  auto create = [&](ObjPtr source) -> ObjPtr {
    switch (source->kind) {
      case ObjectKind::Tensor:
        return tensor_clone(heap_, source);
      case ObjectKind::String:
        return make_string(heap_, static_cast<const StringObj&>(*source).value);
      case ObjectKind::Cell:
        return make_cell(heap_);
      case ObjectKind::Array: {
        const auto& array = static_cast<const ArrayObj&>(*source);
        return make_array(heap_, std::vector<ObjPtr>(array.items.size()));
      }
      case ObjectKind::Tuple: {
        const auto& tuple = static_cast<const TupleObj&>(*source);
        return make_tuple(heap_, std::vector<ObjPtr>(tuple.items.size()));
      }
      case ObjectKind::Record: {
        const auto& record = static_cast<const RecordObj&>(*source);
        if (record.capability) return resource_copy(source);
        return make_record(heap_, record.type_obj, std::vector<ObjPtr>(record.fields.size()));
      }
      default:
        throw VmError("Unsupported message payload");
    }
  };
  if (shared(value)) {
    return value;
  }
  struct HandleStack {
    Heap& heap;
    std::vector<std::unique_ptr<Handle>> handles;
    explicit HandleStack(Heap& heap_value) : heap(heap_value) {}
    ~HandleStack() { clear(); }
    Handle* push(ObjPtr object) {
      handles.push_back(std::make_unique<Handle>(heap, object));
      return handles.back().get();
    }
    void clear() {
      for (auto it = handles.rbegin(); it != handles.rend(); ++it) it->reset();
      handles.clear();
    }
  };
  HandleStack handles(heap_);
  std::vector<Handle*> sources;
  std::vector<Handle*> destinations;
  std::unordered_map<std::uint64_t, std::size_t> identities;
  Handle* root = handles.push(value);
  Handle* root_copy = handles.push(create(root->get()));
  sources.push_back(root);
  destinations.push_back(root_copy);
  identities[heap_.identity(root->get())] = 0;
  for (std::size_t i = 0; i < sources.size(); ++i) {
    if (sources[i]->get()->kind == ObjectKind::Tensor ||
        (sources[i]->get()->kind == ObjectKind::Record && static_cast<RecordObj*>(sources[i]->get())->capability)) continue;
    const std::size_t fields = sources[i]->get()->references().size;
    for (std::size_t j = 0; j < fields; ++j) {
      ObjPtr source = sources[i]->get();
      ObjPtr child = source->references().data[j].load();
      ObjPtr target = destinations[i]->get();
      if (child == nullptr) {
        heap_.store(target, target->references().data[j], nullptr);
        continue;
      }
      if (shared(child)) {
        heap_.store(target, target->references().data[j], child);
        continue;
      }
      Handle* child_root = handles.push(child);
      const auto identity = heap_.identity(child_root->get());
      const auto found = identities.find(identity);
      std::size_t index = 0;
      if (found == identities.end()) {
        ObjPtr copy = create(child_root->get());
        Handle* child_copy = handles.push(copy);
        index = sources.size();
        identities.emplace(identity, index);
        sources.push_back(child_root);
        destinations.push_back(child_copy);
      } else {
        index = found->second;
      }
      target = destinations[i]->get();
      heap_.store(target, target->references().data[j], destinations[index]->get());
    }
  }
  ObjPtr result = destinations[0]->get();
  handles.clear();
  return result;
}

void VM::end() {
  if (!runtime_) return;
  Runtime& runtime = *runtime_;
  std::vector<std::shared_ptr<Task>> tasks;
  {
    std::lock_guard<std::mutex> lock(runtime.tasks_mutex);
    runtime.closing = true;
    tasks.reserve(runtime.tasks.size());
    for (const auto& entry : runtime.tasks) {
      if (!entry.second->is_main) tasks.push_back(entry.second);
    }
  }
  for (auto& task : tasks) task->cancel_requested.store(true, std::memory_order_release);
  for (auto& task : tasks) {
    try {
      join_thread(*task);
    } catch (...) {
    }
  }
  finish_resources(runtime, 0);
  for (auto &entry : runtime.device_modules) {
    if (entry.second.handle)
      dlclose(entry.second.handle);
  }
  runtime.device_modules.clear();
  if (runtime.main_session) runtime.main_session.reset();
  if (runtime.main_task) runtime.main_task->frames.clear();
  runtime_ = nullptr;
}

VM::~VM() {
  try {
    end();
  } catch (...) {
  }
}

const CodeObject& VM::require_code(
    const BytecodeImage&,
    const std::unordered_map<std::uint32_t, const CodeObject*>& code_map,
    std::uint32_t code_id) {
  const auto it = code_map.find(code_id);
  if (it == code_map.end()) {
    throw VmError("Entry code object not found");
  }
  return *it->second;
}

const RecordType& VM::require_record_type(
    const BytecodeImage&,
    const std::unordered_map<std::uint32_t, const RecordType*>& record_type_map,
    std::uint32_t type_id) {
  const auto it = record_type_map.find(type_id);
  if (it == record_type_map.end()) {
    throw VmError("Record type not found");
  }
  return *it->second;
}

const MethodEntry* VM::find_method(
    const TypeObj& type_obj,
    std::uint32_t method_name_sid,
    std::uint32_t overload_key) {
  for (const MethodEntry& entry : type_obj.method_table) {
    if (entry.name_sid == method_name_sid && entry.overload_key == overload_key) {
      return &entry;
    }
  }
  return nullptr;
}

ObjPtr VM::materialize_const(
    Heap& heap,
    const BytecodeImage& image,
    const ConstValue& constant) {
  switch (constant.tag) {
    case ConstTag::Unit:
    case ConstTag::Nil:
      return mulang_vm::make_unit(heap);
    case ConstTag::Bool:
      return mulang_vm::make_bool(heap, std::get<bool>(constant.payload));
    case ConstTag::Int32:
      return mulang_vm::make_int(heap, std::get<std::int32_t>(constant.payload));
    case ConstTag::Int64:
      return mulang_vm::make_int(heap, std::get<std::int64_t>(constant.payload));
    case ConstTag::Float32:
      return mulang_vm::make_float(heap, std::get<float>(constant.payload));
    case ConstTag::Float64:
      return mulang_vm::make_double(heap, std::get<double>(constant.payload));
    case ConstTag::String: {
      const std::uint32_t string_id = std::get<std::uint32_t>(constant.payload);
      if (string_id >= image.strings.size()) {
        throw VmError("String constant index out of range");
      }
      return mulang_vm::make_string(heap, image.strings[string_id]);
    }
    case ConstTag::Symbol:
    case ConstTag::TypeRef:
    case ConstTag::Bytes:
      throw VmError("Constant tag is not materialized in the current VM");
  }
  throw VmError("Unknown constant tag");
}

ObjPtr VM::make_default_value(Heap& heap, DefaultValueKind kind) {
  switch (kind) {
    case DefaultValueKind::Int:
      return mulang_vm::make_int(heap, 0);
    case DefaultValueKind::Bool:
      return mulang_vm::make_bool(heap, false);
    case DefaultValueKind::String:
      return mulang_vm::make_string(heap, "");
    case DefaultValueKind::Unit:
      return mulang_vm::make_unit(heap);
    case DefaultValueKind::EmptyArray:
      return mulang_vm::make_array(heap, {});
    case DefaultValueKind::Float:
      return mulang_vm::make_float(heap, 0.0f);
    case DefaultValueKind::Double:
      return mulang_vm::make_double(heap, 0.0);
  }
  throw VmError("Unknown array default value kind");
}

void VM::roots_do(OopClosure* closure, std::vector<ObjPtr>& globals, std::vector<Frame>& frames) {
  for (ObjPtr& global : globals) {
    closure->do_oop(&global);
  }
  for (Frame& frame : frames) {
    frame.oops_do(closure);
  }
}

std::vector<ObjPtr*> VM::collect_roots(std::vector<ObjPtr>& globals, std::vector<Frame>& frames) {
  std::vector<ObjPtr*> roots;
  roots.reserve(globals.size() + frames.size() * 8);
  RootCollectorClosure collector(roots);
  roots_do(&collector, globals, frames);
  return roots;
}

void VM::maybe_collect(Heap& heap, std::vector<ObjPtr>& globals, std::vector<Frame>& frames) {
  (void)globals;
  (void)frames;
  heap.poll();
  if (heap.needs_collection()) heap.wait_gc(heap.request_gc());
}

bool VM::is_truthy(ObjPtr obj) {
  if (!obj) {
    return false;
  }
  switch (obj->kind) {
    case ObjectKind::Bool:
      return static_cast<const BoolObj&>(*obj).value;
    case ObjectKind::Unit:
      return false;
    default:
      return true;
  }
}

std::int64_t VM::expect_int(ObjPtr obj) {
  if (!obj || obj->kind != ObjectKind::Int) {
    throw VmError("Expected integer object");
  }
  return static_cast<const IntObj&>(*obj).value;
}

float VM::expect_float(ObjPtr obj) {
  if (!obj || obj->kind != ObjectKind::Float) {
    throw VmError("Expected float object");
  }
  return static_cast<const FloatObj&>(*obj).value;
}

double VM::expect_double(ObjPtr obj) {
  if (!obj || obj->kind != ObjectKind::Double) {
    throw VmError("Expected double object");
  }
  return static_cast<const DoubleObj&>(*obj).value;
}

std::string VM::expect_string(ObjPtr obj) {
  if (!obj || obj->kind != ObjectKind::String) {
    throw VmError("Expected string object");
  }
  return static_cast<const StringObj&>(*obj).value;
}

std::string VM::format_percent_string(ObjPtr format_obj, ObjPtr args_obj) {
  const std::string format = expect_string(format_obj);
  if (!args_obj || args_obj->kind != ObjectKind::Tuple) {
    throw VmError("FORMAT_STRING expects a tuple object");
  }
  const RefArray& args = static_cast<const TupleObj&>(*args_obj).items;
  std::ostringstream out;
  std::size_t arg_index = 0;
  for (std::size_t i = 0; i < format.size(); ++i) {
    const char ch = format[i];
    if (ch != '%') {
      out << ch;
      continue;
    }
    if (i + 1 >= format.size()) {
      throw VmError("Invalid percent format string");
    }
    const char spec = format[++i];
    if (spec == '%') {
      out << '%';
      continue;
    }
    if (arg_index >= args.size()) {
      throw VmError("Not enough tuple arguments for string format");
    }
    const ObjPtr& arg = args[arg_index++];
    switch (spec) {
      case 'd':
        out << expect_int(arg);
        break;
      case 's':
        out << object_to_string(arg);
        break;
      default:
        throw VmError("Unsupported percent format specifier");
    }
  }
  if (arg_index != args.size()) {
    throw VmError("Too many tuple arguments for string format");
  }
  return out.str();
}

}  // namespace mulang_vm
