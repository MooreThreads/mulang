#pragma once

#include <iosfwd>
#include <string>
#include <string_view>

#include "ir/parser.hpp"
#include "ir/verifier.hpp"
#include "gpu/gir/ops.hpp"

namespace mulang::accel::gir {

ir::ParseResult parse_gir(std::string_view source, ir::IRContext &context,
                          std::string file = {});

ir::VerificationResult verify_gir(const ir::Module &module);

void print_gir(const ir::Module &module, std::ostream &output);
std::string print_gir(const ir::Module &module);

} // namespace mulang::accel::gir
