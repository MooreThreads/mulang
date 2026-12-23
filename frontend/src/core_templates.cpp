#include "mulang_frontend/core_templates.hpp"
#include "fingerprint.hpp"
#include "snapshot.hpp"

#include <algorithm>
#include <functional>
#include <set>

namespace mulang_frontend::core {
namespace {
Op template_op(Tag tag) {
  switch (tag) {
  case Tag::Error:
    return Op::Invalid;
  case Tag::List:
    return Op::Sequence;
  case Tag::None:
    return Op::Absent;
  case Tag::Some:
    return Op::Present;
  case Tag::Name:
    return Op::Symbol;
  case Tag::Mutable:
    return Op::Mutable;
  case Tag::Immutable:
    return Op::Immutable;
  case Tag::TypeParam:
    return Op::TypeParameter;
  case Tag::EnumParam:
    return Op::EnumParameter;
  case Tag::IntParam:
    return Op::ConstParameter;
  case Tag::IntPackParam:
    return Op::PackParameter;
  case Tag::ConstExpr:
    return Op::ConstantExpression;
  case Tag::ConstInt:
    return Op::ConstLiteral;
  case Tag::ConstArg:
    return Op::ConstantArgument;
  case Tag::ConstPack:
    return Op::ConstantPack;
  case Tag::ConstName:
    return Op::ConstSymbol;
  case Tag::TypeArg:
    return Op::TypeArgument;
  case Tag::TIntType:
    return Op::RecipeTIntType;
  case Tag::TFloatType:
    return Op::RecipeTFloatType;
  case Tag::TDoubleType:
    return Op::RecipeTDoubleType;
  case Tag::TBoolType:
    return Op::RecipeTBoolType;
  case Tag::TStringType:
    return Op::RecipeTStringType;
  case Tag::TUnitType:
    return Op::RecipeTUnitType;
  case Tag::TArrayType:
    return Op::RecipeTArrayType;
  case Tag::TQualifiedAppliedType:
    return Op::RecipeTQualifiedAppliedType;
  case Tag::TTupleType:
    return Op::RecipeTTupleType;
  case Tag::TAppliedType:
    return Op::RecipeTAppliedType;
  case Tag::TQualifiedType:
    return Op::RecipeTQualifiedType;
  case Tag::TNamedType:
    return Op::RecipeTNamedType;
  case Tag::TFuncType:
    return Op::RecipeTFuncType;
  case Tag::TUnionType:
    return Op::RecipeTUnionType;
  case Tag::TZeroFuncType:
    return Op::RecipeTZeroFuncType;
  case Tag::Field:
    return Op::Field;
  case Tag::Param:
    return Op::Parameter;
  case Tag::Constructor:
    return Op::Constructor;
  case Tag::MethodSig:
    return Op::MethodSignature;
  case Tag::Method:
    return Op::Method;
  case Tag::PatternField:
    return Op::PatternField;
  case Tag::MatchCase:
    return Op::MatchArm;
  case Tag::MatchExprCase:
    return Op::MatchValueArm;
  case Tag::LambdaParam:
    return Op::LambdaParameter;
  case Tag::ImportModule:
    return Op::RecipeImportModule;
  case Tag::ImportNames:
    return Op::RecipeImportNames;
  case Tag::ImportName:
    return Op::RecipeImportName;
  case Tag::TupleItem:
    return Op::TupleBindingItem;
  case Tag::EInt:
    return Op::Int;
  case Tag::EFloat:
    return Op::Float;
  case Tag::EDouble:
    return Op::Double;
  case Tag::EString:
    return Op::String;
  case Tag::EBool:
    return Op::Bool;
  case Tag::EUnit:
    return Op::Unit;
  case Tag::EVar:
    return Op::Variable;
  case Tag::EArrayLiteral:
    return Op::Array;
  case Tag::ETupleLiteral:
    return Op::Tuple;
  case Tag::ENewArray:
    return Op::NewArray;
  case Tag::EPackArgument:
    return Op::ValuePack;
  case Tag::ELambda:
    return Op::Lambda;
  case Tag::EZeroLambda:
    return Op::ZeroLambda;
  case Tag::EUnaryOp:
    return Op::Unary;
  case Tag::ECall:
    return Op::Call;
  case Tag::NamedArg:
    return Op::NamedArgument;
  case Tag::PositionalArg:
    return Op::ValueArgument;
  case Tag::ESubscript:
    return Op::TemplateIndex;
  case Tag::EFieldAccess:
    return Op::Member;
  case Tag::EBinOp:
    return Op::Binary;
  case Tag::EConditional:
    return Op::Select;
  case Tag::EMatch:
    return Op::MatchValue;
  case Tag::STypeAlias:
    return Op::Alias;
  case Tag::SVariantDef:
    return Op::Data;
  case Tag::SEnumDef:
    return Op::Enum;
  case Tag::SPrint:
    return Op::Print;
  case Tag::SReturn:
    return Op::Return;
  case Tag::SBreak:
    return Op::Break;
  case Tag::SContinue:
    return Op::Continue;
  case Tag::SVar:
    return Op::Let;
  case Tag::SGenericDef:
    return Op::GenericFunction;
  case Tag::SExternDef:
    return Op::ExternalFunction;
  case Tag::SAssign:
    return Op::Assign;
  case Tag::SCompoundAssign:
    return Op::Update;
  case Tag::SFieldAssign:
    return Op::StoreField;
  case Tag::SSubscriptAssign:
    return Op::StoreIndex;
  case Tag::SExpr:
    return Op::Evaluate;
  case Tag::SModuleDecl:
    return Op::RecipeSModuleDecl;
  case Tag::SImport:
    return Op::RecipeSImport;
  case Tag::SExport:
    return Op::RecipeSExport;
  case Tag::SRecordDef:
    return Op::Record;
  case Tag::STraitDef:
    return Op::Trait;
  case Tag::STraitImplementDef:
    return Op::TraitImplementation;
  case Tag::SImplementDef:
    return Op::Implementation;
  case Tag::SDef:
    return Op::Function;
  case Tag::SDeviceDef:
    return Op::DeviceFunction;
  case Tag::SIf:
    return Op::If;
  case Tag::SWhile:
    return Op::While;
  case Tag::SFor:
    return Op::For;
  case Tag::SMatch:
    return Op::Match;
  case Tag::STupleBinding:
    return Op::LetTuple;
  case Tag::PWildcard:
    return Op::PatternWildcard;
  case Tag::PBind:
    return Op::PatternBind;
  case Tag::PTypeBind:
    return Op::PatternTypeBind;
  case Tag::PInt:
    return Op::PatternInt;
  case Tag::PString:
    return Op::PatternString;
  case Tag::PBool:
    return Op::PatternBool;
  case Tag::PUnit:
    return Op::PatternUnit;
  case Tag::PTuple:
    return Op::PatternTuple;
  case Tag::PConstructor:
    return Op::PatternConstructor;
  case Tag::ForIterableExpr:
    return Op::Iterable;
  case Tag::ForRange:
    return Op::Range;
  case Tag::ExternBody:
    return Op::ExternalBody;
  case Tag::Program:
    return Op::Block;
  case Tag::TResolvedType:
    return Op::RecipeTResolvedType;
  case Tag::ETensorIntrinsic:
    return Op::TensorIntrinsic;
  case Tag::Constraint:
    return Op::RecipeConstraint;
  case Tag::State:
    return Op::RecipeState;
  case Tag::SStubVar:
    return Op::RecipeSStubVar;
  case Tag::SCall:
    return Op::RecipeSCall;
  }
  throw Error("Unsupported symbolic Core operation");
}
Tag checker_op(Op op) {
  switch (op) {
  case Op::Invalid:
    return Tag::Error;
  case Op::Sequence:
    return Tag::List;
  case Op::Absent:
    return Tag::None;
  case Op::Present:
    return Tag::Some;
  case Op::Symbol:
    return Tag::Name;
  case Op::Mutable:
    return Tag::Mutable;
  case Op::Immutable:
    return Tag::Immutable;
  case Op::TypeParameter:
    return Tag::TypeParam;
  case Op::EnumParameter:
    return Tag::EnumParam;
  case Op::ConstParameter:
    return Tag::IntParam;
  case Op::PackParameter:
    return Tag::IntPackParam;
  case Op::ConstantExpression:
    return Tag::ConstExpr;
  case Op::ConstLiteral:
    return Tag::ConstInt;
  case Op::ConstantArgument:
    return Tag::ConstArg;
  case Op::ConstantPack:
    return Tag::ConstPack;
  case Op::ConstSymbol:
    return Tag::ConstName;
  case Op::TypeArgument:
    return Tag::TypeArg;
  case Op::RecipeTIntType:
    return Tag::TIntType;
  case Op::RecipeTFloatType:
    return Tag::TFloatType;
  case Op::RecipeTDoubleType:
    return Tag::TDoubleType;
  case Op::RecipeTBoolType:
    return Tag::TBoolType;
  case Op::RecipeTStringType:
    return Tag::TStringType;
  case Op::RecipeTUnitType:
    return Tag::TUnitType;
  case Op::RecipeTArrayType:
    return Tag::TArrayType;
  case Op::RecipeTQualifiedAppliedType:
    return Tag::TQualifiedAppliedType;
  case Op::RecipeTTupleType:
    return Tag::TTupleType;
  case Op::RecipeTAppliedType:
    return Tag::TAppliedType;
  case Op::RecipeTQualifiedType:
    return Tag::TQualifiedType;
  case Op::RecipeTNamedType:
    return Tag::TNamedType;
  case Op::RecipeTFuncType:
    return Tag::TFuncType;
  case Op::RecipeTUnionType:
    return Tag::TUnionType;
  case Op::RecipeTZeroFuncType:
    return Tag::TZeroFuncType;
  case Op::Field:
    return Tag::Field;
  case Op::Parameter:
    return Tag::Param;
  case Op::Constructor:
    return Tag::Constructor;
  case Op::MethodSignature:
    return Tag::MethodSig;
  case Op::Method:
    return Tag::Method;
  case Op::PatternField:
    return Tag::PatternField;
  case Op::MatchArm:
    return Tag::MatchCase;
  case Op::MatchValueArm:
    return Tag::MatchExprCase;
  case Op::LambdaParameter:
    return Tag::LambdaParam;
  case Op::RecipeImportModule:
    return Tag::ImportModule;
  case Op::RecipeImportNames:
    return Tag::ImportNames;
  case Op::RecipeImportName:
    return Tag::ImportName;
  case Op::TupleBindingItem:
    return Tag::TupleItem;
  case Op::Int:
    return Tag::EInt;
  case Op::Float:
    return Tag::EFloat;
  case Op::Double:
    return Tag::EDouble;
  case Op::String:
    return Tag::EString;
  case Op::Bool:
    return Tag::EBool;
  case Op::Unit:
    return Tag::EUnit;
  case Op::Variable:
    return Tag::EVar;
  case Op::Array:
    return Tag::EArrayLiteral;
  case Op::Tuple:
    return Tag::ETupleLiteral;
  case Op::NewArray:
    return Tag::ENewArray;
  case Op::ValuePack:
    return Tag::EPackArgument;
  case Op::Lambda:
    return Tag::ELambda;
  case Op::ZeroLambda:
    return Tag::EZeroLambda;
  case Op::Unary:
    return Tag::EUnaryOp;
  case Op::Call:
    return Tag::ECall;
  case Op::NamedArgument:
    return Tag::NamedArg;
  case Op::ValueArgument:
    return Tag::PositionalArg;
  case Op::TemplateIndex:
    return Tag::ESubscript;
  case Op::Member:
    return Tag::EFieldAccess;
  case Op::Binary:
    return Tag::EBinOp;
  case Op::Select:
    return Tag::EConditional;
  case Op::MatchValue:
    return Tag::EMatch;
  case Op::Alias:
    return Tag::STypeAlias;
  case Op::Data:
    return Tag::SVariantDef;
  case Op::Enum:
    return Tag::SEnumDef;
  case Op::Print:
    return Tag::SPrint;
  case Op::Return:
    return Tag::SReturn;
  case Op::Break:
    return Tag::SBreak;
  case Op::Continue:
    return Tag::SContinue;
  case Op::Let:
    return Tag::SVar;
  case Op::GenericFunction:
    return Tag::SGenericDef;
  case Op::ExternalFunction:
    return Tag::SExternDef;
  case Op::Assign:
    return Tag::SAssign;
  case Op::Update:
    return Tag::SCompoundAssign;
  case Op::StoreField:
    return Tag::SFieldAssign;
  case Op::StoreIndex:
    return Tag::SSubscriptAssign;
  case Op::Evaluate:
    return Tag::SExpr;
  case Op::RecipeSModuleDecl:
    return Tag::SModuleDecl;
  case Op::RecipeSImport:
    return Tag::SImport;
  case Op::RecipeSExport:
    return Tag::SExport;
  case Op::Record:
    return Tag::SRecordDef;
  case Op::Trait:
    return Tag::STraitDef;
  case Op::TraitImplementation:
    return Tag::STraitImplementDef;
  case Op::Implementation:
    return Tag::SImplementDef;
  case Op::Function:
    return Tag::SDef;
  case Op::DeviceFunction:
    return Tag::SDeviceDef;
  case Op::If:
    return Tag::SIf;
  case Op::While:
    return Tag::SWhile;
  case Op::For:
    return Tag::SFor;
  case Op::Match:
    return Tag::SMatch;
  case Op::LetTuple:
    return Tag::STupleBinding;
  case Op::PatternWildcard:
    return Tag::PWildcard;
  case Op::PatternBind:
    return Tag::PBind;
  case Op::PatternTypeBind:
    return Tag::PTypeBind;
  case Op::PatternInt:
    return Tag::PInt;
  case Op::PatternString:
    return Tag::PString;
  case Op::PatternBool:
    return Tag::PBool;
  case Op::PatternUnit:
    return Tag::PUnit;
  case Op::PatternTuple:
    return Tag::PTuple;
  case Op::PatternConstructor:
    return Tag::PConstructor;
  case Op::Iterable:
    return Tag::ForIterableExpr;
  case Op::Range:
    return Tag::ForRange;
  case Op::ExternalBody:
    return Tag::ExternBody;
  case Op::Block:
    return Tag::Program;
  case Op::RecipeTResolvedType:
    return Tag::TResolvedType;
  case Op::TensorIntrinsic:
    return Tag::ETensorIntrinsic;
  case Op::RecipeConstraint:
    return Tag::Constraint;
  case Op::RecipeState:
    return Tag::State;
  case Op::RecipeSStubVar:
    return Tag::SStubVar;
  case Op::RecipeSCall:
    return Tag::SCall;
  default:
    throw Error("Invalid symbolic Core operation; rebuild the library");
  }
}
void validate(const Template &value) {
  if (value.owner < 0 || value.root < 0 ||
      static_cast<std::size_t>(value.root) >= value.nodes.size() ||
      value.nodes[value.root].tag != Op::GenericFunction)
    throw Error("Invalid Core template owner/root");
  for (std::size_t i = 0; i < value.nodes.size(); ++i) {
    const auto &n = value.nodes[i];
    (void)checker_op(n.tag);
    if(n.tag == Op::Invalid)
      throw Error("Failed type/syntax in symbolic Core template; rebuild the library");
    for (const auto child : n.children)
      if (child < 0 || static_cast<std::size_t>(child) >= i)
        throw Error("Invalid Core template edge/cycle");
  }
  if (value.nodes[value.root].children.size() != 4)
    throw Error("Invalid Core template signature");
}
} // namespace

std::vector<Template> capture_templates(const CheckResult &checked) {
  std::map<std::string, DeclId> externals;
  for (const auto &d : checked.declarations) {
    if (d.kind == Tag::SDef || d.kind == Tag::SGenericDef ||
        d.kind == Tag::SExternDef || d.kind == Tag::SRecordDef ||
        d.kind == Tag::SVariantDef || d.kind == Tag::SEnumDef ||
        d.kind == Tag::Constructor || d.kind == Tag::STraitDef ||
        d.kind == Tag::STypeAlias ||
        (d.kind == Tag::SVar && d.owner < 0 &&
         checked.globals.find(d.name) >= 0))
      externals.emplace(d.name, d.id);
  }
  std::vector<Template> result;
  for (const auto &d : checked.declarations) {
    if (d.kind != Tag::SGenericDef || d.node < 0)
      continue;
    const auto &definition = checked.tree.arena[d.node];
    if (definition.children.size() != 4)
      continue;
    const auto body = checked.tree.arena[definition.children[3]].tag;
    if (body == Tag::None || body == Tag::ExternBody)
      continue;
    Template value;
    value.owner = d.id;
    using Locals = std::set<std::string>;
    std::function<Id(NodeId, Locals &, int)> copy;
    const auto bind_params = [&](NodeId list, Locals &locals) {
      for (const auto p : checked.tree.arena[list].children)
        locals.insert(checked.tree.arena[p].text);
    };
    std::function<void(NodeId, Locals &)> bind_pattern = [&](NodeId id,
                                                             Locals &locals) {
      const auto &n = checked.tree.arena[id];
      if (n.tag == Tag::PBind || n.tag == Tag::PTypeBind || n.tag == Tag::Name)
        locals.insert(n.text);
      for (const auto child : n.children)
        bind_pattern(child, locals);
    };
    copy = [&](NodeId id, Locals &locals, int depth) -> Id {
      if (depth > 512 || value.nodes.size() > 1000000)
        throw Error("Core template exceeds structural budget");
      const auto &n = checked.tree.arena[id];
      Locals scope = locals;
      if (n.tag == Tag::SGenericDef) {
        bind_params(n.children[0], scope);
        bind_params(n.children[1], scope);
      }
      if (n.tag == Tag::SDef || n.tag == Tag::Method) {
        scope.insert(n.text);
        bind_params(n.children[0], scope);
      }
      if (n.tag == Tag::ELambda)
        scope.insert(checked.tree.arena[n.children[0]].text);
      if (n.tag == Tag::MatchCase || n.tag == Tag::MatchExprCase)
        bind_pattern(n.children[0], scope);
      if (n.tag == Tag::List) {
        for (const auto child : n.children) {
          const auto &def = checked.tree.arena[child];
          if (def.tag == Tag::SDef || def.tag == Tag::SGenericDef ||
              def.tag == Tag::SRecordDef || def.tag == Tag::STypeAlias)
            scope.insert(def.text);
        }
      }
      Node out;
      out.tag = template_op(n.tag);
      out.text = n.text;
      out.span = n.span;
      if ((n.tag == Tag::EVar || n.tag == Tag::TNamedType ||
           n.tag == Tag::TAppliedType || n.tag == Tag::PConstructor) &&
          !scope.count(n.text)) {
        const auto found = externals.find(n.text);
        if (found != externals.end()) {
          out.declaration = found->second;
          out.text.clear();
        }
      }
      if (n.tag == Tag::EFieldAccess && n.text.compare(0, 7, "@trait:") == 0) {
        const auto separator = n.text.rfind("::");
        const auto found = externals.find(n.text.substr(7, separator - 7));
        if (found == externals.end())
          throw Error("Unresolved bound trait in Core template");
        out.declaration = found->second;
        out.text = n.text.substr(separator + 2);
      }
      if (id == d.node) {
        out.declaration = d.id;
        out.text.clear();
      }
      if (n.tag == Tag::EVar && !scope.count(n.text) && out.declaration < 0 &&
          checked.globals.find(n.text) >= 0) {
        out.external_symbol = n.text;
        out.text.clear();
      }
      for (std::size_t i = 0; i < n.children.size(); ++i) {
        if (n.tag == Tag::SFor && i == 1) {
          auto loop = scope;
          loop.insert(checked.tree.arena[n.children[0]].text);
          out.children.push_back(copy(n.children[i], loop, depth + 1));
        } else
          out.children.push_back(copy(n.children[i], scope, depth + 1));
      }
      const auto index = static_cast<Id>(value.nodes.size());
      value.nodes.push_back(std::move(out));
      if (n.tag == Tag::SVar)
        locals.insert(n.text);
      if (n.tag == Tag::STupleBinding) {
        for (const auto child : checked.tree.arena[n.children[1]].children)
          locals.insert(checked.tree.arena[child].text);
      }
      return index;
    };
    Locals locals;
    value.root = copy(d.node, locals, 0);
    validate(value);
    result.push_back(std::move(value));
  }
  return result;
}

bool same_template_definition(Template left, Template right) {
  for (auto& node : left.nodes) node.span = {};
  for (auto& node : right.nodes) node.span = {};
  return write_templates({left}) == write_templates({right});
}

std::string write_templates(const std::vector<Template> &values) {
  if (values.empty())
    return {};
  auto sorted = values;
  std::sort(sorted.begin(), sorted.end(),
            [](const auto &a, const auto &b) { return a.owner < b.owner; });
  snapshot::Writer out;
  out.count(sorted.size());
  DeclId previous = -1;
  for (const auto &value : sorted) {
    validate(value);
    if (value.owner == previous)
      throw Error("Duplicate Core template owner");
    previous = value.owner;
    out.integer(value.owner);
    out.integer(value.root);
    out.count(value.nodes.size());
    for (const auto &n : value.nodes) {
      out.text(op_name(n.tag));
      out.text(n.text);
      out.text(n.external_symbol);
      out.integer(n.declaration);
      out.integers(n.children);
      out.integer(n.span.offset);
      out.integer(n.span.end_offset);
      out.integer(n.span.line);
      out.integer(n.span.column);
      out.integer(n.span.end_line);
      out.integer(n.span.end_column);
      snapshot::write_origin(out, n.span);
    }
  }
  snapshot::Writer envelope;
  envelope.text("mulang-core-templates-v5");
  envelope.text(fingerprint(out.bytes));
  envelope.text(out.bytes);
  return envelope.bytes;
}
std::vector<Template> read_templates(std::string_view bytes) {
  if (bytes.empty())
    return {};
  try {
    snapshot::Reader envelope(bytes);
    if (envelope.text() != "mulang-core-templates-v5")
      throw Error("Unsupported Core template version; rebuild the library");
    const auto digest = envelope.text(), payload = envelope.text();
    envelope.end();
    if (digest != fingerprint(payload))
      throw Error("Core template checksum mismatch; rebuild the library");
    snapshot::Reader in(payload);
    const auto count = in.count();
    std::vector<Template> result;
    std::set<DeclId> owners;
    for (int i = 0; i < count; ++i) {
      Template value;
      value.owner = in.integer();
      value.root = in.integer();
      const auto nodes = in.count();
      if (!owners.insert(value.owner).second)
        throw Error("Duplicate Core template owner");
      for (int j = 0; j < nodes; ++j) {
        Node n;
        const auto op = in.text();
        bool found = false;
#define MULANG_CORE_OP(name)                                                   \
  if (op == #name) {                                                           \
    n.tag = Op::name;                                                          \
    found = true;                                                              \
  }
#include "mulang_frontend/core_ops.def"
#undef MULANG_CORE_OP
        if (!found)
          throw Error(
              "Unsupported Core template operation; rebuild the library");
        n.text = in.text();
        n.external_symbol = in.text();
        n.declaration = in.integer();
        n.children = in.integers();
        n.span.offset = in.integer();
        n.span.end_offset = in.integer();
        n.span.line = in.integer();
        n.span.column = in.integer();
        n.span.end_line = in.integer();
        n.span.end_column = in.integer();
        snapshot::read_origin(in, n.span);
        value.nodes.push_back(std::move(n));
      }
      validate(value);
      result.push_back(std::move(value));
    }
    in.end();
    return result;
  } catch (const Error &) {
    throw;
  } catch (const std::exception &e) {
    throw Error(
        std::string("Invalid Core template section; rebuild the library: ") +
        e.what());
  }
}
void relocate_templates(std::vector<Template> &values,
                        const std::map<DeclId, DeclId> &declarations) {
  for (auto &value : values) {
    const auto map = [&](DeclId id) {
      const auto found = declarations.find(id);
      if (found == declarations.end())
        throw Error("Missing Core template declaration relocation");
      return found->second;
    };
    value.owner = map(value.owner);
    for (auto &n : value.nodes)
      if (n.declaration >= 0)
        n.declaration = map(n.declaration);
  }
}
ParseResult elaborate_template(const Template &value,
                               const mulang_vm::TypeMetadata &metadata) {
  validate(value);
  std::map<DeclId, std::string> names;
  for (const auto &d : metadata.declarations)
    names.emplace(d.id, d.name);
  ParseResult tree;
  std::vector<NodeId> mapped;
  for (const auto &n : value.nodes) {
    auto text = n.text;
    if (!n.external_symbol.empty())
      text = n.external_symbol;
    if (n.declaration >= 0) {
      const auto found = names.find(n.declaration);
      if (found == names.end())
        throw Error("Unresolved Core template declaration");
      text = n.tag == Op::Member ? "@trait:" + found->second + "::" + n.text
                                 : found->second;
    }
    std::vector<NodeId> children;
    for (const auto child : n.children)
      children.push_back(mapped.at(child));
    mapped.push_back(tree.arena.add(checker_op(n.tag), std::move(text),
                                    std::move(children), n.span));
  }
  tree.root = mapped.at(value.root);
  return tree;
}
} // namespace mulang_frontend::core
