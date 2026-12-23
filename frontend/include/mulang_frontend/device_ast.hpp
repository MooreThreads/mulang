#pragma once

#include <string>
#include <string_view>

#include "mulang_frontend/checker.hpp"

namespace mulang_frontend {

// The checked device slice passed across the compiler/tool process boundary.
// It retains the complete checked source tree because device composition
// declarations may be module-level or nested in a host function. The
// accelerator builder still consumes only device-relevant nodes.
struct CheckedDeviceAST {
  ParseResult tree;
  TypeArena types;
};

// Private, versioned interchange. Writers require a successful check result;
// readers validate its structure but do not rerun inference or name resolution.
// Both throw std::runtime_error on invalid input or a mismatched format.
std::string write_checked_device_ast(const CheckResult &checked);
CheckedDeviceAST read_checked_device_ast(std::string_view bytes);

} // namespace mulang_frontend
