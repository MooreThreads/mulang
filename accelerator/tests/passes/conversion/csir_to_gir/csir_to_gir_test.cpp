#include <cstdlib>
#include <iostream>
#include <string>

#include "csir/csir.hpp"
#include "gpu/gir/gir.hpp"
#include "pass/pass.hpp"
#include "passes/conversion/csir_to_gir/csir_to_gir.hpp"

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "conversion-test: " << message << '\n';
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

} // namespace

int main() {
  using namespace mulang::accel;

  ir::IRContext context;
  auto parsed = csir::parse_csir(kCsir, context, "vadd.csir");
  require(parsed.ok(), "CSIR should parse");
  require(csir::verify_csir(*parsed.module).ok(), "CSIR should verify");

  ir::Module gir_module(context);
  pass::ConversionPassManager manager;
  manager.add(std::make_unique<passes::conversion::CSIRToGIRPass>());
  const auto result = manager.run(*parsed.module, gir_module);
  require(result.ok(), result.summary().c_str());
  require(gir::verify_gir(gir_module).ok(), "lowered GIR should verify");

  const std::string printed = gir::print_gir(gir_module);
  require(printed.find("gir.kernel @vadd_kernel") != std::string::npos,
          "conversion should create a GIR kernel");
  require(printed.find("gir.block_id") != std::string::npos,
          "conversion should create block indexing");
  require(printed.find("gir.thread_id") != std::string::npos,
          "conversion should create thread indexing");
  require(printed.find("gir.load") != std::string::npos,
          "conversion should create loads");
  require(printed.find("gir.store") != std::string::npos,
          "conversion should create a store");

  const std::string multiple = R"(module {
  cir.graph @sine {
    %x = cir.input : tensor<?xf32>
    %out = cir.sinf %x : tensor<?xf32>
    cir.output %out
  }
  cir.graph @add {
    %x = cir.input : tensor<?xf32>
    %y = cir.input : tensor<?xf32>
    %out = cir.add %x, %y : tensor<?xf32>
    cir.output %out
  }
  sir.schedule @add_schedule for @add {
    sir.target musa
    sir.block x 64
  }
  sir.schedule @sine_schedule for @sine {
    sir.target musa
    sir.block x 128
  }
}
)";
  auto multi = csir::parse_csir(multiple, context);
  require(multi.ok(), "multiple CSIR graphs should parse");
  ir::Module multi_gir(context);
  const auto converted = manager.run(*multi.module, multi_gir);
  require(converted.ok(), converted.summary().c_str());
  require(multi_gir.entry_block().operation_count() == 2,
          "every CIR graph must produce a kernel");
  const char *sizes[] = {"128", "64"};
  std::size_t kernel_index = 0;
  for (const auto &kernel : multi_gir.entry_block().operations()) {
    bool matched = false;
    for (const auto &op : kernel->region(0).block(0).operations())
      if (op->name() == "gir.constant")
        matched = op->generic_arguments()[0] == sizes[kernel_index];
    require(matched, "schedules must match graph symbols, not their order");
    ++kernel_index;
  }

  const auto schedule_start = kCsir.find("  sir.schedule");
  auto missing =
      csir::parse_csir(kCsir.substr(0, schedule_start) + "}\n", context);
  require(missing.ok(), "missing-schedule fixture should parse");
  ir::Module missing_output(context);
  const auto missing_result = manager.run(*missing.module, missing_output);
  require(!missing_result.ok() &&
              missing_result.summary().find("missing SIR schedule") !=
                  std::string::npos,
          "a graph without its schedule must be rejected");

  std::string duplicate = multiple;
  duplicate.replace(duplicate.find("for @add"), std::string("for @add").size(),
                    "for @sine");
  auto repeated = csir::parse_csir(duplicate, context);
  require(repeated.ok(), "duplicate-schedule fixture should parse");
  ir::Module repeated_output(context);
  const auto repeated_result = manager.run(*repeated.module, repeated_output);
  require(!repeated_result.ok() &&
              repeated_result.summary().find("multiple SIR schedules") !=
                  std::string::npos,
          "ambiguous schedules must be rejected");

  std::cout << "CSIR to GIR conversion tests passed\n";
  return 0;
}
