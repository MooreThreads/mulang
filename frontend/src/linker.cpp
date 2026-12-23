#include "mulang_frontend/linker.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/interfaces.hpp"

namespace mulang_frontend {
namespace {

bool file_exists(const std::string& path) {
  std::error_code error;
  return std::filesystem::exists(path, error);
}

std::string read_text(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) { return std::string(); }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

std::vector<std::string> split(const std::string& value, char separator) {
  std::vector<std::string> parts;
  std::size_t start = 0;
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (value[i] == separator) {
      parts.push_back(value.substr(start, i - start));
      start = i + 1;
    }
  }
  parts.push_back(value.substr(start));
  return parts;
}

std::string join(const std::vector<std::string>& parts, char separator) {
  std::string result;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) { result.push_back(separator); }
    result += parts[i];
  }
  return result;
}

std::string concat_path(const std::string& root, const std::string& path) {
  if (root.empty()) { return path; }
  if (!root.empty() && root.back() == '/') { return root + path; }
  return root + "/" + path;
}

std::string basename_of(const std::string& path) {
  std::size_t end = path.size();
  while (end > 1 && path[end - 1] == '/') { end -= 1; }
  std::size_t start = end;
  while (start > 0 && path[start - 1] != '/') { start -= 1; }
  if (end == 1 && path == "/") { return "/"; }
  if (end == 0) { return "."; }
  return path.substr(start, end - start);
}

std::string dirname_of(const std::string& path) {
  std::size_t end = path.size();
  while (end > 1 && path[end - 1] == '/') { end -= 1; }
  while (end > 0 && path[end - 1] != '/') { end -= 1; }
  if (end == 0) { return "."; }
  while (end > 1 && path[end - 1] == '/') { end -= 1; }
  return path.substr(0, end);
}

std::string stem_of(const std::string& path) {
  const std::string name = basename_of(path);
  if (name.size() >= 3 && name.compare(name.size() - 3, 3, ".ms") == 0) {
    return name.substr(0, name.size() - 3);
  }
  return name;
}

bool has_name(const std::vector<std::string>& names, const std::string& name) {
  for (const std::string& candidate : names) {
    if (candidate == name) { return true; }
  }
  return false;
}

void add_name(std::vector<std::string>& names, const std::string& name) {
  if (!has_name(names, name)) { names.push_back(name); }
}

void merge_names(std::vector<std::string>& names,
                 const std::vector<std::string>& other) {
  for (const std::string& name : other) { add_name(names, name); }
}

std::string module_prefix(const std::string& module_name) {
  if (module_name.empty()) { return "__mod___"; }
  const std::vector<std::string> parts = split(module_name, '.');
  std::string body;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) { body += "__"; }
    body += parts[i];
  }
  return "__mod_" + body + "__";
}

struct StringTable {
  std::vector<std::string> keys;
  std::vector<std::string> values;

  int count() const { return static_cast<int>(keys.size()); }

  std::string get(const std::string& key) const {
    for (std::size_t i = 0; i < keys.size(); ++i) {
      if (keys[i] == key) { return values[i]; }
    }
    return "";
  }

  void put(const std::string& key, const std::string& value) {
    for (std::size_t i = 0; i < keys.size(); ++i) {
      if (keys[i] == key) {
        values[i] = value;
        return;
      }
    }
    keys.push_back(key);
    values.push_back(value);
  }

  void first(const std::string& key, const std::string& value) {
    if (get(key).empty()) { put(key, value); }
  }

  StringTable copy() const { return *this; }
};

struct Module {
  std::string name;
  std::string path;
  std::string root;
  std::string declared;
  NodeId program = 0;
  NodeId body = 0;
  NodeId imports = 0;
  NodeId exports = 0;
  int state = -1;
  StringTable exprs;
  StringTable types;
  StringTable ctors;
  StringTable expr_exports;
  StringTable type_exports;
  StringTable ctor_exports;
  std::vector<std::string> subscriptables;
  std::vector<std::string> exported_subscriptables;
};

struct ModuleScope {
  bool top_level = false;
  std::vector<std::string> values;
  std::vector<std::string> types;
  StringTable expr_names;
  StringTable type_names;
  StringTable ctor_names;
  StringTable aliases;
  std::vector<std::string> subscriptables;
};

ModuleScope scoped(const ModuleScope& env, bool top,
                   std::vector<std::string> values,
                   std::vector<std::string> types) {
  ModuleScope result = env;
  result.top_level = top;
  result.values = std::move(values);
  result.types = std::move(types);
  return result;
}

struct RewriteOrigin {
  Arena& arena;
  std::size_t begin;
  SourceSpan span;
  SourceSpan& active;
  SourceSpan previous;
  RewriteOrigin(Arena& arena, NodeId id, SourceSpan& active)
      : arena(arena), begin(arena.size()), span(arena[id].span), active(active), previous(active) { active = span; }
  ~RewriteOrigin() {
    active = previous;
    for (std::size_t i = begin; i < arena.size(); ++i)
      if (arena[static_cast<NodeId>(i)].span.source.empty())
        arena[static_cast<NodeId>(i)].span = span;
  }
};

class Linker {
 public:
  Linker(std::vector<std::string> roots,
         std::vector<ModuleInterface> externals)
      : roots_(std::move(roots)), externals_(std::move(externals)) {}

  LinkResult run(const std::string& mode, const std::string& input);
  std::vector<ModuleInterface> module_interfaces() const;

 private:
  const Node& at(NodeId id) const { return arena_[id]; }
  Arena& arena() { return arena_; }
  NodeId copy(const ParseResult& tree, NodeId index);
  std::string path_of(NodeId index) const;
  void fail(const std::string& message) {
    if (error_.empty()) {
      error_ = message;
      diagnostic_.source = current_span_.source;
      error_line_ = current_span_.line;
      error_column_ = current_span_.column;
      diagnostic_.origins = import_chain_;
      if (!import_chain_.empty()) {
        diagnostic_.source = import_chain_.back().source;
        error_line_ = import_chain_.back().line;
        error_column_ = import_chain_.back().column;
      }
    }
  }
  int find_module(const std::string& name) const;
  void add_external(const ModuleInterface& item);
  void remember_input(const std::string& name, const std::string& path,
                      const std::vector<std::string>& roots);
  std::string source(const std::string& path) const;
  std::vector<std::string> resolve(const std::vector<std::string>& roots,
                                   const std::string& name);
  int read_module(const std::string& path);
  std::string entry_root(const Module& unit_module);
  std::string inferred_name(const std::string& root, const std::string& path);
  void collect(Module& unit_module, const std::string& prefix);
  void member_references(NodeId source, NodeId linked, const std::string& owner);
  void implementation_reference(NodeId source, NodeId linked, const std::string& module);
  std::string type_reference(const std::string& name, const std::string& module) const;
  void export_name(StringTable& table, const std::string& name,
                   const std::string& value);
  void collect_exports(Module& unit_module);
  ModuleScope environment(Module& unit_module);
  int load(const std::string& requested, const std::string& path,
           const std::string& root, int entry);
  std::string expr_name(const ModuleScope& env, const std::string& name) const;
  std::string type_name(const ModuleScope& env, const std::string& name) const;
  std::string ctor_name(const ModuleScope& env, const std::string& name) const;
  std::string member(const ModuleScope& env, const std::string& alias,
                     const std::string& field, bool is_type);
  std::vector<std::string> generic_names(
      NodeId index, std::vector<std::string> names) const;
  NodeId generic_parameters(NodeId index, const ModuleScope& env);
  NodeId type_list(NodeId index, const ModuleScope& env);
  NodeId typ(NodeId index, const ModuleScope& env);
  NodeId fields(NodeId index, const ModuleScope& env);
  NodeId expr_list(NodeId index, const ModuleScope& env, bool typeish);
  NodeId args(NodeId index, const ModuleScope& env);
  NodeId expr(NodeId index, const ModuleScope& env, bool typeish);
  NodeId pattern(NodeId index, const ModuleScope& env,
                 std::vector<std::string>& bindings);
  NodeId methods(NodeId index, const ModuleScope& env);
  NodeId block(NodeId index, const ModuleScope& env);
  NodeId stmt(NodeId index, const ModuleScope& env);

  Arena arena_;
  std::vector<std::string> roots_;
  std::vector<ModuleInterface> externals_;
  std::vector<Module> modules_;
  std::vector<NodeId> ordered_;
  std::map<NodeId, std::pair<std::string, std::string>> declaration_origins_;
  std::map<NodeId, std::string> declaration_keys_;
  std::map<NodeId, std::string> statement_modules_;
  std::string error_;
  Diagnostic diagnostic_{DiagnosticCode::Module, {}, {}, {}, {}};
  std::vector<DiagnosticFrame> import_chain_;
  SourceSpan current_span_;
  int error_line_ = 0;
  int error_column_ = 0;
  bool parse_error_ = false;
  std::vector<SourceInput> inputs_;
};

std::string Linker::path_of(NodeId index) const {
  std::string result;
  const std::vector<NodeId> children = at(index).children;
  for (std::size_t i = 0; i < children.size(); ++i) {
    if (i > 0) { result += "."; }
    result += at(children[i]).text;
  }
  return result;
}

NodeId Linker::copy(const ParseResult& tree, NodeId index) {
  const Node& original = tree.arena[index];
  std::vector<NodeId> children;
  for (const NodeId child : original.children) {
    children.push_back(copy(tree, child));
  }
  return arena_.add(original.tag, original.text, std::move(children),
                    original.span);
}

int Linker::find_module(const std::string& name) const {
  for (std::size_t i = 0; i < modules_.size(); ++i) {
    if (modules_[i].name == name) { return static_cast<int>(i); }
  }
  return -1;
}

void Linker::add_external(const ModuleInterface& item) {
  if (find_module(item.name) >= 0) { return; }
  Module unit_module;
  unit_module.name = item.name;
  unit_module.declared = item.name;
  unit_module.program = arena_.add(Tag::List, "", {});
  unit_module.body = arena_.add(Tag::List, "", {});
  unit_module.imports = arena_.add(Tag::List, "", {});
  unit_module.exports = arena_.add(Tag::List, "", {});
  unit_module.state = 1;
  for (const std::string& key : item.exprs.keys) {
    unit_module.exprs.put(key, item.exprs.get(key));
  }
  for (const std::string& key : item.types.keys) {
    unit_module.types.put(key, item.types.get(key));
  }
  for (const std::string& key : item.ctors.keys) {
    unit_module.ctors.put(key, item.ctors.get(key));
  }
  for (const std::string& key : item.expr_exports.keys) {
    unit_module.expr_exports.put(key, item.expr_exports.get(key));
  }
  for (const std::string& key : item.type_exports.keys) {
    unit_module.type_exports.put(key, item.type_exports.get(key));
  }
  for (const std::string& key : item.ctor_exports.keys) {
    unit_module.ctor_exports.put(key, item.ctor_exports.get(key));
  }
  unit_module.subscriptables = item.subscriptables;
  unit_module.exported_subscriptables = item.exported_subscriptables;
  modules_.push_back(std::move(unit_module));
}

void Linker::remember_input(const std::string& name, const std::string& path,
                            const std::vector<std::string>& roots) {
  SourceInput input;
  input.name = name;
  input.path = path;
  input.roots = roots;
  input.source = read_text(path);
  inputs_.push_back(std::move(input));
}

std::string Linker::source(const std::string& path) const {
  for (const SourceInput& input : inputs_) {
    if (input.path == path) { return input.source; }
  }
  return read_text(path);
}

std::vector<std::string> Linker::resolve(
    const std::vector<std::string>& roots, const std::string& name) {
  const std::string relative = join(split(name, '.'), '/') + ".ms";
  for (const std::string& root : roots) {
    const std::string candidate = concat_path(root, relative);
    if (file_exists(candidate)) {
      remember_input(name, candidate, roots);
      return {root, candidate};
    }
  }
  fail("Module not found: " + name);
  return {"", ""};
}

int Linker::read_module(const std::string& path) {
  if (!error_.empty()) { return 0; }
  if (!file_exists(path)) {
    fail("Source file not found: " + path);
    return 0;
  }
  ParseResult tree = parse(source(path));
  for (auto& node : tree.arena.nodes()) {
    node.span.source = path;
    node.span.origins = import_chain_;
  }
  if (!tree.error.ok()) {
    error_ = path + ": " + tree.error.message;
    error_line_ = tree.error.line;
    error_column_ = tree.error.column;
    parse_error_ = true;
    diagnostic_ = tree.error.diagnostic;
    diagnostic_.source = path;
    diagnostic_.origins = import_chain_;
    return 0;
  }
  const NodeId program = copy(tree, tree.root);
  const std::vector<NodeId> statements = at(program).children;
  std::vector<NodeId> imports;
  std::vector<NodeId> body;
  std::vector<NodeId> exports;
  std::string declared;
  bool seen_body = false;
  for (const NodeId statement_id : statements) {
    const Node& statement = at(statement_id);
    if (statement.tag == Tag::SModuleDecl) {
      if (seen_body || !imports.empty()) {
        fail("module declaration must appear before imports and body");
      }
      if (!declared.empty()) { fail("duplicate module declaration"); }
      declared = path_of(statement.children[0]);
    } else if (statement.tag == Tag::SImport) {
      if (seen_body) { fail("imports must appear before the module body"); }
      imports.push_back(statement.children[0]);
    } else {
      seen_body = true;
      if (statement.tag == Tag::SExport) {
        body.push_back(statement.children[0]);
        exports.push_back(statement.children[0]);
      } else {
        body.push_back(statement_id);
      }
    }
  }
  Module unit_module;
  unit_module.path = path;
  unit_module.declared = declared;
  unit_module.program = program;
  unit_module.body = arena_.add(Tag::List, "", body);
  unit_module.imports = arena_.add(Tag::List, "", imports);
  unit_module.exports = arena_.add(Tag::List, "", exports);
  modules_.push_back(std::move(unit_module));
  return static_cast<int>(modules_.size()) - 1;
}

std::string Linker::entry_root(const Module& unit_module) {
  std::string dir = dirname_of(unit_module.path);
  if (unit_module.declared.empty()) { return dir; }
  const std::vector<std::string> parts = split(unit_module.declared, '.');
  const std::string stem = stem_of(unit_module.path);
  if (stem != parts.back()) {
    fail("module name does not match file path: expected " + stem +
         " but got " + parts.back());
  }
  for (int i = static_cast<int>(parts.size()) - 2; i >= 0; --i) {
    if (basename_of(dir) != parts[static_cast<std::size_t>(i)]) {
      fail("module name does not match file path");
    }
    dir = dirname_of(dir);
  }
  return dir;
}

std::string Linker::inferred_name(const std::string& root,
                                  const std::string& path) {
  std::string relative = path;
  if (!path.empty() && path[0] == '/') {
    const std::string prefix = root + "/";
    if (path.compare(0, prefix.size(), prefix) == 0) {
      relative = path.substr(prefix.size());
    } else {
      relative = basename_of(path);
    }
  }
  if (relative.size() >= 3 &&
      relative.compare(relative.size() - 3, 3, ".ms") == 0) {
    relative = relative.substr(0, relative.size() - 3);
  }
  return join(split(relative, '/'), '.');
}

void Linker::collect(Module& unit_module, const std::string& prefix) {
  for (const NodeId statement_id : at(unit_module.body).children) {
    const Node& statement = at(statement_id);
    const std::string renamed = prefix + statement.text;
    if (statement.tag == Tag::STypeAlias || statement.tag == Tag::STraitDef ||
        statement.tag == Tag::SRecordDef ||
        statement.tag == Tag::SVariantDef || statement.tag == Tag::SEnumDef) {
      unit_module.types.first(statement.text, renamed);
    }
    if (statement.tag == Tag::SRecordDef ||
        statement.tag == Tag::SGenericDef || statement.tag == Tag::SDef ||
        statement.tag == Tag::SDeviceDef || statement.tag == Tag::SVar ||
        statement.tag == Tag::SExternDef) {
      unit_module.exprs.first(statement.text, renamed);
    }
    if (statement.tag == Tag::SRecordDef ||
        statement.tag == Tag::SGenericDef) {
      add_name(unit_module.subscriptables, renamed);
    }
    if (statement.tag == Tag::SVariantDef ||
        statement.tag == Tag::SEnumDef) {
      for (const NodeId ctor_id : at(statement.children[1]).children) {
        const std::string& name = at(ctor_id).text;
        if (statement.tag == Tag::SEnumDef) {
          unit_module.types.first(name, prefix + name);
        }
        unit_module.exprs.first(name, prefix + name);
        unit_module.ctors.first(name, prefix + name);
        add_name(unit_module.subscriptables, prefix + name);
      }
    }
  }
}

void Linker::export_name(StringTable& table, const std::string& name,
                         const std::string& value) {
  if (!table.get(name).empty()) { fail("Duplicate imported name: " + name); }
  table.put(name, value);
}

void Linker::collect_exports(Module& unit_module) {
  for (const NodeId declaration_id : at(unit_module.exports).children) {
    const Node& statement = at(declaration_id);
    if (statement.tag == Tag::STypeAlias ||
        statement.tag == Tag::STraitDef ||
        statement.tag == Tag::SRecordDef ||
        statement.tag == Tag::SVariantDef || statement.tag == Tag::SEnumDef) {
      export_name(unit_module.type_exports, statement.text,
                  unit_module.types.get(statement.text));
    }
    if (statement.tag == Tag::SRecordDef ||
        statement.tag == Tag::SGenericDef || statement.tag == Tag::SDef ||
        statement.tag == Tag::SDeviceDef || statement.tag == Tag::SExternDef ||
        statement.tag == Tag::SVar) {
      const std::string renamed = unit_module.exprs.get(statement.text);
      export_name(unit_module.expr_exports, statement.text, renamed);
      if (statement.tag == Tag::SRecordDef ||
          statement.tag == Tag::SGenericDef) {
        add_name(unit_module.exported_subscriptables, renamed);
      }
    }
    if (statement.tag == Tag::SVariantDef ||
        statement.tag == Tag::SEnumDef) {
      for (const NodeId ctor_id : at(statement.children[1]).children) {
        const std::string& ctor = at(ctor_id).text;
        const std::string renamed = unit_module.exprs.get(ctor);
        if (statement.tag == Tag::SEnumDef) {
          export_name(unit_module.type_exports, ctor,
                      unit_module.types.get(ctor));
        }
        export_name(unit_module.expr_exports, ctor, renamed);
        export_name(unit_module.ctor_exports, ctor, renamed);
        add_name(unit_module.exported_subscriptables, renamed);
      }
    }
  }
}

ModuleScope Linker::environment(Module& unit_module) {
  StringTable exprs = unit_module.exprs.copy();
  StringTable types = unit_module.types.copy();
  StringTable ctors = unit_module.ctors.copy();
  StringTable aliases;
  std::vector<std::string> subs = unit_module.subscriptables;
  std::vector<std::string> seen;
  for (const std::string& key : exprs.keys) { seen.push_back(key); }
  for (const std::string& key : types.keys) { seen.push_back(key); }
  for (const NodeId import_id : at(unit_module.imports).children) {
    const Node& declaration = at(import_id);
    struct Pop { std::vector<DiagnosticFrame>& frames; ~Pop() { frames.pop_back(); } };
    const auto& span = declaration.span;
    import_chain_.push_back({"import", path_of(declaration.children[0]),
                             span.source, span.line, span.column});
    Pop pop{import_chain_};
    const std::string name = path_of(declaration.children[0]);
    const int dep_id = find_module(name);
    if (dep_id < 0) {
      fail("Module not found: " + name);
      ModuleScope result;
      result.top_level = true;
      result.expr_names = exprs;
      result.type_names = types;
      result.ctor_names = ctors;
      result.aliases = aliases;
      result.subscriptables = subs;
      return result;
    }
    const Module& dep = modules_[static_cast<std::size_t>(dep_id)];
    if (declaration.tag == Tag::ImportModule) {
      const Node& alias_option = at(declaration.children[1]);
      const std::vector<std::string> parts = split(name, '.');
      std::string alias = parts.back();
      if (alias_option.tag == Tag::Some) {
        alias = at(alias_option.children[0]).text;
      }
      if (has_name(seen, alias) || !aliases.get(alias).empty()) {
        fail("Duplicate imported module alias: " + alias);
      }
      add_name(seen, alias);
      aliases.put(alias, name);
      merge_names(subs, dep.exported_subscriptables);
    } else {
      for (const NodeId binding_id : at(declaration.children[1]).children) {
        const Node& binding = at(binding_id);
        std::string local_name = binding.text;
        const Node& alias = at(binding.children[0]);
        if (alias.tag == Tag::Some) {
          local_name = at(alias.children[0]).text;
        }
        const std::string expr = dep.expr_exports.get(binding.text);
        const std::string typ = dep.type_exports.get(binding.text);
        const std::string ctor = dep.ctor_exports.get(binding.text);
        if (expr.empty() && typ.empty() && ctor.empty()) {
          fail("Unbound export " + binding.text + " in module " + name);
        }
        if (has_name(seen, local_name)) {
          fail("Imported name conflicts with existing top-level name: " +
               local_name);
        }
        add_name(seen, local_name);
        if (!expr.empty()) {
          exprs.put(local_name, expr);
          if (has_name(dep.exported_subscriptables, expr)) {
            add_name(subs, expr);
          }
        }
        if (!typ.empty()) { types.put(local_name, typ); }
        if (!ctor.empty()) {
          ctors.put(local_name, ctor);
          add_name(subs, ctor);
        }
      }
    }
  }
  add_name(subs, "Array");
  add_name(subs, "Tuple");
  ModuleScope result;
  result.top_level = true;
  result.expr_names = exprs;
  result.type_names = types;
  result.ctor_names = ctors;
  result.aliases = aliases;
  result.subscriptables = subs;
  return result;
}

// Capture member source spellings before module qualification rewrites them.
// Containers contribute no positional identity; a member is named by its owner.
void Linker::member_references(NodeId source, NodeId linked,
                               const std::string& owner) {
  const auto& original = at(source);
  const auto& target = at(linked);
  std::string parent = owner;
  if (original.tag == Tag::Field || original.tag == Tag::Constructor ||
      original.tag == Tag::MethodSig || original.tag == Tag::Method) {
    parent += "/kind:" + std::string(tag_name(original.tag)) + "/name:" +
              std::to_string(original.text.size()) + ":" + original.text;
    declaration_keys_[linked] = parent;
  }
  for (std::size_t i = 0; i < original.children.size() && i < target.children.size(); ++i)
    member_references(original.children[i], target.children[i], parent);
}

// Resolve a linked spelling back to module provenance. Never publish the
// qualification prefix (which differs for an entry module and its imports).
std::string Linker::type_reference(const std::string& name,
                                    const std::string& module) const {
  std::string origin = module, spelling = name;
  for (const auto& candidate : modules_) {
    for (const auto& key : candidate.types.keys) {
      if (candidate.types.get(key) == name) {
        origin = candidate.name;
        spelling = key;
        return "module:" + std::to_string(origin.size()) + ":" + origin +
               "/type:" + std::to_string(spelling.size()) + ":" + spelling;
      }
    }
  }
  return "module:" + std::to_string(origin.size()) + ":" + origin +
         "/type:" + std::to_string(spelling.size()) + ":" + spelling;
}

void Linker::implementation_reference(NodeId source, NodeId linked,
                                      const std::string& module) {
  const auto& original = at(source);
  const auto& target = at(linked);
  if (original.tag != Tag::STraitImplementDef &&
      original.tag != Tag::SImplementDef) return;
  declaration_keys_.erase(linked);
  if (original.tag == Tag::SImplementDef && at(target.children[1]).children.empty()) return;

  // Generic parameter names are lexical spellings. Normalize applications to
  // their ordinal and kind so renaming T/N does not change the external key.
  std::map<std::string, int> type_parameters;
  std::map<std::string, std::string> parameter_kinds;
  const NodeId parameter_list = original.tag == Tag::STraitImplementDef
      ? original.children[2] : original.children[0];
  int ordinal = 0;
  for (const NodeId id : at(parameter_list).children) {
    const auto tag = at(id).tag;
    parameter_kinds[at(id).text] = tag == Tag::IntParam ? "const" :
        tag == Tag::IntPackParam ? "pack" : "type";
    type_parameters[at(id).text] = ordinal++;
  }
  const auto canonical = [&](auto&& self, NodeId id) -> std::string {
    const Node& node = at(id);
    if (node.tag == Tag::TNamedType || node.tag == Tag::ConstName ||
        node.tag == Tag::ConstPack) {
      const auto found = type_parameters.find(node.text);
      if (found != type_parameters.end())
        return parameter_kinds[node.text] + "#" + std::to_string(found->second);
      return type_reference(node.text, module);
    }
    std::string text = node.text;
    if (node.tag == Tag::TypeParam || node.tag == Tag::IntParam || node.tag == Tag::IntPackParam)
      text = std::to_string(type_parameters.at(text));
    else if (node.tag == Tag::TAppliedType) text = type_reference(text, module);
    std::string result = tag_name(node.tag);
    result += ":" + std::to_string(text.size()) + ":" + text + "[";
    for (const NodeId child : node.children) result += self(self, child) + ";";
    result += "]";
    return result;
  };
  const std::string target_name = original.tag == Tag::SImplementDef
      ? target.text : at(target.children[1]).text;
  const auto target_ref = type_reference(target_name, module);
  std::string key = "module:" + std::to_string(module.size()) + ":" + module +
      "/kind:" + tag_name(original.tag) + "/target:" +
      std::to_string(target_ref.size()) + ":" + target_ref;
  if (original.tag == Tag::STraitImplementDef) {
    const auto trait_ref = type_reference(target.text, module);
    key += "/trait:" + std::to_string(trait_ref.size()) + ":" + trait_ref;
    key += "/args:" + canonical(canonical, target.children[0]);
  }
  key += "/params:" + canonical(canonical, original.tag == Tag::SImplementDef ? target.children[0] : target.children[2]);
  declaration_keys_[linked] = key;
  member_references(source, linked, key);
}
int Linker::load(const std::string& requested, const std::string& path,
                 const std::string& root, int entry) {
  if (!error_.empty()) { return 0; }
  const int existing = find_module(requested);
  if (existing >= 0) {
    if (modules_[static_cast<std::size_t>(existing)].state == 0) {
      fail("Circular module import detected: " + requested);
    }
    return existing;
  }
  int id = entry;
  if (id < 0) { id = read_module(path); }
  if (!error_.empty()) { return 0; }
  {
    Module& unit_module = modules_[static_cast<std::size_t>(id)];
    unit_module.name = requested;
    unit_module.root = root;
    unit_module.state = 0;
    if (!unit_module.declared.empty() && unit_module.declared != requested) {
      fail("Module name mismatch: expected " + requested +
           " but file declares " + unit_module.declared);
      return id;
    }
    std::string prefix = module_prefix(requested);
    if (entry >= 0) { prefix = module_prefix(""); }
    collect(unit_module, prefix);
  }
  std::vector<std::string> roots = {root};
  merge_names(roots, roots_);
  // Recursive loads append modules and can reallocate modules_; copy the import
  // list and re-fetch the module afterwards.
  const std::vector<NodeId> imports =
      at(modules_[static_cast<std::size_t>(id)].imports).children;
  for (const NodeId import_id : imports) {
    if (!error_.empty()) { break; }
    const Node& declaration = at(import_id);
    struct Pop { std::vector<DiagnosticFrame>& frames; ~Pop() { frames.pop_back(); } };
    const auto& span = declaration.span;
    import_chain_.push_back({"import", path_of(declaration.children[0]),
                             span.source, span.line, span.column});
    Pop pop{import_chain_};
    const std::string name = path_of(declaration.children[0]);
    const int existing_id = find_module(name);
    if (existing_id >= 0) {
      if (modules_[static_cast<std::size_t>(existing_id)].state == 0) {
        fail("Circular module import detected: " + name);
      }
    } else {
      const std::vector<std::string> resolved = resolve(roots, name);
      if (error_.empty()) { load(name, resolved[1], resolved[0], -1); }
    }
  }
  if (!error_.empty()) { return id; }
  Module& unit_module = modules_[static_cast<std::size_t>(id)];
  ModuleScope env = environment(unit_module);
  const NodeId linked = block(unit_module.body, env);
  collect_exports(unit_module);
  unit_module.state = 1;
  const auto source_statements = at(unit_module.body).children;
  std::size_t statement_index = 0;
  for (const NodeId statement_id : at(linked).children) {
    const Node& source = at(source_statements[statement_index]);
    declaration_origins_[statement_id] =
        {requested, source.text};
    declaration_keys_[statement_id] =
        "module:" + std::to_string(requested.size()) + ":" + requested +
        "/kind:" + tag_name(source.tag) + "/name:" +
        std::to_string(source.text.size()) + ":" + source.text;
    if (source.tag == Tag::SRecordDef || source.tag == Tag::SVariantDef ||
        source.tag == Tag::SEnumDef || source.tag == Tag::STraitDef)
      member_references(source_statements[statement_index], statement_id,
                        declaration_keys_[statement_id]);
    implementation_reference(source_statements[statement_index], statement_id, requested);
    ++statement_index;
    statement_modules_[statement_id] = unit_module.name;
    ordered_.push_back(statement_id);
  }
  return id;
}

std::string Linker::expr_name(const ModuleScope& env,
                              const std::string& name) const {
  if (has_name(env.values, name)) { return name; }
  std::string renamed = env.expr_names.get(name);
  if (renamed.empty()) { renamed = env.ctor_names.get(name); }
  if (renamed.empty() || renamed.compare(0, 8, "__mod___") == 0) {
    return name;
  }
  return renamed;
}

std::string Linker::type_name(const ModuleScope& env,
                              const std::string& name) const {
  if (has_name(env.types, name)) { return name; }
  const std::string renamed = env.type_names.get(name);
  if (renamed.empty() || renamed.compare(0, 8, "__mod___") == 0) {
    return name;
  }
  return renamed;
}

std::string Linker::ctor_name(const ModuleScope& env,
                              const std::string& name) const {
  const std::string renamed = env.ctor_names.get(name);
  if (renamed.empty()) { return type_name(env, name); }
  if (renamed.compare(0, 8, "__mod___") == 0) { return name; }
  return renamed;
}

std::string Linker::member(const ModuleScope& env, const std::string& alias,
                           const std::string& field, bool is_type) {
  const std::string name = env.aliases.get(alias);
  if (name.empty()) {
    fail("Unknown module alias: " + alias);
    return field;
  }
  const int id = find_module(name);
  if (id < 0) {
    fail("Module not found: " + name);
    return field;
  }
  const Module& dep = modules_[static_cast<std::size_t>(id)];
  std::string renamed;
  if (is_type) {
    renamed = dep.type_exports.get(field);
  } else {
    renamed = dep.expr_exports.get(field);
    if (renamed.empty()) { renamed = dep.ctor_exports.get(field); }
  }
  if (renamed.empty()) {
    fail("Unbound export " + field + " in module " + name);
    return field;
  }
  return renamed;
}

std::vector<std::string> Linker::generic_names(
    NodeId index, std::vector<std::string> names) const {
  for (const NodeId param_id : at(index).children) {
    add_name(names, at(param_id).text);
  }
  return names;
}

NodeId Linker::generic_parameters(NodeId index, const ModuleScope& env) {
  RewriteOrigin origin(arena_, index, current_span_);
  std::vector<NodeId> rewritten;
  for (const NodeId param_id : at(index).children) {
    const Node& param = at(param_id);
    NodeId value = param_id;
    if (param.tag == Tag::TypeParam && !param.children.empty()) {
      value = arena_.add(param.tag, param.text,
                         {typ(param.children[0], env)});
    }
    rewritten.push_back(value);
  }
  return arena_.add(Tag::List, "", std::move(rewritten));
}

NodeId Linker::type_list(NodeId index, const ModuleScope& env) {
  RewriteOrigin origin(arena_, index, current_span_);
  std::vector<NodeId> values;
  for (const NodeId child : at(index).children) {
    values.push_back(typ(child, env));
  }
  return arena_.add(Tag::List, "", std::move(values));
}

NodeId Linker::typ(NodeId index, const ModuleScope& env) {
  RewriteOrigin origin(arena_, index, current_span_);
  if (!error_.empty()) { return 0; }
  const Node& node = at(index);
  const std::vector<NodeId> children = node.children;
  if (node.tag == Tag::TNamedType) {
    return arena_.add(node.tag, type_name(env, node.text));
  }
  if (node.tag == Tag::TAppliedType) {
    return arena_.add(node.tag, type_name(env, node.text),
                      {type_list(children[0], env)});
  }
  if (node.tag == Tag::TQualifiedType ||
      node.tag == Tag::TQualifiedAppliedType) {
    const std::vector<NodeId> path = at(children[0]).children;
    if (path.size() != 2) {
      fail("Unsupported qualified type path: " + path_of(children[0]));
      return 0;
    }
    const std::string name =
        member(env, at(path[0]).text, at(path[1]).text, true);
    if (node.tag == Tag::TQualifiedType) {
      return arena_.add(Tag::TNamedType, name);
    }
    return arena_.add(Tag::TAppliedType, name,
                      {type_list(children[1], env)});
  }
  if (node.tag == Tag::TTupleType) {
    return arena_.add(node.tag, "", {type_list(children[0], env)});
  }
  if (node.tag == Tag::ConstArg) {
    const Node& constant = at(children[0]);
    if (constant.tag == Tag::ConstName &&
        !has_name(env.types, constant.text) &&
        !has_name(env.values, constant.text)) {
      const std::string renamed = type_name(env, constant.text);
      if (!renamed.empty()) {
        return arena_.add(node.tag, "",
                          {arena_.add(Tag::ConstName, renamed)});
      }
    }
    return index;
  }
  std::vector<NodeId> values;
  for (const NodeId child : children) {
    values.push_back(typ(child, env));
  }
  return arena_.add(node.tag, node.text, std::move(values));
}

NodeId Linker::fields(NodeId index, const ModuleScope& env) {
  RewriteOrigin origin(arena_, index, current_span_);
  std::vector<NodeId> result;
  for (const NodeId field_id : at(index).children) {
    const Node& field = at(field_id);
    result.push_back(arena_.add(
        field.tag, field.text, {field.children[0], typ(field.children[1], env)}));
  }
  return arena_.add(Tag::List, "", std::move(result));
}

NodeId Linker::expr_list(NodeId index, const ModuleScope& env, bool typeish) {
  RewriteOrigin origin(arena_, index, current_span_);
  std::vector<NodeId> result;
  for (const NodeId item : at(index).children) {
    result.push_back(expr(item, env, typeish));
  }
  return arena_.add(Tag::List, "", std::move(result));
}

NodeId Linker::args(NodeId index, const ModuleScope& env) {
  RewriteOrigin origin(arena_, index, current_span_);
  std::vector<NodeId> result;
  for (const NodeId item_id : at(index).children) {
    const Node& arg = at(item_id);
    result.push_back(arena_.add(arg.tag, arg.text,
                                {expr(arg.children[0], env, false)}));
  }
  return arena_.add(Tag::List, "", std::move(result));
}

NodeId Linker::pattern(NodeId index, const ModuleScope& env,
                       std::vector<std::string>& bindings) {
  RewriteOrigin origin(arena_, index, current_span_);
  const Node& node = at(index);
  if (node.tag == Tag::PWildcard || node.tag == Tag::PInt ||
      node.tag == Tag::PString || node.tag == Tag::PBool ||
      node.tag == Tag::PUnit) {
    return arena_.add(node.tag, node.text);
  }
  if (node.tag == Tag::PTypeBind) {
    bindings.push_back(node.text);
    return arena_.add(node.tag, node.text, {typ(node.children[0], env)});
  }
  if (node.tag == Tag::Name || node.tag == Tag::PBind) {
    bindings.push_back(node.text);
    return arena_.add(node.tag, node.text);
  }
  if (node.tag == Tag::PTuple) {
    std::vector<NodeId> items;
    for (const NodeId item : at(node.children[0]).children) {
      items.push_back(pattern(item, env, bindings));
    }
    return arena_.add(node.tag, "",
                      {arena_.add(Tag::List, "", std::move(items))});
  }
  if (node.tag == Tag::PConstructor) {
    std::vector<NodeId> pattern_fields;
    for (const NodeId field_id : at(node.children[0]).children) {
      const Node& field = at(field_id);
      pattern_fields.push_back(arena_.add(
          field.tag, field.text, {pattern(field.children[0], env, bindings)}));
    }
    std::string name = node.text;
    const std::size_t dot = name.rfind('.');
    if (dot != std::string::npos) {
      const std::string alias = name.substr(0, dot);
      const std::string field = name.substr(dot + 1);
      if (!env.aliases.get(alias).empty()) {
        name = member(env, alias, field, false);
      }
    } else {
      name = ctor_name(env, name);
    }
    return arena_.add(node.tag, name,
                      {arena_.add(Tag::List, "", std::move(pattern_fields))});
  }
  std::vector<NodeId> children;
  for (const NodeId child : node.children) {
    children.push_back(pattern(child, env, bindings));
  }
  return arena_.add(node.tag, node.text, std::move(children));
}

NodeId Linker::expr(NodeId index, const ModuleScope& env, bool typeish) {
  RewriteOrigin origin(arena_, index, current_span_);
  if (!error_.empty()) { return 0; }
  const Node& node = at(index);
  const std::vector<NodeId>& c = node.children;
  if (node.tag == Tag::None) { return index; }
  if (node.tag == Tag::Some) {
    return arena_.add(node.tag, "", {expr(c[0], env, typeish)});
  }
  if (node.tag == Tag::EVar) {
    std::string name = node.text;
    if (typeish) {
      if (!has_name(env.types, name) && !has_name(env.values, name)) {
        const std::string renamed = type_name(env, name);
        if (!renamed.empty()) { name = renamed; }
      }
    } else {
      name = expr_name(env, name);
    }
    return arena_.add(node.tag, name);
  }
  if (node.tag == Tag::EFieldAccess) {
    const Node& base = at(c[0]);
    if (base.tag == Tag::EVar && !has_name(env.values, base.text) &&
        !env.aliases.get(base.text).empty()) {
      return arena_.add(Tag::EVar,
                        member(env, base.text, node.text, typeish));
    }
    return arena_.add(node.tag, node.text,
                      {expr(c[0], env, typeish)});
  }
  if (node.tag == Tag::ELambda) {
    const Node& param = at(c[0]);
    std::vector<std::string> values = env.values;
    add_name(values, param.text);
    const ModuleScope inner = scoped(env, false, values, env.types);
    const NodeId rewritten = arena_.add(
        param.tag, param.text,
        {param.children[0], typ(param.children[1], inner)});
    return arena_.add(node.tag, "",
                      {rewritten, expr(c[1], inner, typeish)});
  }
  if (node.tag == Tag::EZeroLambda) {
    return arena_.add(node.tag, "", {expr(c[0], env, typeish)});
  }
  if (node.tag == Tag::ECall) {
    return arena_.add(node.tag, "",
                      {expr(c[0], env, typeish), args(c[1], env)});
  }
  if (node.tag == Tag::ESubscript) {
    const NodeId base = expr(c[0], env, typeish);
    const Node& rewritten = at(base);
    bool types = typeish;
    if (rewritten.tag == Tag::EVar &&
        has_name(env.subscriptables, rewritten.text)) {
      types = true;
    }
    return arena_.add(node.tag, "", {base, expr_list(c[1], env, types)});
  }
  if (node.tag == Tag::ETupleLiteral || node.tag == Tag::EArrayLiteral) {
    // Layout literals carry a second expression list for the strides.
    std::vector<NodeId> lists;
    for (NodeId list : c) lists.push_back(expr_list(list, env, typeish));
    return arena_.add(node.tag, "", std::move(lists));
  }
  if (node.tag == Tag::ENewArray) {
    return arena_.add(node.tag, "",
                      {typ(c[0], env), expr(c[1], env, typeish),
                       expr(c[2], env, typeish)});
  }
  if (node.tag == Tag::EMatch) {
    std::vector<NodeId> cases;
    for (const NodeId case_id : at(c[1]).children) {
      const Node& case_node = at(case_id);
      std::vector<std::string> bindings;
      const NodeId pattern_node = pattern(case_node.children[0], env, bindings);
      std::vector<std::string> values = env.values;
      merge_names(values, bindings);
      const ModuleScope inner = scoped(env, env.top_level, values, env.types);
      cases.push_back(arena_.add(
          case_node.tag, "",
          {pattern_node, expr(case_node.children[1], inner, typeish)}));
    }
    return arena_.add(node.tag, "",
                      {expr(c[0], env, typeish),
                       arena_.add(Tag::List, "", std::move(cases))});
  }
  std::vector<NodeId> result;
  for (const NodeId child : c) {
    result.push_back(expr(child, env, typeish));
  }
  return arena_.add(node.tag, node.text, std::move(result));
}

NodeId Linker::methods(NodeId index, const ModuleScope& env) {
  RewriteOrigin origin(arena_, index, current_span_);
  std::vector<NodeId> result;
  for (const NodeId method_id : at(index).children) {
    const Node& method = at(method_id);
    const std::vector<NodeId>& c = method.children;
    const NodeId params = fields(c[0], env);
    const NodeId return_type = typ(c[1], env);
    if (method.tag == Tag::MethodSig) {
      result.push_back(
          arena_.add(method.tag, method.text, {params, return_type}));
    } else {
      std::vector<std::string> values = generic_names(c[0], env.values);
      const ModuleScope inner = scoped(env, false, values, env.types);
      result.push_back(arena_.add(
          method.tag, method.text,
          {params, return_type, block(c[2], inner)}));
    }
  }
  return arena_.add(Tag::List, "", std::move(result));
}

NodeId Linker::block(NodeId index, const ModuleScope& env) {
  RewriteOrigin origin(arena_, index, current_span_);
  if (!error_.empty()) { return 0; }
  const Node& original = at(index);
  if (original.tag == Tag::None) { return index; }
  if (original.tag == Tag::Some) {
    return arena_.add(Tag::Some, "", {block(original.children[0], env)});
  }
  std::vector<NodeId> result;
  ModuleScope current = env;
  for (const NodeId statement_id : original.children) {
    const Node& statement = at(statement_id);
    result.push_back(stmt(statement_id, current));
    if (current.top_level) { continue; }
    if (statement.tag == Tag::SVar || statement.tag == Tag::SDef ||
        statement.tag == Tag::SGenericDef ||
        statement.tag == Tag::SDeviceDef || statement.tag == Tag::SExternDef) {
      add_name(current.values, statement.text);
    }
    if (statement.tag == Tag::STupleBinding) {
      for (const NodeId item_id : at(statement.children[1]).children) {
        const std::string& name = at(item_id).text;
        if (name != "_") { add_name(current.values, name); }
      }
    }
  }
  return arena_.add(Tag::List, "", std::move(result));
}

NodeId Linker::stmt(NodeId index, const ModuleScope& env) {
  RewriteOrigin origin(arena_, index, current_span_);
  if (!error_.empty()) { return 0; }
  const Node& node = at(index);
  const std::vector<NodeId>& c = node.children;
  std::string name = node.text;
  if (node.tag == Tag::SModuleDecl || node.tag == Tag::SImport ||
      node.tag == Tag::SExport) {
    fail("internal error: module directives should be stripped before rewriting");
    return 0;
  }
  if (node.tag == Tag::STypeAlias || node.tag == Tag::SVariantDef ||
      node.tag == Tag::SEnumDef || node.tag == Tag::SRecordDef ||
      node.tag == Tag::STraitDef) {
    if (env.top_level) { name = type_name(env, name); }
    std::vector<std::string> types = generic_names(c[0], env.types);
    if (node.tag == Tag::STraitDef) { add_name(types, "Self"); }
    const ModuleScope inner = scoped(env, false, env.values, types);
    const NodeId generic = generic_parameters(c[0], inner);
    if (node.tag == Tag::STypeAlias) {
      return arena_.add(node.tag, name, {generic, typ(c[1], inner)});
    }
    if (node.tag == Tag::SRecordDef) {
      return arena_.add(node.tag, name, {generic, fields(c[1], inner)});
    }
    if (node.tag == Tag::STraitDef) {
      return arena_.add(node.tag, name, {generic, methods(c[1], inner)});
    }
    std::vector<NodeId> values;
    for (const NodeId ctor_id : at(c[1]).children) {
      const Node& ctor = at(ctor_id);
      values.push_back(arena_.add(
          ctor.tag, ctor_name(env, ctor.text),
          {fields(ctor.children[0], inner)}));
    }
    return arena_.add(node.tag, name,
                      {generic, arena_.add(Tag::List, "", std::move(values))});
  }
  if (node.tag == Tag::SImplementDef) {
    std::vector<std::string> types = generic_names(c[0], env.types);
    add_name(types, "Self");
    const ModuleScope inner = scoped(env, false, env.values, types);
    return arena_.add(node.tag, type_name(env, name),
                      {generic_parameters(c[0], inner), methods(c[1], inner)});
  }
  if (node.tag == Tag::STraitImplementDef) {
    std::vector<std::string> types = generic_names(c[2], env.types);
    add_name(types, "Self");
    const ModuleScope inner = scoped(env, false, env.values, types);
    const std::string record_name = at(c[1]).text;
    return arena_.add(
        node.tag, type_name(env, name),
        {type_list(c[0], inner),
         arena_.add(Tag::Name, type_name(env, record_name)),
         generic_parameters(c[2], inner), methods(c[3], inner)});
  }
  if (node.tag == Tag::SDeviceDef) {
    if (env.top_level) { name = expr_name(env, name); }
    const ModuleScope inner = scoped(env, false, env.values, env.types);
    const NodeId target = arena_.add(Tag::Name, at(c[0]).text);
    const NodeId params = fields(c[1], inner);
    const NodeId result = typ(c[2], inner);
    const NodeId body = block(c[3], inner);
    return arena_.add(node.tag, name, {target, params, result, body});
  }
  if (node.tag == Tag::SDef || node.tag == Tag::SGenericDef) {
    std::size_t offset = 0;
    std::vector<std::string> types = env.types;
    if (node.tag == Tag::SGenericDef) {
      offset = 1;
      types = generic_names(c[0], types);
    }
    std::vector<std::string> values = env.values;
    const std::string renamed = env.expr_names.get(name);
    if (!env.top_level || renamed.empty() || renamed == name ||
        renamed.compare(0, 8, "__mod___") == 0) {
      add_name(values, name);
    }
    values = generic_names(c[offset], values);
    const ModuleScope inner = scoped(env, false, values, types);
    if (env.top_level) { name = expr_name(env, name); }
    const NodeId params = fields(c[offset], inner);
    const NodeId typ_node = typ(c[offset + 1], inner);
    NodeId body = 0;
    if (at(c[offset + 2]).tag == Tag::ExternBody) {
      body = arena_.add(Tag::ExternBody, name);
    } else {
      body = block(c[offset + 2], inner);
    }
    if (node.tag == Tag::SGenericDef) {
      return arena_.add(node.tag, name,
                        {generic_parameters(c[0], inner), params, typ_node,
                         body});
    }
    return arena_.add(node.tag, name, {params, typ_node, body});
  }
  if (node.tag == Tag::SExternDef) {
    if (env.top_level) { name = expr_name(env, name); }
    return arena_.add(node.tag, name,
                      {fields(c[0], env), typ(c[1], env)});
  }
  if (node.tag == Tag::SVar) {
    if (env.top_level) { name = expr_name(env, name); }
    return arena_.add(node.tag, name,
                      {c[0], typ(c[1], env), expr(c[2], env, false)});
  }
  if (node.tag == Tag::STupleBinding) {
    std::vector<NodeId> items;
    for (const NodeId item_id : at(c[1]).children) {
      items.push_back(arena_.add(Tag::TupleItem, at(item_id).text));
    }
    return arena_.add(node.tag, "",
                      {c[0], arena_.add(Tag::List, "", std::move(items)),
                       expr(c[2], env, false)});
  }
  if (node.tag == Tag::SAssign) {
    return arena_.add(node.tag, expr_name(env, name),
                      {expr(c[0], env, false)});
  }
  if (node.tag == Tag::SCompoundAssign) {
    return arena_.add(node.tag, name,
                      {expr(c[0], env, false), expr(c[1], env, false)});
  }
  if (node.tag == Tag::SIf) {
    return arena_.add(node.tag, "",
                      {expr(c[0], env, false), block(c[1], env),
                       block(c[2], env)});
  }
  if (node.tag == Tag::SWhile) {
    return arena_.add(node.tag, "",
                      {expr(c[0], env, false), block(c[1], env)});
  }
  if (node.tag == Tag::SFor) {
    const Node& iterable = at(c[0]);
    std::vector<NodeId> iterable_args;
    for (const NodeId child : iterable.children) {
      iterable_args.push_back(expr(child, env, false));
    }
    const NodeId rewritten =
        arena_.add(iterable.tag, "", std::move(iterable_args));
    std::vector<std::string> values = env.values;
    add_name(values, name);
    const ModuleScope inner = scoped(env, false, values, env.types);
    return arena_.add(node.tag, name, {rewritten, block(c[1], inner)});
  }
  if (node.tag == Tag::SMatch) {
    std::vector<NodeId> result;
    for (const NodeId case_id : at(c[1]).children) {
      const Node& branch = at(case_id);
      std::vector<std::string> bindings;
      const NodeId rewritten_pattern =
          pattern(branch.children[0], env, bindings);
      std::vector<std::string> values = env.values;
      merge_names(values, bindings);
      const ModuleScope inner = scoped(env, env.top_level, values, env.types);
      result.push_back(arena_.add(
          branch.tag, "",
          {rewritten_pattern, block(branch.children[1], inner)}));
    }
    return arena_.add(node.tag, "",
                      {expr(c[0], env, false),
                       arena_.add(Tag::List, "", std::move(result))});
  }
  if (node.tag == Tag::SCall) {
    return arena_.add(node.tag, "",
                      {expr(c[0], env, false), args(c[1], env)});
  }
  std::vector<NodeId> result;
  for (const NodeId child : c) {
    result.push_back(expr(child, env, false));
  }
  return arena_.add(node.tag, name, std::move(result));
}

LinkResult Linker::run(const std::string& mode, const std::string& input) {
  current_span_.source = input;
  for (const ModuleInterface& external : externals_) { add_external(external); }
  std::string path = input;
  std::string root;
  std::string requested;
  if (mode == "module") {
    for (const std::string& part : split(input, '.')) {
      if (part.empty()) {
        fail("Invalid module name: " + input);
        break;
      }
    }
    if (error_.empty()) {
      const std::vector<std::string> resolved = resolve(roots_, input);
      root = resolved[0];
      path = resolved[1];
      requested = input;
    }
  } else if (mode != "file") {
    fail("Invalid linker mode: " + mode);
  }
  if (!error_.empty()) {
    LinkResult result;
    result.tree.arena = std::move(arena_);
    result.tree.root = 0;
    result.tree.error.message = error_;
    result.tree.error.diagnostic = diagnostic_;
    result.tree.error.line = error_line_;
    result.tree.error.column = error_column_;
    result.module_error = !parse_error_;
    result.modules = module_interfaces();
    return result;
  }
  const int entry = read_module(path);
  if (!error_.empty()) {
    LinkResult result;
    result.tree.arena = std::move(arena_);
    result.tree.root = 0;
    result.tree.error.message = error_;
    result.tree.error.diagnostic = diagnostic_;
    result.tree.error.line = error_line_;
    result.tree.error.column = error_column_;
    result.module_error = !parse_error_;
    result.modules = module_interfaces();
    return result;
  }
  Module& unit_module = modules_[static_cast<std::size_t>(entry)];
  if (mode == "file") {
    root = entry_root(unit_module);
    merge_names(roots_, {root});
    requested = unit_module.declared;
    if (requested.empty()) { requested = inferred_name(root, path); }
  }
  NodeId linked_root = 0;
  if (unit_module.declared.empty() &&
      at(unit_module.imports).children.empty() &&
      at(unit_module.exports).children.empty()) {
    linked_root = unit_module.program;
    for (const auto statement_id : at(linked_root).children)
      declaration_origins_[statement_id] = {requested, at(statement_id).text};
    for (std::size_t i = 0; i < at(linked_root).children.size(); ++i) {
      const auto statement_id = at(linked_root).children[i];
      statement_modules_[statement_id] = "@entry:" + input;
      const auto& source = at(statement_id);
      declaration_keys_[statement_id] =
          "module:" + std::to_string(requested.size()) + ":" + requested +
          "/kind:" + tag_name(source.tag) + "/name:" +
          std::to_string(source.text.size()) + ":" + source.text;
      if (source.tag == Tag::SRecordDef || source.tag == Tag::SVariantDef ||
          source.tag == Tag::SEnumDef || source.tag == Tag::STraitDef)
        member_references(statement_id, statement_id, declaration_keys_[statement_id]);
      implementation_reference(statement_id, statement_id, requested);
    }
  } else if (error_.empty()) {
    load(requested, path, root, entry);
    linked_root = arena_.add(Tag::List, "", ordered_);
  }
  LinkResult result;
  result.tree.arena = std::move(arena_);
  result.tree.root = linked_root;
  result.tree.declaration_origins = std::move(declaration_origins_);
  result.tree.declaration_keys = std::move(declaration_keys_);
  result.tree.statement_modules = std::move(statement_modules_);
  result.tree.error.message = error_;
    result.tree.error.diagnostic = diagnostic_;
  result.tree.error.line = error_line_;
  result.tree.error.column = error_column_;
  result.module_error = !parse_error_;
  result.modules = module_interfaces();
  result.inputs = inputs_;
  return result;
}

std::vector<ModuleInterface> Linker::module_interfaces() const {
  std::vector<ModuleInterface> result;
  for (const Module& unit_module : modules_) {
    ModuleInterface item;
    item.name = unit_module.name;
    item.exprs.keys = unit_module.exprs.keys;
    item.exprs.values = unit_module.exprs.values;
    item.types.keys = unit_module.types.keys;
    item.types.values = unit_module.types.values;
    item.ctors.keys = unit_module.ctors.keys;
    item.ctors.values = unit_module.ctors.values;
    item.expr_exports.keys = unit_module.expr_exports.keys;
    item.expr_exports.values = unit_module.expr_exports.values;
    item.type_exports.keys = unit_module.type_exports.keys;
    item.type_exports.values = unit_module.type_exports.values;
    item.ctor_exports.keys = unit_module.ctor_exports.keys;
    item.ctor_exports.values = unit_module.ctor_exports.values;
    item.subscriptables = unit_module.subscriptables;
    item.exported_subscriptables = unit_module.exported_subscriptables;
    result.push_back(std::move(item));
  }
  return result;
}

}  // namespace

LinkResult link(const std::string& mode, const std::string& input,
                const std::vector<std::string>& roots) {
  return link_with_modules(mode, input, roots, {});
}

LinkResult link_with_modules(
    const std::string& mode, const std::string& input,
    const std::vector<std::string>& roots,
    const std::vector<ModuleInterface>& externals) {
  Linker linker(roots, externals);
  return linker.run(mode, input);
}

std::string link_to_json(const LinkResult& result) {
  if (!result.tree.error.ok() && result.module_error) {
    return std::string("{\"kind\":\"module\",\"error\":") +
           quote_json(result.tree.error.message) + diagnostic_json(result.tree.error.diagnostic) + "}";
  }
  return to_json(result.tree);
}

}  // namespace mulang_frontend
