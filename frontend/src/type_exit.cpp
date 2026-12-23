#include "mulang_frontend/type_exit.hpp"

#include <algorithm>

#include "mulang_frontend/union_dispatch.hpp"

namespace mulang_frontend {
namespace {
bool parameter(Tag kind) {
  return kind == Tag::TypeParam || kind == Tag::IntParam ||
         kind == Tag::EnumParam || kind == Tag::IntPackParam;
}
TypeExitRole role(const CheckedDeclaration &d,
                  const std::vector<CheckedDeclaration> &declarations) {
  if (d.kind == Tag::SEnumDef)
    return TypeExitRole::EnumDomain;
  if (d.kind == Tag::Constructor)
    for (const auto &owner : declarations)
      if (owner.id == d.owner && owner.kind == Tag::SEnumDef)
        return TypeExitRole::EnumValue;
  if (parameter(d.kind))
    return TypeExitRole::Parameter;
  auto parent = d.owner;
  std::set<DeclId> seen;
  while (parent >= 0 && seen.insert(parent).second) {
    const auto found =
        std::find_if(declarations.begin(), declarations.end(),
                     [&](const auto &owner) { return owner.id == parent; });
    if (found == declarations.end())
      break;
    if (found->kind == Tag::STraitDef)
      return TypeExitRole::TraitSignature;
    parent = found->owner;
  }
  return TypeExitRole::Value;
}
} // namespace

TypeExitAudit::TypeExitAudit(
    const TypeArena &types, const std::vector<CheckedDeclaration> &declarations,
    const std::map<BinderId, DeclId> &binders, std::string stage)
    : types_(types), binders_(binders), stage_(std::move(stage)) {
  std::map<DeclId, int> arities;
  for (const auto &d : declarations)
    if (parameter(d.kind))
      ++arities[d.owner];
  for (const auto &d : declarations) {
    declarations_.emplace(d.id, &d);
    if (parameter(d.kind)) {
      if (d.type <= 0 || static_cast<std::size_t>(d.type) >= types.size())
        throw std::runtime_error("Internal type exit error [" + stage_ +
                                 "]: missing parameter contract " + d.name);
      const auto &type = types[d.type];
      const auto owner = binders.find(type.binder);
      const auto expected =
          d.kind == Tag::TypeParam ? TypeTag::TypeParam
          : (d.kind == Tag::IntParam || d.kind == Tag::EnumParam)
              ? TypeTag::ConstParam
              : TypeTag::ConstPack;
      if (type.tag != expected ||
          (type.parameter_index < 0 ||
           type.parameter_index >= arities[d.owner]) ||
          owner == binders.end() || owner->second != d.owner)
        throw std::runtime_error("Internal type exit error [" + stage_ +
                                 "]: parameter owner/binder/kind mismatch " +
                                 d.name);
      if (!parameters_
               .emplace(std::make_pair(d.owner, type.parameter_index), &d)
               .second)
        throw std::runtime_error("Internal type exit error [" + stage_ +
                                 "]: duplicate generic parameter slot " +
                                 d.name);
    }
  }
}

void TypeExitAudit::check(TypeId root, const std::string &origin,
                          TypeExitRole role) {
  struct Entry {
    TypeId id;
    TypeExitRole role;
    std::string path;
  };
  std::vector<Entry> work{{root, role, origin}};
  std::set<std::pair<TypeId, TypeExitRole>> seen;
  while (!work.empty()) {
    const auto entry = std::move(work.back());
    work.pop_back();
    const auto key = std::make_pair(entry.id, entry.role);
    if (verified_.count(key) || !seen.insert(key).second)
      continue;
    const auto fail = [&](const std::string &reason) {
      throw std::runtime_error("Internal type exit error [" + stage_ +
                               "]: " + entry.path + " (type #" +
                               std::to_string(entry.id) + "): " + reason);
    };
    if (entry.id <= 0 || static_cast<std::size_t>(entry.id) >= types_.size())
      fail("missing or invalid type");
    const auto &type = types_[entry.id];
    if (static_cast<unsigned>(type.tag) > static_cast<unsigned>(TypeTag::Self))
      fail("invalid type tag");
    const auto count = type.children.size();
    if ((type.tag == TypeTag::Array && count != 1) ||
        (type.tag == TypeTag::Func && count == 0) ||
        ((type.tag == TypeTag::Tensor || type.tag == TypeTag::TensorInput) &&
         count == 0))
      fail("invalid type shape");
    switch (type.tag) {
    case TypeTag::Unknown:
    case TypeTag::Error:
    case TypeTag::InferVar:
    case TypeTag::Deferred:
      fail(std::string("unresolved/failed ") + type_tag_name(type.tag));
    default:
      break;
    }
    if (type.tag == TypeTag::ConstExpr) {
      if (type.children.size() != 2 ||
          (type.text != "Add" && type.text != "Sub" && type.text != "Mul" &&
           type.text != "Div" && type.text != "Mod" && type.text != "+" &&
           type.text != "-" && type.text != "*" && type.text != "/" &&
           type.text != "%"))
        fail("invalid integer constant expression");
    }
    if (type.tag == TypeTag::EnumDomain && !type.children.empty())
      fail("enum domain cannot have type arguments");
    if (type.tag == TypeTag::EnumSet && type.children.empty())
      fail("empty enum subset");
    if (type.tag == TypeTag::Self) {
      if (entry.role != TypeExitRole::TraitSignature)
        fail("Self outside a declared trait signature");
    }
    const bool symbolic = type.tag == TypeTag::TypeParam ||
                          type.tag == TypeTag::ConstParam ||
                          type.tag == TypeTag::ConstPack;
    if (symbolic) {
      const auto binder = binders_.find(type.binder);
      if (binder == binders_.end() || !declarations_.count(binder->second))
        fail("unbound generic binder");
      const auto slot =
          parameters_.find({binder->second, type.parameter_index});
      const auto expected = type.tag == TypeTag::TypeParam ? Tag::TypeParam
                            : type.tag == TypeTag::ConstParam
                                ? (slot != parameters_.end() &&
                                           slot->second->kind == Tag::EnumParam
                                       ? Tag::EnumParam
                                       : Tag::IntParam)
                                : Tag::IntPackParam;
      if (slot == parameters_.end() || slot->second->kind != expected)
        fail("generic owner/index/kind mismatch");
      const auto declared = slot->second->type;
      if (declared <= 0 || static_cast<std::size_t>(declared) >= types_.size())
        fail("missing generic parameter contract");
      const auto &contract = types_[declared];
      if (contract.tag != type.tag || contract.binder != type.binder ||
          contract.parameter_index != type.parameter_index)
        fail("generic binder disagrees with declaration");
    }
    bool enum_parameter = false;
    if (type.tag == TypeTag::ConstParam) {
      const auto binder = binders_.find(type.binder);
      const auto slot =
          binder == binders_.end()
              ? parameters_.end()
              : parameters_.find({binder->second, type.parameter_index});
      enum_parameter =
          slot != parameters_.end() && slot->second->kind == Tag::EnumParam;
    }
    if (type.tag == TypeTag::EnumDomain &&
        entry.role != TypeExitRole::EnumDomain)
      fail("enum domain is not a value type");
    if ((type.tag == TypeTag::EnumValue || enum_parameter) &&
        entry.role != TypeExitRole::EnumValue &&
        entry.role != TypeExitRole::Parameter)
      fail("enum constant is compile-time only");
    if (entry.role == TypeExitRole::EnumValue &&
        type.tag != TypeTag::EnumValue && !enum_parameter)
      fail("expected enum constant");
    if (entry.role == TypeExitRole::EnumDomain &&
        type.tag != TypeTag::EnumDomain && type.tag != TypeTag::EnumSet)
      fail("expected enum domain");
    if (type.tag == TypeTag::DynDim || type.tag == TypeTag::ConstInt ||
        (type.tag == TypeTag::ConstParam && !enum_parameter) ||
        type.tag == TypeTag::ConstPack || type.tag == TypeTag::ConstExpr) {
      if (entry.role != TypeExitRole::Dimension &&
          entry.role != TypeExitRole::Parameter)
        fail("dimension/constant outside a declared dimension slot");
    }
    if (entry.role == TypeExitRole::Dimension && type.tag != TypeTag::DynDim &&
        type.tag != TypeTag::ConstInt && type.tag != TypeTag::ConstParam &&
        type.tag != TypeTag::ConstPack && type.tag != TypeTag::ConstExpr)
      fail("non-dimension type in dimension slot");
    for (std::size_t i = 0; i < type.children.size(); ++i) {
      auto child_role = entry.role == TypeExitRole::TraitSignature
                            ? entry.role
                            : TypeExitRole::Value;
      if (type.tag == TypeTag::ConstExpr)
        child_role = TypeExitRole::Dimension;
      if (type.tag == TypeTag::EnumSet)
        child_role = TypeExitRole::EnumValue;
      if (type.tag == TypeTag::EnumValue)
        child_role = TypeExitRole::EnumDomain;
      if ((type.tag == TypeTag::Tensor || type.tag == TypeTag::TensorInput) &&
          i == 0)
        child_role = TypeExitRole::EnumValue;
      if ((type.tag == TypeTag::Tensor || type.tag == TypeTag::TensorInput) &&
          i > 0)
        child_role = TypeExitRole::Dimension;
      if (mulang_vm::nominal_tag(type.tag)) {
        auto slot = parameters_.find({type.declaration, static_cast<int>(i)});
        if (slot == parameters_.end()) {
          // A trailing const pack expands into zero or more dimension slots.
          for (auto candidate = parameters_.lower_bound({type.declaration, 0});
               candidate != parameters_.end() &&
               candidate->first.first == type.declaration;
               ++candidate)
            if (candidate->second->kind == Tag::IntPackParam &&
                candidate->first.second <= static_cast<int>(i))
              slot = candidate;
        }
        if (slot != parameters_.end() && slot->second->kind != Tag::TypeParam)
          child_role = slot->second->kind == Tag::EnumParam
                           ? TypeExitRole::EnumValue
                           : TypeExitRole::Dimension;
      }
      work.push_back({type.children[i], child_role,
                      entry.path + "/" + type_tag_name(type.tag) + "[" +
                          std::to_string(i) + "]"});
    }
  }
  verified_.insert(seen.begin(), seen.end());
}

void audit_checked_exit(const CheckResult &checked) {
  if (!checked.ok())
    return;
  TypeExitAudit audit(checked.types, checked.declarations,
                      checked.binder_declarations, "checker success");
  for (const auto &d : checked.declarations) {
    if (d.type >= 0)
      audit.check(d.type, "declaration " + d.name,
                  role(d, checked.declarations));
    if (d.bound >= 0)
      audit.check(d.bound, "bound " + d.name,
                  d.kind == Tag::EnumParam ? TypeExitRole::EnumDomain
                                           : TypeExitRole::Value);
  }
  std::set<NodeId> reachable;
  std::vector<NodeId> pending{checked.tree.root};
  while (!pending.empty()) {
    const auto id = pending.back();
    pending.pop_back();
    if (id < 0 || static_cast<std::size_t>(id) >= checked.tree.arena.size() ||
        !reachable.insert(id).second)
      continue;
    const auto &node = checked.tree.arena[id];
    if (node.tag == Tag::STraitDef || node.tag == Tag::STypeAlias ||
        node.tag == Tag::SDeviceDef)
      continue;
    // Generic declarations retain their public signature, while template-body
    // facts from tentative checks are not executable roots until instantiated.
    for (std::size_t i = 0; i < node.children.size(); ++i)
      if (node.tag != Tag::SGenericDef || i != 3)
        pending.push_back(node.children[i]);
  }
  for (const auto &entry : checked.declaration_types) {
    if (!reachable.count(entry.first))
      continue;
    const auto declaration =
        std::find_if(checked.declarations.begin(), checked.declarations.end(),
                     [&](const auto &d) { return d.node == entry.first; });
    audit.check(entry.second,
                "checked declaration #" + std::to_string(entry.first),
                declaration == checked.declarations.end()
                    ? TypeExitRole::Value
                    : role(*declaration, checked.declarations));
  }
  for (const auto &global : checked.globals.items())
    audit.check(global.type, "global " + global.name);
  for (const auto &call : checked.calls) {
    const auto name = "call #" + std::to_string(call.first);
    audit.check(call.second.callee, name + " callee");
    audit.check(call.second.result, name + " result");
    for (auto arg : call.second.arguments)
      audit.check(arg, name + " argument");
  }
  const auto union_error =
      union_dispatch_error(checked.types, checked.declarations, checked.members,
                           checked.union_dispatches);
  if (!union_error.empty())
    throw std::runtime_error("checker union contract: " + union_error);
  for (const auto& dispatch : checked.union_dispatches) {
    audit.check(dispatch.owner, "union receiver");
    audit.check(dispatch.signature, "union signature");
    for (const auto& entry : dispatch.cases) {
      audit.check(entry.method.owner, "union case owner");
      audit.check(entry.method.type, "union case signature");
    }
  }
  for (const auto &member : checked.members) {
    audit.check(member.owner, "member " + member.name + " owner");
    audit.check(member.type, "member " + member.name);
  }
  for (const auto &loop : checked.iterations) {
    if (loop.second.iterator >= 0)
      audit.check(loop.second.iterator, "iterator");
    audit.check(loop.second.element, "iteration element");
  }
  for (const auto &expected : checked.expected_types)
    audit.check(expected.second, "expected type");
  for (const auto &conversion : checked.conversions) {
    audit.check(conversion.from, "conversion source");
    audit.check(conversion.to, "conversion target");
  }
}

void audit_public_type_exit(const mulang_vm::TypeMetadata &metadata,
                            const std::string &stage) {
  if (!metadata.present)
    return;
  TypeArena types;
  types.items().assign(metadata.types.begin(), metadata.types.end());
  std::vector<CheckedDeclaration> declarations;
  using Kind = mulang_vm::DeclarationKind;
  for (const auto &d : metadata.declarations) {
    CheckedDeclaration entry;
    entry.id = d.id;
    entry.owner = d.owner;
    entry.type = d.type;
    entry.bound = d.bound;
    entry.name = d.name;
    entry.kind = d.kind == Kind::TypeParameter        ? Tag::TypeParam
                 : d.kind == Kind::ConstParameter     ? Tag::IntParam
                 : d.kind == Kind::ConstPackParameter ? Tag::IntPackParam
                 : d.kind == Kind::EnumParameter      ? Tag::EnumParam
                 : d.kind == Kind::Enum               ? Tag::SEnumDef
                 : d.kind == Kind::Constructor        ? Tag::Constructor
                 : d.kind == Kind::Trait              ? Tag::STraitDef
                                                      : Tag::Name;
    declarations.push_back(std::move(entry));
  }
  std::map<BinderId, DeclId> binders;
  for (const auto &b : metadata.binders)
    binders.emplace(b.binder, b.owner);
  TypeExitAudit audit(types, declarations, binders, stage);
  for (const auto &d : declarations) {
    if (d.type >= 0)
      audit.check(d.type, "declaration " + d.name, role(d, declarations));
    if (d.bound >= 0)
      audit.check(d.bound, "bound " + d.name,
                  d.kind == Tag::EnumParam ? TypeExitRole::EnumDomain
                                           : TypeExitRole::Value);
  }
  for (const auto &symbol : metadata.symbols)
    audit.check(symbol.type,
                "public symbol #" + std::to_string(symbol.global_slot));
  for (const auto &code : metadata.codes) {
    const auto name = "code #" + std::to_string(code.code_id);
    audit.check(code.result.type, name + " result");
    for (const auto &value : code.params)
      audit.check(value.type, name + " parameter");
    for (const auto &value : code.captures)
      audit.check(value.type, name + " capture");
    // Incomplete CodeTypes explicitly permits absent optional register facts.
    // This is coverage work (P0-04a), not an unresolved source type. Present
    // facts, including nested Unknown, are audited even in incomplete code.
    for (const auto &value : code.definitions)
      if (code.complete || value.value.type != 0)
        audit.check(value.value.type,
                    name + " definition pc=" + std::to_string(value.pc));
    for (const auto &value : code.joins)
      if (code.complete || value.value.type != 0)
        audit.check(value.value.type, name + " join");
  }
}
} // namespace mulang_frontend
