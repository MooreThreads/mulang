#include "csir/csir.hpp"

#include <utility>

namespace mulang::accel::csir {

ir::ParseResult parse_csir(std::string_view source, ir::IRContext &context,
                           std::string file) {
  return ir::parse_ir(source, context, std::move(file));
}

} // namespace mulang::accel::csir
