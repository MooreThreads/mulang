#include <cstdlib>
#include <iostream>
#include <string>

#include "codegen/gpu/musa/launch_bridge.hpp"
#include "codegen/gpu/musa/musa_printer.hpp"
#include "gpu/target/musa/mir/mir.hpp"

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "musa-codegen-test: " << message << '\n';
    std::exit(1);
  }
}

const std::string kMir = R"(module {
  mir.kernel @vadd_kernel {
    %x = mir.input : buffer<global, ?xf32>
    %y = mir.input : buffer<global, ?xf32>
    %out = mir.input : buffer<global, ?xf32>
    %N = mir.input : index
    %tile = mir.block_index x : index
    %lane = mir.thread_index x : index
    %block = mir.constant 256 : index
    %i = mir.index.mul_add %tile, %block, %lane : index
    %valid = mir.index.less_than %i, %N : bool
    mir.if %valid {
      %a = mir.global_load_f32 %x, %i : f32
      %b = mir.global_load_f32 %y, %i : f32
      %c = mir.float_add_f32 %a, %b : f32
      mir.global_store_f32 %c, %out, %i
    }
    mir.output %out
    mir.return
  }
}
)";

} // namespace

int main() {
  mulang::accel::ir::IRContext context;
  auto parsed = mulang::accel::gpu::target::musa::mir::parse_mir(kMir, context,
                                                                 "vadd.mir");
  require(parsed.ok(), "MIR should parse");

  const auto generated =
      mulang::accel::codegen::gpu::musa::emit_musa_module(*parsed.module);
  require(generated.ok(), generated.summary().c_str());
  const std::string printed =
      mulang::accel::codegen::gpu::musa::print_musa(*generated.module);
  require(printed.find("__global__ void vadd_kernel") != std::string::npos,
          "codegen should emit the MUSA kernel");
  require(printed.find("blockIdx.x") != std::string::npos,
          "codegen should emit block indexing");
  require(printed.find("threadIdx.x") != std::string::npos,
          "codegen should emit thread indexing");
  require(printed.find("int main") == std::string::npos,
          "kernel codegen must not emit a host main");

  namespace musa = mulang::accel::codegen::gpu::musa;
  std::string error;
  require(musa::add_launch_bridge(*generated.module, generated.launches[0],
                                  "mulang_device_launch", error),
          error.c_str());
  require(generated.module->bridges.size() == 1 &&
              generated.module->bridges[0].arguments.size() == 3 &&
              generated.module->bridges[0].arguments.back().output &&
              generated.module->bridges[0].block_size == 256,
          "bridge must be stored as a MUSA node with the kernel ABI");
  const auto complete = musa::print_musa(*generated.module);
  require(complete.find("extern \"C\" int mulang_device_launch(") !=
              std::string::npos,
          "the MUSA printer must visit bridge nodes");
  require(!musa::add_launch_bridge(*generated.module, generated.launches[0],
                                   "mulang_device_launch", error),
          "duplicate bridge symbols must be rejected");
  require(!musa::add_launch_bridge(*generated.module, generated.launches[0],
                                   "vadd_kernel", error),
          "bridge symbols must not conflict with kernel symbols");
  auto mismatched = generated.launches[0];
  mismatched.buffers[0].output = true;
  require(!musa::add_launch_bridge(*generated.module, mismatched,
                                   "bad_signature", error),
          "mismatched transfer directions must be rejected");
  mismatched = generated.launches[0];
  mismatched.block_size = "0";
  require(!musa::add_launch_bridge(*generated.module, mismatched, "bad_block",
                                   error),
          "invalid launch block sizes must be rejected");
  require(generated.module->bridges.size() == 1,
          "failed bridge construction must leave the module unchanged");

  std::cout << "MIR to MUSA codegen tests passed\n";
  return 0;
}
