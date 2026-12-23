#include <iostream>
#include <algorithm>
#include <string>
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include "../src/snapshot.hpp"
#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_frontend/linker.hpp"
#include "mulang_frontend/codegen.hpp"

using namespace mulang_frontend;

const CheckedDeclaration* declaration(const CheckResult& checked, Tag kind,
                                      const std::string& name) {
  for (const auto& d : checked.declarations)
    if (d.kind == kind && d.name == name) return &d;
  return nullptr;
}

void module_identity_tests() {
  char path[] = "/tmp/mulang-declarations-XXXXXX";
  if (!mkdtemp(path)) throw std::runtime_error("mkdtemp failed");
  struct Cleanup {
    std::filesystem::path path;
    ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); }
  } cleanup{path};
  const auto write = [&](const std::string& name, const std::string& source) {
    std::ofstream(std::string(path) + "/" + name) << source;
  };
  const std::string alpha_source =
                   "module alpha; export record Box[T] { value:T }"
                   "export def id[T](x:T):T{return x;}"
                   "export enum Mode=Fast|Precise;"
                   "export data Option[T]=None|Some{value:T};"
                   "export trait Read {def read(self:Self):Int;}"
                   "export def make(n:Int):Int->Int{return $x:Int=>x+n;}";
  write("alpha.ms", alpha_source);
  write("beta.ms", "module beta; export record Box[T] { value:T }");
  write("entry.ms", "module entry; import beta as b; import alpha as a;"
                    "val x=a.Box(1);val y=b.Box(true);val z=x.value;");
  write("alias.ms", "module alias; import alpha as renamed;"
                    "val x=renamed.Box(2);val v=x.value;");
  const auto linked_check = [&](const std::string& name) {
    auto checked = check(link("module", name, {path}).tree);
    if (!checked.ok()) throw std::runtime_error(checked.error);
    return checked;
  };
  const auto producer = linked_check("alpha");
  const auto entry = linked_check("entry");
  const auto alias = linked_check("alias");
  const auto* original = declaration(producer, Tag::SRecordDef, "Box");
  const auto* a = declaration(entry, Tag::SRecordDef, "__mod_alpha__Box");
  const auto* b = declaration(entry, Tag::SRecordDef, "__mod_beta__Box");
  const auto* renamed = declaration(alias, Tag::SRecordDef, "__mod_alpha__Box");
  if (!original || !a || !b || !renamed || original->key.empty() ||
      original->key != a->key || a->key != renamed->key || a->key == b->key ||
      a->id == b->id) {
    throw std::runtime_error("module/alias declaration keys are not stable");
  }
  bool saw_field = false;
  for (const auto& d : entry.declarations) {
    if (d.kind != Tag::Field || d.owner != a->id) continue;
    saw_field = true;
    bool stable_field = false;
    for (const auto& field : producer.declarations)
      if (field.owner == original->id && field.kind == Tag::Field)
        stable_field = !d.key.empty() && d.key == field.key;
    if (!stable_field) throw std::runtime_error("field key changed across graphs");
  }
  if (!saw_field) throw std::runtime_error("record fields have no declarations");
  for (const auto kind : {Tag::SVariantDef, Tag::SEnumDef, Tag::STraitDef,
                          Tag::Constructor, Tag::MethodSig}) {
    bool saw_member = false;
    for (const auto& d : producer.declarations) {
      if (d.kind != kind) continue;
      saw_member = true;
      bool stable = false;
      for (const auto& other : entry.declarations)
        if (other.kind == kind && !other.key.empty() && other.key == d.key)
          stable = true;
      if (!stable) throw std::runtime_error("nominal/member key changed across graphs: " + d.name + " " + d.key);
    }
    if (!saw_member) throw std::runtime_error("missing nominal/member declaration");
  }
  write("bad.ms", "module bad; import alpha as a; import beta as b;"
                  "var x=a.Box(1);x=b.Box(2);");
  if (check(link("module", "bad", {path}).tree).ok())
    throw std::runtime_error("same-spelled imported records are interchangeable");
  const auto restored = read_checker_base(write_checker_base(entry.base));
  if (restored.binder_declarations != entry.binder_declarations)
    throw std::runtime_error("checkpoint lost binder owner associations");
  auto importing = restored.types;
  TypeArena foreign;
  const auto foreign_type = foreign.nominal(TypeTag::Record, "Foreign", {});
  const auto relocation = importing.import_graph(foreign);
  const auto imported_decl = importing[relocation.types[foreign_type]].declaration;
  for (const auto& d : restored.declarations)
    if (d.id == imported_decl)
      throw std::runtime_error("type import reused an existing member/function DeclId");
  const auto extension = check_with_base(parse("val extra=__mod_alpha__Box(3);"
                                               "val v=extra.value;"), restored);
  const auto* after = declaration(extension, Tag::SRecordDef, "__mod_alpha__Box");
  if (!extension.ok() || !after || after->id != a->id || after->key != a->key ||
      after->node == a->node)
    throw std::runtime_error("declaration identity did not survive AST relocation");
  for (const auto& binding : producer.binder_declarations) {
    bool owner_exists = false;
    for (const auto& d : producer.declarations)
      if (d.id == binding.second)
        owner_exists = d.kind == Tag::SRecordDef || d.kind == Tag::SGenericDef ||
                       d.kind == Tag::SVariantDef || d.kind == Tag::STraitDef;
    if (!owner_exists) throw std::runtime_error("binder lacks a declaration owner");
  }
  if (producer.binder_declarations.empty())
    throw std::runtime_error("generic binder owners were not recorded");
  const auto library = generate_library(producer, {});
  if (!library.ok()) throw std::runtime_error("declaration library: " + library.error);
  const auto library_base = read_compiled_library(library.bytes).checker;
  if (library_base.declarations.size() != producer.declarations.size() ||
      library_base.binder_declarations != producer.binder_declarations)
    throw std::runtime_error("MLBC lost its private declaration table");
  for (std::size_t i = 0; i < producer.declarations.size(); ++i) {
    const auto& before = producer.declarations[i];
    const auto& after = library_base.declarations[i];
    if (before.id != after.id || before.owner != after.owner || before.key != after.key)
      throw std::runtime_error("MLBC changed declaration identity");
  }
  // References survive source reordering; integers and stale binaries do not.
  auto reordered_source = alpha_source;
  reordered_source.replace(reordered_source.find("Mode=Fast|Precise"),
                           std::string("Mode=Fast|Precise").size(), "Mode=Precise|Fast");
  reordered_source.replace(reordered_source.find("module alpha;"),
                           std::string("module alpha;").size(),
                           "module alpha; export record Extra { value:Int }");
  write("alpha.ms", reordered_source);
  const auto reordered = linked_check("alpha");
  for (const auto& d : producer.declarations) {
    if (d.key.empty() || (d.kind != Tag::SRecordDef && d.kind != Tag::Field &&
        d.kind != Tag::Constructor && d.kind != Tag::SEnumDef)) continue;
    if (std::none_of(reordered.declarations.begin(), reordered.declarations.end(),
          [&](const CheckedDeclaration& other) { return other.key == d.key; }))
      throw std::runtime_error("external reference depends on declaration order: " + d.key);
  }
  for (const auto& module : {"first", "second"})
    write(std::string(module) + ".ms", "module " + std::string(module) +
          "; export record Same { value:Int }");
  const auto compile_independent = [&](const std::string& module) {
    auto generated = generate_library(linked_check(module), {});
    if (!generated.ok()) throw std::runtime_error(generated.error);
    return read_compiled_library(generated.bytes);
  };
  write("traitowners.ms", "module traitowners; "
        "record A { value:Int } record B { value:Int } "
        "trait Read { def read(self:Self):Int; } "
        "implement Read for A { def read(self:Self):Int { return self.value; } } "
        "implement Read for B { def read(self:Self):Int { return self.value; } }");
  const auto trait_library = compile_independent("traitowners");
  write("traitentry.ms", "module traitentry; import traitowners as renamed;");
  const auto imported_traits = linked_check("traitentry");
  const auto assert_impl_keys = [&](const auto& declarations) {
    int implementations = 0, methods = 0;
    for (const auto& d : trait_library.checker.declarations) {
      if (d.kind != Tag::STraitImplementDef && d.kind != Tag::Method) continue;
      if (d.key.empty()) throw std::runtime_error("trait implementation/member lacks external reference");
      const auto found = std::find_if(declarations.begin(), declarations.end(),
          [&](const auto& other) { return other.kind == d.kind && other.key == d.key; });
      if (found == declarations.end())
        throw std::runtime_error("trait implementation/member reference changed on import");
      if (d.kind == Tag::STraitImplementDef) ++implementations;
      else ++methods;
    }
    if (implementations != 2 || methods != 2)
      throw std::runtime_error("missing distinct trait targets/methods");
  };
  assert_impl_keys(imported_traits.declarations);
  // Reordering blocks and inserting unrelated declarations changes local IDs,
  // while target-specific references (including method parameter owners) persist.
  write("traitowners.ms", "module traitowners; record Extra { flag:Bool } "
        "record A { value:Int } record B { value:Int } "
        "trait Read { def read(self:Self):Int; } "
        "implement Read for B { def read(self:Self):Int { return self.value; } } "
        "implement Read for A { def read(self:Self):Int { return self.value; } }");
  const auto reordered_traits = compile_independent("traitowners");
  assert_impl_keys(reordered_traits.checker.declarations);
  std::vector<DeclarationReference> trait_references, reordered_references;
  for (const auto& d : trait_library.checker.declarations) trait_references.push_back({d.id, d.key});
  for (const auto& d : reordered_traits.checker.declarations) reordered_references.push_back({d.id, d.key});
  TypeArena trait_session;
  const auto before_traits = trait_session.import_graph(trait_library.checker.types, trait_references);
  const auto after_traits = trait_session.import_graph(reordered_traits.checker.types, reordered_references);
  for (const auto& d : trait_library.checker.declarations) {
    if (d.key.empty()) continue;
    const auto found = std::find_if(reordered_traits.checker.declarations.begin(),
        reordered_traits.checker.declarations.end(), [&](const auto& other) { return other.key == d.key; });
    if (found == reordered_traits.checker.declarations.end() ||
        before_traits.declarations.at(d.id) != after_traits.declarations.at(found->id))
      throw std::runtime_error("trait declaration relocation did not reuse its session identity");
  }
  write("generictrait.ms", "module generictrait; record Box[T] { value:T } "
        "trait Read { def read(self:Self):Int; } "
        "implement Read for Box[T] { def read(self:Self):Int { return 0; } }");
  const auto generic_trait = linked_check("generictrait");
  for (const auto& d : generic_trait.declarations)
    if ((d.kind == Tag::STraitImplementDef || d.kind == Tag::Method) && d.key.empty())
      throw std::runtime_error("generic trait application lacks an external reference");
  const std::string generic_impl_source =
      "module genericimpl; export record Box[T,N:Int,Shape:Int...] { value:T } "
      "trait Echo[A] { def echo(self:Self,x:A):A; } "
      "implement Echo[T] for Box[T,N:Int,Shape:Int...] { def echo(self:Self,x:T):T { return x; } } "
      "implement Box[T,N:Int,Shape:Int...] { def get(self:Self):T { return self.value; } "
      "def keep(self:Self,x:T):T { return x; } }";
  write("genericimpl.ms", generic_impl_source);
  const auto generic_before = compile_independent("genericimpl");
  write("genericimpl.ms",
      "module genericimpl; export record Box[Element,Count:Int,Dims:Int...] { value:Element } "
      "trait Echo[A] { def echo(self:Self,x:A):A; } "
      "implement Box[Element,Count:Int,Dims:Int...] { def keep(self:Self,x:Element):Element { return x; } } "
      "implement Echo[Element] for Box[Element,Count:Int,Dims:Int...] { def echo(self:Self,x:Element):Element { return x; } } "
      "implement Box[Element,Count:Int,Dims:Int...] { def get(self:Self):Element { return self.value; } }");
  const auto generic_after = compile_independent("genericimpl");
  for (const auto& d : generic_before.checker.declarations) {
    if (d.kind != Tag::SImplementDef && d.kind != Tag::STraitImplementDef && d.kind != Tag::Method &&
        d.kind != Tag::TypeParam && d.kind != Tag::IntParam && d.kind != Tag::IntPackParam) continue;
    if (d.key.empty() || std::none_of(generic_after.checker.declarations.begin(), generic_after.checker.declarations.end(),
        [&](const auto& after) { return after.kind == d.kind && after.key == d.key; }))
      throw std::runtime_error("generic/inherent reference changed on rename, split or reorder: " + d.key);
  }
  std::vector<DeclarationReference> generic_refs_before, generic_refs_after;
  for (const auto& d : generic_before.checker.declarations) generic_refs_before.push_back({d.id, d.key});
  for (const auto& d : generic_after.checker.declarations) generic_refs_after.push_back({d.id, d.key});
  TypeArena generic_session;
  const auto generic_map_before = generic_session.import_graph(generic_before.checker.types, generic_refs_before);
  const auto generic_map_after = generic_session.import_graph(generic_after.checker.types, generic_refs_after);
  for (const auto& d : generic_before.checker.declarations) {
    if (d.type < 0 || generic_before.checker.types[d.type].binder < 0) continue;
    const auto found = std::find_if(generic_after.checker.declarations.begin(), generic_after.checker.declarations.end(),
        [&](const auto& other) { return other.key == d.key; });
    if (found == generic_after.checker.declarations.end() || found->type < 0 ||
        generic_map_before.binders.at(generic_before.checker.types[d.type].binder) !=
        generic_map_after.binders.at(generic_after.checker.types[found->type].binder))
      throw std::runtime_error("generic binder identity changed across independent artifacts");
  }
  const auto first_library = compile_independent("first");
  const auto second_library = compile_independent("second");
  const auto references = [](const CompiledLibrary& compiled) {
    std::vector<DeclarationReference> result;
    for (const auto& d : compiled.checker.declarations)
      result.push_back({d.id, d.key});
    return result;
  };
  TypeArena session;
  session.nominal(TypeTag::Record, "Existing", {}, 0);
  const auto first_import = session.import_graph(first_library.checker.types,
                                                  references(first_library));
  const auto second_import = session.import_graph(second_library.checker.types,
                                                   references(second_library));
  for (const auto& first : first_import.declarations)
    for (const auto& second : second_import.declarations)
      if (first.second == second.second || first.second == 0 || second.second == 0)
        throw std::runtime_error("independent libraries merged unrelated declarations");
  const auto reread_first = compile_independent("first");
  const auto repeated = session.import_graph(reread_first.checker.types,
                                              references(reread_first));
  if (first_import.declarations != repeated.declarations)
    throw std::runtime_error("library reload changed its resolved declarations");

  auto renamed_source = alpha_source;
  const std::string record_source = "record Box[T] { value:T }";
  renamed_source.replace(renamed_source.find(record_source), record_source.size(),
                         "record Box[Element] { value:Element }");
  write("alpha.ms", renamed_source);
  const auto renamed_parameter = linked_check("alpha");
  const auto* renamed_box = declaration(renamed_parameter, Tag::SRecordDef, "Box");
  bool stable_parameter = false;
  for (const auto& before : producer.declarations) {
    if (before.kind != Tag::TypeParam || before.owner != original->id) continue;
    for (const auto& after : renamed_parameter.declarations)
      if (renamed_box && after.kind == Tag::TypeParam &&
          after.owner == renamed_box->id && after.name == "Element")
        stable_parameter = !before.key.empty() && before.key == after.key;
  }
  if (!stable_parameter)
    throw std::runtime_error("parameter key depends on its diagnostic spelling");
  auto corrupted = entry.base;
  corrupted.declarations.front().owner = corrupted.declarations.front().id;
  bool rejected = false;
  try { read_checker_base(write_checker_base(corrupted)); }
  catch (const std::runtime_error&) { rejected = true; }
  if (!rejected) throw std::runtime_error("checkpoint accepted a cyclic owner");
  corrupted = entry.base;
  for (std::size_t i = 0; i < corrupted.types.size(); ++i) {
    auto& type = corrupted.types[static_cast<TypeId>(i)];
    if (type.tag != TypeTag::Record || type.text != a->name) continue;
    for (const auto& field : entry.declarations)
      if (field.owner == a->id && field.kind == Tag::Field)
        type.declaration = field.id;
  }
  rejected = false;
  try { read_checker_base(write_checker_base(corrupted)); }
  catch (const std::runtime_error&) { rejected = true; }
  if (!rejected) throw std::runtime_error("checkpoint accepted field identity as a type");
}

int main() {
  try { module_identity_tests(); }
  catch (const std::exception& error) {
    std::cerr << "declaration identity tests: " << error.what() << "\n";
    return 1;
  }
  // Private checkpoints are disposable build artifacts, not an archival ABI.
  for (const auto* version : {"mulang-cpp-checker-v1",
                              "mulang-cpp-checker-v2-binders",
                              "mulang-cpp-checker-v3-identities",
                              "mulang-cpp-checker-v4-declarations",
                              "mulang-cpp-checker-v5-member-types",
                              "mulang-cpp-checker-v7-future"}) {
    snapshot::Writer old;
    old.text(version);
    bool rejected = false;
    try { read_checker_base(old.bytes); }
    catch (const std::runtime_error& error) {
      rejected = std::string(error.what()) ==
          "Unsupported checker checkpoint version; rebuild the compiled MLBC library";
    }
    if (!rejected) {
      std::cerr << "non-current checkpoint did not request a rebuild: "
                << version << "\n";
      return 1;
    }
  }
  CheckResult first = check(parse("record Box { value : Int }\nval base : Int = 1;\ndef add(a : Int, b : Int) : Int { return a + b; }\n"));
  if (!first.ok()) {
    std::cerr << "base check failed: " << first.error << "\n";
    return 1;
  }
  CheckResult second = check_with_base(
      parse("val box : Box = Box(base); val sum = add(base, 2);"), first.base);
  if (!second.ok()) {
    std::cerr << "base extension failed: " << second.error << "\n";
    return 1;
  }
  const int box = second.globals.find("box");
  const int sum = second.globals.find("sum");
  const int base = second.globals.find("base");
  if (box < 0 || sum < 0 || base < 0) {
    std::cerr << "missing inherited or new binding\n";
    return 1;
  }
  CheckResult third = check_with_base(parse("val other = Box(3);"), second.base);
  if (!third.ok() || third.globals.find("box") < 0 ||
      third.globals.find("other") < 0) {
    std::cerr << "second extension failed: " << third.error << "\n";
    return 1;
  }
  const CheckResult generic = check(parse(
      "def id[T](x : T) { val local = x; return local; }"));
  if (!generic.ok()) {
    std::cerr << "generic base failed: " << generic.error << "\n";
    return 1;
  }
  const CheckerBase restored = read_checker_base(write_checker_base(generic.base));
  const CheckResult extension = check_with_base(
      parse("val n : Int = id(1); val s : String = id(\"ok\");"), restored);
  if (!extension.ok()) {
    std::cerr << "inferred generic checkpoint failed: " << extension.error << "\n";
    return 1;
  }
  const CheckResult nominal = check(parse(
      "record Nominal { value : Int } val value = Nominal(1);"));
  if (!nominal.ok()) {
    std::cerr << "nominal checkpoint producer failed: " << nominal.error << "\n";
    return 1;
  }
  int nominal_decl = -1;
  for (const auto& type : nominal.types.items()) {
    if (type.tag == TypeTag::Record && type.text == "Nominal") {
      nominal_decl = type.declaration;
      break;
    }
  }
  const CheckerBase nominal_base =
      read_checker_base(write_checker_base(nominal.base));
  int restored_decl = -1;
  for (const auto& type : nominal_base.types.items()) {
    if (type.tag == TypeTag::Record && type.text == "Nominal") {
      restored_decl = type.declaration;
      break;
    }
  }
  if (nominal_decl < 0 || restored_decl != nominal_decl) {
    std::cerr << "checkpoint lost nominal declaration identity\n";
    return 1;
  }
  const auto repeated = check_with_base(parse(
      "def forward[T](x:T) { return id[T](x); } "
      "val text:String=forward(\"hello\"); val num:Int=forward(2);"), restored);
  if (!repeated.ok()) {
    std::cerr << "binder remapping failed: " << repeated.error << "\n";
    return 1;
  }
  int old_binder = -1, new_binder = -1;
  for (const auto& t : generic.types.items())
    if (t.tag == TypeTag::TypeParam && t.text == "T") old_binder = t.binder;
  for (const auto& t : repeated.types.items())
    if (t.tag == TypeTag::TypeParam && t.text == "T" && t.binder != old_binder)
      new_binder = t.binder;
  if (old_binder < 0 || new_binder < 0 || old_binder == new_binder) {
    std::cerr << "checkpoint/new declarations reused a binder\n";
    return 1;
  }
  const auto again = read_checker_base(write_checker_base(repeated.base));
  const auto third_generic = check_with_base(parse(
      "def twice[T](x:T):T { return forward[T](id[T](x)); } "
      "val result:Int=twice(3);"), again);
  if (!third_generic.ok()) {
    std::cerr << "second binder checkpoint failed: " << third_generic.error << "\n";
    return 1;
  }
  const auto bounded =
      check(parse("enum E=A|B; def take[T:E]():Bool { return T==A; } "
                  "def forward[U:E]():Bool { return take[U](); }"));
  if (!bounded.ok() ||
      !check_with_base(parse("val e:Bool=forward[A]();"),
                       read_checker_base(write_checker_base(bounded.base)))
           .ok() ||
      check_with_base(parse("forward[Int]();"),
                      read_checker_base(write_checker_base(bounded.base)))
          .ok()) {
    std::cerr << "parameter bounds were lost across checkpoint\n";
    return 1;
  }
  const CheckResult alias = check(parse(
      "type Value = Int; record R { x : Value } val r = R(1);"));
  const CheckerBase alias_base = read_checker_base(write_checker_base(alias.base));
  const CheckResult invalid = check_with_base(
      parse("type Value = String; match r { case R { x } => print(x); }"),
      alias_base);
  if (invalid.ok() || invalid.error.find("changes an existing nominal type") ==
                          std::string::npos) {
    std::cerr << "alias checkpoint lost nominal identity: " << invalid.error << "\n";
    return 1;
  }
  std::cout << "base extension tests: all checks passed\n";
  return 0;
}
