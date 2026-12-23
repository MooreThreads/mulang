// First AOT vertical slice for Mulang.
//
// This file intentionally keeps the first implementation compact: it decodes
// the existing register bytecode, builds a restricted SSA HIR for scalar
// integer/bool/unit functions, lowers it to a target-independent LIR, runs a
// linear-scan register allocator, and emits AArch64 GNU assembly.  The
// compiler stops at assembly; gcc/g++ performs assembly and linking.

#include "mulang_aot/aot.hpp"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mulang_vm/format.hpp"
#include "mulang_vm/image.hpp"
#include "mulang_vm/loader.hpp"

namespace mulang_aot {
namespace {

using mulang_vm::CodeObject;
using mulang_vm::ConstTag;
using mulang_vm::CmpKind;
using mulang_vm::GlobalInitKind;
using mulang_vm::Opcode;

struct AotError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

[[noreturn]] void fail(const std::string& message) { throw AotError(message); }

std::string opcode_name(Opcode op) {
  switch (op) {
    case Opcode::LoadConst: return "LOAD_CONST";
    case Opcode::LoadGlobal: return "LOAD_GLOBAL";
    case Opcode::StoreGlobal: return "STORE_GLOBAL";
    case Opcode::Mov: return "MOV";
    case Opcode::AddI: return "ADD_I";
    case Opcode::SubI: return "SUB_I";
    case Opcode::MulI: return "MUL_I";
    case Opcode::DivI: return "DIV_I";
    case Opcode::Cmp: return "CMP";
    case Opcode::Jmp: return "JMP";
    case Opcode::JmpIfFalse: return "JMP_IF_FALSE";
    case Opcode::Call: return "CALL";
    case Opcode::Return: return "RETURN";
    case Opcode::Print: return "PRINT";
    case Opcode::LoadTrue: return "LOAD_TRUE";
    case Opcode::LoadFalse: return "LOAD_FALSE";
    case Opcode::LoadUnit: return "LOAD_UNIT";
    case Opcode::AllocCell: return "ALLOC_CELL";
    case Opcode::LoadCell: return "LOAD_CELL";
    case Opcode::StoreCell: return "STORE_CELL";
    case Opcode::ModI: return "MOD_I";
    default: return "OPCODE_" + std::to_string(static_cast<unsigned>(op));
  }
}

std::uint8_t read_u8(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 1 > bytes.size()) fail("instruction decode overflow");
  return bytes[offset];
}

std::uint16_t read_u16(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 2 > bytes.size()) fail("instruction decode overflow");
  return static_cast<std::uint16_t>(bytes[offset]) |
         (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
}

std::int32_t read_i32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  if (offset + 4 > bytes.size()) fail("instruction decode overflow");
  const std::uint32_t value = static_cast<std::uint32_t>(bytes[offset]) |
                              (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
                              (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
                              (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
  return static_cast<std::int32_t>(value);
}

struct DecodedInst {
  std::size_t pc = 0;
  Opcode op = Opcode::Mov;
  std::size_t next = 0;
  std::uint16_t dst = 0;
  std::uint16_t lhs = 0;
  std::uint16_t rhs = 0;
  std::uint16_t index = 0;
  std::uint8_t kind = 0;
  std::int64_t imm = 0;
  std::size_t target = 0;
  std::vector<std::uint16_t> args;
};

struct DecodedCode {
  const CodeObject* code = nullptr;
  std::vector<DecodedInst> insts;
  std::unordered_map<std::size_t, std::size_t> pc_to_inst;
};

DecodedCode decode_code(const CodeObject& code) {
  DecodedCode decoded;
  decoded.code = &code;
  const auto& bytes = code.instructions;
  std::size_t pc = 0;
  while (pc < bytes.size()) {
    DecodedInst inst;
    inst.pc = pc;
    inst.op = static_cast<Opcode>(read_u8(bytes, pc));
    switch (inst.op) {
      case Opcode::LoadConst:
        inst.dst = read_u16(bytes, pc + 1);
        inst.index = read_u16(bytes, pc + 3);
        inst.next = pc + 5;
        break;
      case Opcode::MakeClosure: {
        inst.dst = read_u16(bytes, pc + 1);
        inst.imm = static_cast<std::uint32_t>(read_i32(bytes, pc + 3));
        const auto count = read_u16(bytes, pc + 7);
        if (count != 0)
          fail(
              "closures with captures are not supported in the AOT scalar "
              "subset");
        inst.next = pc + 9;
        break;
      }
      case Opcode::LoadGlobal:
        inst.dst = read_u16(bytes, pc + 1);
        inst.index = read_u16(bytes, pc + 3);
        inst.next = pc + 5;
        break;
      case Opcode::Mov:
        inst.dst = read_u16(bytes, pc + 1);
        inst.lhs = read_u16(bytes, pc + 3);
        inst.next = pc + 5;
        break;
      case Opcode::AddI:
      case Opcode::SubI:
      case Opcode::MulI:
      case Opcode::DivI:
      case Opcode::ModI:
        inst.dst = read_u16(bytes, pc + 1);
        inst.lhs = read_u16(bytes, pc + 3);
        inst.rhs = read_u16(bytes, pc + 5);
        inst.next = pc + 7;
        break;
      case Opcode::Cmp:
        inst.kind = read_u8(bytes, pc + 1);
        inst.dst = read_u16(bytes, pc + 2);
        inst.lhs = read_u16(bytes, pc + 4);
        inst.rhs = read_u16(bytes, pc + 6);
        inst.next = pc + 8;
        break;
      case Opcode::Jmp: {
        const std::int32_t offset = read_i32(bytes, pc + 1);
        inst.next = pc + 5;
        const std::int64_t target = static_cast<std::int64_t>(inst.next) + offset;
        if (target < 0 || static_cast<std::size_t>(target) > bytes.size()) {
          fail("jump target out of range at pc " + std::to_string(pc));
        }
        inst.target = static_cast<std::size_t>(target);
      } break;
      case Opcode::JmpIfFalse: {
        inst.lhs = read_u16(bytes, pc + 1);
        const std::int32_t offset = read_i32(bytes, pc + 3);
        inst.next = pc + 7;
        const std::int64_t target = static_cast<std::int64_t>(inst.next) + offset;
        if (target < 0 || static_cast<std::size_t>(target) > bytes.size()) {
          fail("conditional jump target out of range at pc " + std::to_string(pc));
        }
        inst.target = static_cast<std::size_t>(target);
      } break;
      case Opcode::Call: {
        inst.dst = read_u16(bytes, pc + 1);
        inst.lhs = read_u16(bytes, pc + 3);
        const std::uint16_t count = read_u16(bytes, pc + 5);
        inst.next = pc + 7;
        for (std::uint16_t i = 0; i < count; ++i) {
          inst.args.push_back(read_u16(bytes, inst.next));
          inst.next += 2;
        }
      } break;
      case Opcode::Return:
      case Opcode::Print:
      case Opcode::LoadTrue:
      case Opcode::LoadFalse:
      case Opcode::LoadUnit:
      case Opcode::AllocCell:
        inst.dst = read_u16(bytes, pc + 1);
        inst.next = pc + 3;
        break;
      case Opcode::LoadCell:
        inst.dst = read_u16(bytes, pc + 1);
        inst.lhs = read_u16(bytes, pc + 3);
        inst.next = pc + 5;
        break;
      case Opcode::StoreCell:
        inst.lhs = read_u16(bytes, pc + 1);
        inst.rhs = read_u16(bytes, pc + 3);
        inst.next = pc + 5;
        break;
      default:
        fail("unsupported opcode " + opcode_name(inst.op) + " at pc " +
             std::to_string(pc) + " (AOT scalar subset)");
    }
    if (inst.next > bytes.size()) fail("instruction extends past code object");
    decoded.pc_to_inst[inst.pc] = decoded.insts.size();
    decoded.insts.push_back(inst);
    pc = inst.next;
  }
  if (pc != bytes.size()) fail("code object does not end on an instruction boundary");
  for (const auto& inst : decoded.insts) {
    if (inst.op == Opcode::Jmp || inst.op == Opcode::JmpIfFalse) {
      if (decoded.pc_to_inst.find(inst.target) == decoded.pc_to_inst.end()) {
        fail("jump target is not an instruction boundary at pc " + std::to_string(inst.pc));
      }
    }
  }
  return decoded;
}

// ---------------------------------------------------------------------------
// HIR: restricted SSA with explicit cells as memory.

enum class Kind { Int, Bool, Unit, Cell, Func, Unknown };

struct HirInst {
  enum class Op {
    Param,
    ConstInt,
    ConstBool,
    ConstUnit,
    FuncConst,
    CellAlloc,
    CellLoad,
    CellStore,
    Mov,
    Bin,
    Cmp,
    Call,
    Print,
    Jump,
    BranchZero,
    Ret,
    Phi,
  };
  Op op = Op::Mov;
  int dst = -1;
  int lhs = -1;
  int rhs = -1;
  std::int64_t imm = 0;
  int aux = 0;
  int target = -1;
  int code = 0;
  std::vector<int> args;
};

struct HirBlock {
  std::vector<HirInst> insts;
  std::vector<int> preds;
};

struct HirFunction {
  const CodeObject* code = nullptr;
  std::uint32_t code_id = 0;
  std::vector<HirBlock> blocks;
  std::vector<Kind> kinds;
  std::vector<int> value_reg;  // value -> source bytecode register
  std::vector<int> params;     // param value ids, in order
  std::vector<int> func_code;  // value -> code_id for FuncConst, else -1
  std::vector<mulang_vm::ValueType> value_types;
  std::vector<std::uint32_t> block_pcs;
  const mulang_vm::CodeTypes* types = nullptr;
  const mulang_vm::TypeMetadata* metadata = nullptr;
  Kind return_kind = Kind::Unknown;
  int entry_block = 0;
};

struct BlockInfo {
  std::size_t begin = 0;
  std::size_t end = 0;
  std::vector<int> succ;
};

struct FunctionBuild {
  const CodeObject* code = nullptr;
  const DecodedCode* decoded = nullptr;
  std::vector<BlockInfo> blocks;
  std::vector<int> pc_block;  // pc -> old block index, -1 if not a leader
};

Kind kind_of(const HirFunction& fn, int value) {
  if (value < 0 || static_cast<std::size_t>(value) >= fn.kinds.size()) {
    fail("HIR kind query for an invalid value");
  }
  return fn.kinds[value];
}

bool is_scalar(Kind kind) {
  return kind == Kind::Int || kind == Kind::Bool || kind == Kind::Unit;
}

Kind scalar_kind(const mulang_vm::TypeMetadata& metadata,
                 mulang_vm::ValueType value) {
  if (value.form == mulang_vm::ValueForm::Cell) return Kind::Cell;
  if (value.type <= 0 ||
      static_cast<std::size_t>(value.type) >= metadata.types.size())
    fail("AOT missing static value type");
  switch (metadata.types[value.type].tag) {
    case mulang_vm::TypeTag::Int:
      return Kind::Int;
    case mulang_vm::TypeTag::Bool:
      return Kind::Bool;
    case mulang_vm::TypeTag::Unit:
      return Kind::Unit;
    case mulang_vm::TypeTag::Func:
      return Kind::Func;
    default:
      fail("unsupported static type in AOT scalar subset");
  }
}

HirFunction build_hir(const mulang_vm::BytecodeImage& image,
                      const FunctionBuild& build) {
  const CodeObject& code = *build.code;
  if (code.capture_count != 0) {
    fail("closures are not supported in the AOT scalar subset (code " +
         std::to_string(code.code_id) + ")");
  }
  HirFunction fn;
  fn.code = &code;
  fn.code_id = code.code_id;
  fn.entry_block = 0;
  fn.metadata = &image.type_metadata;
  fn.types = mulang_vm::find_code_types(image.type_metadata, code.code_id);
  if (!fn.types || !fn.types->complete)
    fail("AOT requires complete frontend type metadata for code " +
         std::to_string(code.code_id) + "; rebuild with the current frontend");
  fn.return_kind = scalar_kind(image.type_metadata, fn.types->result);
  std::map<std::size_t, mulang_vm::ValueType> definition_types;
  for (auto d : fn.types->definitions) definition_types.emplace(d.pc, d.value);

  // Leaders: entry, jump targets, and the instruction after a terminator.
  std::set<std::size_t> leader_indices;
  if (!build.decoded->insts.empty()) leader_indices.insert(0);
  for (std::size_t i = 0; i < build.decoded->insts.size(); ++i) {
    const DecodedInst& inst = build.decoded->insts[i];
    if (inst.op == Opcode::Jmp || inst.op == Opcode::JmpIfFalse) {
      const auto target = build.decoded->pc_to_inst.find(inst.target);
      if (target == build.decoded->pc_to_inst.end()) fail("unknown jump target");
      leader_indices.insert(target->second);
    }
    if (inst.op == Opcode::Jmp || inst.op == Opcode::JmpIfFalse ||
        inst.op == Opcode::Return) {
      if (i + 1 < build.decoded->insts.size()) leader_indices.insert(i + 1);
    }
  }

  std::vector<BlockInfo> old_blocks;
  std::vector<std::size_t> block_starts;
  for (std::size_t i = 0; i < build.decoded->insts.size();) {
    BlockInfo block;
    block.begin = i;
    block_starts.push_back(i);
    ++i;
    while (i < build.decoded->insts.size() &&
           leader_indices.find(i) == leader_indices.end()) {
      ++i;
    }
    block.end = i;
    old_blocks.push_back(std::move(block));
  }

  std::unordered_map<std::size_t, int> index_to_block;
  std::unordered_map<std::size_t, int> pc_to_block;
  for (std::size_t i = 0; i < block_starts.size(); ++i) {
    index_to_block[block_starts[i]] = static_cast<int>(i);
  }
  for (const auto& inst : build.decoded->insts) {
    if (index_to_block.find(build.decoded->pc_to_inst.at(inst.pc)) != index_to_block.end()) {
      pc_to_block[inst.pc] = index_to_block[build.decoded->pc_to_inst.at(inst.pc)];
    }
  }

  // CFG edges.
  for (std::size_t i = 0; i < old_blocks.size(); ++i) {
    BlockInfo& block = old_blocks[i];
    const DecodedInst& last = build.decoded->insts[block.end - 1];
    if (last.op == Opcode::Jmp) {
      const auto it = pc_to_block.find(last.target);
      if (it == pc_to_block.end()) fail("jump target is not a block leader");
      block.succ.push_back(it->second);
    } else if (last.op == Opcode::JmpIfFalse) {
      const auto it = pc_to_block.find(last.target);
      if (it == pc_to_block.end()) fail("branch target is not a block leader");
      block.succ.push_back(it->second);
      if (i + 1 < old_blocks.size()) block.succ.push_back(static_cast<int>(i + 1));
    } else if (last.op != Opcode::Return) {
      if (i + 1 < old_blocks.size()) block.succ.push_back(static_cast<int>(i + 1));
    }
  }

  std::vector<char> reachable(old_blocks.size(), 0);
  if (old_blocks.empty()) fail("AOT empty function");
  std::vector<int> work{0};
  while (!work.empty()) {
    const int current = work.back();
    work.pop_back();
    if (reachable[current]) continue;
    reachable[current] = 1;
    for (const int next : old_blocks[current].succ) {
      if (!reachable[next]) work.push_back(next);
    }
  }

  std::vector<int> old_to_new(old_blocks.size(), -1);
  std::vector<int> new_to_old;
  for (std::size_t i = 0; i < old_blocks.size(); ++i) {
    if (!reachable[i]) continue;
    old_to_new[i] = static_cast<int>(new_to_old.size());
    new_to_old.push_back(static_cast<int>(i));
  }
  if (new_to_old.empty()) fail("empty reachable function");

  fn.blocks.resize(new_to_old.size());
  for (int old : new_to_old)
    fn.block_pcs.push_back(build.decoded->insts[old_blocks[old].begin].pc);

  // Preserve each frontend-typed definition separately. SSA renaming resolves
  // register uses on CFG edges without merging or recovering semantic types.
  std::vector<int> reg_value(code.register_count, -1);
  mulang_vm::ValueType current_type;
  auto new_value = [&](std::uint16_t reg, Kind expected) -> int {
    if (reg >= reg_value.size()) fail("register index out of range");
    const Kind kind = scalar_kind(image.type_metadata, current_type);
    if (expected != Kind::Unknown && expected != kind)
      fail("AOT instruction/frontend type mismatch");
    const int id = static_cast<int>(fn.kinds.size());
    fn.kinds.push_back(kind);
    fn.value_reg.push_back(static_cast<int>(reg));
    fn.func_code.push_back(-1);
    fn.value_types.push_back(current_type);
    reg_value[reg] = id;
    return id;
  };
  auto use_value = [&](std::uint16_t reg) -> int {
    if (reg >= reg_value.size() || reg_value[reg] < 0) {
      fail("use of undefined register r" + std::to_string(reg) +
           " in code " + std::to_string(code.code_id));
    }
    return reg_value[reg];
  };

  // Parameters live in registers 0..param_count-1.
  for (std::uint16_t i = 0; i < code.param_count; ++i) {
    current_type = fn.types->params.at(i);
    const int value = new_value(i, Kind::Unknown);
    fn.params.push_back(value);
    HirInst inst;
    inst.op = HirInst::Op::Param;
    inst.dst = value;
    inst.aux = i;
    fn.blocks[0].insts.push_back(std::move(inst));
  }

  for (std::size_t n = 0; n < new_to_old.size(); ++n) {
    const BlockInfo& old = old_blocks[new_to_old[n]];
    for (std::size_t i = old.begin; i < old.end; ++i) {
      const DecodedInst& src = build.decoded->insts[i];
      const auto typed = definition_types.find(src.pc);
      current_type = typed == definition_types.end() ? mulang_vm::ValueType{}
                                                     : typed->second;
      HirInst inst;
      switch (src.op) {
        case Opcode::LoadConst: {
          if (src.index >= code.const_refs.size()) fail("const index out of range");
          const std::uint32_t global = code.const_refs[src.index];
          if (global >= image.consts.size()) fail("global const index out of range");
          const auto& constant = image.consts[global];
          if (constant.tag == ConstTag::Int64) {
            inst.op = HirInst::Op::ConstInt;
            inst.imm = std::get<std::int64_t>(constant.payload);
          } else if (constant.tag == ConstTag::Int32) {
            inst.op = HirInst::Op::ConstInt;
            inst.imm = std::get<std::int32_t>(constant.payload);
          } else if (constant.tag == ConstTag::Bool) {
            inst.op = HirInst::Op::ConstBool;
            inst.imm = std::get<bool>(constant.payload) ? 1 : 0;
          } else if (constant.tag == ConstTag::Unit) {
            inst.op = HirInst::Op::ConstUnit;
          } else {
            fail("unsupported constant kind in AOT scalar subset");
          }
          inst.dst = new_value(src.dst,
                               inst.op == HirInst::Op::ConstInt ? Kind::Int
                               : inst.op == HirInst::Op::ConstBool ? Kind::Bool
                                                                   : Kind::Unit);
          break;
        }
        case Opcode::MakeClosure: {
          inst.op = HirInst::Op::FuncConst;
          inst.imm = src.imm;
          inst.dst = new_value(src.dst, Kind::Func);
          fn.func_code[inst.dst] = static_cast<int>(src.imm);
          break;
        }
        case Opcode::LoadGlobal: {
          if (src.index >= image.globals.size()) fail("global index out of range");
          const auto& global = image.globals[src.index];
          if (global.init_kind != GlobalInitKind::CodeObject) {
            fail("AOT scalar subset only supports code-object globals");
          }
          inst.op = HirInst::Op::FuncConst;
          inst.imm = global.init_ref;
          inst.dst = new_value(src.dst, Kind::Func);
          if (fn.func_code[inst.dst] >= 0 &&
              fn.func_code[inst.dst] != static_cast<int>(global.init_ref)) {
            fail("function register is defined with two different code objects");
          }
          fn.func_code[inst.dst] = static_cast<int>(global.init_ref);
          break;
        }
        case Opcode::Mov: {
          inst.op = HirInst::Op::Mov;
          inst.lhs = use_value(src.lhs);
          inst.dst = new_value(src.dst, Kind::Unknown);
          if (kind_of(fn, inst.lhs) == Kind::Func) {
            fn.func_code[inst.dst] = fn.func_code[inst.lhs];
          }
          break;
        }
        case Opcode::AddI:
        case Opcode::SubI:
        case Opcode::MulI:
        case Opcode::DivI:
        case Opcode::ModI: {
          inst.op = HirInst::Op::Bin;
          inst.aux = static_cast<int>(src.op);
          inst.lhs = use_value(src.lhs);
          inst.rhs = use_value(src.rhs);
          inst.dst = new_value(src.dst, Kind::Int);
          break;
        }
        case Opcode::Cmp: {
          if (src.kind < static_cast<std::uint8_t>(CmpKind::Lt) ||
              src.kind > static_cast<std::uint8_t>(CmpKind::Ne)) {
            fail("invalid comparison kind");
          }
          inst.op = HirInst::Op::Cmp;
          inst.aux = src.kind;
          inst.lhs = use_value(src.lhs);
          inst.rhs = use_value(src.rhs);
          inst.dst = new_value(src.dst, Kind::Bool);
          break;
        }
        case Opcode::Jmp: {
          inst.op = HirInst::Op::Jump;
          inst.target = old_to_new[pc_to_block.at(src.target)];
          break;
        }
        case Opcode::JmpIfFalse: {
          inst.op = HirInst::Op::BranchZero;
          inst.lhs = use_value(src.lhs);
          inst.target = old_to_new[pc_to_block.at(src.target)];
          break;
        }
        case Opcode::Call: {
          const int callee = use_value(src.lhs);
          if (kind_of(fn, callee) != Kind::Func || fn.func_code[callee] < 0) {
            fail("AOT scalar subset requires a statically known code-object callee");
          }
          const int callee_code_id = fn.func_code[callee];
          const CodeObject* callee_code = nullptr;
          for (const auto& candidate : image.codes) {
            if (candidate.code_id == static_cast<std::uint32_t>(callee_code_id)) {
              callee_code = &candidate;
              break;
            }
          }
          if (callee_code == nullptr) fail("callee code object not found");
          if (callee_code->param_count != src.args.size()) {
            fail("CALL argument count mismatch in AOT subset");
          }
          if (callee_code->capture_count != 0) {
            fail("closure callee is not supported in the AOT scalar subset");
          }
          inst.op = HirInst::Op::Call;
          inst.code = callee_code_id;
          for (const auto arg : src.args) {
            const int value = use_value(arg);
            const Kind kind = kind_of(fn, value);
            if (kind == Kind::Cell || kind == Kind::Func) {
              fail("AOT scalar subset cannot pass a cell/function as an argument");
            }
            inst.args.push_back(value);
          }
          inst.dst = new_value(src.dst, Kind::Unknown);
          break;
        }
        case Opcode::Return: {
          inst.op = HirInst::Op::Ret;
          inst.lhs = use_value(src.dst);
          break;
        }
        case Opcode::Print: {
          inst.op = HirInst::Op::Print;
          inst.lhs = use_value(src.dst);
          break;
        }
        case Opcode::LoadTrue:
        case Opcode::LoadFalse:
        case Opcode::LoadUnit: {
          inst.op = src.op == Opcode::LoadTrue
                       ? HirInst::Op::ConstBool
                       : src.op == Opcode::LoadFalse ? HirInst::Op::ConstBool
                                                    : HirInst::Op::ConstUnit;
          inst.imm = src.op == Opcode::LoadTrue ? 1 : 0;
          inst.dst = new_value(src.dst, src.op == Opcode::LoadUnit ? Kind::Unit : Kind::Bool);
          break;
        }
        case Opcode::AllocCell: {
          inst.op = HirInst::Op::CellAlloc;
          inst.dst = new_value(src.dst, Kind::Cell);
          break;
        }
        case Opcode::LoadCell: {
          inst.op = HirInst::Op::CellLoad;
          inst.lhs = use_value(src.lhs);
          if (kind_of(fn, inst.lhs) != Kind::Cell) fail("LOAD_CELL on a non-cell value");
          inst.dst = new_value(src.dst, Kind::Unknown);
          break;
        }
        case Opcode::StoreCell: {
          inst.op = HirInst::Op::CellStore;
          inst.lhs = use_value(src.lhs);
          inst.rhs = use_value(src.rhs);
          if (kind_of(fn, inst.lhs) != Kind::Cell) fail("STORE_CELL on a non-cell value");
          break;
        }
        default:
          fail("unsupported opcode in HIR builder: " + opcode_name(src.op));
      }
      fn.blocks[n].insts.push_back(std::move(inst));
    }
    // Add a fallthrough if the block does not end in a terminator.  This is
    // usually already represented by a JMP emitted by codegen, but keep the
    // IR well formed for hand-written/optimized bytecode.
    if (!fn.blocks[n].insts.empty()) {
      const auto op = fn.blocks[n].insts.back().op;
      const bool terminal = op == HirInst::Op::Jump || op == HirInst::Op::BranchZero ||
                            op == HirInst::Op::Ret;
      if (!terminal && n + 1 < new_to_old.size()) {
        HirInst jump;
        jump.op = HirInst::Op::Jump;
        jump.target = static_cast<int>(n + 1);
        fn.blocks[n].insts.push_back(jump);
      }
    }
  }


  return fn;
}


// ---------------------------------------------------------------------------
// LIR: non-SSA, virtual registers, explicit cells as stack slots.

struct LirInst {
  enum class Op {
    Arg,
    Const,
    Mov,
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Cmp,
    LoadSlot,
    StoreSlot,
    Call,
    CallRuntime,
    Jump,
    BranchZero,
    Ret,
  };
  Op op = Op::Mov;
  int dst = -1;
  int lhs = -1;
  int rhs = -1;
  std::int64_t imm = 0;
  int aux = 0;
  int target = -1;
  int callee = 0;
  std::vector<int> args;
  std::string symbol;
};

struct LirBlock {
  std::vector<LirInst> insts;
};

struct LirFunction {
  const CodeObject* code = nullptr;
  std::uint32_t code_id = 0;
  std::vector<LirBlock> blocks;
  int vreg_count = 0;
  int cell_slots = 0;
};

LirFunction lower_hir(const HirFunction& fn) {
  LirFunction out;
  out.code = fn.code;
  out.code_id = fn.code_id;
  out.vreg_count = static_cast<int>(fn.kinds.size());
  std::vector<int> cell_slot(fn.kinds.size(), -1);
  for (std::size_t i = 0; i < fn.kinds.size(); ++i) {
    if (fn.kinds[i] == Kind::Cell) {
      cell_slot[i] = out.cell_slots++;
    }
  }
  out.blocks.resize(fn.blocks.size());
  for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
    for (const auto& src : fn.blocks[b].insts) {
      LirInst inst;
      switch (src.op) {
        case HirInst::Op::Param:
          inst.op = LirInst::Op::Arg;
          inst.dst = src.dst;
          inst.aux = src.aux;
          break;
        case HirInst::Op::ConstInt:
        case HirInst::Op::ConstBool:
        case HirInst::Op::ConstUnit:
          inst.op = LirInst::Op::Const;
          inst.dst = src.dst;
          inst.imm = src.imm;
          break;
        case HirInst::Op::FuncConst:
          continue;
        case HirInst::Op::CellAlloc:
          continue;
        case HirInst::Op::CellLoad:
          inst.op = LirInst::Op::LoadSlot;
          inst.dst = src.dst;
          if (src.lhs < 0 || static_cast<std::size_t>(src.lhs) >= cell_slot.size() ||
              cell_slot[src.lhs] < 0) {
            fail("cell slot missing in lowering");
          }
          inst.aux = cell_slot[src.lhs];
          break;
        case HirInst::Op::CellStore:
          inst.op = LirInst::Op::StoreSlot;
          if (src.lhs < 0 || static_cast<std::size_t>(src.lhs) >= cell_slot.size() ||
              cell_slot[src.lhs] < 0) {
            fail("cell slot missing in lowering");
          }
          inst.aux = cell_slot[src.lhs];
          inst.lhs = src.rhs;
          break;
        case HirInst::Op::Mov:
          inst.op = LirInst::Op::Mov;
          inst.dst = src.dst;
          inst.lhs = src.lhs;
          break;
        case HirInst::Op::Bin:
          inst.op = src.aux == static_cast<int>(Opcode::AddI) ? LirInst::Op::Add
                     : src.aux == static_cast<int>(Opcode::SubI) ? LirInst::Op::Sub
                     : src.aux == static_cast<int>(Opcode::MulI) ? LirInst::Op::Mul
                     : src.aux == static_cast<int>(Opcode::DivI) ? LirInst::Op::Div
                     : LirInst::Op::Mod;
          inst.dst = src.dst;
          inst.lhs = src.lhs;
          inst.rhs = src.rhs;
          break;
        case HirInst::Op::Cmp:
          inst.op = LirInst::Op::Cmp;
          inst.dst = src.dst;
          inst.lhs = src.lhs;
          inst.rhs = src.rhs;
          inst.aux = src.aux;
          break;
        case HirInst::Op::Call:
          inst.op = LirInst::Op::Call;
          inst.dst = src.dst;
          inst.callee = src.code;
          inst.args = src.args;
          break;
        case HirInst::Op::Print: {
          inst.op = LirInst::Op::CallRuntime;
          inst.args = {src.lhs};
          const Kind kind = fn.kinds[src.lhs];
          inst.symbol = kind == Kind::Bool ? "mlrt_print_bool"
                        : kind == Kind::Unit ? "mlrt_print_unit"
                                             : "mlrt_print_i64";
          break;
        }
        case HirInst::Op::Jump:
          inst.op = LirInst::Op::Jump;
          inst.target = src.target;
          break;
        case HirInst::Op::BranchZero:
          inst.op = LirInst::Op::BranchZero;
          inst.lhs = src.lhs;
          inst.target = src.target;
          break;
        case HirInst::Op::Ret:
          inst.op = LirInst::Op::Ret;
          inst.lhs = src.lhs;
          break;
        case HirInst::Op::Phi:
          continue;
      }
      out.blocks[b].insts.push_back(std::move(inst));
    }
  }

  // Resolve phi nodes into explicit moves on predecessor edges. Each edge gets
  // its own block, so critical edges do not need a separate split pass. All
  // inputs are copied to temporaries before any phi destination is written,
  // preserving parallel-copy semantics.
  int next_vreg = static_cast<int>(fn.kinds.size());
  const std::size_t original_blocks = fn.blocks.size();
  for (std::size_t b = 0; b < original_blocks; ++b) {
    const auto& hir_block = fn.blocks[b];
    std::vector<const HirInst*> phis;
    for (const auto& inst : hir_block.insts) {
      if (inst.op != HirInst::Op::Phi) break;
      phis.push_back(&inst);
    }
    if (phis.empty()) continue;
    if (hir_block.preds.size() != phis.front()->args.size()) {
      fail("phi resolution: predecessor/input count mismatch");
    }
    for (std::size_t pi = 0; pi < hir_block.preds.size(); ++pi) {
      const int pred = hir_block.preds[pi];
      if (pred < 0 || static_cast<std::size_t>(pred) >= original_blocks) {
        fail("phi resolution: invalid predecessor");
      }
      const int edge = static_cast<int>(out.blocks.size());
      out.blocks.emplace_back();
      std::vector<int> temps;
      temps.reserve(phis.size());
      for (std::size_t i = 0; i < phis.size(); ++i) {
        const int input = phis[i]->args[pi];
        if (input < 0) fail("phi resolution: undefined phi input");
        const int temp = next_vreg++;
        temps.push_back(temp);
        LirInst copy;
        copy.op = LirInst::Op::Mov;
        copy.dst = temp;
        copy.lhs = input;
        out.blocks[edge].insts.push_back(std::move(copy));
      }
      for (std::size_t i = 0; i < phis.size(); ++i) {
        LirInst copy;
        copy.op = LirInst::Op::Mov;
        copy.dst = phis[i]->dst;
        copy.lhs = temps[i];
        out.blocks[edge].insts.push_back(std::move(copy));
      }
      LirInst jump;
      jump.op = LirInst::Op::Jump;
      jump.target = static_cast<int>(b);
      out.blocks[edge].insts.push_back(std::move(jump));

      auto& pred_insts = out.blocks[pred].insts;
      if (pred_insts.empty()) fail("phi resolution: empty predecessor block");
      bool redirected = false;
      if (pred_insts.back().op == LirInst::Op::Jump &&
          pred_insts.back().target == static_cast<int>(b)) {
        pred_insts.back().target = edge;
        redirected = true;
      } else if (pred_insts.back().op == LirInst::Op::BranchZero &&
                 pred_insts.back().target == static_cast<int>(b)) {
        pred_insts.back().target = edge;
        redirected = true;
      }
      // A branch fallthrough into b must also pass through the edge block.
      if (pred + 1 == static_cast<int>(b) &&
          pred_insts.back().op == LirInst::Op::BranchZero) {
        LirInst jump_edge;
        jump_edge.op = LirInst::Op::Jump;
        jump_edge.target = edge;
        pred_insts.push_back(std::move(jump_edge));
        redirected = true;
      }
      if (!redirected) fail("phi resolution: predecessor edge has no terminator");
    }
  }
  out.vreg_count = next_vreg;
  return out;
}

// ---------------------------------------------------------------------------
// Linear scan register allocation.

struct Loc {
  enum class Kind { None, Reg, Slot };
  Kind kind = Kind::None;
  int reg = 0;
  int slot = 0;
};

constexpr int kOutgoingBytes = 64;
constexpr int kCalleeSaveBytes = 72;  // x19..x27
constexpr int kSlotsBase = kOutgoingBytes + kCalleeSaveBytes;

int align16(int value) { return (value + 15) & ~15; }

bool is_callee_saved(int reg) { return reg >= 19 && reg <= 27; }

const char* reg_name(int reg) {
  static const char* names[] = {
      "x0",  "x1",  "x2",  "x3",  "x4",  "x5",  "x6",  "x7",
      "x8",  "x9",  "x10", "x11", "x12", "x13", "x14", "x15",
      "x16", "x17", "x18", "x19", "x20", "x21", "x22", "x23",
      "x24", "x25", "x26", "x27", "x28", "x29", "x30", "sp",
  };
  if (reg < 0 || reg > 31) return "?";
  return names[reg];
}

struct Allocation {
  std::vector<Loc> loc;
  int spill_slots = 0;
  std::set<int> used_callee;
};

struct Interval {
  int vreg = -1;
  int start = 0;
  int end = -1;
  bool crosses_call = false;
};

Allocation allocate(const LirFunction& fn, int max_registers) {
  const int n = fn.vreg_count;
  const std::size_t block_count = fn.blocks.size();
  std::vector<std::set<int>> uses(block_count), defs(block_count);
  std::vector<std::set<int>> block_live_in(block_count), block_live_out(block_count);
  std::vector<int> block_start(block_count, 0), block_end(block_count, 0);
  std::vector<std::pair<int, int>> call_positions;

  int cursor = 0;
  for (std::size_t b = 0; b < block_count; ++b) {
    block_start[b] = cursor;
    std::set<int> defined;
    for (const auto& inst : fn.blocks[b].insts) {
      auto use = [&](int value) {
        if (value >= 0 && defined.find(value) == defined.end()) {
          uses[b].insert(value);
        }
      };
      auto def = [&](int value) {
        if (value >= 0) {
          defs[b].insert(value);
          defined.insert(value);
        }
      };
      switch (inst.op) {
        case LirInst::Op::Arg:
        case LirInst::Op::Const:
        case LirInst::Op::LoadSlot:
          def(inst.dst);
          break;
        case LirInst::Op::Mov:
          use(inst.lhs);
          def(inst.dst);
          break;
        case LirInst::Op::Add:
        case LirInst::Op::Sub:
        case LirInst::Op::Mul:
        case LirInst::Op::Div:
        case LirInst::Op::Mod:
        case LirInst::Op::Cmp:
          use(inst.lhs);
          use(inst.rhs);
          def(inst.dst);
          break;
        case LirInst::Op::StoreSlot:
          use(inst.lhs);
          break;
        case LirInst::Op::Call:
        case LirInst::Op::CallRuntime:
          for (const int arg : inst.args) use(arg);
          if (inst.dst >= 0) def(inst.dst);
          call_positions.emplace_back(cursor, b);
          break;
        case LirInst::Op::Jump:
          break;
        case LirInst::Op::BranchZero:
          use(inst.lhs);
          break;
        case LirInst::Op::Ret:
          use(inst.lhs);
          break;
      }
      ++cursor;
    }
    block_end[b] = cursor - 1;
  }

  // CFG successors for liveness.
  std::vector<std::vector<int>> succ(block_count);
  for (std::size_t b = 0; b < block_count; ++b) {
    const auto& insts = fn.blocks[b].insts;
    if (insts.empty()) {
      if (b + 1 < block_count) succ[b].push_back(static_cast<int>(b + 1));
      continue;
    }
    const auto op = insts.back().op;
    if (op == LirInst::Op::Jump) {
      succ[b].push_back(insts.back().target);
    } else if (op == LirInst::Op::BranchZero) {
      succ[b].push_back(insts.back().target);
      if (b + 1 < block_count) succ[b].push_back(static_cast<int>(b + 1));
    } else if (op != LirInst::Op::Ret) {
      if (b + 1 < block_count) succ[b].push_back(static_cast<int>(b + 1));
    }
  }

  bool changed = true;
  while (changed) {
    changed = false;
    for (std::size_t b = block_count; b-- > 0;) {
      std::set<int> out;
      for (const int next : succ[b]) {
        out.insert(block_live_in[next].begin(), block_live_in[next].end());
      }
      std::set<int> in = uses[b];
      for (const int value : out) {
        if (defs[b].find(value) == defs[b].end()) in.insert(value);
      }
      if (out != block_live_out[b]) {
        block_live_out[b] = std::move(out);
        changed = true;
      }
      if (in != block_live_in[b]) {
        block_live_in[b] = std::move(in);
        changed = true;
      }
    }
  }

  std::vector<Interval> intervals;
  intervals.reserve(n);
  for (int v = 0; v < n; ++v) {
    Interval interval;
    interval.vreg = v;
    interval.start = INT_MAX;
    interval.end = -1;
    intervals.push_back(interval);
  }
  auto touch_start = [&](int v, int at) {
    if (v < 0 || v >= n) return;
    intervals[v].start = std::min(intervals[v].start, at);
    intervals[v].end = std::max(intervals[v].end, at);
  };
  auto touch_end = [&](int v, int at) {
    if (v < 0 || v >= n) return;
    intervals[v].end = std::max(intervals[v].end, at);
  };
  for (std::size_t b = 0; b < block_count; ++b) {
    for (const int v : block_live_in[b]) touch_start(v, block_start[b]);
    for (const int v : block_live_out[b]) touch_end(v, block_end[b]);
    int index = block_start[b];
    for (const auto& inst : fn.blocks[b].insts) {
      auto use = [&](int v) { touch_end(v, index); };
      auto def = [&](int v) { touch_start(v, index); };
      switch (inst.op) {
        case LirInst::Op::Arg:
        case LirInst::Op::Const:
        case LirInst::Op::LoadSlot:
          def(inst.dst);
          break;
        case LirInst::Op::Mov:
          use(inst.lhs);
          def(inst.dst);
          break;
        case LirInst::Op::Add:
        case LirInst::Op::Sub:
        case LirInst::Op::Mul:
        case LirInst::Op::Div:
        case LirInst::Op::Mod:
        case LirInst::Op::Cmp:
          use(inst.lhs);
          use(inst.rhs);
          def(inst.dst);
          break;
        case LirInst::Op::StoreSlot:
          use(inst.lhs);
          break;
        case LirInst::Op::Call:
        case LirInst::Op::CallRuntime:
          for (const int arg : inst.args) use(arg);
          if (inst.dst >= 0) def(inst.dst);
          break;
        case LirInst::Op::Jump:
          break;
        case LirInst::Op::BranchZero:
          use(inst.lhs);
          break;
        case LirInst::Op::Ret:
          use(inst.lhs);
          break;
      }
      ++index;
    }
  }

  for (auto& interval : intervals) {
    if (interval.start == INT_MAX) interval.end = -1;
    if (interval.end < 0) continue;
    for (const auto& call : call_positions) {
      const int at = call.first;
      if (interval.start < at && at < interval.end) {
        interval.crosses_call = true;
        break;
      }
    }
  }

  std::vector<int> order;
  for (int i = 0; i < n; ++i) {
    if (intervals[i].end >= 0) order.push_back(i);
  }
  std::sort(order.begin(), order.end(), [&](int a, int b) {
    if (intervals[a].start != intervals[b].start) {
      return intervals[a].start < intervals[b].start;
    }
    return intervals[a].vreg < intervals[b].vreg;
  });

  Allocation result;
  result.loc.assign(n, Loc{});
  std::set<int> caller_free;
  std::set<int> callee_free;
  if (max_registers <= 0) {
    caller_free = {9, 10, 11, 12, 13, 14, 15};
    callee_free = {19, 20, 21, 22, 23, 24, 25, 26, 27};
  } else {
    int remaining = max_registers;
    for (int reg = 9; reg <= 15 && remaining > 0; ++reg, --remaining) {
      caller_free.insert(reg);
    }
    for (int reg = 19; reg <= 27 && remaining > 0; ++reg, --remaining) {
      callee_free.insert(reg);
    }
  }
  struct Active {
    int vreg;
    int end;
    int reg;
  };
  std::vector<Active> active;
  auto expire = [&](int at) {
    std::vector<Active> kept;
    for (const auto& item : active) {
      if (item.end < at) {
        if (item.reg >= 0) {
          if (is_callee_saved(item.reg)) callee_free.insert(item.reg);
          else caller_free.insert(item.reg);
        }
      } else {
        kept.push_back(item);
      }
    }
    active.swap(kept);
  };
  int next_spill = 0;
  for (const int v : order) {
    Interval& interval = intervals[v];
    expire(interval.start);
    int chosen = -1;
    auto take = [&](std::set<int>& free) {
      if (free.empty()) return -1;
      const int reg = *free.begin();
      free.erase(free.begin());
      return reg;
    };
    if (interval.crosses_call) {
      chosen = take(callee_free);
    } else {
      chosen = take(caller_free);
      if (chosen < 0) chosen = take(callee_free);
    }
    if (chosen >= 0) {
      result.loc[v].kind = Loc::Kind::Reg;
      result.loc[v].reg = chosen;
      if (is_callee_saved(chosen)) result.used_callee.insert(chosen);
      active.push_back(Active{v, interval.end, chosen});
    } else {
      result.loc[v].kind = Loc::Kind::Slot;
      result.loc[v].slot = next_spill++;
    }
  }
  result.spill_slots = next_spill;
  return result;
}


void trace_allocation(const LirFunction& fn, const Allocation& allocation) {
  if (std::getenv("MULANG_AOT_RA_TRACE") == nullptr) return;
  std::cerr << "aot-ra code=" << fn.code_id << " vregs=" << fn.vreg_count
            << " spills=" << allocation.spill_slots
            << " callee=" << allocation.used_callee.size() << '\n';
  for (int v = 0; v < fn.vreg_count; ++v) {
    const Loc& loc = allocation.loc[v];
    std::cerr << "  v" << v << ' ';
    if (loc.kind == Loc::Kind::Reg) {
      std::cerr << "reg=" << reg_name(loc.reg);
    } else if (loc.kind == Loc::Kind::Slot) {
      std::cerr << "slot=" << loc.slot;
    } else {
      std::cerr << "none";
    }
    std::cerr << '\n';
  }
}

// ---------------------------------------------------------------------------
// AArch64 assembly emission.

struct CompiledFunction {
  LirFunction lir;
  Allocation allocation;
};

int slot_offset(int cell_slots, int spill_slot) {
  return kSlotsBase + 8 * (cell_slots + spill_slot);
}

int callee_save_offset(int index) { return kOutgoingBytes + 8 * index; }

std::string hex16(std::uint16_t value) {
  char buffer[8];
  std::snprintf(buffer, sizeof(buffer), "%04x", static_cast<unsigned>(value));
  return buffer;
}

void emit_move_imm(std::ostringstream& out, int reg, std::int64_t value) {
  const std::uint64_t bits = static_cast<std::uint64_t>(value);
  bool emitted = false;
  for (int part = 0; part < 4; ++part) {
    const std::uint16_t chunk =
        static_cast<std::uint16_t>((bits >> (16 * part)) & 0xffff);
    if (!emitted) {
      out << "  movz " << reg_name(reg) << ", #0x" << hex16(chunk);
      if (part != 0) out << ", lsl #" << (16 * part);
      out << '\n';
      emitted = true;
    } else if (chunk != 0) {
      out << "  movk " << reg_name(reg) << ", #0x" << hex16(chunk)
          << ", lsl #" << (16 * part) << '\n';
    }
  }
}

void emit_load_slot(std::ostringstream& out, int reg, int cell_slots, int slot) {
  const int offset = slot_offset(cell_slots, slot);
  if (offset > 32760) fail("AOT frame slot offset exceeds ldr immediate range");
  out << "  ldr " << reg_name(reg) << ", [sp, #" << offset << "]\n";
}

void emit_store_slot(std::ostringstream& out, int reg, int cell_slots, int slot) {
  const int offset = slot_offset(cell_slots, slot);
  if (offset > 32760) fail("AOT frame slot offset exceeds str immediate range");
  out << "  str " << reg_name(reg) << ", [sp, #" << offset << "]\n";
}

void emit_load_loc(std::ostringstream& out, int target_reg, const Loc& loc,
                   int cell_slots) {
  switch (loc.kind) {
    case Loc::Kind::Reg:
      if (target_reg != loc.reg) {
        out << "  mov " << reg_name(target_reg) << ", " << reg_name(loc.reg) << '\n';
      }
      break;
    case Loc::Kind::Slot:
      emit_load_slot(out, target_reg, cell_slots, loc.slot);
      break;
    case Loc::Kind::None:
      fail("AOT internal error: use of a value without a location");
  }
}

void emit_store_loc(std::ostringstream& out, int source_reg, const Loc& loc,
                    int cell_slots) {
  switch (loc.kind) {
    case Loc::Kind::Reg:
      if (source_reg != loc.reg) {
        out << "  mov " << reg_name(loc.reg) << ", " << reg_name(source_reg) << '\n';
      }
      break;
    case Loc::Kind::Slot:
      emit_store_slot(out, source_reg, cell_slots, loc.slot);
      break;
    case Loc::Kind::None:
      // Dead result: the caller may safely drop it.
      break;
  }
}

const char* cmp_condition(int kind) {
  switch (static_cast<CmpKind>(kind)) {
    case CmpKind::Lt: return "lt";
    case CmpKind::Le: return "le";
    case CmpKind::Gt: return "gt";
    case CmpKind::Ge: return "ge";
    case CmpKind::Eq: return "eq";
    case CmpKind::Ne: return "ne";
  }
  fail("invalid CMP kind in emitter");
}

std::string block_label(std::uint32_t code_id, std::size_t block) {
  return ".Lml" + std::to_string(code_id) + "_b" + std::to_string(block);
}

std::string function_label(std::uint32_t code_id) {
  return "ml_code_" + std::to_string(code_id);
}

void emit_function(std::ostringstream& out, const CompiledFunction& compiled) {
  const LirFunction& fn = compiled.lir;
  const Allocation& alloc = compiled.allocation;
  const int cell_slots = fn.cell_slots;
  const int total_slots = cell_slots + alloc.spill_slots;
  const int raw_frame = kSlotsBase + 8 * total_slots;
  const int frame_size = align16(raw_frame);
  if (frame_size > 32760) fail("AOT frame is too large for immediate addressing");

  const std::string fn_label = function_label(fn.code_id);
  out << "\n  .text\n  .p2align 2\n";
  out << "  .globl " << fn_label << '\n';
  out << "  .type " << fn_label << ", %function\n";
  out << fn_label << ":\n";
  out << "  .cfi_startproc\n";
  out << "  stp x29, x30, [sp, #-16]!\n";
  out << "  .cfi_def_cfa_offset 16\n";
  out << "  .cfi_offset x29, -16\n";
  out << "  .cfi_offset x30, -8\n";
  out << "  mov x29, sp\n";
  if (frame_size != 0) {
    out << "  sub sp, sp, #" << frame_size << '\n';
  }
  out << "  .cfi_def_cfa x29, 16\n";
  for (int i = 0; i < 9; ++i) {
    out << "  str x" << (19 + i) << ", [sp, #" << callee_save_offset(i) << "]\n";
  }

  int check_label = 0;
  for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
    out << block_label(fn.code_id, b) << ":\n";
    for (const auto& inst : fn.blocks[b].insts) {
      auto loc_of = [&](int value) -> const Loc& {
        if (value < 0 || static_cast<std::size_t>(value) >= alloc.loc.size()) {
          fail("AOT internal error: invalid vreg in emitter");
        }
        return alloc.loc[value];
      };
      switch (inst.op) {
        case LirInst::Op::Arg: {
          const Loc& dst = loc_of(inst.dst);
          if (dst.kind == Loc::Kind::Reg) {
            if (dst.reg != inst.aux) {
              out << "  mov " << reg_name(dst.reg) << ", x" << inst.aux << '\n';
            }
          } else if (dst.kind == Loc::Kind::Slot) {
            out << "  str x" << inst.aux << ", [sp, #"
                << slot_offset(cell_slots, dst.slot) << "]\n";
          }
          break;
        }
        case LirInst::Op::Const: {
          const Loc& dst = loc_of(inst.dst);
          if (dst.kind == Loc::Kind::None) break;
          const int target = dst.kind == Loc::Kind::Reg ? dst.reg : 8;
          emit_move_imm(out, target, inst.imm);
          if (dst.kind == Loc::Kind::Slot) {
            emit_store_slot(out, 8, cell_slots, dst.slot);
          }
          break;
        }
        case LirInst::Op::Mov: {
          const Loc& src = loc_of(inst.lhs);
          const Loc& dst = loc_of(inst.dst);
          if (dst.kind == Loc::Kind::None) break;
          int source_reg = -1;
          if (src.kind == Loc::Kind::Reg) {
            source_reg = src.reg;
          } else {
            source_reg = 16;
            emit_load_loc(out, 16, src, cell_slots);
          }
          emit_store_loc(out, source_reg, dst, cell_slots);
          break;
        }
        case LirInst::Op::Add:
        case LirInst::Op::Sub:
        case LirInst::Op::Mul:
        case LirInst::Op::Div:
        case LirInst::Op::Mod: {
          const Loc& lhs = loc_of(inst.lhs);
          const Loc& rhs = loc_of(inst.rhs);
          const Loc& dst = loc_of(inst.dst);
          int lreg = -1, rreg = -1;
          if (lhs.kind == Loc::Kind::Reg) {
            lreg = lhs.reg;
          } else {
            lreg = 16;
            emit_load_loc(out, 16, lhs, cell_slots);
          }
          if (rhs.kind == Loc::Kind::Reg) {
            rreg = rhs.reg;
          } else {
            rreg = 17;
            emit_load_loc(out, 17, rhs, cell_slots);
          }
          const int dreg = dst.kind == Loc::Kind::Reg ? dst.reg : 8;
          if (inst.op == LirInst::Op::Div || inst.op == LirInst::Op::Mod) {
            const std::string label = ".Lml" + std::to_string(fn.code_id) +
                                      "_div" + std::to_string(check_label++);
            out << "  cbnz " << reg_name(rreg) << ", " << label << '\n';
            out << "  bl mlrt_div_zero\n";
            out << label << ":\n";
          }
          const char* mnemonic = inst.op == LirInst::Op::Add ? "add"
                                 : inst.op == LirInst::Op::Sub ? "sub"
                                 : inst.op == LirInst::Op::Mul ? "mul"
                                 : inst.op == LirInst::Op::Div ? "sdiv"
                                                               : "sdiv";
          out << "  " << mnemonic << " " << reg_name(dreg) << ", "
              << reg_name(lreg) << ", " << reg_name(rreg) << '\n';
          if (inst.op == LirInst::Op::Mod) {
            out << "  msub " << reg_name(dreg) << ", " << reg_name(dreg) << ", "
                << reg_name(rreg) << ", " << reg_name(lreg) << '\n';
          }
          if (dst.kind == Loc::Kind::Slot) {
            emit_store_slot(out, 8, cell_slots, dst.slot);
          }
          break;
        }
        case LirInst::Op::Cmp: {
          const Loc& lhs = loc_of(inst.lhs);
          const Loc& rhs = loc_of(inst.rhs);
          const Loc& dst = loc_of(inst.dst);
          int lreg = -1, rreg = -1;
          if (lhs.kind == Loc::Kind::Reg) {
            lreg = lhs.reg;
          } else {
            lreg = 16;
            emit_load_loc(out, 16, lhs, cell_slots);
          }
          if (rhs.kind == Loc::Kind::Reg) {
            rreg = rhs.reg;
          } else {
            rreg = 17;
            emit_load_loc(out, 17, rhs, cell_slots);
          }
          const int dreg = dst.kind == Loc::Kind::Reg ? dst.reg : 8;
          out << "  cmp " << reg_name(lreg) << ", " << reg_name(rreg) << '\n';
          out << "  cset " << reg_name(dreg) << ", " << cmp_condition(inst.aux) << '\n';
          if (dst.kind == Loc::Kind::Slot) {
            emit_store_slot(out, 8, cell_slots, dst.slot);
          }
          break;
        }
        case LirInst::Op::LoadSlot: {
          const Loc& dst = loc_of(inst.dst);
          if (dst.kind == Loc::Kind::None) break;
          const int target = dst.kind == Loc::Kind::Reg ? dst.reg : 8;
          emit_load_slot(out, target, 0, inst.aux);
          if (dst.kind == Loc::Kind::Slot) {
            emit_store_slot(out, 8, cell_slots, dst.slot);
          }
          break;
        }
        case LirInst::Op::StoreSlot: {
          const Loc& src = loc_of(inst.lhs);
          if (src.kind == Loc::Kind::Reg) {
            out << "  str " << reg_name(src.reg) << ", [sp, #"
                << (kSlotsBase + 8 * inst.aux) << "]\n";
          } else {
            emit_load_loc(out, 16, src, cell_slots);
            out << "  str x16, [sp, #" << (kSlotsBase + 8 * inst.aux) << "]\n";
          }
          break;
        }
        case LirInst::Op::Call:
        case LirInst::Op::CallRuntime: {
          if (inst.args.size() > 8) fail("AOT scalar subset supports at most 8 arguments");
          for (std::size_t i = 0; i < inst.args.size(); ++i) {
            const Loc& arg = loc_of(inst.args[i]);
            if (arg.kind == Loc::Kind::Reg) {
              out << "  str " << reg_name(arg.reg) << ", [sp, #"
                  << (8 * i) << "]\n";
            } else {
              emit_load_loc(out, 16, arg, cell_slots);
              out << "  str x16, [sp, #" << (8 * i) << "]\n";
            }
          }
          for (std::size_t i = 0; i < inst.args.size(); ++i) {
            out << "  ldr x" << i << ", [sp, #" << (8 * i) << "]\n";
          }
          if (inst.op == LirInst::Op::Call) {
            out << "  bl " << function_label(static_cast<std::uint32_t>(inst.callee)) << '\n';
          } else {
            out << "  bl " << inst.symbol << '\n';
          }
          if (inst.dst >= 0) {
            const Loc& dst = loc_of(inst.dst);
            if (dst.kind == Loc::Kind::Reg) {
              out << "  mov " << reg_name(dst.reg) << ", x0\n";
            } else if (dst.kind == Loc::Kind::Slot) {
              emit_store_slot(out, 0, cell_slots, dst.slot);
            }
          }
          break;
        }
        case LirInst::Op::Jump:
          out << "  b " << block_label(fn.code_id, inst.target) << '\n';
          break;
        case LirInst::Op::BranchZero: {
          const Loc& cond = loc_of(inst.lhs);
          if (cond.kind == Loc::Kind::Reg) {
            out << "  cbz " << reg_name(cond.reg) << ", "
                << block_label(fn.code_id, inst.target) << '\n';
          } else {
            emit_load_loc(out, 16, cond, cell_slots);
            out << "  cbz x16, " << block_label(fn.code_id, inst.target) << '\n';
          }
          break;
        }
        case LirInst::Op::Ret: {
          const Loc& value = loc_of(inst.lhs);
          if (value.kind == Loc::Kind::Reg) {
            if (value.reg != 0) out << "  mov x0, " << reg_name(value.reg) << '\n';
          } else if (value.kind == Loc::Kind::Slot) {
            emit_load_slot(out, 0, cell_slots, value.slot);
          } else {
            out << "  mov x0, #0\n";
          }
          out << "  b .Lml" << fn.code_id << "_ret\n";
          break;
        }
      }
    }
  }

  out << "  mov x0, #0\n";
  out << "  b .Lml" << fn.code_id << "_ret\n";
  out << ".Lml" << fn.code_id << "_ret:\n";
  for (int i = 0; i < 9; ++i) {
    out << "  ldr x" << (19 + i) << ", [sp, #" << callee_save_offset(i) << "]\n";
  }
  out << "  mov sp, x29\n";
  out << "  .cfi_def_cfa x29, 16\n";
  out << "  ldp x29, x30, [sp], #16\n";
  out << "  .cfi_def_cfa_offset 0\n";
  out << "  ret\n";
  out << "  .cfi_endproc\n";
  out << "  .size " << fn_label << ", .-" << fn_label << '\n';
}

std::string emit_assembly(const std::vector<CompiledFunction>& functions,
                          std::uint32_t entry_code_id) {
  std::ostringstream out;
  out << "// Generated by mulang-aot (first scalar slice).\n";
  out << "// The compiler emits assembly only; gcc/g++ performs as/ld.\n";
  for (const auto& fn : functions) emit_function(out, fn);
  out << "\n  .globl ml_aot_entry\n";
  out << "  .type ml_aot_entry, %function\n";
  out << "ml_aot_entry:\n";
  out << "  b " << function_label(entry_code_id) << '\n';
  out << "  .size ml_aot_entry, .-ml_aot_entry\n";
  out << "\n  .section .note.GNU-stack,\"\",@progbits\n";
  return out.str();
}


// ---------------------------------------------------------------------------
// Driver: write assembly and invoke gcc/g++.

bool write_text_file(const std::string& path, const std::string& text) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) return false;
  output.write(text.data(), static_cast<std::streamsize>(text.size()));
  return output.good();
}

std::string join_command(const std::vector<std::string>& args) {
  std::string result;
  for (const auto& arg : args) {
    if (!result.empty()) result.push_back(' ');
    result += arg;
  }
  return result;
}

int run_tool(const std::vector<std::string>& args) {
  if (args.empty()) return 127;
  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
  argv.push_back(nullptr);
  const pid_t child = fork();
  if (child < 0) fail("cannot fork AOT toolchain driver");
  if (child == 0) {
    execvp(argv[0], argv.data());
    std::fprintf(stderr, "mulang-aot: cannot execute %s: %s\n", argv[0],
                 std::strerror(errno));
    _exit(127);
  }
  int status = 0;
  while (waitpid(child, &status, 0) < 0) {
    if (errno != EINTR) fail("cannot wait for AOT toolchain driver");
  }
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
  return 1;
}

void prune_unreachable_codes(std::map<std::uint32_t, HirFunction>& functions,
                              std::uint32_t entry) {
  std::set<std::uint32_t> reachable{entry};
  std::vector<std::uint32_t> work{entry};
  while (!work.empty()) {
    const std::uint32_t current = work.back();
    work.pop_back();
    const auto found = functions.find(current);
    if (found == functions.end()) {
      fail("AOT call target " + std::to_string(current) + " has no code object");
    }
    for (const auto& block : found->second.blocks) {
      for (const auto& inst : block.insts) {
        std::uint32_t target = 0;
        bool edge = false;
        if (inst.op == HirInst::Op::Call) {
          target = static_cast<std::uint32_t>(inst.code);
          edge = true;
        } else if (inst.op == HirInst::Op::FuncConst && inst.dst >= 0 &&
                   static_cast<std::size_t>(inst.dst) < found->second.func_code.size() &&
                   found->second.func_code[inst.dst] >= 0) {
          target = static_cast<std::uint32_t>(found->second.func_code[inst.dst]);
          edge = true;
        }
        if (edge && reachable.insert(target).second) {
          if (functions.find(target) == functions.end()) {
            fail("AOT referenced code object " + std::to_string(target) + " is missing");
          }
          work.push_back(target);
        }
      }
    }
  }
  for (auto it = functions.begin(); it != functions.end();) {
    if (reachable.find(it->first) == reachable.end()) {
      it = functions.erase(it);
    } else {
      ++it;
    }
  }
}

void compute_cfg(HirFunction& fn) {
  const std::size_t n = fn.blocks.size();
  std::vector<std::vector<int>> succ(n);
  auto add_edge = [&](std::vector<int>& edges, int target) {
    if (target < 0 || static_cast<std::size_t>(target) >= n) {
      fail("HIR CFG edge target out of range");
    }
    if (std::find(edges.begin(), edges.end(), target) == edges.end()) {
      edges.push_back(target);
    }
  };
  for (std::size_t b = 0; b < n; ++b) {
    if (fn.blocks[b].insts.empty()) fail("HIR CFG block has no instructions");
    const HirInst& last = fn.blocks[b].insts.back();
    if (last.op == HirInst::Op::Jump) {
      add_edge(succ[b], last.target);
    } else if (last.op == HirInst::Op::BranchZero) {
      add_edge(succ[b], last.target);
      if (b + 1 < n) add_edge(succ[b], static_cast<int>(b + 1));
    } else if (last.op != HirInst::Op::Ret) {
      if (b + 1 < n) add_edge(succ[b], static_cast<int>(b + 1));
    }
  }
  for (auto& block : fn.blocks) block.preds.clear();
  for (std::size_t p = 0; p < n; ++p) {
    for (int s : succ[p]) fn.blocks[s].preds.push_back(static_cast<int>(p));
  }
}

void ssa_convert(HirFunction& fn) {
  compute_cfg(fn);
  const std::size_t n = fn.blocks.size();
  if (n == 0 || fn.code == nullptr || fn.code->register_count == 0) {
    fail("SSA conversion requires a non-empty function");
  }
  const int register_count = fn.code->register_count;
  std::vector<std::vector<int>> succ(n);
  for (std::size_t b = 0; b < n; ++b) {
    const HirInst& last = fn.blocks[b].insts.back();
    if (last.op == HirInst::Op::Jump) {
      succ[b].push_back(last.target);
    } else if (last.op == HirInst::Op::BranchZero) {
      succ[b].push_back(last.target);
      if (b + 1 < n) succ[b].push_back(static_cast<int>(b + 1));
    } else if (last.op != HirInst::Op::Ret && b + 1 < n) {
      succ[b].push_back(static_cast<int>(b + 1));
    }
    // Remove duplicates while preserving order.
    std::sort(succ[b].begin(), succ[b].end());
    succ[b].erase(std::unique(succ[b].begin(), succ[b].end()), succ[b].end());
  }

  // Dominator sets and immediate dominators.
  std::vector<std::set<int>> dominators(n);
  for (std::size_t b = 0; b < n; ++b) {
    for (std::size_t i = 0; i < n; ++i) dominators[b].insert(static_cast<int>(i));
  }
  dominators[0] = {0};
  for (bool changed = true; changed;) {
    changed = false;
    for (std::size_t b = 1; b < n; ++b) {
      std::set<int> next{static_cast<int>(b)};
      const auto& preds = fn.blocks[b].preds;
      if (!preds.empty()) {
        std::set<int> intersection = dominators[preds.front()];
        for (std::size_t i = 1; i < preds.size(); ++i) {
          std::set<int> merged;
          std::set_intersection(intersection.begin(), intersection.end(),
                                dominators[preds[i]].begin(), dominators[preds[i]].end(),
                                std::inserter(merged, merged.begin()));
          intersection.swap(merged);
        }
        next.insert(intersection.begin(), intersection.end());
      }
      if (next != dominators[b]) {
        dominators[b].swap(next);
        changed = true;
      }
    }
  }
  std::vector<int> idom(n, -1);
  std::vector<std::vector<int>> children(n);
  for (std::size_t b = 1; b < n; ++b) {
    int best = -1;
    for (int candidate : dominators[b]) {
      if (candidate == static_cast<int>(b)) continue;
      if (best < 0 || dominators[candidate].size() > dominators[best].size()) {
        best = candidate;
      }
    }
    if (best < 0) fail("SSA conversion found a block without a dominator");
    idom[b] = best;
    children[best].push_back(static_cast<int>(b));
  }

  // Dominance frontiers.
  std::vector<std::set<int>> frontier(n);
  for (std::size_t b = 1; b < n; ++b) {
    if (fn.blocks[b].preds.size() < 2) continue;
    const int stop = idom[b];
    for (int pred : fn.blocks[b].preds) {
      for (int runner = pred; runner >= 0 && runner != stop; runner = idom[runner]) {
        frontier[runner].insert(static_cast<int>(b));
      }
    }
  }

  // Definition blocks per bytecode register.
  std::vector<std::set<int>> defs(register_count);
  for (std::size_t b = 0; b < n; ++b) {
    for (const auto& inst : fn.blocks[b].insts) {
      if (inst.dst < 0) continue;
      if (static_cast<std::size_t>(inst.dst) >= fn.value_reg.size()) {
        fail("SSA conversion saw a value without a register");
      }
      defs[fn.value_reg[inst.dst]].insert(static_cast<int>(b));
    }
  }

  // Block-local register uses/defs and liveness. Phi nodes are only needed
  // for registers live across a join; inserting them for dead registers would
  // also require synthetic undef values.
  std::vector<std::set<int>> block_uses(n), block_defs(n);
  for (std::size_t b = 0; b < n; ++b) {
    std::set<int> defined;
    auto note_use = [&](int value) {
      if (value < 0 || static_cast<std::size_t>(value) >= fn.value_reg.size()) return;
      const int reg = fn.value_reg[value];
      if (reg >= 0 && reg < register_count && defined.find(reg) == defined.end()) {
        block_uses[b].insert(reg);
      }
    };
    auto note_def = [&](int value) {
      if (value < 0 || static_cast<std::size_t>(value) >= fn.value_reg.size()) return;
      const int reg = fn.value_reg[value];
      if (reg >= 0 && reg < register_count) {
        defined.insert(reg);
        block_defs[b].insert(reg);
      }
    };
    for (const auto& inst : fn.blocks[b].insts) {
      note_use(inst.lhs);
      note_use(inst.rhs);
      for (int arg : inst.args) note_use(arg);
      note_def(inst.dst);
    }
  }
  std::vector<std::set<int>> live_in(n), live_out(n);
  for (bool changed = true; changed;) {
    changed = false;
    for (std::size_t b = n; b-- > 0;) {
      std::set<int> out;
      for (int s : succ[b]) out.insert(live_in[s].begin(), live_in[s].end());
      std::set<int> in = block_uses[b];
      for (int reg : out) {
        if (block_defs[b].find(reg) == block_defs[b].end()) in.insert(reg);
      }
      if (out != live_out[b] || in != live_in[b]) {
        live_out[b].swap(out);
        live_in[b].swap(in);
        changed = true;
      }
    }
  }

  // Insert phi definitions at the iterated dominance frontier.
  std::vector<std::set<int>> phi_regs(n);
  for (int reg = 0; reg < register_count; ++reg) {
    std::set<int> work = defs[reg];
    while (!work.empty()) {
      const int b = *work.begin();
      work.erase(work.begin());
      for (int d : frontier[b]) {
        if (live_in[d].find(reg) == live_in[d].end()) continue;
        if (!phi_regs[d].insert(reg).second) continue;
        if (defs[reg].find(d) == defs[reg].end()) work.insert(d);
      }
    }
  }
  for (std::size_t b = 0; b < n; ++b) {
    if (phi_regs[b].empty()) continue;
    std::vector<HirInst> phis;
    for (int reg : phi_regs[b]) {
      const auto& records = fn.types->joins;
      const auto found =
          std::find_if(records.begin(), records.end(), [&](const auto& d) {
            return d.pc == fn.block_pcs[b] && d.reg == reg;
          });
      if (found == records.end())
        fail("SSA conversion: missing frontend join type");
      const auto phi_type = found->value;
      const Kind kind = scalar_kind(*fn.metadata, phi_type);
      HirInst phi;
      phi.op = HirInst::Op::Phi;
      phi.aux = reg;
      phi.imm = static_cast<std::int64_t>(kind);
      phi.args.assign(fn.blocks[b].preds.size(), -1);
      phis.push_back(std::move(phi));
    }
    fn.blocks[b].insts.insert(fn.blocks[b].insts.begin(), phis.begin(), phis.end());
  }

  // Rename on the dominator tree. Each definition creates a fresh value.
  std::vector<std::vector<int>> stacks(register_count);
  std::vector<int> pushed;
  std::size_t visited = 0;
  auto make_value = [&](int reg, Kind kind, mulang_vm::ValueType value_type) {
    const int id = static_cast<int>(fn.kinds.size());
    fn.kinds.push_back(kind);
    fn.value_reg.push_back(reg);
    fn.func_code.push_back(-1);
    fn.value_types.push_back(value_type);
    return id;
  };
  std::function<void(int)> visit = [&](int b) {
    ++visited;
    const std::size_t pushed_before = pushed.size();
    std::size_t i = 0;
    for (; i < fn.blocks[b].insts.size() && fn.blocks[b].insts[i].op == HirInst::Op::Phi; ++i) {
      auto& phi = fn.blocks[b].insts[i];
      const auto found = std::find_if(
          fn.types->joins.begin(), fn.types->joins.end(), [&](const auto& d) {
            return d.pc == fn.block_pcs[b] && d.reg == phi.aux;
          });
      if (found == fn.types->joins.end()) fail("missing frontend phi type");
      const int id =
          make_value(phi.aux, static_cast<Kind>(phi.imm), found->value);
      phi.dst = id;
      stacks[phi.aux].push_back(id);
      pushed.push_back(phi.aux);
    }
    auto replace = [&](int& id) {
      if (id < 0) return;
      if (static_cast<std::size_t>(id) >= fn.value_reg.size()) {
        fail("SSA conversion saw an invalid value id");
      }
      const int reg = fn.value_reg[id];
      if (reg < 0 || reg >= register_count || stacks[reg].empty()) {
        fail("SSA conversion: use of an undefined register r" + std::to_string(reg) +
             " in code " + std::to_string(fn.code_id));
      }
      id = stacks[reg].back();
    };
    for (; i < fn.blocks[b].insts.size(); ++i) {
      auto& inst = fn.blocks[b].insts[i];
      replace(inst.lhs);
      replace(inst.rhs);
      for (int& arg : inst.args) replace(arg);
      if (inst.dst < 0) continue;
      const int old_dst = inst.dst;
      if (static_cast<std::size_t>(old_dst) >= fn.value_reg.size()) {
        fail("SSA conversion saw an invalid destination");
      }
      const int reg = fn.value_reg[old_dst];
      const Kind kind = fn.kinds[old_dst];
      const int code = fn.func_code[old_dst];
      const int id = make_value(reg, kind, fn.value_types[old_dst]);
      inst.dst = id;
      fn.func_code[id] = code;
      stacks[reg].push_back(id);
      pushed.push_back(reg);
    }
    for (int s : succ[b]) {
      for (auto& phi : fn.blocks[s].insts) {
        if (phi.op != HirInst::Op::Phi) break;
        const auto it = std::find(fn.blocks[s].preds.begin(), fn.blocks[s].preds.end(), b);
        if (it == fn.blocks[s].preds.end()) {
          fail("SSA conversion: phi predecessor edge is missing");
        }
        const std::size_t pred_index =
            static_cast<std::size_t>(it - fn.blocks[s].preds.begin());
        const int reg = phi.aux;
        if (stacks[reg].empty()) {
          fail("SSA conversion: phi input is undefined for r" + std::to_string(reg) +
               " at block " + std::to_string(s) + " from block " + std::to_string(b) +
               " (live=" + (live_in[s].count(reg) ? "yes" : "no") + ")");
        }
        phi.args[pred_index] = stacks[reg].back();
      }
    }
    for (int child : children[b]) visit(child);
    while (pushed.size() > pushed_before) {
      const int reg = pushed.back();
      pushed.pop_back();
      stacks[reg].pop_back();
    }
  };
  visit(0);
  if (visited != n) fail("SSA conversion did not visit every block");

  // Rebuild parameter value ids from the entry parameter instructions.
  fn.params.assign(fn.code->param_count, -1);
  for (const auto& inst : fn.blocks[0].insts) {
    if (inst.op != HirInst::Op::Param) continue;
    if (inst.aux < 0 || static_cast<std::size_t>(inst.aux) >= fn.params.size()) {
      fail("SSA conversion found an invalid parameter index");
    }
    fn.params[inst.aux] = inst.dst;
  }
  for (int param : fn.params) {
    if (param < 0) fail("SSA conversion lost a parameter value");
  }

  // Every phi input must now be defined.
  for (const auto& block : fn.blocks) {
    for (const auto& inst : block.insts) {
      if (inst.op != HirInst::Op::Phi) break;
      for (int arg : inst.args) {
        if (arg < 0) fail("SSA conversion left an undefined phi input");
      }
    }
  }

  // Drop the construction-scaffold values that are no longer referenced.
  // This keeps the SSA value ids dense and prevents unused vregs from reaching
  // linear scan.
  std::vector<char> used(fn.kinds.size(), 0);
  auto mark = [&](int value) {
    if (value >= 0 && static_cast<std::size_t>(value) < used.size()) used[value] = 1;
  };
  for (int param : fn.params) mark(param);
  for (const auto& block : fn.blocks) {
    for (const auto& inst : block.insts) {
      mark(inst.dst);
      mark(inst.lhs);
      mark(inst.rhs);
      for (int arg : inst.args) mark(arg);
    }
  }
  std::vector<int> remap(used.size(), -1);
  std::vector<Kind> kinds;
  std::vector<int> value_reg;
  std::vector<int> func_code;
  std::vector<mulang_vm::ValueType> value_types;
  for (std::size_t old = 0; old < used.size(); ++old) {
    if (!used[old]) continue;
    remap[old] = static_cast<int>(kinds.size());
    kinds.push_back(fn.kinds[old]);
    value_reg.push_back(fn.value_reg[old]);
    func_code.push_back(fn.func_code[old]);
    value_types.push_back(fn.value_types[old]);
  }
  auto remap_value = [&](int value) {
    if (value < 0) return value;
    if (static_cast<std::size_t>(value) >= remap.size() || remap[value] < 0) {
      fail("SSA conversion lost a live value");
    }
    return remap[value];
  };
  for (auto& block : fn.blocks) {
    for (auto& inst : block.insts) {
      inst.dst = remap_value(inst.dst);
      inst.lhs = remap_value(inst.lhs);
      inst.rhs = remap_value(inst.rhs);
      for (int& arg : inst.args) arg = remap_value(arg);
    }
  }
  for (int& param : fn.params) param = remap_value(param);
  fn.kinds.swap(kinds);
  fn.value_reg.swap(value_reg);
  fn.func_code.swap(func_code);
  fn.value_types.swap(value_types);
}

void verify_hir(const HirFunction& fn) {
  std::vector<char> used(fn.kinds.size(), 0);
  const auto value = [&](int id, const char* what) -> Kind {
    if (id < 0 || static_cast<std::size_t>(id) >= fn.kinds.size()) {
      fail(std::string("HIR verifier: invalid ") + what + " value " + std::to_string(id));
    }
    used[id] = 1;
    return fn.kinds[id];
  };
  const auto require_scalar = [&](int id, const char* what) {
    const Kind kind = value(id, what);
    if (!is_scalar(kind) && kind != Kind::Unknown) {
      fail(std::string("HIR verifier: ") + what + " is not scalar");
    }
  };
  if (fn.blocks.empty() || fn.entry_block < 0 ||
      static_cast<std::size_t>(fn.entry_block) >= fn.blocks.size()) {
    fail("HIR verifier: invalid entry block");
  }
  std::vector<int> definitions(fn.kinds.size(), 0);
  for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
    const auto& block = fn.blocks[b];
    if (block.insts.empty()) fail("HIR verifier: empty block");
    bool terminated = false;
    bool non_phi = false;
    for (std::size_t i = 0; i < block.insts.size(); ++i) {
      const auto& inst = block.insts[i];
      if (terminated) fail("HIR verifier: instruction after terminator");
      if (inst.op != HirInst::Op::Phi) non_phi = true;
      if (inst.op == HirInst::Op::Phi && non_phi) {
        fail("HIR verifier: phi appears after a non-phi instruction");
      }
      const auto dst = [&](const char* what) {
        return value(inst.dst, what);
      };
      switch (inst.op) {
        case HirInst::Op::Param:
          dst("param destination");
          if (inst.aux < 0 || static_cast<std::size_t>(inst.aux) >= fn.params.size() ||
              fn.params[inst.aux] != inst.dst) {
            fail("HIR verifier: invalid parameter binding");
          }
          break;
        case HirInst::Op::ConstInt:
        case HirInst::Op::ConstBool:
        case HirInst::Op::ConstUnit:
          dst("constant destination");
          break;
        case HirInst::Op::FuncConst:
          dst("function constant destination");
          if (static_cast<std::size_t>(inst.dst) >= fn.func_code.size() ||
              fn.func_code[inst.dst] != inst.imm) {
            fail("HIR verifier: function constant has no code id");
          }
          break;
        case HirInst::Op::CellAlloc:
          dst("cell destination");
          break;
        case HirInst::Op::CellLoad:
          dst("cell load destination");
          if (fn.value_types[inst.dst].type != fn.value_types[inst.lhs].type)
            fail("HIR verifier: cell load type mismatch");
          if (value(inst.lhs, "cell load source") != Kind::Cell) {
            fail("HIR verifier: cell load source is not a cell");
          }
          break;
        case HirInst::Op::CellStore:
          if (value(inst.lhs, "cell store source") != Kind::Cell) {
            fail("HIR verifier: cell store source is not a cell");
          }
          require_scalar(inst.rhs, "cell store value");
          if (fn.value_types[inst.lhs].type != fn.value_types[inst.rhs].type)
            fail("HIR verifier: cell content type mismatch");
          break;
        case HirInst::Op::Mov:
          dst("move destination");
          value(inst.lhs, "move source");
          if (fn.value_types[inst.dst] != fn.value_types[inst.lhs])
            fail("HIR verifier: move type mismatch");
          break;
        case HirInst::Op::Bin:
          dst("binary destination");
          require_scalar(inst.lhs, "binary lhs");
          require_scalar(inst.rhs, "binary rhs");
          if (kind_of(fn, inst.lhs) != Kind::Int ||
              kind_of(fn, inst.rhs) != Kind::Int)
            fail("HIR verifier: integer operation type mismatch");
          break;
        case HirInst::Op::Cmp:
          dst("comparison destination");
          require_scalar(inst.lhs, "comparison lhs");
          require_scalar(inst.rhs, "comparison rhs");
          if (kind_of(fn, inst.lhs) != kind_of(fn, inst.rhs))
            fail("HIR verifier: comparison type mismatch");
          if (kind_of(fn, inst.lhs) != Kind::Int &&
              inst.aux != static_cast<int>(CmpKind::Eq) &&
              inst.aux != static_cast<int>(CmpKind::Ne))
            fail("HIR verifier: ordered comparison requires Int");
          break;
        case HirInst::Op::Call:
          dst("call destination");
          if (inst.code < 0) fail("HIR verifier: call has no code id");
          for (int arg : inst.args) require_scalar(arg, "call argument");
          break;
        case HirInst::Op::Print:
          require_scalar(inst.lhs, "print value");
          break;
        case HirInst::Op::Ret:
          require_scalar(inst.lhs, "return value");
          if (fn.return_kind != Kind::Unknown &&
              value(inst.lhs, "return value") != Kind::Unknown &&
              fn.return_kind != value(inst.lhs, "return value")) {
            fail("HIR verifier: return kind mismatch");
          }
          terminated = true;
          break;
        case HirInst::Op::Jump:
          if (inst.target < 0 || static_cast<std::size_t>(inst.target) >= fn.blocks.size()) {
            fail("HIR verifier: jump target out of range");
          }
          terminated = true;
          break;
        case HirInst::Op::BranchZero:
          require_scalar(inst.lhs, "branch condition");
          if (kind_of(fn, inst.lhs) != Kind::Bool)
            fail("HIR verifier: branch condition requires Bool");
          if (inst.target < 0 || static_cast<std::size_t>(inst.target) >= fn.blocks.size()) {
            fail("HIR verifier: branch target out of range");
          }
          terminated = true;
          break;
        case HirInst::Op::Phi:
          dst("phi destination");
          if (inst.args.size() != block.preds.size()) {
            fail("HIR verifier: phi input count does not match predecessor count");
          }
          for (int arg : inst.args) {
            require_scalar(arg, "phi input");
            if (fn.value_types[arg] != fn.value_types[inst.dst])
              fail("HIR verifier: phi type mismatch");
          }
          break;
      }
      if (inst.dst >= 0) {
        if (static_cast<std::size_t>(inst.dst) >= definitions.size()) {
          fail("HIR verifier: destination out of range");
        }
        ++definitions[inst.dst];
      }
      (void)i;
    }
    if (!terminated) fail("HIR verifier: block has no terminator");
  }
  for (std::size_t v = 0; v < definitions.size(); ++v) {
    if (!used[v]) continue;
    if (definitions[v] != 1) {
      fail("HIR verifier: SSA value " + std::to_string(v) + " has " +
           std::to_string(definitions[v]) + " definitions");
    }
  }
}

Result compile_impl(const std::string& mlbc, const Options& options) {
  Result result;
  std::string temporary_asm;
  try {
    if (options.output.empty()) fail("AOT output path is required (-o)");
    if (options.format == OutputFormat::Shared) {
      fail("shared-library AOT output is not implemented in the first slice");
    }
    std::vector<std::uint8_t> bytes(mlbc.begin(), mlbc.end());
    mulang_vm::Loader loader;
    const mulang_vm::BytecodeImage image = loader.load_bytes(bytes);

    if (!image.type_metadata.present)
      fail(
          "AOT requires frontend type metadata; rebuild the bytecode with the "
          "current frontend");
    std::map<std::uint32_t, HirFunction> functions;
    for (const auto& code : image.codes) {
      DecodedCode code_decoded = decode_code(code);
      FunctionBuild build;
      build.code = &code;
      build.decoded = &code_decoded;
      HirFunction hir = build_hir(image, build);
      functions.emplace(code.code_id, std::move(hir));
    }
    if (functions.empty()) fail("AOT image has no code objects");
    if (functions.find(image.entry.entry_code_id) == functions.end()) {
      fail("AOT entry code object is missing");
    }
    for (auto& [id, fn] : functions) {
      if (fn.code->param_count > 8) {
        fail("AOT scalar subset supports at most 8 parameters (code " +
             std::to_string(id) + ")");
      }
    }
    prune_unreachable_codes(functions, image.entry.entry_code_id);
    for (auto& [id, fn] : functions) {
      (void)id;
      ssa_convert(fn);
      verify_hir(fn);
      for (const auto& block : fn.blocks)
        for (const auto& inst : block.insts) {
          if (inst.op != HirInst::Op::Call) continue;
          const auto* target =
              mulang_vm::find_code_types(image.type_metadata, inst.code);
          if (!target || target->params.size() != inst.args.size() ||
              target->result != fn.value_types[inst.dst])
            fail("AOT call/frontend signature mismatch");
          for (std::size_t i = 0; i < inst.args.size(); ++i)
            if (target->params[i] != fn.value_types[inst.args[i]])
              fail("AOT argument/frontend signature mismatch");
        }
    }

    int max_registers = 0;
    if (const char* value = std::getenv("MULANG_AOT_MAX_REGS")) {
      char* end = nullptr;
      const long parsed = std::strtol(value, &end, 10);
      if (!*value || *end || parsed < 1 || parsed > 16) {
        fail("MULANG_AOT_MAX_REGS must be in 1..16");
      }
      max_registers = static_cast<int>(parsed);
    }
    std::vector<CompiledFunction> compiled;
    compiled.reserve(functions.size());
    for (auto& [id, fn] : functions) {
      (void)id;
      CompiledFunction item;
      item.lir = lower_hir(fn);
      item.allocation = allocate(item.lir, max_registers);
      trace_allocation(item.lir, item.allocation);
      compiled.push_back(std::move(item));
    }
    result.assembly = emit_assembly(compiled, image.entry.entry_code_id);

    if (options.format == OutputFormat::Asm) {
      if (!write_text_file(options.output, result.assembly)) {
        fail("cannot write AOT assembly: " + options.output);
      }
      result.ok = true;
      return result;
    }

    const std::string asm_path = options.output + ".s";
    temporary_asm = asm_path;
    if (!write_text_file(asm_path, result.assembly)) {
      fail("cannot write temporary AOT assembly: " + asm_path);
    }
    std::vector<std::string> command;
    if (options.format == OutputFormat::Object) {
      command = {options.cc, "-c", asm_path, "-o", options.output};
      if (options.debug) command.insert(command.begin() + 1, "-g");
    } else {
      if (options.start_library.empty()) fail("AOT start library path is not configured");
      command = {options.cxx, asm_path, options.start_library, "-o", options.output};
      if (options.debug) command.insert(command.begin() + 1, "-g");
    }
    result.command = join_command(command);
    const int status = run_tool(command);
    if (status != 0) {
      fail("AOT toolchain driver failed (" + std::to_string(status) + "): " + result.command);
    }
    if (!options.keep_asm) std::remove(asm_path.c_str());
    result.ok = true;
    return result;
  } catch (const std::exception& error) {
    if (!temporary_asm.empty() && !options.keep_asm) {
      std::remove(temporary_asm.c_str());
    }
    result.ok = false;
    result.error = error.what();
    return result;
  }
}

}  // namespace

Result compile(const std::string& mlbc, const Options& options) {
  return compile_impl(mlbc, options);
}

}  // namespace mulang_aot
