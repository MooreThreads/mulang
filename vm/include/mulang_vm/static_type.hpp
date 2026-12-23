#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mulang_vm {

using TypeId = int;
constexpr TypeId kNoType = -1;
// Binder IDs belong to the checked type graph, independently of AST/TypeId
// numbering. Imports preserve the graph prefix; independent graphs require an
// explicit remap before they can be combined.
using BinderId = int;
constexpr BinderId kNoBinder = -1;
using DeclId = int;
constexpr DeclId kNoDecl = -1;

// Canonical type IDs: Unknown=0, Int=1, Float=2, Double=3, Bool=4, String=5,
// Unit=6.  Composite types live in the same arena.
enum class TypeTag : std::uint8_t {
  Unknown = 0,
  Int,
  Float,
  Double,
  Bool,
  String,
  Unit,
  Array,
  Tuple,
  Func,
  Record,
  Variant,
  Trait,
  Iterator,
  Union,
  // Compile-time constant domains and members, not runtime nominal subtypes.
  EnumDomain,
  EnumValue,
  Tensor,
  DynDim,
  ConstInt,
  ConstParam,
  ConstPack,
  Pack,
  TypeParam,
  TensorInput,
  Deferred,
  InferVar,
  // Internal recovery marker. A checked result containing Error is never a
  // successful artifact and must not be accepted by VM/AOT metadata checks.
  Error,
  // Compile-time subset / symbolic checked integer expression.
  EnumSet,
  ConstExpr,
  // Signature-only Self, owned by its trait declaration.
  Self,
};

struct Type {
  TypeTag tag = TypeTag::Unknown;
  std::string text;
  std::vector<TypeId> children;
  BinderId binder = kNoBinder;
  int parameter_index = -1;
  // A compilation-session handle (file-local index when serialized).
  // Never compare integers from independent graphs without resolving them.
  DeclId declaration = kNoDecl;
};

inline bool same_parameter_identity(const Type& a, const Type& b) {
  return a.binder == b.binder && a.parameter_index == b.parameter_index;
}

inline bool nominal_tag(TypeTag tag) {
  return tag == TypeTag::Record || tag == TypeTag::Variant ||
         tag == TypeTag::Trait || tag == TypeTag::EnumDomain ||
         tag == TypeTag::EnumValue || tag == TypeTag::Self;
}

inline bool same_declaration_identity(const Type& a, const Type& b) {
  if (!nominal_tag(a.tag) || !nominal_tag(b.tag)) return true;
  // Legacy checkpoints/schema-1 graphs have no declaration field. Treat the
  // absent side as an unrelocated wildcard; two present identities must agree.
  if (a.declaration == kNoDecl || b.declaration == kNoDecl) return true;
  return a.declaration == b.declaration;
}

}  // namespace mulang_vm
