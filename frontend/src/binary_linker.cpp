#include "binary_linker.hpp"
#include "bytecode.hpp"
#include "mulang_frontend/coherence.hpp"
#include "mulang_frontend/core_templates.hpp"
#include "mulang_frontend/interfaces.hpp"
#include "mulang_vm/loader.hpp"
#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace mulang_frontend {
namespace {
using namespace mulang_vm;
using bytecode::Function;
using bytecode::Image;
void require(bool condition, const std::string &message) {
  if (!condition)
    throw std::runtime_error("Binary library link: " + message);
}
std::string module_of(const std::string &key) {
  if (key.compare(0, 7, "module:") != 0)
    return {};
  const auto colon = key.find(':', 7);
  return key.substr(colon + 1, std::stoul(key.substr(7, colon - 7)));
}
std::string source_name(const std::string &key) {
  const auto start = key.find("/name:");
  if (start == std::string::npos)
    return {};
  const auto colon = key.find(':', start + 6);
  return key.substr(colon + 1,
                    std::stoul(key.substr(start + 6, colon - start - 6)));
}
bool runtime_module(const std::string &module) {
  return module == "std" || module.compare(0, 4, "std.") == 0;
}
// Public spellings must be independent of whether a module was compiled as
// an entry or as a dependency. Never rewrite arbitrary string constants.
void qualify(Image &image) {
  auto &m = image.type_metadata;
  std::map<std::string, std::string> names;
  // Stdlib intrinsics and runtime Tensor dtype tags use the __mod_std__ ABI.
  // Keep those spellings; declaration identities still relocate by their keys.
  for (const auto &module : m.modules) {
    if (runtime_module(module.name))
      continue;
    for (const auto *table : {&module.exprs, &module.types, &module.ctors})
      for (std::size_t i = 0; i < table->keys.size(); ++i)
        names[table->values[i]] = "@" + module.name + "::" + table->keys[i];
  }
  for (const auto &d : m.declarations) {
    if (d.owner >= 0)
      continue;
    const auto module = module_of(d.key), name = source_name(d.key);
    if (!module.empty() && !name.empty() && !runtime_module(module))
      names[d.name] = "@" + module + "::" + name;
  }
  // Generated (unexported) functions also occupy global slots. They have
  // graph-local declarations, so scope their spellings by the owning unit.
  for (const auto &symbol : m.symbols) {
    const auto declaration =
        std::find_if(m.declarations.begin(), m.declarations.end(),
                     [&](const auto &d) { return d.id == symbol.declaration; });
    if (declaration == m.declarations.end() || declaration->owner >= 0 ||
        !declaration->key.empty() || names.count(declaration->name))
      continue;
    for (const auto &unit : m.link_units) {
      if (std::find(unit.globals.begin(), unit.globals.end(),
                    symbol.global_slot) == unit.globals.end())
        continue;
      if (runtime_module(unit.name))
        continue;
      const auto prefix = "@" + unit.name + "::";
      const auto &name = declaration->name;
      names[name] =
          name.compare(0, prefix.size(), prefix) == 0 ? name : prefix + name;
      break;
    }
  }
  const auto rename = [&](const std::string &name) {
    const auto it = names.find(name);
    return it == names.end() ? name : it->second;
  };
  auto templates = core::read_templates(image.core_templates);
  for (auto& value : templates)
    for (auto& node : value.nodes)
      if (!node.external_symbol.empty()) node.external_symbol = rename(node.external_symbol);
  image.core_templates = core::write_templates(templates);
  const auto dispatch = [&](const std::string &name) {
    if (name.compare(0, 7, "@trait:") != 0)
      return name;
    const auto separator = name.rfind("::");
    return "@trait:" + rename(name.substr(7, separator - 7)) +
           name.substr(separator);
  };
  for (auto &type : m.types)
    if (nominal_tag(type.tag))
      type.text = rename(type.text);
  for (auto &d : m.declarations)
    if (d.owner < 0 || d.kind == DeclarationKind::Constructor)
      d.name = rename(d.name);
  for (auto &module : m.modules)
    for (auto *table : {&module.exprs, &module.types, &module.ctors})
      for (auto &value : table->values)
        value = rename(value);
  for (auto &module : m.modules) {
    for (auto *table :
         {&module.expr_exports, &module.type_exports, &module.ctor_exports})
      for (auto &value : table->values)
        value = rename(value);
    for (auto *names :
         {&module.subscriptables, &module.exported_subscriptables})
      for (auto &value : *names)
        value = rename(value);
  }
  for (auto &symbol : m.symbols) {
    auto name = rename(image.strings.at(symbol.name_sid));
    const auto declaration =
        std::find_if(m.declarations.begin(), m.declarations.end(),
                     [&](const auto &d) { return d.id == symbol.declaration; });
    if (declaration != m.declarations.end() &&
        declaration->kind == DeclarationKind::Method &&
        !declaration->key.empty())
      name = "@method:" + declaration->key;
    symbol.name_sid = image.string(name);
    image.globals.at(symbol.global_slot).name_sid = symbol.name_sid;
  }
  for (auto &kernel : image.device_kernels)
    kernel.name = rename(kernel.name);
  for (auto &layout : image.record_types) {
    layout.name_sid = image.string(rename(image.strings.at(layout.name_sid)));
    for (auto &method : layout.method_table)
      method.name_sid =
          image.string(dispatch(image.strings.at(method.name_sid)));
  }
  for (auto &code : image.codes)
    for (const auto &instruction : instruction_shapes(code.instructions)) {
      if (code.instructions[instruction.pc] !=
          static_cast<unsigned>(Opcode::BindMethod))
        continue;
      const auto p = instruction.pc + 5;
      unsigned sid = 0;
      for (int i = 0; i < 4; ++i)
        sid |= unsigned(code.instructions[p + i]) << (8 * i);
      sid = image.string(dispatch(image.strings.at(sid)));
      for (int i = 0; i < 4; ++i)
        code.instructions[p + i] = sid >> (8 * i);
    }
}
struct Maps {
  std::vector<unsigned> strings, constants, externs, codes, globals, layouts,
      devices;
};
void patch(CodeObject &code, const Maps &map) {
  const auto field = [&](std::size_t p, int width, const auto &indices) {
    unsigned old = 0;
    for (int i = 0; i < width; ++i)
      old |= unsigned(code.instructions.at(p + i)) << (8 * i);
    require(old < indices.size() && indices[old] != k_invalid_index,
            "unowned instruction reference");
    const auto value = indices[old];
    require(width != 2 || value <= 65535, "16-bit relocation overflow");
    for (int i = 0; i < width; ++i)
      code.instructions[p + i] = value >> (8 * i);
  };
  for (const auto &instruction : instruction_shapes(code.instructions)) {
    const auto pc = instruction.pc;
    switch (static_cast<Opcode>(code.instructions[pc])) {
    case Opcode::DeviceCall:
      field(pc + 3, 2, map.devices);
      break;
    case Opcode::LoadGlobal:
      field(pc + 3, 2, map.globals);
      break;
    case Opcode::StoreGlobal:
      field(pc + 1, 2, map.globals);
      break;
    case Opcode::MakeClosure:
      field(pc + 3, 4, map.codes);
      break;
    case Opcode::MakeRecord:
      field(pc + 3, 4, map.layouts);
      break;
    case Opcode::Fail:
      field(pc + 1, 4, map.strings);
      break;
    case Opcode::TestType:
      if (code.instructions[pc + 5] ==
          static_cast<unsigned>(RuntimeTypeKind::Record))
        field(pc + 6, 4, map.layouts);
      break;
    case Opcode::BindMethod:
      field(pc + 5, 4, map.strings);
      break;
    default:
      break;
    }
  }
}
} // namespace
CompiledLibrary
link_binary_libraries(const std::vector<CompiledLibrary> &libraries) {
  Image out;
  std::vector<core::Template> templates;
  out.minor = 5;
  out.next_code = 1;
  auto &metadata = out.type_metadata;
  metadata.present = true;
  TypeArena arena;
  std::map<std::string, std::size_t> units;
  std::map<DeclId, std::size_t> declarations;
  std::map<BinderId, DeclId> binders;
  std::set<unsigned> global_symbols;
  std::set<std::tuple<unsigned, unsigned, unsigned>> ambiguous_aliases;
  for (const auto &library : libraries) {
    Image image;
    static_cast<BytecodeImage &>(image) =
        Loader().load_bytes({library.bytes.begin(), library.bytes.end()});
    require(write_interfaces(library.modules) ==
                write_interfaces(image.type_metadata.modules),
            "Conflicting public module interface");
    require(!image.type_metadata.link_units.empty(),
            "missing public link units; rebuild the library");
    std::sort(
        image.codes.begin(), image.codes.end(),
        [](const auto &a, const auto &b) { return a.code_id < b.code_id; });
    qualify(image);
    auto &m = image.type_metadata;
    Maps map;
    for (const auto &str : image.strings)
      map.strings.push_back(out.string(str));
    for (auto constant : image.consts) {
      if (constant.tag == ConstTag::String ||
          constant.tag == ConstTag::Symbol || constant.tag == ConstTag::Symbol)
        constant.payload = map.strings.at(std::get<unsigned>(constant.payload));
      map.constants.push_back(out.consts.size());
      out.consts.push_back(std::move(constant));
    }
    for (auto external : image.external_functions) {
      external.module_name_sid = map.strings.at(external.module_name_sid);
      external.symbol_name_sid = map.strings.at(external.symbol_name_sid);
      map.externs.push_back(out.external_functions.size());
      out.external_functions.push_back(std::move(external));
    }
    // DeviceCall operands index the artifact table, just as MakeClosure
    // operands index the code table. Preserve binaries without recompilation.
    for (const auto &kernel : image.device_kernels) {
      auto existing = std::find_if(
          out.device_kernels.begin(), out.device_kernels.end(),
          [&](const auto &item) { return item.name == kernel.name; });
      if (existing == out.device_kernels.end()) {
        map.devices.push_back(out.device_kernels.size());
        out.device_kernels.push_back(kernel);
      } else {
        bool same_abi = existing->target == kernel.target &&
                        existing->symbol == kernel.symbol &&
                        existing->block_size == kernel.block_size &&
                        existing->arguments.size() == kernel.arguments.size();
        for (std::size_t i = 0; same_abi && i < kernel.arguments.size(); ++i)
          same_abi =
              existing->arguments[i].kind == kernel.arguments[i].kind &&
              existing->arguments[i].direction == kernel.arguments[i].direction;
        require(same_abi &&
                    existing->artifact.empty() == kernel.artifact.empty(),
                "conflicting device kernel " + kernel.name);
        map.devices.push_back(existing - out.device_kernels.begin());
      }
    }
    map.codes.assign(image.codes.size(), k_invalid_index);
    map.globals.assign(image.globals.size(), k_invalid_index);
    map.layouts.assign(image.record_types.size(), k_invalid_index);
    std::vector<bool> fresh;
    for (const auto &unit : m.link_units) {
      auto found = units.find(unit.name);
      const bool added = found == units.end();
      fresh.push_back(added);
      if (added) {
        LinkUnit target;
        target.name = unit.name;
        target.digest = unit.digest;
        for (auto id : unit.codes) {
          map.codes.at(id) = out.next_code++;
          target.codes.push_back(map.codes[id]);
        }
        for (auto id : unit.globals) {
          map.globals.at(id) = out.globals.size();
          target.globals.push_back(out.globals.size());
          out.globals.push_back({});
        }
        for (auto id : unit.layouts) {
          map.layouts.at(id) = out.record_types.size();
          target.layouts.push_back(out.record_types.size());
          out.record_types.push_back({});
        }
        target.initializer = map.codes.at(unit.initializer);
        units.emplace(unit.name, metadata.link_units.size());
        metadata.link_units.push_back(std::move(target));
      } else {
        const auto &target = metadata.link_units[found->second];
        require(target.digest == unit.digest,
                "Conflicting shared dependency input: " + unit.name +
                    "; rebuild dependencies");
        require(target.codes.size() == unit.codes.size() &&
                    target.globals.size() == unit.globals.size() &&
                    target.layouts.size() == unit.layouts.size(),
                "incompatible compiled module " + unit.name);
        for (std::size_t i = 0; i < unit.codes.size(); ++i)
          map.codes.at(unit.codes[i]) = target.codes[i];
        for (std::size_t i = 0; i < unit.globals.size(); ++i)
          map.globals.at(unit.globals[i]) = target.globals[i];
        for (std::size_t i = 0; i < unit.layouts.size(); ++i)
          map.layouts.at(unit.layouts[i]) = target.layouts[i];
        require(map.codes.at(unit.initializer) == target.initializer,
                "module initializer mismatch");
      }
    }
    // Build declaration and binder relocation from the existing external keys.
    TypeArena source;
    source.items().assign(m.types.begin(), m.types.end());
    std::vector<DeclarationReference> refs;
    for (const auto &d : m.declarations) {
      refs.push_back({d.id, d.key});
      source.reserve_decl(d.id);
      if (!d.key.empty())
        source.set_declaration_key(d.id, d.key);
    }
    // Check the relocated declaration graph before runtime method tables can
    // turn a coherence conflict into a lower-level dispatch collision.
    metadata.types.assign(arena.items().begin(), arena.items().end());
    check_coherence(metadata);
    for (const auto &b : m.binders) {
      const auto owner =
          std::find_if(m.declarations.begin(), m.declarations.end(),
                       [&](const auto &d) { return d.id == b.owner; });
      if (owner != m.declarations.end() && !owner->key.empty())
        source.set_binder_key(b.binder, owner->key + "/parameters");
    }
    const auto relocated = arena.import_graph(source, refs);
    auto imported_templates = core::read_templates(image.core_templates);
    core::relocate_templates(imported_templates, relocated.declarations);
    for (auto& value : imported_templates) {
      const auto old = std::find_if(templates.begin(), templates.end(), [&](const auto& t) { return t.owner == value.owner; });
      if (old == templates.end()) templates.push_back(std::move(value));
      else if (!core::same_template_definition(*old, value))
        throw std::runtime_error("Conflicting Core template definitions");
    }
    const auto type_id = [&](TypeId id) {
      return id < 0 ? id : relocated.types.at(id);
    };
    const auto decl_id = [&](DeclId id) {
      return id < 0 ? id : relocated.declarations.at(id);
    };
    const auto same_type = [&](TypeId left, TypeId right) {
      std::vector<std::pair<TypeId, TypeId>> pending{{left, right}};
      std::set<std::pair<TypeId, TypeId>> seen;
      while (!pending.empty()) {
        const auto pair = pending.back();
        pending.pop_back();
        if (pair.first == pair.second || !seen.insert(pair).second)
          continue;
        if (pair.first < 0 || pair.second < 0)
          return false;
        const auto &a = arena[pair.first];
        const auto &b = arena[pair.second];
        if (a.tag != b.tag || a.text != b.text ||
            a.declaration != b.declaration || a.binder != b.binder ||
            a.parameter_index != b.parameter_index ||
            a.children.size() != b.children.size())
          return false;
        for (std::size_t i = 0; i < a.children.size(); ++i)
          pending.push_back({a.children[i], b.children[i]});
      }
      return true;
    };
    for (auto d : m.declarations) {
      d.id = decl_id(d.id);
      d.owner = decl_id(d.owner);
      d.type = type_id(d.type);
      d.target = type_id(d.target);
      d.trait = type_id(d.trait);
      d.bound = type_id(d.bound);
      if (d.code_id != k_invalid_index)
        d.code_id = map.codes.at(d.code_id);
      const auto existing = declarations.find(d.id);
      if (existing == declarations.end()) {
        declarations[d.id] = metadata.declarations.size();
        metadata.declarations.push_back(std::move(d));
      } else {
        const auto &previous = metadata.declarations[existing->second];
        require(previous.kind == d.kind && previous.owner == d.owner &&
                    previous.name == d.name && previous.code_id == d.code_id &&
                    previous.parameter_index == d.parameter_index &&
                    previous.mutable_field == d.mutable_field &&
                    previous.mutable_parameter == d.mutable_parameter &&
                    same_type(previous.type, d.type) &&
                    same_type(previous.target, d.target) &&
                    same_type(previous.trait, d.trait) &&
                    same_type(previous.bound, d.bound),
                "conflicting public declaration " + d.key);
      }
    }
    for (const auto &b : m.binders) {
      const auto id = relocated.binders.at(b.binder);
      const auto owner = decl_id(b.owner);
      auto old = binders.emplace(id, owner);
      require(old.second || old.first->second == owner,
              "binder owner mismatch");
    }
    for (std::size_t u = 0; u < m.link_units.size(); ++u) {
      const auto &unit = m.link_units[u];
      if (fresh[u]) {
        for (auto id : unit.codes) {
          auto code = image.codes.at(id);
          code.code_id = map.codes[id];
          code.name_sid = map.strings.at(code.name_sid);
          if (code.qualname_sid != k_invalid_index)
            code.qualname_sid = map.strings.at(code.qualname_sid);
          for (auto &c : code.const_refs)
            c = map.constants.at(c);
          patch(code, map);
          out.codes.push_back(std::move(code));
          const auto *original = find_code_types(m, id);
          require(original, "missing code types");
          auto facts = *original;
          facts.code_id = map.codes[id];
          const auto move = [&](ValueType &v) { v.type = type_id(v.type); };
          for (auto &v : facts.params)
            move(v);
          move(facts.result);
          for (auto &v : facts.captures)
            move(v);
          for (auto &d : facts.definitions)
            move(d.value);
          for (auto &j : facts.joins)
            move(j.value);
          metadata.codes.push_back(std::move(facts));
        }
        for (auto id : unit.globals) {
          auto global = image.globals.at(id);
          global.name_sid = map.strings.at(global.name_sid);
          switch (global.init_kind) {
          case GlobalInitKind::Const:
            global.init_ref = map.constants.at(global.init_ref);
            break;
          case GlobalInitKind::CodeObject:
            global.init_ref = map.codes.at(global.init_ref);
            break;
          case GlobalInitKind::ExternalFunction:
            global.init_ref = map.externs.at(global.init_ref);
            break;
          default:
            break;
          }
          out.globals[map.globals[id]] = global;
        }
      }
      for (auto id : unit.layouts) {
        auto layout = image.record_types.at(id);
        layout.type_id = map.layouts[id];
        layout.name_sid = map.strings.at(layout.name_sid);
        for (auto &name : layout.field_name_sids)
          name = map.strings.at(name);
        for (auto &method : layout.method_table) {
          method.name_sid = map.strings.at(method.name_sid);
          method.code_id = map.codes.at(method.code_id);
        }
        auto &target = out.record_types[layout.type_id];
        if (fresh[u])
          target = std::move(layout);
        else {
          require(target.name_sid == layout.name_sid &&
                      target.field_name_sids == layout.field_name_sids,
                  "layout mismatch");
          for (const auto &method : layout.method_table) {
            const auto alias = std::make_tuple(layout.type_id, method.name_sid,
                                               method.overload_key);
            if (ambiguous_aliases.count(alias))
              continue;
            auto old =
                std::find_if(target.method_table.begin(),
                             target.method_table.end(), [&](const auto &other) {
                               return other.name_sid == method.name_sid &&
                                      other.overload_key == method.overload_key;
                             });
            if (old == target.method_table.end())
              target.method_table.push_back(method);
            else if (old->code_id != method.code_id) {
              const auto qualified = [&](unsigned code) {
                for (const auto *entries :
                     {&target.method_table, &layout.method_table})
                  for (const auto &entry : *entries)
                    if (entry.code_id == code &&
                        out.strings.at(entry.name_sid)
                                .compare(0, 7, "@trait:") == 0)
                      return true;
                return false;
              };
              // Trait-qualified dispatch remains available. A concrete bare
              // alias becomes ambiguous under the checker's existing rules.
              require(
                  out.strings.at(method.name_sid).compare(0, 7, "@trait:") !=
                          0 &&
                      qualified(old->code_id) && qualified(method.code_id),
                  "method table conflict");
              target.method_table.erase(old);
              ambiguous_aliases.insert(alias);
            }
          }
        }
      }
    }
    for (auto symbol : m.symbols) {
      symbol.name_sid = map.strings.at(symbol.name_sid);
      symbol.global_slot = map.globals.at(symbol.global_slot);
      symbol.type = type_id(symbol.type);
      symbol.declaration = decl_id(symbol.declaration);
      if (symbol.code_id != k_invalid_index)
        symbol.code_id = map.codes.at(symbol.code_id);
      if (global_symbols.insert(symbol.global_slot).second) {
        metadata.symbols.push_back(symbol);
        out.global_types[symbol.global_slot] = {symbol.type, ValueForm::Value};
      }
    }
    for (auto module : m.modules) {
      auto existing = std::find_if(
          metadata.modules.begin(), metadata.modules.end(),
          [&](const auto &item) { return item.name == module.name; });
      if (existing == metadata.modules.end())
        metadata.modules.push_back(std::move(module));
      else
        require(write_interfaces({*existing}) == write_interfaces({module}),
                "conflicting module interface " + module.name);
    }
  }
  metadata.types.assign(arena.items().begin(), arena.items().end());
  for (const auto &b : binders)
    metadata.binders.push_back({b.first, b.second});
  out.type_nodes = &arena.items();
  Function entry(out);
  entry.result_type.type = 6;
  for (const auto &unit : metadata.link_units) {
    const auto closure = entry.reg();
    entry.emit(bytecode::Op::MakeClosure,
               {closure, static_cast<int>(unit.initializer)});
    entry.call(closure, {});
  }
  entry.emit(bytecode::Op::Return, {entry.unit()});
  entry.finish(0, "<linked-entry>", 0, 0);
  out.entry.entry_code_id = 0;
  std::sort(out.codes.begin(), out.codes.end(),
            [](const auto &a, const auto &b) { return a.code_id < b.code_id; });
  for (auto &code : out.codes)
    if (code.qualname_sid == k_invalid_index)
      code.qualname_sid = code.name_sid;
  metadata.types.assign(arena.items().begin(), arena.items().end());
  out.core_templates = core::write_templates(templates);
  check_coherence(out.type_metadata);
  auto result = read_compiled_library(out.encode());
  for (const auto &library : libraries) {
    for (auto input : library.inputs) {
      const auto previous = std::find_if(
          result.inputs.begin(), result.inputs.end(),
          [&](const auto &other) { return other.path == input.path; });
      if (previous == result.inputs.end())
        result.inputs.push_back(std::move(input));
      else
        require(previous->source == input.source,
                "Conflicting shared dependency input: " + input.path);
    }
  }
  return result;
}
} // namespace mulang_frontend
