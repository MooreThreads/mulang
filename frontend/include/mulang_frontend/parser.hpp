// Recursive-descent parser matching new_parser/parser.ms plus the syntax
// designs already fixed in doc/mulang_spec.md and doc/design/pattern_match.md:
// zero-argument function types/lambdas, tuple val destructuring, recursive
// patterns and match expressions.
#pragma once

#include <string>
#include <string_view>
#include <map>
#include <utility>

#include "mulang_frontend/ast.hpp"

namespace mulang_frontend {

struct ParseError {
  std::string message;
  int line = 1;
  int column = 1;

  Diagnostic diagnostic{DiagnosticCode::Parse};

  bool ok() const noexcept { return message.empty(); }
};

struct ParseResult {
  Arena arena;
  NodeId root = 0;
  ParseError error;
  // Linker provenance for top-level declarations: resolver module name and
  // original source spelling, independent of aliases and mangled link names.
  std::map<NodeId, std::pair<std::string, std::string>> declaration_origins;
  std::map<NodeId, std::string> declaration_keys;
  std::map<NodeId, std::string> statement_modules;
};

ParseResult parse(std::string_view source, std::string_view source_name = {});

// {"error":"...","line":N,"column":N} on failure, otherwise the AST nested
// array form used by new_parser/parser.ms to_json.
std::string to_json(const ParseResult& result);

}  // namespace mulang_frontend
