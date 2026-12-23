#pragma once

#include <string>
#include <string_view>

#include "ir/ir.hpp"

namespace mulang::accel::gir {

enum class OpKind {
  Kernel,
  Input,
  Output,
  BlockId,
  ThreadId,
  Constant,
  IndexMulAdd,
  IndexLessThan,
  Load,
  Store,
  FloatAdd,
  FloatSub,
  FloatMul,
  FloatDiv,
  FloatConstant,
  FloatRelu,
  FloatNeg,
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY) GIR,
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  FloatCompare,
  If,
  Yield,
  Barrier,
  Return,
  Unknown,
};

inline OpKind kind(const ir::Operation &operation) {
  const std::string_view name = operation.name();
  if (name == "gir.kernel")
    return OpKind::Kernel;
  if (name == "gir.input")
    return OpKind::Input;
  if (name == "gir.output")
    return OpKind::Output;
  if (name == "gir.block_id")
    return OpKind::BlockId;
  if (name == "gir.thread_id")
    return OpKind::ThreadId;
  if (name == "gir.constant")
    return OpKind::Constant;
  if (name == "gir.index.mul_add")
    return OpKind::IndexMulAdd;
  if (name == "gir.index.less_than")
    return OpKind::IndexLessThan;
  if (name == "gir.load")
    return OpKind::Load;
  if (name == "gir.store")
    return OpKind::Store;
  if (name == "gir.float.add")
    return OpKind::FloatAdd;
  if (name == "gir.float.sub")
    return OpKind::FloatSub;
  if (name == "gir.float.mul")
    return OpKind::FloatMul;
  if (name == "gir.float.div")
    return OpKind::FloatDiv;
  if (name == "gir.float.constant")
    return OpKind::FloatConstant;
  if (name == "gir.float.relu")
    return OpKind::FloatRelu;
  if (name == "gir.float.neg")
    return OpKind::FloatNeg;
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  if (name == "gir." #FUNCTION)                                                \
    return OpKind::GIR;
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  if (name == "gir.float.cmp")
    return OpKind::FloatCompare;
  if (name == "gir.if")
    return OpKind::If;
  if (name == "gir.yield")
    return OpKind::Yield;
  if (name == "gir.barrier")
    return OpKind::Barrier;
  if (name == "gir.return")
    return OpKind::Return;
  return OpKind::Unknown;
}

inline const char *name(OpKind operation) {
  switch (operation) {
  case OpKind::Kernel:
    return "gir.kernel";
  case OpKind::Input:
    return "gir.input";
  case OpKind::Output:
    return "gir.output";
  case OpKind::BlockId:
    return "gir.block_id";
  case OpKind::ThreadId:
    return "gir.thread_id";
  case OpKind::Constant:
    return "gir.constant";
  case OpKind::IndexMulAdd:
    return "gir.index.mul_add";
  case OpKind::IndexLessThan:
    return "gir.index.less_than";
  case OpKind::Load:
    return "gir.load";
  case OpKind::Store:
    return "gir.store";
  case OpKind::FloatAdd:
    return "gir.float.add";
  case OpKind::FloatSub:
    return "gir.float.sub";
  case OpKind::FloatMul:
    return "gir.float.mul";
  case OpKind::FloatDiv:
    return "gir.float.div";
  case OpKind::FloatConstant:
    return "gir.float.constant";
  case OpKind::FloatRelu:
    return "gir.float.relu";
  case OpKind::FloatNeg:
    return "gir.float.neg";
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  case OpKind::GIR:                                                            \
    return "gir." #FUNCTION;
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  case OpKind::FloatCompare:
    return "gir.float.cmp";
  case OpKind::If:
    return "gir.if";
  case OpKind::Yield:
    return "gir.yield";
  case OpKind::Barrier:
    return "gir.barrier";
  case OpKind::Return:
    return "gir.return";
  case OpKind::Unknown:
    return "<unknown>";
  }
  return "<unknown>";
}

class Builder {
public:
  static ir::Operation &kernel(ir::Module &module, std::string symbol,
                               ir::Location location = {}) {
    return module.entry_block().create_operation(
        name(OpKind::Kernel), {}, {}, std::move(location), std::move(symbol));
  }

  static ir::Block &body(ir::Operation &operation) {
    return operation.add_region().add_block();
  }

  static ir::Value input(ir::Block &block, ir::Type type,
                         std::string value_name, ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(OpKind::Input), {}, {std::move(type)}, std::move(location));
    ir::Value result = operation.result(0);
    result.set_name(std::move(value_name));
    return result;
  }

  static ir::Value output(ir::Block &block, ir::Value buffer,
                          ir::Location location = {}) {
    block.create_operation(name(OpKind::Output), {buffer}, {},
                           std::move(location));
    return buffer;
  }

  static ir::Value block_id(ir::Block &block, ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(OpKind::BlockId), {}, {ir::Type::index()}, std::move(location));
    operation.add_generic_argument("x");
    return operation.result(0);
  }

  static ir::Value thread_id(ir::Block &block, ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(OpKind::ThreadId), {}, {ir::Type::index()}, std::move(location));
    operation.add_generic_argument("x");
    return operation.result(0);
  }

  static ir::Value constant(ir::Block &block, std::string literal,
                            ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(OpKind::Constant), {}, {ir::Type::index()}, std::move(location));
    operation.add_generic_argument(std::move(literal));
    return operation.result(0);
  }

  static ir::Value index_mul_add(ir::Block &block, ir::Value a, ir::Value b,
                                 ir::Value c, ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::IndexMulAdd), {a, b, c},
                               {ir::Type::index()}, std::move(location));
    return operation.result(0);
  }

  static ir::Value index_less_than(ir::Block &block, ir::Value a, ir::Value b,
                                   ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::IndexLessThan), {a, b},
                               {ir::Type::boolean()}, std::move(location));
    return operation.result(0);
  }

  static ir::Value load(ir::Block &block, ir::Value buffer, ir::Value index,
                        ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::Load), {buffer, index},
                               {ir::Type::f32()}, std::move(location));
    return operation.result(0);
  }

  static void store(ir::Block &block, ir::Value value, ir::Value buffer,
                    ir::Value index, ir::Location location = {}) {
    block.create_operation(name(OpKind::Store), {value, buffer, index}, {},
                           std::move(location));
  }

  static ir::Value float_add(ir::Block &block, ir::Value a, ir::Value b,
                             ir::Location location = {}) {
    return float_binary(block, OpKind::FloatAdd, a, b, std::move(location));
  }

  static ir::Value float_binary(ir::Block &block, OpKind kind, ir::Value a,
                                ir::Value b, ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(kind), {a, b}, {ir::Type::f32()}, std::move(location));
    return operation.result(0);
  }

  static ir::Value float_constant(ir::Block &block, std::string literal,
                                  ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::FloatConstant), {},
                               {ir::Type::f32()}, std::move(location));
    operation.add_generic_argument(std::move(literal));
    return operation.result(0);
  }

  static ir::Value float_relu(ir::Block &block, ir::Value value,
                              ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::FloatRelu), {value},
                               {ir::Type::f32()}, std::move(location));
    return operation.result(0);
  }

  static ir::Value sinf(ir::Block &block, ir::Value value,
                        ir::Location location = {}) {
    return block
        .create_operation(name(OpKind::Sinf), {value}, {ir::Type::f32()},
                          std::move(location))
        .result(0);
  }

  static ir::Block &if_body(ir::Block &block, ir::Value condition,
                            ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(OpKind::If), {condition}, {}, std::move(location));
    return operation.add_region().add_block();
  }

  static void barrier(ir::Block &block, ir::Location location = {}) {
    block.create_operation(name(OpKind::Barrier), {}, {}, std::move(location));
  }

  static void finish(ir::Block &block, ir::Location location = {}) {
    block.create_operation(name(OpKind::Return), {}, {}, std::move(location));
  }
};

} // namespace mulang::accel::gir
