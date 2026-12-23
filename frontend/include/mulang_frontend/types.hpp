// Type arena for the C++ frontend.  The canonical IDs and tags mirror
// new_parser/typechecker.ms so the frozen checker snapshots can be compared
// directly.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "mulang_vm/static_type.hpp"

namespace mulang_frontend {

using mulang_vm::Type;
using mulang_vm::TypeId;
using mulang_vm::TypeTag;
using mulang_vm::BinderId;
using mulang_vm::DeclId;
constexpr BinderId kNoBinder = mulang_vm::kNoBinder;
constexpr DeclId kNoDecl = mulang_vm::kNoDecl;
constexpr TypeId kNoType = mulang_vm::kNoType;

const char* type_tag_name(TypeTag tag) noexcept;
bool type_tag_from_name(std::string_view name, TypeTag& out) noexcept;

// A serialized local index plus an external declaration reference. The key
// names the module/owner/kind/name; it is not a permanent integer identity.
struct DeclarationReference {
  DeclId local = kNoDecl;
  std::string key;
};

// A relocation belongs to one source graph and one destination arena. Never
// interpret a source graph's local identities as destination identities.
struct TypeRelocation {
  std::vector<TypeId> types;
  std::map<DeclId, DeclId> declarations;
  std::map<BinderId, BinderId> binders;
};

class TypeArena {
 public:
  TypeArena();

  // Structural interning; Union inputs are normalized (flattened, deduped and
  // ordered by canonical ID) and a single member collapses to that member.
  TypeId intern(TypeTag tag, std::vector<TypeId> children);
  TypeId add(TypeTag tag, std::string text, std::vector<TypeId> children);
  BinderId fresh_binder() const;
  TypeId parameter(TypeTag tag, std::string name, BinderId binder, int ordinal);
  DeclId fresh_decl() const;
  // Fields/functions also occupy the declaration namespace, even though they
  // do not appear as nominal nodes in the type graph.
  void reserve_decl(DeclId declaration);
  void set_declaration_key(DeclId declaration, std::string key);
  void set_binder_key(BinderId binder, std::string key);
  const std::map<DeclId, std::string>& declaration_keys() const noexcept {
    return declaration_keys_;
  }
  TypeId nominal(TypeTag tag, std::string name, std::vector<TypeId> children,
                 DeclId declaration = kNoDecl);
  // Import an independent graph. Non-empty declaration/binder keys reuse the
  // destination identity; unkeyed identities remain graph-local. Every child
  // reference, including forward edges, is relocated through the returned map.
  // Keep the returned map to relocate symbols/member signatures from that graph.
  // The destination is unchanged if validation fails.
  TypeRelocation import_graph(
      const TypeArena& source,
      const std::vector<DeclarationReference>& declarations = {});

  Type& operator[](TypeId id) { return items()[static_cast<std::size_t>(id)]; }
  const Type& operator[](TypeId id) const {
    return items()[static_cast<std::size_t>(id)];
  }
  std::deque<Type>& items() noexcept { return items_; }
  const std::deque<Type>& items() const noexcept { return items_; }
  std::size_t size() const noexcept { return items_.size(); }

 private:
  void union_members(TypeId typ, std::vector<TypeId>& out);

  std::deque<Type> items_;
  DeclId declaration_floor_ = 0;
  std::map<DeclId, std::string> declaration_keys_;
  std::map<BinderId, std::string> binder_keys_;
  // Memory-only provenance for anonymous declarations. Copies of a checker
  // base retain this scope; loading a file creates a fresh scope. Never encode
  // this token or use source-local integer values as external identities.
  struct IdentityScope {};
  std::shared_ptr<const IdentityScope> identity_scope_ =
      std::make_shared<const IdentityScope>();
  std::map<DeclId, std::shared_ptr<const IdentityScope>> declaration_origins_;
  std::map<BinderId, std::shared_ptr<const IdentityScope>> binder_origins_;
  using LocalDeclarations = std::map<DeclId, DeclId>;
  std::map<std::shared_ptr<const IdentityScope>, LocalDeclarations,
           std::owner_less<std::shared_ptr<const IdentityScope>>> imported_declarations_;
  std::map<std::shared_ptr<const IdentityScope>, std::map<BinderId, BinderId>,
           std::owner_less<std::shared_ptr<const IdentityScope>>> imported_binders_;
};

// JSON used by mulang-check-v1.  ConstInt serializes as
// ["ConstInt",N]; nominal types keep their name as the first child.
std::string type_json(const TypeArena& arena, TypeId type);
std::string quote_json(std::string_view value);

}  // namespace mulang_frontend
