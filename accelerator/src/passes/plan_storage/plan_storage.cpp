#include "passes/plan_storage/plan_storage.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace mulang::accel::passes {
namespace {

using ir::Block;
using ir::Module;
using ir::Operation;

Operation *find_operation(Block &block, std::string_view name) {
  for (auto &operation : block.operations())
    if (operation != nullptr && operation->name() == name)
      return operation.get();
  return nullptr;
}

bool has_operand_plan(Block &block, std::string_view name,
                      ir::Value value) {
  for (auto &operation : block.operations()) {
    if (operation == nullptr || operation->name() != name ||
        operation->operand_count() != 1)
      continue;
    if (operation->operand(0) == value)
      return true;
  }
  return false;
}
Operation *find_storage(Block &block, std::string_view role) {
  for (auto &operation : block.operations()) {
    if (operation == nullptr || operation->name() != "sir.storage")
      continue;
    const auto &arguments = operation->generic_arguments();
    if (!arguments.empty() && arguments[0] == role)
      return operation.get();
  }
  return nullptr;
}

void add_storage(Block &block, std::string_view role,
                 const Operation &anchor) {
  Operation &storage =
      block.create_operation("sir.storage", {}, {}, anchor.location());
  storage.add_generic_argument(std::string(role));
  storage.add_generic_argument("global");
}

} // namespace

pass::PassResult PlanStoragePass::run(ir::Module &module) {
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
    const bool canonical = find_storage(block, "input") == nullptr &&
                           find_operation(block, "sir.axis") != nullptr;
    if (!canonical) {
      if (find_storage(block, "input") == nullptr)
        add_storage(block, "input", *operation);
      if (find_storage(block, "output") == nullptr)
        add_storage(block, "output", *operation);
    }

    std::vector<Operation *> reads;
    std::vector<Operation *> writes;
    for (const auto &candidate : block.operations()) {
      if (candidate == nullptr)
        continue;
      if (candidate->name() == "sir.cache_read" &&
          candidate->operand_count() == 1)
        reads.push_back(candidate.get());
      if (candidate->name() == "sir.writeback" &&
          candidate->operand_count() == 1)
        writes.push_back(candidate.get());
    }
    for (Operation *read : reads) {
      const ir::Value view = read->operand(0);
      if (!has_operand_plan(block, "sir.load", view)) {
        Operation &load = block.create_operation("sir.load", {view}, {},
                                                  operation->location());
        load.add_attribute("space", "register");
      }
      if (canonical)
        block.erase(*read);
    }
    for (Operation *write : writes) {
      const ir::Value view = write->operand(0);
      if (!has_operand_plan(block, "sir.store", view)) {
        Operation &store = block.create_operation("sir.store", {view}, {},
                                                   operation->location());
        store.add_attribute("space", "global");
        if (!write->generic_arguments().empty())
          store.add_generic_argument(write->generic_arguments().front());
      }
      if (canonical)
        block.erase(*write);
    }
  }
  return result;
}

} // namespace mulang::accel::passes
