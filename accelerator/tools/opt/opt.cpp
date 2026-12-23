#include <algorithm>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "csir/csir.hpp"
#include "gpu/gir/gir.hpp"
#include "gpu/target/musa/mir/mir.hpp"
#include "pass/pass.hpp"
#include "passes/plan_storage/plan_storage.hpp"
#include "passes/select_launch_config/select_launch_config.hpp"
#include "passes/map_execution/map_execution.hpp"
#include "passes/opfusion/opfusion.hpp"
#include "passes/conversion/csir_to_gir/csir_to_gir.hpp"
#include "passes/conversion/gir_to_mir/gir_to_mir.hpp"

namespace {

enum class Dialect { CSIR, GIR, MIR };

const char *dialect_name(Dialect dialect) {
  switch (dialect) {
  case Dialect::CSIR:
    return "csir";
  case Dialect::GIR:
    return "gir";
  case Dialect::MIR:
    return "mir";
  }
  return "unknown";
}

bool parse_dialect(const std::string &text, Dialect &dialect) {
  if (text == "csir") {
    dialect = Dialect::CSIR;
    return true;
  }
  if (text == "gir") {
    dialect = Dialect::GIR;
    return true;
  }
  if (text == "mir") {
    dialect = Dialect::MIR;
    return true;
  }
  return false;
}

void usage() {
  std::cerr
      << "usage: accel-opt [OPTIONS] FILE|-\n"
         "  --input-kind csir|gir|mir   input dialect (auto-detected if omitted)\n"
         "  --passes PASS[,PASS...]     conversion pipeline\n"
         "  --emit csir|gir|mir         output dialect\n"
         "  -o FILE|-                   output file (default: stdout)\n"
         "  --list-passes               list registered passes\n"
         "\n"
         "registered passes:\n"
         "  OpFusion\n"
         "  convert-csir-to-gir\n"
         "  convert-gir-to-mir\n";
}

bool read_input(const std::string &path, std::string &source) {
  if (path == "-") {
    std::ostringstream buffer;
    buffer << std::cin.rdbuf();
    source = buffer.str();
    return true;
  }
  std::ifstream input(path);
  if (!input)
    return false;
  std::ostringstream buffer;
  buffer << input.rdbuf();
  source = buffer.str();
  return true;
}

Dialect detect_dialect(const std::string &source) {
  if (source.find("cir.graph") != std::string::npos ||
      source.find("sir.schedule") != std::string::npos)
    return Dialect::CSIR;
  if (source.find("gir.kernel") != std::string::npos)
    return Dialect::GIR;
  return Dialect::MIR;
}

std::string parse_errors(const std::vector<mulang::accel::ir::ParseError> &errors) {
  std::ostringstream output;
  for (const auto &error : errors) {
    output << error.location.file << ':' << error.location.line << ':'
           << error.location.column << ": " << error.message << '\n';
  }
  return output.str();
}

bool verify(Dialect dialect, const mulang::accel::ir::Module &module,
            std::string &error) {
  mulang::accel::ir::VerificationResult result;
  switch (dialect) {
  case Dialect::CSIR:
    result = mulang::accel::csir::verify_csir(module);
    break;
  case Dialect::GIR:
    result = mulang::accel::gir::verify_gir(module);
    break;
  case Dialect::MIR:
    result = mulang::accel::gpu::target::musa::mir::verify_mir(module);
    break;
  }
  if (!result.ok()) {
    error = result.summary();
    return false;
  }
  return true;
}

std::unique_ptr<mulang::accel::ir::Module>
parse_module(Dialect dialect, const std::string &source,
             mulang::accel::ir::IRContext &context, const std::string &file,
             std::string &error) {
  if (dialect == Dialect::CSIR) {
    auto parsed = mulang::accel::csir::parse_csir(source, context, file);
    if (!parsed.ok()) {
      error = parse_errors(parsed.errors);
      return nullptr;
    }
    return std::move(parsed.module);
  }
  if (dialect == Dialect::GIR) {
    auto parsed = mulang::accel::gir::parse_gir(source, context, file);
    if (!parsed.ok()) {
      error = parse_errors(parsed.errors);
      return nullptr;
    }
    return std::move(parsed.module);
  }
  auto parsed =
      mulang::accel::gpu::target::musa::mir::parse_mir(source, context, file);
  if (!parsed.ok()) {
    error = parse_errors(parsed.errors);
    return nullptr;
  }
  return std::move(parsed.module);
}

std::string print_module(Dialect dialect,
                         const mulang::accel::ir::Module &module) {
  switch (dialect) {
  case Dialect::CSIR:
    return mulang::accel::csir::print_csir(module);
  case Dialect::GIR:
    return mulang::accel::gir::print_gir(module);
  case Dialect::MIR:
    return mulang::accel::gpu::target::musa::mir::print_mir(module);
  }
  return {};
}

std::vector<std::string> split_passes(const std::string &pipeline) {
  std::vector<std::string> result;
  std::size_t begin = 0;
  while (begin <= pipeline.size()) {
    const std::size_t end = pipeline.find(',', begin);
    const std::size_t length =
        end == std::string::npos ? pipeline.size() - begin : end - begin;
    if (length != 0)
      result.push_back(pipeline.substr(begin, length));
    if (end == std::string::npos)
      break;
    begin = end + 1;
  }
  return result;
}

} // namespace

int main(int argc, char **argv) {
  std::string input;
  std::string output;
  std::string pipeline;
  std::string input_kind_text;
  std::string emit_kind_text;
  bool list = false;

  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    auto next = [&](const char *option) -> std::string {
      if (i + 1 >= argc) {
        std::cerr << "accel-opt: missing value for " << option << '\n';
        std::exit(2);
      }
      return argv[++i];
    };
    if (argument == "--input-kind")
      input_kind_text = next("--input-kind");
    else if (argument.rfind("--input-kind=", 0) == 0)
      input_kind_text = argument.substr(13);
    else if (argument == "--passes")
      pipeline = next("--passes");
    else if (argument.rfind("--passes=", 0) == 0)
      pipeline = argument.substr(9);
    else if (argument == "--emit")
      emit_kind_text = next("--emit");
    else if (argument.rfind("--emit=", 0) == 0)
      emit_kind_text = argument.substr(7);
    else if (argument == "-o")
      output = next("-o");
    else if (argument == "--list-passes")
      list = true;
    else if (argument == "--help" || argument == "-h") {
      usage();
      return 0;
    } else if (input.empty())
      input = argument;
    else {
      usage();
      return 2;
    }
  }

  if (list) {
    std::cout << "OpFusion\nSelectLaunchConfig\nMapExecution\nPlanStorage\nconvert-csir-to-gir\nconvert-gir-to-mir\n";
    return 0;
  }
  if (input.empty()) {
    usage();
    return 2;
  }

  std::string source;
  if (!read_input(input, source)) {
    std::cerr << "accel-opt: cannot read " << input << '\n';
    return 2;
  }

  Dialect current;
  if (input_kind_text.empty())
    current = detect_dialect(source);
  else if (!parse_dialect(input_kind_text, current)) {
    std::cerr << "accel-opt: unknown input dialect: " << input_kind_text
              << '\n';
    return 2;
  }

  mulang::accel::ir::IRContext context;
  std::string error;
  auto module = parse_module(current, source, context, input, error);
  if (!module) {
    std::cerr << error;
    return 1;
  }
  if (!verify(current, *module, error)) {
    std::cerr << error << '\n';
    return 1;
  }

  mulang::accel::pass::ConversionPassRegistry registry;
  mulang::accel::pass::ModulePassRegistry module_registry;
  module_registry.register_pass(
      "OpFusion", [] {
        return std::make_unique<mulang::accel::passes::OpFusionPass>();
      });
  module_registry.register_pass(
      "SelectLaunchConfig", [] {
        return std::make_unique<mulang::accel::passes::SelectLaunchConfigPass>();
      });
  module_registry.register_pass(
      "map-execution", [] {
        return std::make_unique<mulang::accel::passes::MapExecutionPass>();
      });
  module_registry.register_pass(
      "MapExecution", [] {
        return std::make_unique<mulang::accel::passes::MapExecutionPass>();
      });
  module_registry.register_pass(
      "plan-storage", [] {
        return std::make_unique<mulang::accel::passes::PlanStoragePass>();
      });
  module_registry.register_pass(
      "PlanStorage", [] {
        return std::make_unique<mulang::accel::passes::PlanStoragePass>();
      });
  registry.register_pass(
      "convert-csir-to-gir",
      [] { return std::make_unique<
               mulang::accel::passes::conversion::CSIRToGIRPass>(); });
  registry.register_pass(
      "lower-csir-to-gir",
      [] { return std::make_unique<
               mulang::accel::passes::conversion::CSIRToGIRPass>(); });
  registry.register_pass(
      "convert-gir-to-mir",
      [] { return std::make_unique<
               mulang::accel::passes::conversion::GIRToMIRPass>(); });

  for (const std::string &pass_name : split_passes(pipeline)) {
    if (pass_name == "OpFusion" || pass_name == "SelectLaunchConfig" ||
        pass_name == "MapExecution" || pass_name == "map-execution" ||
        pass_name == "PlanStorage" || pass_name == "plan-storage") {
      if (current != Dialect::CSIR) {
        std::cerr << "accel-opt: pass '" << pass_name
                  << "' expects csir input, got " << dialect_name(current)
                  << '\n';
        return 1;
      }
      auto pass = module_registry.create(pass_name);
      if (!pass) {
        std::cerr << "accel-opt: unknown pass: " << pass_name << '\n';
        return 2;
      }
      const auto result = pass->run(*module);
      if (!result.ok()) {
        std::cerr << "accel-opt: pass '" << pass_name
                  << "' failed:\n" << result.summary() << '\n';
        return 1;
      }
      continue;
    }
    Dialect expected_input = current;
    Dialect next_output = current;
    if (pass_name == "convert-csir-to-gir" ||
        pass_name == "lower-csir-to-gir") {
      expected_input = Dialect::CSIR;
      next_output = Dialect::GIR;
    } else if (pass_name == "convert-gir-to-mir") {
      expected_input = Dialect::GIR;
      next_output = Dialect::MIR;
    }
    if (current != expected_input) {
      std::cerr << "accel-opt: pass '" << pass_name << "' expects "
                << dialect_name(expected_input) << " input, got "
                << dialect_name(current) << '\n';
      return 1;
    }
    auto pass = registry.create(pass_name);
    if (!pass) {
      std::cerr << "accel-opt: unknown pass: " << pass_name << '\n';
      return 2;
    }
    auto next = std::make_unique<mulang::accel::ir::Module>(context);
    const auto result = pass->run(*module, *next);
    if (!result.ok()) {
      std::cerr << "accel-opt: pass '" << pass_name
                << "' failed:\n" << result.summary() << '\n';
      return 1;
    }
    module = std::move(next);
    current = next_output;
  }

  if (!emit_kind_text.empty()) {
    Dialect requested;
    if (!parse_dialect(emit_kind_text, requested) || requested != current) {
      std::cerr << "accel-opt: --emit must match the final dialect ("
                << dialect_name(current) << ")\n";
      return 2;
    }
  }
  if (!verify(current, *module, error)) {
    std::cerr << error << '\n';
    return 1;
  }

  const std::string printed = print_module(current, *module);
  if (output.empty() || output == "-") {
    std::cout << printed;
    return std::cout ? 0 : 2;
  }
  std::ofstream file(output);
  if (!file) {
    std::cerr << "accel-opt: cannot write " << output << '\n';
    return 2;
  }
  file << printed;
  return file ? 0 : 2;
}
