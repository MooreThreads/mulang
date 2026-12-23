#pragma once

#include "mulang_frontend/checker.hpp"

namespace mulang_frontend {
// Exact runtime tests are limited to scalars and non-generic nominal heads.
inline bool pattern_type_testable(
    const TypeArena& types, const std::vector<CheckedDeclaration>& declarations,
    TypeId id) {
  if (id <= 0 || static_cast<std::size_t>(id) >= types.size()) return false;
  const auto& value = types[id];
  switch (value.tag) {
    case TypeTag::Int:
    case TypeTag::Float:
    case TypeTag::Double:
    case TypeTag::Bool:
    case TypeTag::String:
    case TypeTag::Unit:
      return true;
    case TypeTag::Record:
    case TypeTag::Variant:
      break;
    default:
      return false;
  }
  if (!value.children.empty()) return false;
  for (const auto& declaration : declarations) {
    if (declaration.owner != value.declaration) continue;
    if (declaration.kind == Tag::TypeParam ||
        declaration.kind == Tag::IntParam ||
        declaration.kind == Tag::IntPackParam ||
        declaration.kind == Tag::EnumParam)
      return false;
  }
  return true;
}
}  // namespace mulang_frontend
