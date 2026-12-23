#include "mulang_vm/tensor.hpp"
#include "mulang_vm/object.hpp"
#include "mulang_vm/resource.hpp"

#include <iomanip>
#include <sstream>
#include <stdexcept>
namespace mulang_vm {

void check_write_slow(ObjPtr value) {
  if (!value) return;
  if (may_have_resource(value)) {
    check_read_slow(value);
    const auto state = resource_state(value);
    if (state && state->shared.load()) {
      throw std::runtime_error("ResourceAccessDenied: shared resource is read-only");
    }
  }
  if (value->kind == ObjectKind::Tensor) value = static_cast<TensorObj*>(value)->storage;
  bool frozen = value->frozen.load();
  if (value->kind == ObjectKind::TensorStorage) {
    const auto& buffer = static_cast<TensorStorageObj*>(value)->buffer;
    frozen = frozen || (buffer && buffer->frozen.load());
  }
  if (frozen) throw std::runtime_error("ResourceAccessDenied: shared resource is read-only");
}

namespace {



std::string format_decimal(double value) {
  std::ostringstream out;
  out << std::setprecision(15);
  out << value;
  std::string rendered = out.str();
  if (rendered.find('.') == std::string::npos && rendered.find('e') == std::string::npos &&
      rendered.find('E') == std::string::npos) {
    rendered += ".0";
  }
  return rendered;
}

std::string escape_single_quoted(const std::string& value) {
  std::string escaped;
  escaped.reserve(value.size());
  for (char ch : value) {
    if (ch == '\'' || ch == '\\') {
      escaped.push_back('\\');
    }
    escaped.push_back(ch);
  }
  return escaped;
}

std::string object_repr(ObjPtr obj);

}  // namespace

void Obj::oops_do(OopClosure* closure) {
  (void)closure;
}

namespace {

void vector_oops_do(RefArray& slots, OopClosure* closure) {
  for (std::size_t i = 0; i < slots.size(); ++i) closure->do_heap_oop(&slots[i]);
}

}  // namespace

std::size_t TypeObj::heap_size() const {
  std::size_t field_name_bytes = field_names.capacity() * sizeof(std::string);
  for (const std::string& field_name : field_names) {
    field_name_bytes += field_name.capacity();
  }
  const std::size_t method_table_bytes = method_table.capacity() * sizeof(MethodEntry);
  return sizeof(TypeObj) + type_name.capacity() + field_name_bytes + method_table_bytes;
}

std::size_t RecordObj::heap_size() const {
  return sizeof(RecordObj) + fields.size() * sizeof(ObjPtr);
}

void CellObj::oops_do(OopClosure* closure) {
  closure->do_heap_oop(&value);
}

void ArrayObj::oops_do(OopClosure* closure) {
  vector_oops_do(items, closure);
}

void TupleObj::oops_do(OopClosure* closure) {
  vector_oops_do(items, closure);
}

void RecordObj::oops_do(OopClosure* closure) {
  vector_oops_do(fields, closure);
  closure->do_heap_oop(&resource_payload);
}

void FunctionObj::oops_do(OopClosure* closure) {
  vector_oops_do(captures, closure);
}

void BuiltinFunctionObj::oops_do(OopClosure* closure) {
  vector_oops_do(bound_args, closure);
}

std::string object_to_string(ObjPtr obj) {
  check_read(obj);
  if (obj == nullptr) {
    return "<null>";
  }
  switch (obj->kind) {
    case ObjectKind::Tensor: return tensor_to_string(static_cast<const TensorObj&>(*obj));
    case ObjectKind::NativeHandle: return "<resident-handle>";
    case ObjectKind::TensorStorage: return "<tensor-storage>";
    case ObjectKind::AdGraph: return "<autodiff-graph>";
    case ObjectKind::AdScope: return "<autodiff-tape>";
    case ObjectKind::AdValue: case ObjectKind::AdNode: return "<autodiff-internal>";
    case ObjectKind::Int:
      return std::to_string(static_cast<const IntObj&>(*obj).value);
    case ObjectKind::Float:
      return format_decimal(static_cast<const FloatObj&>(*obj).value);
    case ObjectKind::Double:
      return format_decimal(static_cast<const DoubleObj&>(*obj).value);
    case ObjectKind::Bool:
      return static_cast<const BoolObj&>(*obj).value ? "true" : "false";
    case ObjectKind::String:
      return static_cast<const StringObj&>(*obj).value;
    case ObjectKind::Unit:
      return "unit";
    case ObjectKind::Type: {
      const TypeObj& type = static_cast<const TypeObj&>(*obj);
      return "<type " + type.type_name + ">";
    }
    case ObjectKind::Cell:
      return "<cell>";
    case ObjectKind::Array: {
      std::ostringstream out;
      out << "[";
      const RefArray& items = static_cast<const ArrayObj&>(*obj).items;
      for (std::size_t i = 0; i < items.size(); ++i) {
        if (i != 0) {
          out << ", ";
        }
        out << object_to_string(items[i]);
      }
      out << "]";
      return out.str();
    }
    case ObjectKind::Tuple: {
      std::ostringstream out;
      out << "(";
      const RefArray& items = static_cast<const TupleObj&>(*obj).items;
      for (std::size_t i = 0; i < items.size(); ++i) {
        if (i != 0) {
          out << ", ";
        }
        out << object_repr(items[i]);
      }
      if (items.size() == 1) {
        out << ",";
      }
      out << ")";
      return out.str();
    }
    case ObjectKind::Record: {
      std::ostringstream out;
      const RecordObj& record = static_cast<const RecordObj&>(*obj);
      if (record.capability) return "<resource>";
      const TypeObj& type = static_cast<const TypeObj&>(*record.type_obj);
      out << type.type_name << " { ";
      for (std::size_t i = 0; i < record.fields.size(); ++i) {
        if (i != 0) {
          out << ", ";
        }
        const std::string field_name =
            i < type.field_names.size() ? type.field_names[i] : ("field" + std::to_string(i));
        out << field_name << " = " << object_to_string(record.fields[i]);
      }
      out << " }";
      return out.str();
    }
    case ObjectKind::Function: {
      std::ostringstream out;
      out << "<function #" << static_cast<const FunctionObj&>(*obj).code_id << ">";
      return out.str();
    }
    case ObjectKind::BuiltinFunction: {
      return "<builtin-function>";
    }
    case ObjectKind::ExternalFunction: {
      return "<external-function " + static_cast<const ExternalFunctionObj&>(*obj).display_name + ">";
    }
  }
  return "<object>";
}

namespace {

std::string object_repr(ObjPtr obj) {
  if (obj == nullptr) {
    return "<null>";
  }
  if (obj->kind == ObjectKind::String) {
    return "'" + escape_single_quoted(static_cast<const StringObj&>(*obj).value) + "'";
  }
  return object_to_string(obj);
}

}  // namespace

}  // namespace mulang_vm
