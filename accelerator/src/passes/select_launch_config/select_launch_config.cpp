#include "passes/select_launch_config/select_launch_config.hpp"

#include <stdexcept>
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

std::string argument_after(const Operation *operation, std::string_view key) {
  if (operation == nullptr)
    return {};
  const auto &arguments = operation->generic_arguments();
  for (std::size_t i = 0; i + 1 < arguments.size(); ++i)
    if (arguments[i] == key)
      return arguments[i + 1];
  return {};
}

std::string attribute_value(const Operation *operation, std::string_view key) {
  if (operation == nullptr)
    return {};
  if (const std::string *value = operation->attribute(key))
    return *value;
  return {};
}

std::string first_result_name(const Operation *operation) {
  if (operation == nullptr || operation->result_count() == 0)
    return {};
  return operation->result(0).name();
}

const Operation *find_named_operation(const Block &block, std::string_view name,
                                      std::string_view result_name) {
  for (const auto &operation : block.operations()) {
    if (operation == nullptr || operation->name() != name)
      continue;
    if (result_name.empty() || first_result_name(operation.get()) == result_name)
      return operation.get();
  }
  return nullptr;
}

std::string find_tile_size(Block &block) {
  if (Operation *tile = find_operation(block, "sir.tile")) {
    const auto &arguments = tile->generic_arguments();
    if (arguments.size() == 2 && arguments[0] == "x")
      return arguments[1];
  }
  if (Operation *split = find_operation(block, "sir.split")) {
    const std::string size = attribute_value(split, "size");
    if (!size.empty())
      return size;
    const auto &arguments = split->generic_arguments();
    if (arguments.size() >= 2)
      return arguments.back();
  }
  // A missing tile is valid: the target policy supplies the default logical
  // tile. In particular, canonical SIR may rely on target defaults.
  return "128";
}

bool add_argument_pair(Block &block, std::string_view name,
                       std::string_view first, std::string_view second,
                       const Operation &anchor) {
  Operation &operation = block.create_operation(std::string(name), {}, {},
                                                anchor.location());
  operation.add_generic_argument(std::string(first));
  operation.add_generic_argument(std::string(second));
  return true;
}

} // namespace

pass::PassResult SelectLaunchConfigPass::run(ir::Module &module) {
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
    if (find_operation(block, "sir.target") == nullptr) {
      result.errors.push_back(
          "SelectLaunchConfig requires a sir.target in each schedule");
      return result;
    }

    const std::string tile_size = find_tile_size(block);
    try {
      const int tile = std::stoi(tile_size);
      if (tile <= 0)
        throw std::out_of_range("non-positive tile");
    } catch (...) {
      result.errors.push_back("SelectLaunchConfig requires a positive " 
                              "sir.tile size: " + tile_size);
      return result;
    }

    const Operation *requested = find_operation(block, "sir.launch_config");
    std::string requested_block = attribute_value(requested, "block_x");
    if (requested_block.empty())
      requested_block = argument_after(requested, "block_x");
    std::string requested_grid = attribute_value(requested, "grid");
    if (requested_grid.empty())
      requested_grid = argument_after(requested, "grid");
    const std::string block_size = requested_block.empty() ? tile_size : requested_block;
    try {
      const int block_threads = std::stoi(block_size);
      if (block_threads <= 0)
        throw std::out_of_range("non-positive block");
    } catch (...) {
      result.errors.push_back("SelectLaunchConfig requires a positive block_x: " +
                              block_size);
      return result;
    }

    const Operation &anchor = *operation;
    const bool canonical = find_operation(block, "sir.axis") != nullptr ||
                            find_operation(block, "sir.split") != nullptr;
    const Operation *grid_def =
        find_named_operation(block, "sir.extent", "requested_grid");
    if (find_operation(block, "sir.launch") == nullptr && grid_def != nullptr) {
      Operation &selected = block.create_operation(
          "sir.launch", {grid_def->result(0)},
          {ir::Type::custom("!sir.launch")}, anchor.location());
      selected.result(0).set_name("launch");
      selected.add_attribute("block_x", block_size);
    }

    if (canonical) {
      if (requested != nullptr)
        block.erase(*const_cast<Operation *>(requested));
      continue;
    }

    if (find_operation(block, "sir.grid") == nullptr)
      add_argument_pair(block, "sir.grid", "x",
                        requested_grid.empty() ? tile_size : requested_grid,
                        anchor);
    if (find_operation(block, "sir.block") == nullptr)
      add_argument_pair(block, "sir.block", "x", block_size, anchor);
  }
  return result;
}

} // namespace mulang::accel::passes
