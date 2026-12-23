#pragma once

#include <set>
#include <stdexcept>

#include "mulang_frontend/checker.hpp"
#include "mulang_vm/type_metadata.hpp"

namespace mulang_frontend {

enum class TypeExitRole {
  Value,
  Parameter,
  TraitSignature,
  Dimension,
  EnumDomain,
  EnumValue
};

// Audits semantic roots, not every allocation in a TypeArena. Bound generic
// parameters and dynamic dimensions are intentional symbols, not inference
// variables. This checks completion/identity, not source typing rules.
class TypeExitAudit {
public:
  TypeExitAudit(const TypeArena &types,
                const std::vector<CheckedDeclaration> &declarations,
                const std::map<BinderId, DeclId> &binders, std::string stage);
  void check(TypeId root, const std::string &origin,
             TypeExitRole role = TypeExitRole::Value);

private:
  const TypeArena &types_;
  std::map<DeclId, const CheckedDeclaration *> declarations_;
  std::map<std::pair<DeclId, int>, const CheckedDeclaration *> parameters_;
  const std::map<BinderId, DeclId> &binders_;
  std::string stage_;
  std::set<std::pair<TypeId, TypeExitRole>> verified_;
};

// Already-failed results retain their original user diagnostic.
void audit_checked_exit(const CheckResult &checked);
void audit_public_type_exit(const mulang_vm::TypeMetadata &metadata,
                            const std::string &stage);

} // namespace mulang_frontend
