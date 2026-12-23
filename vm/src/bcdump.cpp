#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "mulang_vm/format.hpp"
#include "mulang_vm/image.hpp"
#include "mulang_vm/loader.hpp"

namespace {

using namespace mulang_vm;

constexpr std::size_t k_make_closure_header_size = 8;
constexpr std::size_t k_make_record_header_size = 8;
constexpr std::size_t k_make_array_header_size = 4;
constexpr std::size_t k_bind_method_header_size = 12;

template <typename T>
T read_inst(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + sizeof(T) > bytes.size()) {
    throw std::runtime_error("instruction decode overflow");
  }
  T value{};
  std::memcpy(&value, bytes.data() + offset, sizeof(T));
  return value;
}

std::uint16_t read_u16(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 2 > bytes.size()) {
    throw std::runtime_error("instruction decode overflow");
  }
  return static_cast<std::uint16_t>(bytes[offset])
      | (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
}

std::uint8_t read_u8(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 1 > bytes.size()) {
    throw std::runtime_error("instruction decode overflow");
  }
  return bytes[offset];
}

std::int32_t read_i32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 4 > bytes.size()) {
    throw std::runtime_error("instruction decode overflow");
  }
  return static_cast<std::int32_t>(
      static_cast<std::uint32_t>(bytes[offset])
      | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8)
      | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16)
      | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24));
}

const char* cmp_kind_name(std::uint8_t kind) {
  switch (static_cast<CmpKind>(kind)) {
    case CmpKind::Lt:
      return "LT";
    case CmpKind::Le:
      return "LE";
    case CmpKind::Gt:
      return "GT";
    case CmpKind::Ge:
      return "GE";
    case CmpKind::Eq:
      return "EQ";
    case CmpKind::Ne:
      return "NE";
  }
  return "UNKNOWN";
}

std::uint32_t read_u32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 4 > bytes.size()) {
    throw std::runtime_error("instruction decode overflow");
  }
  return static_cast<std::uint32_t>(bytes[offset])
      | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8)
      | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16)
      | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

std::vector<std::uint8_t> read_all_bytes(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("failed to open bytecode file");
  }
  input.seekg(0, std::ios::end);
  const std::streamoff size = input.tellg();
  input.seekg(0, std::ios::beg);
  if (size < 0) {
    throw std::runtime_error("failed to stat bytecode file");
  }
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  if (!bytes.empty()) {
    input.read(reinterpret_cast<char*>(bytes.data()), size);
  }
  if (!input && !bytes.empty()) {
    throw std::runtime_error("failed to read bytecode file");
  }
  return bytes;
}

std::string section_kind_name(std::uint16_t kind) {
  switch (static_cast<SectionKind>(kind)) {
    case SectionKind::StringPool:
      return "StringPool";
    case SectionKind::ConstSection:
      return "ConstSection";
    case SectionKind::TypeSection:
      return "TypeSection";
    case SectionKind::CodeSection:
      return "CodeSection";
    case SectionKind::GlobalSection:
      return "GlobalSection";
    case SectionKind::EntrySection:
      return "EntrySection";
    case SectionKind::DebugSection:
      return "DebugSection";
    case SectionKind::ResourceSection:
      return "ResourceSection";
    case SectionKind::ExternSection:
      return "ExternSection";
    case SectionKind::CompilerSection:
      return "CompilerSection";
    case SectionKind::StaticTypeSection:
      return "StaticTypeSection";
    case SectionKind::SymbolSection:
      return "SymbolSection";
    case SectionKind::CodeTypeSection:
      return "CodeTypeSection";
    case SectionKind::DeviceSection:
      return "DeviceSection";
  }
  return "UnknownSection";
}

std::string const_tag_name(ConstTag tag) {
  switch (tag) {
    case ConstTag::Nil:
      return "Nil";
    case ConstTag::Unit:
      return "Unit";
    case ConstTag::Bool:
      return "Bool";
    case ConstTag::Int32:
      return "Int32";
    case ConstTag::Int64:
      return "Int64";
    case ConstTag::Float32:
      return "Float32";
    case ConstTag::Float64:
      return "Float64";
    case ConstTag::String:
      return "String";
    case ConstTag::Symbol:
      return "Symbol";
    case ConstTag::TypeRef:
      return "TypeRef";
    case ConstTag::Bytes:
      return "Bytes";
  }
  return "UnknownConst";
}

std::string global_init_kind_name(GlobalInitKind kind) {
  switch (kind) {
    case GlobalInitKind::Uninitialized:
      return "Uninitialized";
    case GlobalInitKind::Const:
      return "Const";
    case GlobalInitKind::CodeObject:
      return "CodeObject";
    case GlobalInitKind::ExternalFunction:
      return "ExternalFunction";
  }
  return "UnknownGlobalInit";
}

std::string safe_string(const BytecodeImage& image, std::uint32_t string_id) {
  if (string_id >= image.strings.size()) {
    std::ostringstream out;
    out << "<invalid-string:" << string_id << ">";
    return out.str();
  }
  return image.strings[string_id];
}

std::string const_payload_string(const BytecodeImage& image, const ConstValue& constant) {
  switch (constant.tag) {
    case ConstTag::Nil:
    case ConstTag::Unit:
      return "unit";
    case ConstTag::Bool:
      return std::get<bool>(constant.payload) ? "true" : "false";
    case ConstTag::Int32:
      return std::to_string(std::get<std::int32_t>(constant.payload));
    case ConstTag::Int64:
      return std::to_string(std::get<std::int64_t>(constant.payload));
    case ConstTag::Float32: {
      std::ostringstream out;
      out << std::get<float>(constant.payload);
      return out.str();
    }
    case ConstTag::Float64: {
      std::ostringstream out;
      out << std::get<double>(constant.payload);
      return out.str();
    }
    case ConstTag::String:
      return "\"" + safe_string(image, std::get<std::uint32_t>(constant.payload)) + "\"";
    case ConstTag::Symbol:
      return "'" + safe_string(image, std::get<std::uint32_t>(constant.payload));
    case ConstTag::TypeRef:
      return "type#" + std::to_string(std::get<std::uint32_t>(constant.payload));
    case ConstTag::Bytes:
      return "<bytes:" + std::to_string(std::get<std::vector<std::uint8_t>>(constant.payload).size()) + ">";
  }
  return "<unknown-const>";
}

std::string decode_instruction(const CodeObject& code, std::size_t& pc) {
  if (pc >= code.instructions.size()) {
    throw std::runtime_error("pc out of range");
  }

  const Opcode opcode = static_cast<Opcode>(code.instructions[pc]);
  ++pc;

  const auto format_inst = [](const std::string& mnemonic, const std::string& operands = {}) {
    std::ostringstream line;
    line << std::left << std::setw(12) << mnemonic;
    if (!operands.empty()) {
      line << " " << operands;
    }
    return line.str();
  };

  std::ostringstream out;
  switch (opcode) {
    case Opcode::LoadConst: {
      const LoadConstInst inst = read_inst<LoadConstInst>(code.instructions, pc);
      pc += sizeof(LoadConstInst);
      out << format_inst("LOAD_CONST", "r" + std::to_string(inst.dst) + ", k" + std::to_string(inst.const_index));
      break;
    }
    case Opcode::SpawnResult:
    case Opcode::SpawnSharedResult:
    case Opcode::Spawn: {
      const SpawnInst inst = read_inst<SpawnInst>(code.instructions, pc);
      pc += sizeof(SpawnInst);
      out << format_inst(opcode == Opcode::Spawn ? "SPAWN" : opcode == Opcode::SpawnResult ? "SPAWN_RESULT" : "SPAWN_SHARED_RESULT", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.entry) + ", r"
          + std::to_string(inst.initial));
      break;
    }
    case Opcode::SpawnWithResult:
    case Opcode::SpawnWith: {
      const SpawnOptionsInst inst = read_inst<SpawnOptionsInst>(code.instructions, pc);
      pc += sizeof(SpawnOptionsInst);
      out << format_inst(opcode == Opcode::SpawnWith ? "SPAWN_WITH" : "SPAWN_WITH_RESULT", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.entry)
          + ", r" + std::to_string(inst.initial) + ", r" + std::to_string(inst.options));
      break;
    }
    case Opcode::SpawnShared: {
      const SpawnInst inst = read_inst<SpawnInst>(code.instructions, pc);
      pc += sizeof(SpawnInst);
      out << format_inst("SPAWN_SHARED", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.entry)
          + ", r" + std::to_string(inst.initial));
      break;
    }
    case Opcode::ResourceOwn: case Opcode::ResourceShare: case Opcode::ResourceMove:
    case Opcode::ResourceGet: case Opcode::ResourceClose: case Opcode::TaskRelease: {
      const TaskBinaryInst inst = read_inst<TaskBinaryInst>(code.instructions, pc);
      pc += sizeof(inst);
      const char* names[] = {"RESOURCE_OWN","RESOURCE_SHARE","RESOURCE_MOVE","RESOURCE_GET","RESOURCE_CLOSE","TASK_RELEASE"};
      out << format_inst(names[static_cast<unsigned>(opcode)-121], "r"+std::to_string(inst.dst)+", r"+std::to_string(inst.task));
      break;
    }
    case Opcode::TaskJoin: {
      const TaskBinaryInst inst = read_inst<TaskBinaryInst>(code.instructions, pc);
      pc += sizeof(TaskBinaryInst);
      out << format_inst("TASK_JOIN", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task));
      break;
    }
    case Opcode::TaskCancel: {
      const TaskBinaryInst inst = read_inst<TaskBinaryInst>(code.instructions, pc);
      pc += sizeof(TaskBinaryInst);
      out << format_inst("TASK_CANCEL", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task));
      break;
    }
    case Opcode::TaskCancelled: {
      const TaskBinaryInst inst = read_inst<TaskBinaryInst>(code.instructions, pc);
      pc += sizeof(TaskBinaryInst);
      out << format_inst("TASK_CANCELLED", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task));
      break;
    }
    case Opcode::TaskError: {
      const TaskBinaryInst inst = read_inst<TaskBinaryInst>(code.instructions, pc);
      pc += sizeof(TaskBinaryInst);
      out << format_inst("TASK_ERROR", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task));
      break;
    }
    case Opcode::TaskSend:
    case Opcode::TaskTrySend:
    case Opcode::TaskEmit:
    case Opcode::TaskTryEmit: {
      const TaskSendInst inst = read_inst<TaskSendInst>(code.instructions, pc);
      pc += sizeof(TaskSendInst);
      const char* name = "TASK_SEND";
      if (opcode == Opcode::TaskTrySend) name = "TASK_TRY_SEND";
      if (opcode == Opcode::TaskEmit) name = "TASK_EMIT";
      if (opcode == Opcode::TaskTryEmit) name = "TASK_TRY_EMIT";
      out << format_inst(name, "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task) + ", r" + std::to_string(inst.value));
      break;
    }
    case Opcode::TaskReceive:
    case Opcode::TaskTryReceive:
    case Opcode::TaskRecv:
    case Opcode::TaskTryRecv:
    case Opcode::TaskSendResult:
    case Opcode::TaskTrySendResult:
    case Opcode::TaskEmitResult:
    case Opcode::TaskTryEmitResult: {
      const TaskSendInst inst = read_inst<TaskSendInst>(code.instructions, pc);
      pc += sizeof(TaskSendInst);
      const char* name = "TASK_SEND_RESULT";
      if (opcode == Opcode::TaskTrySendResult) name = "TASK_TRY_SEND_RESULT";
      if (opcode == Opcode::TaskEmitResult) name = "TASK_EMIT_RESULT";
      if (opcode == Opcode::TaskTryEmitResult) name = "TASK_TRY_EMIT_RESULT";
      out << format_inst(name, "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task)
          + ", r" + std::to_string(inst.value));
      break;
    }
    case Opcode::TaskReceiveResult:
    case Opcode::TaskTryReceiveResult:
    case Opcode::TaskRecvResult:
    case Opcode::TaskTryRecvResult: {
      const TaskBinaryInst inst = read_inst<TaskBinaryInst>(code.instructions, pc);
      pc += sizeof(TaskBinaryInst);
      const char* name = "TASK_RECEIVE_RESULT";
      if (opcode == Opcode::TaskTryReceiveResult) name = "TASK_TRY_RECEIVE_RESULT";
      if (opcode == Opcode::TaskRecvResult) name = "TASK_RECV_RESULT";
      if (opcode == Opcode::TaskTryRecvResult) name = "TASK_TRY_RECV_RESULT";
      out << format_inst(name, "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task));
      break;
    }
    case Opcode::TaskJoinResult:
    case Opcode::TaskTryJoin: {
      const TaskBinaryInst inst = read_inst<TaskBinaryInst>(code.instructions, pc);
      pc += sizeof(TaskBinaryInst);
      const char* name = opcode == Opcode::TaskJoinResult ? "TASK_JOIN_RESULT" : "TASK_TRY_JOIN";
      out << format_inst(name, "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task));
      break;
    }
    case Opcode::TaskFail: {
      const TaskSendInst inst = read_inst<TaskSendInst>(code.instructions, pc);
      pc += sizeof(TaskSendInst);
      out << format_inst("TASK_FAIL", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task)
          + ", r" + std::to_string(inst.value));
      break;
    }
    case Opcode::TaskCloseInput: {
      const TaskBinaryInst inst = read_inst<TaskBinaryInst>(code.instructions, pc);
      pc += sizeof(TaskBinaryInst);
      const char* name = "TASK_RECEIVE";
      if (opcode == Opcode::TaskTryReceive) name = "TASK_TRY_RECEIVE";
      if (opcode == Opcode::TaskRecv) name = "TASK_RECV";
      if (opcode == Opcode::TaskTryRecv) name = "TASK_TRY_RECV";
      if (opcode == Opcode::TaskCloseInput) name = "TASK_CLOSE_INPUT";
      out << format_inst(name, "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.task));
      break;
    }
    case Opcode::LoadGlobal: {
      const LoadGlobalInst inst = read_inst<LoadGlobalInst>(code.instructions, pc);
      pc += sizeof(LoadGlobalInst);
      out << format_inst("LOAD_GLOBAL", "r" + std::to_string(inst.dst) + ", g" + std::to_string(inst.global_index));
      break;
    }
    case Opcode::StoreGlobal: {
      const StoreGlobalInst inst = read_inst<StoreGlobalInst>(code.instructions, pc);
      pc += sizeof(StoreGlobalInst);
      out << format_inst("STORE_GLOBAL", "g" + std::to_string(inst.global_index) + ", r" + std::to_string(inst.src));
      break;
    }
    case Opcode::Mov: {
      const MovInst inst = read_inst<MovInst>(code.instructions, pc);
      pc += sizeof(MovInst);
      out << format_inst("MOV", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.src));
      break;
    }
    case Opcode::Fail: {
      const auto message = read_inst<std::uint32_t>(code.instructions, pc);
      pc += 4;
      out << format_inst("FAIL", std::to_string(message));
      break;
    }
    case Opcode::TestType: {
      const auto inst = read_inst<MovInst>(code.instructions, pc);
      const auto kind = read_inst<std::uint8_t>(code.instructions, pc + 4);
      const auto layout = read_inst<std::uint32_t>(code.instructions, pc + 5);
      pc += 9;
      out << format_inst("TEST_TYPE", "r" + std::to_string(inst.dst) + ", r" +
                                          std::to_string(inst.src) + ", " +
                                          std::to_string(kind) + ", " +
                                          std::to_string(layout));
      break;
    }
    case Opcode::LoadTypeId: {
      const MovInst inst = read_inst<MovInst>(code.instructions, pc);
      pc += sizeof(MovInst);
      out << format_inst("LOAD_TYPE_ID", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.src));
      break;
    }
    case Opcode::CvtInt: case Opcode::CvtFloat: case Opcode::CvtDouble: {
      const MovInst inst=read_inst<MovInst>(code.instructions,pc); pc+=sizeof(inst);
      const auto* name=opcode==Opcode::CvtInt ? "CVT_INT" : opcode==Opcode::CvtFloat ? "CVT_FLOAT" : "CVT_DOUBLE";
      out << format_inst(name,"r"+std::to_string(inst.dst)+", r"+std::to_string(inst.src)); break;
    }
    case Opcode::StoreField: {
      const auto inst=read_inst<AbcInst>(code.instructions,pc); pc+=sizeof(inst);
      out << format_inst("STORE_FIELD","r"+std::to_string(inst.dst)+", f"+std::to_string(inst.lhs)+", r"+std::to_string(inst.rhs)); break;
    }
    case Opcode::AllocCell: {
      const std::uint16_t dst = read_inst<std::uint16_t>(code.instructions, pc);
      pc += sizeof(std::uint16_t);
      out << format_inst("ALLOC_CELL", "r" + std::to_string(dst));
      break;
    }
    case Opcode::LoadCell: {
      const std::uint16_t dst = read_u16(code.instructions, pc);
      const std::uint16_t cell = read_u16(code.instructions, pc + 2);
      pc += 4;
      out << format_inst("LOAD_CELL", "r" + std::to_string(dst) + ", r" + std::to_string(cell));
      break;
    }
    case Opcode::StoreCell: {
      const std::uint16_t cell = read_u16(code.instructions, pc);
      const std::uint16_t src = read_u16(code.instructions, pc + 2);
      pc += 4;
      out << format_inst("STORE_CELL", "r" + std::to_string(cell) + ", r" + std::to_string(src));
      break;
    }
    case Opcode::BitNotI: {
      const MovInst inst = read_inst<MovInst>(code.instructions, pc);
      pc += sizeof(MovInst);
      out << format_inst("BIT_NOT_I", "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.src));
      break;
    }
    case Opcode::Cmp: {
      const std::uint8_t kind = read_u8(code.instructions, pc);
      const std::uint16_t dst = read_u16(code.instructions, pc + 1);
      const std::uint16_t lhs = read_u16(code.instructions, pc + 3);
      const std::uint16_t rhs = read_u16(code.instructions, pc + 5);
      pc += 7;
      out << format_inst(
          "CMP",
          std::string(cmp_kind_name(kind)) + ", r" + std::to_string(dst) + ", r" + std::to_string(lhs) + ", r"
              + std::to_string(rhs));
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
    case Opcode::AddS: case Opcode::FormatString: case Opcode::AddAny: case Opcode::MulAny: {
      const AbcInst inst = read_inst<AbcInst>(code.instructions, pc);
      pc += sizeof(AbcInst);
      const char* name = nullptr;
      switch (opcode) {
        case Opcode::AddI:
          name = "ADD_I";
          break;
        case Opcode::SubI:
          name = "SUB_I";
          break;
        case Opcode::MulI:
          name = "MUL_I";
          break;
        case Opcode::DivI:
          name = "DIV_I";
          break;
        case Opcode::ModI:
          name = "MOD_I";
          break;
        case Opcode::BitAndI:
          name = "BIT_AND_I";
          break;
        case Opcode::BitOrI:
          name = "BIT_OR_I";
          break;
        case Opcode::BitXorI:
          name = "BIT_XOR_I";
          break;
        case Opcode::ShlI:
          name = "SHL_I";
          break;
        case Opcode::ShrI:
          name = "SHR_I";
          break;
        case Opcode::AddF:
          name = "ADD_F";
          break;
        case Opcode::SubF:
          name = "SUB_F";
          break;
        case Opcode::MulF:
          name = "MUL_F";
          break;
        case Opcode::DivF:
          name = "DIV_F";
          break;
        case Opcode::AddD:
          name = "ADD_D";
          break;
        case Opcode::SubD:
          name = "SUB_D";
          break;
        case Opcode::MulD:
          name = "MUL_D";
          break;
        case Opcode::DivD:
          name = "DIV_D";
          break;
        case Opcode::AddS: name = "ADD_S"; break;
        case Opcode::FormatString: name = "FORMAT_STRING"; break;
        case Opcode::AddAny: name = "ADD_ANY"; break;
        case Opcode::MulAny: name = "MUL_ANY"; break;
        default:
          name = "ARITH";
          break;
      }
      out << format_inst(
          name,
          "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.lhs) + ", r" + std::to_string(inst.rhs));
      break;
    }
    case Opcode::Jmp: {
      const std::int32_t offset = read_i32(code.instructions, pc);
      pc += 4;
      out << format_inst("JMP", std::to_string(offset));
      break;
    }
    case Opcode::JmpIfFalse: {
      const std::uint16_t cond = read_u16(code.instructions, pc);
      const std::int32_t offset = read_i32(code.instructions, pc + 2);
      pc += 6;
      out << format_inst("JMP_IF_FALSE", "r" + std::to_string(cond) + ", " + std::to_string(offset));
      break;
    }
    case Opcode::MakeClosure: {
      const std::uint16_t dst = read_u16(code.instructions, pc);
      const std::uint32_t code_id = read_u32(code.instructions, pc + 2);
      const std::uint16_t capture_count = read_u16(code.instructions, pc + 6);
      pc += k_make_closure_header_size;
      std::ostringstream operands;
      operands << "r" << dst << ", code#" << code_id;
      for (std::uint16_t i = 0; i < capture_count; ++i) {
        const std::uint16_t capture = read_u16(code.instructions, pc);
        pc += sizeof(std::uint16_t);
        operands << ", r" << capture;
      }
      out << format_inst("MAKE_CLOSURE", operands.str());
      break;
    }
    case Opcode::MakeRecord: {
      const std::uint16_t dst = read_u16(code.instructions, pc);
      const std::uint32_t type_id = read_u32(code.instructions, pc + 2);
      const std::uint16_t field_count = read_u16(code.instructions, pc + 6);
      pc += k_make_record_header_size;
      std::ostringstream operands;
      operands << "r" << dst << ", type#" << type_id;
      for (std::uint16_t i = 0; i < field_count; ++i) {
        const std::uint16_t field = read_u16(code.instructions, pc);
        pc += sizeof(std::uint16_t);
        operands << ", r" << field;
      }
      out << format_inst("MAKE_RECORD", operands.str());
      break;
    }
    case Opcode::LoadField: {
      const LoadFieldInst inst = read_inst<LoadFieldInst>(code.instructions, pc);
      pc += sizeof(LoadFieldInst);
      out << format_inst(
          "LOAD_FIELD",
          "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.record) + ", f" + std::to_string(inst.field_index));
      break;
    }
    case Opcode::BindMethod: {
      const BindMethodInstHeader inst = read_inst<BindMethodInstHeader>(code.instructions, pc);
      pc += k_bind_method_header_size;
      out << format_inst(
          "BIND_METHOD",
          "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.recv)
          + ", sid#" + std::to_string(inst.method_name_sid)
          + ", ov#" + std::to_string(inst.overload_key));
      break;
    }
    case Opcode::Autodiff: {
      out << "AUTODIFF";
      for (int i=0;i<4;++i) out << (i ? ", " : " ") << read_u16(code.instructions,pc+i*2);
      pc+=8; break;
    }
    case Opcode::NewTensor: {
      out << "NEW_TENSOR";
      for (int i=0;i<6;++i) out << (i ? ", " : " ") << read_u16(code.instructions,pc+i*2);
      pc+=12;
      break;
    }
    case Opcode::NewArray: {
      const NewArrayInst inst = read_inst<NewArrayInst>(code.instructions, pc);
      pc += sizeof(NewArrayInst);
      out << format_inst(
          "NEW_ARRAY",
          "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.size) + ", default#" + std::to_string(inst.default_kind));
      break;
    }
    case Opcode::ArrayGet: {
      const ArrayGetInst inst = read_inst<ArrayGetInst>(code.instructions, pc);
      pc += sizeof(ArrayGetInst);
      out << format_inst(
          "ARRAY_GET",
          "r" + std::to_string(inst.dst) + ", r" + std::to_string(inst.array) + ", r" + std::to_string(inst.index));
      break;
    }
    case Opcode::ArraySet: {
      const ArraySetInst inst = read_inst<ArraySetInst>(code.instructions, pc);
      pc += sizeof(ArraySetInst);
      out << format_inst(
          "ARRAY_SET",
          "r" + std::to_string(inst.array) + ", r" + std::to_string(inst.index) + ", r" + std::to_string(inst.src));
      break;
    }
    case Opcode::MakeTuple:
    case Opcode::MakeArray: {
      const std::uint16_t dst = read_u16(code.instructions, pc);
      const std::uint16_t item_count = read_u16(code.instructions, pc + 2);
      pc += k_make_array_header_size;
      std::ostringstream operands;
      operands << "r" << dst;
      for (std::uint16_t i = 0; i < item_count; ++i) {
        const std::uint16_t item = read_u16(code.instructions, pc);
        pc += sizeof(std::uint16_t);
        operands << ", r" << item;
      }
      out << format_inst(opcode==Opcode::MakeTuple ? "MAKE_TUPLE" : "MAKE_ARRAY", operands.str());
      break;
    }
    case Opcode::Call: {
      const std::uint16_t dst = read_u16(code.instructions, pc);
      const std::uint16_t callee = read_u16(code.instructions, pc + 2);
      const std::uint16_t arg_count = read_u16(code.instructions, pc + 4);
      pc += sizeof(CallInstHeader);
      std::ostringstream operands;
      operands << "r" << dst << ", r" << callee;
      for (std::uint16_t i = 0; i < arg_count; ++i) {
        const std::uint16_t arg = read_u16(code.instructions, pc);
        pc += sizeof(std::uint16_t);
        operands << ", r" << arg;
      }
      out << format_inst("CALL", operands.str());
      break;
    }
    case Opcode::DeviceCall: {
      const std::uint16_t dst = read_u16(code.instructions, pc);
      const std::uint16_t kernel = read_u16(code.instructions, pc + 2);
      const std::uint16_t arg_count = read_u16(code.instructions, pc + 4);
      pc += sizeof(DeviceCallInstHeader);
      std::ostringstream operands;
      operands << "r" << dst << ", kernel#" << kernel;
      for (std::uint16_t i = 0; i < arg_count; ++i) {
        const std::uint16_t arg = read_u16(code.instructions, pc);
        pc += sizeof(std::uint16_t);
        operands << ", r" << arg;
      }
      out << format_inst("DEVICE_CALL", operands.str());
      break;
    }
    case Opcode::Return: {
      const ReturnInst inst = read_inst<ReturnInst>(code.instructions, pc);
      pc += sizeof(ReturnInst);
      out << format_inst("RETURN", "r" + std::to_string(inst.src));
      break;
    }
    case Opcode::Print: {
      const PrintInst inst = read_inst<PrintInst>(code.instructions, pc);
      pc += sizeof(PrintInst);
      out << format_inst("PRINT", "r" + std::to_string(inst.src));
      break;
    }
    case Opcode::LoadTrue: {
      const std::uint16_t dst = read_inst<std::uint16_t>(code.instructions, pc);
      pc += sizeof(std::uint16_t);
      out << format_inst("LOAD_TRUE", "r" + std::to_string(dst));
      break;
    }
    case Opcode::LoadFalse: {
      const std::uint16_t dst = read_inst<std::uint16_t>(code.instructions, pc);
      pc += sizeof(std::uint16_t);
      out << format_inst("LOAD_FALSE", "r" + std::to_string(dst));
      break;
    }
    case Opcode::LoadUnit: {
      const std::uint16_t dst = read_inst<std::uint16_t>(code.instructions, pc);
      pc += sizeof(std::uint16_t);
      out << format_inst("LOAD_UNIT", "r" + std::to_string(dst));
      break;
    }
  }
  if (out.str().empty()) throw std::runtime_error("unknown opcode "+std::to_string(static_cast<unsigned>(opcode)));
  return out.str();
}

void dump_header(const BytecodeImage& image) {
  const FileHeader& h = image.header;
  std::cout << "Header\n";
  std::cout << "  magic: 0x" << std::hex << std::setw(8) << std::setfill('0') << h.magic << std::dec << "\n";
  std::cout << "  version: " << h.major_version << "." << h.minor_version << "\n";
  std::cout << "  format_flags: " << h.format_flags << "\n";
  std::cout << "  section_count: " << h.section_count << "\n";
  std::cout << "  string_pool_off: " << h.string_pool_off << "\n";
  std::cout << "  string_pool_size: " << h.string_pool_size << "\n";
  std::cout << "  section_table_off: " << h.section_table_off << "\n";
  std::cout << "  file_size: " << h.file_size << "\n";
  std::cout << "  checksum: " << h.checksum << "\n";
}

void dump_sections(const BytecodeImage& image) {
  std::cout << "Sections\n";
  for (std::size_t i = 0; i < image.sections.size(); ++i) {
    const SectionEntry& section = image.sections[i];
    std::cout << "  [" << i << "] " << section_kind_name(section.kind)
              << " offset=" << section.offset
              << " size=" << section.size
              << " count=" << section.count
              << " flags=" << section.flags
              << " align=" << section.align << "\n";
  }
}

void dump_strings(const BytecodeImage& image) {
  std::cout << "Strings\n";
  for (std::size_t i = 0; i < image.strings.size(); ++i) {
    std::cout << "  [" << i << "] " << std::quoted(image.strings[i]) << "\n";
  }
}

void dump_consts(const BytecodeImage& image) {
  std::cout << "Consts\n";
  for (std::size_t i = 0; i < image.consts.size(); ++i) {
    const ConstValue& constant = image.consts[i];
    std::cout << "  [" << i << "] " << const_tag_name(constant.tag)
              << " = " << const_payload_string(image, constant) << "\n";
  }
}

void dump_globals(const BytecodeImage& image) {
  std::cout << "Globals\n";
  for (std::size_t i = 0; i < image.globals.size(); ++i) {
    const GlobalDefinition& global = image.globals[i];
    std::cout << "  [" << i << "] name=" << std::quoted(safe_string(image, global.name_sid))
              << " init=" << global_init_kind_name(global.init_kind)
              << " ref=" << global.init_ref
              << " flags=" << global.flags << "\n";
  }
}

void dump_types(const BytecodeImage& image) {
  std::cout << "Types\n";
  for (std::size_t i = 0; i < image.record_types.size(); ++i) {
    const RecordType& record_type = image.record_types[i];
    std::cout << "  [" << i << "] type#" << record_type.type_id
              << " name=" << std::quoted(safe_string(image, record_type.name_sid));
    std::cout << " kind="
              << (record_type.klass_kind == KlassKind::VariantConstructor ? "variant-constructor" : "record");
    std::cout << " fields=";
    if (record_type.field_name_sids.empty()) {
      std::cout << "<none>";
    } else {
      for (std::size_t j = 0; j < record_type.field_name_sids.size(); ++j) {
        if (j != 0) {
          std::cout << ", ";
        }
        std::cout << safe_string(image, record_type.field_name_sids[j]);
      }
    }
    std::cout << " methods=";
    if (record_type.method_table.empty()) {
      std::cout << "<none>";
    } else {
      for (std::size_t j = 0; j < record_type.method_table.size(); ++j) {
        if (j != 0) {
          std::cout << ", ";
        }
        const MethodDefinitionRaw& method = record_type.method_table[j];
        std::cout << safe_string(image, method.name_sid) << "@ov" << method.overload_key << "->code#" << method.code_id;
      }
    }
    std::cout << "\n";
  }
}

void dump_type_metadata(const BytecodeImage& image) {
  const auto& metadata = image.type_metadata;
  if (!metadata.present) return;
  std::cout << "StaticTypes count=" << metadata.types.size()
            << " symbols=" << metadata.symbols.size()
            << " modules=" << metadata.modules.size() << "\n";
  auto value = [](ValueType v) {
    return std::string(v.form == ValueForm::Cell ? "Cell<type#" : "type#") +
           std::to_string(v.type) + (v.form == ValueForm::Cell ? ">" : "");
  };
  for (const auto& c : metadata.codes) {
    std::cout << "  code#" << c.code_id << " complete=" << c.complete
              << " params=[";
    for (auto v : c.params) std::cout << value(v) << ' ';
    std::cout << "] result=" << value(c.result) << " captures=[";
    for (auto v : c.captures) std::cout << value(v) << ' ';
    std::cout << "] definitions=" << c.definitions.size()
              << " joins=" << c.joins.size() << "\n";
  }
}

void dump_entry(const BytecodeImage& image) {
  std::cout << "Entry\n";
  std::cout << "  entry_code_id: " << image.entry.entry_code_id << "\n";
  std::cout << "  module_name: " << std::quoted(safe_string(image, image.entry.module_name_sid)) << "\n";
}

void dump_code_objects(const BytecodeImage& image) {
  std::cout << "CodeObjects\n";
  for (const CodeObject& code : image.codes) {
    std::cout << "  code#" << code.code_id
              << " name=" << std::quoted(safe_string(image, code.name_sid))
              << " qualname=" << std::quoted(safe_string(image, code.qualname_sid)) << "\n";
    std::cout << "    flags=" << code.flags
              << " registers=" << code.register_count
              << " params=" << code.param_count
              << " captures=" << code.capture_count
              << " locals=" << code.local_count
              << " max_call_args=" << code.max_call_args << "\n";
    std::cout << "    const_refs:";
    if (code.const_refs.empty()) {
      std::cout << " <none>\n";
    } else {
      std::cout << "\n";
      for (std::size_t i = 0; i < code.const_refs.size(); ++i) {
        const std::uint32_t const_id = code.const_refs[i];
        std::cout << "      k" << i << " -> const#" << const_id;
        if (const_id < image.consts.size()) {
          std::cout << " (" << const_tag_name(image.consts[const_id].tag)
                    << " " << const_payload_string(image, image.consts[const_id]) << ")";
        }
        std::cout << "\n";
      }
    }
    std::cout << "    instructions:\n";
    std::size_t pc = 0;
    while (pc < code.instructions.size()) {
      const std::size_t inst_pc = pc;
      std::cout << "      " << std::setw(4) << inst_pc << "  " << decode_instruction(code, pc) << "\n";
    }
  }
}

void dump_hex_range(const std::vector<std::uint8_t>& bytes, std::size_t base_offset, std::size_t size) {
  const std::size_t end = base_offset + size;
  for (std::size_t line = base_offset; line < end; line += 16) {
    const std::size_t line_end = std::min(line + 16, end);
    std::cout << "    " << std::setw(8) << std::setfill('0') << std::hex << line << "  ";
    for (std::size_t i = line; i < line + 16; ++i) {
      if (i < line_end) {
        std::cout << std::setw(2) << static_cast<unsigned>(bytes[i]) << " ";
      } else {
        std::cout << "   ";
      }
    }
    std::cout << " ";
    for (std::size_t i = line; i < line_end; ++i) {
      const unsigned char ch = bytes[i];
      if (ch >= 32 && ch <= 126) {
        std::cout << static_cast<char>(ch);
      } else {
        std::cout << ".";
      }
    }
    std::cout << std::dec << "\n";
  }
}

void dump_raw_sections(const BytecodeImage& image, const std::vector<std::uint8_t>& bytes) {
  std::cout << "RawSections\n";
  for (std::size_t i = 0; i < image.sections.size(); ++i) {
    const SectionEntry& section = image.sections[i];
    std::cout << "  [" << i << "] " << section_kind_name(section.kind)
              << " offset=" << section.offset
              << " size=" << section.size << "\n";
    const std::size_t offset = section.offset;
    const std::size_t size = section.size;
    if (offset + size > bytes.size()) {
      std::cout << "    <invalid-range>\n";
      continue;
    }
    if (size == 0) {
      std::cout << "    <empty>\n";
      continue;
    }
    dump_hex_range(bytes, offset, size);
  }
}

void print_usage() {
  std::cerr << "Usage: bcdump [--raw] <bytecode-file>\n";
}

}  // namespace

int main(int argc, char** argv) {
  bool dump_raw = false;
  std::string path;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--raw") {
      dump_raw = true;
    } else if (path.empty()) {
      path = arg;
    } else {
      print_usage();
      return 1;
    }
  }

  if (path.empty()) {
    print_usage();
    return 1;
  }

  try {
    const std::vector<std::uint8_t> raw_bytes = read_all_bytes(path);
    Loader loader;
    const BytecodeImage image = loader.load_file(path);
    dump_header(image);
    dump_sections(image);
    dump_strings(image);
    dump_consts(image);
    dump_types(image);
    dump_type_metadata(image);
    dump_globals(image);
    dump_entry(image);
    dump_code_objects(image);
    if (dump_raw) {
      dump_raw_sections(image, raw_bytes);
    }
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "bcdump error: " << ex.what() << "\n";
    return 2;
  }
}
