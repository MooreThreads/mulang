#include "mulang_frontend/types.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <limits>
#include <stdexcept>

namespace mulang_frontend {
namespace {

struct TagEntry {
  TypeTag tag;
  const char* name;
};

constexpr TagEntry kTags[] = {
    {TypeTag::Unknown, "Unknown"},
    {TypeTag::Int, "Int"},
    {TypeTag::Float, "Float"},
    {TypeTag::Double, "Double"},
    {TypeTag::Bool, "Bool"},
    {TypeTag::String, "String"},
    {TypeTag::Unit, "Unit"},
    {TypeTag::Array, "Array"},
    {TypeTag::Tuple, "Tuple"},
    {TypeTag::Func, "Func"},
    {TypeTag::Record, "Record"},
    {TypeTag::Variant, "Variant"},
    {TypeTag::Trait, "Trait"},
    {TypeTag::Self, "Self"},
    {TypeTag::Iterator, "Iterator"},
    {TypeTag::Union, "Union"},
    {TypeTag::EnumDomain, "EnumDomain"},
    {TypeTag::EnumValue, "EnumValue"},
    {TypeTag::Tensor, "Tensor"},
    {TypeTag::DynDim, "DynDim"},
    {TypeTag::EnumSet, "EnumSet"},
    {TypeTag::ConstExpr, "ConstExpr"},
    {TypeTag::ConstInt, "ConstInt"},
    {TypeTag::ConstParam, "ConstParam"},
    {TypeTag::ConstPack, "ConstPack"},
    {TypeTag::Pack, "Pack"},
    {TypeTag::TypeParam, "TypeParam"},
    {TypeTag::TensorInput, "TensorInput"},
    {TypeTag::Deferred, "Deferred"},
    {TypeTag::InferVar, "InferVar"},
    {TypeTag::Error, "Error"},
};

bool equivalent_shape(const TypeArena& arena, TypeId left, TypeId right);

// Compare the tails of two function arrows without materializing intermediate
// Func nodes: A -> B -> C and A -> (B -> C) denote the same source type.
bool equivalent_rest(const TypeArena& arena, const Type& a, const Type& b,
                     std::size_t offset) {
  const std::size_t na = a.children.size() - offset;
  const std::size_t nb = b.children.size() - offset;
  if (na == 1 || nb == 1) {
    return na == 1 && nb == 1 &&
           equivalent_shape(arena, a.children[offset], b.children[offset]);
  }
  return equivalent_shape(arena, a.children[offset], b.children[offset]) &&
         equivalent_rest(arena, a, b, offset + 1);
}

bool equivalent_shape(const TypeArena& arena, TypeId left, TypeId right) {
  if (left == right) { return true; }
  const Type& a = arena[left];
  const Type& b = arena[right];
  if (a.tag == TypeTag::Deferred || b.tag == TypeTag::Deferred) { return false; }
  if (a.tag != b.tag || !mulang_vm::same_parameter_identity(a, b) ||
      !mulang_vm::same_declaration_identity(a, b) ||
      (a.binder == kNoBinder && a.text != b.text)) { return false; }
  if (a.tag == TypeTag::Func && a.children.size() > 1 &&
      b.children.size() > 1) {
    return equivalent_rest(arena, a, b, 0);
  }
  if (a.children.size() != b.children.size()) { return false; }
  for (std::size_t i = 0; i < a.children.size(); ++i) {
    if (!equivalent_shape(arena, a.children[i], b.children[i])) { return false; }
  }
  return true;
}

}  // namespace

const char* type_tag_name(TypeTag tag) noexcept {
  for (const TagEntry& entry : kTags) {
    if (entry.tag == tag) { return entry.name; }
  }
  return "Unknown";
}

bool type_tag_from_name(std::string_view name, TypeTag& out) noexcept {
  for (const TagEntry& entry : kTags) {
    if (name == entry.name) {
      out = entry.tag;
      return true;
    }
  }
  return false;
}

TypeArena::TypeArena() {
  items_.push_back(Type{TypeTag::Unknown, "", {}});
  items_.push_back(Type{TypeTag::Int, "Int", {}});
  items_.push_back(Type{TypeTag::Float, "Float", {}});
  items_.push_back(Type{TypeTag::Double, "Double", {}});
  items_.push_back(Type{TypeTag::Bool, "Bool", {}});
  items_.push_back(Type{TypeTag::String, "String", {}});
  items_.push_back(Type{TypeTag::Unit, "Unit", {}});
}

void TypeArena::union_members(TypeId typ, std::vector<TypeId>& out) {
  const Type& node = items_[static_cast<std::size_t>(typ)];
  if (node.tag == TypeTag::Union) {
    for (const TypeId child : node.children) { union_members(child, out); }
    return;
  }
  for (const TypeId existing : out) {
    if (equivalent_shape(*this, existing, typ)) { return; }
  }
  out.push_back(typ);
}

TypeId TypeArena::intern(TypeTag tag, std::vector<TypeId> children) {
  std::vector<TypeId> members = std::move(children);
  if (tag == TypeTag::Union) {
    std::vector<TypeId> flattened;
    for (const TypeId child : members) { union_members(child, flattened); }
    std::sort(flattened.begin(), flattened.end());
    flattened.erase(std::unique(flattened.begin(), flattened.end()),
                    flattened.end());
    if (flattened.size() == 1) { return flattened.front(); }
    members = std::move(flattened);
  }
  for (std::size_t i = 1; i < items_.size(); ++i) {
    const Type& existing = items_[i];
    if (existing.tag != tag || existing.children.size() != members.size()) {
      continue;
    }
    bool equal = true;
    for (std::size_t j = 0; j < members.size(); ++j) {
      if (existing.children[j] != members[j]) {
        equal = false;
        break;
      }
    }
    if (equal) { return static_cast<TypeId>(i); }
  }
  Type node;
  node.tag = tag;
  node.children = std::move(members);
  const TypeId id = static_cast<TypeId>(items_.size());
  items_.push_back(std::move(node));
  return id;
}

TypeId TypeArena::add(TypeTag tag, std::string text,
                      std::vector<TypeId> children) {
  Type node;
  node.tag = tag;
  node.text = std::move(text);
  node.children = std::move(children);
  const TypeId id = static_cast<TypeId>(items_.size());
  items_.push_back(std::move(node));
  return id;
}

DeclId TypeArena::fresh_decl() const {
  DeclId next = declaration_floor_;
  for (const auto& type : items_) {
    if (type.declaration == std::numeric_limits<int>::max())
      throw std::overflow_error("Declaration ID space exhausted");
    if (type.declaration >= 0) next = std::max(next, type.declaration + 1);
  }
  return next;
}

void TypeArena::reserve_decl(DeclId declaration) {
  if (declaration < 0) throw std::invalid_argument("Invalid declaration ID");
  if (declaration == std::numeric_limits<int>::max())
    throw std::overflow_error("Declaration ID space exhausted");
  declaration_floor_ = std::max(declaration_floor_, declaration + 1);
  if (!declaration_origins_.count(declaration))
    declaration_origins_.emplace(declaration, std::make_shared<const IdentityScope>());
}

void TypeArena::set_declaration_key(DeclId declaration, std::string key) {
  if (declaration < 0) throw std::invalid_argument("Invalid declaration ID");
  if (key.empty()) {
    declaration_keys_.erase(declaration);
    return;
  }
  for (const auto& entry : declaration_keys_)
    if (entry.second == key && entry.first != declaration)
      throw std::invalid_argument("Duplicate declaration key");
  declaration_keys_[declaration] = std::move(key);
  reserve_decl(declaration);
}

void TypeArena::set_binder_key(BinderId binder, std::string key) {
  if (binder < 0) throw std::invalid_argument("Invalid binder ID");
  if (key.empty()) binder_keys_.erase(binder);
  else binder_keys_[binder] = std::move(key);
}

TypeId TypeArena::nominal(TypeTag tag, std::string name,
                          std::vector<TypeId> children, DeclId declaration) {
  if (!mulang_vm::nominal_tag(tag)) {
    for (std::size_t i = 0; i < items_.size(); ++i) {
      const auto& t = items_[i];
      if (t.tag == tag && t.text == name && t.children == children)
        return static_cast<TypeId>(i);
    }
    return add(tag, std::move(name), std::move(children));
  }
  if (declaration == kNoDecl) {
    for (const auto& type : items_) {
      if (type.tag == tag && type.text == name && type.declaration >= 0) {
        declaration = type.declaration;
        break;
      }
    }
  }
  if (declaration == kNoDecl) declaration = fresh_decl();
  reserve_decl(declaration);
  for (std::size_t i = 0; i < items_.size(); ++i) {
    const Type& type = items_[i];
    if (type.tag == tag && type.text == name &&
        type.children == children &&
        (type.declaration == declaration || type.declaration == kNoDecl)) {
      if (items_[i].declaration == kNoDecl)
        items_[i].declaration = declaration;
      return static_cast<TypeId>(i);
    }
  }
  const TypeId id = add(tag, std::move(name), std::move(children));
  items_[id].declaration = declaration;
  return id;
}

TypeRelocation TypeArena::import_graph(
    const TypeArena& source,
    const std::vector<DeclarationReference>& declarations) {
  if (source.size() < 7) throw std::invalid_argument("Missing primitive types");
  // Validate before mutating. Deferred/inference nodes are part of generic
  // library templates; they remain graph-local and are relocated like any
  // other unkeyed node.
  for (std::size_t i = 0; i < source.size(); ++i) {
    const auto& t = source[static_cast<TypeId>(i)];
    if (i < 7 && (static_cast<int>(t.tag) != static_cast<int>(i) ||
                  !t.children.empty()))
      throw std::invalid_argument("Invalid primitive type identity");
    if (static_cast<unsigned>(t.tag) > static_cast<unsigned>(TypeTag::Self))
      throw std::invalid_argument("Invalid type tag");
    if (t.binder < -1 || t.parameter_index < -1 || t.declaration < -1 ||
        (t.binder < 0) != (t.parameter_index < 0) ||
        (t.binder >= 0 && t.tag != TypeTag::TypeParam &&
         t.tag != TypeTag::ConstParam && t.tag != TypeTag::ConstPack) ||
        (t.declaration >= 0 && !mulang_vm::nominal_tag(t.tag)))
      throw std::invalid_argument("Invalid type identity");
    if ((t.tag == TypeTag::TypeParam || t.tag == TypeTag::ConstParam ||
         t.tag == TypeTag::ConstPack) && (t.binder < 0 || !t.children.empty()))
      throw std::invalid_argument("Cannot relocate unidentified generic parameter");
    for (const auto child : t.children)
      if (child < 0 || static_cast<std::size_t>(child) >= source.size())
        throw std::invalid_argument("Invalid type reference");
  }
  TypeArena imported = *this;
  TypeRelocation map;
  map.types.resize(source.size());
  for (int i = 0; i < 7; ++i) map.types[i] = i;
  DeclId next_decl = imported.fresh_decl();
  BinderId next_binder = imported.fresh_binder();
  std::map<std::pair<TypeTag, std::string>, DeclId> legacy_declarations;
  std::map<std::pair<BinderId, int>, TypeTag> parameter_kinds;
  std::map<DeclId, std::pair<TypeTag, std::string>> declaration_shapes;
  std::map<std::string, DeclId> source_keys;
  for (const auto& entry : source.declaration_keys_) {
    if (!source_keys.emplace(entry.second, entry.first).second)
      throw std::invalid_argument("Duplicate source declaration key");
  }
  std::map<std::string, DeclId> destination_keys;
  for (const auto& entry : imported.declaration_keys_) {
    if (!destination_keys.emplace(entry.second, entry.first).second)
      throw std::invalid_argument("Duplicate destination declaration key");
  }
  std::map<DeclId, std::string> references = source.declaration_keys_;
  for (const auto& reference : declarations) {
    if (reference.local < 0)
      throw std::invalid_argument("Invalid file-local declaration reference");
    const auto entry = references.emplace(reference.local, reference.key);
    if (!entry.second && entry.first->second != reference.key)
      throw std::invalid_argument("Conflicting external declaration reference");
  }
  const auto resolve = [&](DeclId local) -> DeclId {
    const auto mapped = map.declarations.find(local);
    if (mapped != map.declarations.end()) return mapped->second;
    DeclId target = kNoDecl;
    const auto origin = source.declaration_origins_.find(local);
    const auto token = origin == source.declaration_origins_.end()
        ? source.identity_scope_ : origin->second;
    const DeclId origin_index = origin == source.declaration_origins_.end() ? local : 0;
    auto& anonymous = imported.imported_declarations_[token];
    const auto reference = references.find(local);
    if (reference != references.end() && !reference->second.empty()) {
      const auto found = destination_keys.find(reference->second);
      if (found != destination_keys.end()) target = found->second;
    } else {
      // Anonymous declarations can only be shared through in-memory graph
      // provenance. Equality of file-local integers never implies identity.
      if (origin != source.declaration_origins_.end()) {
        for (const auto& existing : imported.declaration_origins_)
          if (existing.second == token) { target = existing.first; break; }
      } else if (source.identity_scope_ == imported.identity_scope_) target = local;
      const auto previous = anonymous.find(origin_index);
      if (target < 0 && previous != anonymous.end()) target = previous->second;
    }
    if (target < 0) {
      if (next_decl == std::numeric_limits<int>::max())
        throw std::overflow_error("Declaration ID space exhausted");
      target = next_decl++;
    }
    imported.reserve_decl(target);
    if (reference != references.end() && !reference->second.empty()) {
      imported.set_declaration_key(target, reference->second);
      destination_keys.emplace(reference->second, target);
    }
    if (origin != source.declaration_origins_.end())
      imported.declaration_origins_[target] = token;
    anonymous.emplace(origin_index, target);
    map.declarations.emplace(local, target);
    return target;
  };
  for (const auto& reference : declarations) resolve(reference.local);
  // Reserve the whole graph first so forward and recursive references have a
  // complete mapping before any edges are rewritten.
  for (std::size_t i = 7; i < source.size(); ++i) {
    Type t = source[static_cast<TypeId>(i)];
    if (mulang_vm::nominal_tag(t.tag)) {
      if (t.declaration >= 0) {
        const auto kind = t.tag == TypeTag::Self ? TypeTag::Trait : t.tag;
        const auto shape = declaration_shapes.emplace(
            t.declaration, std::make_pair(kind, t.text));
        if (!shape.second && shape.first->second != std::make_pair(kind, t.text))
          throw std::invalid_argument("Conflicting nominal declaration identity");
        t.declaration = resolve(t.declaration);
      } else {
        // Legacy graph identities are scoped to this import, never unified
        // with an unrelated destination declaration of the same spelling.
        const auto entry = legacy_declarations.emplace(
            std::make_pair(t.tag, t.text), next_decl);
        if (entry.second) ++next_decl;
        t.declaration = entry.first->second;
      }
    }
    if (t.binder >= 0) {
      const auto kind = parameter_kinds.emplace(
          std::make_pair(t.binder, t.parameter_index), t.tag);
      if (!kind.second && kind.first->second != t.tag)
        throw std::invalid_argument("Conflicting generic parameter kind");
      const auto key = source.binder_keys_.find(t.binder);
      BinderId destination = next_binder;
      if (key != source.binder_keys_.end()) {
        for (const auto& entry : imported.binder_keys_)
          if (entry.second == key->second) destination = entry.first;
      }
      const auto origin = source.binder_origins_.find(t.binder);
      const auto token = origin == source.binder_origins_.end()
          ? source.identity_scope_ : origin->second;
      const BinderId origin_index = origin == source.binder_origins_.end() ? t.binder : 0;
      if (key == source.binder_keys_.end()) {
        const auto& cached = imported.imported_binders_[token];
        const auto previous = cached.find(origin_index);
        if (previous != cached.end()) destination = previous->second;
        else if (origin != source.binder_origins_.end()) {
          for (const auto& existing : imported.binder_origins_)
            if (existing.second == token) { destination = existing.first; break; }
        } else if (source.identity_scope_ == imported.identity_scope_)
          destination = t.binder;
      }
      if (destination == next_binder) {
        if (next_binder == std::numeric_limits<int>::max())
          throw std::overflow_error("Binder ID space exhausted");
        ++next_binder;
      }
      const auto entry = map.binders.emplace(t.binder, destination);
      imported.imported_binders_[token].emplace(origin_index, entry.first->second);
      if (origin != source.binder_origins_.end())
        imported.binder_origins_[entry.first->second] = token;
      if (key != source.binder_keys_.end() &&
          imported.binder_keys_.find(destination) == imported.binder_keys_.end())
        imported.binder_keys_[destination] = key->second;
      t.binder = entry.first->second;
    }
    map.types[i] = static_cast<TypeId>(imported.size());
    imported.items_.push_back(std::move(t));
  }
  for (std::size_t i = 7; i < source.size(); ++i)
    for (auto& child : imported[map.types[i]].children) child = map.types[child];
  items_.swap(imported.items_);
  declaration_floor_ = imported.declaration_floor_;
  declaration_origins_.swap(imported.declaration_origins_);
  binder_origins_.swap(imported.binder_origins_);
  imported_declarations_.swap(imported.imported_declarations_);
  imported_binders_.swap(imported.imported_binders_);
  declaration_keys_.swap(imported.declaration_keys_);
  binder_keys_.swap(imported.binder_keys_);
  return map;
}

BinderId TypeArena::fresh_binder() const {
  BinderId next = 0;
  for (const auto& type : items_) {
    if (type.binder == std::numeric_limits<int>::max())
      throw std::overflow_error("Binder ID space exhausted");
    next = std::max(next, type.binder + 1);
  }
  return next;
}

TypeId TypeArena::parameter(TypeTag tag, std::string name, BinderId binder,
                             int ordinal) {
  if (binder < 0 || ordinal < 0 ||
      (tag != TypeTag::TypeParam && tag != TypeTag::ConstParam &&
       tag != TypeTag::ConstPack))
    throw std::invalid_argument("Invalid generic parameter identity");
  for (std::size_t i = 0; i < items_.size(); ++i) {
    const Type& t = items_[i];
    if (t.binder == binder && t.parameter_index == ordinal) {
      if (t.tag != tag)
        throw std::invalid_argument("Conflicting generic parameter kind");
      return static_cast<TypeId>(i);
    }
  }
  if (!binder_origins_.count(binder))
    binder_origins_.emplace(binder, std::make_shared<const IdentityScope>());
  const auto id = add(tag, std::move(name), {});
  items_[id].binder = binder;
  items_[id].parameter_index = ordinal;
  return id;
}

std::string type_json(const TypeArena& arena, TypeId type) {
  const Type& node = arena[type];
  if (node.tag == TypeTag::ConstInt) {
    return "[\"ConstInt\"," + node.text + "]";
  }
  const bool nominal =
      node.tag == TypeTag::Record || node.tag == TypeTag::Variant ||
      node.tag == TypeTag::Trait || node.tag == TypeTag::EnumDomain ||
      node.tag == TypeTag::EnumValue;
  std::string out = "[";
  out += quote_json(type_tag_name(node.tag));
  out += ",[";
  if (nominal) {
    out += quote_json(node.text);
    for (const TypeId child : node.children) {
      out += ",";
      out += type_json(arena, child);
    }
  } else {
    for (std::size_t i = 0; i < node.children.size(); ++i) {
      if (i > 0) { out += ","; }
      out += type_json(arena, node.children[i]);
    }
  }
  out += "]]";
  return out;
}

}  // namespace mulang_frontend
