#include <cstdlib>
#include <iostream>
#include <string>

#include "csir/csir.hpp"
#include "passes/opfusion/opfusion.hpp"

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "opfusion-test: " << message << '\n';
    std::exit(1);
  }
}

const char *kInput = R"(module {
  cir.graph @sinf {
    %x = cir.input : tensor<?xf32>
    %s = cir.sinf %x : tensor<?xf32>
    cir.output %s
  }

  cir.graph @relu {
    %x = cir.input : tensor<?xf32>
    %zero = cir.constant 0.0 : tensor<?xf32>
    %positive = cir.cmp gt, %x, %zero : bool
    %out = cir.if %positive : tensor<?xf32> {
      cir.yield %x
    } else {
      cir.yield %zero
    }
    cir.output %out
  }

  sir.schedule @sinf_musa for @sinf {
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

  sir.schedule @relu_musa for @relu {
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

  sir.fusion @sin_relu producer @sinf consumer @relu used true {
    sir.target musa
    sir.kind elementwise
    sir.intermediate register
    sir.used true
  }
}
)";

} // namespace

int main() {
  using namespace mulang::accel;

  ir::IRContext context;
  auto parsed = csir::parse_csir(kInput, context, "opfusion.csir");
  require(parsed.ok(), "fusion CSIR should parse");
  require(csir::verify_csir(*parsed.module).ok(),
          "fusion CSIR should verify before the pass");

  passes::OpFusionPass pass;
  const auto result = pass.run(*parsed.module);
  require(result.ok(), result.summary());
  require(csir::verify_csir(*parsed.module).ok(),
          "fused CSIR should verify after the pass");

  const std::string printed = csir::print_csir(*parsed.module);
  require(printed.find("cir.graph @sin_relu") != std::string::npos,
          "OpFusion should create the result graph");
  require(printed.find("%s = cir.sinf %x") != std::string::npos,
          "OpFusion should preserve the producer computation");
  require(printed.find("cir.cmp gt, %s, %zero") != std::string::npos &&
              printed.find("cir.yield %s\n    } else {\n      cir.yield %zero") !=
                  std::string::npos,
          "OpFusion should use the producer result in the comparison and clone both branches");
  const auto roundtrip = csir::parse_csir(printed, context, "fused.csir");
  require(roundtrip.ok() && csir::verify_csir(*roundtrip.module).ok(),
          "the printed fused conditional should round-trip");
  require(printed.find("sir.schedule @sin_relu_musa for @sin_relu") !=
              std::string::npos,
          "OpFusion should create a schedule for the fused graph");
  require(printed.find("sir.status applied") != std::string::npos,
          "OpFusion should record that the SIR fusion was applied");

  std::string exp_input = kInput;
  exp_input.replace(exp_input.find("cir.sinf"), std::string("cir.sinf").size(),
                    "cir.expf");
  auto exp = csir::parse_csir(exp_input, context, "exp-opfusion.csir");
  require(exp.ok() && csir::verify_csir(*exp.module).ok(),
          "exponential producer should verify");
  const auto exp_result = pass.run(*exp.module);
  require(exp_result.ok(), exp_result.summary());
  const auto exp_printed = csir::print_csir(*exp.module);
  const auto fused = exp_printed.find("cir.graph @sin_relu");
  require(fused != std::string::npos &&
              exp_printed.find("cir.expf", fused) != std::string::npos &&
              csir::verify_csir(*exp.module).ok(),
          "OpFusion must clone newly registered math intrinsics");

  std::string unused_input = kInput;
  const std::string used_marker =
      "sir.fusion @sin_relu producer @sinf consumer @relu used true";
  const auto marker = unused_input.find(used_marker);
  require(marker != std::string::npos, "test input must contain used fusion");
  unused_input.replace(
      marker, used_marker.size(),
      "sir.fusion @sin_relu producer @sinf consumer @relu used false");
  ir::IRContext unused_context;
  auto unused =
      csir::parse_csir(unused_input, unused_context, "unused-opfusion.csir");
  require(unused.ok() && csir::verify_csir(*unused.module).ok(),
          "unused fusion CSIR should verify");
  const auto unused_result = pass.run(*unused.module);
  require(unused_result.ok(), unused_result.summary());
  const std::string unused_printed = csir::print_csir(*unused.module);
  require(unused_printed.find("cir.graph @sin_relu") == std::string::npos,
          "unused fusion must not materialize a fused graph");

  std::cout << "accelerator OpFusion tests passed\n";
  return 0;
}
