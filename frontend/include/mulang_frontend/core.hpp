#pragma once

#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

#include "mulang_frontend/checker.hpp"

namespace mulang_frontend::core {

using Id = std::int32_t;
enum class Op : std::uint16_t {
#define MULANG_CORE_OP(name) name,
#include "mulang_frontend/core_ops.def"
#undef MULANG_CORE_OP
};
const char* op_name(Op op) noexcept;

struct Error : std::runtime_error {
  SourceSpan span;
  explicit Error(std::string message, SourceSpan source = {})
      : std::runtime_error(std::move(message)), span(source) {}
};

// Ordered, structured Core. No parser Node or type annotation is executable.
struct Node {
  Op tag = Op::Invalid;
  std::string text;
  std::vector<Id> children;
  SourceSpan span;
  TypeId type = kNoType;
  TypeId declared_type = kNoType;
  int binding = -1;
  DeclId declaration = kNoDecl;
  bool template_only = false;
  int intrinsic = -1;
  // Public global values currently have symbol identities, not DeclIds.
  std::string external_symbol;
};
using Arena = std::vector<Node>;

enum class FunctionKind { Ordinary, ErasedGeneric, Template, Method, External, Device, Lambda };
struct Function {
  Id node = -1;
  Id body = -1;
  std::vector<Id> params;
  TypeId signature = kNoType;
  FunctionKind kind = FunctionKind::Ordinary;
};

// Symbolic definitions are retained separately from executable Core. Type
// recipes and dependent operations are checked after concrete substitution.
struct Template {
  DeclId owner = kNoDecl;
  Arena nodes;
  Id root = -1;
};

struct Module {
  Arena nodes;
  Id root = -1;
  std::vector<Function> functions;
  std::vector<Template> templates;
  std::map<Id, CheckedCall> calls;
  std::vector<CheckedMember> members;
  std::vector<CheckedUnionDispatch> union_dispatches;
  std::map<Id, CheckedIteration> iterations;
  std::map<Id, TypeId> expected_types;
  std::vector<CheckedConversion> conversions;
  std::map<Id, std::string> statement_modules;
  std::string source_digest;
  // Transitional provenance for public declarations, private library snapshots
  // and the existing device callback. Host code emission does not visit its AST
  // or read its expression/operation tables. Types retain one identity space.
  CheckResult context;
};

// Throws Error with a source span. Does not invoke the checker or infer types.
Module lower(CheckResult checked);
void verify(const Module& module);
std::string print(const Module& module);

template <Op Kind> struct View {
  static constexpr Op kind = Kind;
  Id id;
  const Node& node;
};
template <class Visitor, class... Args>
decltype(auto) visit(const Arena& arena, Id id, Visitor& visitor, Args&&... args) {
  const Node& node = arena.at(static_cast<std::size_t>(id));
  switch (node.tag) {
#define MULANG_CORE_OP(name) \
    case Op::name: return visitor.visit(View<Op::name>{id, node}, std::forward<Args>(args)...);
#include "mulang_frontend/core_ops.def"
#undef MULANG_CORE_OP
  }
  throw Error("Invalid Core operation", node.span);
}

}  // namespace mulang_frontend::core
