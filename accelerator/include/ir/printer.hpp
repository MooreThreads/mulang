#pragma once

#include <iosfwd>
#include <string>

#include "ir/ir.hpp"

namespace mulang::accel::ir {

void print_ir(const Module &module, std::ostream &output);
std::string print_ir(const Module &module);

} // namespace mulang::accel::ir
