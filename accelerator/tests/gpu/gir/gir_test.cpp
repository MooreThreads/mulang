#include <cstdlib>
#include <iostream>
#include <string>

#include "gpu/gir/gir.hpp"

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "gir-test: " << message << '\n';
    std::exit(1);
  }
}

const std::string kGir = R"(module {
  gir.kernel @vadd {
    %A = gir.input : buffer<global, ?xf32>
    %B = gir.input : buffer<global, ?xf32>
    %C = gir.input : buffer<global, ?xf32>
    %N = gir.input : index
    %bx = gir.block_id x : index
    %tx = gir.thread_id x : index
    %stride = gir.constant 256 : index
    %i = gir.index.mul_add %bx, %stride, %tx : index
    %valid = gir.index.less_than %i, %N : bool
    gir.if %valid {
      %a = gir.load %A, %i : f32
      %b = gir.load %B, %i : f32
      %c = gir.float.add %a, %b : f32
      gir.store %c, %C, %i
    }
    gir.output %C
    gir.return
  }
}
)";

} // namespace

int main() {
  using namespace mulang::accel;

  ir::IRContext context;
  auto parsed = gir::parse_gir(kGir, context, "vector_add.gir");
  require(parsed.ok(), "GIR should parse");
  require(gir::verify_gir(*parsed.module).ok(), "GIR should verify");

  const std::string printed = gir::print_gir(*parsed.module);
  require(printed.find("gir.kernel @vadd") != std::string::npos,
          "printer should preserve the GIR kernel");
  require(printed.find("gir.thread_id") != std::string::npos,
          "printer should preserve thread indexing");
  require(printed.find("gir.store") != std::string::npos,
          "printer should preserve the store");

  ir::IRContext invalid_context;
  auto invalid = gir::parse_gir("module {\n"
                                "  gir.kernel @bad {\n"
                                "    %x = gir.thread_id x : f32\n"
                                "    gir.return\n"
                                "  }\n"
                                "}\n",
                                invalid_context, "invalid.gir");
  require(invalid.ok(), "invalid GIR should parse generically");
  require(!gir::verify_gir(*invalid.module).ok(),
          "GIR verifier should reject an invalid thread id type");

  std::cout << "accelerator GIR tests passed\n";
  return 0;
}
