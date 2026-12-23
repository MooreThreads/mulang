#pragma once

#include <string>
#include <string_view>

#include "ir/ir.hpp"

namespace mulang::accel::gpu::target::musa::mir {

enum class OpKind {
  Kernel,
  Input,
  Output,
  BlockIndex,
  ThreadIndex,
  Constant,
  IndexMulAdd,
  IndexLessThan,
  GlobalLoadF32,
  GlobalStoreF32,
  FloatAddF32,
  FloatSubF32,
  FloatMulF32,
  FloatDivF32,
  FloatConstantF32,
  FloatReluF32,
  FloatNegF32,
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY) MIR,
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  FloatCompare,
  If,
  Yield,
  Return,
  Unknown,
};

inline OpKind kind(const ir::Operation &operation) {
  const std::string_view name = operation.name();
  if (name == "mir.kernel")
    return OpKind::Kernel;
  if (name == "mir.input")
    return OpKind::Input;
  if (name == "mir.output")
    return OpKind::Output;
  if (name == "mir.block_index")
    return OpKind::BlockIndex;
  if (name == "mir.thread_index")
    return OpKind::ThreadIndex;
  if (name == "mir.constant")
    return OpKind::Constant;
  if (name == "mir.index.mul_add")
    return OpKind::IndexMulAdd;
  if (name == "mir.index.less_than")
    return OpKind::IndexLessThan;
  if (name == "mir.global_load_f32")
    return OpKind::GlobalLoadF32;
  if (name == "mir.global_store_f32")
    return OpKind::GlobalStoreF32;
  if (name == "mir.float_add_f32")
    return OpKind::FloatAddF32;
  if (name == "mir.float_sub_f32")
    return OpKind::FloatSubF32;
  if (name == "mir.float_mul_f32")
    return OpKind::FloatMulF32;
  if (name == "mir.float_div_f32")
    return OpKind::FloatDivF32;
  if (name == "mir.float_constant_f32")
    return OpKind::FloatConstantF32;
  if (name == "mir.float_relu_f32")
    return OpKind::FloatReluF32;
  if (name == "mir.float_neg_f32")
    return OpKind::FloatNegF32;
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  if (name == "mir." #MIR_NAME)                                                \
    return OpKind::MIR;
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  if (name == "mir.float_cmp_f32")
    return OpKind::FloatCompare;
  if (name == "mir.if")
    return OpKind::If;
  if (name == "mir.yield")
    return OpKind::Yield;
  if (name == "mir.return")
    return OpKind::Return;
  return OpKind::Unknown;
}

inline const char *name(OpKind operation) {
  switch (operation) {
  case OpKind::Kernel:
    return "mir.kernel";
  case OpKind::Input:
    return "mir.input";
  case OpKind::Output:
    return "mir.output";
  case OpKind::BlockIndex:
    return "mir.block_index";
  case OpKind::ThreadIndex:
    return "mir.thread_index";
  case OpKind::Constant:
    return "mir.constant";
  case OpKind::IndexMulAdd:
    return "mir.index.mul_add";
  case OpKind::IndexLessThan:
    return "mir.index.less_than";
  case OpKind::GlobalLoadF32:
    return "mir.global_load_f32";
  case OpKind::GlobalStoreF32:
    return "mir.global_store_f32";
  case OpKind::FloatAddF32:
    return "mir.float_add_f32";
  case OpKind::FloatSubF32:
    return "mir.float_sub_f32";
  case OpKind::FloatMulF32:
    return "mir.float_mul_f32";
  case OpKind::FloatDivF32:
    return "mir.float_div_f32";
  case OpKind::FloatConstantF32:
    return "mir.float_constant_f32";
  case OpKind::FloatReluF32:
    return "mir.float_relu_f32";
  case OpKind::FloatNegF32:
    return "mir.float_neg_f32";
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  case OpKind::MIR:                                                            \
    return "mir." #MIR_NAME;
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  case OpKind::FloatCompare:
    return "mir.float_cmp_f32";
  case OpKind::If:
    return "mir.if";
  case OpKind::Yield:
    return "mir.yield";
  case OpKind::Return:
    return "mir.return";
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

  static void output(ir::Block &block, ir::Value buffer,
                     ir::Location location = {}) {
    block.create_operation(name(OpKind::Output), {buffer}, {},
                           std::move(location));
  }

  static ir::Value block_index(ir::Block &block, ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(OpKind::BlockIndex), {}, {ir::Type::index()}, std::move(location));
    operation.add_generic_argument("x");
    return operation.result(0);
  }

  static ir::Value thread_index(ir::Block &block, ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::ThreadIndex), {},
                               {ir::Type::index()}, std::move(location));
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

  static ir::Value global_load_f32(ir::Block &block, ir::Value buffer,
                                   ir::Value index,
                                   ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::GlobalLoadF32), {buffer, index},
                               {ir::Type::f32()}, std::move(location));
    return operation.result(0);
  }

  static void global_store_f32(ir::Block &block, ir::Value value,
                               ir::Value buffer, ir::Value index,
                               ir::Location location = {}) {
    block.create_operation(name(OpKind::GlobalStoreF32), {value, buffer, index},
                           {}, std::move(location));
  }

  static ir::Value float_add_f32(ir::Block &block, ir::Value a, ir::Value b,
                                 ir::Location location = {}) {
    return float_binary_f32(block, OpKind::FloatAddF32, a, b,
                            std::move(location));
  }

  static ir::Value float_binary_f32(ir::Block &block, OpKind kind, ir::Value a,
                                    ir::Value b, ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(kind), {a, b}, {ir::Type::f32()}, std::move(location));
    return operation.result(0);
  }

  static ir::Value float_constant_f32(ir::Block &block, std::string literal,
                                      ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::FloatConstantF32), {},
                               {ir::Type::f32()}, std::move(location));
    operation.add_generic_argument(std::move(literal));
    return operation.result(0);
  }

  static ir::Value float_relu_f32(ir::Block &block, ir::Value value,
                                  ir::Location location = {}) {
    ir::Operation &operation =
        block.create_operation(name(OpKind::FloatReluF32), {value},
                               {ir::Type::f32()}, std::move(location));
    return operation.result(0);
  }

  static ir::Value sin_f32(ir::Block &block, ir::Value value,
                           ir::Location location = {}) {
    return block
        .create_operation(name(OpKind::SinF32), {value}, {ir::Type::f32()},
                          std::move(location))
        .result(0);
  }

  static ir::Block &if_body(ir::Block &block, ir::Value condition,
                            ir::Location location = {}) {
    ir::Operation &operation = block.create_operation(
        name(OpKind::If), {condition}, {}, std::move(location));
    return operation.add_region().add_block();
  }

  static void finish(ir::Block &block, ir::Location location = {}) {
    block.create_operation(name(OpKind::Return), {}, {}, std::move(location));
  }
};

} // namespace mulang::accel::gpu::target::musa::mir
