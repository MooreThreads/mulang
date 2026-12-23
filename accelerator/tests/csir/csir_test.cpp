#include <cstdlib>
#include <iostream>
#include <string>

#include "csir/csir.hpp"

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "csir-test: " << message << '\n';
    std::exit(1);
  }
}

const std::string kCsir = R"(module {
  cir.graph @vadd {
    %x = cir.input : tensor<?xf32>
    %y = cir.input : tensor<?xf32>
    %out = cir.add %x, %y : tensor<?xf32>
    cir.output %out
  }

  sir.schedule @vadd_musa for @vadd {
    sir.target musa
    sir.exec elementwise
    sir.grid x 256
    sir.block x 256
    sir.bind tile block.x
    sir.bind lane thread.x
    sir.tail predicate
    sir.storage input global
    sir.storage output global
  }
}
)";

const std::string kCanonicalSir = R"(module {
  cir.graph @vadd {
    %x = cir.input : tensor<?xf32>
    %y = cir.input : tensor<?xf32>
    %sum = cir.add %x, %y : tensor<?xf32>
    cir.output %sum
  }
  sir.schedule @vadd_musa for @vadd {
    sir.target musa
    sir.exec elementwise
    %i = sir.axis cir(%sum) {dim = 0} : !sir.axis
    %inner, %tile = sir.split %i {size = 128} : !sir.axis, !sir.axis
    %n = sir.extent %i : index
    %requested_grid = sir.extent %tile : index
    sir.launch_config %requested_grid {block_x = 128}
    %base = sir.layout %n {strides = [1]} : !sir.layout
    %tiled = sir.tile_layout %base, %inner, %tile : !sir.layout
    %x_buf = sir.input cir(%x), %base {space = global} : !sir.buffer
    %y_buf = sir.input cir(%y), %base {space = global} : !sir.buffer
    %out_buf = sir.output %base {space = global} : !sir.buffer
    %xt = sir.view %x_buf, %tiled : !sir.view
    %yt = sir.view %y_buf, %tiled : !sir.view
    %ot = sir.view %out_buf, %tiled : !sir.view
    sir.cache_read %xt {space = register}
    sir.cache_read %yt {space = register}
    sir.writeback cir(%sum), %ot
  }
}
)";
} // namespace

int main() {
  using namespace mulang::accel;

  ir::IRContext context;
  auto parsed = csir::parse_csir(kCsir, context, "vector_add.csir");
  require(parsed.ok(), "CSIR should parse");
  require(csir::verify_csir(*parsed.module).ok(), "CSIR should verify");

  const std::string printed = csir::print_csir(*parsed.module);
  require(printed.find("cir.graph @vadd") != std::string::npos,
          "CSIR should print the CIR graph");
  require(printed.find("cir.add %x, %y") != std::string::npos,
          "CSIR should print the computation graph");
  require(printed.find("sir.schedule @vadd_musa for @vadd") !=
              std::string::npos,
          "CSIR should print the SIR graph reference");
  require(printed.find("sir.target musa") != std::string::npos,
          "CSIR should print the target");
  require(printed.find("sir.bind tile block.x") != std::string::npos,
          "CSIR should print execution binding");
  require(printed.find("sir.tail predicate") != std::string::npos,
          "CSIR should print tail policy");

  ir::IRContext canonical_context;
  auto canonical = csir::parse_csir(kCanonicalSir, canonical_context,
                                    "canonical.csir");
  require(canonical.ok(), "canonical SIR should parse");
  auto canonical_verification = csir::verify_csir(*canonical.module);
  if (!canonical_verification.ok())
    std::cerr << canonical_verification.summary() << '\n';
  require(canonical_verification.ok(),
          "canonical SIR should verify");
  const std::string canonical_printed = csir::print_csir(*canonical.module);
  require(canonical_printed.find("%inner, %tile = sir.split %i") !=
              std::string::npos,
          "canonical SIR should preserve multiple results");
  require(canonical_printed.find("sir.input cir(%x), %base") !=
              std::string::npos,
          "canonical SIR should preserve CIR references and operands");


  ir::IRContext invalid_cir_context;
  auto invalid_cir = csir::parse_csir("module {\n"
                                      "  cir.graph @bad {\n"
                                      "    %x = cir.input : tensor<?xf32>\n"
                                      "    cir.target musa\n"
                                      "    cir.output %x\n"
                                      "  }\n"
                                      "}\n",
                                      invalid_cir_context, "invalid.cir");
  require(invalid_cir.ok(),
          "invalid CIR syntax should still parse generically");
  require(!csir::verify_csir(*invalid_cir.module).ok(),
          "CSIR should reject target operations inside CIR");

  ir::IRContext invalid_target_context;
  auto invalid_target =
      csir::parse_csir("module {\n"
                       "  cir.graph @vadd {\n"
                       "    %x = cir.input : tensor<?xf32>\n"
                       "    cir.output %x\n"
                       "  }\n"
                       "  sir.schedule @bad for @vadd {\n"
                       "    sir.target cuda\n"
                       "    sir.block x 256\n"
                       "  }\n"
                       "}\n",
                       invalid_target_context, "invalid-target.csir");
  require(invalid_target.ok(), "invalid target CSIR should parse");
  require(!csir::verify_csir(*invalid_target.module).ok(),
          "CSIR should reject unsupported targets");

  ir::IRContext unknown_graph_context;
  auto unknown_graph =
      csir::parse_csir("module {\n"
                       "  cir.graph @vadd {\n"
                       "    %x = cir.input : tensor<?xf32>\n"
                       "    cir.output %x\n"
                       "  }\n"
                       "  sir.schedule @bad for @missing {\n"
                       "    sir.target musa\n"
                       "    sir.block x 256\n"
                       "  }\n"
                       "}\n",
                       unknown_graph_context, "unknown-graph.csir");
  require(unknown_graph.ok(), "unknown graph CSIR should parse");
  require(!csir::verify_csir(*unknown_graph.module).ok(),
          "CSIR should reject unknown graph references");

  std::cout << "accelerator CSIR tests passed\n";
  return 0;
}
