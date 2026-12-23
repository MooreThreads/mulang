#pragma once

#include <iosfwd>
#include <string>
#include <string_view>

#include "ir/parser.hpp"
#include "ir/verifier.hpp"

namespace mulang::accel::csir {

// A CSIR module contains CIR graphs and SIR schedules in one top-level
// Module. CIR and SIR are separate regions of meaning, not separate modules.
ir::ParseResult parse_csir(std::string_view source, ir::IRContext &context,
                           std::string file = {});

ir::VerificationResult verify_csir(const ir::Module &module);

void print_csir(const ir::Module &module, std::ostream &output);
std::string print_csir(const ir::Module &module);

} // namespace mulang::accel::csir
