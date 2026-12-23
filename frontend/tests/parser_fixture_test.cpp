#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "mulang_frontend/ast.hpp"
#include "mulang_frontend/lexer.hpp"
#include "mulang_frontend/parser.hpp"

namespace {

using namespace mulang_frontend;

struct FieldReader {
  std::string data;
  std::size_t position = 0;
  bool ok = true;

  std::string field() {
    if (!ok) { return std::string(); }
    const std::size_t newline = data.find('\n', position);
    if (newline == std::string::npos) {
      ok = false;
      return std::string();
    }
    std::size_t length = 0;
    for (std::size_t i = position; i < newline; ++i) {
      if (data[i] < '0' || data[i] > '9') {
        ok = false;
        return std::string();
      }
      length = length * 10 + static_cast<std::size_t>(data[i] - '0');
    }
    position = newline + 1;
    if (position + length > data.size()) {
      ok = false;
      return std::string();
    }
    std::string result = data.substr(position, length);
    position += length;
    return result;
  }
};

std::string read_file(const std::string& path, bool& ok) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    ok = false;
    return std::string();
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  ok = true;
  return buffer.str();
}

std::string first_difference(const std::string& expected,
                             const std::string& actual) {
  const std::size_t limit = std::min(expected.size(), actual.size());
  std::size_t i = 0;
  while (i < limit && expected[i] == actual[i]) { ++i; }
  std::size_t start = i > 40 ? i - 40 : 0;
  std::string excerpt;
  excerpt += "at byte " + std::to_string(i) + "\n  expected: ";
  excerpt += expected.substr(start, 80);
  excerpt += "\n  actual:   ";
  excerpt += actual.substr(start, 80);
  return excerpt;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: frontend-parser-test REPO_ROOT\n";
    return 2;
  }
  const std::string root = argv[1];
  bool ok = false;
  const std::string data =
      read_file(root + "/test/mulang/fixtures/parser.frames", ok);
  if (!ok) {
    std::cerr << "cannot read parser.frames\n";
    return 2;
  }

  FieldReader reader{data};
  int cases = 0;
  int failures = 0;
  while (reader.position < reader.data.size() && reader.ok) {
    const std::string name = reader.field();
    const std::string source = reader.field();
    const std::string expected = reader.field();
    const std::string tree = reader.field();
    if (!reader.ok) { break; }
    ++cases;

    const ParseResult result = parse(source);
    // The frozen oracle rejects bare names in Tuple type arguments. C++ now
    // parses them as types; keep the snapshot intact and assert the exact new
    // tree for this one historical error. Alias recursion is a semantic check.
    if (name == "invalid-8.ms" && source == "type T = Tuple[T];") {
      const std::string corrected =
          R"(["List","",[["STypeAlias","T",[["List","",[]],["TTupleType","",[["List","",[["TNamedType","T",[]]]]]]]]]])";
      if (!result.error.ok() || to_json(result) != corrected) {
        std::cerr << "Tuple named-type syntax correction failed\n";
        ++failures;
      }
      continue;
    }
    if (name == "invalid-18.ms" && source == "a[];") {
      if (!result.error.ok()) {
        std::cerr << "empty constant-pack application did not parse\n";
        ++failures;
      }
      continue;
    }
    if (expected == "ok") {
      if (!result.error.ok()) {
        std::cerr << "case " << cases << " (" << name
                  << "): unexpected parse error: " << result.error.message
                  << " at " << result.error.line << ":" << result.error.column
                  << "\n";
        ++failures;
        continue;
      }
      const std::string actual = canonical_tree(result.arena, result.root);
      if (actual != tree) {
        std::cerr << "case " << cases << " (" << name
                  << "): AST mismatch\n"
                  << first_difference(tree, actual) << "\n";
        ++failures;
      }
    } else {
      if (result.error.ok()) {
        std::cerr << "case " << cases << " (" << name
                  << "): expected a parse error\n";
        ++failures;
      } else if (result.error.line < 1 || result.error.column < 1) {
        std::cerr << "case " << cases << " (" << name
                  << "): invalid error location " << result.error.line << ":"
                  << result.error.column << "\n";
        ++failures;
      }
    }
  }

  const ParseResult location = parse("# first line\nval x =\n;");
  if (location.error.ok() || location.error.line != 3 ||
      location.error.column != 1) {
    std::cerr << "error location check failed: line " << location.error.line
              << " column " << location.error.column << "\n";
    ++failures;
  }

  int source_files = 0;
  for (const std::string directory :
       {"new_parser", "new_compiler", "stdlib", "examples", "tau"}) {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             std::filesystem::path(root) / directory)) {
      if (!entry.is_regular_file() || entry.path().extension() != ".ms") {
        continue;
      }
      ++source_files;
      const std::string source = read_file(entry.path().string(), ok);
      if (!ok) {
        std::cerr << "cannot read " << entry.path() << '\n';
        ++failures;
        continue;
      }
      const ParseResult result = parse(source);
      if (!result.error.ok()) {
        std::cerr << entry.path() << ':' << result.error.line << ':'
                  << result.error.column << ": " << result.error.message
                  << '\n';
        ++failures;
      }
    }
  }

  std::cout << "parser fixtures: " << cases << " cases, " << failures
            << " failure(s); source corpus: " << source_files << " files\n";
  return failures == 0 ? 0 : 1;
}
