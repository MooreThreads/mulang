#pragma once

#include <string>

#include "mulang_frontend/checker.hpp"

namespace mulang_frontend {

std::string pretty_checked_ast(const CheckResult& result, bool color = false);

}  // namespace mulang_frontend
