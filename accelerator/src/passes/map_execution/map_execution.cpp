#include "passes/map_execution/map_execution.hpp"

#include <string>
#include <string_view>

namespace mulang::accel::passes {
namespace {

using ir::Block;
using ir::Module;
using ir::Operation;

Operation *find_operation(Block &block, std::string_view name) {
  for (auto &operation : block.operations()) {
    if (operation != nullptr && operation->name() == name)
      return operation.get();
  }
  return nullptr;
}

Operation *find_named(Block &block, std::string_view name,
                      std::string_view result_name) {
  for (auto &operation : block.operations()) {
    if (operation == nullptr || operation->name() != name ||
        operation->result_count() == 0)
      continue;
    for (std::size_t i = 0; i < operation->result_count(); ++i)
      if (operation->result(i).name() == result_name)
        return operation.get();
  }
  return nullptr;
}

bool has_canonical_binding(Block &block, std::string_view axis_name,
                           std::string_view unit) {
  for (auto &operation : block.operations()) {
    if (operation == nullptr || operation->name() != "sir.bind" ||
        operation->operand_count() != 2)
      continue;
    const std::string *value = operation->attribute("unit");
    const std::string *axis = operation->attribute("axis");
    if (value != nullptr && axis != nullptr && *value == unit &&
        *axis == axis_name)
      return true;
  }
  return false;
}

void add_canonical_binding(Block &block, ir::Value logical, ir::Value launch,
                           std::string_view unit, std::string_view axis,
                           std::string_view distribution,
                           const Operation &anchor) {
  Operation &binding = block.create_operation(
      "sir.bind", {logical, launch}, {}, anchor.location());
  binding.add_attribute("unit", std::string(unit));
  binding.add_attribute("axis", std::string(axis));
  binding.add_attribute("distribution", std::string(distribution));
}

bool has_binding(Block &block, std::string_view logical,
                 std::string_view target) {
  for (auto &operation : block.operations()) {
    if (operation == nullptr || operation->name() != "sir.bind")
      continue;
    const auto &arguments = operation->generic_arguments();
    if (arguments.size() == 2 && arguments[0] == logical &&
        arguments[1] == target)
      return true;
  }
  return false;
}

void add_binding(Block &block, std::string_view logical,
                 std::string_view target, const Operation &anchor) {
  Operation &binding =
      block.create_operation("sir.bind", {}, {}, anchor.location());
  binding.add_generic_argument(std::string(logical));
  binding.add_generic_argument(std::string(target));
}

std::string find_block_size(Block &block) {
  if (Operation *shape = find_operation(block, "sir.block")) {
    const auto &arguments = shape->generic_arguments();
    if (arguments.size() == 2 && arguments[0] == "x")
      return arguments[1];
  }
  if (Operation *tile = find_operation(block, "sir.tile")) {
    const auto &arguments = tile->generic_arguments();
    if (arguments.size() == 2 && arguments[0] == "x")
      return arguments[1];
  }
  return "128";
}

} // namespace

pass::PassResult MapExecutionPass::run(ir::Module &module) {
  pass::PassResult result;
  for (auto &operation : module.entry_block().operations()) {
    if (operation == nullptr || operation->name() != "sir.schedule")
      continue;
    if (operation->region_count() != 1 ||
        operation->region(0).block_count() != 1) {
      result.errors.push_back(
          "sir.schedule must contain exactly one schedule block");
      return result;
    }

    Block &block = operation->region(0).block(0);
    const Operation &anchor = *operation;
    const Operation *launch = find_operation(block, "sir.launch");
    Operation *tile = find_named(block, "sir.split", "tile");
    Operation *inner = find_named(block, "sir.split", "inner");
    if (launch != nullptr && tile != nullptr && inner != nullptr) {
      if (!has_canonical_binding(block, "x", "block"))
        add_canonical_binding(block, tile->result(1), launch->result(0),
                              "block", "x", "cyclic", anchor);
      if (!has_canonical_binding(block, "x", "thread"))
        add_canonical_binding(block, inner->result(0), launch->result(0),
                              "thread", "x", "linear", anchor);
      for (std::size_t i = 0; i < block.operations().size();) {
        Operation *candidate = block.operations()[i].get();
        if (candidate != nullptr &&
            (candidate->name() == "sir.block" || candidate->name() == "sir.tail" ||
             (candidate->name() == "sir.bind" && candidate->operand_count() == 0))) {
          block.erase(*candidate);
          continue;
        }
        ++i;
      }
      continue;
    }

    if (find_operation(block, "sir.block") == nullptr &&
        (launch == nullptr || tile == nullptr || inner == nullptr)) {
      Operation &shape =
          block.create_operation("sir.block", {}, {}, anchor.location());
      shape.add_generic_argument("x");
      shape.add_generic_argument(find_block_size(block));
    }
    if (!has_binding(block, "tile", "block.x"))
      add_binding(block, "tile", "block.x", anchor);
    if (!has_binding(block, "lane", "thread.x"))
      add_binding(block, "lane", "thread.x", anchor);

    if (find_operation(block, "sir.tail") == nullptr) {
      Operation &tail =
          block.create_operation("sir.tail", {}, {}, anchor.location());
      tail.add_generic_argument("predicate");
    }
  }
  return result;
}

} // namespace mulang::accel::passes
