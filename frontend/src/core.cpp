#include "mulang_frontend/core.hpp"

#include <algorithm>
#include <sstream>

#include "fingerprint.hpp"
#include "intrinsics.hpp"
#include "mulang_frontend/coherence.hpp"
#include "mulang_frontend/core_templates.hpp"
#include "mulang_frontend/pattern_types.hpp"
#include "mulang_frontend/type_exit.hpp"
#include "mulang_frontend/union_dispatch.hpp"

namespace mulang_frontend::core {
namespace {
// Validate the frozen checker contract before eliminating source annotations.
// This is the former codegen input check, not a second type checker.
class CheckerContract {
 public:
  explicit CheckerContract(const CheckResult& checked) : checked_(checked) {}
  void validate() const;
 private:
  const CheckResult& checked_;
  const mulang_frontend::Node& node(NodeId id) const {
    if (id < 0 || static_cast<std::size_t>(id) >= checked_.tree.arena.size())
      throw Error("Invalid checked node reference");
    return checked_.tree.arena[id];
  }
  const Type& type(TypeId id) const { return checked_.types[id]; }
  const std::vector<NodeId>& list(NodeId id) const { return node(id).children; }
  TypeId typ(NodeId id, std::initializer_list<int>) const {
    if (id < 0 || static_cast<std::size_t>(id) >= checked_.expression_types.size() || checked_.expression_types[id] <= 0)
      throw Error("Missing checked expression type for " + std::string(tag_name(node(id).tag)) + " " + node(id).text, node(id).span);
    return checked_.expression_types[id];
  }
  TypeId declaration_type(NodeId id) const {
    const auto found = checked_.declaration_types.find(id);
    if (found == checked_.declaration_types.end() || found->second <= 0)
      throw Error("Missing checked declaration type for " + node(id).text, node(id).span);
    return found->second;
  }
};
void CheckerContract::validate() const {
  const auto valid_type = [&](TypeId id) {
    if (id <= 0 || static_cast<std::size_t>(id) >= checked_.types.size())
      throw Error("Invalid checked type reference: " + std::to_string(id));
    const auto tag = type(id).tag;
    if (tag == TypeTag::Unknown || tag == TypeTag::Deferred || tag == TypeTag::Error)
      throw Error("Unresolved checked type");
  };
  const auto valid_node = [&](NodeId id) {
    if (id < 0 || static_cast<std::size_t>(id) >= checked_.tree.arena.size())
      throw Error("Invalid checked node reference");
  };
  for (const auto& entry : checked_.declaration_types) {
    valid_node(entry.first);
    if (entry.second <= 0) throw Error("Invalid checked declaration type: " + std::string(tag_name(node(entry.first).tag)) + " " + node(entry.first).text);
    valid_type(entry.second);
    const auto& declaration = node(entry.first);
    if (declaration.tag == Tag::SVar && node(declaration.children[2]).tag == Tag::Some) {
      const auto initializer = node(declaration.children[2]).children[0];
      if (typ(initializer, {}) != entry.second) {
        const auto expected = checked_.expected_types.find(initializer);
        if (expected == checked_.expected_types.end() || expected->second != entry.second)
          throw Error("Missing checked expected type");
      }
    }
  }
  for (const auto& call : checked_.calls) {
    valid_node(call.first);
    valid_type(call.second.callee);
    valid_type(call.second.result);
    const auto& site = node(call.first);
    if (site.tag != Tag::ECall || typ(call.first, {}) != call.second.result ||
        typ(site.children[0], {}) != call.second.callee)
      throw Error("Checked call disagrees with expression types at " + std::to_string(call.first) + ": result " + std::to_string(typ(call.first, {})) + "/" + std::to_string(call.second.result) + ", callee " + std::to_string(typ(site.children[0], {})) + "/" + std::to_string(call.second.callee));
    if (call.second.kind == CallKind::Constructor) {
      valid_node(call.second.target);
      const auto& target = node(call.second.target);
      if (target.tag != Tag::SRecordDef && target.tag != Tag::Constructor)
        throw Error("Checked constructor target mismatch");
      const auto declaration = std::find_if(checked_.declarations.begin(), checked_.declarations.end(),
          [&](const auto& d) { return d.node == call.second.target; });
      if (declaration == checked_.declarations.end()) throw Error("Missing checked constructor declaration");
      const auto result_decl = type(call.second.result).declaration;
      if (result_decl != declaration->id && result_decl != declaration->owner)
        throw Error("Checked constructor result mismatch");
    } else if (call.second.kind == CallKind::NumericCast) {
      const auto result = type(call.second.result).tag;
      if (result != TypeTag::Int && result != TypeTag::Float && result != TypeTag::Double)
        throw Error("Checked numeric conversion result mismatch");
      const auto name = result == TypeTag::Int ? "cvtInt" : result == TypeTag::Float ? "cvtFloat" : "cvtDouble";
      if (node(site.children[0]).tag != Tag::EVar || node(site.children[0]).text != name)
        throw Error("Checked numeric conversion target mismatch");
    }
    const auto& args = list(site.children[1]);
    if (args.size() != call.second.arguments.size() || args.size() != call.second.argument_order.size())
      throw Error("Checked call argument count mismatch");
    std::vector<bool> ordered(args.size(), false);
    for (std::size_t i = 0; i < args.size(); ++i) {
      valid_type(call.second.arguments[i]);
      if (typ(node(args[i]).children[0], {}) != call.second.arguments[i])
        throw Error("Checked call argument type mismatch");
      const auto index = call.second.argument_order[i];
      if (index < 0 || static_cast<std::size_t>(index) >= args.size() || ordered[index])
        throw Error("Invalid checked call argument order");
      ordered[index] = true;
    }
  }
  for (const auto& member : checked_.members) {
    valid_node(member.site);
    valid_type(member.owner);
    valid_type(member.type);
    if (member.declaration >= 0) valid_node(member.declaration);
    if (member.field_index >= 0) {
      if (member.declaration < 0 ||
          node(member.declaration).tag != Tag::Field ||
          node(member.declaration).text !=
              (member.name.rfind("::") == std::string::npos
                   ? member.name
                   : member.name.substr(member.name.rfind("::") + 2)))
        throw Error("Checked field declaration mismatch");
      const auto owner = std::find_if(checked_.declarations.begin(), checked_.declarations.end(),
          [&](const auto& d) { return d.id == type(member.owner).declaration; });
      if (owner == checked_.declarations.end() || node(owner->node).tag != Tag::SRecordDef)
        throw Error("Checked field owner mismatch");
      const auto& fields = list(node(owner->node).children[1]);
      if (static_cast<std::size_t>(member.field_index) >= fields.size() || fields[member.field_index] != member.declaration)
        throw Error("Checked field offset mismatch");
    } else {
      if (member.dispatch.empty() || type(member.type).tag != TypeTag::Func)
        throw Error("Invalid checked method signature");
      if (member.declaration >= 0 &&
          node(member.declaration).text !=
              (member.name.rfind("::") == std::string::npos
                   ? member.name
                   : member.name.substr(member.name.rfind("::") + 2)))
        throw Error("Checked method declaration mismatch");
      const auto dispatch =
          type(member.owner).tag == TypeTag::Trait &&
                  member.name.compare(0, 7, "@trait:") != 0
              ? "@trait:" + type(member.owner).text + "::" + member.name
              : member.name;
      if (member.dispatch != dispatch) throw Error("Checked method dispatch mismatch");
      if (member.declaration >= 0 && member.parameter_count !=
          static_cast<int>(list(node(member.declaration).children[0]).size()) - 1)
        throw Error("Checked method arity mismatch");
    }
    // Check both sources of a member expression's type. Implicit operator and
    // iteration members belong to the enclosing expression/statement instead.
    if (node(member.site).tag == Tag::EFieldAccess &&
        (typ(member.site, {}) != member.type ||
         typ(node(member.site).children[0], {}) != member.owner))
      throw Error("Checked member disagrees with expression types");
  }
  for (const auto& loop : checked_.iterations) {
    valid_node(loop.first);
    if (node(loop.first).tag != Tag::SFor) throw Error("Checked iteration site mismatch");
    valid_type(loop.second.element);
    if (loop.second.iterator >= 0) valid_type(loop.second.iterator);
    if (declaration_type(loop.first) != loop.second.element)
      throw Error("Checked iteration element mismatch");
  }
  for (const auto& expected : checked_.expected_types) {
    valid_node(expected.first);
    valid_type(expected.second);
    const auto actual = typ(expected.first, {});
    if (actual != expected.second && std::none_of(checked_.conversions.begin(), checked_.conversions.end(),
        [&](const auto& conversion) { return conversion.from == actual && conversion.to == expected.second; }))
      throw Error("Missing checked conversion");
  }
  for (const auto& conversion : checked_.conversions) {
    valid_type(conversion.from);
    valid_type(conversion.to);
    if ((conversion.kind != ConversionKind::Identity &&
         conversion.kind != ConversionKind::TraitView) ||
        (conversion.kind == ConversionKind::TraitView &&
         type(conversion.to).tag != TypeTag::Trait))
      throw Error("Checked conversion kind mismatch");
  }
}

Op lower_op(Tag tag) {
  switch (tag) {
    case Tag::Error: return Op::Invalid;
    case Tag::List: return Op::Sequence;
    case Tag::None: return Op::Absent;
    case Tag::Some: return Op::Present;
    case Tag::Name: return Op::Symbol;
    case Tag::Mutable: return Op::Mutable;
    case Tag::Immutable: return Op::Immutable;
    case Tag::TypeParam: return Op::TypeParameter;
    case Tag::IntParam: return Op::ConstParameter;
    case Tag::EnumParam:
      return Op::EnumParameter;
    case Tag::IntPackParam: return Op::PackParameter;
    case Tag::ConstExpr:
      return Op::ConstantExpression;
    case Tag::ConstInt: return Op::ConstLiteral;
    case Tag::ConstArg: return Op::Argument;
    case Tag::ConstPack: return Op::PackUse;
    case Tag::ConstName: return Op::ConstSymbol;
    case Tag::TypeArg: return Op::Argument;
    case Tag::TIntType: return Op::TypeRef;
    case Tag::TFloatType: return Op::TypeRef;
    case Tag::TDoubleType: return Op::TypeRef;
    case Tag::TBoolType: return Op::TypeRef;
    case Tag::TStringType: return Op::TypeRef;
    case Tag::TUnitType: return Op::TypeRef;
    case Tag::TArrayType: return Op::TypeRef;
    case Tag::TQualifiedAppliedType: return Op::TypeRef;
    case Tag::TTupleType: return Op::TypeRef;
    case Tag::TAppliedType: return Op::TypeRef;
    case Tag::TQualifiedType: return Op::TypeRef;
    case Tag::TNamedType: return Op::TypeRef;
    case Tag::TFuncType: return Op::TypeRef;
    case Tag::TUnionType: return Op::TypeRef;
    case Tag::TZeroFuncType: return Op::TypeRef;
    case Tag::Field: return Op::Field;
    case Tag::Param: return Op::Parameter;
    case Tag::Constructor: return Op::Constructor;
    case Tag::MethodSig: return Op::MethodSignature;
    case Tag::Method: return Op::Method;
    case Tag::PatternField: return Op::PatternField;
    case Tag::MatchCase: return Op::MatchArm;
    case Tag::MatchExprCase: return Op::MatchValueArm;
    case Tag::LambdaParam: return Op::LambdaParameter;
    case Tag::ImportModule: return Op::Metadata;
    case Tag::ImportNames: return Op::Metadata;
    case Tag::ImportName: return Op::Metadata;
    case Tag::TupleItem: return Op::TupleBindingItem;
    case Tag::EInt: return Op::Int;
    case Tag::EFloat: return Op::Float;
    case Tag::EDouble: return Op::Double;
    case Tag::EString: return Op::String;
    case Tag::EBool: return Op::Bool;
    case Tag::EUnit: return Op::Unit;
    case Tag::EVar: return Op::Variable;
    case Tag::EArrayLiteral: return Op::Array;
    case Tag::ETupleLiteral: return Op::Tuple;
    case Tag::ENewArray: return Op::NewArray;
    case Tag::EPackArgument: return Op::PackUse;
    case Tag::ELambda: return Op::Lambda;
    case Tag::EZeroLambda: return Op::ZeroLambda;
    case Tag::EUnaryOp: return Op::Unary;
    case Tag::ECall: return Op::Call;
    case Tag::NamedArg: return Op::Argument;
    case Tag::PositionalArg: return Op::Argument;
    case Tag::ESubscript: return Op::Index;
    case Tag::EFieldAccess: return Op::Member;
    case Tag::EBinOp: return Op::Binary;
    case Tag::EConditional: return Op::Select;
    case Tag::EMatch: return Op::MatchValue;
    case Tag::STypeAlias: return Op::Alias;
    case Tag::SVariantDef: return Op::Data;
    case Tag::SEnumDef: return Op::Enum;
    case Tag::SPrint: return Op::Print;
    case Tag::SReturn: return Op::Return;
    case Tag::SBreak: return Op::Break;
    case Tag::SContinue: return Op::Continue;
    case Tag::SVar: return Op::Let;
    case Tag::SGenericDef: return Op::GenericFunction;
    case Tag::SExternDef: return Op::ExternalFunction;
    case Tag::SAssign: return Op::Assign;
    case Tag::SCompoundAssign: return Op::Update;
    case Tag::SFieldAssign: return Op::StoreField;
    case Tag::SSubscriptAssign: return Op::StoreIndex;
    case Tag::SExpr: return Op::Evaluate;
    case Tag::SModuleDecl: return Op::Metadata;
    case Tag::SImport: return Op::Metadata;
    case Tag::SExport: return Op::Metadata;
    case Tag::SRecordDef: return Op::Record;
    case Tag::STraitDef: return Op::Trait;
    case Tag::STraitImplementDef: return Op::TraitImplementation;
    case Tag::SImplementDef: return Op::Implementation;
    case Tag::SDef: return Op::Function;
    case Tag::SDeviceDef: return Op::DeviceFunction;
    case Tag::SIf: return Op::If;
    case Tag::SWhile: return Op::While;
    case Tag::SFor: return Op::For;
    case Tag::SMatch: return Op::Match;
    case Tag::STupleBinding: return Op::LetTuple;
    case Tag::PWildcard: return Op::PatternWildcard;
    case Tag::PBind: return Op::PatternBind;
    case Tag::PTypeBind:
      return Op::PatternTypeBind;
    case Tag::PInt: return Op::PatternInt;
    case Tag::PString: return Op::PatternString;
    case Tag::PBool: return Op::PatternBool;
    case Tag::PUnit: return Op::PatternUnit;
    case Tag::PTuple: return Op::PatternTuple;
    case Tag::PConstructor: return Op::PatternConstructor;
    case Tag::ForIterableExpr: return Op::Iterable;
    case Tag::ForRange: return Op::Range;
    case Tag::ExternBody: return Op::ExternalBody;
    case Tag::Program: return Op::Block;
    case Tag::TResolvedType: return Op::TypeRef;
    case Tag::ETensorIntrinsic: return Op::TensorIntrinsic;
    case Tag::Constraint: return Op::Metadata;
    case Tag::State: return Op::Metadata;
    case Tag::SStubVar: return Op::Metadata;
    case Tag::SCall: return Op::Metadata;
  }
  throw Error("Invalid source operation during Core lowering");
}

bool expression(Op op) {
  switch (op) {
    case Op::Int: case Op::Float: case Op::Double: case Op::String:
    case Op::Bool: case Op::Unit: case Op::Variable: case Op::Array:
    case Op::Tuple: case Op::NewArray: case Op::Lambda: case Op::ZeroLambda:
    case Op::Unary: case Op::Call: case Op::Construct: case Op::Index: case Op::TypeApply:
    case Op::Member: case Op::Binary: case Op::Select: case Op::MatchValue:
    case Op::TensorIntrinsic: return true;
    default: return false;
  }
}

int child_count(Op op) {
  switch (op) {
    case Op::Int: case Op::Float: case Op::Double: case Op::String:
    case Op::Bool: case Op::Unit: case Op::Variable: case Op::TypeRef:
    case Op::Absent: case Op::Mutable: case Op::Immutable:
    case Op::Break: case Op::Continue: case Op::IntrinsicBody: return 0;
    case Op::Argument: case Op::Present: case Op::Unary: case Op::Array:
    case Op::Tuple: case Op::ZeroLambda: case Op::Member: case Op::TypeApply:
    case Op::Assign: case Op::Evaluate: case Op::Print: case Op::Return:
    case Op::Iterable: case Op::Construct: case Op::Constructor:
    case Op::PatternField:
    case Op::PatternTuple:
    case Op::PatternConstructor:
    case Op::PatternTypeBind:
      return 1;
    case Op::Call: case Op::Index: case Op::Binary: case Op::Lambda:
    case Op::MatchValue: case Op::TensorIntrinsic: case Op::While:
    case Op::For: case Op::Match: case Op::Update: case Op::StoreField:
    case Op::MatchArm: case Op::MatchValueArm: case Op::Parameter:
    case Op::LambdaParameter: case Op::Field: case Op::MethodSignature:
    case Op::Record: case Op::Data: case Op::Enum: case Op::Trait:
    case Op::Implementation: return 2;
    case Op::Function: case Op::Method: case Op::Let: case Op::LetTuple:
    case Op::Select: case Op::If:
    case Op::StoreIndex: case Op::Range: case Op::NewArray: return 3;
    case Op::GenericFunction: case Op::TraitImplementation: case Op::DeviceFunction: return 4;
    default: return -1;
  }
}
}  // namespace

const char* op_name(Op op) noexcept {
  switch (op) {
#define MULANG_CORE_OP(name) case Op::name: return #name;
#include "mulang_frontend/core_ops.def"
#undef MULANG_CORE_OP
  }
  return "Invalid";
}

Module lower(CheckResult checked) {
  if (!checked.ok()) {
    SourceSpan span; span.line = checked.error_line; span.column = checked.error_column;
    throw Error(checked.error, span);
  }
  try {
    check_coherence(checked.types, checked.declarations);
  } catch (const std::exception &e) {
    throw Error(e.what());
  }
  CheckerContract(checked).validate();
  try { audit_checked_exit(checked); }
  catch(const std::exception& e) { throw Error(e.what()); }
  Module module;
  module.templates = capture_templates(checked);
  module.root = checked.tree.root;
  module.statement_modules = checked.tree.statement_modules;
  module.source_digest = fingerprint(canonical_tree(checked.tree.arena, checked.tree.root));
  module.calls = checked.calls;
  module.members = checked.members;
  module.union_dispatches = checked.union_dispatches;
  module.iterations = checked.iterations;
  module.expected_types = checked.expected_types;
  module.conversions = checked.conversions;
  module.nodes.resize(checked.tree.arena.size());
  const auto signature_has_tensor = [&](Id root) {
    std::vector<Id> pending{root};
    while (!pending.empty()) {
      const auto& node = checked.tree.arena[pending.back()]; pending.pop_back();
      if ((node.tag == Tag::TAppliedType || node.tag == Tag::TNamedType) && node.text == "Tensor") return true;
      pending.insert(pending.end(), node.children.begin(), node.children.end());
    }
    return false;
  };
  for (std::size_t i = 0; i < module.nodes.size(); ++i) {
    const auto& source = checked.tree.arena[static_cast<Id>(i)];
    auto& node = module.nodes[i];
    node.tag = lower_op(source.tag);
    node.text = source.text;
    node.children = source.children;
    node.span = source.span;
    if (node.tag == Op::DeviceFunction && source.children.size() == 4) {
      // Keep the declaration for DeviceCall metadata. The checked AST keeps
      // the full body for accel-dslc; Core does not need executable device
      // operations.
      node.children = {source.children[0], source.children[1],
                       source.children[2], source.children[2]};
    }
    if (node.tag == Op::Array && source.tag == Tag::EArrayLiteral &&
        source.children.size() == 2) {
      // Shape : Stride layout literals are device-DSL specific. Core only
      // checks the declaration; the accelerator builder reads the original
      // checked AST passed separately to accel-dslc.
      node.children = {source.children[0]};
    }
    if (i < checked.expression_types.size()) node.type = checked.expression_types[i];
    const auto declaration = checked.declaration_types.find(static_cast<Id>(i));
    if (declaration != checked.declaration_types.end()) node.declared_type = declaration->second;
    if (i < checked.expression_bindings.size()) node.binding = checked.expression_bindings[i];
    if (i < checked.node_declarations.size()) node.declaration = checked.node_declarations[i];
    if (node.declaration < 0 && i < checked.expression_declaration_ids.size())
      node.declaration = checked.expression_declaration_ids[i];
    if (node.tag == Op::TypeRef) {
      // Annotations are not executable syntax. The checked TypeId is authoritative.
      node.text.clear(); node.children.clear();
    }
    if (node.tag == Op::Index && !source.children.empty()) {
      const auto base = source.children[0];
      if (base >= 0 && static_cast<std::size_t>(base) < checked.expression_types.size()) {
        const auto typ = checked.expression_types[base];
        if (typ > 0 && checked.types[typ].tag != TypeTag::Array) {
          node.tag = Op::TypeApply;
          node.children = {base};
        }
      }
    }
    if (node.tag == Op::GenericFunction) {
      node.template_only =
          std::any_of(
              checked.tree.arena[source.children.at(0)].children.begin(),
              checked.tree.arena[source.children.at(0)].children.end(),
              [&](auto p) {
                return checked.tree.arena[p].tag == Tag::EnumParam ||
                       checked.tree.arena[p].tag == Tag::IntParam ||
                       checked.tree.arena[p].tag == Tag::IntPackParam ||
                       (checked.tree.arena[p].tag == Tag::TypeParam &&
                        !checked.tree.arena[p].children.empty());
              }) ||
          signature_has_tensor(source.children.at(1)) ||
          signature_has_tensor(source.children.at(2)) ||
          checked.tree.arena[source.children.at(3)].tag == Tag::ExternBody;
    }
    if (node.tag == Op::Call) {
      const auto call = module.calls.find(static_cast<Id>(i));
      if (call != module.calls.end() && call->second.kind == CallKind::Constructor) {
        // A constructor designator is a declaration, not an evaluated callee.
        node.tag = Op::Construct;
        node.children = {source.children.at(1)};
      }
    }
    if (node.tag == Op::Function || node.tag == Op::GenericFunction)
      node.intrinsic = task_intrinsic(source.text);
    Function function;
    function.node = static_cast<Id>(i);
    function.signature = node.declared_type;
    switch (node.tag) {
      case Op::Function: case Op::Method: case Op::ExternalFunction:
        function.params = checked.tree.arena[source.children.at(0)].children;
        function.body = source.children.size() > 2 ? source.children[2] : -1;
        function.kind = node.tag == Op::Method ? FunctionKind::Method :
                        node.tag == Op::ExternalFunction ? FunctionKind::External : FunctionKind::Ordinary;
        break;
      case Op::GenericFunction:
        function.params = checked.tree.arena[source.children.at(1)].children;
        function.body = source.children.at(3);
        function.kind = node.template_only ? FunctionKind::Template : FunctionKind::ErasedGeneric;
        break;
      case Op::Lambda:
        function.params = {source.children.at(0)};
        function.body = source.children.at(1); function.kind = FunctionKind::Lambda;
        function.signature = node.type;
        break;
      case Op::ZeroLambda:
        function.body = source.children.at(0); function.kind = FunctionKind::Lambda;
        function.signature = node.type;
        break;
      case Op::DeviceFunction:
        function.kind = FunctionKind::Device;
        break;
      default: continue;
    }
    module.functions.push_back(std::move(function));
  }
  for (const auto& function : module.functions) {
    const auto intrinsic = module.nodes[function.node].intrinsic;
    if (intrinsic < 0 || function.body < 0) continue;
    auto& body = module.nodes[function.body];
    body.tag = Op::IntrinsicBody;
    body.intrinsic = intrinsic;
    body.text.clear(); body.children.clear();
  }
  module.context = std::move(checked);
  try { verify(module); }
  catch(const Error&) { throw; }
  catch(const std::exception& e) { throw Error(e.what()); }
  return module;
}

void verify(const Module& module) {
  const auto fail = [&](const Node& node, const std::string& message) {
    throw Error("Core: " + message, node.span);
  };
  const auto valid_id = [&](Id id) {
    return id >= 0 && static_cast<std::size_t>(id) < module.nodes.size();
  };
  if (!valid_id(module.root)) throw Error("Core: invalid root");
  const auto& types = module.context.types;
  const auto union_error =
      union_dispatch_error(types, module.context.declarations, module.members,
                           module.union_dispatches);
  if (!union_error.empty()) throw Error("Core: " + union_error);

  TypeExitAudit exit_audit(types,module.context.declarations,module.context.binder_declarations,"executable Core");
  const auto valid_type = [&](TypeId type) {
    return type > 0 && static_cast<std::size_t>(type) < types.size() &&
           types[type].tag != TypeTag::Unknown && types[type].tag != TypeTag::Error &&
           types[type].tag != TypeTag::Deferred && types[type].tag != TypeTag::InferVar;
  };
  for (const auto& dispatch : module.union_dispatches) {
    exit_audit.check(dispatch.owner, "union owner");
    exit_audit.check(dispatch.signature, "union signature");
    for (const auto& entry : dispatch.cases) {
      exit_audit.check(entry.method.owner, "union case owner");
      exit_audit.check(entry.method.type, "union case signature");
    }
  }
  for (const auto& node : module.nodes) {
    if (std::string_view(op_name(node.tag)) == "Invalid" && node.tag != Op::Invalid)
      fail(node, "invalid operation");
    for (const auto child : node.children)
      if (!valid_id(child)) fail(node, "invalid child reference");
    if (node.type >= 0 && static_cast<std::size_t>(node.type) >= types.size()) fail(node, "invalid type reference");
    if (node.declared_type >= 0 && static_cast<std::size_t>(node.declared_type) >= types.size()) fail(node, "invalid declaration type reference");
    const auto count = child_count(node.tag);
    if (count >= 0 && node.children.size() != static_cast<std::size_t>(count))
      fail(node, std::string("invalid ") + op_name(node.tag) + " operand count");
    if (node.tag == Op::ExternalFunction && node.children.size() != 2 && node.children.size() != 3)
      fail(node, "invalid external function operand count");
    if (node.template_only && node.tag != Op::GenericFunction) fail(node, "invalid template boundary");
  }
  if (module.nodes[module.root].tag != Op::Sequence && module.nodes[module.root].tag != Op::Block)
    throw Error("Core: root must be a sequence");
  // Walk the graph iteratively: malformed external clients cannot exhaust the
  // C++ stack or introduce cycles. Template-only bodies are not executable yet.
  std::vector<unsigned char> state(module.nodes.size());
  std::vector<std::pair<Id, bool>> pending{{module.root, false}};
  while (!pending.empty()) {
    const auto [id, leaving] = pending.back(); pending.pop_back();
    const auto& node = module.nodes[id];
    if (leaving) { state[id] = 2; continue; }
    if (state[id] == 1) fail(node, "cyclic node graph");
    if (state[id] == 2) continue;
    state[id] = 1; pending.push_back({id, true});
    if (node.tag == Op::Invalid) fail(node, "invalid executable operation");
    if (expression(node.tag) && !valid_type(node.type))
      fail(node, std::string("Missing checked expression type for ") + op_name(node.tag) + " " + node.text);
    if(expression(node.tag))exit_audit.check(node.type,std::string(op_name(node.tag))+" #"+std::to_string(id));
    if (node.declared_type > 0)
      exit_audit.check(
          node.declared_type,
          std::string(op_name(node.tag)) + " declaration #" +
              std::to_string(id),
          node.tag == Op::TypeParameter || node.tag == Op::ConstParameter ||
                  node.tag == Op::EnumParameter || node.tag == Op::PackParameter
              ? TypeExitRole::Parameter
              : TypeExitRole::Value);
    const bool selecting_pattern =
        node.tag == Op::PatternInt || node.tag == Op::PatternString ||
        node.tag == Op::PatternBool || node.tag == Op::PatternUnit ||
        node.tag == Op::PatternConstructor || node.tag == Op::PatternTuple;
    if (selecting_pattern && valid_type(node.type) &&
        types[node.type].tag == TypeTag::Union) {
      const auto& members = types[node.type].children;
      const auto target = node.declared_type;
      if (!valid_type(target) ||
          std::find(members.begin(), members.end(), target) == members.end())
        fail(node, "missing checked union pattern target");
      const auto tag = types[target].tag;
      if ((node.tag == Op::PatternInt && tag != TypeTag::Int) ||
          (node.tag == Op::PatternString && tag != TypeTag::String) ||
          (node.tag == Op::PatternBool && tag != TypeTag::Bool) ||
          (node.tag == Op::PatternUnit && tag != TypeTag::Unit) ||
          (node.tag == Op::PatternConstructor && tag != TypeTag::Record &&
           tag != TypeTag::Variant))
        fail(node, "pattern kind disagrees with checked target");
      if (node.tag == Op::PatternTuple) {
        if (tag != TypeTag::Tuple ||
            std::any_of(members.begin(), members.end(), [&](TypeId member) {
              const auto other = types[member].tag;
              return member != target &&
                     (other == TypeTag::Tuple || other == TypeTag::TypeParam ||
                      other == TypeTag::Self || other == TypeTag::Deferred ||
                      other == TypeTag::InferVar || other == TypeTag::Unknown);
            }))
          fail(node, "ambiguous tuple pattern evidence");
      } else if (!pattern_type_testable(types, module.context.declarations,
                                        target)) {
        fail(node, "invalid union pattern evidence");
      }
      if ((tag == TypeTag::Record || tag == TypeTag::Variant) &&
          std::any_of(members.begin(), members.end(), [&](TypeId member) {
            return types[member].tag == TypeTag::Trait;
          }))
        fail(node, "pattern overlaps an opaque trait member");
    }
    if (node.tag == Op::PatternTypeBind) {
      if (!valid_type(node.type) || !valid_type(node.declared_type) ||
          !pattern_type_testable(types, module.context.declarations,
                                 node.declared_type))
        fail(node, "invalid runtime type pattern evidence");
      const auto& source = types[node.type];
      const auto target = node.declared_type;
      if (source.tag == TypeTag::Union) {
        if (std::find(source.children.begin(), source.children.end(), target) ==
            source.children.end())
          fail(node, "type pattern target is not a source member");
        if ((types[target].tag == TypeTag::Record ||
             types[target].tag == TypeTag::Variant) &&
            std::any_of(source.children.begin(), source.children.end(),
                        [&](TypeId member) {
                          return types[member].tag == TypeTag::Trait;
                        }))
          fail(node, "type pattern overlaps an opaque trait member");
      } else if (node.type != target) {
        fail(node, "type pattern target disagrees with source type");
      }
      const auto& annotation = module.nodes[node.children[0]];
      if (annotation.tag != Op::TypeRef || annotation.declared_type != target)
        fail(node, "type pattern annotation disagrees with checked target");
    }
    if (node.tag == Op::Call || node.tag == Op::Construct) {
      const auto call = module.calls.find(id);
      if (call == module.calls.end()) fail(node, "Missing checked call");
      if (!valid_type(call->second.callee) || !valid_type(call->second.result) ||
          call->second.result != node.type ||
          (node.tag == Op::Call && module.nodes[node.children[0]].type != call->second.callee))
        fail(node, "Checked call disagrees with Core types");
      if ((node.tag == Op::Construct) != (call->second.kind == CallKind::Constructor)) fail(node, "call kind mismatch");
      const auto& args = module.nodes[node.children[node.tag == Op::Construct ? 0 : 1]];
      if (args.tag != Op::Sequence || args.children.size() != call->second.arguments.size() || args.children.size() != call->second.argument_order.size())
        fail(node, "invalid call arguments");
      std::vector<bool> seen(args.children.size());
      for (std::size_t i = 0; i < args.children.size(); ++i) {
        const auto& arg = module.nodes[args.children[i]];
        if (arg.tag != Op::Argument || arg.children.size() != 1 || module.nodes[arg.children[0]].type != call->second.arguments[i])
          fail(node, "invalid call argument type");
        const auto position = call->second.argument_order[i];
        if (position < 0 || static_cast<std::size_t>(position) >= seen.size() || seen[position]) fail(node, "invalid call argument order");
        seen[position] = true;
      }
      if (call->second.kind == CallKind::Constructor && !valid_id(call->second.target)) fail(node, "invalid constructor target");
      if (call->second.kind == CallKind::Constructor) {
        const auto& target = module.nodes[call->second.target];
        if (target.tag != Op::Record && target.tag != Op::Constructor) fail(node, "invalid constructor declaration");
        const auto declaration = std::find_if(module.context.declarations.begin(), module.context.declarations.end(),
            [&](const auto& d) { return d.node == call->second.target; });
        if (declaration == module.context.declarations.end() ||
            (types[node.type].declaration != declaration->id && types[node.type].declaration != declaration->owner))
          fail(node, "constructor result identity mismatch");
      }
      if (call->second.kind == CallKind::NumericCast) {
        const auto result = types[node.type].tag;
        const auto& callee = module.nodes[node.children[0]];
        if (callee.tag != Op::Variable ||
            (result == TypeTag::Int ? callee.text != "cvtInt" :
             result == TypeTag::Float ? callee.text != "cvtFloat" :
             result == TypeTag::Double ? callee.text != "cvtDouble" : true))
          fail(node, "numeric conversion target mismatch");
      }
    }
    if ((node.tag == Op::Let || node.tag == Op::Function || node.tag == Op::Method) && !valid_type(node.declared_type))
      fail(node, "Missing checked declaration type");
    if (node.tag == Op::Member && std::none_of(module.members.begin(), module.members.end(), [&](const auto& m) { return m.site == id && m.name == node.text; }))
      fail(node, "Missing checked member");
    if (node.tag == Op::For && module.nodes[node.children[0]].tag == Op::Iterable && !module.iterations.count(id))
      fail(node, "Missing checked iteration");
    if (node.template_only || node.tag == Op::DeviceFunction || node.tag == Op::Trait || node.tag == Op::Alias) continue;
    for (auto child = node.children.rbegin(); child != node.children.rend(); ++child) pending.push_back({*child, false});
  }
  for (const auto& member : module.members) {
    exit_audit.check(member.owner,"member "+member.name+" owner");
    exit_audit.check(member.type,"member "+member.name);
    if (!valid_id(member.site) || !valid_type(member.owner) || !valid_type(member.type)) throw Error("Core: invalid member evidence");
    const auto& node = module.nodes[member.site];
    if (node.tag == Op::Member && (node.type != member.type || module.nodes[node.children[0]].type != member.owner)) fail(node, "inconsistent member evidence");
    if (member.declaration >= 0 && !valid_id(member.declaration)) fail(node, "invalid member declaration");
    if (member.field_index >= 0) {
      if (member.declaration < 0 || module.nodes[member.declaration].tag != Op::Field || module.nodes[member.declaration].text != member.name)
        fail(node, "invalid field declaration");
      const auto owner = std::find_if(module.context.declarations.begin(), module.context.declarations.end(),
          [&](const auto& d) { return d.id == types[member.owner].declaration; });
      if (owner == module.context.declarations.end() || !valid_id(owner->node) || module.nodes[owner->node].tag != Op::Record)
        fail(node, "invalid field owner");
      const auto& fields = module.nodes[module.nodes[owner->node].children.at(1)].children;
      if (static_cast<std::size_t>(member.field_index) >= fields.size() || fields[member.field_index] != member.declaration)
        fail(node, "invalid field offset");
    } else {
      const auto dispatch =
          types[member.owner].tag == TypeTag::Trait &&
                  member.name.compare(0, 7, "@trait:") != 0
              ? "@trait:" + types[member.owner].text + "::" + member.name
              : member.name;
      if (types[member.type].tag != TypeTag::Func || member.dispatch != dispatch)
        fail(node, "invalid method dispatch");
      if (member.declaration >= 0) {
        const auto& declaration = module.nodes[member.declaration];
        if (declaration.text !=
                (member.name.rfind("::") == std::string::npos
                     ? member.name
                     : member.name.substr(member.name.rfind("::") + 2)) ||
            declaration.children.empty() ||
            member.parameter_count !=
                static_cast<int>(
                    module.nodes[declaration.children[0]].children.size()) -
                    1)
          fail(node, "invalid method signature");
      }
    }
  }
  for (const auto& expected : module.expected_types) {
    exit_audit.check(expected.second,"expected type");
    if (!valid_id(expected.first) || !valid_type(expected.second)) throw Error("Core: invalid expected type");
    const auto& node = module.nodes[expected.first];
    if (node.type != expected.second && std::none_of(module.conversions.begin(), module.conversions.end(),
        [&](const auto& c) { return c.from == node.type && c.to == expected.second; })) fail(node, "Missing checked conversion");
  }
  for (const auto& conversion : module.conversions) {
    exit_audit.check(conversion.from,"conversion source");
    exit_audit.check(conversion.to,"conversion target");
    if (!valid_type(conversion.from) || !valid_type(conversion.to)) throw Error("Core: invalid conversion type");
    if ((conversion.kind != ConversionKind::Identity &&
         conversion.kind != ConversionKind::TraitView) ||
        (conversion.kind == ConversionKind::TraitView &&
         types[conversion.to].tag != TypeTag::Trait))
      throw Error("Core: invalid conversion kind");
  }
  for (const auto& loop : module.iterations) {
    if(loop.second.iterator >= 0)exit_audit.check(loop.second.iterator,"iterator");
    exit_audit.check(loop.second.element,"iteration element");
    if (!valid_id(loop.first) || module.nodes[loop.first].tag != Op::For || !valid_type(loop.second.element) ||
        (loop.second.iterator >= 0 && !valid_type(loop.second.iterator)) || module.nodes[loop.first].declared_type != loop.second.element)
      throw Error("Core: invalid iteration evidence");
  }
  for (const auto& function : module.functions) {
    if (!valid_id(function.node) || (function.body >= 0 && !valid_id(function.body))) throw Error("Core: invalid function reference");
    for (const auto param : function.params) if (!valid_id(param)) throw Error("Core: invalid parameter reference");
    const auto& node = module.nodes[function.node];
    if (node.intrinsic >= 0 &&
        (node.intrinsic != task_intrinsic(node.text) || function.body < 0 ||
         module.nodes[function.body].tag != Op::IntrinsicBody || module.nodes[function.body].intrinsic != node.intrinsic))
      fail(node, "invalid intrinsic definition");
  }
}

std::string print(const Module& module) {
  verify(module);
  std::ostringstream out;
  out << "mulang-core-v1 root=%" << module.root << '\n';
  for (std::size_t id = 0; id < module.nodes.size(); ++id) {
    const auto& node = module.nodes[id];
    if (node.tag == Op::Invalid) continue;
    out << '%' << id << " = " << op_name(node.tag);
    if (!node.text.empty()) out << ' ' << quote_json(node.text);
    if (node.type > 0) out << " : " << type_json(module.context.types, node.type);
    if (node.declared_type > 0) out << " declared=" << type_json(module.context.types, node.declared_type);
    if (node.binding >= 0) out << " binding=" << node.binding;
    if (node.declaration >= 0) out << " decl=" << node.declaration;
    if (node.template_only) out << " template-only";
    if (node.intrinsic >= 0) out << " intrinsic=" << node.intrinsic;
    out << " (";
    for (std::size_t i = 0; i < node.children.size(); ++i) { if (i) out << ','; out << '%' << node.children[i]; }
    out << ") @" << node.span.line << ':' << node.span.column;
    const auto call = module.calls.find(static_cast<Id>(id));
    if (call != module.calls.end()) {
      out << " call=" << (call->second.kind == CallKind::Constructor ? "constructor" : call->second.kind == CallKind::NumericCast ? "cast" : "function") << " order=[";
      for (std::size_t i = 0; i < call->second.argument_order.size(); ++i) { if (i) out << ','; out << call->second.argument_order[i]; }
      out << ']';
    }
    out << '\n';
  }
  return out.str();
}
}  // namespace mulang_frontend::core
