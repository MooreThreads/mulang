#include "mulang_frontend/visitor.hpp"

#include <iostream>

using namespace mulang_frontend;

struct Visitor {
  template <Tag K>
  Tag visit(NodeView<K> view, int &count) {
    ++count;
    if (view.node.tag != K) {
      throw std::logic_error("wrong typed view");
    }
    return K;
  }
};

int main() {
  Arena arena;
  Visitor visitor;
  int count = 0;
  try {
#define MULANG_AST_NODE(name)                                \
  {                                                          \
    const auto id = arena.add(Tag::name, "");                \
    if (visit_ast(arena, id, visitor, count) != Tag::name) { \
      return 1;                                              \
    }                                                        \
    Tag roundtrip;                                           \
    if (!tag_from_name(tag_name(Tag::name), roundtrip) ||    \
        roundtrip != Tag::name) {                            \
      return 1;                                              \
    }                                                        \
  }
#include "mulang_frontend/ast_nodes.def"
#undef MULANG_AST_NODE
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  std::cout << "Visitor dispatch: " << count << " tags\n";
}
