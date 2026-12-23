#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "csir/ast_to_csir.hpp"
#include "csir/csir.hpp"
#include "mulang_frontend/cache.hpp"
#include "mulang_frontend/device_ast.hpp"

namespace {

void usage() {
  std::cerr << "usage: accel-dslc [--root DIR]... FILE.ms [-o FILE.csir|-]\n"
               "       accel-dslc --checked-ast FILE [-o FILE.csir|-]\n";
}

bool write_output(const std::string &path, const std::string &text) {
  if (path.empty() || path == "-") {
    std::cout << text;
    return static_cast<bool>(std::cout);
  }
  std::ofstream output(path);
  if (!output)
    return false;
  output << text;
  return static_cast<bool>(output);
}

} // namespace

int main(int argc, char **argv) {
  std::vector<std::string> roots;
  std::string input;
  std::string output;
  bool device_ast = false;

  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == "--checked-ast") {
      device_ast = true;
      continue;
    }
    if (argument == "--help" || argument == "-h") {
      usage();
      return 0;
    }
    if (argument == "--root") {
      if (i + 1 >= argc) {
        usage();
        return 2;
      }
      roots.emplace_back(argv[++i]);
      continue;
    }
    if (argument == "-o") {
      if (i + 1 >= argc || !output.empty()) {
        usage();
        return 2;
      }
      output = argv[++i];
      continue;
    }
    if (!input.empty()) {
      usage();
      return 2;
    }
    input = argument;
  }

  if (input.empty()) {
    usage();
    return 2;
  }

  const std::string source_root = MULANG_SOURCE_ROOT;
  if (roots.empty()) {
    roots.push_back(source_root);
    roots.push_back(source_root + "/stdlib");
  }

  mulang::accel::ir::IRContext context;
  mulang::accel::csir::ASTBuildResult built;
  try {
    if (device_ast) {
      std::ifstream file(input, std::ios::binary);
      if (!file) {
        std::cerr << "accel-dslc: cannot read " << input << '\n';
        return 2;
      }
      std::ostringstream bytes;
      bytes << file.rdbuf();
      const auto checked =
          mulang_frontend::read_checked_device_ast(bytes.str());
      built = mulang::accel::csir::build_csir_from_checked_ast(checked, context,
                                                               input);
    } else {
      // Both entry points consume the same checked device AST. Source input
      // reuses the host frontend; mlc passes its existing checked context.
      mulang_frontend::CacheOptions options;
      options.enabled = false;
      const auto checked =
          mulang_frontend::check_cached("file", input, roots, options);
      if (!checked.ok()) {
        std::cerr << mulang_frontend::check_to_json(checked) << '\n';
        return 1;
      }
      built = mulang::accel::csir::build_csir_from_checked_ast(checked, context,
                                                               input);
    }
  } catch (const std::exception &error) {
    std::cerr << "accel-dslc: " << error.what() << '\n';
    return 1;
  }
  if (!built.ok()) {
    for (const auto &error : built.errors) {
      std::cerr << input << ':' << error.span.line << ':' << error.span.column
                << ": " << error.message << '\n';
    }
    return 1;
  }

  const auto verification = mulang::accel::csir::verify_csir(*built.module);
  if (!verification.ok()) {
    std::cerr << verification.summary() << '\n';
    return 1;
  }

  if (!write_output(output, mulang::accel::csir::print_csir(*built.module))) {
    std::cerr << "accel-dslc: cannot write CSIR output";
    if (!output.empty())
      std::cerr << ' ' << output;
    std::cerr << '\n';
    return 2;
  }
  return 0;
}
