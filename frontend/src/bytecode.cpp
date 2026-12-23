#include "bytecode.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <tuple>

namespace mulang_frontend::bytecode {
namespace {

struct Buffer {
  std::string bytes;
  void u8(std::uint64_t value) {
    bytes.push_back(static_cast<char>(value & 255));
  }
  void u16(std::uint64_t value) {
    u8(value);
    u8(value >> 8);
  }
  void u32(std::uint64_t value) {
    u16(value);
    u16(value >> 16);
  }
  void u64(std::uint64_t value) {
    u32(value);
    u32(value >> 32);
  }
  void pad(std::size_t size) { bytes.resize(size, '\0'); }
};

std::size_t align8(std::size_t n) { return (n + 7) & ~std::size_t(7); }
std::uint32_t u32_size(std::size_t n) {
  if (n > std::numeric_limits<std::uint32_t>::max()) {
    throw Error("Bytecode exceeds 32-bit format limits");
  }
  return static_cast<std::uint32_t>(n);
}
int u16_size(std::size_t n) {
  if (n > 65535) {
    throw Error("Bytecode exceeds 16-bit operand limits");
  }
  return static_cast<int>(n);
}

int instruction_size(const Instruction &instruction) {
  const int op = instruction.op;
  const int count = static_cast<int>(instruction.args.size());
  if (op == 0) {
    return 0;
  }
  if (op == 11) {
    return 5;
  }
  if (op == 12) {
    return 7;
  }
  if (op == 9) {
    return 8;
  }
  if (op == 22 || op == 23) {
    return 9 + (count - 2) * 2;
  }
  if (op == 50) {
    return 13;
  }
  if (op == static_cast<int>(Op::TestType)) return 10;
  if (op == static_cast<int>(Op::Fail)) return 5;
  if (op == 13 || op == 28 || op == 45) {
    return 1 + (count + 1) * 2;
  }
  if (op == 25) {
    return 7;
  }
  if (op == static_cast<int>(Op::DeviceCall)) {
    return 7 + (count - 2) * 2;
  }
  return 1 + count * 2;
}

std::vector<std::uint8_t> assemble(const std::vector<Instruction> &code) {
  std::map<int, std::int64_t> labels;
  std::int64_t pc = 0;
  for (const auto &instruction : code) {
    if (instruction.op == 0) {
      labels[instruction.args.at(0)] = pc;
    }
    pc += instruction_size(instruction);
  }
  Buffer out;
  pc = 0;
  for (const auto &instruction : code) {
    const int op = instruction.op;
    const auto &args = instruction.args;
    const int size = instruction_size(instruction);
    if (op == 0) {
      continue;
    }
    out.u8(op);
    auto operand = [&](int value) {
      if (value < 0 || value > 65535) {
        throw Error("Invalid 16-bit instruction operand");
      }
      out.u16(value);
    };
    if (op == 11 || op == 12) {
      const int label = args.at(op == 12 ? 1 : 0);
      if (op == 12) {
        operand(args.at(0));
      }
      const auto target = labels.find(label);
      if (target == labels.end()) {
        throw Error("Unknown jump label");
      }
      const std::int64_t delta = target->second - pc - size;
      if (delta < INT32_MIN || delta > INT32_MAX) {
        throw Error("Jump offset exceeds 32 bits");
      }
      out.u32(static_cast<std::uint32_t>(delta));
    } else if (op == 9) {
      out.u8(args.at(0));
      for (std::size_t i = 1; i < args.size(); ++i) {
        operand(args[i]);
      }
    } else if (op == 22 || op == 23) {
      operand(args.at(0));
      out.u32(args.at(1));
      out.u16(u16_size(args.size() - 2));
      for (std::size_t i = 2; i < args.size(); ++i) {
        operand(args[i]);
      }
    } else if (op == static_cast<int>(Op::Fail)) {
      out.u32(args.at(0));
    } else if (op == static_cast<int>(Op::TestType)) {
      operand(args.at(0));
      operand(args.at(1));
      out.u8(args.at(2));
      out.u32(args.at(3));
    } else if (op == 50) {
      operand(args.at(0));
      operand(args.at(1));
      out.u32(args.at(2));
      out.u32(args.at(3));
    } else if (op == 25) {
      operand(args.at(0));
      operand(args.at(1));
      out.u8(args.at(2));
      out.u8(0);
    } else if (op == static_cast<int>(Op::DeviceCall)) {
      operand(args.at(0));
      operand(args.at(1));
      out.u16(u16_size(args.size() - 2));
      for (std::size_t i = 2; i < args.size(); ++i) {
        operand(args[i]);
      }
    } else {
      for (std::size_t i = 0; i < args.size(); ++i) {
        operand(args[i]);
        if (op == 13 && i == 1) {
          out.u16(u16_size(args.size() - 2));
        }
        if ((op == 28 || op == 45) && i == 0) {
          out.u16(u16_size(args.size() - 1));
        }
      }
    }
    pc += size;
  }
  return {out.bytes.begin(), out.bytes.end()};
}

}  // namespace

int Image::string(const std::string &text) {
  const auto found = std::find(strings.begin(), strings.end(), text);
  if (found != strings.end()) {
    return static_cast<int>(found - strings.begin());
  }
  const int id = static_cast<int>(strings.size());
  strings.push_back(text);
  return id;
}

int Image::constant(ConstTag tag, mulang_vm::ConstPayload payload) {
  for (std::size_t i = 0; i < consts.size(); ++i) {
    if (consts[i].tag == tag && consts[i].payload == payload) {
      return static_cast<int>(i);
    }
  }
  const int id = static_cast<int>(consts.size());
  consts.push_back({tag, 0, std::move(payload)});
  return id;
}
int Image::integer(std::int64_t value) {
  return constant(ConstTag::Int64, value);
}
int Image::text(const std::string &value) {
  return constant(ConstTag::String, static_cast<std::uint32_t>(string(value)));
}

int Image::global(const std::string &name, bool mutable_binding,
                  GlobalInitKind kind, int reference) {
  for (const auto &global : globals) {
    if (strings.at(global.name_sid) == name) {
      throw Error("Duplicate global binding: " + name);
    }
  }
  const int slot = u16_size(globals.size());
  globals.push_back({static_cast<std::uint32_t>(string(name)),
                     static_cast<std::uint16_t>(mutable_binding), kind,
                     static_cast<std::uint32_t>(reference)});
  return slot;
}

const mulang_vm::Type &Image::type(int id) const {
  static const mulang_vm::Type unknown{};
  if (id < 0) return unknown;
  if (type_nodes && static_cast<std::size_t>(id) < type_nodes->size())
    return (*type_nodes)[id];
  if (static_cast<std::size_t>(id) < type_metadata.types.size())
    return type_metadata.types[id];
  return unknown;
}
int Image::array_type(int element) {
  if (!type_nodes)
    throw Error("Missing frontend type arena");
  auto &types = *type_nodes;
  for (std::size_t i = 1; i < types.size(); ++i)
    if (types[i].tag == mulang_vm::TypeTag::Array &&
        types[i].children == std::vector<int>{element})
      return static_cast<int>(i);
  mulang_vm::Type type;
  type.tag = mulang_vm::TypeTag::Array;
  type.children = {element};
  const int id = static_cast<int>(types.size());
  types.push_back(std::move(type));
  return id;
}
int Image::function_type(const std::vector<int> &params, int result) {
  auto children = params;
  children.push_back(result);
  if (!type_nodes) throw Error("Missing frontend type arena");
  for (std::size_t i = 0; i < type_nodes->size(); ++i) {
    const auto &t = (*type_nodes)[i];
    if (t.tag == mulang_vm::TypeTag::Func && t.children == children)
      return static_cast<int>(i);
  }
  type_nodes->push_back({mulang_vm::TypeTag::Func, "", children});
  return static_cast<int>(type_nodes->size() - 1);
}
int Image::applied_type(int signature, int count) {
  auto t = type(signature);
  if (t.tag != mulang_vm::TypeTag::Func || t.children.empty()) return 0;
  if (count == 0) return t.children.size() == 1 ? t.children.back() : 0;
  auto arity = static_cast<int>(t.children.size()) - 1;
  if (count < arity)
    return function_type(
        std::vector<int>(t.children.begin() + count, t.children.end() - 1),
        t.children.back());
  if (count == arity) return t.children.back();
  return arity > 0 ? applied_type(t.children.back(), count - arity) : 0;
}
std::string Image::encode() {
  const int module = string("<main>");
  for (const auto &code : codes) {
    if (code.register_count == 0) {
      throw Error("Empty register file");
    }
  }
  struct Section {
    int kind;
    std::uint32_t count;
    Buffer data;
    std::size_t offset = 0;
  };
  std::vector<Section> sections;
  Buffer strings_data, string_bytes;
  strings_data.u32(u32_size(strings.size()));
  for (const auto &value : strings) {
    string_bytes.bytes += value;
  }
  strings_data.u32(u32_size(string_bytes.bytes.size()));
  std::size_t cursor = 0;
  for (const auto &value : strings) {
    strings_data.u32(u32_size(cursor));
    strings_data.u32(u32_size(value.size()));
    cursor += value.size();
  }
  strings_data.bytes += string_bytes.bytes;
  sections.push_back({1, u32_size(strings.size()), std::move(strings_data)});
  Buffer constants;
  constants.u32(u32_size(consts.size()));
  for (const auto &value : consts) {
    Buffer payload;
    switch (value.tag) {
      case ConstTag::Int64:
        payload.u64(
            static_cast<std::uint64_t>(std::get<std::int64_t>(value.payload)));
        break;
      case ConstTag::Float32: {
        const float number = std::get<float>(value.payload);
        std::uint32_t bits;
        std::memcpy(&bits, &number, 4);
        payload.u32(bits);
        break;
      }
      case ConstTag::Float64: {
        const double number = std::get<double>(value.payload);
        std::uint64_t bits;
        std::memcpy(&bits, &number, 8);
        payload.u64(bits);
        break;
      }
      case ConstTag::String:
        payload.u32(std::get<std::uint32_t>(value.payload));
        break;
      default:
        throw Error("Unsupported constant encoding");
    }
    constants.u8(static_cast<int>(value.tag));
    constants.u8(0);
    constants.u16(0);
    constants.u32(u32_size(payload.bytes.size()));
    constants.bytes += payload.bytes;
  }
  sections.push_back({2, u32_size(consts.size()), std::move(constants)});
  if (!record_types.empty()) {
    sections.push_back({3, u32_size(record_types.size()), {}});
  }
  sections.push_back({4, u32_size(codes.size()), {}});
  Buffer global_data;
  global_data.u32(u32_size(globals.size()));
  for (const auto &global : globals) {
    global_data.u32(global.name_sid);
    global_data.u16(global.flags);
    global_data.u16(static_cast<int>(global.init_kind));
    global_data.u32(global.init_ref);
  }
  sections.push_back({5, u32_size(globals.size()), std::move(global_data)});
  if (!external_functions.empty()) {
    sections.push_back({9, u32_size(external_functions.size()), {}});
  }
  Buffer entry_data;
  entry_data.u32(entry.entry_code_id);
  entry_data.u32(module);
  sections.push_back({6, 1, std::move(entry_data)});
  if (!compiler_metadata.empty()) {
    sections.push_back({10, 1, {compiler_metadata}});
  }
  if (!core_templates.empty()) {
    sections.push_back({15, 1, {core_templates}});
  }
  if (type_metadata.present) {
    minor = std::max(minor, 5);
    sections.push_back({11,
                        u32_size(type_metadata.types.size()),
                        {mulang_vm::encode_static_types(type_metadata)}});
    sections.push_back({12,
                        u32_size(type_metadata.symbols.size()),
                        {mulang_vm::encode_typed_symbols(type_metadata)}});
    sections.push_back({13,
                        u32_size(type_metadata.codes.size()),
                        {mulang_vm::encode_code_types(type_metadata)}});
  }
  if (!device_kernels.empty()) {
    minor = std::max(minor, 6);
    sections.push_back({14, u32_size(device_kernels.size()), {}});
  }
  cursor = align8(44 + sections.size() * 20);
  for (auto &section : sections) {
    section.offset = cursor;
    auto &output = section.data;
    if (section.kind == 3) {
      output.u32(u32_size(record_types.size()));
      Buffer payload;
      std::size_t next = cursor + 4 + record_types.size() * 24;
      for (const auto &type : record_types) {
        output.u32(type.type_id);
        output.u32(type.name_sid);
        output.u16(u16_size(type.field_name_sids.size()));
        output.u16(u16_size(type.method_table.size()));
        output.u32(u32_size(next));
        output.u32(u32_size(next + type.field_name_sids.size() * 4));
        output.u16(static_cast<int>(type.klass_kind));
        output.u16(0);
        for (const auto field : type.field_name_sids) {
          payload.u32(field);
        }
        for (const auto &method : type.method_table) {
          payload.u32(method.name_sid);
          payload.u32(method.overload_key);
          payload.u32(method.code_id);
        }
        next += type.field_name_sids.size() * 4 + type.method_table.size() * 12;
      }
      output.bytes += payload.bytes;
    } else if (section.kind == 4) {
      output.u32(u32_size(codes.size()));
      Buffer payload;
      std::size_t next = cursor + 4 + codes.size() * 56;
      for (const auto &code : codes) {
        output.u32(code.code_id);
        output.u32(code.name_sid);
        output.u32(code.qualname_sid);
        output.u32(code.flags);
        output.u16(code.register_count);
        output.u16(code.param_count);
        output.u16(code.capture_count);
        output.u16(0);
        output.u16(code.max_call_args);
        output.u16(0);
        output.u32(u32_size(code.const_refs.size()));
        output.u32(u32_size(code.instructions.size()));
        output.u32(u32_size(next));
        output.u32(0);
        output.u32(0);
        output.u32(0);
        output.u32(u32_size(next + code.const_refs.size() * 4));
        for (const auto ref : code.const_refs) {
          payload.u32(ref);
        }
        payload.bytes.append(code.instructions.begin(),
                             code.instructions.end());
        next += code.const_refs.size() * 4 + code.instructions.size();
      }
      output.bytes += payload.bytes;
    } else if (section.kind == 9) {
      output.u32(u32_size(external_functions.size()));
      Buffer payload;
      std::size_t next = cursor + 4 + external_functions.size() * 16;
      for (const auto &external : external_functions) {
        if (external.param_tags.size() > 255) {
          throw Error("Too many extern parameters");
        }
        output.u32(external.module_name_sid);
        output.u32(external.symbol_name_sid);
        output.u8(static_cast<int>(external.return_tag));
        output.u8(external.param_tags.size());
        output.u16(0);
        output.u32(u32_size(next));
        for (const auto tag : external.param_tags) {
          payload.u8(static_cast<int>(tag));
        }
        next += external.param_tags.size();
      }
      output.bytes += payload.bytes;
    } else if (section.kind == 14) {
      output.u32(u32_size(device_kernels.size()));
      for (const auto &kernel : device_kernels) {
        output.u32(u32_size(kernel.name.size()));
        output.u32(u32_size(kernel.target.size()));
        output.u32(u32_size(kernel.symbol.size()));
        output.u32(kernel.block_size);
        output.u32(u32_size(kernel.arguments.size()));
        output.u32(u32_size(kernel.artifact.size()));
        output.bytes += kernel.name;
        output.bytes += kernel.target;
        output.bytes += kernel.symbol;
        for (const auto &argument : kernel.arguments) {
          output.u8(static_cast<std::uint8_t>(argument.kind));
          output.u8(static_cast<std::uint8_t>(argument.direction));
          output.u16(0);
        }
        if (!kernel.artifact.empty()) {
          output.bytes.append(
              reinterpret_cast<const char *>(kernel.artifact.data()),
              kernel.artifact.size());
        }
      }
    }
    cursor = align8(cursor + output.bytes.size());
  }
  Buffer out;
  out.u32(mulang_vm::k_file_magic);
  out.u16(1);
  out.u16(minor);
  out.u32(0);
  out.u16(sections.size());
  out.u16(0);
  out.u32(u32_size(sections[0].offset));
  out.u32(u32_size(sections[0].data.bytes.size()));
  out.u32(44);
  out.u64(sections.back().offset + sections.back().data.bytes.size());
  out.u64(0);
  for (const auto &section : sections) {
    out.u16(section.kind);
    out.u16(1);
    out.u32(u32_size(section.offset));
    out.u32(u32_size(section.data.bytes.size()));
    out.u32(section.count);
    out.u32(8);
  }
  for (const auto &section : sections) {
    out.pad(section.offset);
    out.bytes += section.data.bytes;
  }
  return out.bytes;
}

int Function::reg() {
  if (next_reg >= 65535) {
    throw Error("VM register limit exceeded");
  }
  return next_reg++;
}
namespace {
int definition_register(int op, const std::vector<int> &args) {
  switch (static_cast<Op>(op)) {
    case Op::StoreGlobal:
    case Op::StoreCell:
    case Op::StoreField:
    case Op::ArraySet:
    case Op::Jmp:
    case Op::JmpIfFalse:
    case Op::Return:
    case Op::Print:
    case Op::Fail:
      return -1;
    case Op::Cmp:
      return args.at(1);
    default:
      return op == 0 ? -1 : args.at(0);
  }
}
}  // namespace
mulang_vm::ValueType Function::value_type(int reg) const {
  auto it = value_types.find(reg);
  return it == value_types.end() ? mulang_vm::ValueType{} : it->second;
}
void Function::set_type(int reg, int type, mulang_vm::ValueForm form) {
  mulang_vm::ValueType v{type, form};
  value_types[reg] = v;
  for (auto it = instructions.rbegin(); it != instructions.rend(); ++it) {
    if (definition_register(it->op, it->args) == reg) {
      it->value_type = v;
      break;
    }
  }
}
void Function::input(int reg, int type, mulang_vm::ValueForm form) {
  input_types[reg] = {type, form};
  value_types[reg] = {type, form};
}
void Function::emit(Op op, std::vector<int> args) {
  mulang_vm::ValueType v;
  switch (op) {
    case Op::LoadTrue:
    case Op::LoadFalse:
    case Op::TestType:
    case Op::Cmp:
      v.type = 4;
      break;
    case Op::LoadUnit:
      v.type = 6;
      break;
    case Op::AddI:
    case Op::SubI:
    case Op::MulI:
    case Op::DivI:
    case Op::ModI:
    case Op::BitAndI:
    case Op::BitOrI:
    case Op::BitXorI:
    case Op::BitNotI:
    case Op::ShlI:
    case Op::ShrI:
    case Op::CvtInt:
    case Op::LoadTypeId:
      v.type = 1;
      break;
    case Op::AddF:
    case Op::SubF:
    case Op::MulF:
    case Op::DivF:
    case Op::CvtFloat:
      v.type = 2;
      break;
    case Op::AddD:
    case Op::SubD:
    case Op::MulD:
    case Op::DivD:
    case Op::CvtDouble:
      v.type = 3;
      break;
    case Op::AddS:
    case Op::FormatString:
      v.type = 5;
      break;
    case Op::LoadConst: {
      auto tag = image.consts.at(constants.at(args.at(1))).tag;
      v.type = tag == ConstTag::Int64 || tag == ConstTag::Int32 ? 1
               : tag == ConstTag::Float32                       ? 2
               : tag == ConstTag::Float64                       ? 3
               : tag == ConstTag::String                        ? 5
                                                                : 0;
      break;
    }
    case Op::Mov:
      v = value_type(args.at(1));
      break;
    case Op::LoadCell:
      v = value_type(args.at(1));
      v.form = mulang_vm::ValueForm::Value;
      break;
    case Op::LoadGlobal: {
      auto it = image.global_types.find(args.at(1));
      if (it != image.global_types.end()) v = it->second;
      break;
    }
    case Op::Call:
      v.type = image.applied_type(value_type(args.at(1)).type,
                                  static_cast<int>(args.size()) - 2);
      break;
    case Op::MakeClosure: {
      auto code = mulang_vm::find_code_types(image.type_metadata, args.at(1));
      if (code) {
        std::vector<int> ps;
        for (auto p : code->params) ps.push_back(p.type);
        v.type = image.function_type(ps, code->result.type);
      }
      break;
    }
    default:
      break;
  }
  int dst = definition_register(static_cast<int>(op), args);
  instructions.push_back({static_cast<int>(op), std::move(args), v});
  if (dst >= 0) value_types[dst] = v;
}
int Function::load_constant(int constant) {
  auto found = std::find(constants.begin(), constants.end(), constant);
  int index;
  if (found == constants.end()) {
    index = u16_size(constants.size());
    constants.push_back(constant);
  } else {
    index = static_cast<int>(found - constants.begin());
  }
  const int result = reg();
  emit(Op::LoadConst, {result, index});
  return result;
}
int Function::unit() {
  const int result = reg();
  emit(Op::LoadUnit, {result});
  return result;
}
int Function::cell(int value) {
  const int result = reg();
  emit(Op::AllocCell, {result});
  set_type(result, value_type(value).type, mulang_vm::ValueForm::Cell);
  emit(Op::StoreCell, {result, value});
  return result;
}
int Function::method(int receiver, const std::string &name) {
  const int result = reg();
  emit(Op::BindMethod, {result, receiver, image.string(name), 0});
  return result;
}
int Function::call(int callee, const std::vector<int> &args) {
  max_args = std::max(max_args, u16_size(args.size()));
  const int result = reg();
  std::vector<int> operands{result, callee};
  operands.insert(operands.end(), args.begin(), args.end());
  emit(Op::Call, std::move(operands));
  return result;
}

int Function::device_call(int kernel, const std::vector<int> &args,
                          int result_type) {
  if (kernel < 0 || kernel > 65535) {
    throw Error("Device kernel index exceeds bytecode limits");
  }
  max_args = std::max(max_args, u16_size(args.size()));
  const int result = reg();
  std::vector<int> operands{result, kernel};
  operands.insert(operands.end(), args.begin(), args.end());
  emit(Op::DeviceCall, std::move(operands));
  if (result_type > 0) set_type(result, result_type);
  return result;
}
void Function::finish(int id, const std::string &name, int params,
                      int captures) {
  emit(Op::Return, {unit()});
  mulang_vm::CodeObject code{};
  code.code_id = id;
  code.name_sid = image.string(name);
  code.qualname_sid = code.name_sid;
  code.flags = id == 0 ? 1 : 0;
  code.register_count = u16_size(next_reg);
  code.param_count = u16_size(params);
  code.capture_count = u16_size(captures);
  code.max_call_args = u16_size(max_args);
  code.const_refs.assign(constants.begin(), constants.end());
  code.instructions = assemble(instructions);
  mulang_vm::CodeTypes types;
  types.code_id = id;
  types.result = result_type;
  for (int i = 0; i < params; ++i)
    types.params.push_back(input_types.count(i) ? input_types.at(i)
                                                : mulang_vm::ValueType{});
  for (int i = 0; i < captures; ++i)
    types.captures.push_back(input_types.count(params + i)
                                 ? input_types.at(params + i)
                                 : mulang_vm::ValueType{});
  std::map<int, int> writes;
  for (const auto &inst : instructions) {
    auto reg = definition_register(inst.op, inst.args);
    if (reg >= 0) ++writes[reg];
  }
  std::uint32_t pc = 0;
  for (const auto &inst : instructions) {
    if (inst.op == 0) {
      if (pc < code.instructions.size())
        for (auto [reg, v] : value_types)
          if (writes[reg] > 1)
            types.joins.push_back({pc, static_cast<std::uint16_t>(reg), v});
    } else {
      auto reg = definition_register(inst.op, inst.args);
      if (reg >= 0)
        types.definitions.push_back(
            {pc, static_cast<std::uint16_t>(reg), inst.value_type});
      pc += instruction_size(inst);
    }
  }
  std::sort(types.joins.begin(), types.joins.end(), [](auto a, auto b) {
    return std::tie(a.pc, a.reg) < std::tie(b.pc, b.reg);
  });
  types.joins.erase(std::unique(types.joins.begin(), types.joins.end(),
                                [](auto a, auto b) {
                                  return a.pc == b.pc && a.reg == b.reg;
                                }),
                    types.joins.end());
  const auto require_type = [&](const mulang_vm::ValueType &value,
                                const std::string &origin) {
    if (value.type <= 0)
      throw Error("Internal CodeTypes producer error: missing " + origin +
                  " in " + name);
  };
  require_type(types.result, "result");
  for (const auto &param : types.params)
    require_type(param, "parameter");
  for (const auto &capture : types.captures)
    require_type(capture, "capture");
  for (const auto &definition : types.definitions)
    require_type(definition.value,
                 "definition pc=" + std::to_string(definition.pc) +
                     " reg=" + std::to_string(definition.reg));
  for (const auto &join : types.joins)
    require_type(join.value, "join pc=" + std::to_string(join.pc));
  image.type_metadata.codes.push_back(std::move(types));
  image.codes.push_back(std::move(code));
}

}  // namespace mulang_frontend::bytecode
