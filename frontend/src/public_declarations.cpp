#include "public_declarations.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace mulang_frontend {
namespace {
using Kind = mulang_vm::DeclarationKind;
Kind public_kind(Tag kind) {
  switch (kind) {
    case Tag::SRecordDef: return Kind::Record;
    case Tag::SVariantDef: return Kind::Data;
    case Tag::SEnumDef: return Kind::Enum;
    case Tag::STraitDef: return Kind::Trait;
    case Tag::Field: return Kind::Field;
    case Tag::Constructor: return Kind::Constructor;
    case Tag::Method: return Kind::Method;
    case Tag::MethodSig: return Kind::MethodSignature;
    case Tag::SDef: return Kind::Function;
    case Tag::SGenericDef: return Kind::GenericFunction;
    case Tag::SExternDef: return Kind::ExternFunction;
    case Tag::SDeviceDef: return Kind::DeviceFunction;
    case Tag::STypeAlias: return Kind::TypeAlias;
    case Tag::TypeParam: return Kind::TypeParameter;
    case Tag::IntParam: return Kind::ConstParameter;
    case Tag::EnumParam:
      return Kind::EnumParameter;
    case Tag::IntPackParam: return Kind::ConstPackParameter;
    case Tag::Param: return Kind::Parameter;
    case Tag::SImplementDef: return Kind::Implementation;
    case Tag::STraitImplementDef: return Kind::TraitImplementation;
    case Tag::ELambda: return Kind::Lambda;
    default: throw std::runtime_error("Unsupported public declaration kind");
  }
}
bool generic_parameter(Kind kind) {
  return kind == Kind::TypeParameter || kind == Kind::ConstParameter ||
         kind == Kind::ConstPackParameter || kind == Kind::EnumParameter;
}
Kind nominal_kind(TypeTag kind) {
  switch (kind) {
    case TypeTag::Record: return Kind::Record;
    case TypeTag::Variant: return Kind::Data;
    case TypeTag::EnumDomain:
      return Kind::Enum;
    case TypeTag::EnumValue:
      return Kind::Constructor;
    case TypeTag::Trait: return Kind::Trait;
    default: throw std::runtime_error("Invalid public nominal kind");
  }
}
Kind parameter_kind(TypeTag kind) {
  switch (kind) {
    case TypeTag::TypeParam: return Kind::TypeParameter;
    case TypeTag::ConstParam: return Kind::ConstParameter;
    case TypeTag::ConstPack: return Kind::ConstPackParameter;
    default: throw std::runtime_error("Invalid public parameter kind");
  }
}
}  // namespace

void publish_declarations(
    mulang_vm::TypeMetadata& m,
    const std::vector<CheckedDeclaration>& declarations,
    const std::map<BinderId, DeclId>& binder_declarations) {
  std::map<DeclId, std::size_t> ids;
  DeclId next = 0;
  const auto reserve = [&](DeclId id) {
    if (id == std::numeric_limits<int>::max())
      throw std::overflow_error("Public declaration ID space exhausted");
    next = std::max(next, id + 1);
  };
  for (std::size_t i = 0; i < m.declarations.size(); ++i) {
    if (!ids.emplace(m.declarations[i].id, i).second)
      throw std::runtime_error("Duplicate imported declaration identity");
    reserve(m.declarations[i].id);
  }
  for (const auto& d : declarations) reserve(d.id);
  for (const auto& t : m.types) if (t.declaration >= 0) reserve(t.declaration);
  const auto fresh = [&] {
    if (next == std::numeric_limits<int>::max())
      throw std::overflow_error("Public declaration ID space exhausted");
    return next++;
  };
  // Imported graphs retain distinct TypeIds even when their declaration and
  // binder identities resolve to the same declaration. Compare the complete
  // type structure before merging public member signatures.
  const auto same_type = [&](auto&& self, TypeId left, TypeId right,
                             std::set<std::pair<TypeId, TypeId>>& seen) -> bool {
    if (left == right) return true;
    if (left < 0 || right < 0 ||
        static_cast<std::size_t>(left) >= m.types.size() ||
        static_cast<std::size_t>(right) >= m.types.size()) return false;
    if (!seen.emplace(left, right).second) return true;
    const auto& a = m.types[left];
    const auto& b = m.types[right];
    if (a.tag != b.tag || a.text != b.text || a.binder != b.binder ||
        a.parameter_index != b.parameter_index || a.declaration != b.declaration ||
        a.children.size() != b.children.size()) return false;
    for (std::size_t i = 0; i < a.children.size(); ++i)
      if (!self(self, a.children[i], b.children[i], seen)) return false;
    return true;
  };
  const auto add = [&](mulang_vm::StaticDeclaration d) {
    const auto entry = ids.emplace(d.id, m.declarations.size());
    if (entry.second) m.declarations.push_back(std::move(d));
    else {
      const auto& previous = m.declarations[entry.first->second];
      std::set<std::pair<TypeId, TypeId>> seen;
      if (same_type(same_type, previous.type, d.type, seen)) d.type = previous.type;
      seen.clear();
      if (same_type(same_type, previous.target, d.target, seen)) d.target = previous.target;
      seen.clear();
      if (same_type(same_type, previous.trait, d.trait, seen)) d.trait = previous.trait;
      seen.clear();
      if (same_type(same_type, previous.bound, d.bound, seen)) d.bound = previous.bound;
      d.code_id = previous.code_id;
      if (!(previous == d))
        throw std::runtime_error("Conflicting imported declaration identity: " + d.name +
          " field types " + std::to_string(m.declarations[entry.first->second].type) +
          " / " + std::to_string(d.type));
    }
  };
  std::map<std::pair<DeclId, bool>, int> ordinals;
  for (const auto& d : declarations) {
    const auto kind = public_kind(d.kind);
    const bool generic = generic_parameter(kind);
    const int index = generic || kind == Kind::Parameter
        ? ordinals[{d.owner, generic}]++ : -1;
    add({d.id, d.owner, kind, d.name, d.key, index, d.type, d.mutable_field, d.target, d.trait, d.bound, 0xffffffffu, d.mutable_parameter});
  }
  for (const auto& t : m.types) {
    if (t.declaration < 0 || ids.count(t.declaration)) continue;
    DeclId owner = kNoDecl;
    if (t.tag == TypeTag::EnumValue && !t.children.empty())
      owner = m.types.at(t.children.front()).declaration;
    add({t.declaration, owner, nominal_kind(t.tag), t.text, {}, -1});
  }
  std::map<BinderId, DeclId> binders;
  for (const auto& b : m.binders) binders.emplace(b.binder, b.owner);
  for (const auto& b : binder_declarations) {
    const auto entry = binders.emplace(b);
    if (!entry.second && entry.first->second != b.second)
      throw std::runtime_error("Conflicting imported binder owner");
  }
  std::map<std::pair<DeclId, int>, Kind> parameters;
  for (const auto& d : m.declarations)
    if (generic_parameter(d.kind))
      parameters.emplace(std::make_pair(d.owner, d.parameter_index), d.kind);
  for (const auto& t : m.types) {
    if (t.binder < 0) continue;
    auto owner = binders.find(t.binder);
    if (owner == binders.end()) {
      const auto id = fresh();
      add({id, kNoDecl, Kind::SyntheticScope,
           "@binder:" + std::to_string(t.binder), {}, -1});
      owner = binders.emplace(t.binder, id).first;
    }
    const auto kind = parameter_kind(t.tag);
    const auto entry = parameters.emplace(
        std::make_pair(owner->second, t.parameter_index), kind);
    if (!entry.second && entry.first->second != kind &&
        !(entry.first->second == Kind::EnumParameter &&
          kind == Kind::ConstParameter))
      throw std::runtime_error("Conflicting public parameter kind");
    if (entry.second)
      add({fresh(), owner->second, kind, t.text, {}, t.parameter_index,
           static_cast<TypeId>(&t - m.types.data())});
  }
  m.binders.clear();
  for (const auto& b : binders) m.binders.push_back({b.first, b.second});
}

DeclId public_symbol_declaration(const mulang_vm::TypeMetadata& m,
                                 std::string_view name) {
  for (const auto& d : m.declarations) {
    if (d.name != name) continue;
    if (d.kind == Kind::Constructor) return d.id;
    if (d.owner != kNoDecl) continue;
    switch (d.kind) {
      case Kind::Function: case Kind::GenericFunction:
      case Kind::ExternFunction: case Kind::DeviceFunction:
      case Kind::Record: case Kind::Data: case Kind::Enum: return d.id;
      default: break;
    }
  }
  return kNoDecl;
}
}  // namespace mulang_frontend
