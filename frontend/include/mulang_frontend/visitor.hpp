// Typed, non-owning AST views and static Visitor dispatch. Visitors decide
// which children to visit, in which scope and in which evaluation order.
#pragma once

#include <stdexcept>
#include <utility>

#include "mulang_frontend/ast.hpp"

namespace mulang_frontend {

template <Tag Kind>
struct NodeView {
  static constexpr Tag kind = Kind;
  NodeId id;
  const Node &node;
};

template <typename Visitor, typename... Args>
decltype(auto) visit_ast(const Arena &arena, NodeId id, Visitor &visitor,
                         Args &&...args) {
  const Node &node = arena[id];
  switch (node.tag) {
#define MULANG_AST_NODE(name)                           \
  case Tag::name:                                       \
    return visitor.visit(NodeView<Tag::name>{id, node}, \
                         std::forward<Args>(args)...);
#include "mulang_frontend/ast_nodes.def"
#undef MULANG_AST_NODE
  }
  throw std::logic_error("Invalid AST tag");
}

}  // namespace mulang_frontend
