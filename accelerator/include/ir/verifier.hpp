#pragma once

#include <string>
#include <vector>

#include "ir/ir.hpp"

namespace mulang::accel::ir {

struct VerificationError {
  std::string message;
  Location location;
};

struct VerificationResult {
  std::vector<VerificationError> errors;

  bool ok() const noexcept { return errors.empty(); }
  std::string summary() const;
};

VerificationResult verify(const Module &module);

bool verify_conditional_regions(const Operation &operation,
                                std::string_view yield_name,
                                VerificationResult &result);

} // namespace mulang::accel::ir
