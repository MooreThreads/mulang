#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "codegen/gpu/musa/launch_bridge.hpp"
#include "codegen/gpu/musa/musa_printer.hpp"
#include "gpu/target/musa/mir/mir.hpp"

namespace {

namespace musa = mulang::accel::codegen::gpu::musa;
namespace mir = mulang::accel::gpu::target::musa::mir;

struct Options {
  std::string input = "-";
  std::string output = "-";
  std::string kernel;
  std::string metadata;
  bool bridge = false;
  bool help = false;
};

void usage() {
  std::cout
      << "usage: accel-llc [OPTIONS] [FILE.mir|-]\n"
         "  --emit kernel|kernel-and-bridge  MUSA output (default: kernel)\n"
         "  --kernel NAME                   select a kernel or source "
         "function\n"
         "  --metadata FILE                 write selected kernel launch "
         "metadata\n"
         "  -o FILE|-                       output file (default: stdout)\n"
         "  -h, --help                      show this help\n"
         "\n"
         "Input defaults to stdin. Single-kernel bridges export "
         "mulang_device_launch;\n"
         "combined output exports mulang_device_launch_<kernel> for each "
         "kernel.\n";
}

bool parse_options(int argc, char **argv, Options &options,
                   std::string &error) {
  bool has_input = false;
  bool positional = false;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (!positional && argument == "--") {
      positional = true;
      continue;
    }
    if (!positional && (argument == "--help" || argument == "-h")) {
      options.help = true;
      continue;
    }
    if (!positional &&
        (argument == "-o" || argument == "--emit" || argument == "--kernel" ||
         argument == "--metadata" || argument.rfind("--emit=", 0) == 0 ||
         argument.rfind("--kernel=", 0) == 0 ||
         argument.rfind("--metadata=", 0) == 0)) {
      const auto equals = argument.find('=');
      const auto name = argument.substr(0, equals);
      std::string value;
      if (equals != std::string::npos) {
        value = argument.substr(equals + 1);
      } else if (i + 1 < argc) {
        value = argv[++i];
      }
      if (value.empty()) {
        error = "missing value for " + name;
        return false;
      }
      if (name == "-o") {
        options.output = value;
      } else if (name == "--kernel") {
        options.kernel = value;
      } else if (name == "--metadata") {
        options.metadata = value;
      } else if (value == "kernel" || value == "kernel-and-bridge") {
        options.bridge = value == "kernel-and-bridge";
      } else {
        error = "unknown output kind: " + value;
        return false;
      }
      continue;
    }
    if (!positional && argument != "-" && !argument.empty() &&
        argument.front() == '-') {
      error = "unknown option: " + argument;
      return false;
    }
    if (has_input) {
      error = "expected only one MIR input";
      return false;
    }
    options.input = argument;
    has_input = true;
  }
  return true;
}

bool read_input(const std::string &path, std::string &source) {
  std::ostringstream buffer;
  if (path == "-") {
    buffer << std::cin.rdbuf();
    if (std::cin.bad())
      return false;
  } else {
    std::ifstream input(path);
    if (!input)
      return false;
    buffer << input.rdbuf();
    if (input.bad())
      return false;
  }
  source = buffer.str();
  return true;
}

bool write_output(const std::string &path, const std::string &source) {
  if (path == "-") {
    std::cout << source;
    std::cout.flush();
    return static_cast<bool>(std::cout);
  }
  std::ofstream output(path);
  if (!output)
    return false;
  output << source;
  output.close();
  return static_cast<bool>(output);
}

} // namespace

int main(int argc, char **argv) {
  Options options;
  std::string error;
  if (!parse_options(argc, argv, options, error)) {
    std::cerr << "accel-llc: " << error << '\n';
    return 2;
  }
  if (options.help) {
    usage();
    return 0;
  }

  std::string source;
  if (!read_input(options.input, source)) {
    std::cerr << "accel-llc: cannot read " << options.input << '\n';
    return 2;
  }
  mulang::accel::ir::IRContext context;
  const auto parsed = mir::parse_mir(source, context, options.input);
  if (!parsed.ok()) {
    for (const auto &failure : parsed.errors)
      std::cerr << failure.location.file << ':' << failure.location.line << ':'
                << failure.location.column << ": " << failure.message << '\n';
    return 1;
  }

  // The backend verifies MIR, constructs MUSA nodes and records launch ABI
  // metadata. Text is emitted only after the complete output module is built.
  const auto generated = musa::emit_musa_module(*parsed.module);
  if (!generated.ok()) {
    std::cerr << generated.summary() << '\n';
    return 1;
  }
  std::vector<std::size_t> selected;
  for (std::size_t i = 0; i < generated.launches.size(); ++i) {
    const auto &launch = generated.launches[i];
    if (options.kernel.empty() || options.kernel == launch.kernel_name ||
        options.kernel == launch.source_name)
      selected.push_back(i);
  }
  if (selected.empty() || (!options.kernel.empty() && selected.size() != 1)) {
    std::cerr << "accel-llc: " << (selected.empty() ? "unknown" : "ambiguous")
              << " kernel: " << options.kernel << '\n';
    return 1;
  }

  if (!options.metadata.empty() && selected.size() != 1) {
    std::cerr << "accel-llc: --metadata requires exactly one selected kernel\n";
    return 2;
  }
  if (!options.metadata.empty() &&
      (options.metadata == "-" || options.metadata == options.output)) {
    std::cerr << "accel-llc: metadata must use a separate output file\n";
    return 2;
  }

  musa::Module output;
  for (const auto index : selected)
    output.kernels.push_back(generated.module->kernels[index]);
  if (options.bridge) {
    for (const auto index : selected) {
      const auto &launch = generated.launches[index];
      const std::string symbol =
          selected.size() == 1 ? "mulang_device_launch"
                               : "mulang_device_launch_" + launch.kernel_name;
      if (!musa::add_launch_bridge(output, launch, symbol, error)) {
        std::cerr << "accel-llc: " << error << '\n';
        return 1;
      }
    }
  }
  if (!options.metadata.empty()) {
    if (!musa::write_launch_metadata(generated.launches[selected.front()],
                                     options.metadata, error)) {
      std::cerr << "accel-llc: " << error << '\n';
      return 2;
    }
  }
  if (!write_output(options.output, musa::print_musa(output))) {
    std::cerr << "accel-llc: cannot write " << options.output << '\n';
    return 2;
  }
  return 0;
}
