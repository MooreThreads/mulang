#pragma once

#include <iosfwd>
#include <string>
#include <string_view>

#include "ir/parser.hpp"
#include "ir/verifier.hpp"
#include "gpu/target/musa/mir/ops.hpp"

namespace mulang::accel::gpu::target::musa::mir {

ir::ParseResult parse_mir(std::string_view source, ir::IRContext &context,
                          std::string file = {});

ir::VerificationResult verify_mir(const ir::Module &module);

void print_mir(const ir::Module &module, std::ostream &output);
std::string print_mir(const ir::Module &module);

} // namespace mulang::accel::gpu::target::musa::mir
