#pragma once

#include "mulang_frontend/core.hpp"
#include "mulang_vm/type_metadata.hpp"

namespace mulang_frontend::core {
// Definition-site symbolic Core. No source files or checker checkpoint
// required. Type recipes and dependent operations are elaborated after
// substitution.
std::vector<Template> capture_templates(const CheckResult &checked);
// Source locations and import paths are diagnostic evidence, not definition identity.
bool same_template_definition(Template left, Template right);
std::string write_templates(const std::vector<Template> &templates);
std::vector<Template> read_templates(std::string_view bytes);
void relocate_templates(std::vector<Template> &templates,
                        const std::map<DeclId, DeclId> &declarations);
// Adapter to the current dependent checker; this does not parse source text.
ParseResult elaborate_template(const Template &value,
                               const mulang_vm::TypeMetadata &metadata);
} // namespace mulang_frontend::core
