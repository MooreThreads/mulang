#include <cstdlib>
#include <iostream>
#include <string>

#include "gpu/gir/gir.hpp"
#include "gpu/target/musa/mir/mir.hpp"
#include "pass/pass.hpp"
#include "passes/conversion/gir_to_mir/gir_to_mir.hpp"

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "mir-test: " << message << '\n';
    std::exit(1);
  }
}

const std::string kGir = R"(module {
  gir.kernel @vadd_kernel {
    %x = gir.input : buffer<global, ?xf32>
    %y = gir.input : buffer<global, ?xf32>
    %out = gir.input : buffer<global, ?xf32>
    %N = gir.input : index
    %tile = gir.block_id x : index
    %lane = gir.thread_id x : index
    %block = gir.constant 256 : index
    %i = gir.index.mul_add %tile, %block, %lane : index
    %valid = gir.index.less_than %i, %N : bool
    gir.if %valid {
      %a = gir.load %x, %i : f32
      %b = gir.load %y, %i : f32
      %c = gir.float.add %a, %b : f32
      gir.store %c, %out, %i
    }
    gir.output %out
    gir.return
  }
}
)";

} // namespace

int main() {
  using namespace mulang::accel;

  ir::IRContext context;
  auto parsed = gir::parse_gir(kGir, context, "vadd.gir");
  require(parsed.ok(), "GIR should parse");
  require(gir::verify_gir(*parsed.module).ok(), "GIR should verify");

  ir::Module output(context);
  pass::ConversionPassManager manager;
  manager.add(std::make_unique<passes::conversion::GIRToMIRPass>());
  const auto result = manager.run(*parsed.module, output);
  require(result.ok(), result.summary().c_str());
  require(gpu::target::musa::mir::verify_mir(output).ok(), "MIR should verify");

  const std::string printed = gpu::target::musa::mir::print_mir(output);
  require(printed.find("mir.kernel @vadd_kernel") != std::string::npos,
          "MIR should preserve the kernel symbol");
  require(printed.find("mir.block_index") != std::string::npos,
          "MIR should contain MUSA block index");
  require(printed.find("mir.global_load_f32") != std::string::npos,
          "MIR should contain MUSA global loads");
  require(printed.find("mir.global_store_f32") != std::string::npos,
          "MIR should contain MUSA global store");

  std::cout << "GIR to MIR tests passed\n";
  return 0;
}
