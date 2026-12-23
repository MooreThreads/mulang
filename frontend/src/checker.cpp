#include "mulang_frontend/checker.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "intrinsics.hpp"
#include "mulang_frontend/coherence.hpp"
#include "mulang_frontend/core_templates.hpp"
#include "mulang_frontend/library.hpp"
#include "mulang_frontend/pattern_types.hpp"
#include "mulang_frontend/type_exit.hpp"
#include "mulang_frontend/visitor.hpp"
#include "mulang_vm/type_metadata.hpp"
#include "snapshot.hpp"

namespace mulang_frontend {
namespace {
std::string trait_dispatch(const std::string &trait, const std::string &name) {
  return "@trait:" + trait + "::" + name;
}
std::string resolved_member_key(const std::string &owner,
                                const std::string &name) {
  if (name.compare(0, 7, "@trait:") == 0) {
    const auto split = name.rfind("::");
    return name.substr(7, split - 7) + "\n" + owner + "\n" +
           name.substr(split + 2);
  }
  return owner + "\n" + name;
}

constexpr TypeId kUnknown = 0;
constexpr TypeId kInt = 1;
constexpr TypeId kFloat = 2;
constexpr TypeId kDouble = 3;
constexpr TypeId kBool = 4;
constexpr TypeId kString = 5;
constexpr TypeId kUnit = 6;

int next_binding_id() {
  static int next = 1;
  return next++;
}

bool ends_with(const std::string& value, const std::string& suffix) {
  return value.size() >= suffix.size() &&
         value.compare(value.size() - suffix.size(), suffix.size(), suffix) ==
             0;
}

bool starts_with(const std::string& value, const std::string& prefix) {
  return value.compare(0, prefix.size(), prefix) == 0;
}

std::string decimal(std::int64_t value) {
  return std::to_string(static_cast<long long>(value));
}

struct Table {
  std::vector<std::string> keys;
  std::vector<int> values;

  int count() const { return static_cast<int>(keys.size()); }

  int get(const std::string& name) const {
    for (std::size_t i = 0; i < keys.size(); ++i) {
      if (keys[i] == name) { return values[i]; }
    }
    return -1;
  }

  void put(const std::string& name, int value) {
    for (std::size_t i = 0; i < keys.size(); ++i) {
      if (keys[i] == name) {
        values[i] = value;
        return;
      }
    }
    keys.push_back(name);
    values.push_back(value);
  }

  Table copy() const { return *this; }
};

std::string parameter_key(const Type& type) {
  if (type.binder == kNoBinder) return type.text;  // Frozen MLLIB descriptors.
  return "@parameter:" + decimal(type.binder) + ":" + decimal(type.parameter_index);
}

struct Function {
  std::string name;
  std::vector<TypeId> params;
  TypeId declared = kNoType;
  TypeId result = kNoType;
  bool has_return = false;
  bool checking = false;
};

struct Scope {
  Bindings vars;
  Table funcs;
  Table aliases;
  Table alias_defs;
  // Assumptions for rigid parameters in this lexical scope. These are
  // rebuilt from parameter declarations when a generic body is checked.
  Table bounds;
  int function_id = -1;
  int loop_depth = 0;
  int depth = 0;
  // Statement flow for the current lexical block.  A terminal statement
  // stops initialization facts from reaching later statements, while the
  // individual exit bits let enclosing branches and loops consume the right
  // exits without treating break/continue as function returns.
  bool reachable = true;
  bool returned = false;
  bool broke = false;
  bool continued = false;
};

// Coverage rows use declaration order for fields. An empty constructor is a
// wildcard, including omitted fields and local pattern bindings.
struct CoveragePattern {
  std::string constructor;
  std::vector<CoveragePattern> fields;
};

struct PatternConstructor {
  std::string key;
  std::vector<TypeId> types;
  std::vector<NodeId> fields;
};

Scope root_scope() { return Scope(); }

Scope child_scope(const Scope& env, int function_id, int loop_depth) {
  Scope child;
  child.vars = env.vars;
  child.funcs = env.funcs.copy();
  child.aliases = env.aliases.copy();
  child.alias_defs = env.alias_defs.copy();
  child.bounds = env.bounds.copy();
  child.function_id = function_id;
  child.loop_depth = loop_depth;
  child.depth = env.depth + 1;
  child.reachable = env.reachable;
  child.returned = env.returned;
  child.broke = env.broke;
  child.continued = env.continued;
  return child;
}

struct CheckerBaseData {
  ParseResult tree;
  std::vector<Function> functions;
  Table funcs;
  Table alias_defs;
  Table records;
  Table variants;
  Table traits;
  Table generic_funcs;
  Table method_ids;
  Arena constructors;
  Arena methods;
  Arena trait_impls;
  std::vector<Scope> template_scopes;
  Table parameter_types;
};

struct Deferred {
  int definition = -1;
  int origin = -1;
  TypeId signature = 0;
  std::vector<NodeId> params;
  Scope scope;
  Table substitutions;
  Arena states;
  Arena constraints;
  TypeId owner = 0;
  bool done = false;
};

namespace {
int tensor_scalar(const std::string &spelling) {
  const auto name = spelling.compare(0, 13, "@std.tensor::") == 0
                        ? "__mod_std__tensor__" + spelling.substr(13)
                        : spelling;
  if (name == "__mod_std__tensor__F32") { return 2; }
  if (name == "__mod_std__tensor__F64") { return 3; }
  if (name == "__mod_std__tensor__I64") { return 1; }
  if (name == "__mod_std__tensor__BOOL") { return 4; }
  return 0;
}

int tensor_intrinsic(const std::string &spelling) {
  const auto name = spelling.compare(0, 13, "@std.tensor::") == 0
                        ? "__mod_std__tensor__" + spelling.substr(13)
                        : spelling;
  if (name == "__mod_std__tensor__empty") { return 9; }
  if (name == "__mod_std__tensor__zeros") { return 0; }
  if (name == "__mod_std__tensor__ones") { return 1; }
  if (name == "__mod_std__tensor__full") { return 2; }
  if (name == "__mod_std__tensor__from_array") { return 3; }
  if (name == "__mod_std__tensor__reshape") { return 4; }
  if (name == "__mod_std__tensor__assert_shape") { return 5; }
  if (name == "__mod_std__tensor__rand") { return 6; }
  if (name == "__mod_std__tensor__randn") { return 7; }
  if (name == "__mod_std__tensor__xavier_uniform") { return 8; }
  return -1;
}
}  // namespace

class Checker {
 public:
  explicit Checker(ParseResult tree, const CheckerBase* base = nullptr)
      : tree_(std::move(tree)), link_tree_(tree_) {
    // A logical inherent impl belongs to one target/method pair. Normalize
    // after linking so the source/linker AST and cached module IR retain their
    // original grouping, while checker binders have unique owners.
    if (tree_.error.ok()) {
      std::vector<NodeId> statements;
      const auto original = tree_.arena[tree_.root].children;
      for (const auto id : original) {
        const Node n = tree_.arena[id];
        if (n.tag != Tag::SImplementDef || tree_.arena[n.children[1]].children.empty()) {
          statements.push_back(id); continue;
        }
        const auto found = tree_.declaration_keys.find(id);
        const std::string prefix = found == tree_.declaration_keys.end() ? "" : found->second;
        for (const auto method : tree_.arena[n.children[1]].children) {
          const std::string key = prefix.empty() ? "" : prefix + "/method:" + tree_.arena[method].text;
          const auto clone = [&](auto&& self, NodeId source) -> NodeId {
            const Node old = tree_.arena[source];
            std::vector<NodeId> children;
            for (const auto child : old.children) children.push_back(self(self, child));
            const auto copy = tree_.arena.add(old.tag, old.text, std::move(children), old.span);
            const auto reference = tree_.declaration_keys.find(source);
            if (!key.empty() && reference != tree_.declaration_keys.end())
              tree_.declaration_keys[copy] = key + reference->second.substr(prefix.size());
            return copy;
          };
          const auto parameters = clone(clone, n.children[0]);
          const auto methods = tree_.arena.add(Tag::List, "", {clone(clone, method)});
          const auto copy = tree_.arena.add(n.tag, n.text, {parameters, methods}, n.span);
          if (!key.empty()) tree_.declaration_keys[copy] = key;
          statements.push_back(copy);
        }
      }
      tree_.arena[tree_.root].children = std::move(statements);
    }
    expression_types_.assign(tree_.arena.size(), kNoType);
    expression_bindings_.assign(tree_.arena.size(), -1);
    expression_declarations_.assign(tree_.arena.size(), -1);
    template_scopes_.resize(tree_.arena.size());
    if (base != nullptr) { import_base(*base); }
  }

  CheckResult run();

  // Visitor overloads for expressions, statements, annotations and patterns.
  TypeId visit(NodeView<Tag::ETensorIntrinsic> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EInt> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EFloat> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EDouble> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EBool> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EString> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EUnit> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EVar> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::ECall> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EBinOp> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::ELambda> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EZeroLambda> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EConditional> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EUnaryOp> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::ETupleLiteral> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EArrayLiteral> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::ENewArray> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::ESubscript> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EFieldAccess> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  TypeId visit(NodeView<Tag::EMatch> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected);
  template <Tag K>
  TypeId visit(NodeView<K>, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] TypeId expected) {
    unavailable(std::string("expression ") + tag_name(K));
    return 0;
  }
  Scope visit(NodeView<Tag::SRecordDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SVariantDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SEnumDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SImplementDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::STraitDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::STraitImplementDef> view,
              [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SGenericDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SMatch> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::STypeAlias> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SDeviceDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SExternDef> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SStubVar> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SVar> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::STupleBinding> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SAssign> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SCompoundAssign> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SSubscriptAssign> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SFieldAssign> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SPrint> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SExpr> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SCall> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SReturn> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SIf> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SWhile> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SFor> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SBreak> view, [[maybe_unused]] Scope env);
  Scope visit(NodeView<Tag::SContinue> view, [[maybe_unused]] Scope env);
  template <Tag K>
  Scope visit(NodeView<K>, [[maybe_unused]] Scope env) {
    unavailable(std::string("statement ") + tag_name(K));
    return env;
  }
  TypeId visit(NodeView<Tag::TResolvedType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TIntType> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TFloatType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TDoubleType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TBoolType> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TStringType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TUnitType> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TArrayType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TTupleType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TUnionType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TFuncType> view, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TZeroFuncType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TNamedType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  TypeId visit(NodeView<Tag::TAppliedType> view,
               [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating);
  template <Tag K>
  TypeId visit(NodeView<K>, [[maybe_unused]] const Scope& env,
               [[maybe_unused]] const Table& expanding,
               [[maybe_unused]] bool validating) {
    unavailable(std::string("type annotation ") + tag_name(K));
    return 0;
  }
  void visit(NodeView<Tag::PWildcard> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::Name> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::PBind> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::PTypeBind> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::PInt> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::PString> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::PBool> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::PUnit> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::PTuple> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  void visit(NodeView<Tag::PConstructor> view, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level);
  template <Tag K>
  void visit(NodeView<K>, [[maybe_unused]] TypeId expected,
             [[maybe_unused]] const Scope& field_scope,
             [[maybe_unused]] Table& names,
             [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
             [[maybe_unused]] bool top_level) {
    fail("Unsupported pattern");
  }

 private:
  void import_base(const CheckerBase& base);
  CheckerBase make_base(const Bindings& globals, const Table& funcs,
                        const Table& alias_defs);
  // ----- arena / diagnostics -----
  const Node& at(NodeId id) const { return tree_.arena[id]; }
  Node& mut(NodeId id) { return tree_.arena[id]; }
  Tag tag_of(NodeId id) const { return tree_.arena[id].tag; }
  const std::vector<NodeId>& children_of(NodeId id) const {
    return tree_.arena[id].children;
  }
  NodeId add_node(Tag tag, std::string text, std::vector<NodeId> children) {
    const NodeId id = tree_.arena.add(tag, std::move(text), std::move(children));
    tree_.arena[id].span = copy_span_.source.empty() ? current_span_ : copy_span_;
    if (expression_types_.size() < tree_.arena.size()) {
      expression_types_.resize(tree_.arena.size(), kNoType);
      expression_bindings_.resize(tree_.arena.size(), -1);
      expression_declarations_.resize(tree_.arena.size(), -1);
      template_scopes_.resize(tree_.arena.size());
    }
    return id;
  }
  void fail(const std::string& message) {
    if (error_.empty()) {
      error_type();
      error_ = message;
      diagnostic_.code = DiagnosticCode::Type;
      diagnostic_.source = current_span_.source;
      diagnostic_.origins = current_span_.origins;
      diagnostic_.origins.insert(diagnostic_.origins.end(), diagnostic_stack_.begin(), diagnostic_stack_.end());
      if (has_span_) {
        error_line_ = current_span_.line;
        error_column_ = current_span_.column;
      }
    }
  }
  void record_current_error() {
    if (error_.empty()) return;
    if (!has_error_) {
      first_error_ = error_;
      first_diagnostic_ = diagnostic_;
      first_error_line_ = error_line_;
      first_error_column_ = error_column_;
      has_error_ = true;
    }
    Diagnostic current = diagnostic_;
    current.message = error_;
    current.line = error_line_;
    current.column = error_column_;
    diagnostics_.push_back(std::move(current));
    error_.clear();
    diagnostic_ = Diagnostic{};
    error_line_ = 0;
    error_column_ = 0;
  }
  void restore_first_error() {
    if (!error_.empty()) record_current_error();
    if (!has_error_) return;
    error_ = first_error_;
    diagnostic_ = first_diagnostic_;
    error_line_ = first_error_line_;
    error_column_ = first_error_column_;
  }
  std::string display_type(TypeId id, int depth = 0) const {
    if (id < 0 || static_cast<std::size_t>(id) >= types_.size()) return "<unknown>";
    if (depth > 32) return "...";
    const auto& t = type(id);
    std::string out = t.text.empty() ? type_tag_name(t.tag) : t.text;
    if (!t.children.empty()) {
      out += "[";
      for (std::size_t i = 0; i < t.children.size(); ++i) {
        if (i) out += ", ";
        out += display_type(t.children[i], depth + 1);
      }
      out += "]";
    }
    return out;
  }
  void mismatch(const std::string& message, TypeId expected, TypeId found) {
    if (!error_.empty()) return;
    fail(message);
    diagnostic_.code = DiagnosticCode::TypeMismatch;
    diagnostic_.expected = display_type(expected);
    diagnostic_.found = display_type(found);
  }
  TypeId error_type() {
    if (error_type_id_ < 0)
      error_type_id_ = types_.add(TypeTag::Error, "<error>", {});
    return error_type_id_;
  }
  void unavailable(const std::string& feature) {
    if (error_.empty()) {
      error_type();
      fail("Mulang typechecker does not yet support " + feature);
      diagnostic_.code = DiagnosticCode::Unsupported;
      unsupported_ = true;
    }
  }

  // ----- type helpers -----
  Type& type(TypeId id) { return types_[id]; }
  const Type& type(TypeId id) const { return types_[id]; }
  bool numeric(TypeId id) const {
    return id == kUnknown || id == kInt || id == kFloat || id == kDouble;
  }
  TypeId intern(TypeTag tag, std::vector<TypeId> children) {
    return types_.intern(tag, std::move(children));
  }
  TypeId function_type(std::vector<TypeId> params, TypeId result);
  TypeId remaining(TypeId typ, int consumed);
  TypeId nominal_type(TypeTag tag, const std::string& name);
  TypeId nominal_application(TypeTag tag, const std::string& name,
                             const std::vector<TypeId>& arguments);
  TypeId nominal(const std::string& name);
  TypeId constant(const std::string& spelling);
  bool integer_argument(TypeId value) const;
  TypeId constant_expression(NodeId index, const Scope &env, int depth = 0);
  TypeId fold_constant(const std::string &op,
                       const std::vector<TypeId> &values);
  bool constant_argument(TypeId typ) const;
  void append_argument(std::vector<TypeId>& values, TypeId argument) const;
  void require_concrete(TypeId typ);
  bool new_relation(TypeId typ);
  bool union_member(TypeId actual, TypeId expected);
  void union_values(std::vector<TypeId>& values, TypeId typ);
  // Strict, side-effect free type equality.  This is what merge, coverage,
  // nominal arguments and generic substitution constraints must use.
  bool equal_type(TypeId left, TypeId right);
  // Value assignment compatibility: union inclusion, enum case -> enum and a
  // top-level concrete value -> trait.  It deliberately does not recurse
  // through Array, nominal arguments or function parameters.
  bool assignable(TypeId actual, TypeId expected);
  bool assignable_impl(TypeId actual, TypeId expected);
  // Temporary compatibility alias for call sites that still mean
  // "assignment-compatible".  New code should call assignable/equal_type.
  bool same(TypeId left, TypeId right);
  bool equivalent(TypeId left, TypeId right);
  TypeId substitute_type(TypeId typ, const Table& substitutions);
  bool inference_concrete(TypeId typ);
  TypeId fresh_infer_var();
  bool occurs_in(TypeId variable, TypeId typ);
  void bind_infer_var(TypeId variable, TypeId typ);
  bool unify_components(TypeId actual, TypeId expected);

  // ----- declarations / scopes -----
  int add_function(const Function& fn) {
    const int id = static_cast<int>(functions_.size());
    functions_.push_back(fn);
    return id;
  }
  Scope scope(const Scope& env, int function_id, int loop_depth);
  int merge_function_record(const std::string& name, int left, int right);
  Table merge_functions(const Scope& left, const Scope& right);
  void merge_function_scopes(Scope& result, const Scope& left, const Scope& right);
  bool enum_name(const std::string& name) const;
  std::string enum_owner(const std::string& name);
  Scope method_scope(const Scope& env, TypeId owner);
  std::vector<NodeId> record_fields(const std::string& name) const;
  void record_field(TypeId owner, const std::string& name, TypeId value) {
    if (active_site_ < 0) return;
    const auto fields = record_fields(type(owner).text);
    for (std::size_t i = 0; i < fields.size(); ++i)
      if (at(fields[i]).text == name) {
        members_.push_back({active_site_, owner, name, value, fields[i], static_cast<int>(i), {}});
        return;
      }
  }
  Scope parameter_scope(const Scope& env, const std::vector<NodeId>& params,
                        const std::vector<TypeId>& arguments,
                        bool validate_bounds = true);
  Scope tensor_parameter_scope(const Scope& env,
                               const std::vector<NodeId>& params,
                               const std::vector<TypeId>& arguments);
  void check_parameter_bounds(const std::vector<NodeId>& params,
                              const Scope& env);
  std::vector<TypeId> scope_arguments(const Scope& env,
                                      const std::vector<NodeId>& params);
  bool needs_constants(const std::vector<NodeId>& params) const;
  void prepare_parameters(const std::vector<NodeId>& params);
  TypeId parameter_type(NodeId param);
  std::string parameter_key(NodeId param);
  std::string parameter_key(const Type& type) { return mulang_frontend::parameter_key(type); }
  Scope generic_scope(const Scope& env, const std::vector<NodeId>& params,
                      bool symbolic);
  int definition(const std::string& name);
  bool name_taken(const std::string& name, const Scope& env) const;
  void declare_top_level(const std::string& name, const Scope& env,
                         const char* kind);
  void preserve_nominal_layouts(const Scope& before, const Scope& after);
  TypeId owner_type(const std::string& name,
                    const std::vector<TypeId>& arguments);
  Scope record_scope(TypeId owner, const Scope& env);
  NodeId field(TypeId owner, const std::string& name);
  NodeId find_field(const std::vector<NodeId>& fields,
                    const std::string& name) const;
  void collect_substitutions(TypeId pattern, TypeId actual,
                             Table& substitutions);
  TypeId construct(const std::string& name, const std::vector<NodeId>& args,
                   const Scope& env, const std::vector<TypeId>& explicit_args);
  TypeId construct_nominal(TypeTag tag, const std::string& name,
                           const std::vector<NodeId>& fields,
                           const std::vector<NodeId>& params,
                           const std::vector<NodeId>& args, const Scope& env,
                           const std::vector<TypeId>& explicit_args);
  Table supplied_fields(const std::string& label,
                        const std::vector<NodeId>& fields,
                        const std::vector<NodeId>& args);
  int find_constructor(const std::string& name);
  std::vector<NodeId> constructor_fields(int id) const;
  TypeId variant_construct(int id, const std::vector<NodeId>& args,
                           const Scope& env,
                           const std::vector<TypeId>& explicit_args);
  TypeId constructor_value(int id, const Scope& env,
                           const std::vector<TypeId>& explicit_args);
  void variant_definition(NodeId index, const Scope& env);
  TypeId method_type(TypeId owner, const std::string& name, const Scope& env);
  TypeId union_method_type(TypeId owner, const std::string& name,
                           const Scope& env);
  TypeId method_type_impl(TypeId owner, const std::string& name, const Scope& env);
  TypeId trait_method_type(TypeId owner, const std::string &name,
                           const Scope &env, TypeId receiver = kNoType);
  TypeId protocol(TypeId owner, const std::string& name, const Scope& env);
  void record_definition(NodeId index, const Scope& env);
  void implementation(NodeId index, const Scope& env);
  void validate_methods(const Scope& env);
  bool contains_self(NodeId index) const;
  void trait_definition(NodeId index, const Scope& env);
  void trait_implementation(NodeId index, const Scope& env);

  // ----- annotations / generics -----
  TypeId annotation(NodeId index, const Scope& env);
  TypeId annotation_in(NodeId index, const Scope& env, const Table& expanding,
                       bool validating);
  TypeId alias_type(NodeId index, const std::vector<TypeId>& arguments,
                    const Scope& env, const Table& expanding, bool validating);
  TypeId type_argument(NodeId index, const Scope& env, const Table& expanding,
                       bool validating);
  std::vector<TypeId> type_arguments(NodeId index, const Scope& env,
                                      const Table& expanding, bool validating,
                                      bool tensor_dimensions = false);
  TypeId named_type(const std::string& name, const Scope& env,
                    const Table& expanding, bool validating);
  TypeId applied_type(const std::string& name,
                      const std::vector<TypeId>& arguments, const Scope& env,
                      const Table& expanding, bool validating);
  TypeId expression_type_argument(NodeId index, const Scope& env);
  std::vector<TypeId> expression_type_arguments(NodeId index,
                                                const Scope& env,
                                                bool tensor_dimensions = false);
  void generic_definition(NodeId index, const Scope& env);
  bool register_generic_signature(NodeId index, const Scope& env);
  TypeId check_generic_body(NodeId index, const Scope& generic,
                            const std::vector<TypeId>& types, TypeId declared);
  TypeId inferred_generic_result(NodeId index);
  int integer_text(const std::string& text);
  bool tensor_template(NodeId index) const;
  bool bounds_template(NodeId index) const;
  bool constant_template(NodeId index) const;
  TypeId enum_bound(NodeId index, const Scope &env);
  bool enum_accepts(TypeId bound, TypeId value, const Scope &env);
  TypeId generic_type(NodeId index, const std::vector<TypeId>& arguments,
                      const Scope& env);
  TypeId tensor_type(const std::vector<TypeId>& arguments, bool symbolic);
  bool tensor_domain(TypeId id) const;
  TypeId tensor_method(TypeId owner, const std::string& name);
  TypeId tensor_signature(const std::string& name,
                          const std::vector<TypeId>& supplied);
  TypeId defer_matmul(TypeId owner);
  TypeId tensor_add_type(TypeId left, TypeId right);
  NodeId syntax_node(Tag tag, std::string text,
                     std::vector<NodeId> children);
  NodeId tensor_copy(NodeId index, const Scope &scope,
                     std::set<std::string> locals = {});
  int enum_comparison(NodeId index, const Scope &scope,
                      const std::set<std::string> &locals);
  std::string tensor_instance(NodeId index,
                              const std::vector<TypeId>& arguments,
                              const Scope& env);

  // ----- inference -----
  TypeId inference_normal(TypeId typ);
  TypeId defer_state(int id, TypeId pattern);
  TypeId defer_session(Deferred item);
  TypeId defer_generic(NodeId index, NodeId definition, const Scope& env);
  void inference_context(TypeId typ, TypeId expected);
  std::string inference_label(const Deferred& item);
  void complete_inference(int id);
  bool deferred_argument(NodeId index, const Scope& env);
  TypeId apply_inference(TypeId typ, const std::vector<NodeId>& args,
                         const Scope& env, TypeId expected);
  void finish_inference(Scope& env);

  // ----- expressions -----
  TypeId checked(NodeId index, const Scope& env, TypeId expected,
                 const std::string& message);
  TypeId variable(const std::string& name, const Scope& env);
  TypeId fn_type(const Function& fn);
  TypeId call(NodeId index, const Scope& env, TypeId expected);
  TypeId resolved(NodeId index, TypeId typ);
  TypeId infer(NodeId index, const Scope& env, TypeId expected);
  TypeId lambda(NodeId index, const Scope& env, TypeId expected);
  TypeId zero_lambda(NodeId index, const Scope& env, TypeId expected);
  TypeId match_expression(NodeId index, const Scope& env, TypeId expected);
  TypeId numeric_pair(TypeId left, TypeId right);
  TypeId binary(NodeId index, const Scope& env);
  TypeId binary_types(const std::string& op, TypeId left, TypeId right,
                      const Scope& env);

  // ----- statements -----
  Scope restrict(const Scope& outer, const Scope& inner);
  Scope block(NodeId index, const Scope& env);
  Scope merge(const Scope& left, const Scope& right);
  void check_pattern(NodeId pattern, TypeId expected, const Scope& field_scope,
                     Table& names,
                     std::vector<std::pair<std::string, TypeId>>& out,
                     bool top_level);
  Scope match_cases(TypeId owner, const std::vector<NodeId>& cases,
                    const Scope& env);
  void validate_pattern_exhaustiveness(TypeId owner,
                                       const std::vector<NodeId>& cases,
                                       const Scope& env);
  std::vector<PatternConstructor> pattern_constructors(TypeId owner,
                                                      const Scope& env);
  CoveragePattern coverage_pattern(NodeId pattern, TypeId owner,
                                    const Scope& env);
  Scope define_named(NodeId index, const Scope& env, bool external,
                     const std::string& name);
  Scope define_device(NodeId index, const Scope& env);
  Scope stmt(NodeId index, Scope env);
  Scope program(NodeId index, Scope env);
  void preflight(NodeId index);
  void register_declarations(NodeId index, DeclId owner = kNoDecl,
                             std::string key = {}, std::string prefix = {},
                             int ordinal = 0);

  ParseResult tree_;
  ParseResult link_tree_;
  TypeArena types_;
  std::vector<TypeId> expression_types_;
  std::vector<CheckedMember> members_;
  std::vector<CheckedUnionDispatch> union_dispatches_;
  std::map<NodeId, CheckedCall> calls_;
  std::map<NodeId, std::vector<int>> argument_orders_;
  std::map<NodeId, CheckedIteration> iterations_;
  std::vector<CheckedConversion> conversions_;
  std::map<NodeId, TypeId> expected_types_;
  NodeId active_site_ = -1;
  struct Site {
    NodeId& slot; NodeId previous;
    Site(NodeId& slot, NodeId value) : slot(slot), previous(slot) { slot = value; }
    ~Site() { slot = previous; }
  };
  std::vector<int> expression_bindings_;
  std::vector<int> expression_declarations_;
  std::vector<CheckedDeclaration> declarations_;
  std::map<NodeId, DeclId> node_declarations_;
  std::map<BinderId, DeclId> binder_declarations_;
  Table nominal_declarations_;
  DeclId next_declaration_ = 0;
  std::vector<std::string> instantiation_chain_;
  std::vector<Scope> template_scopes_;
  Table parameter_types_;
  std::vector<Function> functions_;
  Table records_;
  Table variants_;
  Arena constructors_;
  Arena methods_;
  Table traits_;
  Arena trait_impls_;
  Table generic_funcs_;
  Table method_ids_;
  Bindings initial_globals_;
  Table initial_funcs_;
  Table initial_alias_defs_;
  bool has_base_ = false;
  int imported_node_offset_ = 0;
  std::string error_;
  Diagnostic diagnostic_;
  std::vector<Diagnostic> diagnostics_;
  std::string first_error_;
  Diagnostic first_diagnostic_;
  int first_error_line_ = 0;
  int first_error_column_ = 0;
  bool has_error_ = false;
  std::vector<DiagnosticFrame> diagnostic_stack_;
  SourceSpan copy_span_;
  struct Instantiation {
    Checker& checker;
    std::size_t size;
    Instantiation(Checker& c, NodeId definition) : checker(c), size(c.diagnostic_stack_.size()) {
      const auto site = c.active_site_ >= 0 ? c.at(c.active_site_).span : c.current_span_;
      const auto& node = c.at(definition);
      c.diagnostic_stack_.push_back({"instantiation", node.text, site.source, site.line, site.column});
      c.diagnostic_stack_.push_back({"definition", node.text, node.span.source, node.span.line, node.span.column});
    }
    ~Instantiation() { checker.diagnostic_stack_.resize(size); }
  };
  int error_line_ = 0;
  int error_column_ = 0;
  SourceSpan current_span_;
  bool has_span_ = false;
  bool unsupported_ = false;
  bool checking_method_ = false;
  bool checking_device_signature_ = false;
  bool symbolic_types_ = false;
  int method_start_ = 1;
  std::vector<Deferred> deferred_;
  std::vector<TypeId> type_links_;
  std::vector<TypeId> infer_vars_;
  int next_infer_var_ = 0;
  TypeId error_type_id_ = kNoType;
  Table generic_results_;
  std::vector<NodeId> checking_generic_results_;
  std::vector<NodeId> predeclared_functions_;
  std::vector<NodeId> predeclared_types_;
  std::vector<NodeId> record_headers_;
  bool registering_variant_headers_ = false;
  Scope root_scope_;
  Scope inferred_functions_;
  std::map<std::string, NodeId> pending_functions_;
  std::map<NodeId, int> declaration_state_;
  void require_function(NodeId index);
  void refresh_forward_template(NodeId index);
  std::set<NodeId> checked_generic_bodies_;
  void check_recursive_annotations(const std::vector<NodeId>& statements);
  std::map<NodeId, TypeId> declaration_types_;
  std::map<NodeId, TypeId> implementation_targets_, implementation_traits_, generic_bounds_;
  struct GenericSignature {
    NodeId index = -1;
    Scope scope;
    std::vector<TypeId> types;
    TypeId declared = kNoType;
  };
  std::vector<GenericSignature> predeclared_generics_;
};

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

TypeId Checker::function_type(std::vector<TypeId> params, TypeId result) {
  std::vector<TypeId> tail{result};
  if (!params.empty() && type(result).tag == TypeTag::Func &&
      type(result).children.size() > 1) {
    tail = type(result).children;
  }
  params.insert(params.end(), tail.begin(), tail.end());
  return intern(TypeTag::Func, std::move(params));
}

TypeId Checker::remaining(TypeId typ, int consumed) {
  const std::vector<TypeId>& args = type(typ).children;
  if (static_cast<std::size_t>(consumed) == args.size() - 1) {
    return args[static_cast<std::size_t>(consumed)];
  }
  std::vector<TypeId> rest;
  for (std::size_t i = static_cast<std::size_t>(consumed); i < args.size();
       ++i) {
    rest.push_back(args[i]);
  }
  return intern(TypeTag::Func, std::move(rest));
}

TypeId Checker::nominal_application(TypeTag tag, const std::string& name,
                                    const std::vector<TypeId>& arguments) {
  if (!mulang_vm::nominal_tag(tag)) return types_.nominal(tag, name, arguments);
  int id = nominal_declarations_.get(name);
  if (id < 0) {
    for (const auto& t : types_.items())
      if (t.tag == tag && t.text == name && t.declaration >= 0) {
        id = t.declaration;
        break;
      }
  }
  if (id < 0) {
    next_declaration_ = std::max(next_declaration_, types_.fresh_decl());
    if (next_declaration_ == std::numeric_limits<int>::max())
      throw std::overflow_error("Declaration ID space exhausted");
    id = next_declaration_++;
  }
  nominal_declarations_.put(name, id);
  return types_.nominal(tag, name, arguments, id);
}

TypeId Checker::nominal_type(TypeTag tag, const std::string& name) {
  return nominal_application(tag, name, {});
}

TypeId Checker::nominal(const std::string& name) {
  if (records_.get(name) >= 0) { return nominal_type(TypeTag::Record, name); }
  if (enum_name(name)) {
    return nominal_type(TypeTag::EnumDomain, name);
  }
  return nominal_type(TypeTag::Variant, name);
}

TypeId Checker::constant(const std::string& spelling) {
  std::size_t start = 0;
  std::string sign;
  if (!spelling.empty() && spelling[0] == '-') {
    start = 1;
    sign = "-";
  }
  while (start < spelling.size() && spelling[start] == '0') { start += 1; }
  if (start == spelling.size()) {
    return nominal_type(TypeTag::ConstInt, "0");
  }
  const auto normalized = sign + spelling.substr(start);
  try {
    std::size_t consumed = 0;
    (void)std::stoll(normalized, &consumed);
    if (consumed != normalized.size())
      throw std::invalid_argument("integer");
  } catch (...) {
    fail("Integer constant out of signed 64-bit range");
    return 0;
  }
  return nominal_type(TypeTag::ConstInt, normalized);
}

bool Checker::integer_argument(TypeId value) const {
  const auto &t = type(value);
  if (t.tag == TypeTag::ConstInt || t.tag == TypeTag::DynDim)
    return true;
  if (t.tag == TypeTag::ConstParam) {
    for (std::size_t i = 0; i < parameter_types_.keys.size(); ++i)
      if (parameter_types_.values[i] == value &&
          at(std::stoi(parameter_types_.keys[i])).tag == Tag::EnumParam)
        return false;
    return true;
  }
  if (t.tag == TypeTag::ConstExpr) {
    for (auto c : t.children)
      if (!integer_argument(c))
        return false;
    return true;
  }
  return false;
}
TypeId Checker::fold_constant(const std::string &op,
                              const std::vector<TypeId> &values) {
  if (values.size() != 2) {
    fail("Invalid integer constant expression");
    return 0;
  }
  for (auto value : values)
    if (!integer_argument(value) || type(value).tag == TypeTag::DynDim) {
      fail("Integer constant expression requires static integer operands");
      return 0;
    }
  if (type(values[0]).tag != TypeTag::ConstInt ||
      type(values[1]).tag != TypeTag::ConstInt)
    return types_.nominal(TypeTag::ConstExpr, op, values);
  std::int64_t left = 0, right = 0, result = 0;
  try {
    left = std::stoll(type(values[0]).text);
    right = std::stoll(type(values[1]).text);
  } catch (...) {
    fail("Integer constant expression out of range");
    return 0;
  }
  bool overflow = false;
  if ((op == "+" || op == "Add"))
    overflow = __builtin_add_overflow(left, right, &result);
  else if ((op == "-" || op == "Sub"))
    overflow = __builtin_sub_overflow(left, right, &result);
  else if ((op == "*" || op == "Mul"))
    overflow = __builtin_mul_overflow(left, right, &result);
  else if (op == "/" || op == "%" || op == "Div" || op == "Mod") {
    if (right == 0) {
      fail("Division by zero in integer constant expression");
      return 0;
    }
    if (left == std::numeric_limits<std::int64_t>::min() && right == -1)
      overflow = true;
    else
      result = (op == "/" || op == "Div") ? left / right : left % right;
  } else {
    fail("Unsupported integer constant operator: " + op);
    return 0;
  }
  if (overflow) {
    fail("Integer constant expression overflow");
    return 0;
  }
  return constant(std::to_string(result));
}
TypeId Checker::constant_expression(NodeId index, const Scope &env, int depth) {
  if (error_.empty()) { current_span_ = at(index).span; has_span_ = true; }
  if (depth > 128) {
    fail("Constant expression depth limit exceeded");
    return 0;
  }
  const auto &n = at(index);
  if (n.tag == Tag::TResolvedType) {
    const auto value = integer_text(n.text);
    if (integer_argument(value))
      return value;
  }
  if (n.tag == Tag::EInt || n.tag == Tag::ConstInt)
    return constant(n.text);
  if (n.tag == Tag::ConstArg || n.tag == Tag::TypeArg ||
      n.tag == Tag::ConstExpr)
    return constant_expression(n.children.at(0), env, depth + 1);
  if (n.tag == Tag::EVar || n.tag == Tag::ConstName ||
      n.tag == Tag::TNamedType) {
    const auto value = env.aliases.get(n.text);
    if (value >= 0 && integer_argument(value))
      return value;
    fail("Expected compile-time integer constant: " + n.text);
    return 0;
  }
  if (n.tag == Tag::EUnaryOp && n.text == "Neg" &&
      at(n.children[0]).tag == Tag::EInt)
    return constant("-" + at(n.children[0]).text);
  if (n.tag == Tag::EUnaryOp && n.text == "Neg")
    return fold_constant(
        "-",
        {constant("0"), constant_expression(n.children[0], env, depth + 1)});
  if (n.tag == Tag::EBinOp &&
      (n.text == "Add" || n.text == "Sub" || n.text == "Mul" ||
       n.text == "Div" || n.text == "Mod"))
    return fold_constant(n.text,
                         {constant_expression(n.children[0], env, depth + 1),
                          constant_expression(n.children[1], env, depth + 1)});
  fail("Expected side-effect-free integer constant expression");
  return 0;
}

bool Checker::constant_argument(TypeId typ) const {
  const TypeTag tag = type(typ).tag;
  return tag == TypeTag::EnumDomain || tag == TypeTag::EnumValue ||
         tag == TypeTag::EnumSet || tag == TypeTag::ConstExpr ||
         tag == TypeTag::ConstInt || tag == TypeTag::ConstParam ||
         tag == TypeTag::ConstPack || tag == TypeTag::Pack;
}

void Checker::append_argument(std::vector<TypeId>& values,
                              TypeId argument) const {
  const Type& node = type(argument);
  if (node.tag == TypeTag::Pack) {
    values.insert(values.end(), node.children.begin(), node.children.end());
  } else {
    values.push_back(argument);
  }
}

void Checker::require_concrete(TypeId typ) {
  if (symbolic_types_) { return; }
  const Type& node = type(typ);
  if (node.tag == TypeTag::ConstParam || node.tag == TypeTag::ConstPack ||
      node.tag == TypeTag::Pack || node.tag == TypeTag::TypeParam) {
    fail("Unresolved generic argument: " + node.text);
    return;
  }
  for (const TypeId child : node.children) { require_concrete(child); }
}

bool Checker::new_relation(TypeId typ) {
  const Type& node = type(typ);
  if (node.tag == TypeTag::Union || node.tag == TypeTag::EnumDomain ||
      node.tag == TypeTag::EnumValue || node.tag == TypeTag::Tensor) {
    return true;
  }
  for (const TypeId child : node.children) {
    if (new_relation(child)) { return true; }
  }
  return false;
}

bool Checker::equal_type(TypeId left, TypeId right) {
  return equivalent(left, right);
}

bool Checker::union_member(TypeId actual, TypeId expected) {
  if (equivalent(actual, expected)) { return true; }
  const Type& a = type(actual);
  const Type& b = type(expected);
  if (a.tag == TypeTag::Union) {
    for (const TypeId child : a.children) {
      if (!union_member(child, expected)) { return false; }
    }
    return true;
  }
  if (a.tag == TypeTag::EnumDomain && b.tag == TypeTag::Union) {
    const Node& definition = at(variants_.get(a.text));
    const std::vector<NodeId>& cases = children_of(definition.children[1]);
    for (const NodeId case_id : cases) {
      const TypeId exact = nominal_type(TypeTag::EnumValue, at(case_id).text);
      if (!union_member(exact, expected)) { return false; }
    }
    return true;
  }
  if (b.tag == TypeTag::Union) {
    for (const TypeId child : b.children) {
      if (union_member(actual, child)) { return true; }
    }
    return false;
  }
  return a.tag == TypeTag::EnumValue && b.tag == TypeTag::EnumDomain &&
         enum_owner(a.text) == b.text;
}

void Checker::union_values(std::vector<TypeId>& values, TypeId typ) {
  const Type& node = type(typ);
  if (node.tag == TypeTag::Union) {
    for (const TypeId child : node.children) { union_values(values, child); }
    return;
  }
  for (const TypeId existing : values) {
    if (equivalent(existing, typ)) { return; }
  }
  values.push_back(typ);
}

bool Checker::assignable(TypeId actual, TypeId expected) {
  const auto result = assignable_impl(actual, expected);
  if (result && actual > 0 && expected > 0) {
    const auto from = inference_normal(actual), to = inference_normal(expected);
    if (from <= 0 || to <= 0) return result;
    const auto kind = type(to).tag == TypeTag::Trait ? ConversionKind::TraitView
                                                     : ConversionKind::Identity;
    if (std::none_of(conversions_.begin(), conversions_.end(), [&](const auto& c) { return c.from == from && c.to == to; }))
      conversions_.push_back({from, to, kind});
  }
  return result;
}

bool Checker::assignable_impl(TypeId left, TypeId right) {
  inference_context(left, right);
  inference_context(right, left);
  left = inference_normal(left);
  right = inference_normal(right);
  if (left == right) { return true; }
  const TypeTag left_tag = type(left).tag;
  const TypeTag right_tag = type(right).tag;
  if (left_tag == TypeTag::InferVar || right_tag == TypeTag::InferVar) {
    if (left_tag == TypeTag::InferVar && right != 0) {
      bind_infer_var(left, right);
    } else if (right_tag == TypeTag::InferVar && left != 0) {
      bind_infer_var(right, left);
    }
    return error_.empty();
  }
  if (type(left).tag == TypeTag::Deferred &&
      type(right).tag == TypeTag::Deferred) {
    const int a_id = method_ids_.get("@infer:type:" + decimal(left));
    const int b_id = method_ids_.get("@infer:type:" + decimal(right));
    if (a_id >= 0 && b_id >= 0) {
      Deferred& a = deferred_[a_id];
      Deferred& b = deferred_[b_id];
      a.constraints.add(Tag::Constraint, "",
                        {type(left).children[0], right});
      b.constraints.add(Tag::Constraint, "",
                        {type(right).children[0], left});
      return true;
    }
  }
  if (left == 0 || right == 0) {
    return !new_relation(left) && !new_relation(right) &&
           !constant_argument(left) && !constant_argument(right);
  }
  const Type& a = type(left);
  const Type& b = type(right);
  if (a.tag == TypeTag::Union || b.tag == TypeTag::Union ||
      a.tag == TypeTag::EnumValue || b.tag == TypeTag::EnumDomain) {
    return union_member(left, right);
  }
  if (b.tag == TypeTag::TensorInput) {
    return a.tag == TypeTag::Tensor && !a.children.empty() &&
           !b.children.empty() &&
           equivalent(a.children[0], b.children[0]);
  }
  if (a.tag == TypeTag::Tensor || b.tag == TypeTag::Tensor) {
    if (a.tag != b.tag || a.children.size() != b.children.size() ||
        a.children.empty() || !equivalent(a.children[0], b.children[0])) {
      return false;
    }
    for (std::size_t i = 1; i < a.children.size(); ++i) {
      if (type(b.children[i]).tag != TypeTag::DynDim &&
          !equivalent(a.children[i], b.children[i])) {
        return false;
      }
    }
    return true;
  }
  if (a.tag == TypeTag::Func && b.tag == TypeTag::Func) {
    return unify_components(left, right);
  }
  if ((a.tag == TypeTag::Record || a.tag == TypeTag::Variant) &&
      b.tag == TypeTag::Trait) {
    for (std::size_t i = 1; i < trait_impls_.size(); ++i) {
      const Node& implementation = trait_impls_[static_cast<NodeId>(i)];
      if (type(implementation.children[0]).text == a.text &&
          mulang_vm::same_declaration_identity(
              type(implementation.children[0]), a) &&
          implementation.text == b.text) {
        const TypeId owner = implementation.children[0];
        const Type& owner_type_node = type(owner);
        bool packed = false;
        if (!owner_type_node.children.empty()) {
          packed = type(owner_type_node.children.back()).tag ==
                   TypeTag::ConstPack;
        }
        if (owner_type_node.children.size() == a.children.size() ||
            (packed &&
             a.children.size() + 1 >= owner_type_node.children.size())) {
          Table substitutions;
          bool valid = true;
          for (std::size_t j = 0; j < owner_type_node.children.size(); ++j) {
            const Type& param = type(owner_type_node.children[j]);
            if (param.tag == TypeTag::ConstPack) {
              std::vector<TypeId> values;
              for (std::size_t k = j; k < a.children.size(); ++k) {
                if (type(a.children[k]).tag != TypeTag::ConstInt) {
                  valid = false;
                }
                values.push_back(a.children[k]);
              }
              substitutions.put(parameter_key(param),
                                intern(TypeTag::Pack, std::move(values)));
            } else {
              if (j >= a.children.size()) {
                valid = false;
                continue;
              }
              if (param.tag == TypeTag::ConstParam &&
                  type(a.children[j]).tag != TypeTag::ConstInt &&
                  type(a.children[j]).tag != TypeTag::EnumValue) {
                valid = false;
              }
              if (param.tag == TypeTag::TypeParam &&
                  constant_argument(a.children[j])) {
                valid = false;
              }
              substitutions.put(parameter_key(param), a.children[j]);
            }
          }
          const TypeId instance =
              substitute_type(implementation.children[1], substitutions);
          if (valid && equivalent(instance, right)) { return true; }
        }
      }
    }
    return false;
  }
  if (a.tag != b.tag || !mulang_vm::same_parameter_identity(a, b) ||
      !mulang_vm::same_declaration_identity(a, b) ||
      (a.binder == kNoBinder && a.text != b.text) ||
      a.children.size() != b.children.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.children.size(); ++i) {
    if (!unify_components(a.children[i], b.children[i])) { return false; }
  }
  return true;
}

bool Checker::same(TypeId left, TypeId right) {
  return assignable(left, right);
}

bool Checker::equivalent(TypeId left, TypeId right) {
  left = inference_normal(left);
  right = inference_normal(right);
  if (left == right) { return true; }
  const Type& a = type(left);
  const Type& b = type(right);
  if (a.tag == TypeTag::InferVar || b.tag == TypeTag::InferVar) {
    return false;
  }
  if (a.tag == TypeTag::Deferred || b.tag == TypeTag::Deferred) { return false; }
  if (a.tag != b.tag || !mulang_vm::same_parameter_identity(a, b) ||
      !mulang_vm::same_declaration_identity(a, b) ||
      (a.binder == kNoBinder && a.text != b.text)) { return false; }
  if (a.tag == TypeTag::Func && a.children.size() > 1 &&
      b.children.size() > 1) {
    return equivalent(a.children[0], b.children[0]) &&
           equivalent(remaining(left, 1), remaining(right, 1));
  }
  if (a.children.size() != b.children.size()) { return false; }
  for (std::size_t i = 0; i < a.children.size(); ++i) {
    if (!equivalent(a.children[i], b.children[i])) { return false; }
  }
  return true;
}

TypeId Checker::substitute_type(TypeId typ, const Table& substitutions) {
  const TypeId normal = inference_normal(typ);
  if (normal != typ) { return substitute_type(normal, substitutions); }
  const Type& node = type(typ);
  if (node.tag == TypeTag::Deferred) { return typ; }
  if (node.tag == TypeTag::TypeParam || node.tag == TypeTag::ConstParam ||
      node.tag == TypeTag::ConstPack) {
    const int replacement = substitutions.get(parameter_key(node));
    if (replacement >= 0) {
      return substitute_type(replacement, Table());
    }
    return typ;
  }
  if (node.children.empty()) { return typ; }
  std::vector<TypeId> values;
  for (const TypeId child : node.children) {
    append_argument(values, substitute_type(child, substitutions));
  }
  if (node.tag == TypeTag::ConstExpr)
    return fold_constant(node.text, values);
  bool unchanged = values.size() == node.children.size();
  if (unchanged) {
    for (std::size_t i = 0; i < values.size(); ++i) {
      if (values[i] != node.children[i]) {
        unchanged = false;
        break;
      }
    }
  }
  if (unchanged) { return typ; }
  if (node.tag == TypeTag::Record || node.tag == TypeTag::Variant ||
      node.tag == TypeTag::Trait) {
    return inference_normal(
        types_.nominal(node.tag, node.text, values, node.declaration));
  }
  return inference_normal(intern(node.tag, std::move(values)));
}

bool Checker::inference_concrete(TypeId typ) {
  typ = inference_normal(typ);
  const Type& node = type(typ);
  if (node.tag == TypeTag::InferVar || node.tag == TypeTag::Deferred) {
    return false;
  }
  if (node.tag == TypeTag::TypeParam || node.tag == TypeTag::ConstParam ||
      node.tag == TypeTag::ConstPack) { return symbolic_types_; }
  for (const TypeId child : node.children) {
    if (!inference_concrete(child)) { return false; }
  }
  return true;
}

TypeId Checker::fresh_infer_var() {
  const TypeId id =
      types_.add(TypeTag::InferVar, "@iv:" + decimal(next_infer_var_), {});
  next_infer_var_ += 1;
  if (type_links_.size() < types_.size()) {
    type_links_.resize(types_.size(), kNoType);
  }
  infer_vars_.push_back(id);
  return id;
}

bool Checker::occurs_in(TypeId variable, TypeId typ) {
  typ = inference_normal(typ);
  if (typ == variable) { return true; }
  for (const TypeId child : type(typ).children) {
    if (occurs_in(variable, child)) { return true; }
  }
  return false;
}

void Checker::bind_infer_var(TypeId variable, TypeId typ) {
  variable = inference_normal(variable);
  typ = inference_normal(typ);
  if (variable == typ || type(variable).tag != TypeTag::InferVar) { return; }
  if (occurs_in(variable, typ)) {
    fail("Infinite inferred type");
    return;
  }
  type_links_[static_cast<std::size_t>(variable)] = typ;
}

bool Checker::unify_components(TypeId actual, TypeId expected) {
  actual = inference_normal(actual);
  expected = inference_normal(expected);
  if (type(actual).tag == TypeTag::InferVar ||
      type(expected).tag == TypeTag::InferVar) {
    return assignable(actual, expected);
  }
  const Type& a = type(actual);
  const Type& b = type(expected);
  if (a.tag != b.tag || !mulang_vm::same_parameter_identity(a, b) ||
      !mulang_vm::same_declaration_identity(a, b) ||
      (a.binder == kNoBinder && a.text != b.text)) { return false; }
  // Curried and flat function signatures describe the same type.
  if (a.tag == TypeTag::Func && a.children.size() > 1 &&
      b.children.size() > 1) {
    return unify_components(a.children[0], b.children[0]) &&
           unify_components(remaining(actual, 1), remaining(expected, 1));
  }
  if (a.children.size() != b.children.size()) { return false; }
  for (std::size_t i = 0; i < a.children.size(); ++i) {
    if (!unify_components(a.children[i], b.children[i])) { return false; }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Scope and declaration helpers
// ---------------------------------------------------------------------------

Scope Checker::scope(const Scope& env, int function_id, int loop_depth) {
  Scope inner = child_scope(env, function_id, loop_depth);
  for (int i = 0; i < inner.funcs.count(); ++i) {
    const Function fn = functions_[inner.funcs.values[i]];
    // Only an active function's return facts can change in this scope. A
    // completed declaration is immutable; copying it for every branch creates
    // quadratic checkpoint growth when linking large module closures.
    if (fn.checking) {
      const int original = inner.funcs.values[i];
      inner.funcs.values[i] = add_function(fn);
      if (original == function_id) inner.function_id = inner.funcs.values[i];
    }
  }
  // A local declaration may hide the active function's lexical name. Its
  // return facts still need their own snapshot when entering a branch.
  if (function_id >= 0 && function_id == env.function_id &&
      inner.function_id == function_id && functions_[function_id].checking)
    inner.function_id = add_function(functions_[function_id]);
  return inner;
}

int Checker::merge_function_record(const std::string& name, int left, int right) {
  if (left == right) return left;
  const Function& a = functions_[left];
  const Function& b = functions_[right];
  if (a.name == b.name && a.params == b.params && a.declared == b.declared &&
      a.result == b.result && a.has_return == b.has_return && a.checking == b.checking)
    return left;
  TypeId result = a.result;
  if (a.result >= 0 && b.result >= 0 && !equivalent(a.result, b.result)) {
    mismatch("Inconsistent return types in function " + name, a.result, b.result);
  }
  if (result < 0) { result = b.result; }
  return add_function(Function{a.name, a.params, a.declared, result,
                               a.has_return || b.has_return,
                               a.checking || b.checking});
}

Table Checker::merge_functions(const Scope& left, const Scope& right) {
  Table funcs = left.funcs.copy();
  int common = 0;
  while (common < left.funcs.count() && common < right.funcs.count() &&
         left.funcs.keys[common] == right.funcs.keys[common]) {
    common += 1;
  }
  for (int i = 0; i < common; ++i) {
    funcs.values[i] = merge_function_record(left.funcs.keys[i], left.funcs.values[i],
                                            right.funcs.values[i]);
  }
  for (int i = common; i < right.funcs.count(); ++i) {
    const std::string name = right.funcs.keys[i];
    const int id = funcs.get(name);
    if (id < 0) {
      funcs.put(name, right.funcs.values[i]);
    } else {
      funcs.put(name, merge_function_record(name, id, right.funcs.values[i]));
    }
  }
  return funcs;
}

// Merge the active return handle separately from lexical callable names.
// Compute first: match folding may alias result and left.
void Checker::merge_function_scopes(Scope& result, const Scope& left, const Scope& right) {
  Table funcs = merge_functions(left, right);
  int active = left.function_id;
  if (active >= 0 && right.function_id >= 0) {
    bool found = false;
    for (const auto& name : left.funcs.keys) {
      if (left.funcs.get(name) == active && right.funcs.get(name) == right.function_id) {
        active = funcs.get(name);
        found = true;
        break;
      }
    }
    if (!found)
      active = merge_function_record(functions_[left.function_id].name,
                                     left.function_id, right.function_id);
  }
  result.funcs = std::move(funcs);
  result.function_id = active;
}

bool Checker::enum_name(const std::string& name) const {
  const int id = variants_.get(name);
  return id >= 0 && at(id).tag == Tag::SEnumDef;
}

std::string Checker::enum_owner(const std::string& name) {
  for (const auto &member : declarations_)
    if (member.kind == Tag::Constructor && member.name == name) {
      const auto owner = std::find_if(
          declarations_.begin(), declarations_.end(), [&](const auto &d) {
            return d.id == member.owner && d.kind == Tag::SEnumDef;
          });
      if (owner != declarations_.end())
        return owner->name;
    }
  const int ctor = find_constructor(name);
  if (ctor >= 0 &&
      enum_name(at(constructors_[ctor].children[1]).text)) {
    return at(constructors_[ctor].children[1]).text;
  }
  return "";
}

Scope Checker::method_scope(const Scope& env, TypeId owner) {
  Table aliases = env.aliases.copy();
  aliases.put("Self", owner);
  Scope result = env;
  result.vars = env.vars;
  result.funcs = env.funcs.copy();
  result.aliases = aliases;
  result.alias_defs = env.alias_defs;
  return result;
}

std::vector<NodeId> Checker::record_fields(const std::string& name) const {
  const Node& definition = at(records_.get(name));
  return children_of(definition.children[1]);
}

Scope Checker::parameter_scope(const Scope& env,
                               const std::vector<NodeId>& params,
                               const std::vector<TypeId>& arguments,
                               bool validate_bounds) {
  prepare_parameters(params);
  Table aliases = env.aliases.copy();
  std::size_t cursor = 0;
  for (std::size_t i = 0; i < params.size(); ++i) {
    const Node& param = at(params[i]);
    if (param.tag == Tag::IntPackParam) {
      if (i + 1 != params.size()) {
        fail("Const generic parameter packs must appear last");
        return env;
      }
      std::vector<TypeId> values;
      for (std::size_t j = cursor; j < arguments.size(); ++j) {
        if (!constant_argument(arguments[j])) {
          fail("Expected only Int arguments in pack");
          return env;
        }
        values.push_back(arguments[j]);
      }
      aliases.put(param.text, intern(TypeTag::Pack, std::move(values)));
      cursor = arguments.size();
    } else {
      if (cursor >= arguments.size()) {
        fail("Wrong number of generic arguments");
        return env;
      }
      const TypeId argument = arguments[cursor];
      const TypeTag argument_tag = type(argument).tag;
      if (param.tag == Tag::EnumParam &&
          !enum_accepts(enum_bound(param.children[0], env), argument, env)) {
        fail("Enum constant argument does not satisfy its declared "
             "domain/subset");
        return env;
      }

      if (param.tag == Tag::TypeParam && constant_argument(argument)) {
        fail("Expected a type argument");
        return env;
      }
      if (param.tag == Tag::IntParam && argument_tag != TypeTag::ConstInt &&
          argument_tag != TypeTag::ConstParam) {
        fail("Expected an Int argument");
        return env;
      }
      aliases.put(param.text, argument);
      cursor += 1;
    }
  }
  if (cursor != arguments.size()) {
    fail("Wrong number of generic arguments");
    return env;
  }
  Scope result = env;
  result.aliases = aliases;
  for (const NodeId param : params)
    result.aliases.put(parameter_key(param), aliases.get(at(param).text));
  if (validate_bounds) { check_parameter_bounds(params, result); }
  return result;
}

Scope Checker::tensor_parameter_scope(const Scope& env,
                                      const std::vector<NodeId>& params,
                                      const std::vector<TypeId>& arguments) {
  prepare_parameters(params);
  Table aliases = env.aliases.copy();
  std::size_t cursor = 0;
  for (std::size_t i = 0; i < params.size(); ++i) {
    const Node& param = at(params[i]);
    if (param.tag == Tag::IntPackParam) {
      if (i + 1 != params.size()) {
        fail("Const generic parameter packs must appear last");
        return env;
      }
      std::vector<TypeId> values;
      for (std::size_t j = cursor; j < arguments.size(); ++j) {
        TypeId value = arguments[j];
        if (value == 0) { value = intern(TypeTag::DynDim, {}); }
        const TypeTag value_tag = type(value).tag;
        if (value_tag != TypeTag::ConstInt && value_tag != TypeTag::DynDim) {
          fail("Tensor shape packs require Int dimensions or _");
          return env;
        }
        values.push_back(value);
      }
      aliases.put(param.text, intern(TypeTag::Pack, std::move(values)));
      cursor = arguments.size();
    } else {
      if (cursor >= arguments.size()) {
        fail("Wrong number of Tensor generic arguments");
        return env;
      }
      TypeId argument = arguments[cursor];
      if (argument == 0 && param.tag == Tag::IntParam) {
        argument = intern(TypeTag::DynDim, {});
      }
      const TypeTag argument_tag = type(argument).tag;
      if (param.tag == Tag::EnumParam &&
          !enum_accepts(enum_bound(param.children[0], env), argument, env)) {
        fail("Enum constant argument does not satisfy its declared "
             "domain/subset");
        return env;
      }

      if (param.tag == Tag::TypeParam &&
          (constant_argument(argument) || argument_tag == TypeTag::DynDim)) {
        fail("Expected a type argument");
        return env;
      }
      if (param.tag == Tag::IntParam && argument_tag != TypeTag::ConstInt &&
          argument_tag != TypeTag::DynDim) {
        fail("Expected an Int dimension or _");
        return env;
      }
      aliases.put(param.text, argument);
      cursor += 1;
    }
  }
  if (cursor != arguments.size()) {
    fail("Wrong number of Tensor generic arguments");
  }
  Scope result = env;
  result.aliases = aliases;
  for (const NodeId param : params)
    result.aliases.put(parameter_key(param), aliases.get(at(param).text));
  check_parameter_bounds(params, result);
  return result;
}

void Checker::check_parameter_bounds(const std::vector<NodeId>& params,
                                     const Scope& env) {
  for (const NodeId param_id : params) {
    const Node& param = at(param_id);
    if (param.tag == Tag::TypeParam && !param.children.empty()) {
      const TypeId bound = annotation_in(param.children[0], env, Table(), true);
      const int alias = env.aliases.get(param.text);
      if (alias < 0) { continue; }
      const TypeTag alias_tag = type(alias).tag;
      if (alias_tag == TypeTag::TypeParam ||
          alias_tag == TypeTag::ConstParam ||
          alias_tag == TypeTag::ConstPack) {
        TypeId assumption = alias;
        std::vector<TypeId> visited;
        while (type(assumption).tag == TypeTag::TypeParam &&
               !equal_type(assumption, bound)) {
          if (std::find(visited.begin(), visited.end(), assumption) != visited.end()) {
            assumption = kNoType;
            break;
          }
          visited.push_back(assumption);
          assumption = env.bounds.get(decimal(assumption));
          if (assumption < 0) { break; }
        }
        if (assumption < 0 || !same(assumption, bound)) {
          fail("Type argument violates bound for " + param.text);
        }
        continue;
      }
      if (!same(alias, bound)) {
        fail("Type argument violates bound for " + param.text);
      }
    }
  }
}

std::vector<TypeId> Checker::scope_arguments(const Scope& env,
                                             const std::vector<NodeId>& params) {
  std::vector<TypeId> values;
  for (const NodeId param_id : params) {
    append_argument(values, env.aliases.get(at(param_id).text));
  }
  return values;
}

bool Checker::needs_constants(const std::vector<NodeId>& params) const {
  for (const NodeId param_id : params) {
    if (at(param_id).tag != Tag::TypeParam) { return true; }
  }
  return false;
}

void Checker::prepare_parameters(const std::vector<NodeId>& params) {
  if (params.empty() || parameter_types_.get(decimal(params.front())) >= 0) return;
  for (std::size_t i = 0; i < params.size(); ++i)
    if (at(params[i]).tag == Tag::IntPackParam && i + 1 != params.size()) {
      fail("Const parameter pack must be the final generic parameter");
      return;
    }

  const BinderId binder = types_.fresh_binder();
  const auto declaration = node_declarations_.find(params.front());
  DeclId owner = kNoDecl;
  if (declaration != node_declarations_.end()) {
    for (const auto& d : declarations_)
      if (d.id == declaration->second) {
        owner = d.owner;
        binder_declarations_[binder] = owner;
        for (const auto& parent : declarations_)
          if (parent.id == owner && !parent.key.empty())
            types_.set_binder_key(
                binder, parent.key + "/parameters");
        break;
      }
  }
  for (std::size_t i = 0; i < params.size(); ++i) {
    const Node& param = at(params[i]);
    const TypeTag tag =
        (param.tag == Tag::IntParam || param.tag == Tag::EnumParam)
            ? TypeTag::ConstParam
        : param.tag == Tag::IntPackParam ? TypeTag::ConstPack
                                         : TypeTag::TypeParam;
    const auto parameter = types_.parameter(tag, param.text, binder, static_cast<int>(i));
    parameter_types_.put(decimal(params[i]), parameter);
    declaration_types_[params[i]] = parameter;
  }
}

TypeId Checker::parameter_type(NodeId param) {
  prepare_parameters({param});
  return parameter_types_.get(decimal(param));
}

std::string Checker::parameter_key(NodeId param) {
  return parameter_key(type(parameter_type(param)));
}

TypeId Checker::enum_bound(NodeId index, const Scope &env) {
  const auto &node = at(index);
  if (node.tag == Tag::TResolvedType)
    return integer_text(node.text);
  if (node.tag == Tag::TNamedType) {
    if (enum_name(node.text))
      return nominal_type(TypeTag::EnumDomain, node.text);
    if (!enum_owner(node.text).empty())
      return intern(TypeTag::EnumSet,
                    {nominal_type(TypeTag::EnumValue, node.text)});
  }
  if (node.tag == Tag::TUnionType) {
    std::vector<TypeId> values;
    for (const auto child : node.children) {
      const auto part = enum_bound(child, env);
      if (type(part).tag != TypeTag::EnumSet) {
        fail("Enum subset must contain constants");
        return 0;
      }
      values.insert(values.end(), type(part).children.begin(),
                    type(part).children.end());
    }
    if (values.empty()) {
      fail("Empty enum subset");
      return 0;
    }
    const auto owner = enum_owner(type(values[0]).text);
    for (const auto value : values)
      if (enum_owner(type(value).text) != owner) {
        fail("Enum subset must belong to one domain");
        return 0;
      }
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    return intern(TypeTag::EnumSet, std::move(values));
  }
  fail("Expected enum constant domain");
  return 0;
}
bool Checker::enum_accepts(TypeId bound, TypeId value, const Scope &env) {
  const auto &expected = type(bound);
  const auto &actual = type(value);
  if (actual.tag == TypeTag::ConstParam) {
    const auto source = env.bounds.get(decimal(value));
    if (source < 0)
      return false;
    if (type(source).tag == TypeTag::EnumSet) {
      for (const auto member : type(source).children)
        if (!enum_accepts(bound, member, env))
          return false;
      return true;
    }
    return expected.tag == TypeTag::EnumDomain &&
           type(source).tag == TypeTag::EnumDomain &&
           expected.declaration == type(source).declaration;
  }
  if (actual.tag != TypeTag::EnumValue)
    return false;
  if (expected.tag == TypeTag::EnumDomain)
    return enum_owner(actual.text) == expected.text;
  return expected.tag == TypeTag::EnumSet &&
         std::find(expected.children.begin(), expected.children.end(), value) !=
             expected.children.end();
}

Scope Checker::generic_scope(const Scope& env,
                             const std::vector<NodeId>& params,
                             bool symbolic) {
  prepare_parameters(params);
  Table names;
  Table aliases = env.aliases.copy();
  for (std::size_t i = 0; i < params.size(); ++i) {
    const Node& param = at(params[i]);
    const std::string& name = param.text;
    if (names.get(name) >= 0) { fail("Duplicate generic parameter: " + name); }
    names.put(name, static_cast<int>(i));
    TypeId argument = kInt;
    if (symbolic) {
      argument = parameter_type(params[i]);
    }
    if (param.tag == Tag::IntParam) {
      argument = parameter_type(params[i]);
    }
    if (param.tag == Tag::IntPackParam) {
      argument = parameter_type(params[i]);
    }
    aliases.put(name, argument);
  }
  Scope result = env;
  result.aliases = aliases;
  for (const auto id : params)
    if (at(id).tag == Tag::IntParam)
      result.vars.put({at(id).text, kInt, false, true});
  for (const NodeId param_id : params) {
    const Node& param = at(param_id);
    if (param.tag == Tag::EnumParam) {
      const auto bound = enum_bound(param.children[0], result);
      result.bounds.put(decimal(aliases.get(param.text)), bound);
      generic_bounds_[param_id] = bound;
    } else if (param.tag == Tag::TypeParam && symbolic) {
      const TypeId bound = param.children.empty() ? kNoType
          : annotation_in(param.children[0], result, Table(), true);
      result.bounds.put(decimal(aliases.get(param.text)), bound);
      generic_bounds_[param_id] = bound;
    } else if (param.tag == Tag::TypeParam && !param.children.empty()) {
      annotation_in(param.children[0], result, Table(), true);
    }
  }
  return result;
}

int Checker::definition(const std::string& name) {
  const int record_id = records_.get(name);
  if (record_id >= 0) { return record_id; }
  const int variant = variants_.get(name);
  if (variant >= 0) { return variant; }
  fail("Unknown nominal type: " + name);
  return -1;
}

bool Checker::name_taken(const std::string& name, const Scope& env) const {
  if (records_.get(name) >= 0 || variants_.get(name) >= 0 ||
      traits_.get(name) >= 0 || env.alias_defs.get(name) >= 0 ||
      env.vars.find(name) >= 0 || env.funcs.get(name) >= 0) {
    return true;
  }
  for (std::size_t i = 1; i < constructors_.size(); ++i) {
    if (constructors_[static_cast<NodeId>(i)].text == name) { return true; }
  }
  return false;
}

void Checker::declare_top_level(const std::string& name, const Scope& env,
                                const char* kind) {
  if (!error_.empty()) { return; }
  if (name_taken(name, env)) {
    fail(std::string("Duplicate ") + kind + " declaration: " + name);
  }
}

void Checker::preserve_nominal_layouts(const Scope& before, const Scope& after) {
  const std::size_t count = types_.size();
  for (std::size_t i = 0; i < count && error_.empty(); ++i) {
    const Type& typ = type(static_cast<TypeId>(i));
    const Table* declarations = typ.tag == TypeTag::Record ? &records_
        : typ.tag == TypeTag::Variant ? &variants_
        : typ.tag == TypeTag::Trait ? &traits_ : nullptr;
    if (declarations == nullptr) { continue; }
    const int id = declarations->get(typ.text);
    if (id < 0) { continue; }
    const auto params = children_of(at(id).children[0]);
    const auto layout_scope = [&](const Scope& env,
                                  const std::vector<NodeId>& parameters) {
      // These TypeIds were already validated. Recover the declared evidence
      // for symbolic instances whose original lexical scope has ended.
      Scope result = parameter_scope(env, parameters, typ.children, false);
      for (const NodeId param_id : parameters) {
        const Node& param = at(param_id);
        const TypeId argument = result.aliases.get(param.text);
        if (param.tag == Tag::TypeParam && argument >= 0 &&
            type(argument).tag == TypeTag::TypeParam) {
          const TypeId bound = param.children.empty() ? kNoType
              : annotation(param.children[0], result);
          result.bounds.put(decimal(argument), bound);
        }
      }
      return result;
    };
    const Scope old_scope = layout_scope(before, params);
    const Scope new_scope = layout_scope(after, params);
    const auto compare = [&](NodeId annotation_node, const Scope& old_env,
                             const Scope& new_env) {
      const TypeId old_type = annotation(annotation_node, old_env);
      const TypeId new_type = annotation(annotation_node, new_env);
      if (error_.empty() && !equal_type(old_type, new_type)) {
        fail("Type alias redefinition changes an existing nominal type: " +
             typ.text);
      }
    };
    const auto compare_method = [&](NodeId method, const Scope& old_env,
                                    const Scope& new_env) {
      for (const NodeId param : children_of(at(method).children[0])) {
        compare(at(param).children[1], old_env, new_env);
      }
      const Node& result = at(at(method).children[1]);
      if (result.tag == Tag::Some) { compare(result.children[0], old_env, new_env); }
    };
    for (const NodeId param : params) {
      if (at(param).tag == Tag::TypeParam && !at(param).children.empty()) {
        compare(at(param).children[0], old_scope, new_scope);
      }
    }
    if (typ.tag == TypeTag::Record) {
      for (const NodeId field : children_of(at(id).children[1])) {
        compare(at(field).children[1], old_scope, new_scope);
      }
    } else if (typ.tag == TypeTag::Variant) {
      for (const NodeId ctor : children_of(at(id).children[1])) {
        for (const NodeId field : children_of(at(ctor).children[0])) {
          compare(at(field).children[1], old_scope, new_scope);
        }
      }
    } else {
      for (const NodeId method : children_of(at(id).children[1])) {
        compare_method(method, method_scope(old_scope, static_cast<TypeId>(i)),
                       method_scope(new_scope, static_cast<TypeId>(i)));
      }
    }
    for (std::size_t m = 1; m < methods_.size(); ++m) {
      const Node& method = methods_[static_cast<NodeId>(m)];
      if (method.text != typ.text) { continue; }
      const auto impl_params = children_of(method.children[1]);
      compare_method(method.children[0],
          method_scope(layout_scope(before, impl_params), static_cast<TypeId>(i)),
          method_scope(layout_scope(after, impl_params), static_cast<TypeId>(i)));
    }
  }
}

TypeId Checker::owner_type(const std::string& name,
                           const std::vector<TypeId>& arguments) {
  if (records_.get(name) >= 0) {
    return nominal_application(TypeTag::Record, name, arguments);
  }
  return nominal_application(TypeTag::Variant, name, arguments);
}

Scope Checker::record_scope(TypeId owner, const Scope& env) {
  const Type& typ = type(owner);
  const Node& definition = at(records_.get(typ.text));
  const std::vector<NodeId> params = children_of(definition.children[0]);
  const Scope scope = parameter_scope(env, params, typ.children);
  if (!params.empty()) {
    const std::vector<NodeId> fields = children_of(definition.children[1]);
    for (const NodeId field_id : fields) {
      annotation(at(field_id).children[1], scope);
    }
  }
  return scope;
}

NodeId Checker::field(TypeId owner, const std::string& name) {
  const std::vector<NodeId> fields = record_fields(type(owner).text);
  return find_field(fields, name);
}

NodeId Checker::find_field(const std::vector<NodeId>& fields,
                           const std::string& name) const {
  for (const NodeId field_id : fields) {
    if (at(field_id).text == name) { return field_id; }
  }
  return -1;
}

void Checker::collect_substitutions(TypeId pattern, TypeId actual,
                                    Table& substitutions) {
  const Type& expected = type(pattern);
  if (expected.tag == TypeTag::TypeParam) {
    const int previous = substitutions.get(parameter_key(expected));
    if (previous < 0) {
      substitutions.put(parameter_key(expected), actual);
    } else if (!same(actual, previous)) {
      fail("Conflicting inferred type for " + expected.text);
    }
    return;
  }
  const Type& supplied = type(actual);
  if (expected.tag == TypeTag::ConstParam) {
    const int previous = substitutions.get(parameter_key(expected));
    if (previous < 0) {
      substitutions.put(parameter_key(expected), actual);
    } else if (!equivalent(previous, actual)) {
      fail("Conflicting inferred dimension: " + expected.text);
    }
    return;
  }
  if (expected.tag == TypeTag::Tensor && supplied.tag == TypeTag::Tensor) {
    bool packed = false;
    if (expected.children.size() > 1) {
      packed = type(expected.children.back()).tag == TypeTag::ConstPack;
    }
    if (!packed && expected.children.size() != supplied.children.size()) {
      fail("Tensor rank mismatch");
      return;
    }
    if (packed && supplied.children.size() + 1 < expected.children.size()) {
      fail("Tensor rank mismatch");
      return;
    }
    for (std::size_t i = 0; i < expected.children.size(); ++i) {
      const Type& pattern_node = type(expected.children[i]);
      if (pattern_node.tag == TypeTag::ConstPack) {
        std::vector<TypeId> values;
        for (std::size_t j = i; j < supplied.children.size(); ++j) {
          values.push_back(supplied.children[j]);
        }
        const TypeId bound = intern(TypeTag::Pack, std::move(values));
        const int previous = substitutions.get(parameter_key(pattern_node));
        if (previous < 0) {
          substitutions.put(parameter_key(pattern_node), bound);
        } else if (!equivalent(previous, bound)) {
          fail("Conflicting inferred Tensor shape");
        }
      } else if (i < supplied.children.size()) {
        collect_substitutions(expected.children[i], supplied.children[i],
                              substitutions);
      }
    }
    return;
  }
  if (expected.tag == TypeTag::Func && supplied.tag == TypeTag::Func) {
    if (expected.children.size() == 1 && supplied.children.size() == 1) {
      collect_substitutions(expected.children[0], supplied.children[0],
                            substitutions);
    } else if (expected.children.size() > 1 &&
               supplied.children.size() > 1) {
      collect_substitutions(expected.children[0], supplied.children[0],
                            substitutions);
      collect_substitutions(remaining(pattern, 1), remaining(actual, 1),
                            substitutions);
    }
    return;
  }
  if (expected.tag == supplied.tag && expected.text == supplied.text &&
      mulang_vm::same_declaration_identity(expected, supplied) &&
      expected.children.size() == supplied.children.size()) {
    for (std::size_t i = 0; i < expected.children.size(); ++i) {
      collect_substitutions(expected.children[i], supplied.children[i],
                            substitutions);
    }
  }
}

TypeId Checker::construct(const std::string& name,
                          const std::vector<NodeId>& args, const Scope& env,
                          const std::vector<TypeId>& explicit_args) {

  const Node& definition = at(records_.get(name));
  return construct_nominal(TypeTag::Record, name, record_fields(name),
                           children_of(definition.children[0]), args, env,
                           explicit_args);
}

TypeId Checker::construct_nominal(
    TypeTag tag, const std::string& name, const std::vector<NodeId>& fields,
    const std::vector<NodeId>& params, const std::vector<NodeId>& args,
    const Scope& env, const std::vector<TypeId>& explicit_args) {
  if (name == "__mod_std__task__Task" || name == "__mod_std__task__Context" || name == "__mod_std__task__Resource") {
    fail("Task/Context endpoints can only be created by the runtime"); return 0;
  }
  supplied_fields("constructor " + name, fields, args);
  if (!error_.empty()) { return 0; }
  std::vector<TypeId> actual(fields.size(), 0);
  std::vector<int> argument_order(fields.size(), -1);
  for (std::size_t i = 0; i < args.size(); ++i) {
    const Node& arg = at(args[i]);
    std::size_t target = i;
    if (arg.tag == Tag::NamedArg) {
      for (std::size_t j = 0; j < fields.size(); ++j) {
        if (at(fields[j]).text == arg.text) { target = j; }
      }
    }
    argument_order[target] = static_cast<int>(i);
    actual[target] = infer(arg.children[0], env, kNoType);
  }
  argument_orders_[active_site_] = std::move(argument_order);
  std::vector<TypeId> arguments = explicit_args;
  if (arguments.empty() && !params.empty()) {
    if (needs_constants(params)) {
      fail("Constructor " + name + " requires explicit const generic arguments");
      return 0;
    }
    const Scope inference = generic_scope(env, params, true);
    Table substitutions;
    for (std::size_t i = 0; i < fields.size(); ++i) {
      collect_substitutions(annotation(at(fields[i]).children[1], inference),
                            actual[i], substitutions);
    }
    arguments.assign(params.size(), 0);
    for (std::size_t i = 0; i < params.size(); ++i) {
      const std::string& param = at(params[i]).text;
      const int typ = substitutions.get(parameter_key(params[i]));
      if (typ < 0 && tag == TypeTag::Record) {
        fail("Cannot infer generic argument " + param + " for record " + name);
        return 0;
      }
      arguments[i] = typ < 0 ? fresh_infer_var() : typ;
    }
  }
  const Scope scope = parameter_scope(env, params, arguments);
  for (const TypeId argument : arguments) { require_concrete(argument); }
  for (std::size_t i = 0; i < fields.size(); ++i) {
    const Node& field_node = at(fields[i]);
    const auto expected = annotation(field_node.children[1], scope);
    if (!same(actual[i], expected)) {
      const auto argument = at(args[argument_orders_[active_site_][i]]).children[0];
      current_span_ = at(argument).span;
      has_span_ = true;
      mismatch("Type mismatch for field " + field_node.text + " in record " + name,
               expected, actual[i]);
    }
  }
  return nominal_application(tag, name, arguments);
}

Table Checker::supplied_fields(const std::string& label,
                               const std::vector<NodeId>& fields,
                               const std::vector<NodeId>& args) {
  Table supplied;
  bool named = false;
  bool positional = false;
  for (const NodeId arg_id : args) {
    if (at(arg_id).tag == Tag::NamedArg) {
      named = true;
    } else {
      positional = true;
    }
  }
  if (named && positional) {
    fail("Cannot mix positional and named arguments in " + label);
    return supplied;
  }
  if (args.size() != fields.size()) {
    fail("Wrong number of field initializers for " + label);
    return supplied;
  }
  for (std::size_t i = 0; i < args.size(); ++i) {
    const Node& arg = at(args[i]);
    std::string field_name = at(fields[i]).text;
    if (named) {
      field_name = arg.text;
      if (find_field(fields, field_name) < 0) {
        fail("Unknown field initializer " + field_name + " in " + label);
        return supplied;
      }
    }
    if (named && supplied.get(field_name) >= 0) {
      fail("Duplicate field initializer in " + label + ": " + field_name);
      return supplied;
    }
    supplied.put(field_name, arg.children[0]);
  }
  return supplied;
}

int Checker::find_constructor(const std::string& name) {
  int found = -1;
  for (std::size_t i = 1; i < constructors_.size(); ++i) {
    const Node& ctor = constructors_[static_cast<NodeId>(i)];
    const std::string& owner = at(ctor.children[1]).text;
    if (variants_.get(owner) == ctor.children[1] &&
        (ctor.text == name || ends_with(ctor.text, "__" + name))) {
      if (found >= 0) { return -2; }
      found = static_cast<int>(i);
    }
  }
  return found;
}

std::vector<NodeId> Checker::constructor_fields(int id) const {
  const Node& ctor = constructors_[id];
  return children_of(children_of(ctor.children[0])[0]);
}

TypeId Checker::variant_construct(int id, const std::vector<NodeId>& args,
                                  const Scope& env,
                                  const std::vector<TypeId>& explicit_args) {
  const Node& ctor = constructors_[id];
  const Node& definition = at(ctor.children[1]);
  const TypeId result = construct_nominal(
      definition.tag == Tag::SEnumDef ? TypeTag::EnumDomain : TypeTag::Variant,
      definition.text, constructor_fields(id),
      children_of(definition.children[0]), args, env, explicit_args);
  if (definition.tag == Tag::SEnumDef) {
    return nominal_type(TypeTag::EnumValue, ctor.text);
  }
  return result;
}

TypeId Checker::constructor_value(int id, const Scope& env,
                                  const std::vector<TypeId>& explicit_args) {

  const Node& ctor = constructors_[id];
  if (!enum_owner(ctor.text).empty()) {
    fail(
        "Enum constants are compile-time only; no constructor calls or values");
    return 0;
  }
  const std::vector<NodeId> fields = constructor_fields(id);
  if (fields.empty()) {
    fail("Constructor " + ctor.text + " must be called as " + ctor.text +
         "()");
    return 0;
  }
  const Node& definition = at(ctor.children[1]);
  const std::vector<NodeId> params = children_of(definition.children[0]);
  std::vector<TypeId> arguments = explicit_args;
  if (arguments.empty()) {
    if (needs_constants(params)) {
      fail("Constructor " + ctor.text +
           " requires explicit const generic arguments");
      return 0;
    }
    arguments = scope_arguments(generic_scope(env, params, true), params);
  }
  const Scope scope = parameter_scope(env, params, arguments);
  if (!explicit_args.empty())
    for (const TypeId argument : arguments) { require_concrete(argument); }
  std::vector<TypeId> types;
  for (const NodeId field_id : fields) {
    types.push_back(annotation(at(field_id).children[1], scope));
  }
  types.push_back(nominal_application(
      definition.tag == Tag::SEnumDef ? TypeTag::EnumValue : TypeTag::Variant,
      definition.tag == Tag::SEnumDef ? ctor.text : definition.text,
      arguments));
  return intern(TypeTag::Func, std::move(types));
}

void Checker::variant_definition(NodeId index, const Scope& env) {
  if (env.depth != 0) {
    fail("Variant types are only supported at top level");
    return;
  }
  const auto& node = at(index);
  const auto constructors = children_of(node.children[1]);
  const bool registered = variants_.get(node.text) == index;
  if (!registered) {
    declare_top_level(node.text, env, "variant");
    if (!error_.empty()) return;
    if (node.text == "_" || records_.get(node.text) >= 0 ||
        variants_.get(node.text) >= 0 || traits_.get(node.text) >= 0 ||
        env.alias_defs.get(node.text) >= 0 || !enum_owner(node.text).empty()) {
      fail("Duplicate variant/enum type: " + node.text);
      return;
    }
    Table names;
    for (auto ctor_id : constructors) {
      const auto& ctor = at(ctor_id);
      if (ctor.text == "_" || names.get(ctor.text) >= 0 ||
          find_constructor(ctor.text) >= 0 ||
          (node.tag == Tag::SEnumDef &&
           (ctor.text == node.text || name_taken(ctor.text, env)))) {
        fail("Duplicate constructor name: " + ctor.text);
        return;
      }
      if (ctor.text != node.text)
        declare_top_level(ctor.text, env, "constructor");
      if (!error_.empty()) return;
      names.put(ctor.text, 0);
    }
    variants_.put(node.text, index);
    for (auto ctor_id : constructors)
      constructors_.add(Tag::Constructor, at(ctor_id).text, {ctor_id, index});
  }
  if (registering_variant_headers_) return;
  const auto params = children_of(node.children[0]);
  const auto scope = generic_scope(env, params, true);
  for (auto ctor_id : constructors)
    for (auto field : children_of(at(ctor_id).children[0]))
      declaration_types_[field] =
          annotation_in(at(field).children[1], scope, Table{}, true);
}

// ---------------------------------------------------------------------------
// Declarations and members
// ---------------------------------------------------------------------------

TypeId Checker::union_method_type(TypeId owner, const std::string& name,
                                  const Scope& env) {
  CheckedUnionDispatch dispatch;
  dispatch.site = active_site_;
  dispatch.owner = owner;
  dispatch.name = name;
  dispatch.equality = name == "__eq__" || name == "__ne__";
  const auto alternatives = type(owner).children;
  int supplied = 0;
  for (auto alternative : alternatives) {
    const auto tag = type(alternative).tag;
    const bool scalar = tag == TypeTag::Int || tag == TypeTag::Float ||
                        tag == TypeTag::Double || tag == TypeTag::Bool ||
                        tag == TypeTag::String || tag == TypeTag::Unit;
    const bool explicit_method =
        ((tag == TypeTag::Record || tag == TypeTag::Variant) &&
         method_ids_.get(resolved_member_key(type(alternative).text, name)) >=
             0) ||
        (tag == TypeTag::Trait && traits_.get(type(alternative).text) >= 0 &&
         find_field(
             children_of(at(traits_.get(type(alternative).text)).children[1]),
             name) >= 0);
    if (dispatch.equality && (scalar || !explicit_method)) {
      supplied += scalar;
      CheckedMember method{
          active_site_, alternative, name, function_type({alternative}, kBool),
          -1,           -1,          name};
      method.parameter_count = 1;
      dispatch.cases.push_back({std::move(method), true});
      continue;
    }
    const auto count = members_.size();
    const auto signature = method_type(alternative, name, env);
    if (!error_.empty()) return 0;
    if (signature <= 0 || members_.size() != count + 1) {
      fail("Missing union method: " + name);
      return 0;
    }
    auto method = members_.back();
    if (method.parameter_count < 0 && type(signature).tag == TypeTag::Func)
      method.parameter_count =
          static_cast<int>(type(signature).children.size()) - 1;
    members_.pop_back();
    dispatch.cases.push_back({std::move(method), false});
    ++supplied;
  }
  if (dispatch.equality && supplied != 0 &&
      supplied != static_cast<int>(alternatives.size())) {
    fail("Union equality method is missing on some members: " + name);
    return 0;
  }
  dispatch.identity_only = dispatch.equality && supplied == 0;
  for (const auto& entry : dispatch.cases) {
    const auto& method = entry.method;
    const auto signature = type(method.type);
    if (signature.tag != TypeTag::Func || signature.children.empty() ||
        method.parameter_count < 0 ||
        method.parameter_count >
            static_cast<int>(signature.children.size()) - 1) {
      fail("Unsupported union method calling convention: " + name);
      return 0;
    }
    auto normalized = signature.children;
    std::vector<bool> self;
    for (std::size_t i = 0; i + 1 < normalized.size(); ++i) {
      self.push_back(equivalent(normalized[i], method.owner));
      if (self.back() &&
          i >= static_cast<std::size_t>(method.parameter_count)) {
        fail("Union method cannot expose Self inside a returned function: " +
             name);
        return 0;
      }
      if (self.back()) normalized[i] = owner;
    }
    const bool self_result =
        !dispatch.equality && equivalent(normalized.back(), method.owner);
    if (self_result &&
        method.parameter_count != static_cast<int>(normalized.size()) - 1) {
      fail("Union method cannot expose Self inside a returned function: " +
           name);
      return 0;
    }
    if (self_result) normalized.back() = owner;
    const auto result = normalized.back();
    normalized.pop_back();
    const auto common = function_type(normalized, result);
    if (dispatch.signature <= 0) {
      dispatch.signature = common;
      dispatch.parameter_count = method.parameter_count;
      dispatch.self_parameters = self;
      dispatch.self_result = self_result;
    } else if (!equivalent(dispatch.signature, common) ||
               dispatch.self_parameters != self ||
               dispatch.self_result != self_result ||
               dispatch.parameter_count != method.parameter_count) {
      fail("Union method signatures disagree after Self normalization: " +
           name);
      return 0;
    }
  }
  dispatch.shared_dispatch =
      !dispatch.identity_only &&
      std::none_of(dispatch.self_parameters.begin(),
                   dispatch.self_parameters.end(),
                   [](bool self) { return self; }) &&
      std::all_of(
          dispatch.cases.begin(), dispatch.cases.end(), [&](const auto& entry) {
            return !entry.builtin && entry.method.dispatch ==
                                         dispatch.cases.front().method.dispatch;
          });
  if (!dispatch.identity_only && !dispatch.shared_dispatch)
    for (const auto& entry : dispatch.cases)
      if (!pattern_type_testable(types_, declarations_, entry.method.owner)) {
        fail("Union method receiver cannot be reliably distinguished: " + name);
        return 0;
      }
  if (dispatch.equality &&
      (dispatch.parameter_count != 1 ||
       type(dispatch.signature).children.back() != kBool)) {
    fail("Union equality method must accept one argument and return Bool: " +
         name);
    return 0;
  }
  const auto index = static_cast<int>(union_dispatches_.size());
  const auto result = dispatch.signature;
  CheckedMember member{active_site_, owner, name, result, -1, -1, name};
  member.parameter_count = dispatch.parameter_count;
  member.union_dispatch = index;
  members_.push_back(std::move(member));
  union_dispatches_.push_back(std::move(dispatch));
  return result;
}

TypeId Checker::method_type(TypeId owner, const std::string& name, const Scope& env) {
  if (type(owner).tag == TypeTag::Union)
    return union_method_type(owner, name, env);
  const auto result = method_type_impl(owner, name, env);
  if (active_site_ >= 0 && error_.empty()) {
    NodeId declaration = -1;
    const auto id =
        method_ids_.get(resolved_member_key(type(owner).text, name));
    if (id >= 0)
      declaration = methods_[id].children[0];
    TypeId interface = type(owner).tag == TypeTag::Trait ? owner
                       : type(owner).tag == TypeTag::TypeParam
                           ? env.bounds.get(decimal(owner))
                           : kNoType;
    const auto split = name.rfind("::");
    const auto plain =
        split == std::string::npos ? name : name.substr(split + 2);
    if (interface > 0 && type(interface).tag == TypeTag::Trait) {
      const auto trait = traits_.get(type(interface).text);
      if (trait >= 0)
        declaration = find_field(children_of(at(trait).children[1]), plain);
    }
    const auto dispatch = name.compare(0, 7, "@trait:") == 0 ? name
                          : interface > 0
                              ? trait_dispatch(type(interface).text, name)
                              : name;
    CheckedMember checked{active_site_, owner, name,    result,
                          declaration,  -1,    dispatch};
    if (declaration >= 0)
      checked.parameter_count =
          static_cast<int>(children_of(at(declaration).children[0]).size()) - 1;
    else if (type(owner).tag == TypeTag::Array ||
             type(owner).tag == TypeTag::Iterator)
      checked.parameter_count = 0;
    members_.push_back(std::move(checked));
  }
  return result;
}

TypeId Checker::method_type_impl(TypeId owner, const std::string& name,
                            const Scope& env) {
  if (!error_.empty() || owner == 0) { return 0; }
  const Type& typ = type(owner);
  if (typ.tag == TypeTag::TypeParam) {
    const TypeId bound = env.bounds.get(decimal(owner));
    if (bound >= 0 && type(bound).tag == TypeTag::Trait) {
      const auto split = name.rfind("::");
      return trait_method_type(
          bound, split == std::string::npos ? name : name.substr(split + 2),
          env, owner);
    }
    fail("Type parameter has no bound providing method: " + name);
    return 0;
  }
  if (typ.tag == TypeTag::Tensor) {
    return tensor_method(owner, name);
  }
  if (typ.tag == TypeTag::Array && name == "length") {
    return function_type({}, kInt);
  }
  if (typ.tag == TypeTag::Array && name == "iter") {
    return function_type({}, intern(TypeTag::Iterator, typ.children));
  }
  if (typ.tag == TypeTag::Iterator && name == "has_next") {
    return function_type({}, kBool);
  }
  if (typ.tag == TypeTag::Iterator && name == "next") {
    return function_type({}, typ.children.empty() ? 0 : typ.children[0]);
  }
  if (typ.tag == TypeTag::Trait) {
    const auto split = name.rfind("::");
    return trait_method_type(
        owner, split == std::string::npos ? name : name.substr(split + 2), env);
  }
  if (typ.tag != TypeTag::Record && typ.tag != TypeTag::Variant) {
    fail("Unknown field or method: " + name);
    return 0;
  }
  const int id = method_ids_.get(resolved_member_key(typ.text, name));
  if (id == -2) {
    fail("Ambiguous method " + name + " on record " + typ.text +
         "; qualify the receiver with a trait");
    return 0;
  }
  if (id < 0) {
    fail("Unknown method " + name + " on record " + typ.text);
    return 0;
  }
  const Node& method = at(methods_[id].children[0]);
  const std::vector<NodeId> params = children_of(method.children[0]);
  const std::vector<NodeId> impl_params = children_of(methods_[id].children[1]);
  const Scope s =
      method_scope(parameter_scope(env, impl_params, typ.children), owner);
  if (params.empty()) {
    fail("Method " + name + " on record " + typ.text +
         " must declare self parameter");
    return 0;
  }
  std::vector<TypeId> children(params.size());
  if (annotation(at(params[0]).children[1], s) != owner) {
    fail("Method " + name + " on record " + typ.text +
         " must use Self as first parameter");
    return 0;
  }
  for (std::size_t i = 1; i < params.size(); ++i) {
    children[i - 1] = annotation(at(params[i]).children[1], s);
  }
  TypeId result = kUnit;
  const Node& result_annotation = at(method.children[1]);
  if (result_annotation.tag == Tag::Some) {
    result = annotation(result_annotation.children[0], s);
  }
  if (params.size() == 1) {
    children[0] = result;
  } else {
    children.back() = result;
  }
  return intern(TypeTag::Func, std::move(children));
}

TypeId Checker::protocol(TypeId owner, const std::string& name,
                         const Scope& env) {
  const TypeId typ = method_type(owner, name, env);
  const Type& method = type(typ);
  if (method.tag != TypeTag::Func || method.children.size() != 1) {
    fail("Method " + name +
         " must not require explicit arguments in for loop protocol");
    return 0;
  }
  return method.children[0];
}

void Checker::record_definition(NodeId index, const Scope& env) {
  if (env.depth != 0) {
    fail("Records are only supported at top level");
    return;
  }
  const Node& node = at(index);
  const bool header_registered =
      std::find(record_headers_.begin(), record_headers_.end(), index) !=
      record_headers_.end();
  if (!header_registered) declare_top_level(node.text, env, "record");
  if (!error_.empty()) { return; }
  if (enum_name(node.text) || !enum_owner(node.text).empty()) {
    fail("Cannot redefine enum type: " + node.text);
    return;
  }
  const std::vector<NodeId> params = children_of(node.children[0]);
  const Scope validation = generic_scope(env, params, true);
  const std::vector<NodeId> fields = children_of(node.children[1]);
  Table names;
  for (std::size_t i = 0; i < fields.size(); ++i) {
    const Node& field_node = at(fields[i]);
    if (names.get(field_node.text) >= 0) {
      fail("Duplicate field in record " + node.text + ": " + field_node.text);
    }
    names.put(field_node.text, static_cast<int>(i));
    const Node& field_type_node = at(field_node.children[1]);
    if (field_type_node.tag == Tag::TNamedType &&
        field_type_node.text == node.text) {
      fail("Record cannot contain itself directly: " + node.text);
    }
    if (field_type_node.tag == Tag::TAppliedType &&
        field_type_node.text == node.text) {
      fail("Record cannot contain itself directly: " + node.text);
    }
    const TypeId field_id =
        annotation_in(field_node.children[1], validation, Table(), true);
    declaration_types_[fields[i]] = field_id;
  }
  if (error_.empty()) { records_.put(node.text, index); }
}

void Checker::implementation(NodeId index, const Scope& env) {
  const Node& node = at(index);
  if (enum_name(node.text) || !enum_owner(node.text).empty()) {
    unavailable("enum method implementations");
    return;
  }
  if (env.depth != 0) {
    fail("Implementations are only supported at top level");
    return;
  }
  if (records_.get(node.text) < 0 && variants_.get(node.text) < 0) {
    fail("Unbound type: " + node.text);
    return;
  }
  const Node& definition_node = at(definition(node.text));
  const std::vector<NodeId> impl_params = children_of(node.children[0]);
  if (children_of(definition_node.children[0]).size() != impl_params.size()) {
    fail("Wrong number of implementation type parameters: " + node.text);
    return;
  }
  const Scope scope = generic_scope(env, impl_params, true);
  const std::vector<TypeId> arguments = scope_arguments(scope, impl_params);
  const TypeId owner = owner_type(node.text, arguments);
  implementation_targets_[index] = owner;
  parameter_scope(scope, children_of(definition_node.children[0]), arguments);
  if (!error_.empty()) { return; }
  const Scope signature_scope = method_scope(scope, owner);
  const std::vector<NodeId> methods = children_of(node.children[1]);
  for (const NodeId method_id : methods) {
    const Node& method = at(method_id);
    const std::string key = node.text + "\n" + method.text;
    if (method_ids_.get(key) >= 0) {
      fail("Duplicate method in implementation for " + node.text + ": " +
           method.text);
      return;
    }
    const std::vector<NodeId> params = children_of(method.children[0]);
    if (params.empty()) {
      fail("Method " + method.text + " must declare self parameter");
      return;
    }
    const Node& receiver = at(at(params[0]).children[1]);
    bool valid_receiver =
        receiver.tag == Tag::TNamedType && receiver.text == "Self";
    if (impl_params.empty() && receiver.tag == Tag::TNamedType &&
        receiver.text == node.text) {
      valid_receiver = true;
    }
    if (!impl_params.empty() && receiver.tag == Tag::TAppliedType &&
        receiver.text == node.text) {
      const std::vector<NodeId> args = children_of(receiver.children[0]);
      valid_receiver = args.size() == impl_params.size();
      if (valid_receiver) {
        for (std::size_t j = 0; j < args.size(); ++j) {
          const Node& arg = at(args[j]);
          const Node& value = at(arg.children[0]);

          Tag expected_tag = Tag::TNamedType;
          Tag expected_arg = Tag::TypeArg;
          if (at(impl_params[j]).tag == Tag::IntParam) {
            expected_tag = Tag::ConstName;
            expected_arg = Tag::ConstArg;
          }
          if (at(impl_params[j]).tag == Tag::IntPackParam) {
            expected_tag = Tag::ConstPack;
            expected_arg = Tag::ConstArg;
          }
          if (arg.tag != expected_arg || value.tag != expected_tag ||
              value.text != at(impl_params[j]).text) {
            valid_receiver = false;
          }
        }
      }
    }
    if (!valid_receiver ||
        annotation(at(params[0]).children[1], signature_scope) != owner) {
      fail("Method " + method.text + " on record " + node.text +
           " must use Self as first parameter");
      return;
    }
    std::vector<TypeId> signature;
    for (const auto param : params) signature.push_back(annotation(at(param).children[1], signature_scope));
    const Node& result = at(method.children[1]);
    const auto output = result.tag == Tag::Some ? annotation(result.children[0], signature_scope) : kUnit;
    declaration_types_[method_id] = function_type(signature, output);
    method_ids_.put(
        key, static_cast<int>(methods_.add(Tag::Method, node.text,
                                           {method_id, node.children[0]})));
  }
}

void Checker::validate_methods(const Scope& env) {
  checking_method_ = true;
  const bool previous_symbolic = symbolic_types_;
  symbolic_types_ = true;
  for (std::size_t i = static_cast<std::size_t>(method_start_);
       i < methods_.size(); ++i) {
    if (!error_.empty()) { break; }
    const Node& method = methods_[static_cast<NodeId>(i)];
    const std::vector<NodeId> params = children_of(method.children[1]);
    prepare_parameters(params);
    std::vector<TypeId> arguments;
    for (const NodeId param_id : params) {
      arguments.push_back(parameter_type(param_id));
    }
    const NodeId method_node = method.children[0];
    if (at(method_node).children.size() > 2 &&
        at(at(method_node).children[2]).tag == Tag::None) {
      continue;
    }
    const TypeId owner = owner_type(method.text, arguments);
    const Scope scope = method_scope(generic_scope(env, params, true), owner);
    define_named(method_node, scope, false,
                 "<method:" + method.text + "." + at(method_node).text + ">");
  }
  checking_method_ = false;
  symbolic_types_ = previous_symbolic;
}

bool Checker::contains_self(NodeId index) const {
  const Node& node = at(index);
  if (node.tag == Tag::TNamedType && node.text == "Self") { return true; }
  for (const NodeId child : node.children) {
    if (contains_self(child)) { return true; }
  }
  return false;
}

void Checker::trait_definition(NodeId index, const Scope& env) {
  if (env.depth != 0) {
    fail("Traits are only supported at top level");
    return;
  }
  const Node& node = at(index);
  if (traits_.get(node.text) != index)
    declare_top_level(node.text, env, "trait");
  if (!error_.empty()) { return; }
  if (enum_name(node.text) || !enum_owner(node.text).empty()) {
    fail("Cannot redefine enum type: " + node.text);
    return;
  }
  Scope scope = generic_scope(env, children_of(node.children[0]), true);
  scope.aliases.put("Self", nominal_type(TypeTag::Self, node.text));
  // Signatures may explicitly name their own trait independently of Self.
  traits_.put(node.text, index);
  const std::vector<NodeId> methods = children_of(node.children[1]);
  Table names;
  for (std::size_t i = 0; i < methods.size(); ++i) {
    const Node& method = at(methods[i]);
    const std::vector<NodeId> params = children_of(method.children[0]);
    if (names.get(method.text) >= 0) {
      fail("Duplicate trait method: " + method.text);
    }
    names.put(method.text, static_cast<int>(i));
    if (params.empty()) {
      fail("Trait method must declare self: " + method.text);
      return;
    }
    const Node& receiver = at(at(params[0]).children[1]);
    if (receiver.tag != Tag::TNamedType || receiver.text != "Self") {
      fail("Trait method must use Self as first parameter");
    }
    std::vector<TypeId> signature;
    for (const NodeId param_id : params) {
      signature.push_back(annotation_in(at(param_id).children[1], scope, Table(), true));
    }
    const Node& result = at(method.children[1]);
    const auto output = result.tag == Tag::Some
        ? annotation_in(result.children[0], scope, Table(), true) : kUnit;
    declaration_types_[methods[i]] = function_type(signature, output);
  }
  if (error_.empty()) { traits_.put(node.text, index); }
}

TypeId Checker::trait_method_type(TypeId owner, const std::string &name,
                                  const Scope &env, TypeId receiver) {
  const Type& typ = type(owner);
  const Node& definition = at(traits_.get(typ.text));
  const NodeId id = find_field(children_of(definition.children[1]), name);
  if (id < 0) {
    fail("Unknown method " + name + " on trait " + typ.text);
    return 0;
  }
  const Node& method = at(id);
  const std::vector<NodeId> params = children_of(method.children[0]);
  for (std::size_t i = 1; i < params.size(); ++i) {
    if (receiver < 0 && contains_self(at(params[i]).children[1])) {
      fail("Trait method is not object safe: " + name);
      return 0;
    }
  }
  const Node& result_annotation = at(method.children[1]);
  if (result_annotation.tag == Tag::Some) {
    const Node& result = at(result_annotation.children[0]);
    if (receiver < 0 && contains_self(result_annotation.children[0]) &&
        (result.tag != Tag::TNamedType || result.text != "Self")) {
      fail("Trait method is not object safe: " + name);
      return 0;
    }
  }
  const Scope scope = method_scope(
      parameter_scope(env, children_of(definition.children[0]), typ.children),
      receiver < 0 ? owner : receiver);
  std::vector<TypeId> types(params.size());
  for (std::size_t i = 1; i < params.size(); ++i) {
    types[i - 1] = annotation(at(params[i]).children[1], scope);
  }
  if (!types.empty()) { types.back() = kUnit; }
  if (result_annotation.tag == Tag::Some && !types.empty()) {
    types.back() = annotation(result_annotation.children[0], scope);
  }
  return intern(TypeTag::Func, std::move(types));
}

void Checker::trait_implementation(NodeId index, const Scope& env) {
  if (env.depth != 0) {
    fail("Implementations are only supported at top level");
    return;
  }
  const Node& node = at(index);
  const int trait_id = traits_.get(node.text);
  if (trait_id < 0) {
    fail("Unknown trait: " + node.text);
    return;
  }
  const std::string& name = at(node.children[1]).text;
  if (enum_name(name) || !enum_owner(name).empty()) {
    unavailable("enum trait implementations");
    return;
  }
  const int nominal_id = definition(name);
  if (nominal_id < 0) { return; }
  const Node& definition_node = at(nominal_id);
  const std::vector<NodeId> impl_params = children_of(node.children[2]);
  if (children_of(definition_node.children[0]).size() != impl_params.size()) {
    fail("Wrong number of implementation type parameters: " + name);
    return;
  }
  for (const auto param : impl_params) {
    const auto &binder = at(param);
    const auto &fresh = binder.text;
    if (env.aliases.get(fresh) >= 0 || env.alias_defs.get(fresh) >= 0 ||
        records_.get(fresh) >= 0 || variants_.get(fresh) >= 0 ||
        traits_.get(fresh) >= 0 || enum_name(fresh) ||
        !enum_owner(fresh).empty() || fresh == "Int" || fresh == "Float" ||
        fresh == "Double" || fresh == "Bool" || fresh == "String" ||
        fresh == "Unit" || fresh == "Array" || fresh == "Tensor" ||
        fresh == "Self") {
      fail("Implementation parameters must be fresh binders; specialization is "
           "unsupported: " +
           fresh);
      return;
    }
  }
  const Scope scope = generic_scope(env, impl_params, true);
  const std::vector<TypeId> arguments = scope_arguments(scope, impl_params);
  const TypeId owner = owner_type(name, arguments);
  implementation_targets_[index] = owner;
  for (std::size_t i = 1; i < trait_impls_.size(); ++i) {
    const Node& previous = trait_impls_[static_cast<NodeId>(i)];
    if (previous.text == node.text &&
        equivalent(previous.children[0], owner)) {
      fail("Duplicate trait implementation for " + name + ": " + node.text);
      return;
    }
  }
  parameter_scope(scope, children_of(definition_node.children[0]), arguments);
  if (!error_.empty()) { return; }
  const Scope actual_scope = method_scope(scope, owner);
  const std::vector<TypeId> trait_args =
      type_arguments(node.children[0], scope, Table(), false);
  implementation_traits_[index] = nominal_application(TypeTag::Trait, node.text, trait_args);
  const Node& trait_definition_node = at(trait_id);
  const Scope expected_scope = method_scope(
      parameter_scope(env, children_of(trait_definition_node.children[0]),
                      trait_args),
      owner);
  if (!error_.empty())
    return;
  const auto target_scope = parameter_scope(
      scope, children_of(definition_node.children[0]), arguments, false);
  if (!error_.empty())
    return;
  for (std::size_t i = 0; i < impl_params.size(); ++i) {
    const auto &declared = at(children_of(definition_node.children[0])[i]);
    const auto &supplied = at(impl_params[i]);
    if (declared.tag != supplied.tag) {
      fail("Implementation parameter kind must match the target declaration");
      return;
    }
    const auto original = declared.children.empty() ? kNoType
                          : declared.tag == Tag::EnumParam
                              ? enum_bound(declared.children[0], target_scope)
                              : annotation(declared.children[0], target_scope);
    const auto actual = supplied.children.empty() ? kNoType
                        : supplied.tag == Tag::EnumParam
                            ? enum_bound(supplied.children[0], scope)
                            : annotation(supplied.children[0], scope);
    if ((original < 0) != (actual < 0) ||
        (original >= 0 && !equal_type(original, actual))) {
      fail("Implementation bounds must match the target declaration; "
           "constrained specialization is unsupported");
      return;
    }
  }
  auto contracts = declarations_;
  for (auto &d : contracts) {
    const auto type = declaration_types_.find(d.node);
    if (type != declaration_types_.end())
      d.type = type->second;
    const auto bound = generic_bounds_.find(d.node);
    if (bound != generic_bounds_.end())
      d.bound = bound->second;
  }
  contracts.erase(
      std::remove_if(contracts.begin(), contracts.end(),
                     [&](auto &d) {
                       if (d.kind != Tag::STraitImplementDef)
                         return false;
                       const auto target = implementation_targets_.find(d.node);
                       const auto interface =
                           implementation_traits_.find(d.node);
                       if (target != implementation_targets_.end())
                         d.target = target->second;
                       if (interface != implementation_traits_.end())
                         d.trait = interface->second;
                       return d.target < 0 || d.trait < 0;
                     }),
      contracts.end());
  try {
    check_coherence(types_, contracts);
  } catch (const std::exception &e) {
    fail(e.what());
    return;
  }
  const std::vector<NodeId> methods = children_of(node.children[3]);
  const std::vector<NodeId> declarations =
      children_of(trait_definition_node.children[1]);
  Table names;
  for (std::size_t i = 0; i < methods.size(); ++i) {
    const Node& method = at(methods[i]);
    const NodeId declaration_id = find_field(declarations, method.text);
    if (declaration_id < 0) {
      fail("Method not declared by trait: " + method.text);
      return;
    }
    const std::string key = node.text + "\n" + name + "\n" + method.text;
    if (names.get(method.text) >= 0 || method_ids_.get(key) >= 0) {
      fail("Duplicate implementation method: " + method.text);
      return;
    }
    names.put(method.text, static_cast<int>(i));
    const Node& declaration = at(declaration_id);
    const std::vector<NodeId> params = children_of(method.children[0]);
    const std::vector<NodeId> expected = children_of(declaration.children[0]);
    if (params.size() != expected.size()) {
      fail("Trait method signature mismatch: " + method.text);
      return;
    }
    for (std::size_t j = 0; j < params.size(); ++j) {
      const Node& a = at(params[j]);
      const Node& b = at(expected[j]);
      if (at(a.children[0]).tag != at(b.children[0]).tag ||
          !equivalent(annotation(a.children[1], actual_scope),
                      annotation(b.children[1], expected_scope))) {
        fail("Trait method signature mismatch: " + method.text);
      }
    }
    TypeId actual_result = kUnit;
    TypeId expected_result = kUnit;
    const Node& a = at(method.children[1]);
    const Node& b = at(declaration.children[1]);
    if (a.tag == Tag::Some) {
      actual_result = annotation(a.children[0], actual_scope);
    }
    if (b.tag == Tag::Some) {
      expected_result = annotation(b.children[0], expected_scope);
    }
    if (!equivalent(actual_result, expected_result)) {
      mismatch("Trait method return type mismatch: " + method.text, expected_result, actual_result);
    }
    std::vector<TypeId> signature;
    for (const auto param : params) signature.push_back(annotation(at(param).children[1], actual_scope));
    declaration_types_[methods[i]] = function_type(signature, actual_result);
    const int method_id = static_cast<int>(
        methods_.add(Tag::Method, name, {methods[i], node.children[2]}));
    method_ids_.put(key, method_id);
    const std::string dispatch_key = name + "\n" + method.text;
    const int dispatch_id = method_ids_.get(dispatch_key);
    if (dispatch_id < 0) {
      method_ids_.put(dispatch_key, method_id);
    } else if (dispatch_id != method_id) {
      // A concrete receiver cannot select between two trait methods with the
      // same name. Trait-typed receivers remain unambiguous through the
      // trait-specific key above.
      method_ids_.put(dispatch_key, -2);
    }
  }
  for (const NodeId declaration_id : declarations) {
    if (names.get(at(declaration_id).text) < 0) {
      fail("Missing trait method: " + at(declaration_id).text);
    }
  }
  trait_impls_.add(Tag::Name, node.text,
                   {owner, nominal_application(TypeTag::Trait, node.text,
                                               trait_args)});
}

bool Checker::tensor_domain(TypeId id) const {
  if (id <= 0)
    return false;
  auto declaration_id = type(id).declaration;
  if (type(id).tag == TypeTag::EnumValue) {
    const auto member = std::find_if(
        declarations_.begin(), declarations_.end(), [&](const auto &d) {
          return d.id == declaration_id && d.kind == Tag::Constructor;
        });
    if (member == declarations_.end())
      return false;
    declaration_id = member->owner;
  } else if (type(id).tag != TypeTag::EnumDomain)
    return false;
  const std::string origin = "module:10:std.tensor/";
  for (const auto &declaration : declarations_)
    if (declaration.id == declaration_id && declaration.kind == Tag::SEnumDef &&
        (declaration.name == "DType" ||
         declaration.name == "__mod_std__tensor__DType" ||
         declaration.name == "@std.tensor::DType") &&
        declaration.key.compare(0, origin.size(), origin) == 0)
      return true;
  return false;
}

TypeId Checker::tensor_type(const std::vector<TypeId>& arguments,
                             bool symbolic) {
  if (arguments.empty()) {
    fail("Tensor requires a dtype constant");
    return 0;
  }
  const Type& dtype = type(arguments[0]);
  bool valid = dtype.tag == TypeTag::EnumValue && tensor_domain(arguments[0]) &&
               tensor_scalar(dtype.text) > 0;
  if (symbolic && dtype.tag == TypeTag::ConstParam) {
    const auto valid_range = [&](TypeId bound) {
      if (bound < 0)
        return false;
      const auto &range = type(bound);
      if (range.tag == TypeTag::EnumDomain)
        return tensor_domain(bound);
      if (range.tag != TypeTag::EnumSet || range.children.empty())
        return false;
      for (const auto value : range.children) {
        const auto &member = type(value);
        if (member.tag != TypeTag::EnumValue || !tensor_domain(value))
          return false;
      }
      return true;
    };
    for (std::size_t i = 0; i < parameter_types_.keys.size(); ++i)
      if (parameter_types_.values[i] == arguments[0]) {
        const auto parameter = std::stoi(parameter_types_.keys[i]);
        const auto bound = generic_bounds_.find(parameter);
        if (at(parameter).tag == Tag::EnumParam &&
            bound != generic_bounds_.end())
          valid = valid_range(bound->second);
      }
    for (const auto &declaration : declarations_)
      if (declaration.kind == Tag::EnumParam && declaration.type > 0) {
        const auto &parameter = type(declaration.type);
        if (parameter.binder != dtype.binder ||
            parameter.parameter_index != dtype.parameter_index)
          continue;
        auto bound = declaration.bound;
        const auto found = generic_bounds_.find(declaration.node);
        if (found != generic_bounds_.end())
          bound = found->second;
        valid = valid_range(bound);
      }
  }
  if (!valid) {
    fail("Tensor dtype must be a std.tensor.DType constant");
    return 0;
  }
  std::vector<TypeId> values(arguments.size(), 0);
  values[0] = arguments[0];
  for (std::size_t i = 1; i < arguments.size(); ++i) {
    values[i] = arguments[i];
    if (values[i] == 0) { values[i] = intern(TypeTag::DynDim, {}); }
    const Type& dim = type(values[i]);
    if (dim.tag == TypeTag::ConstInt) {
      if (integer_text(dim.text) < 0) {
        fail("Tensor dimensions must be nonnegative");
      }
    } else if (dim.tag != TypeTag::DynDim &&
               !(symbolic && (dim.tag == TypeTag::ConstParam ||
                              dim.tag == TypeTag::ConstPack ||
                              dim.tag == TypeTag::ConstExpr))) {
      fail("Tensor dimensions must be Int constants or _");
    }
  }
  return intern(TypeTag::Tensor, std::move(values));
}

TypeId Checker::tensor_method(TypeId owner, const std::string& name) {
  const Type& typ = type(owner);
  const std::vector<TypeId> arguments = typ.children;
  if (arguments.empty()) { return 0; }
  const int scalar = tensor_scalar(type(arguments[0]).text);
  if (scalar == 0) {
    fail("Tensor element access requires an instantiated dtype");
    return 0;
  }
  for (std::size_t i = 1; i < arguments.size(); ++i) {
    if (type(arguments[i]).tag == TypeTag::ConstPack) {
      fail("Tensor method requires a known rank");
      return 0;
    }
  }
  if (name == "get" || name == "set") {
    std::size_t count = arguments.size() - 1;
    if (name == "set") { count += 1; }
    std::vector<TypeId> inputs(count, kInt);
    TypeId result = scalar;
    if (name == "set") {
      inputs[count - 1] = scalar;
      result = kUnit;
    }
    return function_type(inputs, result);
  }
  if (name == "rank" || name == "size") {
    return function_type({}, kInt);
  }
  if (name == "shape") {
    return function_type({}, intern(TypeTag::Array, {kInt}));
  }
  if (name == "dtype")
    return function_type({}, kString);
  if (name == "clone") { return function_type({}, owner); }
  if (name == "sum" || name == "mean") {
    if (scalar != 2 && scalar != 3) {
      fail("Tensor reduction requires F32 or F64");
      return 0;
    }
    return function_type({}, intern(TypeTag::Tensor, {arguments[0]}));
  }
  if (name == "cross_entropy_tensor") {
    if ((scalar != 2 && scalar != 3) || arguments.size() != 3) {
      fail("Tensor cross_entropy_tensor requires a rank 2 F32/F64 Tensor");
      return 0;
    }
    const TypeId f64 =
        nominal_type(TypeTag::EnumValue, "__mod_std__tensor__F64");
    return function_type({intern(TypeTag::Array, {kInt})},
                         intern(TypeTag::Tensor, {f64}));
  }
  if (name == "to_array") {
    return function_type({}, intern(TypeTag::Array, {scalar}));
  }
  if (name == "transpose") {
    std::vector<TypeId> reversed(arguments.size(), 0);
    reversed[0] = arguments[0];
    for (std::size_t i = 1; i < arguments.size(); ++i) {
      reversed[i] = arguments[arguments.size() - i];
    }
    return function_type({}, intern(TypeTag::Tensor, std::move(reversed)));
  }
  const TypeId dynamic = intern(TypeTag::DynDim, {});
  const TypeId vector = intern(TypeTag::Tensor, {arguments[0], dynamic});
  std::vector<TypeId> flexible(arguments.size(), dynamic);
  flexible[0] = arguments[0];
  const TypeId same_rank = intern(TypeTag::Tensor, std::move(flexible));
  if (name == "slice_rows" || name == "gather_rows" || name == "set_row") {
    if (arguments.size() != 3) {
      fail("Tensor row operation requires rank 2");
      return 0;
    }
    const TypeId rows = intern(TypeTag::Tensor,
                               {arguments[0], dynamic, arguments[2]});
    if (name == "slice_rows") { return function_type({kInt, kInt}, rows); }
    if (name == "gather_rows") {
      return function_type({intern(TypeTag::Array, {kInt})}, rows);
    }
    return function_type({kInt, intern(TypeTag::Array, {scalar})}, kUnit);
  }
  if (name == "matmul" || name == "add_bias" || name == "sum_rows" ||
      name == "sigmoid" || name == "sigmoid_backward" || name == "softmax" ||
      name == "cross_entropy" || name == "softmax_gradient" ||
      name == "correct_count" || name == "sgd_step" ||
      name == "fill_uniform" || name == "fill_normal") {
    if (scalar != 2 && scalar != 3) {
      fail("Tensor numeric operation requires F32 or F64");
      return 0;
    }
    if (name == "sigmoid") { return function_type({}, owner); }
    if (name == "sigmoid_backward") {
      return function_type({same_rank}, owner);
    }
    if (name == "sgd_step") {
      return function_type({same_rank, same_rank, kDouble, kDouble}, kUnit);
    }
    if (name == "fill_uniform" || name == "fill_normal") {
      return function_type({kInt, kDouble, kDouble}, kUnit);
    }
    if (arguments.size() != 3) {
      fail("Tensor matrix operation requires rank 2");
      return 0;
    }
    if (name == "matmul") { return defer_matmul(owner); }
    if (name == "add_bias") { return function_type({vector}, owner); }
    if (name == "sum_rows") {
      return function_type(
          {}, intern(TypeTag::Tensor, {arguments[0], arguments[2]}));
    }
    if (name == "softmax") { return function_type({}, owner); }
    TypeId result = owner;
    if (name == "cross_entropy") { result = kDouble; }
    if (name == "correct_count") { result = kInt; }
    return function_type({intern(TypeTag::Array, {kInt})}, result);
  }
  fail("Unknown Tensor method: " + name);
  return 0;
}

TypeId Checker::tensor_signature(const std::string& name,
                                 const std::vector<TypeId>& supplied) {
  const TypeId result = tensor_type(supplied, false);
  if (!error_.empty()) { return 0; }
  const std::vector<TypeId> arguments = type(result).children;
  const int mode = tensor_intrinsic(name);
  std::vector<TypeId> inputs;
  if (mode >= 6 && mode <= 8) {
    const int scalar = tensor_scalar(type(arguments[0]).text);
    if (scalar != 2 && scalar != 3) {
      fail("Tensor random initialization requires F32 or F64");
      return 0;
    }
    if (mode == 8 && arguments.size() != 3) {
      fail("Tensor Xavier initialization requires rank 2");
      return 0;
    }
    inputs.push_back(kInt);
  }
  if (mode == 2) {
    inputs.push_back(tensor_scalar(type(arguments[0]).text));
  }
  if (mode == 3) {
    inputs.push_back(
        intern(TypeTag::Array, {tensor_scalar(type(arguments[0]).text)}));
  }
  if (mode == 4 || mode == 5) {
    inputs.push_back(intern(TypeTag::TensorInput, {arguments[0]}));
  }
  bool dynamic = false;
  for (std::size_t i = 1; i < arguments.size(); ++i) {
    if (type(arguments[i]).tag == TypeTag::DynDim) { dynamic = true; }
  }
  if (dynamic || mode == 9) {
    inputs.push_back(intern(TypeTag::Array, {kInt}));
  }
  return function_type(inputs, result);
}

TypeId Checker::defer_matmul(TypeId owner) {
  const std::vector<TypeId> arguments = type(owner).children;
  std::vector<NodeId> params = {
      add_node(Tag::IntParam, "@matmul:K", {}),
      add_node(Tag::IntParam, "@matmul:N", {})};
  prepare_parameters(params);
  const TypeId k = parameter_type(params[0]);
  const TypeId n = parameter_type(params[1]);
  const TypeId input = intern(TypeTag::Tensor, {arguments[0], k, n});
  const TypeId output =
      intern(TypeTag::Tensor, {arguments[0], arguments[1], n});
  Deferred item;
  item.definition = -1;
  item.origin = -1;
  item.signature = function_type({input}, output);
  item.params = std::move(params);
  item.scope = root_scope();
  item.owner = owner;
  item.done = false;
  return defer_session(std::move(item));
}

TypeId Checker::tensor_add_type(TypeId left, TypeId right) {
  const Type& a = type(left);
  const Type& b = type(right);
  const auto is_scalar = [](TypeTag tag) {
    return tag == TypeTag::Int || tag == TypeTag::Float ||
           tag == TypeTag::Double;
  };
  if (a.tag == TypeTag::Tensor && is_scalar(b.tag)) return left;
  if (b.tag == TypeTag::Tensor && is_scalar(a.tag)) return right;
  if (a.tag != TypeTag::Tensor || b.tag != TypeTag::Tensor) {
    fail("Tensor addition requires Tensor operands or a scalar broadcast");
    return 0;
  }
  if (!equivalent(a.children[0], b.children[0])) {
    mismatch("Tensor addition dtype mismatch", a.children[0], b.children[0]);
    return 0;
  }
  const int scalar = tensor_scalar(type(a.children[0]).text);
  if (scalar != 1 && scalar != 2 && scalar != 3) {
    fail("Tensor addition requires F32, F64 or I64");
    return 0;
  }
  std::size_t count = a.children.size();
  if (b.children.size() > count) { count = b.children.size(); }
  std::vector<TypeId> dimensions(count, 0);
  dimensions[0] = a.children[0];
  const TypeId one = nominal_type(TypeTag::ConstInt, "1");
  const TypeId dynamic = intern(TypeTag::DynDim, {});
  for (std::size_t i = 1; i < count; ++i) {
    TypeId x = one;
    TypeId y = one;
    if (i >= count - a.children.size() + 1) {
      x = a.children[i - (count - a.children.size())];
    }
    if (i >= count - b.children.size() + 1) {
      y = b.children[i - (count - b.children.size())];
    }
    if (equivalent(x, y)) {
      dimensions[i] = x;
    } else if (equivalent(x, one)) {
      dimensions[i] = y;
    } else if (equivalent(y, one)) {
      dimensions[i] = x;
    } else {
      const Type& xt = type(x);
      const Type& yt = type(y);
      if (xt.tag == TypeTag::ConstInt && yt.tag == TypeTag::ConstInt) {
        mismatch("Tensor addition broadcast dimension mismatch", x, y);
        return 0;
      }
      dimensions[i] = dynamic;
      if (xt.tag == TypeTag::ConstInt) { dimensions[i] = x; }
      if (yt.tag == TypeTag::ConstInt) { dimensions[i] = y; }
    }
  }
  return intern(TypeTag::Tensor, std::move(dimensions));
}

NodeId Checker::syntax_node(Tag tag, std::string text,
                            std::vector<NodeId> children) {
  return add_node(tag, std::move(text), std::move(children));
}

int Checker::enum_comparison(NodeId index, const Scope &scope,
                             const std::set<std::string> &locals) {
  const auto &node = at(index);
  if (node.tag != Tag::EBinOp || (node.text != "Eq" && node.text != "Ne"))
    return -1;
  const auto value = [&](NodeId id) {
    const auto &n = at(id);
    if (n.tag != Tag::EVar || locals.count(n.text))
      return kNoType;
    const auto alias = scope.aliases.get(n.text);
    if (alias >= 0 && type(alias).tag == TypeTag::EnumValue)
      return alias;
    if (alias >= 0 && type(alias).tag == TypeTag::ConstParam) {
      const auto range = scope.bounds.get(decimal(alias));
      if (range > 0 && (type(range).tag == TypeTag::EnumDomain ||
                        type(range).tag == TypeTag::EnumSet))
        return alias;
    }
    if (!enum_owner(n.text).empty())
      return nominal_type(TypeTag::EnumValue, n.text);
    return kNoType;
  };
  const auto left = value(node.children[0]), right = value(node.children[1]);
  if (left < 0 && right < 0)
    return -1;
  const auto domain = [&](TypeId value) {
    if (value < 0)
      return std::string{};
    if (type(value).tag == TypeTag::EnumValue)
      return enum_owner(type(value).text);
    const auto range = scope.bounds.get(decimal(value));
    if (range > 0 && type(range).tag == TypeTag::EnumDomain)
      return type(range).text;
    if (range > 0 && type(range).tag == TypeTag::EnumSet &&
        !type(range).children.empty())
      return enum_owner(type(type(range).children[0]).text);
    return std::string{};
  };
  if (left < 0 || right < 0 || domain(left) != domain(right)) {
    fail("Enum comparison requires constants from the same domain");
    return -1;
  }
  if (type(left).tag == TypeTag::ConstParam ||
      type(right).tag == TypeTag::ConstParam)
    return -2;
  return (left == right) == (node.text == "Eq") ? 1 : 0;
}
NodeId Checker::tensor_copy(NodeId index, const Scope &scope,
                            std::set<std::string> locals) {
  const auto saved_span = copy_span_;
  copy_span_ = at(index).span;
  struct RestoreSpan { SourceSpan& slot; SourceSpan saved; ~RestoreSpan() { slot = std::move(saved); } } restore{copy_span_, saved_span};
  const Node node = at(index);
  const char *name = tag_name(node.tag);
  if (node.tag == Tag::TypeArg) {
    const auto value = type_argument(index, scope, Table{}, true);
    return syntax_node(Tag::TypeArg, "",
                       {syntax_node(Tag::TResolvedType, decimal(value), {})});
  }
  if (name[0] == 'T' && node.tag != Tag::TypeArg && node.tag != Tag::TypeParam)
    return syntax_node(Tag::TResolvedType, decimal(annotation(index, scope)),
                       {});
  if (node.tag == Tag::EVar && !locals.count(node.text)) {
    const auto alias = scope.aliases.get(node.text);
    if (alias >= 0 && type(alias).tag == TypeTag::ConstInt)
      return syntax_node(Tag::EInt, type(alias).text, {});
    if (alias >= 0 && type(alias).tag == TypeTag::DynDim) {
      fail("Cannot materialize a dynamic dimension as an integer constant");
      return syntax_node(Tag::Error, "", {});
    }
  }
  const auto compare = enum_comparison(index, scope, locals);
  if (compare >= 0)
    return syntax_node(Tag::EBool, compare ? "true" : "false", {});
  if (node.tag == Tag::SDef) {
    locals.insert(node.text);
    for (auto p : children_of(node.children[0]))
      locals.insert(at(p).text);
  }
  if (node.tag == Tag::ELambda)
    locals.insert(at(node.children[0]).text);
  if (node.tag == Tag::MatchCase || node.tag == Tag::MatchExprCase) {
    std::vector<NodeId> patterns{node.children[0]};
    while (!patterns.empty()) {
      const auto id = patterns.back();
      patterns.pop_back();
      const auto& pattern = at(id);
      if (pattern.tag == Tag::PBind || pattern.tag == Tag::PTypeBind ||
          pattern.tag == Tag::Name)
        locals.insert(pattern.text);
      // Annotation names belong to the type namespace, never bind expressions.
      if (pattern.tag != Tag::PTypeBind)
        patterns.insert(patterns.end(), pattern.children.begin(),
                        pattern.children.end());
    }
  }
  if (node.tag == Tag::List)
    for (auto child : node.children)
      if (at(child).tag == Tag::SDef)
        locals.insert(at(child).text);
  std::vector<NodeId> children;
  for (std::size_t i = 0; i < node.children.size(); ++i) {
    if (node.tag == Tag::List) {
      const auto &item = at(node.children[i]);
      const auto packed =
          item.tag == Tag::PositionalArg && item.children.size() == 1
              ? item.children[0]
              : node.children[i];
      if (at(packed).tag == Tag::EPackArgument) {
        const auto values = scope.aliases.get(at(packed).text);
        if (values < 0 || type(values).tag != TypeTag::Pack ||
            locals.count(at(packed).text)) {
          fail("Expected a compile-time integer pack");
          return syntax_node(Tag::Error, "", {});
        }
        for (auto v : type(values).children) {
          if (type(v).tag != TypeTag::ConstInt) {
            fail("Cannot materialize a symbolic/dynamic pack element");
            return syntax_node(Tag::Error, "", {});
          }
          const auto literal = syntax_node(Tag::EInt, type(v).text, {});
          children.push_back(
              item.tag == Tag::PositionalArg
                  ? syntax_node(Tag::PositionalArg, "", {literal})
                  : literal);
        }
        continue;
      }
    }
    auto inner = locals;
    if (node.tag == Tag::SFor && i == 1)
      inner.insert(at(node.children[0]).text);
    children.push_back(tensor_copy(node.children[i], scope, std::move(inner)));
    if (node.tag == Tag::List && at(node.children[i]).tag == Tag::SVar)
      locals.insert(at(node.children[i]).text);
  }
  return syntax_node(node.tag, node.text, std::move(children));
}

std::string Checker::tensor_instance(NodeId index,
                                     const std::vector<TypeId>& arguments,
                                     const Scope& env) {
  const Node& node = at(index);
  Instantiation context(*this, index);
  if (at(node.children[3]).tag == Tag::None &&
      tensor_intrinsic(node.text) < 0) {
    fail("Generic specialization requires a template body: " + node.text +
         "; rebuild/import the library with its template definitions");
    return {};
  }
  std::string name =
      std::string(bounds_template(index) ? "@bound:" : "@tensor:") + node.text;
  for (const TypeId argument : arguments) {
    name += ":" + decimal(argument);
  }
  if (method_ids_.get(name) >= 0) { return name; }
  int count = method_ids_.get("@tensor:instances");
  if (count < 0) { count = 0; }
  if (count >= 256) {
    fail(bounds_template(index)
             ? "Trait-bound generic specialization limit exceeded"
             : "Tensor generic specialization limit exceeded");
    return name;
  }
  method_ids_.put("@tensor:instances", count + 1);
  const std::vector<NodeId> generic = children_of(node.children[0]);
  const int mode = tensor_intrinsic(node.text);
  if (mode >= 0) {
    const TypeId signature = tensor_signature(node.text, arguments);
    if (!error_.empty()) { return name; }
    const std::vector<TypeId> types = type(signature).children;
    std::vector<NodeId> params;
    std::vector<NodeId> inputs;
    for (std::size_t i = 0; i + 1 < types.size(); ++i) {
      const std::string arg = "@arg" + decimal(static_cast<std::int64_t>(i));
      const NodeId annotation_node =
          syntax_node(Tag::TResolvedType, decimal(types[i]), {});
      const NodeId immutable = syntax_node(Tag::Immutable, "", {});
      params.push_back(
          syntax_node(Tag::Param, arg, {immutable, annotation_node}));
      inputs.push_back(syntax_node(Tag::EVar, arg, {}));
    }
    const TypeId result = types.back();
    const NodeId annotation_node =
        syntax_node(Tag::TResolvedType, decimal(result), {});
    const NodeId optional = syntax_node(Tag::Some, "", {annotation_node});
    const NodeId values = syntax_node(Tag::List, "", std::move(inputs));
    const NodeId expression =
        syntax_node(Tag::ETensorIntrinsic, decimal(mode),
                    {annotation_node, values});
    const NodeId returns = syntax_node(Tag::SReturn, "", {expression});
    const NodeId body = syntax_node(Tag::Program, "", {returns});
    const NodeId parameters = syntax_node(Tag::List, "", std::move(params));
    const NodeId definition =
        syntax_node(Tag::SDef, name, {parameters, optional, body});
    method_ids_.put(name, definition);
    mut(tree_.root).children.push_back(definition);
    Scope inner;
    inner.vars = env.vars;
    inner.funcs = env.funcs.copy();
    inner.aliases = env.aliases;
    inner.alias_defs = env.alias_defs;
    inner.function_id = -1;
    inner.loop_depth = 0;
    inner.depth = 0;
    define_named(definition, inner, false, name);
    return name;
  }
  refresh_forward_template(index);
  const Scope stored = template_scopes_[static_cast<std::size_t>(index)];
  Scope lexical;
  lexical.vars = stored.vars;
  lexical.funcs = stored.funcs.copy();
  lexical.aliases = stored.aliases.copy();
  lexical.alias_defs = stored.alias_defs.copy();
  lexical.function_id = -1;
  lexical.loop_depth = 0;
  lexical.depth = 0;
  const Scope scope = tensor_parameter_scope(lexical, generic, arguments);
  if (!error_.empty()) { return name; }
  const NodeId params = tensor_copy(node.children[1], scope);
  const NodeId result = tensor_copy(node.children[2], scope);
  std::set<std::string> local_values;
  for (auto param : children_of(node.children[1]))
    local_values.insert(at(param).text);
  const NodeId body =
      tensor_copy(node.children[3], scope, std::move(local_values));
  NodeId definition = syntax_node(Tag::SDef, name, {params, result, body});
  const bool external = at(body).tag == Tag::ExternBody;
  if (external) {
    definition = syntax_node(Tag::SExternDef, name,
                             {params, at(result).children[0], body});
  }
  method_ids_.put(name, definition);
  mut(tree_.root).children.push_back(definition);
  define_named(definition, scope, external, name);
  return name;
}

// ---------------------------------------------------------------------------
// Annotations and generic declarations
// ---------------------------------------------------------------------------

TypeId Checker::annotation(NodeId index, const Scope& env) {
  return annotation_in(index, env, Table(), false);
}

TypeId Checker::annotation_in(NodeId index, const Scope& env,
                              const Table& expanding, bool validating) {
  if (error_.empty()) { current_span_ = at(index).span; has_span_ = true; }
  if (!error_.empty()) { return 0; }
  return visit_ast(tree_.arena, index, *this, env, expanding, validating);
}

TypeId Checker::visit(NodeView<Tag::TResolvedType> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  const Node& node = view.node;
  return integer_text(node.text);
}

TypeId Checker::visit(NodeView<Tag::TIntType>,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  return kInt;
}

TypeId Checker::visit(NodeView<Tag::TFloatType>,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  return kFloat;
}

TypeId Checker::visit(NodeView<Tag::TDoubleType>,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  return kDouble;
}

TypeId Checker::visit(NodeView<Tag::TBoolType>,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  return kBool;
}

TypeId Checker::visit(NodeView<Tag::TStringType>,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  return kString;
}

TypeId Checker::visit(NodeView<Tag::TUnitType>,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  return kUnit;
}

TypeId Checker::visit(NodeView<Tag::TArrayType> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  const Node& node = view.node;
  const auto& c = node.children;
  return intern(TypeTag::Array,
                {annotation_in(c[0], env, expanding, validating)});
}

TypeId Checker::visit(NodeView<Tag::TTupleType> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  const Node& node = view.node;
  const auto& c = node.children;
  std::vector<TypeId> types;
  for (const NodeId item : children_of(c[0])) {
    types.push_back(annotation_in(item, env, expanding, validating));
  }
  return intern(TypeTag::Tuple, std::move(types));
}

TypeId Checker::visit(NodeView<Tag::TUnionType> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  const Node& node = view.node;
  const auto& c = node.children;
  std::vector<TypeId> members;
  for (const NodeId member : c) {
    members.push_back(annotation_in(member, env, expanding, validating));
  }
  return intern(TypeTag::Union, std::move(members));
}

TypeId Checker::visit(NodeView<Tag::TFuncType> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  const Node& node = view.node;
  const auto& c = node.children;
  return function_type({annotation_in(c[0], env, expanding, validating)},
                       annotation_in(c[1], env, expanding, validating));
}

TypeId Checker::visit(NodeView<Tag::TZeroFuncType> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  const Node& node = view.node;
  const auto& c = node.children;
  return function_type({}, annotation_in(c[0], env, expanding, validating));
}

TypeId Checker::visit(NodeView<Tag::TNamedType> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  const Node& node = view.node;
  return named_type(node.text, env, expanding, validating);
}

TypeId Checker::visit(NodeView<Tag::TAppliedType> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] const Table& expanding,
                      [[maybe_unused]] bool validating) {
  const Node& node = view.node;
  const auto& c = node.children;
  const std::vector<TypeId> arguments =
      type_arguments(c[0], env, expanding, validating,
                    node.text == "Tensor" || node.text == "gtensor");
  if (!error_.empty()) {
    return 0;
  }
  return applied_type(node.text, arguments, env, expanding, validating);
}

TypeId Checker::alias_type(NodeId index, const std::vector<TypeId>& arguments,
                           const Scope& env, const Table& expanding,
                           bool validating) {
  const Node& node = at(index);
  const std::vector<NodeId> params = children_of(node.children[0]);
  if (expanding.get(node.text) >= 0) {
    fail("Cyclic type alias: " + node.text);
    return 0;
  }
  const Scope inner = parameter_scope(env, params, arguments);
  Table active = expanding.copy();
  active.put(node.text, index);
  return annotation_in(node.children[1], inner, active, validating);
}

TypeId Checker::type_argument(NodeId index, const Scope& env,
                              const Table& expanding, bool validating) {
  const Node& arg = at(index);
  const Node& value = at(arg.children[0]);
  if (value.tag == Tag::TResolvedType)
    return integer_text(value.text);

  if (value.tag == Tag::ConstExpr)
    return constant_expression(arg.children[0], env);

  if ((value.tag == Tag::ConstName || value.tag == Tag::TNamedType) &&
      !enum_owner(value.text).empty())
    return nominal_type(TypeTag::EnumValue, value.text);
  if (value.tag == Tag::TNamedType) {
    const auto alias = env.aliases.get(value.text);
    if (alias >= 0 && constant_argument(alias))
      return alias;
  }

  if (arg.tag == Tag::TypeArg) {
    return annotation_in(arg.children[0], env, expanding, validating);
  }
  if (arg.tag == Tag::ConstArg && value.tag == Tag::ConstName) {
    const int binding = env.aliases.get(value.text);
    if (binding >= 0) {
      const TypeTag binding_tag = type(binding).tag;
      if (binding_tag == TypeTag::ConstPack || binding_tag == TypeTag::Pack) {
        fail("Const generic parameter pack " + value.text +
             " must be expanded with ...");
        return 0;
      }
      return binding;
    }
    return named_type(value.text, env, expanding, validating);
  }
  if (arg.tag == Tag::ConstArg && value.tag == Tag::ConstInt) {
    return constant(value.text);
  }
  if (arg.tag == Tag::ConstArg && value.tag == Tag::ConstPack) {
    const int binding = env.aliases.get(value.text);
    if (binding >= 0) {
      const TypeTag binding_tag = type(binding).tag;
      if (binding_tag == TypeTag::ConstPack || binding_tag == TypeTag::Pack) {
        return binding;
      }
    }
    fail("Unbound const generic parameter pack: " + value.text);
    return 0;
  }
  fail("Expected a type argument");
  return 0;
}

std::vector<TypeId> Checker::type_arguments(NodeId index, const Scope& env,
                                            const Table& expanding,
                                            bool validating,
                                            bool tensor_dimensions) {
  std::vector<TypeId> values;
  for (const NodeId arg_id : children_of(index)) {
    const Node& arg = at(arg_id);
    const Node& value = at(arg.children[0]);
    if (tensor_dimensions && values.size() == 1 &&
        arg.tag == Tag::ConstArg && value.tag == Tag::ConstName &&
        (value.text == "global" || value.text == "shared" ||
         value.text == "register")) {
      // v1 gtensor signatures spell out the storage space between dtype and
      // layout. Storage is a qualifier, not a runtime tensor dimension.
      continue;
    }
    if (tensor_dimensions && arg.tag == Tag::ConstArg &&
        value.tag == Tag::EArrayLiteral && !value.children.empty()) {
      if (values.size() != 1)
        continue;
      // A v1 layout literal has the form `[shape] : [stride]`. The checked
      // tensor type only needs the logical shape; strides are carried by the
      // accelerator AST/IR and do not change rank or dtype compatibility.
      const auto& shape = at(value.children[0]);
      for (const NodeId dimension : shape.children) {
        const Node& item = at(dimension);
        if (item.tag == Tag::EVar && item.text == "_") {
          values.push_back(intern(TypeTag::DynDim, {}));
        } else if (item.tag == Tag::EInt) {
          values.push_back(constant(item.text));
        } else {
          fail("Tensor layout shape must contain Int dimensions or _");
          return values;
        }
      }
      continue;
    }
    if (tensor_dimensions && !values.empty() && arg.tag == Tag::ConstArg &&
        value.tag == Tag::ConstName && value.text == "_") {
      values.push_back(intern(TypeTag::DynDim, {}));
      continue;
    }
    append_argument(values,
                    type_argument(arg_id, env, expanding, validating));
  }
  return values;
}

TypeId Checker::named_type(const std::string& name, const Scope& env,
                           const Table& expanding, bool validating) {
  const auto parameter = env.aliases.get(name);
  if (parameter >= 0 && constant_argument(parameter)) {
    fail("Compile-time constant cannot be used as a value type: " + name);
    return 0;
  }

  if (enum_name(name) || !enum_owner(name).empty()) {
    fail("Enum domains and constants are not value types: " + name);
    return 0;
  }
  if (name == "Tensor") {
    fail("Tensor requires dtype and shape arguments");
    return 0;
  }
  if (name == "_") {
    fail("Type placeholder '_' is not supported; omit the annotation to infer the type");
    return 0;
  }
  const int typ = env.aliases.get(name);
  if (typ >= 0) {
    if (constant_argument(typ)) {
      fail("Const generic parameter " + name +
           " cannot appear in type position");
      return 0;
    }
    return typ;
  }
  const int definition_id = env.alias_defs.get(name);
  if (definition_id >= 0) {
    if (!children_of(at(definition_id).children[0]).empty()) {
      fail("Type alias requires generic arguments: " + name);
      return 0;
    }
    return alias_type(definition_id, {}, env, expanding, validating);
  }
  if (traits_.get(name) >= 0) {
    const Node& trait_node = at(traits_.get(name));
    if (!children_of(trait_node.children[0]).empty()) {
      fail("Trait requires type arguments: " + name);
      return 0;
    }
    return nominal_type(TypeTag::Trait, name);
  }
  if (records_.get(name) >= 0 || variants_.get(name) >= 0) {
    const int definition_id =
        records_.get(name) >= 0 ? records_.get(name) : variants_.get(name);
    if (!children_of(at(definition_id).children[0]).empty()) {
      fail("Type requires generic arguments: " + name);
      return 0;
    }
    return nominal(name);
  }
  if (!enum_owner(name).empty()) {
    return nominal_type(TypeTag::EnumValue, name);
  }
  fail("Unknown type: " + name + "; use data to declare data constructors");
  return 0;
}

TypeId Checker::applied_type(const std::string& name,
                             const std::vector<TypeId>& arguments,
                             const Scope& env, const Table& expanding,
                             bool validating) {
  if (name == "Tensor") {
    return tensor_type(arguments, validating);
  }
  if (name == "gtensor") {
    if (!checking_device_signature_) {
      fail("gtensor is only valid in a @target device function signature");
      return 0;
    }
    return tensor_type(arguments, validating);
  }
  if (enum_name(name) || !enum_owner(name).empty()) {
    fail("enum types do not accept generic arguments: " + name);
    return 0;
  }
  const int bound = env.aliases.get(name);
  if (bound >= 0 && constant_argument(bound)) {
    fail("Const generic parameter cannot appear in type position: " + name);
    return 0;
  }
  if (validating && bound >= 0) {
    if (arguments.empty()) { return bound; }
    fail("Type parameter does not accept type arguments: " + name);
    return 0;
  }
  const int definition_id = env.alias_defs.get(name);
  if (definition_id >= 0) {
    return alias_type(definition_id, arguments, env, expanding, validating);
  }
  if (records_.get(name) >= 0) {
    const NodeId definition_id = records_.get(name);
    parameter_scope(env, children_of(at(definition_id).children[0]),
                    arguments);
    if (!error_.empty()) { return 0; }
    return nominal_application(TypeTag::Record, name, arguments);
  }
  if (variants_.get(name) >= 0) {
    const NodeId definition_id = variants_.get(name);
    parameter_scope(env, children_of(at(definition_id).children[0]),
                    arguments);
    if (!error_.empty()) { return 0; }
    return nominal_application(TypeTag::Variant, name, arguments);
  }
  if (traits_.get(name) >= 0) {
    const NodeId trait_id = traits_.get(name);
    parameter_scope(env, children_of(at(trait_id).children[0]), arguments);
    if (!error_.empty()) { return 0; }
    return nominal_application(TypeTag::Trait, name, arguments);
  }
  fail("Unknown applied type: " + name);
  return 0;
}

TypeId Checker::expression_type_argument(NodeId index, const Scope& env) {
  if (!error_.empty()) { return 0; }
  const Node& node = at(index);
  if (node.tag == Tag::EBinOp &&
      (node.text == "Add" || node.text == "Sub" || node.text == "Mul" ||
       node.text == "Div" || node.text == "Mod"))
    return constant_expression(index, env);
  if (node.tag == Tag::EUnaryOp && node.text == "Neg")
    return constant_expression(index, env);
  const std::vector<NodeId>& c = node.children;
  if (node.tag == Tag::EInt) { return constant(node.text); }
  if (node.tag == Tag::EBinOp && node.text == "BitOr") {
    const TypeId left = expression_type_argument(c[0], env);
    const TypeId right = expression_type_argument(c[1], env);
    if (constant_argument(left) || constant_argument(right)) {
      fail("Union members must be types");
      return 0;
    }
    return intern(TypeTag::Union, {left, right});
  }
  if (node.tag == Tag::EBinOp && node.text == "Sub") {
    const Node& left = at(c[0]);
    const Node& right = at(c[1]);
    if (left.tag == Tag::EInt && constant(left.text) == constant("0") &&
        right.tag == Tag::EInt) {
      return constant("-" + right.text);
    }
  }
  if (node.tag == Tag::EVar) {
    if (!enum_owner(node.text).empty())
      return nominal_type(TypeTag::EnumValue, node.text);
    if (node.text == "_") {
      fail("Type placeholder '_' is not supported; omit generic arguments to infer them");
      return 0;
    }
    if (node.text == "Int") { return kInt; }
    if (node.text == "Float") { return kFloat; }
    if (node.text == "Double") { return kDouble; }
    if (node.text == "Bool") { return kBool; }
    if (node.text == "String") { return kString; }
    if (node.text == "Unit") { return kUnit; }
    const int bound = env.aliases.get(node.text);
    if (bound >= 0) {
      const TypeTag bound_tag = type(bound).tag;
      if (bound_tag == TypeTag::Pack || bound_tag == TypeTag::ConstPack) {
        fail("Dimension pack must be expanded with ...");
        return 0;
      }
      return bound;
    }
    if (env.aliases.get(node.text) < 0 && env.alias_defs.get(node.text) < 0 &&
        records_.get(node.text) < 0 && variants_.get(node.text) < 0 &&
        traits_.get(node.text) < 0 && enum_owner(node.text).empty()) {
      fail("Unknown type or const generic argument: " + node.text);
      return 0;
    }
    return named_type(node.text, env, Table(), false);
  }
  if (node.tag == Tag::ESubscript) {
    const Node& base = at(c[0]);
    if (base.tag == Tag::EVar) {
      const std::vector<NodeId> items = children_of(c[1]);
      std::vector<TypeId> arguments;
      for (const NodeId item : items) {
        if (base.text == "Tensor" && !arguments.empty() &&
            at(item).tag == Tag::EVar && at(item).text == "_") {
          arguments.push_back(intern(TypeTag::DynDim, {}));
        } else {
          arguments.push_back(expression_type_argument(item, env));
        }
      }
      if (base.text == "Array") {
        if (arguments.size() != 1) {
          fail("Array type requires exactly one type argument");
          return 0;
        }
        if (constant_argument(arguments[0])) {
          fail("Array requires a type argument");
          return 0;
        }
        return intern(TypeTag::Array, arguments);
      }
      if (base.text == "Tuple") {
        if (arguments.empty()) {
          fail("Tuple type requires at least one type argument");
          return 0;
        }
        for (const TypeId argument : arguments) {
          if (constant_argument(argument)) {
            fail("Tuple arguments must be types");
            return 0;
          }
        }
        return intern(TypeTag::Tuple, arguments);
      }
      for (const TypeId argument : arguments) { require_concrete(argument); }
      const TypeId typ =
          applied_type(base.text, arguments, env, Table(), false);
      require_concrete(typ);
      return typ;
    }
  }
  fail("Generic type arguments must use simple type expressions");
  return 0;
}

std::vector<TypeId> Checker::expression_type_arguments(NodeId index,
                                                       const Scope& env,
                                                       bool tensor_dimensions) {
  std::vector<TypeId> arguments;
  for (const NodeId item : children_of(index)) {
    const Node& node = at(item);
    if (tensor_dimensions && !arguments.empty() &&
        node.tag == Tag::EVar && node.text == "_") {
      arguments.push_back(intern(TypeTag::DynDim, {}));
    } else if (node.tag == Tag::EPackArgument) {
      const int bound = env.aliases.get(node.text);
      if (bound < 0 || type(bound).tag != TypeTag::Pack) {
        fail("Unresolved dimension pack: " + node.text);
      } else {
        append_argument(arguments, bound);
      }
    } else {
      arguments.push_back(expression_type_argument(item, env));
    }
  }
  return arguments;
}

TypeId Checker::check_generic_body(NodeId index, const Scope& generic,
                                   const std::vector<TypeId>& types,
                                   TypeId declared) {
  const Node& node = at(index);
  const std::vector<NodeId> params = children_of(node.children[1]);
  Function fn{node.text, types, declared, kNoType, false, true};
  const int id = add_function(fn);
  Scope inner = scope(generic, id, 0);
  for (std::size_t i = 0; i < params.size(); ++i) {
    const Node& param = at(params[i]);
    inner.vars.put(Binding{param.text, types[i],
                           at(param.children[0]).tag == Tag::Mutable, true,
                           false});
  }
  const bool previous_symbolic = symbolic_types_;
  symbolic_types_ = true;
  const Scope body = program(node.children[3], inner);
  symbolic_types_ = previous_symbolic;
  if (!error_.empty()) { return 0; }
  Function& updated = functions_[static_cast<std::size_t>(body.function_id)];
  TypeId result = declared >= 0 ? declared : updated.result;
  if (result < 0) { result = kUnit; }
  if (result != kUnit && body.reachable) {
    fail("Not all paths return a value in function " + node.text);
  }
  updated.checking = false;
  return result;
}

TypeId Checker::inferred_generic_result(NodeId index) {
  refresh_forward_template(index);
  const Node& node = at(index);
  const int cached = generic_results_.get(node.text);
  if (cached >= 0) { return cached; }
  if (std::find(checking_generic_results_.begin(), checking_generic_results_.end(),
                index) != checking_generic_results_.end()) {
    fail("Recursive generic functions require a return type: " + node.text);
    return 0;
  }
  checking_generic_results_.push_back(index);
  const Scope generic = generic_scope(template_scopes_[index],
                                      children_of(node.children[0]), true);
  std::vector<TypeId> types;
  for (const NodeId param : children_of(node.children[1])) {
    types.push_back(annotation(at(param).children[1], generic));
  }
  const TypeId result = check_generic_body(index, generic, types, kNoType);
  checking_generic_results_.pop_back();
  if (error_.empty()) { generic_results_.put(node.text, result); }
  return result;
}

void Checker::generic_definition(NodeId index, const Scope& env) {
  if (env.depth != 0) {
    fail("Generic functions are only supported at top level");
    return;
  }
  auto registered = std::find_if(
      predeclared_generics_.begin(), predeclared_generics_.end(),
      [&](const GenericSignature& signature) { return signature.index == index; });
  const bool was_registered = registered != predeclared_generics_.end();
  if (!was_registered && !register_generic_signature(index, env)) return;
  GenericSignature signature =
      was_registered ? *registered : predeclared_generics_.back();
  // Headers are visible early; values and externs retain the definition's
  // source-order environment when its body is checked or specialized.
  template_scopes_[index] = env;
  checked_generic_bodies_.insert(index);
  signature.scope =
      generic_scope(env, children_of(at(index).children[0]), true);
  if (signature.declared >= 0) declaration_types_[index] = function_type(signature.types, signature.declared);
  if ((tensor_template(index) || constant_template(index)) ||
      task_intrinsic(at(index).text) >= 0)
    return;
  if (signature.declared >= 0) {
    check_generic_body(index, signature.scope, signature.types,
                       signature.declared);
  } else {
    const auto result = inferred_generic_result(index);
    declaration_types_[index] = function_type(signature.types, result);
  }
}

bool Checker::register_generic_signature(NodeId index, const Scope& env) {
  const Node& node = at(index);
  declare_top_level(node.text, env, "function");
  if (!error_.empty()) return false;
  const Scope scope = generic_scope(env, children_of(node.children[0]), true);
  const std::vector<NodeId> params = children_of(node.children[1]);
  std::vector<TypeId> types;
  Table names;
  for (std::size_t i = 0; i < params.size(); ++i) {
    const Node& param = at(params[i]);
    if (names.get(param.text) >= 0) {
      fail("Duplicate function parameter: " + param.text);
    }
    names.put(param.text, static_cast<int>(i));
    types.push_back(annotation_in(param.children[1], scope, Table(), true));
  }
  const Node& result = at(node.children[2]);
  if (tensor_template(index) && result.tag != Tag::Some) {
    fail("Tensor generic functions require an explicit return type");
  }
  TypeId declared = kNoType;
  if (result.tag == Tag::Some) {
    declared = annotation_in(result.children[0], scope, Table(), true);
  }
  if (!error_.empty()) return false;
  generic_funcs_.put(node.text, index);
  template_scopes_[static_cast<std::size_t>(index)] = env;
  predeclared_generics_.push_back(
      GenericSignature{index, scope, std::move(types), declared});
  return true;
}

int Checker::integer_text(const std::string& text) {
  if (text.empty()) {
    fail("Tensor dimension is outside Int range");
    return 0;
  }
  std::size_t consumed = 0;
  long long value = 0;
  try {
    value = std::stoll(text, &consumed, 10);
  } catch (const std::exception&) {
    fail("Tensor dimension is outside Int range");
    return 0;
  }
  if (consumed != text.size() || value < std::numeric_limits<int>::min() ||
      value > std::numeric_limits<int>::max()) {
    fail("Tensor dimension is outside Int range");
    return 0;
  }
  return static_cast<int>(value);
}


bool Checker::tensor_template(NodeId index) const {
  const Node& node = at(index);
  if (node.tag == Tag::ExternBody) { return true; }
  if ((node.text == "Tensor" &&
       (node.tag == Tag::TNamedType || node.tag == Tag::TAppliedType)) ||
      (tensor_intrinsic(node.text) >= 0 &&
       (node.tag == Tag::EVar || node.tag == Tag::SGenericDef))) {
    return true;
  }
  for (const NodeId child : node.children) {
    if (tensor_template(child)) { return true; }
  }
  return false;
}

bool Checker::bounds_template(NodeId index) const {
  for (const auto id : children_of(at(index).children[0])) {
    const auto &p = at(id);
    if (p.tag == Tag::TypeParam && !p.children.empty())
      return true;
  }
  return false;
}

bool Checker::constant_template(NodeId index) const {
  for (auto id : children_of(at(index).children[0]))
    if (at(id).tag == Tag::EnumParam || at(id).tag == Tag::IntParam ||
        at(id).tag == Tag::IntPackParam)
      return true;
  return false;
}

TypeId Checker::generic_type(NodeId index,
                             const std::vector<TypeId>& arguments,
                             const Scope& env) {
  const Node& node = at(index);
  Instantiation context(*this, index);
  instantiation_chain_.push_back(node.text);
  const std::vector<NodeId> generic = children_of(node.children[0]);
  if (tensor_intrinsic(node.text) >= 0) {
    return tensor_signature(node.text, arguments);
  }
  Scope scope = env;
  if ((tensor_template(index) || constant_template(index))) {
    scope = tensor_parameter_scope(env, generic, arguments);
  } else {
    scope = parameter_scope(env, generic, arguments);
  }
  if (!error_.empty()) { return 0; }
  const std::vector<NodeId> params = children_of(node.children[1]);
  std::vector<TypeId> types;
  for (const NodeId param_id : params) {
    const Node& param = at(param_id);
    const TypeId typ = annotation(param.children[1], scope);
    types.push_back(typ);
  }
  const Node& result_annotation = at(node.children[2]);
  TypeId result = kUnit;
  if (result_annotation.tag == Tag::Some) {
    result = annotation(result_annotation.children[0], scope);
  } else {
    result = substitute_type(inferred_generic_result(index), scope.aliases);
  }
  const TypeId typ = function_type(types, result);
  require_concrete(typ);
  return typ;
}

// ---------------------------------------------------------------------------
// Deferred generic inference
// ---------------------------------------------------------------------------

TypeId Checker::inference_normal(TypeId typ) {
  TypeId current = typ;
  while (current >= 0 && static_cast<std::size_t>(current) < type_links_.size() &&
         type_links_[static_cast<std::size_t>(current)] >= 0) {
    current = type_links_[static_cast<std::size_t>(current)];
  }
  return current;
}

TypeId Checker::defer_state(int id, TypeId pattern) {
  Deferred& item = deferred_[static_cast<std::size_t>(id)];
  if (item.done) { return substitute_type(pattern, item.substitutions); }
  const TypeId typ = types_.add(TypeTag::Deferred, "", {pattern});
  if (type_links_.size() < types_.size()) {
    type_links_.resize(types_.size(), kNoType);
  }
  method_ids_.put("@infer:type:" + decimal(typ), id);
  item.states.add(Tag::State, "", {typ, pattern});
  return typ;
}

TypeId Checker::defer_session(Deferred item) {
  const int id = static_cast<int>(deferred_.size());
  deferred_.push_back(std::move(item));
  return defer_state(id, deferred_[static_cast<std::size_t>(id)].signature);
}

TypeId Checker::defer_generic(NodeId index, NodeId definition,
                              const Scope& env) {
  const Node& node = at(definition);
  const std::vector<NodeId> params = children_of(node.children[0]);
  if (tensor_intrinsic(node.text) >= 0) {
    fail("Tensor constructors require explicit type arguments");
    return 0;
  }
  if (needs_constants(params) && !tensor_template(definition)) {
    fail("Function " + node.text +
         " requires explicit const generic arguments");
    return 0;
  }
  const Scope scope = generic_scope(env, params, true);
  const std::vector<NodeId> arguments = children_of(node.children[1]);
  std::vector<TypeId> inputs;
  for (const NodeId param_id : arguments) {
    const Node& param = at(param_id);
    const TypeId input = annotation_in(param.children[1], scope, Table(),
                                       tensor_template(definition));
    inputs.push_back(input);
  }
  TypeId result = kUnit;
  const Node& annotation_node = at(node.children[2]);
  if (annotation_node.tag == Tag::Some) {
    result = annotation_in(annotation_node.children[0], scope, Table(),
                           tensor_template(definition));
  } else {
    result = inferred_generic_result(definition);
  }
  const TypeId signature = function_type(inputs, result);
  Deferred item;
  item.definition = definition;
  item.origin = index;
  item.signature = signature;
  item.params = params;
  item.scope = env;
  item.substitutions = Table();
  item.owner = 0;
  item.done = false;
  return defer_session(std::move(item));
}

void Checker::inference_context(TypeId typ, TypeId expected) {
  if (type(typ).tag != TypeTag::Deferred || expected <= 0 ||
      !inference_concrete(expected)) {
    return;
  }
  const int id = method_ids_.get("@infer:type:" + decimal(typ));
  if (id < 0) { return; }
  // collect_substitutions/same may complete another deferred and append a
  // specialization, so do not keep references into deferred_.
  Table substitutions =
      deferred_[static_cast<std::size_t>(id)].substitutions;
  const TypeId pattern = type(typ).children[0];
  collect_substitutions(substitute_type(pattern, substitutions), expected,
                        substitutions);
  if (static_cast<std::size_t>(id) < deferred_.size()) {
    deferred_[static_cast<std::size_t>(id)].substitutions =
        std::move(substitutions);
  }
  complete_inference(id);
}

std::string Checker::inference_label(const Deferred& item) {
  if (item.definition < 0) { return "Tensor.matmul"; }
  return at(item.definition).text;
}

void Checker::complete_inference(int id) {
  if (id < 0 || static_cast<std::size_t>(id) >= deferred_.size()) { return; }
  if (deferred_[static_cast<std::size_t>(id)].done || !error_.empty()) {
    return;
  }
  // Snapshot the session: generic_type/tensor_instance may instantiate a
  // template body and append Deferred entries, invalidating references.
  const Deferred snapshot = deferred_[static_cast<std::size_t>(id)];
  std::vector<TypeId> arguments;
  for (const NodeId param_id : snapshot.params) {
    const int argument = snapshot.substitutions.get(parameter_key(param_id));
    if (argument < 0 || !inference_concrete(argument)) { return; }
    append_argument(arguments, substitute_type(argument, Table()));
  }
  deferred_[static_cast<std::size_t>(id)].done = true;
  for (std::size_t i = 1; i < snapshot.states.size(); ++i) {
    const Node& state = snapshot.states[static_cast<NodeId>(i)];
    const TypeId canonical = inference_normal(
        substitute_type(state.children[1], snapshot.substitutions));
    const Type& solved = type(canonical);
    type_links_[static_cast<std::size_t>(state.children[0])] = canonical;
    types_[state.children[0]] = solved;
  }
  for (std::size_t i = 1; i < snapshot.constraints.size(); ++i) {
    const Node& constraint = snapshot.constraints[static_cast<NodeId>(i)];
    const TypeId expected =
        substitute_type(constraint.children[0], snapshot.substitutions);
    if (!same(constraint.children[1], expected)) {
      mismatch("Type mismatch in call to " + inference_label(snapshot), expected, constraint.children[1]);
    }
  }
  if (snapshot.definition < 0) {
    if (snapshot.owner != 0) {
      const std::vector<TypeId>& left = type(snapshot.owner).children;
      const int right_k = snapshot.substitutions.get(parameter_key(snapshot.params[0]));
      if (left.size() >= 3 && right_k >= 0) {
        const TypeId left_k = left[2];
        if (type(left_k).tag == TypeTag::ConstInt &&
            type(right_k).tag == TypeTag::ConstInt &&
            !equivalent(left_k, right_k)) {
          mismatch("Tensor matmul inner dimension mismatch", left_k, right_k);
        }
      }
    }
    return;
  }
  generic_type(snapshot.definition, arguments, snapshot.scope);
  if (error_.empty() &&
      (tensor_template(snapshot.definition) ||
       constant_template(snapshot.definition) ||
       bounds_template(snapshot.definition)) &&
      !symbolic_types_) {
    const std::string name =
        tensor_instance(snapshot.definition, arguments, snapshot.scope);
    if (snapshot.origin >= 0) {
      mut(snapshot.origin) =
          Node{Tag::EVar, name, {}, at(snapshot.origin).span};
    }
  }
  if (static_cast<std::size_t>(id) < deferred_.size()) {
    deferred_[static_cast<std::size_t>(id)].scope = root_scope();
  }
}


bool Checker::deferred_argument(NodeId index, const Scope& env) {
  const Node& node = at(index);
  if (node.tag == Tag::ELambda) {
    return at(at(node.children[0]).children[1]).tag == Tag::None;
  }
  return node.tag == Tag::EVar && env.vars.find(node.text) < 0 &&
         generic_funcs_.get(node.text) >= 0;
}

TypeId Checker::apply_inference(TypeId typ, const std::vector<NodeId>& args,
                                const Scope& env, TypeId expected) {
  const int id = method_ids_.get("@infer:type:" + decimal(typ));
  if (id < 0) { return 0; }
  TypeId current = type(typ).children[0];
  std::vector<TypeId> patterns(args.size(), 0);
  Table substitutions =
      deferred_[static_cast<std::size_t>(id)].substitutions;
  for (std::size_t i = 0; i < args.size(); ++i) {
    current = substitute_type(current, substitutions);
    const Type& callable = type(current);
    if (callable.tag != TypeTag::Func || callable.children.size() <= 1) {
      fail("Too many arguments in call to " +
           inference_label(deferred_[static_cast<std::size_t>(id)]));
      return 0;
    }
    patterns[i] = callable.children[0];
    current = remaining(current, 1);
    const NodeId expr = at(args[i]).children[0];
    if (!deferred_argument(expr, env)) {
      const TypeId actual = infer(expr, env, kNoType);
      if (inference_concrete(actual)) {
        collect_substitutions(patterns[i], actual, substitutions);
        deferred_[static_cast<std::size_t>(id)].substitutions = substitutions;
      }
    }
  }
  if (args.empty()) {
    const Type& callable = type(current);
    if (callable.tag != TypeTag::Func || callable.children.size() != 1) {
      fail("Empty call requires a zero-argument function: " +
           inference_label(deferred_[static_cast<std::size_t>(id)]));
      return 0;
    }
    current = callable.children[0];
  }
  if (expected > 0 && inference_concrete(expected)) {
    collect_substitutions(substitute_type(current, substitutions), expected,
                          substitutions);
    deferred_[static_cast<std::size_t>(id)].substitutions = substitutions;
  }
  for (std::size_t i = 0; i < args.size(); ++i) {
    const NodeId expr = at(args[i]).children[0];
    TypeId context = substitute_type(patterns[i], substitutions);
    if (!inference_concrete(context)) {
      Table partial = substitutions.copy();
      const std::vector<NodeId> params =
          deferred_[static_cast<std::size_t>(id)].params;
      for (const NodeId param_id : params) {
        const Node& param = at(param_id);
        if (partial.get(parameter_key(param_id)) < 0 && param.tag == Tag::TypeParam) {
          partial.put(parameter_key(param_id), 0);
        }
      }
      context = substitute_type(context, partial);
      if (!inference_concrete(context)) { context = kNoType; }
    }
    const TypeId actual = infer(expr, env, context);
    if (inference_concrete(actual)) {
      collect_substitutions(patterns[i], actual, substitutions);
      deferred_[static_cast<std::size_t>(id)].substitutions = substitutions;
    }
    deferred_[static_cast<std::size_t>(id)].constraints.add(
        Tag::Constraint, "", {patterns[i], actual});
  }
  deferred_[static_cast<std::size_t>(id)].substitutions = substitutions;
  const TypeId result = defer_state(id, current);
  complete_inference(id);
  return result;
}


void Checker::finish_inference(Scope& env) {
  int previous = -1;
  int completed = 0;
  while (error_.empty() && completed != previous) {
    previous = completed;
    completed = 0;
    for (int i = 0; i < static_cast<int>(deferred_.size()); ++i) {
      complete_inference(i);
      if (deferred_[static_cast<std::size_t>(i)].done) { completed += 1; }
    }
  }
  for (std::size_t index = 0; index < deferred_.size(); ++index) {
    const Deferred& item = deferred_[index];
    if (item.done) { continue; }
    for (const NodeId param_id : item.params) {
      const std::string& name = at(param_id).text;
      const int argument = item.substitutions.get(parameter_key(param_id));
      if (argument < 0 || !inference_concrete(argument)) {
        fail("Cannot infer generic argument " + name + " for function " +
             inference_label(item));
        return;
      }
    }
  }
  for (const TypeId hole : infer_vars_) {
    const TypeId solved = inference_normal(hole);
    if (type(solved).tag == TypeTag::InferVar) {
      fail("Cannot infer generic type argument; add a type annotation or explicit type arguments");
      return;
    }
  }
  if (!error_.empty()) { return; }
  const Table substitutions;
  for (std::size_t i = 0; i < expression_types_.size(); ++i) {
    if (expression_types_[i] >= 0) {
      expression_types_[i] =
          substitute_type(expression_types_[i], substitutions);
    }
  }
  for (auto& declaration : declaration_types_) {
    if (declaration.second >= 0)
      declaration.second = substitute_type(declaration.second, substitutions);
  }
  for (Binding& binding : env.vars.items()) {
    binding.type = substitute_type(binding.type, substitutions);
  }
  for (Function& fn : functions_) {
    if (fn.result >= 0) {
      fn.result = substitute_type(fn.result, substitutions);
    }
  }
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

TypeId Checker::checked(NodeId index, const Scope& env, TypeId expected,
                        const std::string& message) {
  const TypeId actual = infer(index, env, expected);
  if (error_.empty() && !same(actual, expected)) {
    current_span_ = at(index).span;
    has_span_ = true;
    mismatch(message, expected, actual);
  }
  if (error_.empty() && actual > 0 && expected > 0) expected_types_[index] = expected;
  return actual;
}

TypeId Checker::variable(const std::string& name, const Scope& env) {
  const auto pending = pending_functions_.find(name);
  if (env.vars.find(name) < 0 && pending != pending_functions_.end() &&
      at(pending->second).tag == Tag::SDef) {
    require_function(pending->second);
    const auto found = inferred_functions_.vars.find(name);
    return found < 0 ? 0 : inferred_functions_.vars[found].type;
  }
  const int index = env.vars.find(name);
  if (index < 0) {
    if (starts_with(name, "@tensor:")) {
      for (const Function& fn : functions_) {
        if (fn.name == name) { return fn_type(fn); }
      }
    }
    if (records_.get(name) < 0) {
      const int ctor = find_constructor(name);
      if (ctor >= 0) { return constructor_value(ctor, env, {}); }
    }
    fail("Unbound variable: " + name);
    return 0;
  }
  const Binding& binding = env.vars[index];
  if (!binding.initialized) {
    fail("Variable used before initialization: " + name);
  }
  return binding.type;
}

TypeId Checker::fn_type(const Function& fn) {
  TypeId result = fn.declared;
  if (result < 0) { result = fn.result; }
  if (result < 0) {
    result = kUnit;
    if (fn.has_return) { result = 0; }
  }
  return function_type(fn.params, result);
}

TypeId Checker::call(NodeId index, const Scope& env, TypeId expected) {
  const Node& node = at(index);
  const Node& callee = at(node.children[0]);
  if (callee.tag == Tag::EVar && env.vars.find(callee.text) < 0) {
    const auto pending = pending_functions_.find(callee.text);
    if (pending != pending_functions_.end() &&
        at(pending->second).tag == Tag::SDef)
      require_function(pending->second);
  }
  const std::vector<NodeId> args = children_of(node.children[1]);
  std::string label = "<callable>";
  int fn_id = -1;
  if (callee.tag == Tag::EVar) {
    label = callee.text;
    const int binding = env.vars.find(label);
    if (binding >= 0 && env.vars[binding].named_function) {
      fn_id = env.funcs.get(label);
    }
  }
  if (callee.tag == Tag::EVar && label != "cvtInt" && label != "cvtFloat" &&
      label != "cvtDouble") {
    const int ctor = find_constructor(label);
    if (ctor >= 0 && env.vars.find(label) < 0 && fn_id < 0) {
      expression_declarations_[static_cast<std::size_t>(index)] =
          constructors_[static_cast<NodeId>(ctor)].children[0];
      return variant_construct(ctor, args, env, {});
    }
    if (records_.get(label) >= 0 && env.vars.find(label) < 0) {
      expression_declarations_[static_cast<std::size_t>(index)] =
          records_.get(label);
      return construct(label, args, env, {});
    }
  }
  if (callee.tag == Tag::ESubscript) {
    const Node& base = at(callee.children[0]);
    if (base.tag == Tag::EVar) {
      const int ctor = find_constructor(base.text);
      if ((records_.get(base.text) >= 0 || ctor >= 0) &&
          env.vars.find(base.text) < 0) {
        const std::vector<TypeId> arguments =
            expression_type_arguments(callee.children[1], env);
        if (!error_.empty()) { return 0; }
        if (records_.get(base.text) >= 0) {
          expression_declarations_[static_cast<std::size_t>(index)] =
              records_.get(base.text);
          return construct(base.text, args, env, arguments);
        }
        expression_declarations_[static_cast<std::size_t>(index)] =
            constructors_[static_cast<NodeId>(ctor)].children[0];
        return variant_construct(ctor, args, env, arguments);
      }
    }
  }
  for (const NodeId arg_id : args) {
    if (at(arg_id).tag != Tag::PositionalArg) {
      fail("Named arguments are only supported for record constructors");
      return 0;
    }
  }
  if (callee.tag == Tag::EVar &&
      (label == "cvtInt" || label == "cvtFloat" || label == "cvtDouble")) {
    if (args.size() != 1) {
      fail("Conversion function " + label + " expects 1 argument");
      return 0;
    }
    const TypeId arg = infer(at(args[0]).children[0], env, kNoType);
    if (!numeric(arg)) { fail("Expected numeric type"); }
    if (label == "cvtInt") { return kInt; }
    if (label == "cvtFloat") { return kFloat; }
    return kDouble;
  }
  TypeId typ = 0;
  if (fn_id >= 0) {
    const Function& fn = functions_[static_cast<std::size_t>(fn_id)];
    if (fn.checking && fn.declared < 0) {
      fail("Recursive function " + label +
           " requires an explicit return type");
      return 0;
    }
    typ = fn_type(fn);
    expression_types_[static_cast<std::size_t>(node.children[0])] = typ;
  } else {
    typ = infer(node.children[0], env, kNoType);
  }
  if (type(typ).tag == TypeTag::Deferred) {
    return apply_inference(typ, args, env, expected);
  }
  if (type(typ).tag != TypeTag::Func) {
    // Objects with a declared apply member are callable through that member.
    bool has_apply = false;
    const Type& callable = type(typ);
    if ((callable.tag == TypeTag::Record ||
         callable.tag == TypeTag::Variant) &&
        method_ids_.get(callable.text + "\napply") >= 0) {
      has_apply = true;
    }
    if (callable.tag == TypeTag::Trait) {
      const int trait_id = traits_.get(callable.text);
      if (trait_id >= 0) {
        has_apply = find_field(children_of(at(trait_id).children[1]),
                               "apply") >= 0;
      }
    }
    if (has_apply) {
      const TypeId apply_type = method_type(typ, "apply", env);
      if (!error_.empty()) { return 0; }
      if (type(apply_type).tag != TypeTag::Func) {
        fail("apply member of " + label + " is not callable");
        return 0;
      }
      typ = apply_type;
    } else {
      fail("Cannot call non-function value: " + label);
      return 0;
    }
  }
  // A generic constructor value retains its declared parameter binders,
  // rather than Unknown placeholders. Instantiate its callable signature at
  // each application, including aliases such as `val make = Some`.
  const auto signature = type(typ);
  if (!signature.children.empty()) {
    const auto result = type(signature.children.back());
    bool constructor_parameters = false;
    if (result.tag == TypeTag::Record || result.tag == TypeTag::Variant) {
      for (const auto argument : result.children) {
        const auto& symbol = type(argument);
        const auto owner = binder_declarations_.find(symbol.binder);
        if ((symbol.tag == TypeTag::TypeParam || symbol.tag == TypeTag::ConstParam || symbol.tag == TypeTag::ConstPack) &&
            owner != binder_declarations_.end() && owner->second == result.declaration)
          constructor_parameters = true;
      }
    }
    if (constructor_parameters) {
      Table substitutions;
      auto current = typ;
      for (const auto argument : args) {
        const auto function = type(current);
        if (function.tag != TypeTag::Func || function.children.size() <= 1) break;
        const auto actual = infer(at(argument).children[0], env, kNoType);
        collect_substitutions(function.children[0], actual, substitutions);
        current = remaining(current, 1);
      }
      if (expected > 0) collect_substitutions(current, expected, substitutions);
      typ = substitute_type(typ, substitutions);
      expression_types_[static_cast<std::size_t>(node.children[0])] = typ;
    }
  }
  if (args.empty()) {
    if (type(typ).children.size() != 1) {
      fail("Empty call requires a zero-argument function: " + label);
      return 0;
    }
    return type(typ).children[0];
  }
  for (const NodeId arg_id : args) {
    const Type& function = type(typ);
    if (function.tag != TypeTag::Func) {
      fail("Too many arguments in call to " + label);
      return 0;
    }
    if (function.children.size() == 1) {
      fail("Zero-argument function requires an explicit empty call: " + label);
      return 0;
    }
    checked(at(arg_id).children[0], env, function.children[0],
            "Type mismatch in call to " + label);
    typ = remaining(typ, 1);
  }
  return typ;
}

TypeId Checker::resolved(NodeId index, TypeId typ) {
  const TypeId normal = (!error_.empty() && typ == kNoType)
                            ? error_type()
                            : substitute_type(typ, Table());
  expression_types_[static_cast<std::size_t>(index)] = normal;
  return normal;
}

TypeId Checker::infer(NodeId index, const Scope& env, TypeId expected) {
  Site site(active_site_, index);
  if (!error_.empty()) { return 0; }
  const Node& node = at(index);
  if (node.span.line >= 1 && node.span.offset >= 0) {
    current_span_ = node.span;
    has_span_ = true;
  }
  return visit_ast(tree_.arena, index, *this, env, expected);
}

TypeId Checker::visit(NodeView<Tag::ETensorIntrinsic> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  const auto result = annotation(c[0], env);
  for (const auto input : children_of(c[1])) infer(input, env, -1);
  declaration_types_[c[0]] = result;
  return resolved(index, result);
}

TypeId Checker::visit(NodeView<Tag::EInt> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, kInt);
}

TypeId Checker::visit(NodeView<Tag::EFloat> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, kFloat);
}

TypeId Checker::visit(NodeView<Tag::EDouble> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, kDouble);
}

TypeId Checker::visit(NodeView<Tag::EBool> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, kBool);
}

TypeId Checker::visit(NodeView<Tag::EString> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, kString);
}

TypeId Checker::visit(NodeView<Tag::EUnit> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, kUnit);
}

TypeId Checker::visit(NodeView<Tag::EVar> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  TypeId typ = expression_types_[static_cast<std::size_t>(index)];
  const int generic = generic_funcs_.get(node.text);
  if (generic >= 0 && env.vars.find(node.text) < 0) {
    if (typ < 0) {
      typ = defer_generic(index, generic, env);
    }
  } else {
    const int binding = env.vars.find(node.text);
    if (binding >= 0) {
      expression_bindings_[static_cast<std::size_t>(index)] =
          env.vars[binding].id;
    }
    typ = variable(node.text, env);
  }
  inference_context(typ, expected);
  return resolved(index, typ);
}

TypeId Checker::visit(NodeView<Tag::ECall> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node node = view.node;
  const Node original_callee = at(node.children[0]);
  const auto name = original_callee.tag == Tag::ESubscript
      ? at(original_callee.children[0]).text : original_callee.text;
  const auto record = records_.get(name);
  const auto variant = find_constructor(name);
  const auto result = call(index, env, expected);
  if (!error_.empty()) return resolved(index, result);
  CheckedCall call;
  if ((original_callee.tag == Tag::EVar || original_callee.tag == Tag::ESubscript) &&
      env.vars.find(name) < 0 && (record >= 0 || variant >= 0)) {
    call.kind = CallKind::Constructor;
    call.target = record >= 0 ? record : constructors_[variant].children[0];
  } else if (original_callee.tag == Tag::EVar &&
             (name == "cvtInt" || name == "cvtFloat" || name == "cvtDouble")) {
    call.kind = CallKind::NumericCast;
  }
  call.result = result;
  call.callee = expression_types_[node.children[0]];
  for (const auto arg : children_of(node.children[1]))
    call.arguments.push_back(expression_types_[at(arg).children[0]]);
  if (call.callee <= 0 || type(call.callee).tag == TypeTag::Deferred) {
    call.callee = function_type(call.arguments, result);
    resolved(node.children[0], call.callee);
  }
  const auto order = argument_orders_.find(index);
  if (order != argument_orders_.end()) call.argument_order = order->second;
  else for (std::size_t i = 0; i < call.arguments.size(); ++i) call.argument_order.push_back(static_cast<int>(i));
  calls_[index] = std::move(call);
  return resolved(index, result);
}

TypeId Checker::visit(NodeView<Tag::EBinOp> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const auto compare = enum_comparison(index, env, {});
  if (compare == -2)
    return resolved(index, kBool);
  if (compare >= 0) {
    mut(index).tag = Tag::EBool;
    mut(index).text = compare ? "true" : "false";
    mut(index).children.clear();
    return resolved(index, kBool);
  }
  return resolved(index, binary(index, env));
}

TypeId Checker::visit(NodeView<Tag::ELambda> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, lambda(index, env, expected));
}

TypeId Checker::visit(NodeView<Tag::EZeroLambda> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, zero_lambda(index, env, expected));
}

TypeId Checker::visit(NodeView<Tag::EConditional> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  {
    const auto actual = infer(c[0], env, kNoType);
    if (!same(actual, kBool)) mismatch("Conditional expression requires a Bool condition", kBool, actual);
  }
  const TypeId selected = infer(c[1], env, expected);
  if (expected >= 0 && !same(selected, expected)) {
    mismatch("Conditional branch does not match the expected type", expected, selected);
  }
  TypeId alternative_expected = expected;
  if (alternative_expected < 0) {
    alternative_expected = selected;
  }
  const TypeId alternative = infer(c[2], env, alternative_expected);
  if (expected >= 0 && !same(alternative, expected)) {
    mismatch("Conditional branch does not match the expected type", expected, alternative);
  }
  if (expected > 0) {
    return resolved(index, expected);
  }
  if (!equivalent(selected, alternative) && selected != 0 && alternative != 0) {
    mismatch("Conditional branches must have the same type", selected, alternative);
  }
  return resolved(index, selected);
}

TypeId Checker::visit(NodeView<Tag::EUnaryOp> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  TypeId result = infer(c[0], env, kNoType);
  if (node.text == "BitNot" && (type(result).tag == TypeTag::Record ||
                                type(result).tag == TypeTag::Variant ||
                                type(result).tag == TypeTag::Trait)) {
    const Type& method = type(method_type(result, "__invert__", env));
    if (method.tag != TypeTag::Func || method.children.size() != 1) {
      fail("Operator overload __invert__ must not take arguments besides self");
      return 0;
    }
    return resolved(index, method.children[0]);
  }
  if (node.text == "Not") {
    if (!same(result, kBool)) {
      fail("Expected boolean type");
    }
    result = kBool;
  }
  if (node.text == "BitNot") {
    if (!same(result, kInt)) {
      fail("Expected integer type");
    }
    result = kInt;
  }
  if (node.text == "Neg" && !numeric(result)) {
    fail("Expected numeric type");
  }
  return resolved(index, result);
}

TypeId Checker::visit(NodeView<Tag::ETupleLiteral> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  const Tag tag = node.tag;
  const std::vector<NodeId> items = children_of(c[0]);
  std::vector<TypeId> types;
  if (expected > 0 && new_relation(expected)) {
    const Type& target = type(expected);
    if ((tag == Tag::EArrayLiteral && target.tag == TypeTag::Array) ||
        (tag == Tag::ETupleLiteral && target.tag == TypeTag::Tuple &&
         target.children.size() == items.size())) {
      for (std::size_t i = 0; i < items.size(); ++i) {
        TypeId element = target.children[0];
        if (target.tag == TypeTag::Tuple) {
          element = target.children[i];
        }
        checked(items[i], env, element,
                "Type mismatch in contextual literal element");
      }
      return resolved(index, expected);
    }
  }
  for (const NodeId item : items) {
    types.push_back(infer(item, env, kNoType));
  }
  if (tag == Tag::ETupleLiteral) {
    return resolved(index, intern(TypeTag::Tuple, std::move(types)));
  }
  if (items.empty()) {
    if (expected > 0 && type(expected).tag == TypeTag::Array)
      return resolved(index, expected);
    fail("Array literal cannot be empty");
    return 0;
  }
  for (std::size_t i = 1; i < types.size(); ++i) {
    if (!equivalent(types[i], types[0])) {
      mismatch("Array literal elements must have the same type", types[0], types[i]);
    }
  }
  return resolved(index, intern(TypeTag::Array, {types[0]}));
}

TypeId Checker::visit(NodeView<Tag::EArrayLiteral> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  const Tag tag = node.tag;
  const std::vector<NodeId> items = children_of(c[0]);
  std::vector<TypeId> types;
  if (expected > 0 && new_relation(expected)) {
    const Type& target = type(expected);
    if ((tag == Tag::EArrayLiteral && target.tag == TypeTag::Array) ||
        (tag == Tag::ETupleLiteral && target.tag == TypeTag::Tuple &&
         target.children.size() == items.size())) {
      for (std::size_t i = 0; i < items.size(); ++i) {
        TypeId element = target.children[0];
        if (target.tag == TypeTag::Tuple) {
          element = target.children[i];
        }
        checked(items[i], env, element,
                "Type mismatch in contextual literal element");
      }
      return resolved(index, expected);
    }
  }
  for (const NodeId item : items) {
    types.push_back(infer(item, env, kNoType));
  }
  if (tag == Tag::ETupleLiteral) {
    return resolved(index, intern(TypeTag::Tuple, std::move(types)));
  }
  if (items.empty()) {
    if (expected > 0 && type(expected).tag == TypeTag::Array)
      return resolved(index, expected);
    fail("Array literal cannot be empty");
    return 0;
  }
  for (std::size_t i = 1; i < types.size(); ++i) {
    if (!equivalent(types[i], types[0])) {
      mismatch("Array literal elements must have the same type", types[0], types[i]);
    }
  }
  return resolved(index, intern(TypeTag::Array, {types[0]}));
}

TypeId Checker::visit(NodeView<Tag::ENewArray> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  const TypeId element = annotation(c[0], env);
  {
    const auto actual = infer(c[1], env, kNoType);
    if (!same(actual, kInt)) mismatch("Expected integer type", kInt, actual);
  }
  const Node& init = at(c[2]);
  if (init.tag == Tag::Some) {
    {
    const auto actual = infer(init.children[0], env, kNoType);
    if (!same(actual, element)) mismatch("Type mismatch in array initializer", element, actual);
  }
  } else {
    const TypeTag element_tag = type(element).tag;
    if (element == 0 || element_tag == TypeTag::Tuple ||
        element_tag == TypeTag::Func || element_tag == TypeTag::Iterator ||
        element_tag == TypeTag::Record || element_tag == TypeTag::Variant ||
        element_tag == TypeTag::Trait || element_tag == TypeTag::Union ||
        element_tag == TypeTag::EnumDomain ||
        element_tag == TypeTag::EnumValue || element_tag == TypeTag::Tensor) {
      fail("Array element type requires a default value");
    }
  }
  return resolved(index, intern(TypeTag::Array, {element}));
}

TypeId Checker::visit(NodeView<Tag::ESubscript> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  const Node& callee = at(c[0]);
  if (callee.tag == Tag::EVar) {
    const int generic = generic_funcs_.get(callee.text);
    if (generic >= 0 && env.vars.find(callee.text) < 0) {
      const std::vector<TypeId> arguments =
          expression_type_arguments(c[1], env, tensor_template(generic));
      const auto base = c[0];
      const TypeId typ = generic_type(generic, arguments, env);
      resolved(base, typ);
      if (error_.empty() &&
          (tensor_template(generic) || constant_template(generic) ||
           bounds_template(generic)) &&
          !symbolic_types_) {
        const std::string name = tensor_instance(generic, arguments, env);
        mut(index) = Node{Tag::EVar, name, {}, at(index).span};
      }
      return resolved(index, typ);
    }
    const int ctor = find_constructor(callee.text);
    if (ctor >= 0 && env.vars.find(callee.text) < 0) {
      const auto base = c[0];
      const auto result = constructor_value(ctor, env, expression_type_arguments(c[1], env));
      resolved(base, result);
      return resolved(index, result);
    }
  }
  const std::vector<NodeId> indices = children_of(c[1]);
  if (indices.size() != 1) {
    fail("Array access expects exactly one index");
    return 0;
  }
  {
    const auto actual = infer(indices[0], env, kNoType);
    if (!same(actual, kInt)) mismatch("Expected integer type", kInt, actual);
  }
  const TypeId base = infer(c[0], env, kNoType);
  if (base == 0) {
    return resolved(index, 0);
  }
  if (type(base).tag != TypeTag::Array) {
    fail("Expected array value");
    return 0;
  }
  return resolved(index, type(base).children[0]);
}

TypeId Checker::visit(NodeView<Tag::EFieldAccess> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  const TypeId cached = expression_types_[static_cast<std::size_t>(index)];
  if (cached >= 0 && method_ids_.get("@infer:type:" + decimal(cached)) >= 0) {
    inference_context(cached, expected);
    return cached;
  }
  const TypeId base = infer(c[0], env, kNoType);
  const Type& typ = type(base);
  if (typ.tag == TypeTag::TypeParam &&
      node.text.compare(0, 7, "@trait:") != 0) {
    const auto bound = env.bounds.get(decimal(base));
    if (bound > 0 && type(bound).tag == TypeTag::Trait)
      mut(index).text = trait_dispatch(type(bound).text, node.text);
  }
  if (base == 0) {
    return resolved(index, 0);
  }
  // A function value exposes its built-in apply member; `f.apply(args)`
  // therefore has the same call behavior as `f(args)`.
  if (typ.tag == TypeTag::Func && node.text == "apply") {
    members_.push_back({index, base, node.text, base, -1, -1, node.text});
    return resolved(index, base);
  }
  if (typ.tag == TypeTag::Record) {
    const NodeId f = field(base, node.text);
    if (f >= 0) {
      expression_declarations_[static_cast<std::size_t>(index)] = f;
      const auto result = annotation(at(f).children[1], record_scope(base, env));
      record_field(base, node.text, result);
      return resolved(index, result);
    }
  }
  const int method_id = method_ids_.get(typ.text + "\n" + node.text);
  if (method_id >= 0) {
    expression_declarations_[static_cast<std::size_t>(index)] =
        methods_[static_cast<NodeId>(method_id)].children[0];
  }
  const TypeId method = method_type(base, node.text, env);
  inference_context(method, expected);
  return resolved(index, method);
}

TypeId Checker::visit(NodeView<Tag::EMatch> view,
                      [[maybe_unused]] const Scope& env,
                      [[maybe_unused]] TypeId expected) {
  const NodeId index = view.id;
  return resolved(index, match_expression(index, env, expected));
}

TypeId Checker::lambda(NodeId index, const Scope& env, TypeId expected) {
  const Node& node = at(index);
  const Node& param = at(node.children[0]);
  const Node& param_annotation = at(param.children[1]);
  TypeId typ = kNoType;
  TypeId body_expected = kNoType;
  if (expected >= 0 && type(expected).tag == TypeTag::Func &&
      type(expected).children.size() > 1) {
    body_expected = remaining(expected, 1);
  }
  if (param_annotation.tag == Tag::Some) {
    typ = annotation(param_annotation.children[0], env);
  } else if (expected >= 0 && type(expected).tag == TypeTag::Func &&
             type(expected).children.size() > 1) {
    typ = type(expected).children[0];
    body_expected = remaining(expected, 1);
  } else {
    fail("Cannot infer parameter type of lambda parameter " + param.text);
    return 0;
  }
  Scope inner = scope(env, -1, 0);
  inner.vars.put(Binding{param.text, typ,
                         at(param.children[0]).tag == Tag::Mutable, true,
                         false});
  const TypeId body = infer(node.children[1], inner, body_expected);
  if (body_expected >= 0 && !same(body, body_expected)) {
    mismatch("Type mismatch in lambda", body_expected, body);
  }
  return function_type({typ}, body);
}

TypeId Checker::zero_lambda(NodeId index, const Scope& env, TypeId expected) {
  const Node& node = at(index);
  TypeId body_expected = kNoType;
  if (expected >= 0 && type(expected).tag == TypeTag::Func &&
      type(expected).children.size() == 1) {
    body_expected = type(expected).children[0];
  }
  Scope inner = scope(env, -1, 0);
  const TypeId body = infer(node.children[0], inner, body_expected);
  if (body_expected >= 0 && !same(body, body_expected)) {
    mismatch("Type mismatch in lambda", body_expected, body);
  }
  return function_type({}, body);
}

TypeId Checker::numeric_pair(TypeId left, TypeId right) {
  if (!numeric(left) || !numeric(right)) {
    fail("Expected numeric type");
    return 0;
  }
  if (left != 0 && right != 0 && left != right) {
    mismatch("Numeric operands must have the same type", left, right);
  }
  if (left == 0) { return right; }
  return left;
}

TypeId Checker::binary(NodeId index, const Scope& env) {
  const Node& node = at(index);
  const std::string& op = node.text;
  const TypeId left = infer(node.children[0], env, kNoType);
  const TypeId right = infer(node.children[1], env, kNoType);
  if (op == "Pipe" && type(right).tag == TypeTag::Deferred) {
    const NodeId arg =
        add_node(Tag::PositionalArg, "", {node.children[0]});
    return apply_inference(right, {arg}, env, kNoType);
  }
  return binary_types(op, left, right, env);
}

namespace {
const char* binary_method_name(const std::string& op) {
  if (op == "Add") { return "__add__"; }
  if (op == "Sub") { return "__sub__"; }
  if (op == "Mul") { return "__mul__"; }
  if (op == "Div") { return "__div__"; }
  if (op == "Mod") { return "__mod__"; }
  if (op == "BitAnd") { return "__and__"; }
  if (op == "BitOr") { return "__or__"; }
  if (op == "BitXor") { return "__xor__"; }
  if (op == "Shl") { return "__lshift__"; }
  if (op == "GtGt") { return "__rshift__"; }
  if (op == "Lt") { return "__lt__"; }
  if (op == "Le") { return "__le__"; }
  if (op == "Gt") { return "__gt__"; }
  if (op == "Ge") { return "__ge__"; }
  if (op == "Eq") { return "__eq__"; }
  if (op == "Ne") { return "__ne__"; }
  return "";
}
}  // namespace

TypeId Checker::binary_types(const std::string& op, TypeId left, TypeId right,
                             const Scope& env) {
  const Type& left_type = type(left);
  const Type& right_type = type(right);
  if (op == "Add" && (left_type.tag == TypeTag::Tensor ||
                      right_type.tag == TypeTag::Tensor)) {
    return tensor_add_type(left, right);
  }
  if (op == "Div") {
    const auto scalar = [](TypeTag tag) {
      return tag == TypeTag::Int || tag == TypeTag::Float ||
             tag == TypeTag::Double;
    };
    if (left_type.tag == TypeTag::Tensor && scalar(right_type.tag))
      return left;
    if (right_type.tag == TypeTag::Tensor && scalar(left_type.tag))
      return right;
  }
  const std::string method_name = binary_method_name(op);
  bool overload = !method_name.empty();
  if ((op == "Eq" || op == "Ne") && left_type.tag != TypeTag::Trait &&
      method_ids_.get(left_type.text + "\n" + method_name) < 0) {
    overload = false;
  }
  if ((left_type.tag == TypeTag::Record ||
       left_type.tag == TypeTag::Variant ||
       left_type.tag == TypeTag::Trait) &&
      overload) {
    const Type& method = type(method_type(left, method_name, env));
    if (method.tag != TypeTag::Func || method.children.size() != 2) {
      fail("Operator overload " + method_name +
           " must take exactly one argument besides self");
      return 0;
    }
    if (!same(right, method.children[0])) {
      mismatch("Type mismatch in operator overload " + method_name, method.children[0], right);
    }
    return method.children[1];
  }
  if (op == "And" || op == "Or") {
    if (!same(left, kBool)) { mismatch("Expected boolean type", kBool, left); }
    if (!same(right, kBool)) { mismatch("Expected boolean type", kBool, right); }
    return kBool;
  }
  if (op == "Eq" || op == "Ne") {
    if (type(left).tag == TypeTag::Union) {
      const auto signature = method_type(left, method_name, env);
      if (!error_.empty()) return 0;
      const auto args = type(signature).children;
      if (args.size() != 2 || !same(right, args[0]) || args[1] != kBool) {
        fail("Union equality argument does not match the common signature");
        return 0;
      }
      return kBool;
    }
    if (type(right).tag == TypeTag::Union) {
      fail("Union equality requires a union receiver");
      return 0;
    }
    if (!equivalent(left, right) && left != 0 && right != 0) {
      mismatch("Expected both sides of == to have the same type", left, right);
    }
    return kBool;
  }
  if (op == "Lt" || op == "Le" || op == "Gt" || op == "Ge") {
    numeric_pair(left, right);
    return kBool;
  }
  if (op == "Pipe") {
    const Type& fn = type(right);
    if (fn.tag != TypeTag::Func || fn.children.size() <= 1) {
      fail("Expected a function accepting an argument in |>");
      return 0;
    }
    if (!same(left, fn.children[0])) {
      mismatch("Type mismatch in |> operator", fn.children[0], left);
    }
    return remaining(right, 1);
  }
  if (op == "GtGt" && (left_type.tag == TypeTag::Func ||
                       right_type.tag == TypeTag::Func)) {
    const Type& a = type(left);
    const Type& b = type(right);
    if (a.tag != TypeTag::Func || b.tag != TypeTag::Func ||
        a.children.size() <= 1 || b.children.size() <= 1) {
      fail("Function composition expects two callable values");
      return 0;
    }
    if (!same(remaining(left, 1), b.children[0])) {
      mismatch("Type mismatch in >> operator", b.children[0], remaining(left, 1));
    }
    return function_type({a.children[0]}, remaining(right, 1));
  }
  if (op == "Add") {
    if ((left == kString && same(right, kString)) ||
        (right == kString && same(left, kString))) {
      return kString;
    }
    if (left == kString || right == kString) {
      fail("Operands to + must both be numeric or both be strings");
      return 0;
    }
    return numeric_pair(left, right);
  }
  if (op == "Mod") {
    if (left == 0 && right == 0) { return 0; }
    if (same(left, kInt) && same(right, kInt)) { return kInt; }
    if (same(left, kString) &&
        (right == 0 || type(right).tag == TypeTag::Tuple)) {
      return kString;
    }
    fail("Operands to % must both be Int or be String and Tuple");
    return 0;
  }
  if (op == "BitAnd" || op == "BitOr" || op == "BitXor" || op == "Shl" ||
      op == "GtGt") {
    if (!same(left, kInt) || !same(right, kInt)) {
      fail("Bitwise operands must both be Int");
    }
    return kInt;
  }
  return numeric_pair(left, right);
}

// ---------------------------------------------------------------------------
// Patterns and matches
// ---------------------------------------------------------------------------

void Checker::check_pattern(
    NodeId pattern, TypeId expected, const Scope& field_scope, Table& names,
    std::vector<std::pair<std::string, TypeId>>& out, bool top_level) {
  Site site(active_site_, pattern);
  if (!error_.empty()) { return; }
  const Node& node = at(pattern);
  if (node.span.line >= 1 && node.span.offset >= 0) {
    current_span_ = node.span;
    has_span_ = true;
  }
  expected = inference_normal(expected);
  expression_types_[static_cast<std::size_t>(pattern)] = expected;
  // A visible constructor in a nested position is a constructor test, not a
  // fresh binding that silently matches every value. Resolve the ambiguous
  // bare-name parser form once so coverage and codegen see the same pattern.
  if ((node.tag == Tag::PBind || node.tag == Tag::Name) &&
      (find_constructor(node.text) != -1 || records_.get(node.text) >= 0)) {
    const NodeId fields = add_node(Tag::List, "", {});
    mut(pattern).tag = Tag::PConstructor;
    mut(pattern).children = {fields};
  }
  if (node.tag == Tag::PTypeBind) {
    const auto target = annotation(node.children[0], field_scope);
    if (!error_.empty()) return;
    if (!pattern_type_testable(types_, declarations_, target)) {
      fail("Type pattern target is not reliably runtime-testable");
      return;
    }
    const auto members = type(expected).tag == TypeTag::Union
                             ? type(expected).children
                             : std::vector<TypeId>{expected};
    if (std::none_of(members.begin(), members.end(), [&](TypeId member) {
          return equivalent(member, target);
        })) {
      fail("Type pattern cannot match the scrutinee type");
      return;
    }
    if ((type(target).tag == TypeTag::Record ||
         type(target).tag == TypeTag::Variant) &&
        std::any_of(members.begin(), members.end(), [&](TypeId member) {
          return type(member).tag == TypeTag::Trait;
        })) {
      fail("Type pattern overlaps an opaque trait member");
      return;
    }
    declaration_types_[pattern] = target;
    declaration_types_[node.children[0]] = target;
    expected = target;
  } else if (type(expected).tag == TypeTag::Union &&
             node.tag != Tag::PWildcard && node.tag != Tag::PBind &&
             node.tag != Tag::Name) {
    TypeId selected = kNoType;
    const auto members = type(expected).children;
    for (const auto member : members) {
      const auto& candidate = type(member);
      bool matches =
          (node.tag == Tag::PInt && candidate.tag == TypeTag::Int) ||
          (node.tag == Tag::PString && candidate.tag == TypeTag::String) ||
          (node.tag == Tag::PBool && candidate.tag == TypeTag::Bool) ||
          (node.tag == Tag::PUnit && candidate.tag == TypeTag::Unit) ||
          (node.tag == Tag::PTuple && candidate.tag == TypeTag::Tuple);
      if (node.tag == Tag::PConstructor) {
        const auto ctor = find_constructor(node.text);
        matches =
            (candidate.tag == TypeTag::Record && candidate.text == node.text) ||
            (candidate.tag == TypeTag::Variant && ctor >= 0 &&
             at(constructors_[ctor].children[1]).text == candidate.text);
      }
      if (!matches) continue;
      if (selected >= 0) {
        fail("Pattern cannot distinguish erased union members");
        return;
      }
      selected = member;
    }
    if (selected < 0) {
      fail("Pattern cannot match any union member");
      return;
    }
    const auto tag = type(selected).tag;
    if (tag == TypeTag::Tuple &&
        std::any_of(members.begin(), members.end(), [&](TypeId member) {
          const auto other = type(member).tag;
          return other == TypeTag::TypeParam || other == TypeTag::Self ||
                 other == TypeTag::Deferred || other == TypeTag::InferVar ||
                 other == TypeTag::Unknown;
        })) {
      fail("Pattern cannot distinguish erased union members");
      return;
    }
    if ((tag == TypeTag::Record || tag == TypeTag::Variant) &&
        (!pattern_type_testable(types_, declarations_, selected) ||
         std::any_of(members.begin(), members.end(), [&](TypeId member) {
           return type(member).tag == TypeTag::Trait;
         }))) {
      fail("Pattern cannot reliably distinguish erased union members");
      return;
    }
    declaration_types_[pattern] = selected;
    expected = selected;
  }
  visit_ast(tree_.arena, pattern, *this, expected, field_scope, names, out, top_level);
}

void Checker::visit(
    NodeView<Tag::PWildcard>, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  [[maybe_unused]] const Type& typ = type(expected);
  return;
}

void Checker::visit(
    NodeView<Tag::Name> view, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  const Node& node = view.node;
  [[maybe_unused]] const Type& typ = type(expected);
  if (names.get(node.text) >= 0) {
    fail("Duplicate pattern binding: " + node.text);
    return;
  }
  names.put(node.text, 1);
  out.emplace_back(node.text, expected);
  return;
}

void Checker::visit(
    NodeView<Tag::PBind> view, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  const Node& node = view.node;
  [[maybe_unused]] const Type& typ = type(expected);
  if (names.get(node.text) >= 0) {
    fail("Duplicate pattern binding: " + node.text);
    return;
  }
  names.put(node.text, 1);
  out.emplace_back(node.text, expected);
  return;
}

void Checker::visit(NodeView<Tag::PTypeBind> view, TypeId expected,
                    const Scope&, Table& names,
                    std::vector<std::pair<std::string, TypeId>>& out, bool) {
  if (view.node.text == "_") return;
  if (names.get(view.node.text) >= 0) {
    fail("Duplicate pattern binding: " + view.node.text);
    return;
  }
  names.put(view.node.text, 1);
  out.emplace_back(view.node.text, expected);
}

void Checker::visit(
    NodeView<Tag::PInt>, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  [[maybe_unused]] const Type& typ = type(expected);
  if (!same(expected, kInt)) {
    fail("Pattern literal is not an Int");
  }
  return;
}

void Checker::visit(
    NodeView<Tag::PString>, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  [[maybe_unused]] const Type& typ = type(expected);
  if (!same(expected, kString)) {
    fail("Pattern literal is not a String");
  }
  return;
}

void Checker::visit(
    NodeView<Tag::PBool>, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  [[maybe_unused]] const Type& typ = type(expected);
  if (!same(expected, kBool)) {
    fail("Pattern literal is not a Bool");
  }
  return;
}

void Checker::visit(
    NodeView<Tag::PUnit>, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  [[maybe_unused]] const Type& typ = type(expected);
  if (!same(expected, kUnit)) {
    fail("Pattern literal is not Unit");
  }
  return;
}

void Checker::visit(
    NodeView<Tag::PTuple> view, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  const Node& node = view.node;
  [[maybe_unused]] const Type& typ = type(expected);
  if (typ.tag != TypeTag::Tuple) {
    fail("Tuple pattern does not match a non-tuple value");
    return;
  }
  const std::vector<NodeId> items = children_of(node.children[0]);
  if (items.size() != typ.children.size()) {
    fail("Tuple pattern arity mismatch");
    return;
  }
  for (std::size_t i = 0; i < items.size(); ++i) {
    check_pattern(items[i], typ.children[i], field_scope, names, out, false);
  }
  return;
}

void Checker::visit(
    NodeView<Tag::PConstructor> view, [[maybe_unused]] TypeId expected,
    [[maybe_unused]] const Scope& field_scope, [[maybe_unused]] Table& names,
    [[maybe_unused]] std::vector<std::pair<std::string, TypeId>>& out,
    [[maybe_unused]] bool top_level) {
  const Node& node = view.node;
  [[maybe_unused]] const Type& typ = type(expected);
  std::vector<NodeId> fields;
  Scope inner = field_scope;
  if (typ.tag == TypeTag::Record) {
    if (node.text != typ.text) {
      fail("Record pattern " + node.text + " does not match record type " +
           typ.text);
      return;
    }
    fields = record_fields(typ.text);
    expression_declarations_[static_cast<std::size_t>(view.id)] =
        records_.get(typ.text);
    inner = record_scope(expected, field_scope);
  } else if (typ.tag == TypeTag::Variant || typ.tag == TypeTag::EnumDomain ||
             typ.tag == TypeTag::EnumValue) {
    const int ctor = find_constructor(node.text);
    if (ctor == -2) {
      fail("Ambiguous constructor name: " + node.text);
      return;
    }
    if (ctor < 0) {
      fail("Unbound constructor: " + node.text);
      return;
    }
    const Node& ctor_node = constructors_[ctor];
    const std::string& owner_name = at(ctor_node.children[1]).text;
    if (typ.tag == TypeTag::EnumValue && ctor_node.text != typ.text) {
      fail("Constructor does not match enum case type " + typ.text);
      return;
    }
    const std::string expected_owner =
        typ.tag == TypeTag::EnumValue ? enum_owner(typ.text) : typ.text;
    if (owner_name != expected_owner) {
      fail("Constructor " + node.text + " does not belong to variant type " +
           typ.text);
      return;
    }
    fields = constructor_fields(ctor);
    expression_declarations_[static_cast<std::size_t>(view.id)] =
        ctor_node.children[0];
    const Node& definition = at(variants_.get(owner_name));
    inner = parameter_scope(field_scope, children_of(definition.children[0]),
                            typ.children);
  } else {
    fail("match expects a variant or record value");
    return;
  }
  (void)top_level;
  const std::vector<NodeId> bindings = children_of(node.children[0]);
  Table field_names;
  for (const NodeId binding_id : bindings) {
    const Node& binding = at(binding_id);
    if (field_names.get(binding.text) >= 0) {
      fail("Duplicate pattern field: " + binding.text);
      return;
    }
    field_names.put(binding.text, 1);
    const NodeId field_id = find_field(fields, binding.text);
    if (field_id < 0) {
      fail("Unknown field " + binding.text + " in pattern for constructor " +
           node.text);
      return;
    }
    expression_declarations_[static_cast<std::size_t>(binding_id)] = field_id;
    check_pattern(binding.children[0],
                  annotation(at(field_id).children[1], inner), inner, names,
                  out, false);
  }
  return;
}

std::vector<PatternConstructor> Checker::pattern_constructors(
    TypeId owner, const Scope& env) {
  owner = inference_normal(owner);
  const Type& typ = type(owner);
  if (typ.tag == TypeTag::Union) {
    std::vector<PatternConstructor> result;
    for (auto member : typ.children)
      result.push_back({"union:" + decimal(member), {member}, {}});
    return result;
  }
  if (typ.tag == TypeTag::Bool) {
    return {{"PBool:true", {}, {}}, {"PBool:false", {}, {}}};
  }
  if (typ.tag == TypeTag::Unit) { return {{"PUnit:", {}, {}}}; }
  if (typ.tag == TypeTag::Tuple) { return {{"tuple", typ.children, {}}}; }
  std::vector<PatternConstructor> result;
  const auto add = [&](const std::string& name,
                       const std::vector<NodeId>& fields, const Scope& scope) {
    PatternConstructor ctor{"ctor:" + name, {}, fields};
    for (const NodeId field : fields) {
      ctor.types.push_back(annotation(at(field).children[1], scope));
    }
    result.push_back(std::move(ctor));
  };
  if (typ.tag == TypeTag::Record) {
    add(typ.text, record_fields(typ.text), record_scope(owner, env));
  } else if (typ.tag == TypeTag::Variant || typ.tag == TypeTag::EnumDomain ||
             typ.tag == TypeTag::EnumValue) {
    const std::string name =
        typ.tag == TypeTag::EnumValue ? enum_owner(typ.text) : typ.text;
    const Node& definition = at(variants_.get(name));
    const Scope scope = parameter_scope(
        env, children_of(definition.children[0]), typ.children);
    for (const NodeId id : children_of(definition.children[1])) {
      const Node& ctor = at(id);
      if (typ.tag != TypeTag::EnumValue || ctor.text == typ.text) {
        add(ctor.text, children_of(ctor.children[0]), scope);
      }
    }
  }
  // Other types have an open domain: finite literals cannot exhaust it.
  return result;
}

CoveragePattern Checker::coverage_pattern(NodeId pattern, TypeId owner,
                                           const Scope& env) {
  const Node& node = at(pattern);
  if (node.tag == Tag::PWildcard || node.tag == Tag::PBind ||
      node.tag == Tag::Name) {
    return {};
  }
  if (type(owner).tag == TypeTag::Union) {
    const auto selected = declaration_types_.find(pattern);
    if (selected == declaration_types_.end()) {
      fail("Missing checked union pattern target");
      return {};
    }
    return {"union:" + decimal(selected->second),
            {coverage_pattern(pattern, selected->second, env)}};
  }
  if (node.tag == Tag::PTypeBind) return {};
  if (node.tag != Tag::PConstructor && node.tag != Tag::PTuple) {
    const std::string value = node.tag == Tag::PInt && node.text == "-0"
                                  ? "0" : node.text;
    return {std::string(tag_name(node.tag)) + ":" + value, {}};
  }
  CoveragePattern result{
      node.tag == Tag::PTuple ? "tuple" : "ctor:" + node.text, {}};
  for (const auto& ctor : pattern_constructors(owner, env)) {
    if (ctor.key != result.constructor) { continue; }
    result.fields.resize(ctor.types.size());
    const std::vector<NodeId> items = children_of(node.children[0]);
    for (std::size_t i = 0; i < items.size(); ++i) {
      NodeId sub = items[i];
      std::size_t field = i;
      if (node.tag == Tag::PConstructor) {
        const Node& binding = at(items[i]);
        sub = binding.children[0];
        field = 0;
        while (field < ctor.fields.size() &&
               at(ctor.fields[field]).text != binding.text) { ++field; }
      }
      if (field < ctor.types.size()) {
        result.fields[field] = coverage_pattern(sub, ctor.types[field], env);
      }
    }
    break;
  }
  return result;
}

void Checker::validate_pattern_exhaustiveness(
    TypeId owner, const std::vector<NodeId>& cases, const Scope& env) {
  if (!error_.empty() || owner == 0) { return; }
  using Row = std::vector<CoveragePattern>;
  using Matrix = std::vector<Row>;
  // Specialize a pattern matrix by its first constructor. Wildcards expand
  // into wildcard fields; rows for other constructors cannot match it.
  const auto specialize = [](const Matrix& matrix, const PatternConstructor& ctor) {
    Matrix result;
    for (const Row& row : matrix) {
      if (!row[0].constructor.empty() && row[0].constructor != ctor.key) {
        continue;
      }
      Row next = row[0].constructor.empty()
                     ? Row(ctor.types.size()) : row[0].fields;
      next.insert(next.end(), row.begin() + 1, row.end());
      result.push_back(std::move(next));
    }
    return result;
  };
  std::size_t steps = 0;
  std::function<bool(const Matrix&, const Row&, const std::vector<TypeId>&,
                     std::size_t)> useful;
  useful = [&](const Matrix& matrix, const Row& row,
               const std::vector<TypeId>& types, std::size_t depth) -> bool {
    if (!error_.empty()) { return true; }
    // Fail closed on pathological products instead of accepting an unproved
    // match or exhausting the compiler stack.
    if (++steps > 100000 || depth > 256) {
      fail("Match coverage analysis limit exceeded");
      return true;
    }
    if (matrix.empty()) { return true; }
    if (row.empty()) { return false; }
    for (const Row& previous : matrix) {
      if (std::all_of(previous.begin(), previous.end(),
                      [](const CoveragePattern& p) {
                        return p.constructor.empty();
                      })) { return false; }
    }
    const auto constructors = pattern_constructors(types[0], env);
    const auto descend = [&](const PatternConstructor& ctor, Row fields) {
      fields.insert(fields.end(), row.begin() + 1, row.end());
      std::vector<TypeId> nested = ctor.types;
      nested.insert(nested.end(), types.begin() + 1, types.end());
      return useful(specialize(matrix, ctor), fields, nested, depth + 1);
    };
    if (!row[0].constructor.empty()) {
      PatternConstructor selected{row[0].constructor, {}, {}};
      for (const auto& ctor : constructors) {
        if (ctor.key == selected.key) { selected = ctor; break; }
      }
      return descend(selected, row[0].fields);
    }
    bool complete = !constructors.empty();
    for (const auto& ctor : constructors) {
      const bool present = std::any_of(matrix.begin(), matrix.end(),
          [&](const Row& previous) { return previous[0].constructor == ctor.key; });
      if (!present) { complete = false; break; }
    }
    if (complete) {
      for (const auto& ctor : constructors) {
        if (descend(ctor, Row(ctor.types.size()))) { return true; }
      }
      return false;
    }
    Matrix defaults;
    for (const Row& previous : matrix) {
      if (previous[0].constructor.empty()) {
        defaults.emplace_back(previous.begin() + 1, previous.end());
      }
    }
    return useful(defaults, Row(row.begin() + 1, row.end()),
                  std::vector<TypeId>(types.begin() + 1, types.end()), depth + 1);
  };
  Matrix previous;
  std::size_t witness_steps = 0;
  std::function<std::string(TypeId)> default_value;
  default_value = [&](TypeId id) -> std::string {
    const Type& node = type(inference_normal(id));
    switch (node.tag) {
      case TypeTag::Bool: return "true";
      case TypeTag::Unit: return "unit";
      case TypeTag::Int: return "0";
      case TypeTag::Float: return "0.0f";
      case TypeTag::Double: return "0.0";
      case TypeTag::String: return "\"\"";
      case TypeTag::Tuple: {
        std::string out = "(";
        for (std::size_t i = 0; i < node.children.size(); ++i) {
          if (i) out += ", ";
          out += default_value(node.children[i]);
        }
        return out + ")";
      }
      case TypeTag::Union:
        return node.children.empty() ? "_" : default_value(node.children[0]);
      case TypeTag::Record:
      case TypeTag::Variant: {
        const auto ctors = pattern_constructors(id, env);
        if (ctors.empty()) return "_";
        std::string out = ctors[0].key.rfind("ctor:", 0) == 0
                              ? ctors[0].key.substr(5) : ctors[0].key;
        if (!ctors[0].fields.empty()) {
          out += " { ";
          for (std::size_t i = 0; i < ctors[0].fields.size(); ++i) {
            if (i) out += ", ";
            out += at(ctors[0].fields[i]).text + " = _";
          }
          out += " }";
        }
        return out;
      }
      default: return "_";
    }
  };
  const auto display_constructor = [&](const PatternConstructor& ctor,
                                       std::vector<std::string> values) {
    if (ctor.key.rfind("PBool:", 0) == 0) return ctor.key.substr(6);
    if (ctor.key.rfind("PUnit:", 0) == 0) return std::string("unit");
    if (ctor.key == "tuple") {
      std::string out = "(";
      for (std::size_t i = 0; i < values.size(); ++i) {
        if (i) out += ", ";
        out += values[i];
      }
      return out + ")";
    }
    std::string out = ctor.key.rfind("ctor:", 0) == 0
                          ? ctor.key.substr(5) : ctor.key;
    if (values.empty()) return out;
    out += " { ";
    for (std::size_t i = 0; i < values.size(); ++i) {
      if (i) out += ", ";
      out += (i < ctor.fields.size() ? at(ctor.fields[i]).text : "_");
      out += " = " + values[i];
    }
    return out + " }";
  };
  std::function<std::string(const Matrix&, const std::vector<TypeId>&,
                            std::size_t)>
      witness;
  witness = [&](const Matrix& matrix, const std::vector<TypeId>& types,
                std::size_t depth) -> std::string {
    if (types.empty()) return "_";
    if (++witness_steps > 100000 || depth > 256) return "_";
    if (matrix.empty()) return default_value(types[0]);
    const auto constructors = pattern_constructors(types[0], env);
    for (const auto& ctor : constructors) {
      const bool present = std::any_of(
          matrix.begin(), matrix.end(), [&](const Row& row) {
            return row[0].constructor.empty() ||
                   row[0].constructor == ctor.key;
          });
      if (present) continue;
      std::vector<std::string> values;
      for (const TypeId field : ctor.types) values.push_back(default_value(field));
      return display_constructor(ctor, std::move(values));
    }
    for (const auto& ctor : constructors) {
      const Matrix sub = specialize(matrix, ctor);
      if (!useful(sub, Row(ctor.types.size()), ctor.types, depth + 1)) {
        continue;
      }
      std::vector<std::string> values;
      if (ctor.types.size() == 1 &&
          type(inference_normal(ctor.types[0])).tag == TypeTag::Bool) {
        bool seen_true = false;
        bool seen_false = false;
        bool seen_wild = false;
        for (const Row& row : sub) {
          if (row[0].constructor.empty()) { seen_wild = true; }
          if (row[0].constructor == "PBool:true") { seen_true = true; }
          if (row[0].constructor == "PBool:false") { seen_false = true; }
        }
        if (!seen_wild && !seen_true) { values.push_back("true"); }
        if (!seen_wild && !seen_false) { values.push_back("false"); }
        if (values.size() != 1) values.assign(1, "_");
      } else {
        values.assign(ctor.types.size(), "_");
      }
      return display_constructor(ctor, std::move(values));
    }
    return "_";
  };
  for (const NodeId id : cases) {
    const NodeId pattern = at(id).children[0];
    const auto span = at(pattern).span;
    if (span.line >= 1 && span.offset >= 0) {
      current_span_ = span;
      has_span_ = true;
    }
    Row row{coverage_pattern(pattern, owner, env)};
    if (!useful(previous, row, {owner}, 0)) {
      fail("Unreachable match case");
      return;
    }
    previous.push_back(std::move(row));
  }
  if (useful(previous, Row(1), {owner}, 0)) {
    const Type& typ = type(inference_normal(owner));
    const std::string missing = witness(previous, {owner}, 0);
    fail("Non-exhaustive match for type " +
         (typ.text.empty() ? type_tag_name(typ.tag) : typ.text) +
         ": missing " + missing);
  }
}

Scope Checker::match_cases(TypeId owner, const std::vector<NodeId>& cases,
                           const Scope& env) {
  owner = inference_normal(owner);
  if (!error_.empty() || owner == 0) { return env; }
  const Type& typ = type(owner);
  std::string owner_name = typ.text;
  if (typ.tag == TypeTag::EnumValue) {
    owner_name = enum_owner(typ.text);
  }
  std::vector<Scope> branches(cases.size(), env);
  for (std::size_t i = 0; i < cases.size(); ++i) {
    const Node& branch = at(cases[i]);
    Table names;
    std::vector<std::pair<std::string, TypeId>> bindings;
    check_pattern(branch.children[0], owner, env, names, bindings, true);
    if (!error_.empty()) { return env; }
    Scope pattern_scope = env;
    pattern_scope.vars = env.vars;
    for (const auto& binding : bindings) {
      pattern_scope.vars.put(
          Binding{binding.first, binding.second, false, true, false});
    }
    branches[i] = restrict(env, block(branch.children[1], pattern_scope));
  }
  validate_pattern_exhaustiveness(owner, cases, env);
  // An exhaustive match always enters a branch. Seeding with the incoming
  // environment would add a fictitious path that skips every assignment.
  Scope result = env;
  Scope functions = env;
  bool has_continuation = false;
  for (std::size_t i = 0; i < cases.size() && error_.empty(); ++i) {
    merge_function_scopes(functions, functions, branches[i]);
    if (branches[i].reachable) {
      result = has_continuation ? merge(result, branches[i]) : branches[i];
      has_continuation = true;
    }
  }
  if (!has_continuation) {
    result.reachable = false;
    for (const Scope& branch : branches) {
      result.returned = result.returned || branch.returned;
      result.broke = result.broke || branch.broke;
      result.continued = result.continued || branch.continued;
    }
  }
  result.funcs = functions.funcs;
  result.function_id = functions.function_id;
  return result;
}

TypeId Checker::match_expression(NodeId index, const Scope& env,
                                 TypeId expected) {
  const Node& node = at(index);
  const TypeId owner = inference_normal(infer(node.children[0], env, kNoType));
  if (owner == 0) { return 0; }
  const std::vector<NodeId> cases = children_of(node.children[1]);
  const Type& typ = type(owner);
  std::string owner_name = typ.text;
  if (typ.tag == TypeTag::EnumValue) {
    owner_name = enum_owner(typ.text);
  }
  TypeId result_type = expected;
  for (const NodeId case_id : cases) {
    const Node& case_node = at(case_id);
    Table names;
    std::vector<std::pair<std::string, TypeId>> bindings;
    check_pattern(case_node.children[0], owner, env, names, bindings, true);
    if (!error_.empty()) { return 0; }
    Scope branch = env;
    branch.vars = env.vars;
    for (const auto& binding : bindings) {
      branch.vars.put(
          Binding{binding.first, binding.second, false, true, false});
    }
    const TypeId branch_type = infer(case_node.children[1], branch, expected);
    if (expected > 0) {
      if (!same(branch_type, expected)) {
        mismatch("Match branch does not match the expected type", expected, branch_type);
      }
    } else if (result_type < 0) {
      result_type = branch_type;
    } else if (!equivalent(result_type, branch_type)) {
      mismatch("Match branches must have the same type", result_type, branch_type);
    }
  }
  validate_pattern_exhaustiveness(owner, cases, env);
  if (expected > 0) { return expected; }
  return result_type < 0 ? 0 : result_type;
}

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------

Scope Checker::restrict(const Scope& outer, const Scope& inner) {
  Scope result = outer;
  for (int i = 0; i < outer.vars.count(); ++i) {
    const int found = inner.vars.find_id(outer.vars[i].id);
    if (found >= 0) { result.vars[i] = inner.vars[found]; }
  }
  Table funcs;
  for (int i = 0; i < outer.funcs.count(); ++i) {
    const auto& name = outer.funcs.keys[i];
    int fn = outer.funcs.values[i];
    const int before = outer.vars.find(name), after = inner.vars.find(name);
    if (fn == outer.function_id) {
      fn = inner.function_id;
    } else if (before >= 0 && after >= 0 && outer.vars[before].id == inner.vars[after].id) {
      const int updated = inner.funcs.get(name);
      if (updated >= 0) fn = updated;
    }
    funcs.put(name, fn);
  }
  result.funcs = std::move(funcs);
  result.function_id = inner.function_id;
  result.reachable = inner.reachable;
  result.returned = inner.returned;
  result.broke = inner.broke;
  result.continued = inner.continued;
  return result;
}

Scope Checker::block(NodeId index, const Scope& env) {
  const Scope inner = scope(env, env.function_id, env.loop_depth);
  return restrict(env, program(index, inner));
}

Scope Checker::merge(const Scope& left, const Scope& right) {
  Scope result = left;
  for (int i = 0; i < left.vars.count(); ++i) {
    const int found = right.vars.find_id(left.vars[i].id);
    if (found < 0) { continue; }
    const Binding& a = left.vars[i];
    const Binding& b = right.vars[found];
    if (!equal_type(a.type, b.type) ||
        a.mutable_binding != b.mutable_binding) {
      fail("Inconsistent binding state for " + a.name);
      continue;
    }
    result.vars[i] = Binding{a.name, a.type, a.mutable_binding,
                            a.initialized && b.initialized,
                            a.named_function && b.named_function, a.id};
  }
  merge_function_scopes(result, left, right);
  result.reachable = true;
  result.returned = false;
  result.broke = false;
  result.continued = false;
  return result;
}

Scope Checker::define_named(NodeId index, const Scope& env, bool external,
                            const std::string& name) {
  const bool predeclared = std::find(predeclared_functions_.begin(),
                                     predeclared_functions_.end(), index) !=
                           predeclared_functions_.end();
  if (env.depth == 0 && !name.empty() && name[0] != '@' &&
      name.rfind("<method:", 0) != 0 && !predeclared) {
    declare_top_level(name, env, external ? "extern" : "function");
    if (!error_.empty()) { return env; }
  }
  const Node& node = at(index);
  const std::vector<NodeId>& c = node.children;
  const std::vector<NodeId> params = children_of(c[0]);
  std::vector<TypeId> types;
  std::vector<std::string> names;
  for (std::size_t i = 0; i < params.size(); ++i) {
    const Node& param = at(params[i]);
    names.push_back(param.text);
    for (std::size_t j = 0; j < i; ++j) {
      if (names[j] == param.text) {
        fail("Duplicate parameter in function " + name + ": " + param.text);
      }
    }
    types.push_back(annotation(param.children[1], env));
  }
  TypeId declared = kNoType;
  if (external) {
    if (env.depth != 0) {
      fail("Extern functions are only supported at top level");
    }
    declared = annotation(c[1], env);
  } else {
    const Node& annotation_node = at(c[1]);
    if (annotation_node.tag == Tag::Some) {
      declared = annotation(annotation_node.children[0], env);
    }
  }
  Function fn{name, types, declared, kNoType, false, !external};
  const int existing_binding_id =
      predeclared ? env.vars[env.vars.find(name)].id : -1;
  int id = add_function(fn);
  if (!external) {
    Scope inner = scope(env, id, 0);
    inner.funcs.put(name, inner.function_id);
    inner.vars.put(Binding{name, fn_type(fn), false, true, true,
                            existing_binding_id});
    for (std::size_t i = 0; i < params.size(); ++i) {
      const Node& param = at(params[i]);
      inner.vars.put(Binding{param.text, types[i],
                             at(param.children[0]).tag == Tag::Mutable, true,
                             false});
    }
    const Scope body = program(c[2], inner);
    id = body.function_id;
    Function& updated = functions_[static_cast<std::size_t>(id)];
    if (error_.empty()) {
      // A function is missing a return exactly when its body still has a
      // reachable fall-through path. `break` and `continue` remain distinct
      // exits and are consumed by their enclosing loop.
      const bool all_paths = !body.reachable;
      if (updated.declared >= 0) {
        if (updated.declared != kUnit && !all_paths) {
          fail("Not all paths return a value in function " + name);
        }
        updated.result = updated.declared;
      } else if (!all_paths) {
        if (updated.result >= 0 && !equivalent(updated.result, kUnit)) {
          fail("Not all paths return a value in function " + name);
        }
        updated.result = kUnit;
      } else if (updated.result < 0) {
        updated.result = kUnit;
      }
    }
    updated.checking = false;
    fn = updated;
  }
  Scope result = env;
  result.funcs.put(name, id);
  result.vars.put(Binding{name, fn_type(fn), false, true, true,
                          existing_binding_id});
  declaration_types_[index] = fn_type(fn);
  return result;
}

Scope Checker::stmt(NodeId index, Scope env) {
  Site site(active_site_, index);
  if (!error_.empty()) { return env; }
  const Node& node = at(index);
  if (node.span.line >= 1 && node.span.offset >= 0) {
    current_span_ = node.span;
    has_span_ = true;
  }
  const bool reserved_tensor =
      node.text == "Tensor" ||
      (starts_with(node.text, "__mod_") && ends_with(node.text, "__Tensor"));
  if (reserved_tensor &&
      (node.tag == Tag::SRecordDef || node.tag == Tag::SVariantDef ||
       node.tag == Tag::SEnumDef || node.tag == Tag::STypeAlias ||
       node.tag == Tag::STraitDef)) {
    fail("Tensor is a reserved builtin type");
    return env;
  }
  return visit_ast(tree_.arena, index, *this, std::move(env));
}

Scope Checker::visit(NodeView<Tag::SRecordDef> view,
                     [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  if (std::find(predeclared_types_.begin(), predeclared_types_.end(), index) !=
      predeclared_types_.end())
    return env;
  record_definition(index, env);
  return env;
}

Scope Checker::visit(NodeView<Tag::SVariantDef> view,
                     [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  variant_definition(index, env);
  return env;
}

Scope Checker::visit(NodeView<Tag::SEnumDef> view, [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  if (std::find(predeclared_types_.begin(), predeclared_types_.end(), index) !=
      predeclared_types_.end())
    return env;
  variant_definition(index, env);
  return env;
}

Scope Checker::visit(NodeView<Tag::SImplementDef> view,
                     [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  implementation(index, env);
  return env;
}

Scope Checker::visit(NodeView<Tag::STraitDef> view,
                     [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  if (std::find(predeclared_types_.begin(), predeclared_types_.end(), index) !=
      predeclared_types_.end())
    return env;
  trait_definition(index, env);
  return env;
}

Scope Checker::visit(NodeView<Tag::STraitImplementDef> view,
                     [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  trait_implementation(index, env);
  return env;
}

Scope Checker::visit(NodeView<Tag::SGenericDef> view,
                     [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  if (static_cast<std::size_t>(index) < template_scopes_.size())
    template_scopes_[index] = env;
  generic_definition(index, env);
  return env;
}

Scope Checker::visit(NodeView<Tag::SMatch> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  return match_cases(infer(c[0], env, kNoType), children_of(c[1]), env);
}

Scope Checker::visit(NodeView<Tag::STypeAlias> view,
                     [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  const Node& node = view.node;
  const auto& c = node.children;
  if (enum_name(node.text) || !enum_owner(node.text).empty()) {
    fail("Cannot redefine enum type: " + node.text);
    return env;
  }
  if (env.depth != 0) {
    fail("Type aliases are only supported at top level");
    return env;
  }
  if (env.alias_defs.get(node.text) < 0) {
    declare_top_level(node.text, env, "type alias");
    if (!error_.empty()) { return env; }
  }
  const std::vector<NodeId> params = children_of(c[0]);
  const Scope validation = generic_scope(env, params, true);
  declaration_types_[index] = annotation_in(c[1], validation, Table(), true);
  if (error_.empty()) {
    Scope candidate = env;
    candidate.alias_defs.put(node.text, index);
    if (env.alias_defs.get(node.text) >= 0) {
      preserve_nominal_layouts(env, candidate);
    }
    if (error_.empty()) { env = std::move(candidate); }
  }
  return env;
}

Scope Checker::visit(NodeView<Tag::SDef> view, [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  if (env.depth == 0 && declaration_state_[index] == 2) {
    auto result = env;
    const auto found = inferred_functions_.vars.find(at(index).text);
    if (found >= 0) {
      result.vars.put(inferred_functions_.vars[found]);
      result.funcs.put(at(index).text,
                       inferred_functions_.funcs.get(at(index).text));
      return result;
    }
  }

  const Node& node = view.node;
  return define_named(index, env, false, node.text);
}

Scope Checker::define_device(NodeId index, const Scope& env) {
  if (env.depth != 0) {
    fail("Device functions are only supported at top level");
    return env;
  }
  const Node& node = at(index);
  const auto& c = node.children;
  const Node& target = at(c[0]);
  if (target.tag != Tag::Name || target.text != "musa") {
    fail("Unsupported device target: " + target.text);
    return env;
  }
  declare_top_level(node.text, env, "device function");
  if (!error_.empty()) { return env; }

  const bool previous_device_signature = checking_device_signature_;
  checking_device_signature_ = true;
  const std::vector<NodeId> params = children_of(c[1]);
  std::vector<TypeId> types;
  std::vector<std::string> names;
  for (std::size_t i = 0; i < params.size(); ++i) {
    const Node& param = at(params[i]);
    names.push_back(param.text);
    for (std::size_t j = 0; j < i; ++j) {
      if (names[j] == param.text) {
        fail("Duplicate parameter in device function " + node.text +
             ": " + param.text);
      }
    }
    types.push_back(annotation(param.children[1], env));
  }

  const Node& result = at(c[2]);
  if (result.tag != Tag::Some) {
    checking_device_signature_ = previous_device_signature;
    fail("Device function requires an explicit return type: " + node.text);
    return env;
  }
  const TypeId declared = annotation(result.children[0], env);
  checking_device_signature_ = previous_device_signature;
  if (!error_.empty()) { return env; }

  const int id = add_function(
      Function{node.text, types, declared, declared, false, false});
  Scope output = env;
  output.funcs.put(node.text, id);
  output.vars.put(Binding{node.text, fn_type(functions_[id]), false, true,
                           true});
  // The device body is intentionally left in the checked tree for the
  // accelerator frontend.  CPU type checking stops at this boundary because
  // g.* operations use device-vector semantics that are not host types.
  return output;
}

Scope Checker::visit(NodeView<Tag::SDeviceDef> view,
                     [[maybe_unused]] Scope env) {
  return define_device(view.id, env);
}

Scope Checker::visit(NodeView<Tag::SExternDef> view,
                     [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  const Node& node = view.node;
  return define_named(index, env, true, node.text);
}

Scope Checker::visit(NodeView<Tag::SStubVar> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  if (env.depth == 0) {
    declare_top_level(node.text, env, "variable");
    if (!error_.empty()) { return env; }
  }
  const Node& annotation_node = at(c[1]);
  TypeId typ = 0;
  if (annotation_node.tag == Tag::Some) {
    typ = annotation(annotation_node.children[0], env);
  }
  env.vars.put(
      Binding{node.text, typ, at(c[0]).tag == Tag::Mutable, true, false});
  return env;
}

Scope Checker::visit(NodeView<Tag::SVar> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  if (env.depth == 0) {
    declare_top_level(node.text, env, "variable");
    if (!error_.empty()) { return env; }
  }
  const Node& annotation_node = at(c[1]);
  const Node& value = at(c[2]);
  const bool mutable_binding = at(c[0]).tag == Tag::Mutable;
  TypeId typ = kNoType;
  if (annotation_node.tag == Tag::Some) {
    typ = annotation(annotation_node.children[0], env);
  }
  if (value.tag == Tag::Some) {
    if (typ < 0) {
      typ = infer(value.children[0], env, kNoType);
    } else {
      checked(value.children[0], env, typ,
              "Type mismatch in variable declaration for " + node.text);
    }
  } else {
    if (!mutable_binding) {
      fail("Immutable variable requires an initializer: " + node.text);
    }
    if (typ < 0) {
      fail("Variable declaration requires a type annotation: " + node.text);
      typ = 0;
    }
  }
  declaration_types_[view.id] = typ;
  env.vars.put(
      Binding{node.text, typ, mutable_binding, value.tag == Tag::Some, false});
  return env;
}

Scope Checker::visit(NodeView<Tag::STupleBinding> view,
                     [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  const Node& value = at(c[2]);
  if (value.tag != Tag::Some) {
    fail("Tuple binding requires an initializer");
    return env;
  }
  const TypeId typ = infer(value.children[0], env, kNoType);
  if (type(typ).tag != TypeTag::Tuple) {
    fail("Tuple binding requires a tuple value");
    return env;
  }
  const std::vector<NodeId> items = children_of(c[1]);
  if (items.size() != type(typ).children.size()) {
    fail("Tuple binding arity mismatch");
    return env;
  }
  Table names;
  for (std::size_t i = 0; i < items.size(); ++i) {
    const std::string& name = at(items[i]).text;
    if (name == "_") {
      continue;
    }
    if (names.get(name) >= 0) {
      fail("Duplicate tuple binding: " + name);
      continue;
    }
    if (env.depth == 0) {
      declare_top_level(name, env, "variable");
      if (!error_.empty()) { return env; }
    }
    names.put(name, static_cast<int>(i));
    env.vars.put(Binding{name, type(typ).children[i], false, true, false});
  }
  return env;
}

Scope Checker::visit(NodeView<Tag::SAssign> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  const int index_id = env.vars.find(node.text);
  if (index_id < 0) {
    fail("Unbound variable: " + node.text);
    return env;
  }
  const Binding binding = env.vars[index_id];
  if (!binding.mutable_binding) {
    fail("Cannot reassign immutable variable: " + node.text);
    return env;
  }
  checked(c[0], env, binding.type,
          "Type mismatch in assignment to " + node.text);
  env.vars.put(Binding{binding.name, binding.type, binding.mutable_binding,
                       true, binding.named_function, binding.id});
  return env;
}

Scope Checker::visit(NodeView<Tag::SCompoundAssign> view,
                     [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  const Node& target = at(c[0]);
  if (target.tag == Tag::EVar) {
    const int id = env.vars.find(target.text);
    if (id < 0) {
      fail("Unbound variable: " + target.text);
      return env;
    }
    const Binding& binding = env.vars[id];
    if (!binding.mutable_binding) {
      fail("Cannot reassign immutable variable: " + target.text);
      return env;
    }
  }
  const TypeId left = infer(c[0], env, kNoType);
  if (!error_.empty()) {
    return env;
  }
  if (target.tag == Tag::EFieldAccess) {
    const TypeId owner = infer(target.children[0], env, kNoType);
    if (type(owner).tag != TypeTag::Record) {
      fail("Field assignment expects a record value");
      return env;
    }
    const NodeId f = field(owner, target.text);
    if (f < 0) {
      fail("Unknown field " + target.text);
      return env;
    }
    if (at(at(f).children[0]).tag != Tag::Mutable) {
      fail("Cannot assign to immutable field " + target.text);
      return env;
    }
  }
  const TypeId right = infer(c[1], env, kNoType);
  const TypeId result = binary_types(node.text, left, right, env);
  if (!same(result, left)) {
    mismatch("Type mismatch in compound assignment", left, result);
  }
  return env;
}

Scope Checker::visit(NodeView<Tag::SSubscriptAssign> view,
                     [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  const TypeId base = infer(c[0], env, kNoType);
  const TypeId subscript = infer(c[1], env, kNoType);
  const TypeId value = infer(c[2], env, kNoType);
  if (base == 0) {
    return env;
  }
  if (type(base).tag == TypeTag::Record || type(base).tag == TypeTag::Variant ||
      type(base).tag == TypeTag::Trait) {
    const Type& method = type(method_type(base, "__setitem__", env));
    if (method.tag != TypeTag::Func || method.children.size() != 3) {
      fail("Method __setitem__ must take index and value arguments");
      return env;
    }
    if (!same(subscript, method.children[0])) {
      mismatch("Type mismatch in subscript assignment index", method.children[0], subscript);
    }
    if (!same(value, method.children[1])) {
      mismatch("Type mismatch in subscript assignment value", method.children[1], value);
    }
    return env;
  }
  if (!same(subscript, kInt)) {
    fail("Expected integer type");
  }
  if (type(base).tag != TypeTag::Array) {
    fail("Expected subscriptable value");
    return env;
  }
  if (!same(value, type(base).children[0])) {
    mismatch("Type mismatch in array assignment", type(base).children[0], value);
  }
  return env;
}

Scope Checker::visit(NodeView<Tag::SFieldAssign> view,
                     [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  const TypeId owner = infer(c[0], env, kNoType);
  if (owner == 0) {
    return env;
  }
  if (type(owner).tag != TypeTag::Record) {
    fail("Field assignment expects a record value");
    return env;
  }
  const NodeId f = field(owner, node.text);
  if (f < 0) {
    fail("Unknown field " + node.text);
    return env;
  }
  const Node& field_node = at(f);
  if (at(field_node.children[0]).tag != Tag::Mutable) {
    fail("Cannot assign to immutable field " + node.text);
    return env;
  }
  const auto expected = annotation(field_node.children[1], record_scope(owner, env));
  record_field(owner, node.text, expected);
  checked(c[1], env, expected,
          "Type mismatch in assignment to field " + node.text);
  return env;
}

Scope Checker::visit(NodeView<Tag::SPrint> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  infer(c[0], env, kNoType);
  return env;
}

Scope Checker::visit(NodeView<Tag::SExpr> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  infer(c[0], env, kNoType);
  return env;
}

Scope Checker::visit(NodeView<Tag::SCall> view, [[maybe_unused]] Scope env) {
  const NodeId index = view.id;
  call(index, env, kNoType);
  return env;
}

Scope Checker::visit(NodeView<Tag::SReturn> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  if (env.function_id < 0 ||
      static_cast<std::size_t>(env.function_id) >= functions_.size()) {
    fail("return can only appear inside a function");
    return env;
  }
  // A return belongs to the active function, regardless of lexical shadowing.
  const int fn_index = env.function_id;
  if (fn_index < 0) {
    fail("return can only appear inside a function");
    return env;
  }
  const Function snapshot = functions_[static_cast<std::size_t>(fn_index)];
  TypeId expected = snapshot.declared;
  if (expected < 0) {
    expected = snapshot.result;
  }
  const TypeId actual = infer(c[0], env, expected);
  // infer() may append function records for lambdas, so re-fetch instead of
  // keeping a reference across the call.
  Function& fn = functions_[static_cast<std::size_t>(fn_index)];
  if (expected >= 0 && !same(actual, expected)) {
    mismatch("Return type mismatch in function " + fn.name, expected, actual);
  }
  if (fn.declared >= 0) {
    fn.result = fn.declared;
  } else if (actual != 0) {
    if (fn.result >= 0 && !equivalent(fn.result, actual)) {
      mismatch("Inconsistent return types in function " + fn.name, fn.result, actual);
    }
    fn.result = actual;
  }
  fn.has_return = true;
  env.reachable = false;
  env.returned = true;
  env.broke = false;
  env.continued = false;
  return env;
}

Scope Checker::visit(NodeView<Tag::SIf> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  {
    const auto actual = infer(c[0], env, kNoType);
    if (!same(actual, kBool)) mismatch("Expected boolean type", kBool, actual);
  }
  const Scope left = block(c[1], env);
  Scope right = env;
  const Node& otherwise = at(c[2]);
  if (otherwise.tag == Tag::Some) {
    right = block(otherwise.children[0], env);
  }
  Scope result;
  if (left.reachable && right.reachable) {
    result = merge(left, right);
  } else if (left.reachable) {
    result = left;
  } else if (right.reachable) {
    result = right;
  } else {
    // Both branches terminate. Preserve their exit kinds for an enclosing
    // loop; a return is not interchangeable with break or continue.
    result = env;
    result.reachable = false;
    result.returned = left.returned || right.returned;
    result.broke = left.broke || right.broke;
    result.continued = left.continued || right.continued;
  }
  merge_function_scopes(result, left, right);
  return result;
}

Scope Checker::visit(NodeView<Tag::SWhile> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  {
    const auto actual = infer(c[0], env, kNoType);
    if (!same(actual, kBool)) mismatch("Expected boolean type", kBool, actual);
  }
  Scope inner = scope(env, env.function_id, env.loop_depth + 1);
  const Scope body = restrict(env, program(c[1], inner));
  // A break is an explicit loop exit. Merge it with the zero-iteration path;
  // fall-through and continue paths return to the loop head and cannot make
  // an initialization fact available after the loop.
  Scope result = body.broke ? merge(env, body) : env;
  merge_function_scopes(result, env, body);
  // The loop may execute zero times, so body initialization and terminal
  // exits cannot establish facts after the loop.
  result.reachable = true;
  result.returned = false;
  result.broke = false;
  result.continued = false;
  return result;
}

Scope Checker::visit(NodeView<Tag::SFor> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  const auto& c = node.children;
  const Node& iterable = at(c[0]);
  TypeId typ = kInt;
  if (iterable.tag == Tag::ForRange) {
    {
    const auto actual = infer(iterable.children[0], env, kNoType);
    if (!same(actual, kInt)) mismatch("Expected integer type", kInt, actual);
  }
    {
    const auto actual = infer(iterable.children[1], env, kNoType);
    if (!same(actual, kInt)) mismatch("Expected integer type", kInt, actual);
  }
    const Node& step = at(iterable.children[2]);
    if (step.tag == Tag::Some) {
      {
    const auto actual = infer(step.children[0], env, kNoType);
    if (!same(actual, kInt)) mismatch("Expected integer type", kInt, actual);
  }
    }
  } else {
    const TypeId value = infer(iterable.children[0], env, kNoType);
    const TypeId iterator = protocol(value, "iter", env);
    iterations_[view.id].iterator = iterator;
    if (!same(protocol(iterator, "has_next", env), kBool)) {
      fail("Expected boolean type");
    }
    typ = protocol(iterator, "next", env);
  }
  declaration_types_[view.id] = typ;
  iterations_[view.id].element = typ;
  Scope inner = scope(env, env.function_id, env.loop_depth + 1);
  inner.vars.put(Binding{node.text, typ, false, true, false});
  const Scope body = restrict(env, program(c[1], inner));
  Scope result = body.broke ? merge(env, body) : env;
  merge_function_scopes(result, env, body);
  result.reachable = true;
  result.returned = false;
  result.broke = false;
  result.continued = false;
  return result;
}

Scope Checker::visit(NodeView<Tag::SBreak> view, [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  if (env.loop_depth <= 0) {
    fail(std::string(tag_name(node.tag)) + " is only allowed inside loops");
  }
  env.reachable = false;
  env.returned = false;
  env.broke = true;
  env.continued = false;
  return env;
}

Scope Checker::visit(NodeView<Tag::SContinue> view,
                     [[maybe_unused]] Scope env) {
  const Node& node = view.node;
  if (env.loop_depth <= 0) {
    fail(std::string(tag_name(node.tag)) + " is only allowed inside loops");
  }
  env.reachable = false;
  env.returned = false;
  env.broke = false;
  env.continued = true;
  return env;
}

Scope Checker::program(NodeId index, Scope env) {
  const std::vector<NodeId> statements = children_of(index);
  Scope result = std::move(env);
  for (const NodeId statement_id : statements) {
    if (index == tree_.root) {
      // Merge lazily inferred function headers while preserving val/var order.
      for (const auto& entry : pending_functions_)
        if (declaration_state_[entry.second] == 2 &&
            at(entry.second).tag == Tag::SDef) {
          const auto found = inferred_functions_.vars.find(entry.first);
          if (found >= 0 && result.vars.find(entry.first) < 0) {
            result.vars.put(inferred_functions_.vars[found]);
            result.funcs.put(entry.first,
                             inferred_functions_.funcs.get(entry.first));
          }
        }
      root_scope_ = result;
    }
    if (error_.empty()) {
      if (result.reachable) {
        result = stmt(statement_id, result);
      } else {
        // Preserve the terminal flow state while still checking unreachable
        // syntax for diagnostics.
        Scope probe = result;
        probe.reachable = true;
        probe.returned = false;
        probe.broke = false;
        probe.continued = false;
        (void)stmt(statement_id, probe);
      }
    }
    if (index == tree_.root && !error_.empty()) {
      // Recover between independent top-level statements so a later statement
      // can still contribute diagnostics. Nested bodies remain fail-fast.
      record_current_error();
    }
  }
  return result;
}

void Checker::register_declarations(NodeId index, DeclId owner,
                                    std::string key, std::string prefix,
                                    int ordinal) {
  const Node& node = at(index);
  const Tag tag = node.tag;
  const auto component = [](const std::string& value) {
    return decimal(value.size()) + ":" + value;
  };
  const auto origin = tree_.declaration_origins.find(index);
  const auto linked_key = tree_.declaration_keys.find(index);
  if (linked_key != tree_.declaration_keys.end()) key = linked_key->second;
  if (linked_key == tree_.declaration_keys.end() &&
      origin != tree_.declaration_origins.end()) {
    key = "module:" + component(origin->second.first);
    if (!origin->second.second.empty() &&
        ends_with(node.text, origin->second.second))
      prefix = node.text.substr(0, node.text.size() - origin->second.second.size());
  }
  const bool parameter = tag == Tag::TypeParam || tag == Tag::EnumParam ||
                         tag == Tag::IntParam || tag == Tag::IntPackParam ||
                         tag == Tag::Param;
  const bool declaration = parameter || tag == Tag::Field ||
      tag == Tag::Constructor || tag == Tag::Method || tag == Tag::MethodSig ||
      tag == Tag::SRecordDef || tag == Tag::SVariantDef || tag == Tag::SEnumDef ||
      tag == Tag::STraitDef || tag == Tag::SDef || tag == Tag::SGenericDef ||
      tag == Tag::SExternDef || tag == Tag::SDeviceDef || tag == Tag::STypeAlias ||
      tag == Tag::SImplementDef || tag == Tag::STraitImplementDef ||
      tag == Tag::ELambda;
  if (declaration) {
    const auto existing = node_declarations_.find(index);
    if (existing != node_declarations_.end()) {
      owner = existing->second;
      for (auto& d : declarations_) if (d.id == owner) {
        key = d.key;
        const auto found = declaration_types_.find(index);
        if (found != declaration_types_.end()) d.type = found->second;
        if (implementation_targets_.count(index)) d.target = implementation_targets_.at(index);
        if (implementation_traits_.count(index)) d.trait = implementation_traits_.at(index);
        if (generic_bounds_.count(index)) d.bound = generic_bounds_.at(index);
        if (tag == Tag::Param) d.mutable_parameter = at(node.children[0]).tag == Tag::Mutable;
        if (tag == Tag::Param) {
          for (const auto& parent : declarations_)
            if (parent.id == d.owner && parent.type >= 0 && type(parent.type).tag == TypeTag::Func &&
                ordinal >= 0 && static_cast<std::size_t>(ordinal + 1) < type(parent.type).children.size())
              d.type = type(parent.type).children[ordinal];
        }
        break;
      }
    } else {
      next_declaration_ = std::max(next_declaration_, types_.fresh_decl());
      if (next_declaration_ == std::numeric_limits<int>::max())
        throw std::overflow_error("Declaration ID space exhausted");
      std::string name = node.text;
      if (!prefix.empty() && starts_with(name, prefix)) name.erase(0, prefix.size());
      // Linked implementations carry canonical applications. A raw parse has
      // no module provenance and retains graph-local declaration identities.
      if (((tag == Tag::SImplementDef || tag == Tag::STraitImplementDef) &&
           linked_key == tree_.declaration_keys.end()) ||
          tag == Tag::STypeAlias || tag == Tag::ELambda ||
          ((tag == Tag::SDef || tag == Tag::SGenericDef) && owner >= 0))
        key.clear();
      else if (!key.empty() && linked_key == tree_.declaration_keys.end())
        key += component(tag_name(tag)) +
            component(parameter ? decimal(ordinal) : name);
      const DeclId id = next_declaration_++;
      types_.reserve_decl(id);
      const auto type = declaration_types_.find(index);
      declarations_.push_back({id, owner, index, tag, node.text, key,
                               type == declaration_types_.end() ? kNoType
                                                                 : type->second,
                               tag == Tag::Field && !node.children.empty() &&
                                   at(node.children[0]).tag == Tag::Mutable});
      if (!key.empty()) types_.set_declaration_key(id, key);
      node_declarations_[index] = id;
      if (tag == Tag::SRecordDef || tag == Tag::SVariantDef ||
          tag == Tag::SEnumDef || tag == Tag::STraitDef)
        nominal_declarations_.put(node.text, id);
      if (tag == Tag::Constructor) {
        for (const auto& parent : declarations_)
          if (parent.id == owner && parent.kind == Tag::SEnumDef)
            nominal_declarations_.put(node.text, id);
      }
      owner = id;
    }
  }
  for (std::size_t i = 0; i < node.children.size(); ++i)
    register_declarations(node.children[i], owner, key, prefix, static_cast<int>(i));
}

void Checker::preflight(NodeId index) {
  if (!error_.empty()) { return; }
  const Node& node = at(index);
  const Tag tag = node.tag;
  if (tag == Tag::STypeAlias || tag == Tag::SRecordDef ||
      tag == Tag::SVariantDef || tag == Tag::SEnumDef ||
      tag == Tag::SImplementDef || tag == Tag::STraitDef ||
      tag == Tag::STraitImplementDef || tag == Tag::SGenericDef) {
    NodeId parameter_list = node.children[0];
    if (tag == Tag::STraitImplementDef) { parameter_list = node.children[2]; }
    for (const NodeId param_id : children_of(parameter_list)) {
      const Tag kind = at(param_id).tag;
      if (kind != Tag::TypeParam && kind != Tag::EnumParam &&
          kind != Tag::IntParam && kind != Tag::IntPackParam) {
        unavailable(std::string("generic parameter ") + tag_name(kind));
        return;
      }
    }
  }
  for (const NodeId child : node.children) { preflight(child); }
}

void Checker::import_base(const CheckerBase& base) {
  has_base_ = true;
  types_ = base.types;
  initial_globals_ = base.globals;
  declarations_ = base.declarations;
  binder_declarations_ = base.binder_declarations;
  next_declaration_ = types_.fresh_decl();
  for (const auto& d : declarations_) {
    if (d.id == std::numeric_limits<int>::max())
      throw std::overflow_error("Declaration ID space exhausted");
    next_declaration_ = std::max(next_declaration_, d.id + 1);
    types_.reserve_decl(d.id);
  }
  const std::shared_ptr<CheckerBaseData> data =
      std::static_pointer_cast<CheckerBaseData>(base.data);
  if (!data) { return; }
  imported_node_offset_ = static_cast<int>(tree_.arena.size()) - 1;
  // Append the base arena after the current tree and build an old -> new map.
  std::vector<NodeId> tree_map(data->tree.arena.size(), 0);
  for (std::size_t i = 1; i < data->tree.arena.size(); ++i) {
    const Node& node = data->tree.arena[static_cast<NodeId>(i)];
    tree_map[i] = tree_.arena.add(node.tag, node.text, {}, node.span);
  }
  for (std::size_t i = 1; i < data->tree.arena.size(); ++i) {
    Node& node = tree_.arena[tree_map[i]];
    const Node& original = data->tree.arena[static_cast<NodeId>(i)];
    for (const NodeId child : original.children) {
      node.children.push_back(tree_map[static_cast<std::size_t>(child)]);
    }
  }
  for (auto& d : declarations_) {
    d.node = tree_map.at(static_cast<std::size_t>(d.node));
    node_declarations_[d.node] = d.id;
    if (d.kind == Tag::SRecordDef || d.kind == Tag::SVariantDef ||
        d.kind == Tag::SEnumDef || d.kind == Tag::STraitDef ||
        (d.kind == Tag::Constructor && d.owner >= 0)) {
      bool nominal = d.kind != Tag::Constructor;
      for (const auto& parent : declarations_)
        if (parent.id == d.owner && parent.kind == Tag::SEnumDef) nominal = true;
      if (nominal) nominal_declarations_.put(d.name, d.id);
    }
  }
  expression_types_.assign(tree_.arena.size(), kNoType);
  expression_bindings_.assign(tree_.arena.size(), -1);
  expression_declarations_.assign(tree_.arena.size(), -1);
  template_scopes_.resize(tree_.arena.size());
  auto map_tree = [&](int id) -> int {
    if (id >= 0 && static_cast<std::size_t>(id) < tree_map.size()) {
      return tree_map[static_cast<std::size_t>(id)];
    }
    return id;
  };
  auto map_tree_table = [&](const Table& source) {
    Table result;
    for (std::size_t i = 0; i < source.keys.size(); ++i) {
      result.put(source.keys[i], map_tree(source.values[i]));
    }
    return result;
  };
  records_ = map_tree_table(data->records);
  variants_ = map_tree_table(data->variants);
  traits_ = map_tree_table(data->traits);
  generic_funcs_ = map_tree_table(data->generic_funcs);
  for (std::size_t i = 0; i < data->parameter_types.keys.size(); ++i)
    parameter_types_.put(decimal(map_tree(integer_text(data->parameter_types.keys[i]))),
                         data->parameter_types.values[i]);
  initial_alias_defs_ = map_tree_table(data->alias_defs);
  functions_ = data->functions;
  initial_funcs_ = data->funcs;
  auto copy_child_arena = [&](const Arena& source, bool type_children) {
    Arena target;
    std::vector<NodeId> arena_map(source.size(), 0);
    for (std::size_t i = 1; i < source.size(); ++i) {
      const Node& node = source[static_cast<NodeId>(i)];
      arena_map[i] = target.add(node.tag, node.text, {}, node.span);
    }
    for (std::size_t i = 1; i < source.size(); ++i) {
      Node& node = target[arena_map[i]];
      const Node& original = source[static_cast<NodeId>(i)];
      for (const NodeId child : original.children) {
        node.children.push_back(
            type_children ? child
                          : (child >= 0 &&
                                     static_cast<std::size_t>(child) <
                                         arena_map.size()
                                 ? arena_map[static_cast<std::size_t>(child)]
                                 : child));
      }
    }
    return std::make_pair(std::move(target), std::move(arena_map));
  };
  auto constructors = copy_child_arena(data->constructors, true);
  constructors_ = std::move(constructors.first);
  // constructors_ children are tree node ids, not arena ids.
  for (std::size_t i = 1; i < constructors_.size(); ++i) {
    Node& node = constructors_[static_cast<NodeId>(i)];
    for (NodeId& child : node.children) { child = map_tree(child); }
  }
  auto methods = copy_child_arena(data->methods, true);
  methods_ = std::move(methods.first);
  for (std::size_t i = 1; i < methods_.size(); ++i) {
    Node& node = methods_[static_cast<NodeId>(i)];
    for (NodeId& child : node.children) { child = map_tree(child); }
  }
  auto traits_impls = copy_child_arena(data->trait_impls, true);
  trait_impls_ = std::move(traits_impls.first);
  method_ids_.keys.clear();
  method_ids_.values.clear();
  for (std::size_t i = 0; i < data->method_ids.keys.size(); ++i) {
    const std::string& key = data->method_ids.keys[i];
    if (starts_with(key, "@tensor:")) {
      method_ids_.put(key, key == "@tensor:instances"
                               ? data->method_ids.values[i]
                               : map_tree(data->method_ids.values[i]));
      continue;
    }
    if (starts_with(key, "@infer:")) {
      continue;
    }
    const int old = data->method_ids.values[i];
    const int mapped =
        old >= 0 && static_cast<std::size_t>(old) < methods.second.size()
            ? methods.second[static_cast<std::size_t>(old)]
            : old;
    method_ids_.put(key, mapped);
  }
  method_start_ = static_cast<int>(methods_.size());
  for (std::size_t i = 0; i < data->template_scopes.size(); ++i) {
    if (i < tree_map.size()) {
      template_scopes_[tree_map[i]] = data->template_scopes[i];
      template_scopes_[tree_map[i]].alias_defs =
          map_tree_table(data->template_scopes[i].alias_defs);
    }
  }
}

CheckerBase Checker::make_base(const Bindings& globals, const Table& funcs,
                               const Table& alias_defs) {
  CheckerBase base;
  base.types = types_;
  base.globals = globals;
  base.declarations = declarations_;
  base.binder_declarations = binder_declarations_;
  auto data = std::make_shared<CheckerBaseData>();
  data->tree = tree_;
  data->functions = functions_;
  data->funcs = funcs;
  data->alias_defs = alias_defs;
  data->records = records_;
  data->variants = variants_;
  data->traits = traits_;
  data->generic_funcs = generic_funcs_;
  data->method_ids = method_ids_;
  data->constructors = constructors_;
  data->methods = methods_;
  data->trait_impls = trait_impls_;
  data->template_scopes = template_scopes_;
  data->parameter_types = parameter_types_;
  base.data = data;
  return base;
}

void Checker::refresh_forward_template(NodeId index) {
  const auto pending = pending_functions_.find(at(index).text);
  if (pending != pending_functions_.end() && pending->second == index &&
      !checked_generic_bodies_.count(index)) {
    // A forward use can see values already declared before the use; the body
    // is checked again with its actual lexical scope at its declaration.
    template_scopes_[index] = root_scope_;
  }
}

void Checker::require_function(NodeId index) {
  if (declaration_state_[index] == 2) return;
  if (declaration_state_[index] == 1) {
    fail(
        "Recursive function group requires explicit parameter and return "
        "types: " +
        at(index).text);
    return;
  }
  declaration_state_[index] = 1;
  const auto caller = root_scope_;
  auto lexical = root_scope_;
  for (const auto& binding : inferred_functions_.vars.items()) {
    lexical.vars.put(binding);
    lexical.funcs.put(binding.name,
                      inferred_functions_.funcs.get(binding.name));
  }
  const auto checked = define_named(index, lexical, false, at(index).text);
  root_scope_ = caller;
  if (error_.empty()) {
    const auto found = checked.vars.find(at(index).text);
    if (found >= 0) inferred_functions_.vars.put(checked.vars[found]);
    inferred_functions_.funcs.put(at(index).text,
                                  checked.funcs.get(at(index).text));
    declaration_state_[index] = 2;
  }
}

void Checker::check_recursive_annotations(
    const std::vector<NodeId>& statements) {
  std::map<std::string, NodeId> functions;
  for (auto id : statements)
    if (at(id).tag == Tag::SDef || at(id).tag == Tag::SGenericDef)
      functions.emplace(at(id).text, id);
  std::map<NodeId, std::set<NodeId>> edges;
  // References to function values also form dependencies. Respect lexical
  // shadowing so a local variable or pattern binder does not create an edge.
  std::function<void(NodeId, NodeId, std::set<std::string>)> walk =
      [&](NodeId id, NodeId owner, std::set<std::string> locals) {
        const auto& node = at(id);
        if (node.tag == Tag::EVar && !locals.count(node.text)) {
          const auto found = functions.find(node.text);
          if (found != functions.end()) edges[owner].insert(found->second);
        }
        if (node.tag == Tag::ELambda) locals.insert(at(node.children[0]).text);
        if (node.tag == Tag::SDef) {
          locals.insert(node.text);
          for (auto p : children_of(node.children[0]))
            locals.insert(at(p).text);
        }
        if (node.tag == Tag::MatchCase || node.tag == Tag::MatchExprCase) {
          std::vector<NodeId> patterns{node.children[0]};
          while (!patterns.empty()) {
            const auto p = patterns.back();
            patterns.pop_back();
            const auto& pattern = at(p);
            if (pattern.tag == Tag::PBind || pattern.tag == Tag::PTypeBind ||
                pattern.tag == Tag::Name)
              locals.insert(pattern.text);
            patterns.insert(patterns.end(), pattern.children.begin(),
                            pattern.children.end());
          }
        }
        for (std::size_t i = 0; i < node.children.size(); ++i) {
          auto inner = locals;
          if (node.tag == Tag::SFor && i == 1) inner.insert(node.text);
          // Annotations contain names in a separate namespace, not value edges.
          if (tag_name(node.tag)[0] != 'T')
            walk(node.children[i], owner, std::move(inner));
          if (node.tag == Tag::List || node.tag == Tag::Program) {
            const auto& child = at(node.children[i]);
            if (child.tag == Tag::SVar || child.tag == Tag::SDef)
              locals.insert(child.text);
            if (child.tag == Tag::STupleBinding)
              for (auto item : children_of(child.children[1]))
                locals.insert(at(item).text);
          }
        }
      };
  for (const auto& entry : functions) {
    const auto& node = at(entry.second);
    const bool generic = node.tag == Tag::SGenericDef;
    std::set<std::string> locals;
    for (auto p : children_of(node.children[generic ? 1 : 0]))
      locals.insert(at(p).text);
    walk(node.children[generic ? 3 : 2], entry.second, std::move(locals));
  }

  // Tarjan SCCs identify every member of a recursive group in linear time.
  std::map<NodeId, int> discovery, low;
  std::set<NodeId> active;
  std::vector<NodeId> stack;
  int next = 0;
  const auto check_annotation = [&](NodeId id) {
    const auto& node = at(id);
    const bool generic = node.tag == Tag::SGenericDef;
    bool annotated = at(node.children[generic ? 2 : 1]).tag == Tag::Some;
    for (auto p : children_of(node.children[generic ? 1 : 0]))
      annotated = annotated && at(at(p).children[1]).tag != Tag::Error;
    if (!annotated) {
      current_span_ = node.span;
      has_span_ = node.span.line >= 1;
      fail(
          "Recursive function group requires explicit parameter and return "
          "types: " +
          node.text);
    }
  };
  std::function<void(NodeId)> connect = [&](NodeId id) {
    discovery[id] = low[id] = ++next;
    stack.push_back(id);
    active.insert(id);
    for (auto target : edges[id]) {
      if (!discovery.count(target)) {
        connect(target);
        low[id] = std::min(low[id], low[target]);
      } else if (active.count(target)) {
        low[id] = std::min(low[id], discovery[target]);
      }
    }
    if (low[id] != discovery[id]) return;
    std::vector<NodeId> group;
    NodeId member;
    do {
      member = stack.back();
      stack.pop_back();
      active.erase(member);
      group.push_back(member);
    } while (member != id);
    if (group.size() > 1 || edges[id].count(id))
      for (auto function : group) check_annotation(function);
  };
  for (const auto& entry : functions)
    if (!discovery.count(entry.second)) connect(entry.second);
}

CheckResult Checker::run() {
  if (!tree_.error.ok()) {
    error_ = tree_.error.message;
    error_line_ = tree_.error.line;
    error_column_ = tree_.error.column;
    diagnostic_ = tree_.error.diagnostic;
  }
  next_declaration_ = std::max(next_declaration_, types_.fresh_decl());
  {
    std::set<std::string> domains;
    for (const auto &n : tree_.arena.nodes())
      if (n.tag == Tag::SEnumDef)
        domains.insert(n.text);
    for (std::size_t i = 0; i < variants_.keys.size(); ++i)
      if (at(variants_.values[i]).tag == Tag::SEnumDef)
        domains.insert(variants_.keys[i]);
    std::set<std::string> members;
    for (const auto &n : tree_.arena.nodes())
      if (n.tag == Tag::SEnumDef)
        for (const auto child : children_of(n.children[1]))
          members.insert(at(child).text);
    std::function<bool(NodeId)> constant_bound = [&](NodeId id) {
      const auto &n = at(id);
      if (n.tag == Tag::TNamedType)
        return domains.count(n.text) || members.count(n.text);
      if (n.tag != Tag::TUnionType || n.children.empty())
        return false;
      for (auto c : n.children)
        if (!constant_bound(c))
          return false;
      return true;
    };
    for (NodeId id = 1; static_cast<std::size_t>(id) < tree_.arena.size();
         ++id) {
      const auto &n = at(id);
      if (n.tag == Tag::TypeParam && n.children.size() == 1 &&
          constant_bound(n.children[0]))
        mut(id).tag = Tag::EnumParam;
    }
  }
  register_declarations(tree_.root);
  preflight(tree_.root);
  Scope env = root_scope();
  if (has_base_) {
    env.vars = initial_globals_;
    env.funcs = initial_funcs_.copy();
    env.alias_defs = initial_alias_defs_.copy();
  }
  const auto statements = children_of(tree_.root);
  // Phase 1: headers and constructor names; no function or field bodies.
  for (auto statement : statements) {
    const auto& node = at(statement);
    if (node.tag == Tag::SRecordDef) {
      declare_top_level(node.text, env, "record");
      records_.put(node.text, statement);
      record_headers_.push_back(statement);
    } else if (node.tag == Tag::STraitDef) {
      declare_top_level(node.text, env, "trait");
      if (traits_.get(node.text) >= 0)
        fail("Duplicate trait definition: " + node.text);
      else
        traits_.put(node.text, statement);
    } else if (node.tag == Tag::STypeAlias) {
      // Publish the first alias for forward annotations. Later redefinitions
      // are checked at their source position, including layout preservation.
      if (env.alias_defs.get(node.text) < 0) {
        declare_top_level(node.text, env, "type alias");
        env.alias_defs.put(node.text, statement);
      }
    } else if (node.tag == Tag::SVariantDef || node.tag == Tag::SEnumDef) {
      registering_variant_headers_ = true;
      variant_definition(statement, env);
      registering_variant_headers_ = false;
    }
    if (!error_.empty()) break;
  }
  for (auto statement : statements) {
    const auto tag = at(statement).tag;
    if (tag != Tag::SRecordDef && tag != Tag::STraitDef &&
        tag != Tag::SVariantDef && tag != Tag::SEnumDef &&
        tag != Tag::STypeAlias)
      continue;
    prepare_parameters(children_of(at(statement).children[0]));
    if (!error_.empty()) break;
  }
  // Phase 2: layouts and signatures can reference any registered nominal head.
  for (auto statement : statements) {
    const auto& node = at(statement);
    if (node.tag == Tag::SRecordDef)
      record_definition(statement, env);
    else if (node.tag == Tag::STraitDef)
      trait_definition(statement, env);
    else if (node.tag == Tag::SVariantDef || node.tag == Tag::SEnumDef)
      variant_definition(statement, env);
    else
      continue;
    predeclared_types_.push_back(statement);
    if (!error_.empty()) break;
  }
  std::set<std::string> function_names;
  for (auto statement : statements) {
    const auto& node = at(statement);
    if (node.tag != Tag::SDef && node.tag != Tag::SGenericDef &&
        node.tag != Tag::SExternDef)
      continue;
    if (!function_names.insert(node.text).second) {
      fail("Duplicate function declaration: " + node.text);
      break;
    }
    declare_top_level(node.text, env, "function");
    if (!error_.empty()) break;
    if (node.tag != Tag::SExternDef)
      pending_functions_.emplace(node.text, statement);
  }
  if (error_.empty()) check_recursive_annotations(statements);
  for (auto statement : statements) {
    if (!error_.empty()) break;
    if (at(statement).tag != Tag::SExternDef) continue;
    env = define_named(statement, env, true, at(statement).text);
    predeclared_functions_.push_back(statement);
  }
  for (auto statement : statements) {
    const auto& node = at(statement);
    const bool generic = node.tag == Tag::SGenericDef;
    if (node.tag != Tag::SDef && !generic) continue;
    if (generic) {
      // Register signatures first; bodies are checked in the ordinary phase.
      register_generic_signature(statement, env);
      generic_funcs_.put(node.text, statement);
      declaration_state_[statement] = 2;
    } else {
      if (at(node.children[1]).tag != Tag::Some) continue;
      std::vector<TypeId> params;
      for (auto param : children_of(node.children[0]))
        params.push_back(annotation(at(param).children[1], env));
      const auto result = annotation(at(node.children[1]).children[0], env);
      const Function prototype{node.text, params, result, result, false, true};
      env.vars.put(Binding{node.text, fn_type(prototype), false, true, true});
      predeclared_functions_.push_back(statement);
      declaration_types_[statement] = fn_type(prototype);
    }
    if (!error_.empty()) break;
  }
  root_scope_ = env;
  Scope result = env;
  if (error_.empty()) {
    result = program(tree_.root, env);
  } else {
    record_current_error();
  }
  if (!has_error_) {
    validate_methods(result);
    finish_inference(result);
  }
  register_declarations(tree_.root);
  const CheckerBase base = make_base(result.vars, result.funcs,
                                     result.alias_defs);
  restore_first_error();
  CheckResult checked;
  checked.diagnostics = diagnostics_;
  for (auto& entry : declaration_types_) entry.second = inference_normal(entry.second);
  for (auto& member : members_) {
    member.owner = inference_normal(member.owner); member.type = inference_normal(member.type);
  }
  const auto normalize_union_signature = [&](TypeId signature) {
    signature = substitute_type(signature, Table{});
    const auto node = type(signature);
    if (node.tag != TypeTag::Func || node.children.empty()) return signature;
    return function_type(
        std::vector<TypeId>(node.children.begin(), node.children.end() - 1),
        node.children.back());
  };
  for (auto& dispatch : union_dispatches_) {
    dispatch.owner = substitute_type(dispatch.owner, Table{});
    dispatch.signature = normalize_union_signature(dispatch.signature);
    // Resolving an annotated returned function can flatten additional ordinary
    // arguments after the declaration's explicit parameter count.
    if (type(dispatch.signature).tag == TypeTag::Func)
      dispatch.self_parameters.resize(
          type(dispatch.signature).children.size() - 1, false);
    for (auto& entry : dispatch.cases) {
      entry.method.owner = substitute_type(entry.method.owner, Table{});
      entry.method.type = normalize_union_signature(entry.method.type);
    }
  }
  for (auto& entry : calls_) {
    // Deferred specialization can revisit an existing AST node. Freeze the
    // final checked expressions, not a signature from an earlier inference pass.
    const auto& site = at(entry.first);
    entry.second.callee = expression_types_[site.children[0]];
    entry.second.result = expression_types_[entry.first];
    entry.second.arguments.clear();
    for (const auto arg : children_of(site.children[1]))
      entry.second.arguments.push_back(expression_types_[at(arg).children[0]]);
  }
  for (auto& entry : iterations_) {
    if (entry.second.iterator >= 0) entry.second.iterator = substitute_type(entry.second.iterator, Table{});
    entry.second.element = substitute_type(entry.second.element, Table{});
  }
  for (auto& expected : expected_types_) expected.second = substitute_type(expected.second, Table{});
  for (auto& conversion : conversions_) {
    conversion.from = substitute_type(conversion.from, Table{});
    conversion.to = substitute_type(conversion.to, Table{});
  }
  checked.tree = std::move(tree_);
  checked.link_tree = std::move(link_tree_);
  checked.types = std::move(types_);
  checked.globals = result.vars;
  checked.declaration_types = std::move(declaration_types_);
  checked.members = std::move(members_);
  checked.union_dispatches = std::move(union_dispatches_);
  checked.calls = std::move(calls_);
  checked.iterations = std::move(iterations_);
  checked.conversions = std::move(conversions_);
  checked.expected_types = std::move(expected_types_);
  checked.expression_types = std::move(expression_types_);
  checked.expression_bindings = std::move(expression_bindings_);
  checked.expression_declarations = std::move(expression_declarations_);
  checked.declarations = declarations_;
  checked.binder_declarations = binder_declarations_;
  checked.node_declarations.assign(checked.tree.arena.size(), kNoDecl);
  checked.expression_declaration_ids.assign(checked.tree.arena.size(), kNoDecl);
  for (const auto& entry : node_declarations_)
    checked.node_declarations.at(entry.first) = entry.second;
  for (std::size_t i = 0; i < checked.expression_declarations.size(); ++i) {
    const auto target = node_declarations_.find(checked.expression_declarations[i]);
    if (target != node_declarations_.end())
      checked.expression_declaration_ids[i] = target->second;
  }
  checked.instantiation_chain = std::move(instantiation_chain_);
  checked.error = error_;
  checked.diagnostic = diagnostic_;
  checked.error_line = error_line_;
  checked.error_column = error_column_;
  checked.unsupported = unsupported_;
  checked.base = base;
  checked.imported_node_offset = imported_node_offset_;
  if (checked.ok()) {
    try {
      check_coherence(checked.types, checked.declarations);
      audit_checked_exit(checked);
    } catch (const std::exception& e) {
      checked.error = e.what();
      checked.diagnostic.code = DiagnosticCode::Internal;
      checked.base = CheckerBase{};
    }
  }
  return checked;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

namespace {

struct LibraryAstBuilder {
  explicit LibraryAstBuilder(const TypeArena& source) : types(source) {}

  NodeId leaf(Tag tag, std::string text) {
    return arena.add(tag, std::move(text));
  }
  NodeId node(Tag tag, std::string text, std::vector<NodeId> children) {
    return arena.add(tag, std::move(text), std::move(children));
  }
  NodeId list(std::vector<NodeId> children) {
    return node(Tag::List, "", std::move(children));
  }
  TypeId self_type = kNoType;
  bool strict = false;
  NodeId type_arguments(const std::vector<TypeId>& values) {
    std::vector<NodeId> arguments;
    for (const auto id : values) {
      const auto& t = types[id];
      const bool constant = t.tag == TypeTag::ConstInt || t.tag == TypeTag::ConstParam || t.tag == TypeTag::ConstPack;
      NodeId value;
      if (constant) value = leaf(t.tag == TypeTag::ConstInt ? Tag::ConstInt : t.tag == TypeTag::ConstPack ? Tag::ConstPack : Tag::ConstName, t.text);
      else value = type_node(id);
      arguments.push_back(node(constant ? Tag::ConstArg : Tag::TypeArg, "", {value}));
    }
    return list(std::move(arguments));
  }
  NodeId type_node(TypeId id) {
    if (id == self_type) return leaf(Tag::TNamedType, "Self");
    const Type& typ = types[id];
    if (typ.tag == TypeTag::EnumSet) {
      std::vector<NodeId> values;
      for (auto v : typ.children)
        values.push_back(type_node(v));
      return node(Tag::TUnionType, "", std::move(values));
    }
    if (typ.tag == TypeTag::ConstExpr) {
      std::vector<NodeId> operands;
      for (auto v : typ.children)
        operands.push_back(type_node(v));
      return node(Tag::ConstExpr, "",
                  {node(Tag::EBinOp, typ.text, std::move(operands))});
    }

    switch (typ.tag) {
      case TypeTag::Int: return leaf(Tag::TIntType, "");
      case TypeTag::Float: return leaf(Tag::TFloatType, "");
      case TypeTag::Double: return leaf(Tag::TDoubleType, "");
      case TypeTag::Bool: return leaf(Tag::TBoolType, "");
      case TypeTag::String: return leaf(Tag::TStringType, "");
      case TypeTag::Unit: return leaf(Tag::TUnitType, "");
      case TypeTag::Self: return leaf(Tag::TNamedType, "Self");
      case TypeTag::Unknown:
        if (strict) throw std::runtime_error("Unresolved public declaration type; rebuild the library");
        return leaf(Tag::TUnitType, "");
      case TypeTag::Array:
        return node(Tag::TArrayType, "",
                    {type_node(typ.children.empty() ? kUnit
                                                   : typ.children[0])});
      case TypeTag::Tuple: {
        std::vector<NodeId> items;
        for (const TypeId child : typ.children) { items.push_back(type_node(child)); }
        return node(Tag::TTupleType, "", {list(std::move(items))});
      }
      case TypeTag::Func:
        if (typ.children.size() == 1) return node(Tag::TZeroFuncType, "", {type_node(typ.children[0])});
        return func_node(typ, 0);
      case TypeTag::Union: {
        auto result = type_node(typ.children[0]);
        for (std::size_t i = 1; i < typ.children.size(); ++i)
          result = node(Tag::TUnionType, "", {result, type_node(typ.children[i])});
        return result;
      }
      case TypeTag::Tensor:
        return tensor_node(typ);
      case TypeTag::Record:
      case TypeTag::Variant:
      case TypeTag::Trait:
      case TypeTag::EnumDomain:
      case TypeTag::EnumValue:
        return typ.children.empty() ? leaf(Tag::TNamedType, typ.text)
            : node(Tag::TAppliedType, typ.text, {type_arguments(typ.children)});
      case TypeTag::TypeParam:
      case TypeTag::ConstParam:
      case TypeTag::ConstPack:
        return leaf(Tag::TNamedType, typ.text);
      case TypeTag::ConstInt:
        return node(Tag::ConstArg, "",
                    {leaf(Tag::ConstInt, typ.text)});
      case TypeTag::TensorInput:
        return typ.children.empty() ? leaf(Tag::TUnitType, "")
                                    : type_node(typ.children[0]);
      default:
        if (strict) throw std::runtime_error("Unsupported public declaration type: " + std::string(type_tag_name(typ.tag)));
        return leaf(Tag::TUnitType, "");
    }
  }
  NodeId func_node(const Type& typ, std::size_t index) {
    if (index + 1 >= typ.children.size()) {
      return type_node(typ.children.empty() ? kUnit : typ.children.back());
    }
    return node(Tag::TFuncType, "",
                {type_node(typ.children[index]), func_node(typ, index + 1)});
  }
  NodeId tensor_node(const Type& typ) {
    std::vector<NodeId> arguments;
    for (std::size_t i = 0; i < typ.children.size(); ++i) {
      const Type& child = types[typ.children[i]];
      if (i == 0) {
        arguments.push_back(node(Tag::TypeArg, "", {type_node(typ.children[i])}));
      } else if (child.tag == TypeTag::ConstInt) {
        arguments.push_back(
            node(Tag::ConstArg, "", {leaf(Tag::ConstInt, child.text)}));
      } else if (child.tag == TypeTag::DynDim) {
        arguments.push_back(
            node(Tag::ConstArg, "", {leaf(Tag::ConstName, "_")}));
      } else if (child.tag == TypeTag::ConstParam ||
                 child.tag == TypeTag::ConstPack) {
        arguments.push_back(node(
            Tag::ConstArg, "",
            {leaf(child.tag == TypeTag::ConstPack ? Tag::ConstPack
                                                  : Tag::ConstName,
                  child.text)}));
      } else {
        arguments.push_back(node(Tag::TypeArg, "", {type_node(typ.children[i])}));
      }
    }
    return node(Tag::TAppliedType, "Tensor",
                {list(std::move(arguments))});
  }
  void collect_params(TypeId id, std::vector<std::pair<std::string, Tag>>& out) {
    const Type& typ = types[id];
    Tag tag = Tag::Error;
    if (typ.tag == TypeTag::TypeParam) { tag = Tag::TypeParam; }
    if (typ.tag == TypeTag::ConstParam) { tag = Tag::IntParam; }
    if (typ.tag == TypeTag::ConstPack) { tag = Tag::IntPackParam; }
    if (tag != Tag::Error && !typ.text.empty()) {
      for (const auto& entry : out) {
        if (entry.first == typ.text) { return; }
      }
      out.emplace_back(typ.text, tag);
      return;
    }
    for (const TypeId child : typ.children) { collect_params(child, out); }
  }
  NodeId generic_params(
      const std::vector<std::pair<std::string, Tag>>& params) {
    std::vector<NodeId> items;
    for (const auto& param : params) {
      items.push_back(leaf(param.second, param.first));
    }
    return list(std::move(items));
  }
  NodeId field(const std::string& name, TypeId type, bool mutable_field = false) {
    return node(Tag::Field, name,
                {leaf(mutable_field ? Tag::Mutable : Tag::Immutable, ""), type_node(type)});
  }
  NodeId param(const std::string& name, TypeId type) {
    return node(Tag::Param, name,
                {leaf(Tag::Immutable, ""), type_node(type)});
  }

  Arena arena;
  const TypeArena& types;
};

CheckerBase build_library_base(const Library& library) {
  LibraryAstBuilder builder(library.types);
  std::vector<NodeId> declarations;
  Table records;
  Table variants;
  Table traits;
  Arena constructors;
  Arena methods;
  Table method_ids;
  Bindings globals;
  std::vector<Function> functions;
  Table funcs;

  for (const LibraryDescriptor& descriptor : library.descriptors) {
    if (descriptor.kind != "record") { continue; }
    std::vector<std::pair<std::string, Tag>> params;
    std::vector<NodeId> fields;
    for (std::size_t i = 0; i < descriptor.member_names.size(); ++i) {
      const TypeId type = i < descriptor.member_types.size()
                              ? descriptor.member_types[i]
                              : (i < descriptor.field_types.size()
                                     ? descriptor.field_types[i]
                                     : kUnit);
      builder.collect_params(type, params);
      fields.push_back(builder.field(descriptor.member_names[i], type,
          !descriptor.member_mutable.empty() && descriptor.member_mutable.at(i)));
    }
    const NodeId definition =
        builder.node(Tag::SRecordDef, descriptor.name,
                     {builder.generic_params(params),
                      builder.list(std::move(fields))});
    records.put(descriptor.name, definition);
    declarations.push_back(definition);
  }

  Table variant_seen;
  for (const LibraryDescriptor& descriptor : library.descriptors) {
    if (descriptor.kind != "constructor") { continue; }
    if (variant_seen.get(descriptor.owner) >= 0) { continue; }
    variant_seen.put(descriptor.owner, 1);
    std::vector<std::pair<std::string, Tag>> params;
    std::vector<NodeId> ctors;
    for (const LibraryDescriptor& ctor : library.descriptors) {
      if (ctor.kind != "constructor" || ctor.owner != descriptor.owner) {
        continue;
      }
      std::vector<NodeId> fields;
      for (std::size_t i = 0; i < ctor.member_names.size(); ++i) {
        const TypeId type = i < ctor.member_types.size()
                                ? ctor.member_types[i]
                                : kUnit;
        builder.collect_params(type, params);
        fields.push_back(builder.field(ctor.member_names[i], type));
      }
      ctors.push_back(builder.node(Tag::Constructor, ctor.name,
                                   {builder.list(std::move(fields))}));
    }
    const NodeId definition =
        builder.node(Tag::SVariantDef, descriptor.owner,
                     {builder.generic_params(params),
                      builder.list(std::move(ctors))});
    variants.put(descriptor.owner, definition);
    declarations.push_back(definition);
    for (const LibraryDescriptor& ctor : library.descriptors) {
      if (ctor.kind != "constructor" || ctor.owner != descriptor.owner) {
        continue;
      }
      const std::vector<NodeId>& ctor_nodes =
          builder.arena[definition].children;
      const std::vector<NodeId> list_children =
          builder.arena[ctor_nodes[1]].children;
      for (const NodeId ctor_node : list_children) {
        if (builder.arena[ctor_node].text == ctor.name) {
          constructors.add(Tag::Constructor, ctor.name,
                           {ctor_node, definition});
        }
      }
    }
  }

  for (const LibraryDescriptor& descriptor : library.descriptors) {
    if (descriptor.kind != "trait") { continue; }
    std::vector<std::pair<std::string, Tag>> params;
    std::vector<NodeId> signatures;
    for (std::size_t i = 0; i < descriptor.member_names.size(); ++i) {
      const int arity =
          i < descriptor.member_arities.size() ? descriptor.member_arities[i]
                                               : 0;
      const TypeId result = i < descriptor.member_types.size()
                                ? descriptor.member_types[i]
                                : kUnit;
      builder.collect_params(result, params);
      std::vector<NodeId> method_params;
      method_params.push_back(
          builder.node(Tag::Param, "self",
                       {builder.leaf(Tag::Immutable, ""),
                        builder.leaf(Tag::TNamedType, "Self")}));
      for (int j = 0; j < arity; ++j) {
        method_params.push_back(builder.param("_", kUnit));
      }
      signatures.push_back(builder.node(
          Tag::MethodSig, descriptor.member_names[i],
          {builder.list(std::move(method_params)),
           builder.node(Tag::Some, "", {builder.type_node(result)})}));
    }
    const NodeId definition =
        builder.node(Tag::STraitDef, descriptor.name,
                     {builder.generic_params(params),
                      builder.list(std::move(signatures))});
    traits.put(descriptor.name, definition);
    declarations.push_back(definition);
  }

  for (const LibraryDescriptor& descriptor : library.descriptors) {
    if (descriptor.kind != "method") { continue; }
    std::vector<std::pair<std::string, Tag>> params;
    std::vector<NodeId> method_params;
    method_params.push_back(
        builder.node(Tag::Param, "self",
                     {builder.leaf(Tag::Immutable, ""),
                      builder.leaf(Tag::TNamedType, "Self")}));
    for (int i = 0; i < descriptor.parameter_count; ++i) {
      const TypeId type = static_cast<std::size_t>(i) <
                                  descriptor.field_types.size()
                              ? descriptor.field_types[static_cast<std::size_t>(i)]
                              : kUnit;
      builder.collect_params(type, params);
      method_params.push_back(builder.param("_", type));
    }
    const NodeId result =
        builder.node(Tag::Some, "", {builder.type_node(descriptor.type_id)});
    const NodeId method = builder.node(
        Tag::Method, descriptor.name,
        {builder.list(std::move(method_params)), result,
         builder.leaf(Tag::None, "")});
    const NodeId impl_params = builder.generic_params(params);
    const NodeId definition = builder.node(
        Tag::SImplementDef, descriptor.owner,
        {builder.generic_params(params), builder.list({method})});
    declarations.push_back(definition);
    const int index = static_cast<int>(methods.add(
        Tag::Method, descriptor.owner, {method, impl_params}));
    method_ids.put(descriptor.owner + "\n" + descriptor.name, index);
  }

  for (const LibrarySymbol& symbol : library.symbols) {
    if (symbol.type_id < 0) { continue; }
    bool mutable_binding = false;
    if (symbol.declaration_offset >= 0 &&
        static_cast<std::size_t>(symbol.declaration_offset) <
            library.descriptors.size()) {
      mutable_binding =
          (library.descriptors[static_cast<std::size_t>(
               symbol.declaration_offset)]
               .flags &
           1) != 0;
    }
    const bool named_function = symbol.kind == "function";
    globals.put(Binding{symbol.name, symbol.type_id, mutable_binding, true,
                        named_function});
    if (named_function) {
      const Type& type = library.types[symbol.type_id];
      if (type.tag == TypeTag::Func && type.children.size() >= 2) {
        Function fn;
        fn.name = symbol.name;
        for (std::size_t i = 0; i + 1 < type.children.size(); ++i) {
          fn.params.push_back(type.children[i]);
        }
        fn.declared = type.children.back();
        fn.checking = false;
        const int id = static_cast<int>(functions.size());
        functions.push_back(fn);
        funcs.put(symbol.name, id);
      }
    }
  }

  const NodeId root = builder.list(std::move(declarations));
  CheckerBase base;
  base.types = library.types;
  base.globals = globals;
  auto data = std::make_shared<CheckerBaseData>();
  data->tree.arena = std::move(builder.arena);
  data->tree.root = root;
  data->functions = std::move(functions);
  data->funcs = funcs;
  data->records = records;
  data->variants = variants;
  data->traits = traits;
  data->constructors = std::move(constructors);
  data->methods = std::move(methods);
  data->method_ids = method_ids;
  base.data = data;
  return base;
}

}  // namespace

CheckerBase base_from_library(const Library& library) {
  return build_library_base(library);
}

int Bindings::find(const std::string& name) const {
  for (std::size_t i = items_.size(); i > 0; --i) {
    if (items_[i - 1].name == name) { return static_cast<int>(i - 1); }
  }
  return -1;
}

int Bindings::find_id(int id) const {
  if (id < 0) { return -1; }
  for (std::size_t i = 0; i < items_.size(); ++i) {
    if (items_[i].id == id) { return static_cast<int>(i); }
  }
  return -1;
}

void Bindings::put(Binding binding) {
  if (binding.id < 0) { binding.id = next_binding_id(); }
  const int index = find_id(binding.id);
  if (index >= 0) {
    items_[static_cast<std::size_t>(index)] = std::move(binding);
    return;
  }
  items_.push_back(std::move(binding));
}

CheckResult check(ParseResult tree) {
  Checker checker(std::move(tree));
  return checker.run();
}

CheckResult check_with_base(ParseResult tree, const CheckerBase& base) {
  Checker checker(std::move(tree), &base);
  return checker.run();
}

std::string check_to_json(const CheckResult& result) {
  if (!result.error.empty()) {
    std::string out = std::string("{\"kind\":\"") +
                      (result.unsupported ? "unsupported" : "type") +
                      "\",\"error\":" + quote_json(result.error);
    if (result.error_line > 0) {
      out += ",\"line\":" + std::to_string(result.error_line) +
             ",\"column\":" + std::to_string(result.error_column);
    }
    out += diagnostic_json(result.diagnostic);
    if (result.diagnostics.size() > 1) {
      out += ",\"diagnostics\":[";
      for (std::size_t i = 0; i < result.diagnostics.size(); ++i) {
        const Diagnostic& d = result.diagnostics[i];
        if (i > 0) out += ",";
        out += "{\"error\":" + quote_json(d.message);
        if (d.line > 0)
          out += ",\"line\":" + std::to_string(d.line) +
                 ",\"column\":" + std::to_string(d.column);
        out += diagnostic_json(d) + "}";
      }
      out += "]";
    }
    out += "}";
    return out;
  }
  std::string globals = "[";
  for (int i = 0; i < result.globals.count(); ++i) {
    const Binding& binding = result.globals[i];
    if (i > 0) { globals += ","; }
    globals += "[";
    globals += quote_json(binding.name);
    globals += ",";
    globals += type_json(result.types, binding.type);
    globals += ",";
    globals += binding.mutable_binding ? "1" : "0";
    globals += ",";
    globals += binding.initialized ? "1" : "0";
    globals += "]";
  }
  globals += "]";
  return "{\"version\":\"mulang-check-v1\",\"ast\":" + to_json(result.tree) +
         ",\"globals\":" + globals + "}";
}

namespace {
void checkpoint_table(snapshot::Writer& out, const Table& table) {
  out.count(table.keys.size());
  for (std::size_t i = 0; i < table.keys.size(); ++i) {
    out.text(table.keys[i]);
    out.integer(table.values[i]);
  }
}
Table checkpoint_table(snapshot::Reader& in) {
  Table table;
  const int size = in.count();
  for (int i = 0; i < size; ++i) {
    const auto key = in.text();
    const int value = in.integer();
    table.put(key, value);
  }
  return table;
}
void checkpoint_scope(snapshot::Writer& out, const Scope& scope) {
  snapshot::write_bindings(out, scope.vars);
  checkpoint_table(out, scope.funcs);
  checkpoint_table(out, scope.aliases);
  checkpoint_table(out, scope.alias_defs);
  checkpoint_table(out, scope.bounds);
  out.integer(scope.function_id);
  out.integer(scope.loop_depth);
  out.integer(scope.depth);
}
Scope checkpoint_scope(snapshot::Reader& in, const TypeArena& types) {
  Scope scope;
  scope.vars = snapshot::read_bindings(in, types);
  scope.funcs = checkpoint_table(in);
  scope.aliases = checkpoint_table(in);
  scope.alias_defs = checkpoint_table(in);
  scope.bounds = checkpoint_table(in);
  scope.function_id = in.integer();
  scope.loop_depth = in.integer();
  scope.depth = in.integer();
  return scope;
}
}  // namespace

std::string write_checker_base(const CheckerBase& base) {
  snapshot::Writer out;
  // Private build artifacts support only the current format. Old libraries
  // must be rebuilt rather than restoring incomplete declaration identities.
  out.text("mulang-cpp-checker-v14-diagnostics");
  out.count(base.types.size());
  for (const auto& type : base.types.items()) {
    out.text(type_tag_name(type.tag));
    out.text(type.text);
    out.integers(type.children);
    out.integer(type.binder);
    out.integer(type.parameter_index);
    out.integer(type.declaration);
  }
  snapshot::write_bindings(out, base.globals);
  const auto data = std::static_pointer_cast<CheckerBaseData>(base.data);
  if (!data) throw std::runtime_error("Missing checker checkpoint data");
  snapshot::write_arena(out, data->tree.arena);
  out.integer(data->tree.root);
  out.count(data->functions.size(), "function records");
  for (const auto& function : data->functions) {
    out.text(function.name);
    out.integers(function.params);
    out.integer(function.declared);
    out.integer(function.result);
    out.integer(function.has_return);
    out.integer(function.checking);
  }
  checkpoint_table(out, data->funcs);
  checkpoint_table(out, data->alias_defs);
  checkpoint_table(out, data->records);
  checkpoint_table(out, data->variants);
  checkpoint_table(out, data->traits);
  checkpoint_table(out, data->generic_funcs);
  checkpoint_table(out, data->method_ids);
  snapshot::write_arena(out, data->constructors);
  snapshot::write_arena(out, data->methods);
  snapshot::write_arena(out, data->trait_impls);
  // Only generic definitions have a nonempty lexical checkpoint.
  std::vector<int> scopes;
  for (std::size_t i = 0; i < data->template_scopes.size(); ++i) {
    const auto& scope = data->template_scopes[i];
    if (scope.vars.count() || scope.funcs.count() || scope.aliases.count() ||
        scope.alias_defs.count())
      scopes.push_back(i);
  }
  out.count(scopes.size());
  for (const int i : scopes) {
    out.integer(i);
    checkpoint_scope(out, data->template_scopes[i]);
  }
  checkpoint_table(out, data->parameter_types);
  out.count(base.declarations.size());
  for (const auto& d : base.declarations) {
    out.integer(d.id);
    out.integer(d.owner);
    out.integer(d.node);
    out.text(tag_name(d.kind));
    out.text(d.name);
    out.text(d.key);
    out.integer(d.type);
    out.integer(d.mutable_field);
    out.integer(d.target); out.integer(d.trait); out.integer(d.bound); out.integer(d.mutable_parameter);
  }
  out.count(base.binder_declarations.size());
  for (const auto& entry : base.binder_declarations) {
    out.integer(entry.first);
    out.integer(entry.second);
  }
  return out.bytes;
}

CheckerBase read_checker_base(std::string_view bytes) {
  snapshot::Reader in(bytes);
  if (in.text() != "mulang-cpp-checker-v14-diagnostics")
    throw std::runtime_error(
        "Unsupported checker checkpoint version; rebuild the compiled MLBC library");
  CheckerBase base;
  base.types.items().clear();
  const int type_count = in.count();
  if (type_count < 7) in.fail();
  for (int i = 0; i < type_count; ++i) {
    Type type;
    if (!type_tag_from_name(in.text(), type.tag)) in.fail();
    type.text = in.text();
    type.children = in.integers();
    type.binder = in.integer();
    type.parameter_index = in.integer();
    type.declaration = in.integer();
    if (type.binder < -1 || type.parameter_index < -1 ||
        type.declaration < -1 ||
        (type.binder < 0) != (type.parameter_index < 0) ||
        (type.declaration >= 0 && !mulang_vm::nominal_tag(type.tag)))
      in.fail();
    for (const int child : type.children)
      if (child < 0 || child >= type_count) in.fail();
    if (i < 7 && static_cast<int>(type.tag) != i) in.fail();
    base.types.items().push_back(std::move(type));
  }
  base.globals = snapshot::read_bindings(in, base.types);
  auto data = std::make_shared<CheckerBaseData>();
  data->tree.arena = snapshot::read_arena(in);
  data->tree.root = in.integer();
  const int node_count = static_cast<int>(data->tree.arena.size());
  if (data->tree.root < 0 || data->tree.root >= node_count) in.fail();
  for (const auto& node : data->tree.arena.nodes())
    for (const auto child : node.children)
      if (child < 0 || child >= node_count) in.fail();
  const int functions = in.count();
  for (int i = 0; i < functions; ++i) {
    Function fn;
    fn.name = in.text();
    fn.params = in.integers();
    fn.declared = in.integer();
    fn.result = in.integer();
    fn.has_return = in.integer();
    fn.checking = in.integer();
    for (const int type : fn.params)
      if (type < 0 || type >= type_count) in.fail();
    if (fn.declared < -1 || fn.declared >= type_count || fn.result < -1 ||
        fn.result >= type_count)
      in.fail();
    data->functions.push_back(std::move(fn));
  }
  data->funcs = checkpoint_table(in);
  data->alias_defs = checkpoint_table(in);
  data->records = checkpoint_table(in);
  data->variants = checkpoint_table(in);
  data->traits = checkpoint_table(in);
  data->generic_funcs = checkpoint_table(in);
  data->method_ids = checkpoint_table(in);
  data->constructors = snapshot::read_arena(in);
  data->methods = snapshot::read_arena(in);
  data->trait_impls = snapshot::read_arena(in);
  data->template_scopes.resize(node_count);
  const int scopes = in.count();
  for (int i = 0; i < scopes; ++i) {
    const int index = in.integer();
    if (index < 0 || index >= node_count) in.fail();
    data->template_scopes[index] = checkpoint_scope(in, base.types);
  }
  data->parameter_types = checkpoint_table(in);
  for (std::size_t i = 0; i < data->parameter_types.keys.size(); ++i) {
    const int node = std::stoi(data->parameter_types.keys[i]);
    const int type = data->parameter_types.values[i];
    if (node <= 0 || node >= node_count || type < 0 || type >= type_count ||
        base.types[type].binder < 0) in.fail();
  }
  const int declaration_count = in.count();
  std::map<DeclId, NodeId> declaration_nodes;
  std::map<NodeId, DeclId> node_declarations;
  std::map<std::string, DeclId> declaration_keys;
  for (int i = 0; i < declaration_count; ++i) {
    CheckedDeclaration d;
    d.id = in.integer();
    d.owner = in.integer();
    d.node = in.integer();
    if (!tag_from_name(in.text(), d.kind)) in.fail();
    d.name = in.text();
    d.key = in.text();
    d.type = in.integer();
    const int mutable_field = in.integer();
    if (mutable_field != 0 && mutable_field != 1) in.fail();
    d.mutable_field = mutable_field != 0;
    d.target = in.integer(); d.trait = in.integer(); d.bound = in.integer();
    const auto mutable_parameter = in.integer();
    if (mutable_parameter != 0 && mutable_parameter != 1) in.fail();
    d.mutable_parameter = mutable_parameter != 0;
    for (const auto reference : {d.target, d.trait, d.bound})
      if (reference < kNoType || reference >= type_count) in.fail();
    if (d.type < kNoType || d.type >= type_count) in.fail();
    if (d.id < 0 || d.owner < kNoDecl || d.node <= 0 || d.node >= node_count ||
        d.id == d.owner || data->tree.arena[d.node].tag != d.kind ||
        data->tree.arena[d.node].text != d.name ||
        !declaration_nodes.emplace(d.id, d.node).second ||
        !node_declarations.emplace(d.node, d.id).second)
      in.fail();
    // Parents are serialized before children, ruling out cycles as well as
    // dangling owners without requiring a recursive validation walk.
    if (d.owner >= 0 && !declaration_nodes.count(d.owner)) in.fail();
    if (!d.key.empty() && !declaration_keys.emplace(d.key, d.id).second) in.fail();
    base.declarations.push_back(std::move(d));
    base.types.reserve_decl(base.declarations.back().id);
    if (!base.declarations.back().key.empty())
      base.types.set_declaration_key(base.declarations.back().id,
                                     base.declarations.back().key);
  }
  for (const auto& type : base.types.items()) {
    if (type.declaration < 0) continue;
    const auto declaration = declaration_nodes.find(type.declaration);
    if (declaration == declaration_nodes.end()) continue;  // synthesized type
    const auto& node = data->tree.arena[declaration->second];
    const bool kind_matches =
        (type.tag == TypeTag::Record && node.tag == Tag::SRecordDef) ||
        (type.tag == TypeTag::Variant && node.tag == Tag::SVariantDef) ||
        (type.tag == TypeTag::EnumDomain && node.tag == Tag::SEnumDef) ||
        (type.tag == TypeTag::EnumValue && node.tag == Tag::Constructor) ||
        ((type.tag == TypeTag::Trait || type.tag == TypeTag::Self) &&
         node.tag == Tag::STraitDef);
    if (!kind_matches || type.text != node.text) in.fail();
  }
  const int binder_count = in.count();
  for (int i = 0; i < binder_count; ++i) {
    const int binder = in.integer();
    const int owner = in.integer();
    if (binder < 0 || !declaration_nodes.count(owner) ||
        !base.binder_declarations.emplace(binder, owner).second)
      in.fail();
    if (std::none_of(base.types.items().begin(), base.types.items().end(),
                     [&](const Type& type) { return type.binder == binder; }))
      in.fail();
  }
  for (const auto& type : base.types.items()) {
    if (type.binder < 0) continue;
    const auto owner = base.binder_declarations.find(type.binder);
    if (owner == base.binder_declarations.end()) in.fail();
    const auto declaration = std::find_if(
        base.declarations.begin(), base.declarations.end(),
        [&](const CheckedDeclaration& candidate) {
          return candidate.id == owner->second;
        });
    if (declaration == base.declarations.end()) in.fail();
    if (!declaration->key.empty())
      base.types.set_binder_key(
          type.binder, declaration->key + "/parameters");
  }
  for (std::size_t i = 0; i < data->parameter_types.keys.size(); ++i) {
    const auto node = std::stoi(data->parameter_types.keys[i]);
    const auto type = data->parameter_types.values[i];
    const auto declaration = node_declarations.find(node);
    // Compiler synthesized Tensor parameters have no source declaration.
    if (declaration == node_declarations.end()) continue;
    const auto& d = *std::find_if(base.declarations.begin(), base.declarations.end(),
        [&](const CheckedDeclaration& candidate) {
          return candidate.id == declaration->second;
        });
    const auto binder = base.binder_declarations.find(base.types[type].binder);
    if (binder == base.binder_declarations.end() || binder->second != d.owner)
      in.fail();
  }
  in.end();
  base.data = std::move(data);
  return base;
}

}  // namespace mulang_frontend

namespace mulang_frontend {
CheckerBase base_from_public_metadata(const mulang_vm::TypeMetadata& metadata,
                                      const std::vector<std::string>& strings) {
  try {
    check_coherence(metadata);
    audit_public_type_exit(metadata, "public declaration import");
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string(e.what()) + "; rebuild the library");
  }
  using Kind = mulang_vm::DeclarationKind;
  CheckerBase base;
  base.types.items().assign(metadata.types.begin(), metadata.types.end());
  for (const auto& d : metadata.declarations) {
    base.types.reserve_decl(d.id);
    if (!d.key.empty()) base.types.set_declaration_key(d.id, d.key);
  }
  auto data = std::make_shared<CheckerBaseData>();
  LibraryAstBuilder b(base.types);
  b.strict = true;
  std::map<DeclId, NodeId> nodes;
  std::map<DeclId, const mulang_vm::StaticDeclaration*> entries;
  for (const auto& d : metadata.declarations) entries.emplace(d.id, &d);
  for (const auto& binder : metadata.binders) {
    const auto owner = entries.find(binder.owner);
    if (owner != entries.end() && !owner->second->key.empty())
      base.types.set_binder_key(binder.binder, owner->second->key + "/parameters");
  }
  const auto generics = [&](DeclId owner) {
    std::vector<const mulang_vm::StaticDeclaration*> parameters;
    for (const auto& d : metadata.declarations)
      if (d.owner == owner &&
          (d.kind == Kind::TypeParameter || d.kind == Kind::ConstParameter ||
           d.kind == Kind::ConstPackParameter || d.kind == Kind::EnumParameter))
        parameters.push_back(&d);
    std::sort(parameters.begin(), parameters.end(), [](auto a, auto c) { return a->parameter_index < c->parameter_index; });
    std::vector<NodeId> result;
    for (const auto* d : parameters) {
      const auto tag = d->kind == Kind::TypeParameter    ? Tag::TypeParam
                       : d->kind == Kind::ConstParameter ? Tag::IntParam
                       : d->kind == Kind::EnumParameter  ? Tag::EnumParam
                                                         : Tag::IntPackParam;
      const auto id = b.node(tag, d->name, d->bound < 0 ? std::vector<NodeId>{} : std::vector<NodeId>{b.type_node(d->bound)});
      nodes[d->id] = id;
      if (d->type >= 0) data->parameter_types.put(decimal(id), d->type);
      result.push_back(id);
    }
    return b.list(std::move(result));
  };
  const auto fields = [&](DeclId owner) {
    std::vector<NodeId> result;
    for (const auto& d : metadata.declarations) {
      if (d.owner != owner || d.kind != Kind::Field) continue;
      if (d.type < 0) throw std::runtime_error("Missing public field type; rebuild the library");
      const auto id = b.field(d.name, d.type, d.mutable_field);
      nodes[d.id] = id; result.push_back(id);
    }
    return b.list(std::move(result));
  };
  const auto callable = [&](const mulang_vm::StaticDeclaration& d, Tag tag, TypeId self) {
    if (d.type < 0 || base.types[d.type].tag != TypeTag::Func)
      throw std::runtime_error("Missing public callable signature; rebuild the library");
    const auto signature = base.types[d.type].children;
    std::vector<NodeId> params;
    b.self_type = self;
    std::size_t count = 0;
    for (const auto& p : metadata.declarations)
      if (p.owner == d.id && p.kind == Kind::Parameter) ++count;
    if (count >= signature.size()) throw std::runtime_error("Public callable parameter count mismatch");
    for (std::size_t i = 0; i < count; ++i) {
      std::string name = i == 0 && self >= 0 ? "self" : "p" + std::to_string(i);
      const mulang_vm::StaticDeclaration* parameter = nullptr;
      for (const auto& p : metadata.declarations)
        if (p.owner == d.id && p.kind == Kind::Parameter && p.parameter_index == static_cast<int>(i)) { name = p.name; parameter = &p; }
      const auto id = b.param(name, signature[i]);
      if (parameter) {
        nodes[parameter->id] = id;
        if (parameter->mutable_parameter) b.arena[b.arena[id].children[0]].tag = Tag::Mutable;
      }
      params.push_back(id);
    }
    const auto output = count + 1 == signature.size() ? signature.back()
        : base.types.intern(TypeTag::Func, {signature.begin() + count, signature.end()});
    const auto result = b.node(Tag::Some, "", {b.type_node(output)});
    b.self_type = kNoType;
    std::vector<NodeId> children{b.list(std::move(params)), result};
    if (tag == Tag::Method) children.push_back(b.leaf(Tag::None, ""));
    const auto id = b.node(tag, d.name, std::move(children));
    nodes[d.id] = id;
    return id;
  };
  std::vector<NodeId> root;
  // Declarations are recovered from their explicit owners, never from layouts
  // or code names. Layout order is restored separately by the code importer.
  for (const auto& d : metadata.declarations) {
    if (d.kind != Kind::Record && d.kind != Kind::Data && d.kind != Kind::Enum && d.kind != Kind::Trait) continue;
    std::vector<NodeId> members;
    Tag tag = d.kind == Kind::Record ? Tag::SRecordDef : d.kind == Kind::Data ? Tag::SVariantDef : d.kind == Kind::Enum ? Tag::SEnumDef : Tag::STraitDef;
    const auto params = generics(d.id);
    if (d.kind == Kind::Record) members = b.arena[fields(d.id)].children;
    if (d.kind == Kind::Data || d.kind == Kind::Enum)
      for (const auto& ctor : metadata.declarations)
        if (ctor.owner == d.id && ctor.kind == Kind::Constructor) {
          const auto id = b.node(Tag::Constructor, ctor.name, {fields(ctor.id)});
          nodes[ctor.id] = id; members.push_back(id);
        }
    if (d.kind == Kind::Trait)
      for (const auto& method : metadata.declarations)
        if (method.owner == d.id && method.kind == Kind::MethodSignature) {
          const auto self = base.types[method.type].children.front();
          members.push_back(callable(method, Tag::MethodSig, self));
        }
    const auto id = b.node(tag, d.name, {params, b.list(std::move(members))});
    nodes[d.id] = id; root.push_back(id);
    if (d.kind == Kind::Record) data->records.put(d.name, id);
    else if (d.kind == Kind::Trait) data->traits.put(d.name, id);
    else {
      data->variants.put(d.name, id);
      for (const auto ctor : b.arena[b.arena[id].children[1]].children)
        data->constructors.add(Tag::Constructor, b.arena[ctor].text, {ctor, id});
    }
  }
  for (const auto& d : metadata.declarations) {
    if (d.kind != Kind::Implementation && d.kind != Kind::TraitImplementation) continue;
    const auto params = generics(d.id);
    const auto& owner = base.types[d.target];
    std::vector<NodeId> methods;
    for (const auto& method : metadata.declarations) {
      if (method.owner != d.id || method.kind != Kind::Method) continue;
      const auto node = callable(method, Tag::Method, d.target);
      methods.push_back(node);
      const auto index = static_cast<int>(data->methods.add(Tag::Method, owner.text, {node, params}));
      const std::string concrete = owner.text + "\n" + method.name;
      if (d.trait >= 0) {
        data->method_ids.put(base.types[d.trait].text + "\n" + concrete, index);
        data->method_ids.put(concrete, data->method_ids.get(concrete) == -1 ? index : -2);
      } else data->method_ids.put(concrete, index);
    }
    NodeId id;
    if (d.trait < 0) id = b.node(Tag::SImplementDef, owner.text, {params, b.list(std::move(methods))});
    else {
      const auto& trait = base.types[d.trait];
      const auto args = b.type_arguments(trait.children);
      id = b.node(Tag::STraitImplementDef, trait.text, {args, b.leaf(Tag::Name, owner.text), params, b.list(std::move(methods))});
      data->trait_impls.add(Tag::Name, trait.text, {d.target, d.trait});
    }
    nodes[d.id] = id; root.push_back(id);
  }
  for (const auto& d : metadata.declarations) {
    if (d.kind != Kind::TypeAlias) continue;
    if (d.type < 0) throw std::runtime_error("Missing public alias type; rebuild the library");
    const auto id = b.node(Tag::STypeAlias, d.name, {generics(d.id), b.type_node(d.type)});
    nodes[d.id] = id; root.push_back(id); data->alias_defs.put(d.name, id);
  }
  for (const auto& declaration : metadata.declarations) {
    if (declaration.kind != Kind::GenericFunction) continue;
    const auto& d = declaration;
    const auto& name = d.name;
    const auto params = generics(d.id);
    const auto method = callable(d, Tag::Method, kNoType);
    const auto children = b.arena[method].children;
    const auto id = b.node(Tag::SGenericDef, name, {params, children[0], children[1], b.leaf(Tag::None, "")});
    nodes[d.id] = id; root.push_back(id); data->generic_funcs.put(name, id);
  }
  for (const auto& symbol : metadata.symbols) {
    const auto entry = entries.find(symbol.declaration);
    const auto& name = strings.at(symbol.name_sid);
    if (entry != entries.end() && entry->second->kind == Kind::GenericFunction) continue;
    if (symbol.type <= 0) continue;
    const bool function = symbol.code_id != 0xffffffffu;
    base.globals.put({name, symbol.type, (symbol.flags & 1) != 0, true, function});
    if (function && base.types[symbol.type].tag == TypeTag::Func) {
      const auto& signature = base.types[symbol.type].children;
      Function fn; fn.name = name; fn.params.assign(signature.begin(), signature.end()-1);
      fn.declared = fn.result = signature.back(); fn.checking = false;
      data->funcs.put(name, static_cast<int>(data->functions.size())); data->functions.push_back(fn);
    }
  }
  data->tree.root = b.list(std::move(root));
  data->tree.arena = std::move(b.arena);
  data->template_scopes.resize(data->tree.arena.size());
  for (auto& scope : data->template_scopes) { scope.vars = base.globals; scope.funcs = data->funcs; scope.alias_defs = data->alias_defs; }
  for (const auto& d : metadata.declarations) {
    const auto found = nodes.find(d.id);
    if (found == nodes.end()) continue;
    const auto tag = data->tree.arena[found->second].tag;
    base.declarations.push_back({d.id, d.owner, found->second, tag, data->tree.arena[found->second].text,
                                 d.key, d.type, d.mutable_field, d.target, d.trait, d.bound, d.mutable_parameter});
  }
  for (const auto& binder : metadata.binders) base.binder_declarations.emplace(binder.binder, binder.owner);
  base.data = data;
  return base;
}

void import_core_templates(CheckerBase& base, std::string_view bytes,
                           const mulang_vm::TypeMetadata& metadata) {
  if (bytes.empty()) return;
  auto data = std::make_shared<CheckerBaseData>(*std::static_pointer_cast<const CheckerBaseData>(base.data));
  for (const auto& value : core::read_templates(bytes)) {
    const auto declaration = std::find_if(base.declarations.begin(), base.declarations.end(),
        [&](const auto& d) { return d.id == value.owner; });
    if (declaration == base.declarations.end() || declaration->kind != Tag::SGenericDef)
      throw std::runtime_error("Core template owner is not a generic declaration");
    const auto tree = core::elaborate_template(value, metadata);
    std::vector<NodeId> mapped(tree.arena.size(), -1);
    for (std::size_t i = 1; i < tree.arena.size(); ++i) {
      const auto& n = tree.arena[static_cast<NodeId>(i)];
      std::vector<NodeId> children;
      for (const auto child : n.children) children.push_back(mapped.at(child));
      mapped[i] = data->tree.arena.add(n.tag, n.text, std::move(children), n.span);
    }
    // Preserve public parameter/binder identities; only the dependent body is
    // supplied by Core. Its signature is the published declaration contract.
    auto& definition = data->tree.arena[declaration->node];
    const auto& supplied = tree.arena[tree.root];
    for (int list = 0; list != 2; ++list) {
      const auto& expected = data->tree.arena[definition.children.at(list)].children;
      const auto& actual = tree.arena[supplied.children.at(list)].children;
      if (expected.size() != actual.size())
        throw std::runtime_error("Core template/public parameter contract mismatch; rebuild the library");
      for (std::size_t i = 0; i < expected.size(); ++i)
        if (data->tree.arena[expected[i]].text != tree.arena[actual[i]].text)
          throw std::runtime_error("Core template/public parameter identity mismatch; rebuild the library");
    }
    definition.children.at(3) = mapped.at(tree.arena[tree.root].children.at(3));
  }
  data->template_scopes.resize(data->tree.arena.size());
  base.data = std::move(data);
}

}
