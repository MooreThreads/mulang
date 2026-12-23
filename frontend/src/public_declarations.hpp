#pragma once

#include "mulang_frontend/checker.hpp"
#include "mulang_vm/type_metadata.hpp"

namespace mulang_frontend {

// Preserve declarations already attached to imported code, add this checker's
// source declarations, and describe compiler-only nominal/binder scopes. No AST
// IDs or template bodies enter the public tables.
void publish_declarations(
    mulang_vm::TypeMetadata& metadata,
    const std::vector<CheckedDeclaration>& declarations,
    const std::map<BinderId, DeclId>& binder_declarations);

DeclId public_symbol_declaration(const mulang_vm::TypeMetadata& metadata,
                                 std::string_view name);

}  // namespace mulang_frontend
