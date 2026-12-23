// Module loader and name-rewriting pass, ported from new_parser/linker.ms.
#pragma once

#include <string>
#include <vector>

#include "mulang_frontend/interfaces.hpp"
#include "mulang_frontend/parser.hpp"

namespace mulang_frontend {

struct SourceInput {
  std::string name;
  std::string path;
  std::vector<std::string> roots;
  std::string source;
};

struct LinkResult {
  ParseResult tree;
  bool module_error = false;
  std::vector<ModuleInterface> modules;
  std::vector<SourceInput> inputs;

  bool ok() const { return tree.error.ok(); }
};

// mode is "file" (input is a path) or "module" (input is a dotted module name).
LinkResult link(const std::string& mode, const std::string& input,
                const std::vector<std::string>& roots);
LinkResult link_with_modules(
    const std::string& mode, const std::string& input,
    const std::vector<std::string>& roots,
    const std::vector<ModuleInterface>& externals);

std::string link_to_json(const LinkResult& result);

}  // namespace mulang_frontend
