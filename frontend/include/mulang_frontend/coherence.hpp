#pragma once
#include "mulang_frontend/checker.hpp"
#include "mulang_vm/type_metadata.hpp"

namespace mulang_frontend {
// No specialization/blanket impls: generic heads cover the target's parameters.
// The same declaration-based rule is applied before code generation and after
// public graph relocation. Import order and public spellings are irrelevant.
void check_coherence(const TypeArena &types,
                     const std::vector<CheckedDeclaration> &declarations);
void check_coherence(const mulang_vm::TypeMetadata &metadata);
} // namespace mulang_frontend
