// Type checker for the C++ frontend, ported from new_parser/typechecker.ms.
#pragma once

#include <memory>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "mulang_frontend/library.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_frontend/types.hpp"

namespace mulang_vm { struct TypeMetadata; }

namespace mulang_frontend {

struct Binding {
  std::string name;
  TypeId type = kNoType;
  bool mutable_binding = false;
  bool initialized = false;
  bool named_function = false;
  // Stable identity for shadowing and flow facts.  -1 means "assign one on
  // insertion"; copied bindings keep their id.
  int id = -1;
};

class Bindings {
 public:
  int find(const std::string& name) const;
  int find_id(int id) const;
  void put(Binding binding);
  const Binding& operator[](int index) const { return items_[index]; }
  Binding& operator[](int index) { return items_[index]; }
  int count() const { return static_cast<int>(items_.size()); }
  const std::vector<Binding>& items() const { return items_; }
  std::vector<Binding>& items() { return items_; }

 private:
  std::vector<Binding> items_;
};

// Declarations already checked by an earlier invocation.  The opaque data
// carries nominal declarations, methods, trait implementations and generic
// registrations; `types` is the arena those TypeIds refer to.
struct CheckedDeclaration {
  DeclId id = kNoDecl;
  DeclId owner = kNoDecl;
  NodeId node = 0;
  Tag kind = Tag::Error;
  std::string name;
  // Module + lexical owner + kind + name/parameter ordinal, length encoded.
  // Empty for source without linker provenance and synthesized declarations.
  std::string key;
  TypeId type = kNoType;
  bool mutable_field = false;
  TypeId target = kNoType;
  TypeId trait = kNoType;
  TypeId bound = kNoType;
  bool mutable_parameter = false;
};

struct CheckerBase {
  TypeArena types;
  Bindings globals;
  std::shared_ptr<void> data;
  std::vector<CheckedDeclaration> declarations;
  std::map<BinderId, DeclId> binder_declarations;
};

// A checked member is already instantiated for this receiver. Codegen uses
// its signature and dispatch name, never re-resolves annotations or overloads.
struct CheckedMember {
  NodeId site = -1;
  TypeId owner = kNoType;
  std::string name;
  TypeId type = kNoType;
  NodeId declaration = -1;
  int field_index = -1;
  std::string dispatch;
  int parameter_count = -1;
  int union_dispatch = -1;
};
struct CheckedUnionCase {
  CheckedMember method;
  bool builtin = false;
};
struct CheckedUnionDispatch {
  NodeId site = -1;
  TypeId owner = kNoType;
  std::string name;
  TypeId signature = kNoType;
  int parameter_count = -1;
  std::vector<bool> self_parameters;
  bool self_result = false;
  bool equality = false;
  bool identity_only = false;
  bool shared_dispatch = false;
  std::vector<CheckedUnionCase> cases;
};

enum class CallKind { Function, Constructor, NumericCast };
struct CheckedCall {
  CallKind kind = CallKind::Function;
  NodeId target = -1;
  TypeId callee = kNoType;
  TypeId result = kNoType;
  std::vector<TypeId> arguments;
  std::vector<int> argument_order;
};

struct CheckedIteration {
  TypeId iterator = kNoType;
  TypeId element = kNoType;
};

enum class ConversionKind { Identity, TraitView };
struct CheckedConversion {
  TypeId from = kNoType;
  TypeId to = kNoType;
  ConversionKind kind = ConversionKind::Identity;
};

struct CheckResult {
  ParseResult tree;
  ParseResult link_tree;
  TypeArena types;
  Bindings globals;
  std::vector<TypeId> expression_types;
  std::map<NodeId, TypeId> declaration_types;
  std::vector<CheckedMember> members;
  std::vector<CheckedUnionDispatch> union_dispatches;
  std::map<NodeId, CheckedCall> calls;
  std::map<NodeId, CheckedIteration> iterations;
  // Expected types and accepted conversion edges are checker evidence. These
  // subtype conversions keep the VM representation; numeric casts are calls.
  std::map<NodeId, TypeId> expected_types;
  std::vector<CheckedConversion> conversions;
  // Parallel to the AST arena: binding id for a variable reference, and
  // declaration node for a constructor/field/method target.  -1 means "not a
  // resolved reference".  These are the typed artifact the C++ golden exposes
  // to diagnostics/tooling; VM lowering is a separate bridge.
  std::vector<int> expression_bindings;
  std::vector<int> expression_declarations;
  // Explicit identities survive AST relocation. The node targets above stay
  // available while lowering still consumes AST nodes.
  std::vector<CheckedDeclaration> declarations;
  std::map<BinderId, DeclId> binder_declarations;
  std::vector<DeclId> node_declarations;
  std::vector<DeclId> expression_declaration_ids;
  // Generic instantiations encountered while checking, outermost first.
  std::vector<std::string> instantiation_chain;
  std::string error;
  int error_line = 0;
  int error_column = 0;
  bool unsupported = false;
  Diagnostic diagnostic;
  // Recovery collects independent top-level diagnostics while `error` and
  // `diagnostic` keep the first failure for the existing single-error API.
  std::vector<Diagnostic> diagnostics;
  CheckerBase base;
  // Imported checkpoint node i > 0 is stored at i + imported_node_offset.
  int imported_node_offset = 0;

  bool ok() const { return error.empty(); }
};

CheckResult check(ParseResult tree);

// Check a new source tree against declarations from `base`.  New declarations
// remain available in the returned CheckResult.base for a later incremental
// check.
CheckResult check_with_base(ParseResult tree, const CheckerBase& base);

// Build a reusable base from an MLLIB artifact (types, globals and descriptor
// metadata for records/variants/traits/methods).
CheckerBase base_from_library(const Library& library);

// Restore declaration and implementation contracts without a checker checkpoint.
CheckerBase base_from_public_metadata(const mulang_vm::TypeMetadata& metadata,
                                      const std::vector<std::string>& strings);
// Attach portable symbolic Core bodies to declaration contracts (also used when
// a private checkpoint is present, so Core is the authoritative template body).
void import_core_templates(CheckerBase& base, std::string_view bytes,
                           const mulang_vm::TypeMetadata& metadata);

// Private, versioned compiler metadata embedded in precompiled MLBC files.
// Reading restores checked declarations and generic templates without parsing
// or checking dependency sources; malformed checkpoints throw runtime_error.
std::string write_checker_base(const CheckerBase& base);
CheckerBase read_checker_base(std::string_view bytes);

// mulang-check-v1 report (AST + globals), or a kind:type/unsupported error.
std::string check_to_json(const CheckResult& result);

}  // namespace mulang_frontend
