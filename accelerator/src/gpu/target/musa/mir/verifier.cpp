#include "gpu/target/musa/mir/mir.hpp"

#include "ir/math_intrinsics.hpp"

#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace mulang::accel::gpu::target::musa::mir {
namespace {

using ir::Block;
using ir::Module;
using ir::Operation;
using ir::Value;
using ir::VerificationResult;

void add_error(VerificationResult &result, const Operation &operation,
               std::string message) {
  result.errors.push_back(
      ir::VerificationError{std::move(message), operation.location()});
}

bool is_type(const Value &value, std::string_view spelling) {
  return value.valid() && value.type().spelling() == spelling;
}

bool is_buffer(const Value &value) {
  return value.valid() && value.type().spelling().find("buffer<") == 0;
}

bool has_axis_x(const Operation &operation) {
  const auto &arguments = operation.generic_arguments();
  return arguments.size() == 1 && arguments[0] == "x";
}

void verify_nested(const Operation &operation, const Block &block,
                   VerificationResult &result) {
  const std::string &name = operation.name();

  if (name == "mir.global_load_f32") {
    if (operation.operand_count() != 2 || operation.result_count() != 1 ||
        !is_buffer(operation.operand(0)) ||
        !is_type(operation.operand(1), "index") ||
        !is_type(operation.result(0), "f32")) {
      add_error(result, operation,
                "mir.global_load_f32 expects buffer, index and f32 result");
    }
    return;
  }

  if (name == "mir.global_store_f32") {
    if (operation.operand_count() != 3 || operation.result_count() != 0 ||
        !is_type(operation.operand(0), "f32") ||
        !is_buffer(operation.operand(1)) ||
        !is_type(operation.operand(2), "index")) {
      add_error(result, operation,
                "mir.global_store_f32 expects f32, buffer and index operands");
    }
    return;
  }

  if (name == "mir.float_constant_f32") {
    if (operation.generic_arguments().size() != 1 ||
        operation.operand_count() != 0 || operation.result_count() != 1 ||
        !is_type(operation.result(0), "f32")) {
      add_error(result, operation,
                "mir.float_constant_f32 expects one literal and f32 result");
    }
    return;
  }

  if (const auto *intrinsic =
          ir::find_math_intrinsic(name, &ir::MathIntrinsic::mir)) {
    if (operation.operand_count() != intrinsic->arity ||
        operation.result_count() != 1 || !is_type(operation.result(0), "f32") ||
        !operation.generic_arguments().empty() ||
        operation.region_count() != 0) {
      add_error(result, operation,
                name + " has invalid math intrinsic signature");
      return;
    }
    for (std::size_t i = 0; i < operation.operand_count(); ++i) {
      if (!is_type(operation.operand(i), "f32"))
        add_error(result, operation, name + " expects f32 operands");
    }
    return;
  }

  if (name == "mir.float_relu_f32" || name == "mir.float_neg_f32") {
    if (operation.operand_count() != 1 || operation.result_count() != 1 ||
        !is_type(operation.operand(0), "f32") ||
        !is_type(operation.result(0), "f32")) {
      add_error(result, operation,
                name + " expects one f32 operand and one f32 result");
    }
    return;
  }

  if (name == "mir.float_add_f32" || name == "mir.float_sub_f32" ||
      name == "mir.float_mul_f32" || name == "mir.float_div_f32") {
    if (operation.operand_count() != 2 || operation.result_count() != 1 ||
        !is_type(operation.operand(0), "f32") ||
        !is_type(operation.operand(1), "f32") ||
        !is_type(operation.result(0), "f32")) {
      add_error(result, operation,
                name + " expects two f32 operands and one f32 result");
    }
    return;
  }

  if (name == "mir.float_cmp_f32") {
    const auto &arguments = operation.generic_arguments();
    if (arguments.size() != 1 || ir::comparison_symbol(arguments[0]).empty() ||
        operation.operand_count() != 2 || operation.result_count() != 1 ||
        !is_type(operation.operand(0), "f32") ||
        !is_type(operation.operand(1), "f32") ||
        !is_type(operation.result(0), "bool")) {
      add_error(result, operation,
                name + " expects a predicate, two f32 operands and a bool result");
    }
    return;
  }

  if (name == "mir.if") {
    if (!ir::verify_conditional_regions(operation, "mir.yield", result))
      return;
    const bool yields_value = operation.result_count() == 1;
    if (yields_value && !is_type(operation.result(0), "f32")) {
      add_error(result, operation, "mir.if result must be f32");
      return;
    }
    for (const auto &region : operation.regions()) {
      const Block &branch = region->block(0);
      const auto &operations = branch.operations();
      const std::size_t count = operations.size() - (yields_value ? 1 : 0);
      for (std::size_t i = 0; i < count; ++i)
        verify_nested(*operations[i], branch, result);
    }
    return;
  }

  add_error(result, operation,
            "operation '" + name + "' is not allowed in MIR region");
  (void)block;
}

void verify_kernel(const Operation &kernel, VerificationResult &result) {
  if (kernel.symbol_name().empty())
    add_error(result, kernel, "mir.kernel must have a symbol name");
  if (kernel.region_count() != 1 || kernel.region(0).block_count() != 1) {
    add_error(result, kernel, "mir.kernel must contain one body block");
    return;
  }

  const Block &block = kernel.region(0).block(0);
  bool has_output = false;
  bool has_return = false;
  for (const auto &operation : block.operations()) {
    if (operation == nullptr)
      continue;
    const std::string &name = operation->name();

    if (name == "mir.input") {
      if (operation->operand_count() != 0 || operation->result_count() != 1 ||
          (!is_buffer(operation->result(0)) &&
           !is_type(operation->result(0), "index"))) {
        add_error(result, *operation,
                  "mir.input expects one buffer or index result");
      }
    } else if (name == "mir.output") {
      if (operation->operand_count() != 1 || operation->result_count() != 0 ||
          !is_buffer(operation->operand(0))) {
        add_error(result, *operation, "mir.output expects one buffer operand");
      }
      has_output = true;
    } else if (name == "mir.block_index" || name == "mir.thread_index") {
      if (!has_axis_x(*operation) || operation->operand_count() != 0 ||
          operation->result_count() != 1 ||
          !is_type(operation->result(0), "index")) {
        add_error(result, *operation,
                  "mir block/thread index expects axis x and index result");
      }
    } else if (name == "mir.constant") {
      if (operation->generic_arguments().size() != 1 ||
          operation->operand_count() != 0 || operation->result_count() != 1 ||
          !is_type(operation->result(0), "index")) {
        add_error(result, *operation,
                  "mir.constant expects one value and index result");
      }
    } else if (name == "mir.index.mul_add") {
      if (operation->operand_count() != 3 || operation->result_count() != 1 ||
          !is_type(operation->result(0), "index")) {
        add_error(result, *operation,
                  "mir.index.mul_add expects three index operands");
      }
    } else if (name == "mir.index.less_than") {
      if (operation->operand_count() != 2 || operation->result_count() != 1 ||
          !is_type(operation->result(0), "bool")) {
        add_error(result, *operation,
                  "mir.index.less_than expects two indexes and bool result");
      }
    } else if (name == "mir.return") {
      if (operation->operand_count() != 0 || operation->result_count() != 0) {
        add_error(result, *operation,
                  "mir.return expects no operands or results");
      }
      has_return = true;
    } else {
      verify_nested(*operation, block, result);
    }
  }

  if (!has_output)
    add_error(result, kernel, "mir.kernel must contain a mir.output");
  if (!has_return)
    add_error(result, kernel, "mir.kernel must contain a mir.return");
}

} // namespace

ir::VerificationResult verify_mir(const ir::Module &module) {
  VerificationResult result = ir::verify(module);
  if (!result.ok())
    return result;

  std::set<std::string> symbols;
  for (const auto &operation : module.entry_block().operations()) {
    if (operation == nullptr)
      continue;
    if (operation->name() != "mir.kernel") {
      add_error(result, *operation,
                "MIR module may contain only mir.kernel operations");
      continue;
    }
    if (!symbols.insert(operation->symbol_name()).second)
      add_error(result, *operation, "duplicate MIR kernel symbol");
    verify_kernel(*operation, result);
  }

  if (module.entry_block().operation_count() == 0)
    result.errors.push_back({"MIR module must contain a mir.kernel", {}});

  return result;
}

} // namespace mulang::accel::gpu::target::musa::mir
