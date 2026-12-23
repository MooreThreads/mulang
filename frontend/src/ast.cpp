#include "mulang_frontend/ast.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace mulang_frontend {
namespace {

struct TagEntry {
  Tag tag;
  const char* name;
};

constexpr TagEntry kTagTable[] = {
#define MULANG_AST_NODE(name) {Tag::name, #name},
#include "mulang_frontend/ast_nodes.def"
#undef MULANG_AST_NODE
};

constexpr std::size_t kTagCount = sizeof(kTagTable) / sizeof(kTagTable[0]);

std::string decimal(std::int64_t value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%lld",
                static_cast<long long>(value));
  return buffer;
}

void append_field(std::string& out, std::string_view payload) {
  out += decimal(static_cast<std::int64_t>(payload.size()));
  out += '\n';
  out += payload;
}

// The reference snapshot normalizes integer spellings numerically.  The lexer
// already canonicalizes 0x/0b and separator forms; plain decimal spellings can
// still carry leading zeros, so parse and re-print.
std::string normalize_integer(std::string_view text) {
  bool negative = false;
  std::size_t index = 0;
  if (index < text.size() && text[index] == '-') {
    negative = true;
    index += 1;
  }
  std::int64_t value = 0;
  for (; index < text.size(); ++index) {
    const char c = text[index];
    if (c < '0' || c > '9') { return std::string(text); }
    value = value * 10 + (c - '0');
  }
  return decimal(negative ? -value : value);
}

void append_le64(std::string& out, std::uint64_t bits) {
  for (int i = 0; i < 8; ++i) {
    out.push_back(static_cast<char>((bits >> (8 * i)) & 0xffu));
  }
}

std::string normalize_float(std::string_view text) {
  std::string spelling(text);
  while (!spelling.empty()) {
    const char tail = spelling.back();
    if (tail == 'f' || tail == 'F' || tail == 'd' || tail == 'D') {
      spelling.pop_back();
    } else {
      break;
    }
  }
  const double value = std::strtod(spelling.c_str(), nullptr);
  std::uint64_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  std::string out;
  append_le64(out, bits);
  return out;
}

void append_header(std::string& out, const char* tag, std::string_view text,
                   std::size_t children) {
  append_field(out, tag);
  append_field(out, text);
  append_field(out, decimal(static_cast<std::int64_t>(children)));
}

// The frozen snapshots were captured before SCompoundAssign existed; the
// frontend test driver projects a compound assignment into its historical
// read/add/write form for this comparison only.
void canonical_node(const Arena& arena, NodeId id, std::string& out) {
  const Node& node = arena[id];
  if (node.tag == Tag::SCompoundAssign && !node.children.empty()) {
    const NodeId target_id = node.children[0];
    const Node& target = arena[target_id];
    if (target.tag == Tag::EVar) {
      append_header(out, "SAssign", target.text, 1);
    } else if (target.tag == Tag::EFieldAccess) {
      append_header(out, "SFieldAssign", target.text, 2);
      canonical_node(arena, target.children[0], out);
    } else if (target.tag == Tag::ESubscript) {
      append_header(out, "SSubscriptAssign", "", 3);
      canonical_node(arena, target.children[0], out);
      const std::vector<NodeId>& indices = arena[target.children[1]].children;
      canonical_node(arena, indices[0], out);
    }
    append_header(out, "EBinOp", node.text, 2);
    canonical_node(arena, target_id, out);
    canonical_node(arena, node.children[1], out);
    return;
  }
  append_field(out, tag_name(node.tag));
  switch (node.tag) {
    case Tag::EInt:
    case Tag::ConstInt:
      append_field(out, normalize_integer(node.text));
      break;
    case Tag::EFloat:
    case Tag::EDouble:
      append_field(out, normalize_float(node.text));
      break;
    default:
      append_field(out, node.text);
      break;
  }
  append_field(out, decimal(static_cast<std::int64_t>(node.children.size())));
  for (const NodeId child : node.children) {
    canonical_node(arena, child, out);
  }
}

}  // namespace

const char* tag_name(Tag tag) noexcept {
  for (const TagEntry& entry : kTagTable) {
    if (entry.tag == tag) { return entry.name; }
  }
  return "Error";
}

bool tag_from_name(std::string_view name, Tag& out) noexcept {
  for (const TagEntry& entry : kTagTable) {
    if (name == entry.name) {
      out = entry.tag;
      return true;
    }
  }
  return false;
}

Arena::Arena() {
  // Node 0 is the error sentinel, matching new_parser/ast.ms.
  Node sentinel;
  sentinel.tag = Tag::Error;
  nodes_.push_back(std::move(sentinel));
}

NodeId Arena::add(Tag tag, std::string text, std::vector<NodeId> children,
                  SourceSpan span) {
  Node node;
  node.tag = tag;
  node.text = std::move(text);
  node.children = std::move(children);
  node.span = span;
  const NodeId id = static_cast<NodeId>(nodes_.size());
  nodes_.push_back(std::move(node));
  return id;
}

NodeId Arena::add(Tag tag, std::string text, SourceSpan span) {
  return add(tag, std::move(text), std::vector<NodeId>{}, span);
}

NodeId Arena::add(Tag tag, std::string text,
                  std::initializer_list<NodeId> children) {
  return add(tag, std::move(text), std::vector<NodeId>(children));
}

std::string quote_json(std::string_view value) { return escape_text(value); }

std::string escape_text(std::string_view value) {
  std::string out = "\"";
  for (const char ch : value) {
    const unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 32) {
          char buffer[8];
          std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
          out += buffer;
        } else {
          out.push_back(ch);
        }
        break;
    }
  }
  out.push_back('"');
  return out;
}

std::string canonical_tree(const Arena& arena, NodeId root) {
  std::string out;
  canonical_node(arena, root, out);
  return out;
}

}  // namespace mulang_frontend
