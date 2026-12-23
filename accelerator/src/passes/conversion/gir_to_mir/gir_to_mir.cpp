#include "passes/conversion/gir_to_mir/gir_to_mir.hpp"

#include "ir/math_intrinsics.hpp"

#include <string>
#include <utility>
#include <vector>

#include "gpu/gir/gir.hpp"
#include "gpu/gir/ops.hpp"
#include "gpu/target/musa/mir/mir.hpp"
#include "gpu/target/musa/mir/ops.hpp"

namespace mulang::accel::passes::conversion {
namespace {

using ir::Block;
using ir::Module;
using ir::Operation;
using ir::Type;
using ir::Value;

namespace gir = ::mulang::accel::gir;
namespace mir = ::mulang::accel::gpu::target::musa::mir;

void add_error(pass::PassResult &result, std::string message) {
  result.errors.push_back(std::move(message));
}

Value mapped(const std::vector<std::pair<Value, Value>> &values, Value source) {
  for (const auto &item : values) {
    if (item.first == source)
      return item.second;
  }
  return {};
}

mir::OpKind arithmetic_kind(gir::OpKind kind) {
  switch (kind) {
  case gir::OpKind::FloatAdd:
    return mir::OpKind::FloatAddF32;
  case gir::OpKind::FloatSub:
    return mir::OpKind::FloatSubF32;
  case gir::OpKind::FloatMul:
    return mir::OpKind::FloatMulF32;
  case gir::OpKind::FloatDiv:
    return mir::OpKind::FloatDivF32;
  default:
    return mir::OpKind::Unknown;
  }
}

using ValueMap = std::vector<std::pair<Value, Value>>;

void convert_nested(const Block &source, Block &target, ValueMap &mapping,
                    pass::PassResult &result);

void convert_if(const Operation &operation, Block &target, ValueMap &mapping,
                pass::PassResult &result) {
  Value condition = mapped(mapping, operation.operand(0));
  if (!condition.valid()) {
    add_error(result, "GIR if condition was not mapped to MIR");
    return;
  }

  std::vector<Type> result_types;
  if (operation.result_count() == 1)
    result_types.push_back(operation.result(0).type());
  Operation &conditional = target.create_operation(
      mir::name(mir::OpKind::If), {condition}, result_types, operation.location());
  for (const auto &region : operation.regions()) {
    Block &branch = conditional.add_region().add_block();
    auto branch_mapping = mapping;
    convert_nested(region->block(0), branch, branch_mapping, result);
  }
  if (!result_types.empty()) {
    conditional.result(0).set_name(operation.result(0).name());
    mapping.emplace_back(operation.result(0), conditional.result(0));
  }
}

void convert_nested(const Block &source, Block &target, ValueMap &mapping,
                    pass::PassResult &result) {
  for (const auto &source_operation : source.operations()) {
    if (source_operation == nullptr)
      continue;
    const Operation &operation = *source_operation;

    switch (gir::kind(operation)) {
    case gir::OpKind::Load: {
      Value buffer = mapped(mapping, operation.operand(0));
      Value index = mapped(mapping, operation.operand(1));
      if (!buffer.valid() || !index.valid()) {
        add_error(result, "GIR load operand was not mapped to MIR");
        continue;
      }
      Value load = mir::Builder::global_load_f32(target, buffer, index,
                                                 operation.location());
      load.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), load);
      break;
    }

    case gir::OpKind::Store: {
      Value value = mapped(mapping, operation.operand(0));
      Value buffer = mapped(mapping, operation.operand(1));
      Value index = mapped(mapping, operation.operand(2));
      if (!value.valid() || !buffer.valid() || !index.valid()) {
        add_error(result, "GIR store operand was not mapped to MIR");
        continue;
      }
      mir::Builder::global_store_f32(target, value, buffer, index,
                                     operation.location());
      break;
    }

    case gir::OpKind::FloatConstant: {
      Value constant = mir::Builder::float_constant_f32(
          target, operation.generic_arguments()[0], operation.location());
      constant.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), constant);
      break;
    }

    case gir::OpKind::FloatRelu:
    case gir::OpKind::FloatNeg:
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  case gir::OpKind::GIR:
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
    {
      std::vector<Value> operands;
      for (const auto &operand : operation.operands()) {
        Value value = mapped(mapping, operand->value());
        if (!value.valid()) {
          add_error(result, "GIR math operand was not mapped to MIR");
          break;
        }
        operands.push_back(value);
      }
      if (operands.size() != operation.operand_count())
        continue;
      const auto *intrinsic =
          ir::find_math_intrinsic(operation.name(), &ir::MathIntrinsic::gir);
      const std::string name =
          intrinsic ? std::string(intrinsic->mir)
                    : mir::name(gir::kind(operation) == gir::OpKind::FloatNeg
                                    ? mir::OpKind::FloatNegF32
                                    : mir::OpKind::FloatReluF32);
      Value converted = target
                            .create_operation(name, operands, {Type::f32()},
                                              operation.location())
                            .result(0);
      converted.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), converted);
      break;
    }

    case gir::OpKind::FloatAdd:
    case gir::OpKind::FloatSub:
    case gir::OpKind::FloatMul:
    case gir::OpKind::FloatDiv: {
      Value left = mapped(mapping, operation.operand(0));
      Value right = mapped(mapping, operation.operand(1));
      if (!left.valid() || !right.valid()) {
        add_error(result, "GIR arithmetic operand was not mapped to MIR");
        continue;
      }
      Value add = mir::Builder::float_binary_f32(
          target, arithmetic_kind(gir::kind(operation)), left, right,
          operation.location());
      add.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), add);
      break;
    }

    case gir::OpKind::FloatCompare: {
      Value left = mapped(mapping, operation.operand(0));
      Value right = mapped(mapping, operation.operand(1));
      if (!left.valid() || !right.valid()) {
        add_error(result, "GIR comparison operand was not mapped to MIR");
        continue;
      }
      Operation &comparison = target.create_operation(
          mir::name(mir::OpKind::FloatCompare), {left, right},
          {Type::boolean()}, operation.location());
      comparison.add_generic_argument(operation.generic_arguments()[0]);
      comparison.result(0).set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), comparison.result(0));
      break;
    }

    case gir::OpKind::If:
      convert_if(operation, target, mapping, result);
      break;

    case gir::OpKind::Yield: {
      Value value = mapped(mapping, operation.operand(0));
      if (!value.valid()) {
        add_error(result, "GIR yield operand was not mapped to MIR");
        continue;
      }
      target.create_operation(mir::name(mir::OpKind::Yield), {value}, {},
                              operation.location());
      break;
    }

    default:
      add_error(result, "unsupported GIR operation in nested conversion: " +
                            operation.name());
      break;
    }
  }
}

pass::PassResult lower_kernel(const Operation *kernel, ir::Module &output) {
  pass::PassResult result;

  Operation &target_kernel =
      mir::Builder::kernel(output, kernel->symbol_name(), kernel->location());
  for (const auto &argument : kernel->generic_arguments())
    target_kernel.add_generic_argument(argument);
  if (!output.register_symbol(target_kernel)) {
    add_error(result, "duplicate MIR kernel symbol");
    return result;
  }
  Block &target_body = mir::Builder::body(target_kernel);
  const Block &source_body = kernel->region(0).block(0);

  std::vector<std::pair<Value, Value>> mapping;
  for (const auto &source_operation : source_body.operations()) {
    if (source_operation == nullptr)
      continue;
    const Operation &operation = *source_operation;

    switch (gir::kind(operation)) {
    case gir::OpKind::Input: {
      Value value =
          mir::Builder::input(target_body, operation.result(0).type(),
                              operation.result(0).name(), operation.location());
      mapping.emplace_back(operation.result(0), value);
      break;
    }

    case gir::OpKind::BlockId: {
      Value index =
          mir::Builder::block_index(target_body, operation.location());
      index.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), index);
      break;
    }

    case gir::OpKind::ThreadId: {
      Value index =
          mir::Builder::thread_index(target_body, operation.location());
      index.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), index);
      break;
    }

    case gir::OpKind::Constant: {
      if (operation.generic_arguments().size() != 1) {
        add_error(result, "GIR constant is missing its literal");
        continue;
      }
      Value constant = mir::Builder::constant(
          target_body, operation.generic_arguments()[0], operation.location());
      constant.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), constant);
      break;
    }

    case gir::OpKind::IndexMulAdd: {
      std::vector<Value> operands;
      for (std::size_t i = 0; i < operation.operand_count(); ++i) {
        Value value = mapped(mapping, operation.operand(i));
        if (!value.valid()) {
          add_error(result, "GIR index operand was not mapped to MIR");
          break;
        }
        operands.push_back(value);
      }
      if (operands.size() != 3)
        continue;
      Value converted =
          mir::Builder::index_mul_add(target_body, operands[0], operands[1],
                                      operands[2], operation.location());
      converted.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), converted);
      break;
    }

    case gir::OpKind::IndexLessThan: {
      Value left = mapped(mapping, operation.operand(0));
      Value right = mapped(mapping, operation.operand(1));
      if (!left.valid() || !right.valid()) {
        add_error(result, "GIR comparison operand was not mapped to MIR");
        continue;
      }
      Value converted = mir::Builder::index_less_than(target_body, left, right,
                                                      operation.location());
      converted.set_name(operation.result(0).name());
      mapping.emplace_back(operation.result(0), converted);
      break;
    }

    case gir::OpKind::If:
      convert_if(operation, target_body, mapping, result);
      break;

    case gir::OpKind::Output: {
      Value buffer = mapped(mapping, operation.operand(0));
      if (!buffer.valid()) {
        add_error(result, "GIR output was not mapped to MIR");
        continue;
      }
      mir::Builder::output(target_body, buffer, operation.location());
      break;
    }

    case gir::OpKind::Return:
      mir::Builder::finish(target_body, operation.location());
      break;

    default:
      add_error(result, "unsupported GIR operation: " + operation.name());
      break;
    }
  }

  return result;
}

} // namespace

pass::PassResult GIRToMIRPass::run(const ir::Module &input,
                                   ir::Module &output) {
  pass::PassResult result;
  const auto checked = gir::verify_gir(input);
  if (!checked.ok()) {
    result.errors.push_back(checked.summary());
    return result;
  }
  for (const auto &operation : input.entry_block().operations()) {
    result = lower_kernel(operation.get(), output);
    if (!result.ok())
      return result;
  }
  const auto verified = mir::verify_mir(output);
  if (!verified.ok())
    result.errors.push_back(verified.summary());
  return result;
}

} // namespace mulang::accel::passes::conversion
