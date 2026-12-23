#include "mulang_frontend/device_ast.hpp"

#include <charconv>
#include <map>
#include <stdexcept>
#include <utility>

#include "snapshot.hpp"

namespace mulang_frontend {
namespace {

constexpr auto kVersion = "mulang-checked-device-ast-v2";

NodeId copy_node(const Arena &source, NodeId id, Arena &destination,
                 std::map<NodeId, NodeId> &copied) {
  const auto previous = copied.find(id);
  if (previous != copied.end())
    return previous->second;
  const auto &node = source[id];
  std::vector<NodeId> children;
  for (const auto child : node.children)
    children.push_back(copy_node(source, child, destination, copied));
  const auto result =
      destination.add(node.tag, node.text, std::move(children), node.span);
  copied.emplace(id, result);
  return result;
}

} // namespace

std::string write_checked_device_ast(const CheckResult &checked) {
  if (!checked.ok())
    throw std::runtime_error("Cannot export a failed device AST check result");
  Arena arena;
  std::map<NodeId, NodeId> copied;
  // Keep the whole checked tree. In addition to SDeviceDef declarations, the
  // accelerator frontend needs composition declarations and their call sites
  // to distinguish an unused composition from a reachable fused kernel.
  const auto root = copy_node(checked.tree.arena, checked.tree.root, arena,
                              copied);
  snapshot::Writer output;
  output.text(kVersion);
  snapshot::write_arena(output, arena);
  output.integer(root);
  output.count(checked.types.size());
  for (const auto &type : checked.types.items()) {
    output.text(type_tag_name(type.tag));
    output.text(type.text);
    output.integers(type.children);
    output.integer(type.binder);
    output.integer(type.parameter_index);
    output.integer(type.declaration);
  }
  return std::move(output.bytes);
}

CheckedDeviceAST read_checked_device_ast(std::string_view bytes) {
  snapshot::Reader input(bytes);
  if (input.text() != kVersion)
    throw std::runtime_error(
        "Unsupported device AST format; rebuild mlc and accelerator tools");
  CheckedDeviceAST result;
  result.tree.arena = snapshot::read_arena(input);
  result.tree.root = input.integer();
  const auto &arena = result.tree.arena;
  if (result.tree.root < 0 ||
      static_cast<std::size_t>(result.tree.root) >= arena.size() ||
      arena[result.tree.root].tag != Tag::List)
    input.fail();
  // The writer stores children before parents. This rules out cycles and
  // invalid references before any recursive builder visits the input.
  for (std::size_t i = 0; i < arena.size(); ++i)
    for (const auto child : arena[static_cast<NodeId>(i)].children)
      if (child < 0 || static_cast<std::size_t>(child) >= i)
        input.fail();
  const auto count = input.count();
  if (count < 7)
    input.fail();
  result.types.items().clear();
  for (int i = 0; i < count; ++i) {
    Type type;
    if (!type_tag_from_name(input.text(), type.tag))
      input.fail();
    type.text = input.text();
    type.children = input.integers();
    type.binder = input.integer();
    type.parameter_index = input.integer();
    type.declaration = input.integer();
    for (const auto child : type.children)
      if (child < 0 || child >= count)
        input.fail();
    if (i < 7 && static_cast<int>(type.tag) != i)
      input.fail();
    result.types.items().push_back(std::move(type));
  }
  for (const auto &node : arena.nodes()) {
    if (node.tag != Tag::TResolvedType)
      continue;
    TypeId type = kNoType;
    const auto parsed = std::from_chars(
        node.text.data(), node.text.data() + node.text.size(), type);
    if (parsed.ec != std::errc{} ||
        parsed.ptr != node.text.data() + node.text.size() || type < 0 ||
        type >= count)
      input.fail();
  }
  input.end();
  return result;
}

} // namespace mulang_frontend
