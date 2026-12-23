#include "ir/verifier.hpp"

#include <algorithm>
#include <sstream>

namespace mulang::accel::ir {
namespace {

void add_error(VerificationResult &result, const std::string &message,
               const Location &location) {
  result.errors.push_back(VerificationError{message, location});
}

void verify_block(const Module &module, const Block &block,
                  VerificationResult &result) {
  if (block.parent_region() == nullptr) {
    add_error(result, "block has no parent region", Location::unknown());
  }

  for (const auto &argument : block.arguments()) {
    if (argument == nullptr) {
      add_error(result, "block contains a null argument", Location::unknown());
      continue;
    }
    if (argument->owner_block_ != &block) {
      add_error(result, "block argument has an invalid owner",
                Location::unknown());
    }
    if (argument->context_ != &module.context()) {
      add_error(result, "block argument belongs to another IR context",
                Location::unknown());
    }
  }

  for (const auto &operation : block.operations()) {
    if (operation == nullptr) {
      add_error(result, "block contains a null operation", Location::unknown());
      continue;
    }
    if (operation->parent_block() != &block) {
      add_error(result, "operation has an invalid parent block",
                operation->location());
    }
    if (&operation->context() != &module.context()) {
      add_error(result, "operation belongs to another IR context",
                operation->location());
    }

    for (const auto &operand : operation->operands()) {
      if (operand == nullptr || !operand->value().valid()) {
        add_error(result, "operation contains an invalid operand",
                  operation->location());
        continue;
      }
      if (operand->value().impl()->context_ != &module.context()) {
        add_error(result, "operand belongs to another IR context",
                  operation->location());
      }
      const auto &uses = operand->value().impl()->uses_;
      if (std::find(uses.begin(), uses.end(), operand.get()) == uses.end()) {
        add_error(result, "operand is missing from the value use-list",
                  operation->location());
      }
    }

    for (const auto &result_value : operation->results()) {
      if (result_value == nullptr) {
        add_error(result, "operation contains a null result",
                  operation->location());
        continue;
      }
      if (result_value->owner_operation_ != operation.get()) {
        add_error(result, "result has an invalid defining operation",
                  operation->location());
      }
      if (result_value->context_ != &module.context()) {
        add_error(result, "result belongs to another IR context",
                  operation->location());
      }
      for (Use *use : result_value->uses_) {
        if (use == nullptr || use->user() == nullptr) {
          add_error(result, "result contains an invalid use",
                    operation->location());
        }
      }
    }

    for (const auto &region : operation->regions()) {
      if (region == nullptr) {
        add_error(result, "operation contains a null region",
                  operation->location());
        continue;
      }
      if (region->parent_operation() != operation.get()) {
        add_error(result, "region has an invalid parent operation",
                  operation->location());
      }
      for (const auto &nested_block : region->blocks()) {
        if (nested_block == nullptr) {
          add_error(result, "region contains a null block",
                    operation->location());
          continue;
        }
        verify_block(module, *nested_block, result);
      }
    }
  }
}

} // namespace

std::string VerificationResult::summary() const {
  std::ostringstream output;
  for (std::size_t i = 0; i < errors.size(); ++i) {
    if (i != 0)
      output << '\n';
    const VerificationError &error = errors[i];
    if (!error.location.file.empty()) {
      output << error.location.file << ':' << error.location.line << ':'
             << error.location.column << ": ";
    }
    output << error.message;
  }
  return output.str();
}

VerificationResult verify(const Module &module) {
  VerificationResult result;
  if (module.body().block_count() == 0) {
    add_error(result, "module has no body block", Location::unknown());
    return result;
  }
  for (const auto &block : module.body().blocks()) {
    if (block == nullptr) {
      add_error(result, "module contains a null body block",
                Location::unknown());
      continue;
    }
    verify_block(module, *block, result);
  }
  return result;
}

bool verify_conditional_regions(const Operation &operation,
                                std::string_view yield_name,
                                VerificationResult &result) {
  const auto fail = [&](const std::string &message) {
    add_error(result, operation.name() + " " + message, operation.location());
    return false;
  };
  const bool yields_value = operation.result_count() == 1;
  if (operation.operand_count() != 1 ||
      operation.operand(0).type() != Type::boolean() ||
      operation.result_count() > 1 || operation.region_count() == 0 ||
      operation.region_count() > 2 ||
      (yields_value && operation.region_count() != 2))
    return fail("expects a bool condition and two branches for a result");

  for (const auto &region : operation.regions()) {
    if (region->block_count() != 1)
      return fail("expects one block per branch");
    if (!yields_value)
      continue;
    const auto &operations = region->block(0).operations();
    if (operations.empty())
      return fail("expects a yield in each branch");
    const Operation &yield = *operations.back();
    if (yield.name() != yield_name || yield.operand_count() != 1 ||
        yield.result_count() != 0 || yield.region_count() != 0 ||
        yield.operand(0).type() != operation.result(0).type())
      return fail("expects each branch to yield a value of the result type");
  }
  return true;
}

} // namespace mulang::accel::ir
