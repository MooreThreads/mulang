#include "gpu/gir/gir.hpp"

#include "ir/math_intrinsics.hpp"

#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace mulang::accel::gir {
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

void verify_operation(const Operation &operation, const Block &block,
                      VerificationResult &result, bool nested) {
  const std::string &name = operation.name();

  if (name == "gir.input") {
    if (nested || operation.operand_count() != 0 ||
        operation.result_count() != 1 ||
        (!is_buffer(operation.result(0)) &&
         !is_type(operation.result(0), "index"))) {
      add_error(result, operation,
                "gir.input expects one buffer or index result at kernel scope");
    }
    return;
  }

  if (name == "gir.output") {
    if (nested || operation.operand_count() != 1 ||
        operation.result_count() != 0 || !is_buffer(operation.operand(0))) {
      add_error(result, operation,
                "gir.output expects one buffer operand at kernel scope");
    }
    return;
  }

  if (name == "gir.block_id" || name == "gir.thread_id") {
    if (nested || !has_axis_x(operation) || operation.operand_count() != 0 ||
        operation.result_count() != 1 ||
        !is_type(operation.result(0), "index")) {
      add_error(result, operation,
                "gir block/thread id expects axis x and one index result");
    }
    return;
  }

  if (name == "gir.constant") {
    if (nested || operation.generic_arguments().size() != 1 ||
        operation.operand_count() != 0 || operation.result_count() != 1 ||
        !is_type(operation.result(0), "index")) {
      add_error(result, operation,
                "gir.constant expects one value and one index result");
    }
    return;
  }

  if (name == "gir.index.mul_add") {
    if (operation.operand_count() != 3 || operation.result_count() != 1 ||
        !is_type(operation.result(0), "index")) {
      add_error(result, operation,
                "gir.index.mul_add expects three index operands and one "
                "index result");
      return;
    }
    for (std::size_t i = 0; i < operation.operand_count(); ++i) {
      if (!is_type(operation.operand(i), "index") ||
          operation.operand(i).defining_block() != &block) {
        add_error(result, operation,
                  "gir.index.mul_add operands must be local index values");
      }
    }
    return;
  }

  if (name == "gir.index.less_than") {
    if (operation.operand_count() != 2 || operation.result_count() != 1 ||
        !is_type(operation.result(0), "bool")) {
      add_error(result, operation,
                "gir.index.less_than expects two index operands and one bool "
                "result");
      return;
    }
    for (std::size_t i = 0; i < operation.operand_count(); ++i) {
      if (!is_type(operation.operand(i), "index") ||
          operation.operand(i).defining_block() != &block) {
        add_error(result, operation,
                  "gir.index.less_than operands must be local index values");
      }
    }
    return;
  }

  if (name == "gir.load") {
    if (operation.operand_count() != 2 || operation.result_count() != 1 ||
        !is_buffer(operation.operand(0)) ||
        !is_type(operation.operand(1), "index") ||
        !is_type(operation.result(0), "f32")) {
      add_error(result, operation,
                "gir.load expects buffer, index and f32 result");
    }
    return;
  }

  if (name == "gir.store") {
    if (operation.operand_count() != 3 || operation.result_count() != 0 ||
        !is_type(operation.operand(0), "f32") ||
        !is_buffer(operation.operand(1)) ||
        !is_type(operation.operand(2), "index")) {
      add_error(result, operation,
                "gir.store expects f32 value, buffer and index operands");
    }
    return;
  }

  if (name == "gir.float.constant") {
    if (operation.generic_arguments().size() != 1 ||
        operation.operand_count() != 0 || operation.result_count() != 1 ||
        !is_type(operation.result(0), "f32")) {
      add_error(result, operation,
                "gir.float.constant expects one literal and one f32 result");
    }
    return;
  }

  if (const auto *intrinsic =
          ir::find_math_intrinsic(name, &ir::MathIntrinsic::gir)) {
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

  if (name == "gir.float.relu" || name == "gir.float.neg") {
    if (operation.operand_count() != 1 || operation.result_count() != 1 ||
        !is_type(operation.operand(0), "f32") ||
        !is_type(operation.result(0), "f32")) {
      add_error(result, operation,
                name + " expects one f32 operand and one f32 result");
    }
    return;
  }

  if (name == "gir.float.add" || name == "gir.float.sub" ||
      name == "gir.float.mul" || name == "gir.float.div") {
    if (operation.operand_count() != 2 || operation.result_count() != 1 ||
        !is_type(operation.operand(0), "f32") ||
        !is_type(operation.operand(1), "f32") ||
        !is_type(operation.result(0), "f32")) {
      add_error(result, operation,
                name + " expects two f32 operands and one f32 result");
    }
    return;
  }

  if (name == "gir.float.cmp") {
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

  if (name == "gir.if") {
    if (!ir::verify_conditional_regions(operation, "gir.yield", result))
      return;
    const bool yields_value = operation.result_count() == 1;
    if (yields_value && !is_type(operation.result(0), "f32")) {
      add_error(result, operation, "gir.if result must be f32");
      return;
    }
    for (const auto &region : operation.regions()) {
      const Block &branch = region->block(0);
      const auto &operations = branch.operations();
      const std::size_t count = operations.size() - (yields_value ? 1 : 0);
      for (std::size_t i = 0; i < count; ++i)
        verify_operation(*operations[i], branch, result, true);
    }
    return;
  }

  if (name == "gir.barrier") {
    if (!nested || operation.operand_count() != 0 ||
        operation.result_count() != 0) {
      add_error(result, operation,
                "gir.barrier expects no operands or results in a region");
    }
    return;
  }

  if (name == "gir.return") {
    if (nested || operation.operand_count() != 0 ||
        operation.result_count() != 0) {
      add_error(result, operation,
                "gir.return expects no operands or results at kernel scope");
    }
    return;
  }

  add_error(result, operation,
            "operation '" + name + "' is not allowed in GIR");
}

void verify_kernel(const Operation &kernel, VerificationResult &result) {
  if (kernel.symbol_name().empty()) {
    add_error(result, kernel, "gir.kernel must have a symbol name");
  }
  if (kernel.region_count() != 1 || kernel.region(0).block_count() != 1) {
    add_error(result, kernel, "gir.kernel must contain exactly one body block");
    return;
  }

  const Block &block = kernel.region(0).block(0);
  bool has_return = false;
  bool has_output = false;
  for (const auto &operation : block.operations()) {
    if (operation == nullptr)
      continue;
    if (operation->name() == "gir.return")
      has_return = true;
    if (operation->name() == "gir.output")
      has_output = true;
    verify_operation(*operation, block, result, false);
  }
  if (!has_output)
    add_error(result, kernel, "gir.kernel must contain a gir.output");
  if (!has_return)
    add_error(result, kernel, "gir.kernel must contain a gir.return");
}

} // namespace

ir::VerificationResult verify_gir(const ir::Module &module) {
  VerificationResult result = ir::verify(module);
  if (!result.ok())
    return result;

  std::set<std::string> symbols;
  for (const auto &operation : module.entry_block().operations()) {
    if (operation == nullptr)
      continue;
    if (operation->name() != "gir.kernel") {
      add_error(result, *operation,
                "GIR module may contain only gir.kernel operations");
      continue;
    }
    if (!symbols.insert(operation->symbol_name()).second) {
      add_error(result, *operation, "duplicate GIR kernel symbol");
    }
    verify_kernel(*operation, result);
  }
  if (module.entry_block().operation_count() == 0) {
    result.errors.push_back(
        {"GIR module must contain at least one gir.kernel", {}});
  }
  return result;
}

} // namespace mulang::accel::gir
