#pragma once

#include <iosfwd>
#include <string>

#include "codegen/gpu/musa/musa_ir.hpp"

namespace mulang::accel::codegen::gpu::musa {

void print_musa(const Module& module, std::ostream& output);
std::string print_musa(const Module& module);

}  // namespace mulang::accel::codegen::gpu::musa

