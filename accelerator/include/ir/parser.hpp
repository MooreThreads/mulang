#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ir/ir.hpp"

namespace mulang::accel::ir {

struct ParseError {
  std::string message;
  Location location;
};

struct ParseResult {
  std::unique_ptr<Module> module;
  std::vector<ParseError> errors;

  bool ok() const noexcept { return errors.empty() && module != nullptr; }
};

ParseResult parse_ir(std::string_view source, IRContext &context,
                     std::string file = {});

} // namespace mulang::accel::ir
