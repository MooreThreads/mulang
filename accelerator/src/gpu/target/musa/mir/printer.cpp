#include "gpu/target/musa/mir/mir.hpp"

#include <ostream>
#include <sstream>

#include "ir/printer.hpp"

namespace mulang::accel::gpu::target::musa::mir {

void print_mir(const ir::Module &module, std::ostream &output) {
  ir::print_ir(module, output);
}

std::string print_mir(const ir::Module &module) {
  std::ostringstream output;
  print_mir(module, output);
  return output.str();
}

} // namespace mulang::accel::gpu::target::musa::mir
