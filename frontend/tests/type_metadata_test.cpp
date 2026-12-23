#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include "../src/bytecode.hpp"
#include "../src/fingerprint.hpp"
#include "mulang_aot/aot.hpp"
#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include "mulang_vm/vm.hpp"

namespace {
void set_u16(std::string& bytes, std::size_t offset, std::uint16_t value) {
  bytes.at(offset) = static_cast<char>(value);
  bytes.at(offset + 1) = static_cast<char>(value >> 8);
}
using namespace mulang_frontend;
using namespace mulang_vm;
void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}
BytecodeImage load(const std::string& bytes) {
  return Loader().load_bytes({bytes.begin(), bytes.end()});
}
CodegenResult compile(const std::string& source) {
  auto checked = check(parse(source));
  require(checked.ok(), "checker: " + checked.error);
  auto result = generate(std::move(checked));
  require(result.ok(), "codegen: " + result.error);
  return result;
}
std::string encode(BytecodeImage image) {
  bytecode::Image out;
  static_cast<BytecodeImage&>(out) = std::move(image);
  out.minor = out.type_metadata.present ? 5 : 4;
  return out.encode();
}
template <class F>
void rejects(F f, const std::string& name) {
  bool rejected = false;
  try {
    f();
  } catch (const std::exception&) {
    rejected = true;
  }
  require(rejected, "accepted invalid metadata: " + name);
}
void rejects_image(const std::string& bytes, const std::string& diagnostic,
                   const std::string& name) {
  try {
    load(bytes);
  } catch (const LoadError& error) {
    require(error.what() == diagnostic,
            name + ": expected '" + diagnostic + "', got '" + error.what() + "'");
    return;
  }
  throw std::runtime_error("accepted invalid image: " + name);
}
std::string signed_library(BytecodeImage image) {
  image.compiler_metadata.replace(8, 64, 64, '0');
  const auto digest = fingerprint(encode(image));
  image.compiler_metadata.replace(8, 64, digest);
  return encode(image);
}

}  // namespace
void production_coverage() {
  struct Case {
    const char *name;
    const char *source;
    bool concrete;
  };
  const Case cases[] = {
      {"ordinary and branches", R"(
      def add(x:Int,y:Int):Int{return x+y;}
      var n=0; while(n<3){n+=1;}
      def choose(c:Bool):Int { if(c){return 1;} else{return 2;} } print(add(n,choose(true)));
    )",
       true},
      {"closures, cells and nested recursion", R"(
      def make(x:Int):Int->Int { var n=x; def step(d:Int):Int{n+=d;return n;}return step; }
      val f=make(1); print(f(2)); val zero=$()=>3;print(zero());
    )",
       true},
      {"constructors, patterns and tuple destructuring", R"(
      data Option = None | Some { value:Tuple[Int,String] };
      val make=Some; val x=make((2,"hi"));
      match(x){case Some{value=(n,text)}=>{print(n);print(text);} case None=>{print(0);}}
      val (a,b)=(1,2);print(a+b);
    )",
       true},
      {"methods and partial application", R"(
      record Adder { base:Int }
      implement Adder { def apply(self:Self,x:Int,y:Int):Int{return self.base+x+y;}
        def __add__(self:Self,x:Int):Int{return self.base+x;} }
      val adder=Adder(10);val f=adder(3);print(f(4));print(adder+2);
    )",
       true},
      {"callable fields and capture adapters", R"(
      record Fn { apply:Int->Int->Int }
      def add(x:Int,y:Int):Int{return x+y;}
      val f=Fn(add);val g=f.apply(2);print(g(3));
    )",
       true},
      {"trait dispatch", R"(
      trait Read { def get(self:Self):Int; }
      record Box { value:Int }
      implement Read for Box { def get(self:Self):Int{return self.value;} }
      def read(x:Read):Int{return x.get();} print(read(Box(3)));
    )",
       true},
      {"erased generic and generic captures", R"(
      def id[T](x:T):T{return x;}
      def keep[T](x:T):Int->T { return $n:Int=>x; }
      print(id[Int](2));val f=keep[String]("hi");print(f(0));
    )",
       false},
  };
  bool captured_cell = false, generic_incomplete = false;
  for (const auto &test : cases) {
    CodegenResult generated;
    try {
      generated = compile(test.source);
    } catch (const std::exception &e) {
      throw std::runtime_error(std::string(test.name) + ": " + e.what());
    }
    const auto image = load(generated.bytes);
    for (const auto &code : image.type_metadata.codes) {
      const auto assert_type = [&](const ValueType &value) {
        require(value.type > 0, std::string(test.name) + ": absent value type");
        (void)image.type_metadata.types.at(value.type);
      };
      assert_type(code.result);
      for (const auto &p : code.params)
        assert_type(p);
      for (const auto &c : code.captures) {
        assert_type(c);
        captured_cell |= c.form == ValueForm::Cell;
      }
      for (const auto &d : code.definitions)
        assert_type(d.value);
      for (const auto &j : code.joins)
        assert_type(j.value);
      if (test.concrete)
        require(code.complete,
                std::string(test.name) + ": concrete code must be complete");
      else
        generic_incomplete |= !code.complete;
    }
  }
  require(captured_cell, "coverage matrix includes captured mutable cells");
  require(generic_incomplete,
          "symbolic generic code retains its incomplete concrete flag");
  bool missing_reported = false;
  try {
    mulang_frontend::TypeArena arena;
    bytecode::Image image;
    image.type_nodes = &arena.items();
    bytecode::Function fn(image, 0);
    fn.result_type = {6, ValueForm::Value};
    const auto cell = fn.reg();
    fn.emit(bytecode::Op::AllocCell, {cell});
    fn.emit(bytecode::Op::Return, {fn.unit()});
    fn.finish(0, "broken", 0, 0);
  } catch (const std::exception& e) {
    missing_reported = std::string(e.what()).find(
        "Internal CodeTypes producer error: missing definition pc=0 reg=0 in broken") != std::string::npos;
  }
  require(missing_reported, "producer must diagnose the missing definition even when complete=false");

}

int main() {
  try {
    production_coverage();
    struct Temporary {
      std::filesystem::path path;
      Temporary() {
        auto pattern =
            (std::filesystem::temp_directory_path() / "mulang-types-XXXXXX")
                .string();
        std::vector<char> name(pattern.begin(), pattern.end());
        name.push_back(0);
        if (!mkdtemp(name.data())) throw std::runtime_error("mkdtemp failed");
        path = name.data();
      }
      ~Temporary() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
      }
    } temporary;
    std::string source = "def f0(b : Bool) : Unit { print(b); return unit; }\n";
    for (int i = 1; i <= 40; ++i)
      source += "def f" + std::to_string(i) + "(b : Bool) : Unit { f" +
                std::to_string(i - 1) + "(b); return unit; }\n";
    source += "f40(true);\n";
    auto generated = compile(source);
    auto image = load(generated.bytes);
    require(image.header.minor_version == 5 && image.type_metadata.present,
            "public type sections/version");
    require(image.type_metadata.schema_version == 8 &&
                !image.type_metadata.declarations.empty(),
            "schema-8 public declaration/link table");
    const auto f0 = std::find_if(image.type_metadata.symbols.begin(),
        image.type_metadata.symbols.end(), [&](const auto& s) {
          return image.strings[s.name_sid] == "f0";
        });
    require(f0 != image.type_metadata.symbols.end() && f0->declaration >= 0,
            "global function references its public declaration");
    for (const auto& code : image.type_metadata.codes) {
      require(code.complete, "scalar code has incomplete types");
      require(code.result.type == 6, "Unit result retained");
      if (code.code_id == f0->code_id)
        require(code.params.size() == 1 && code.params[0].type == 4,
                "Bool parameter retained");
    }
    require(encode(load(encode(image))) == encode(image),
            "deterministic metadata round trip");
    for (const auto version : {1u, 2u, 3u, 4u, 5u, 6u}) {
      auto old_schema = generated.bytes;
      for (const auto& section : image.sections) {
        if (section.kind >= 11 && section.kind <= 13) {
          old_schema.at(section.offset) = static_cast<char>(version);
        }
      }
      rejects_image(old_schema,
                    "Invalid type metadata: unsupported schema version; rebuild the MLGB artifact",
                    "old schema requires regeneration");
    }
    const auto file = temporary.path / "program.s";
    mulang_aot::Options options;
    options.format = mulang_aot::OutputFormat::Asm;
    options.output = file.string();
    auto aot = mulang_aot::compile(generated.bytes, options);
    require(aot.ok, "deep Bool AOT: " + aot.error);
    require(aot.assembly.find("bl mlrt_print_bool") != std::string::npos &&
                aot.assembly.find("bl mlrt_print_i64") == std::string::npos,
            "Bool print helper selected from frontend types");
    std::filesystem::remove(file);

    auto closure = load(compile("def make(n : Int) : Int -> Int { return $x : "
                                "Int => x + n; } val f=make(10); print(f(1));")
                            .bytes);
    bool captured = false;
    for (const auto& code : closure.type_metadata.codes)
      if (!code.captures.empty()) {
        captured = true;
        require(code.params.size() == 1 && code.params[0].type == 1,
                "lambda parameter");
        require(code.result.type == 1 &&
                    code.captures[0] == ValueType{1, ValueForm::Cell},
                "ordered typed Cell capture");
        require(code.complete, "lambda types complete");
      }
    require(captured, "closure metadata generated");

    auto generic_checked = check(parse(
        "def id[T](x:T):T { return x; } "
        "def forward[T](x:T):T { return id[T](x); }"));
    require(generic_checked.ok(), "generic identity producer");
    auto generic_library = generate_library(generic_checked, {});
    require(generic_library.ok(), "generic typed library: " + generic_library.error);
    auto generic_image = load(generic_library.bytes);
    require(!generic_image.type_metadata.binders.empty(),
            "generic graph publishes binder declaration owners");
    int parameter_count = 0;
    for (std::size_t i = 0; i < generic_checked.types.size(); ++i) {
      const auto& before = generic_checked.types[static_cast<TypeId>(i)];
      const auto& after = generic_image.type_metadata.types.at(i);
      require(same_parameter_identity(before, after),
              "public graph preserves binder/ordinal");
      if (before.tag == TypeTag::TypeParam) {
        ++parameter_count;
        require(after.binder >= 0, "symbolic public parameter has identity");
      }
      if (mulang_vm::nominal_tag(before.tag))
        require(after.declaration >= 0,
                "nominal public type has declaration identity");
    }
    require(parameter_count == 2, "distinct generic declarations stay distinct");
    require(encode(load(encode(generic_image))) == encode(generic_image),
            "generic identity deterministic public round trip");
    auto imported_generic = read_compiled_library(generic_library.bytes);
    auto generic_consumer = check_with_base(parse(
        "def relay[T](x:T):T { return forward[T](x); } "
        "val n:Int=relay(7); val s:String=relay(\"hello\");"),
        imported_generic.checker);
    require(generic_consumer.ok(), "public/checkpoint identity import: " +
                                      generic_consumer.error);
    auto consumer_code = generate_with_library(std::move(generic_consumer),
                                               imported_generic);
    require(consumer_code.ok(), "imported generic lowering: " + consumer_code.error);
    require(load(consumer_code.bytes).type_metadata.present,
            "imported generic schema-3 output loads");
    auto nominal_library = generate_library(check(parse(
        "record Box { value:Int } val box=Box(7);")), {});
    require(nominal_library.ok(), "nominal library identity producer");
    auto nominal_import = read_compiled_library(nominal_library.bytes);
    auto nominal_consumer = check_with_base(
        parse("val imported=Box(8); val value=imported.value;"),
        nominal_import.checker);
    require(nominal_consumer.ok(), "nominal member identity import: " +
                                      nominal_consumer.error);
    auto nominal_linked = generate_with_library(std::move(nominal_consumer),
                                                nominal_import);
    require(nominal_linked.ok(), "nominal member identity lowering: " +
                                      nominal_linked.error);
    const auto nominal_source_image = load(nominal_library.bytes);
    const auto nominal_linked_image = load(nominal_linked.bytes);
    for (const auto& source_decl : nominal_source_image.type_metadata.declarations) {
      if (source_decl.kind != mulang_vm::DeclarationKind::Field) continue;
      if (source_decl.key.empty()) continue;
      const auto imported_decl = std::find_if(
          nominal_linked_image.type_metadata.declarations.begin(),
          nominal_linked_image.type_metadata.declarations.end(),
          [&](const auto& candidate) {
            return candidate.kind == source_decl.kind &&
                   candidate.key == source_decl.key;
          });
      require(imported_decl != nominal_linked_image.type_metadata.declarations.end(),
              "imported field keeps its stable declaration key: " + source_decl.key);
      require(imported_decl->id == source_decl.id,
              "imported field keeps its declaration identity (source=" +
                  std::to_string(source_decl.id) + ", imported=" +
                  std::to_string(imported_decl->id) + ", key=" + source_decl.key + ")");
    }
    auto conflicting = load(nominal_library.bytes);
    auto nominal_type = std::find_if(conflicting.type_metadata.types.begin(),
        conflicting.type_metadata.types.end(),
        [](const Type& t) { return t.tag == TypeTag::Record; });
    require(nominal_type != conflicting.type_metadata.types.end(),
            "nominal library has public declaration identity");
    const auto old_declaration = nominal_type->declaration;
    const auto new_declaration = old_declaration + 100;
    for (auto& type : conflicting.type_metadata.types)
      if (type.declaration == old_declaration) type.declaration = new_declaration;
    for (auto& d : conflicting.type_metadata.declarations) {
      if (d.id == old_declaration) d.id = new_declaration;
      if (d.owner == old_declaration) d.owner = new_declaration;
    }
    for (auto& b : conflicting.type_metadata.binders)
      if (b.owner == old_declaration) b.owner = new_declaration;
    for (auto& symbol : conflicting.type_metadata.symbols)
      if (symbol.declaration == old_declaration) symbol.declaration = new_declaration;
    // Re-sign the changed artifact: rejection must come from the semantic
    // public/checkpoint comparison, rather than an invalid digest.
    bool conflict_rejected = false;
    try { read_compiled_library(signed_library(conflicting)); }
    catch (const std::exception& error) {
      conflict_rejected = std::string(error.what()) ==
          "Library checkpoint/public type graph mismatch";
    }
    require(conflict_rejected,
            "valid checksum cannot hide conflicting public/private DeclId");
    auto conflicting_key = load(nominal_library.bytes);
    conflicting_key.type_metadata.declarations.front().key = "changed-public-key";
    conflict_rejected = false;
    try { read_compiled_library(signed_library(conflicting_key)); }
    catch (const std::exception& error) {
      conflict_rejected = std::string(error.what()) ==
          "Library checkpoint/public declaration table mismatch";
    }
    require(conflict_rejected,
            "valid public declaration table must still match the checkpoint");
    auto malformed_identity = generic_image;
    auto& parameter = *std::find_if(malformed_identity.type_metadata.types.begin(),
        malformed_identity.type_metadata.types.end(),
        [](const Type& t) { return t.tag == TypeTag::TypeParam; });
    parameter.parameter_index = -1;
    rejects([&] { load(encode(malformed_identity)); }, "half parameter identity");
    malformed_identity = generic_image;
    malformed_identity.type_metadata.types[1].binder = 0;
    malformed_identity.type_metadata.types[1].parameter_index = 0;
    rejects([&] { load(encode(malformed_identity)); }, "identity on primitive");
    auto mixed = generated.bytes;
    for (const auto& section : image.sections)
      if (section.kind == 13) mixed[section.offset] = 1;
    rejects_image(mixed,
                  "Invalid type metadata: unsupported schema version; rebuild the MLGB artifact",
                  "section schemas require regeneration");

    auto library = generate_library(check(parse(source)), {});
    require(library.ok(), "typed precompiled library: " + library.error);
    require(read_compiled_library(library.bytes).checker.globals.count() > 0,
            "frontend imports public symbols");
    auto record_library = generate_library(check(parse(
        "record Pair { var count:Int, enabled:Bool } "
        "record Group { pair:Pair, values:Array[Int] } "
        "def count(p:Pair):Int { return p.count; }")), {});
    require(record_library.ok(), "public record library producer: " + record_library.error);
    auto record_image = load(record_library.bytes);
    mulang_vm::ModuleInterface record_module;
    record_module.name = "recordlib";
    record_module.types.put("Pair", "Pair");
    record_module.ctors.put("Pair", "Pair");
    record_image.type_metadata.modules.push_back(record_module);
    for (const auto& d : record_image.type_metadata.declarations) {
      if (d.kind == mulang_vm::DeclarationKind::Field)
        require(d.type > 0, "public record fields publish their types");
    }
    auto missing_field = record_image;
    missing_field.compiler_metadata.clear();
    for (auto& d : missing_field.type_metadata.declarations)
      if (d.kind == mulang_vm::DeclarationKind::Field) d.type = -1;
    bool missing_rejected = false;
    try { (void)read_compiled_library(encode(missing_field)); }
    catch (const std::exception& e) {
      missing_rejected = std::string(e.what()).find("Missing public field type") != std::string::npos;
    }
    require(missing_rejected, "missing public field signature requires rebuild");
    auto invalid_field = record_image;
    invalid_field.compiler_metadata.clear();
    for (auto& d : invalid_field.type_metadata.declarations)
      if (d.kind == mulang_vm::DeclarationKind::Field)
        d.type = static_cast<TypeId>(invalid_field.type_metadata.types.size());
    bool invalid_rejected = false;
    try { (void)load(encode(invalid_field)); }
    catch (const std::exception& e) {
      invalid_rejected = std::string(e.what()).find("declaration type") != std::string::npos;
    }
    require(invalid_rejected, "public field type must belong to the type graph");
    auto conflicting_field = record_image;
    for (auto& d : conflicting_field.type_metadata.declarations)
      if (d.kind == mulang_vm::DeclarationKind::Field && d.name == "count")
        d.type = 4; // Bool, conflicting with the checkpoint's Int.
    bool field_conflict_rejected = false;
    try { (void)read_compiled_library(signed_library(std::move(conflicting_field))); }
    catch (const std::exception& e) {
      field_conflict_rejected = std::string(e.what()).find("checkpoint/public declaration table mismatch") != std::string::npos;
    }
    require(field_conflict_rejected, "public field type must agree with the checkpoint");
    record_image.compiler_metadata.clear();
    auto record_public = read_compiled_library(encode(record_image));
    for (std::size_t i = 0; i < record_image.type_metadata.types.size(); ++i) {
      const auto& before = record_image.type_metadata.types[i];
      const auto& after = record_public.checker.types[static_cast<TypeId>(i)];
      require(before.declaration == after.declaration,
              "public record retains its nominal declaration identity");
    }
    auto record_checked = check_with_base(parse(
        "record Local { text:String } "
        "val pair=Pair(7,true); pair.count = 9; print(count(pair)); print(pair.enabled); "
        "val group=Group(pair,[3,5]); print(group.pair.count); print(group.values[1]);"),
        record_public.checker);
    require(record_checked.ok(), "public record check: " + record_checked.error);
    require(!check_with_base(parse("Pair(true,7);"), record_public.checker).ok(),
            "public record constructor checks field types");
    require(!check_with_base(parse("val p=Pair(7,true); p.enabled=false;"),
                             record_public.checker).ok(),
            "public record preserves immutable fields");
    auto record_linked = generate_with_library(std::move(record_checked), record_public);
    require(record_linked.ok(), "public record lowering: " + record_linked.error);
    require(load(record_linked.bytes).record_types.size() == 3,
            "public record import reuses its runtime layout");
    {
      std::ostringstream output;
      auto* previous = std::cout.rdbuf(output.rdbuf());
      try {
        mulang_vm::VM vm;
        vm.execute(load(record_linked.bytes));
      } catch (...) {
        std::cout.rdbuf(previous);
        throw;
      }
      std::cout.rdbuf(previous);
      require(output.str() == "9\ntrue\n9\n5\n", "public record VM execution: " + output.str());
    }

    auto impl_library = generate_library(check(parse(R"(
record Box[T] { var value:T }
implement Box[T] {
  def get(self:Self):T { return self.value; }
  def set(self:Self, x:T):Unit { self.value=x; return unit; }
}
trait Echo[A] { def echo(self:Self, x:A):A; }
implement Echo[T] for Box[T] { def echo(self:Self, x:T):T { return x; } }
trait Other { def echo(self:Self, x:Int):Int; }
implement Other for Box[T] { def echo(self:Self, x:Int):Int { return x+100; } }
trait Explicit { def accept(self:Self, other:Explicit):Int; }
implement Explicit for Box[T] { def accept(self:Self, other:Explicit):Int { return 12; } }
trait Third { def echo(self:Self, var x:Int):Int; }
implement Third for Box[T] { def echo(self:Self, var x:Int):Int { x=x+200; return x; } }
data Option[T]=None|Some{value:T};
data Mode=Fast|Slow;
def identity[T : Int | Bool](x:T):T { return x; }
)")),
                                         {});
    require(impl_library.ok(), "implementation producer: " + impl_library.error);
    auto impl_image = load(impl_library.bytes);
    impl_image.compiler_metadata.clear();
    auto impl_public = read_compiled_library(encode(impl_image));
    const std::string impl_consumer = R"(
val box=Box(7); print(box.get()); box.set(8); print(box.get());
val echo:Echo[Int]=box; print(echo.echo(9));
val other:Other=box; print(other.echo(2));
val third:Third=box; print(third.echo(3));
val explicit:Explicit=box; print(explicit.accept(explicit));
val method=box.get; print(method());
val option:Option[Int]=Some(identity(10));
print(match option { case Some{value=x} => x; case None => 0; });
val mode:Mode=Fast(); print(match mode { case Fast => 11; case Slow => 0; });
)";
    auto imported_impl = check_with_base(parse(impl_consumer), impl_public.checker);
    require(imported_impl.ok(), "public impl checking: " + imported_impl.error);
    auto public_impl_code = generate_with_library(std::move(imported_impl), impl_public);
    require(public_impl_code.ok(), "public impl codegen: " + public_impl_code.error);
    {
      std::ostringstream output;
      auto* previous = std::cout.rdbuf(output.rdbuf());
      try { VM vm; vm.execute(load(public_impl_code.bytes)); }
      catch (...) { std::cout.rdbuf(previous); throw; }
      std::cout.rdbuf(previous);
      require(output.str() == "7\n8\n9\n102\n203\n12\n8\n10\n11\n", "public impl VM: " + output.str());
    }
    for (const auto& bad : {"val b=Box(1);b.set(true);", "identity[String](\"bad\");",
                            "val b=Box(1);val t:Echo[Bool]=b;", "Box(1).echo(3);", "identity[String](\"bad\");"})
      require(!check_with_base(parse(bad), impl_public.checker).ok(), "public contract rejects: " + std::string(bad));
    auto second_public = load(public_impl_code.bytes);
    second_public.compiler_metadata.clear();
    auto second_import = read_compiled_library(encode(second_public));
    auto second_checked = check_with_base(parse("val again=Box(true);print(again.get());"), second_import.checker);
    require(second_checked.ok(), "second public import: " + second_checked.error);
    require(generate_with_library(std::move(second_checked), second_import).ok(), "second public import lowers");
    auto bad_impl = impl_image;
    for (auto& d : bad_impl.type_metadata.declarations)
      if (d.kind == DeclarationKind::TraitImplementation) d.trait = 1;
    rejects([&] { load(encode(bad_impl)); }, "implementation trait application");
    bad_impl = impl_image;
    for (auto& d : bad_impl.type_metadata.declarations)
      if (d.kind == DeclarationKind::Implementation) d.target = 4;
    rejects([&] { load(encode(bad_impl)); }, "implementation target");
    bad_impl = impl_image;
    for (auto& d : bad_impl.type_metadata.declarations)
      if (d.kind == DeclarationKind::TypeParameter) { d.type = 1; break; }
    rejects([&] { load(encode(bad_impl)); }, "parameter kind/binder contract");
    bad_impl = impl_image;
    for (auto& d : bad_impl.type_metadata.declarations)
      if (d.kind == DeclarationKind::TypeParameter) { d.bound = 0; break; }
    rejects([&] { load(encode(bad_impl)); }, "unresolved generic bound");

    bad_impl = impl_image;
    for (auto& d : bad_impl.type_metadata.declarations)
      if (d.kind == DeclarationKind::Method) d.code_id = 999999;
    rejects([&] { load(encode(bad_impl)); }, "method runtime association");
    bad_impl = impl_image;
    for (auto& d : bad_impl.type_metadata.declarations)
      if (d.kind == DeclarationKind::Method) { d.code_id = impl_image.entry.entry_code_id; break; }
    rejects([&] { load(encode(bad_impl)); }, "method code points to a different valid function");

    auto bad_units = load(library.bytes);
    require(!bad_units.type_metadata.link_units.empty(),
            "producer publishes public link ownership");
    bad_units.type_metadata.link_units.push_back(
        bad_units.type_metadata.link_units.front());
    rejects([&] { load(encode(bad_units)); }, "duplicate link unit");
    bad_units = load(library.bytes);
    bad_units.type_metadata.link_units.front().codes.push_back(
        bad_units.entry.entry_code_id);
    rejects([&] { load(encode(bad_units)); },
            "dispatcher cannot belong to a source module");
    bad_units = load(library.bytes);
    bad_units.type_metadata.link_units.front().globals.clear();
    rejects([&] { load(encode(bad_units)); }, "unowned globals");
    bad_units = load(library.bytes);
    auto& owned_codes = bad_units.type_metadata.link_units.front().codes;
    const auto initializer = bad_units.type_metadata.link_units.front().initializer;
    const auto extra_code = std::find_if(owned_codes.begin(), owned_codes.end(), [&](auto c) { return c != initializer; });
    require(extra_code != owned_codes.end(), "noninitializer ownership fixture");
    owned_codes.erase(extra_code);
    rejects([&] { load(encode(bad_units)); }, "all executable code must be owned");

    bad_units = load(library.bytes);
    bad_units.type_metadata.link_units.front().initializer =
        bad_units.entry.entry_code_id;
    rejects([&] { load(encode(bad_units)); }, "initializer must be owned");
    auto standalone = load(library.bytes);
    standalone.compiler_metadata.clear();
    auto no_checkpoint = mulang_aot::compile(encode(standalone), options);
    require(no_checkpoint.ok,
            "AOT does not require a private checker checkpoint: " +
                no_checkpoint.error);
    auto public_library = read_compiled_library(encode(standalone));
    auto consumer =
        check_with_base(parse("def after(x:Int):Int{return x;} f40(false);"),
                        public_library.checker);
    require(consumer.ok(), "public-only frontend import: " + consumer.error);
    auto linked = generate_with_library(std::move(consumer), public_library);
    require(linked.ok(), "public-only code import: " + linked.error);
    const auto linked_image = load(linked.bytes);
    for (const auto& original : standalone.type_metadata.declarations)
      require(std::find(linked_image.type_metadata.declarations.begin(),
                        linked_image.type_metadata.declarations.end(), original) !=
                  linked_image.type_metadata.declarations.end(),
              "public-only import preserves existing declarations");
    const auto after = std::find_if(linked_image.type_metadata.declarations.begin(),
        linked_image.type_metadata.declarations.end(),
        [](const auto& d) { return d.name == "after"; });
    require(after != linked_image.type_metadata.declarations.end(),
            "consumer adds its source declaration");
    for (const auto& original : standalone.type_metadata.declarations)
      require(original.id != after->id, "consumer reserves imported declaration IDs");
    require(mulang_aot::compile(linked.bytes, options).ok,
            "public-only imported AOT call");
    require(!check_with_base(parse("f40(1);"), public_library.checker).ok(),
            "public-only Bool signature rejects Int");

    auto opaque = generate_library(check(parse(
        "record Empty {} def accept(x:Empty):Int { return 1; }")), {});
    require(opaque.ok(), "opaque nominal library producer");
    auto opaque_image = load(opaque.bytes);
    opaque_image.compiler_metadata.clear();
    auto opaque_public = read_compiled_library(encode(opaque_image));
    auto opaque_consumer = check_with_base(
        parse("accept(Empty());"), opaque_public.checker);
    require(opaque_consumer.ok(), "public-only empty record import: " +
                                      opaque_consumer.error);

    auto old = image;
    old.type_metadata = {};
    auto old_bytes = encode(old);
    require(!load(old_bytes).type_metadata.present, "old VM bytecode loads");
    // A legacy scalar image does not need the new sections, including at the
    // frozen AD compiler's 1.2 version. Merely relabelling it 1.5 is invalid.
    for (unsigned minor = 0; minor < 5; ++minor) {
      auto legacy = old_bytes;
      set_u16(legacy, 6, minor);
      require(!load(legacy).type_metadata.present,
              "legacy 1." + std::to_string(minor) + " loads without public types");
    }
    auto missing_types = old_bytes;
    set_u16(missing_types, 6, 5);
    rejects_image(missing_types,
                  "Invalid type metadata: missing public type sections",
                  "1.5 requires public types");
    for (const auto& bytes : {old_bytes, generated.bytes}) {
      for (std::uint16_t minor : {9, 256}) {
        auto future = bytes;
        set_u16(future, 6, minor);
        rejects_image(future, "Unsupported bytecode version", "future minor");
      }
      auto future = bytes;
      set_u16(future, 4, 2);
      rejects_image(future, "Unsupported bytecode version", "future major");
    }
    auto wrong_version = generated.bytes;
    set_u16(wrong_version, 6, 4);
    rejects_image(wrong_version,
                  "Invalid type metadata: partial sections or wrong file version",
                  "public types require 1.5");
    for (std::size_t i = 0; i < image.sections.size(); ++i) {
      if (image.sections[i].kind < 11 || image.sections[i].kind > 13) continue;
      auto partial = generated.bytes;
      // Hide one section under an unknown, optional kind, preserving all
      // offsets and the image size. Each of 11/12/13 is required independently.
      set_u16(partial, image.header.section_table_off + i * sizeof(SectionEntry),
              100);
      rejects_image(partial,
                    "Invalid type metadata: partial sections or wrong file version",
                    "missing public section " + std::to_string(image.sections[i].kind));
    }
    auto old_aot = mulang_aot::compile(old_bytes, options);
    require(!old_aot.ok && old_aot.error.find("frontend type metadata") !=
                               std::string::npos,
            "old AOT input explicitly rejected");
    const auto rejects_declarations = [&](const BytecodeImage& bad,
                                         const std::string& why) {
      rejects_image(encode(bad), "Invalid type metadata: " + why, why);
    };
    auto corrupt = image;
    corrupt.type_metadata.declarations[1].id = corrupt.type_metadata.declarations[0].id;
    rejects_declarations(corrupt, "declaration identity");
    corrupt = image;
    corrupt.type_metadata.declarations[0].owner = corrupt.type_metadata.declarations[1].id;
    rejects_declarations(corrupt, "cyclic declaration owners");
    corrupt = image;
    corrupt.type_metadata.declarations[0].key = "duplicate";
    corrupt.type_metadata.declarations[1].key = "duplicate";
    rejects_declarations(corrupt, "duplicate declaration key");
    corrupt = image;
    corrupt.type_metadata.declarations[3].owner = corrupt.type_metadata.declarations[0].id;
    rejects_declarations(corrupt, "declaration parameter slot");
    corrupt = image;
    corrupt.type_metadata.declarations[0].kind =
        static_cast<mulang_vm::DeclarationKind>(0xffffffffu);
    rejects_declarations(corrupt, "declaration kind");
    corrupt = image;
    corrupt.type_metadata.symbols.front().declaration = 1000000;
    rejects_declarations(corrupt, "symbol declaration reference");
    corrupt = generic_image;
    corrupt.type_metadata.binders.front().owner = 1000000;
    rejects_declarations(corrupt, "binder owner identity");
    corrupt = generic_image;
    corrupt.type_metadata.binders.clear();
    rejects_declarations(corrupt, "missing binder declaration");
    corrupt = generic_image;
    for (auto& d : corrupt.type_metadata.declarations) {
      if (d.kind == mulang_vm::DeclarationKind::TypeParameter) {
        d.kind = mulang_vm::DeclarationKind::ConstParameter;
        break;
      }
    }
    rejects_declarations(corrupt, "binder parameter declaration");
    corrupt = load(nominal_library.bytes);
    auto field = std::find_if(corrupt.type_metadata.declarations.begin(),
        corrupt.type_metadata.declarations.end(), [](const auto& d) {
          return d.kind == mulang_vm::DeclarationKind::Field;
        });
    require(field != corrupt.type_metadata.declarations.end(), "record field declaration");
    field->owner = 1000000;
    rejects_declarations(corrupt, "declaration owner reference");
    corrupt = image;
    corrupt.type_metadata.codes[0].params.push_back({4, ValueForm::Value});
    rejects([&] { load(encode(corrupt)); }, "parameter count");
    corrupt = image;
    corrupt.type_metadata.codes[0].definitions[0].pc = 2;
    rejects([&] { load(encode(corrupt)); }, "definition in operand bytes");
    corrupt = image;
    corrupt.type_metadata.codes[0].definitions[0].value.type = 1000000;
    rejects([&] { load(encode(corrupt)); }, "type reference");
    corrupt = image;
    corrupt.type_metadata.codes[0].definitions.pop_back();
    rejects([&] { load(encode(corrupt)); }, "missing definition");
    corrupt = image;
    corrupt.type_metadata.codes[0].result.type = 0;
    rejects([&] { load(encode(corrupt)); }, "unresolved complete signature");
    corrupt = image;
    corrupt.type_metadata.symbols[0].code_id = 1000000;
    rejects([&] { load(encode(corrupt)); }, "symbol/code mismatch");
    corrupt = image;
    corrupt.type_metadata.codes[0].complete = false;
    require(!mulang_aot::compile(encode(corrupt), options).ok,
            "incomplete code explicitly rejected by AOT");
    corrupt = image;
    corrupt.type_metadata.codes[1].params[0].type = 1;
    require(!mulang_aot::compile(encode(corrupt), options).ok,
            "contradictory parameter type rejected by AOT");
    auto schema = generated.bytes;
    for (const auto& section : image.sections)
      if (section.kind == 11) schema[section.offset] = 99;
    rejects_image(schema,
                  "Invalid type metadata: unsupported schema version; rebuild the MLGB artifact",
                  "unknown public schema");
    auto truncated = generated.bytes;
    truncated.pop_back();
    rejects([&] { load(truncated); }, "truncated image");
    std::cout << "PASS public type metadata\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
