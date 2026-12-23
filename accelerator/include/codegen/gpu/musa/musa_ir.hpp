#pragma once

#include <string>
#include <vector>

namespace mulang::accel::codegen::gpu::musa {

enum class OpKind {
  BlockIndex,
  ThreadIndex,
  Constant,
  IndexMulAdd,
  LessThan,
  LoadF32,
  StoreF32,
  AddF32,
  SubF32,
  MulF32,
  DivF32,
  ConstantF32,
  ReluF32,
  NegF32,
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY) MIR,
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  FloatCompare,
  If,
  Assign,
  Return,
};

struct Operation {
  OpKind kind;
  std::string result;
  std::vector<std::string> operands;
  std::string literal;
  std::vector<Operation> body;
  std::vector<Operation> else_body = {};
};

struct Argument {
  std::string name;
  std::string type;
  bool output = false;
};

struct Kernel {
  std::string name;
  std::vector<Argument> arguments;
  std::string size_name = "N";
  std::vector<Operation> body;
};

// Host C ABI wrapper for one kernel. Argument order matches the kernel and
// host_buffers; output flags determine the direction of each transfer.
struct LaunchBridge {
  std::string name;
  std::string kernel_name;
  std::vector<Argument> arguments;
  int block_size = 0;
};

struct Module {
  std::vector<Kernel> kernels;
  std::vector<LaunchBridge> bridges;
};

const char *op_name(OpKind kind);

} // namespace mulang::accel::codegen::gpu::musa
