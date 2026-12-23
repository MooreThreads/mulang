#include "gpu/target/musa/mir/mir.hpp"

#include <utility>

namespace mulang::accel::gpu::target::musa::mir {

ir::ParseResult parse_mir(std::string_view source, ir::IRContext &context,
                          std::string file) {
  return ir::parse_ir(source, context, std::move(file));
}

} // namespace mulang::accel::gpu::target::musa::mir
