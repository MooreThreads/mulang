#include "gpu/gir/gir.hpp"

#include <utility>

namespace mulang::accel::gir {

ir::ParseResult parse_gir(std::string_view source, ir::IRContext &context,
                          std::string file) {
  return ir::parse_ir(source, context, std::move(file));
}

} // namespace mulang::accel::gir
