// Source AST arena shared by the C++ lexer, parser and typechecker.
//
// The node layout intentionally mirrors new_parser/ast.ms: tag, text and
// indices into the same arena.  Keeping the shape identical lets the C++
// frontend compare canonical trees against the fixed regression frames while
// still carrying byte-accurate source positions for diagnostics.
#pragma once

#include "mulang_frontend/diagnostic.hpp"
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace mulang_frontend {

using NodeId = std::int32_t;

// Tag order is not part of any wire format; tag_name() is.
enum class Tag : std::uint16_t {
#define MULANG_AST_NODE(name) name,
#include "mulang_frontend/ast_nodes.def"
#undef MULANG_AST_NODE
};

const char* tag_name(Tag tag) noexcept;
bool tag_from_name(std::string_view name, Tag& out) noexcept;

struct SourceSpan {
  int line = 1;
  int column = 1;
  int offset = 0;
  int end_line = 1;
  int end_column = 1;
  int end_offset = 0;
  std::string source;
  std::vector<DiagnosticFrame> origins;
};

struct Node {
  Tag tag = Tag::Error;
  std::string text;
  std::vector<NodeId> children;
  SourceSpan span;
};

class Arena {
 public:
  Arena();

  NodeId add(Tag tag, std::string text, std::vector<NodeId> children,
             SourceSpan span = {});
  NodeId add(Tag tag, std::string text, SourceSpan span = {});
  NodeId add(Tag tag, std::string text, std::initializer_list<NodeId> children);

  Node& operator[](NodeId id) { return nodes_[static_cast<std::size_t>(id)]; }
  const Node& operator[](NodeId id) const {
    return nodes_[static_cast<std::size_t>(id)];
  }
  std::size_t size() const noexcept { return nodes_.size(); }
  std::deque<Node>& nodes() noexcept { return nodes_; }
  const std::deque<Node>& nodes() const noexcept { return nodes_; }

 private:
  std::deque<Node> nodes_;
};

// JSON helpers shared by the parser and the CLI.
std::string quote_json(std::string_view value);
std::string escape_text(std::string_view value);

// Canonical preorder dump used by test/mulang/fixtures/parser.frames:
// repeated DECIMAL_BYTE_LENGTH "\n" PAYLOAD fields for (tag, text, child count)
// followed by the children recursively.  Integer literals are normalized to
// decimal and float literals to little-endian IEEE binary64, matching the
// frozen comparison rules.
std::string canonical_tree(const Arena& arena, NodeId root);

}  // namespace mulang_frontend
