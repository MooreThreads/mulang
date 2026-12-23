#pragma once

#include <deque>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "mulang_vm/image.hpp"

namespace mulang_frontend::bytecode {

using Op = mulang_vm::Opcode;
using mulang_vm::ConstTag;
using mulang_vm::ExternalValueTag;
using mulang_vm::GlobalInitKind;
using mulang_vm::KlassKind;

struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Image : mulang_vm::BytecodeImage {
  std::deque<mulang_vm::Type> *type_nodes = nullptr;
  std::map<int, mulang_vm::ValueType> global_types;
  int next_code = 1;
  int minor = 0;
  int string(const std::string &text);
  int constant(ConstTag tag, mulang_vm::ConstPayload payload);
  int integer(std::int64_t value);
  int text(const std::string &value);
  int global(const std::string &name, bool mutable_binding, GlobalInitKind kind,
             int reference);
  std::string encode();
  const mulang_vm::Type &type(int id) const;
  int array_type(int element);
  int function_type(const std::vector<int> &params, int result);
  int applied_type(int signature, int count);
};

struct Instruction {
  int op;
  std::vector<int> args;
  mulang_vm::ValueType value_type;
};

struct Function {
  Image &image;
  int next_reg;
  int next_label = 0;
  int break_label = -1;
  int continue_label = -1;
  int max_args = 0;
  std::vector<int> constants;
  std::vector<Instruction> instructions;
  std::map<int, mulang_vm::ValueType> value_types;
  std::map<int, mulang_vm::ValueType> input_types;
  mulang_vm::ValueType result_type;

  explicit Function(Image &image, int start = 0)
      : image(image), next_reg(start) {}
  int reg();
  mulang_vm::ValueType value_type(int reg) const;
  void set_type(int reg, int type,
                mulang_vm::ValueForm form = mulang_vm::ValueForm::Value);
  void input(int reg, int type,
             mulang_vm::ValueForm form = mulang_vm::ValueForm::Value);
  int label() { return next_label++; }
  void emit(Op op, std::vector<int> args);
  void mark(int label) { instructions.push_back({0, {label}, {}}); }
  int load_constant(int constant);
  int integer(std::int64_t value) {
    return load_constant(image.integer(value));
  }
  int unit();
  int cell(int value);
  int call(int callee, const std::vector<int> &args);
  int device_call(int kernel, const std::vector<int> &args, int result_type);
  int method(int receiver, const std::string &name);
  void finish(int id, const std::string &name, int params, int captures);
};

}  // namespace mulang_frontend::bytecode
