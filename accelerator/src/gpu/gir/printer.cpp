#include "gpu/gir/gir.hpp"

#include <ostream>
#include <sstream>

#include "ir/printer.hpp"

namespace mulang::accel::gir {

void print_gir(const ir::Module &module, std::ostream &output) {
  ir::print_ir(module, output);
}

std::string print_gir(const ir::Module &module) {
  std::ostringstream output;
  print_gir(module, output);
  return output.str();
}

} // namespace mulang::accel::gir
