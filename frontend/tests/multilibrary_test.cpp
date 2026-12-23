// Exercise linking from compiled module IR, without dependency source files.
#include "../src/bytecode.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

#include "mulang_frontend/cache.hpp"
#include "mulang_frontend/codegen.hpp"
#include "mulang_vm/vm.hpp"
#include "mulang_vm/loader.hpp"

using namespace mulang_frontend;
namespace fs = std::filesystem;
namespace {
void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}
void write(const fs::path& path, const std::string& source) {
  std::ofstream output(path);
  output << source;
  require(output.good(), "write " + path.string());
}
std::string run(const CodegenResult& code) {
  require(code.ok(), "code generation: " + code.error);
  std::ostringstream output;
  auto* previous = std::cout.rdbuf(output.rdbuf());
  try { mulang_vm::VM vm; vm.execute(mulang_vm::Loader().load_bytes({code.bytes.begin(), code.bytes.end()})); }
  catch (...) { std::cout.rdbuf(previous); throw; }
  std::cout.rdbuf(previous);
  return output.str();
}
} // namespace
int main() {
  char temporary[] = "/tmp/mulang-multilib-XXXXXX";
  const char* directory = mkdtemp(temporary);
  if (!directory) return 1;
  const fs::path root(directory), sources = root / "sources";
  try {
    fs::create_directories(sources);
    const std::vector<std::string> roots{sources.string()};
    write(sources / "shared.ms", R"(
module shared;
print(100);
export record Item { var value:Int }
export var total:Int=0;
export def bump(x:Int):Int { total=total+x; return total; }
export def identity[T](x:T):T { return x; }
export def make():Unit->Int { var n=40; def next(u:Unit):Int { n+=1; return n; } return next; }
export val closure=make();
)");
    write(sources / "left.ms", R"(
module left;
import shared as s;
from shared import Item;
print(200);
export record Same { value:Int }
export trait Read { def read(self:Self):Int; }
implement Read for Same { def read(self:Self):Int { return self.value+10; } }
implement Read for Item { def read(self:Self):Int { return self.value+100; } }
export data Mode=Fast|Slow;
export def mode():Mode { return Fast(); }
export val initial=s.bump(1);
export def call():Int { return s.bump(10); }
export def capture():Int { return s.closure(unit); }
)");
    write(sources / "right.ms", R"(
module right;
import shared as s;
from shared import Item;
print(300);
export record Same { flag:Bool }
export trait Read { def read(self:Self):Int; }
implement Read for Same { def read(self:Self):Int { if (self.flag) { return 20; } else { return 0; } } }
implement Read for Item { def read(self:Self):Int { return self.value+200; } }
export data Mode=Fast|Slow;
export def mode():Mode { return Slow(); }
export val initial=s.bump(2);
export def call():Int { return s.bump(20); }
export def capture():Int { return s.closure(unit); }
)");
    const auto compile = [&](const std::string& name,
                             const std::vector<CompiledLibrary>& libraries = {}) {
      auto output = build_library("module", name, roots, libraries);
      require(output.ok(), name + " build: " + output.error);
      return read_compiled_library(output.bytes);
    };
    const auto shared = compile("shared");
    const auto left = compile("left");
    const auto right = compile("right");
    // Build another module using only the supplied dependency, not its source.
    fs::rename(sources / "shared.ms", sources / "shared.hidden");
    const auto supplied_right = compile("right", {shared});
    fs::rename(sources / "shared.hidden", sources / "shared.ms");
    auto bad_interface = right;
    for (auto& module : bad_interface.modules)
      if (module.name == "shared") module.types.put("Forged", "Forged");
    bool interface_rejected = false;
    try { (void)combine_libraries({left, bad_interface}); }
    catch (const std::exception& e) {
      interface_rejected = std::string(e.what()).find("Conflicting public module interface") != std::string::npos;
    }
    require(interface_rejected, "shared dependency interfaces must agree");
    const auto public_only = [](const CompiledLibrary &library) {
      bytecode::Image image;
      static_cast<mulang_vm::BytecodeImage &>(image) =
          mulang_vm::Loader().load_bytes(
              {library.bytes.begin(), library.bytes.end()});
      image.compiler_metadata.clear();
      return read_compiled_library(image.encode());
    };
    const auto public_left = public_only(left),
               public_right = public_only(right);
    require(public_left.link_tree.root == 0 && public_right.link_tree.root == 0,
            "inputs have no private module IR");
    bytecode::Image mismatched_contract;
    static_cast<mulang_vm::BytecodeImage&>(mismatched_contract) = mulang_vm::Loader().load_bytes({public_right.bytes.begin(), public_right.bytes.end()});
    for (auto& declaration : mismatched_contract.type_metadata.declarations)
      if (declaration.kind == mulang_vm::DeclarationKind::Field && declaration.name == "value") { declaration.type = 4; break; }
    bool bad_contract_rejected = false;
    try { (void)combine_libraries({public_left, read_compiled_library(mismatched_contract.encode())}); }
    catch (const std::exception& e) { bad_contract_rejected = std::string(e.what()).find("conflicting public declaration") != std::string::npos; }
    require(bad_contract_rejected, "same dependency identity with contradictory field types is rejected");
    const auto merged =
        combine_libraries({public_left, public_right, public_left});
    require(merged.modules.size() == 3, "shared module interface is unique");
    require(merged.inputs.empty() && merged.link_tree.root == 0,
            "binary linking needs neither sources nor module IR");
    auto merged_image = mulang_vm::Loader().load_bytes(
        {merged.bytes.begin(), merged.bytes.end()});
    require(merged_image.type_metadata.link_units.size() == 3,
            "shared dependency units are unique");
    const auto instructions_without_relocations = [](auto bytes) {
      for (const auto &instruction : mulang_vm::instruction_shapes(bytes)) {
        const auto pc = instruction.pc;
        int offset = 0, width = 0;
        switch (static_cast<mulang_vm::Opcode>(bytes[pc])) {
        case mulang_vm::Opcode::LoadGlobal:
          offset = 3;
          width = 2;
          break;
        case mulang_vm::Opcode::StoreGlobal:
          offset = 1;
          width = 2;
          break;
        case mulang_vm::Opcode::MakeClosure:
        case mulang_vm::Opcode::MakeRecord:
          offset = 3;
          width = 4;
          break;
        case mulang_vm::Opcode::TestType:
          if (bytes[pc + 5] ==
              static_cast<unsigned>(mulang_vm::RuntimeTypeKind::Record)) {
            offset = 6;
            width = 4;
          }
          break;
        case mulang_vm::Opcode::BindMethod:
          offset = 5;
          width = 4;
          break;
        default:
          break;
        }
        for (int i = 0; i < width; ++i)
          bytes[pc + offset + i] = 0;
      }
      return bytes;
    };
    for (const auto *input : {&public_left, &public_right}) {
      const auto before = mulang_vm::Loader().load_bytes(
          {input->bytes.begin(), input->bytes.end()});
      for (const auto &unit : before.type_metadata.link_units) {
        const auto after =
            std::find_if(merged_image.type_metadata.link_units.begin(),
                         merged_image.type_metadata.link_units.end(),
                         [&](const auto &u) { return u.name == unit.name; });
        require(after != merged_image.type_metadata.link_units.end() &&
                    after->codes.size() == unit.codes.size(),
                "unit code ownership survives linking");
        for (std::size_t i = 0; i < unit.codes.size(); ++i) {
          const auto from = std::find_if(
              before.codes.begin(), before.codes.end(),
              [&](const auto &c) { return c.code_id == unit.codes[i]; });
          const auto to = std::find_if(
              merged_image.codes.begin(), merged_image.codes.end(),
              [&](const auto &c) { return c.code_id == after->codes[i]; });
          require(from != before.codes.end() &&
                      to != merged_image.codes.end() &&
                      instructions_without_relocations(from->instructions) ==
                          instructions_without_relocations(to->instructions),
                  "compiled bodies are copied, not regenerated");
        }
      }
    }

    const auto duplicate = combine_libraries({left, left, supplied_right});
    require(duplicate.modules.size() == 3, "repeated library does not duplicate modules");
    // Changes to a shared input are a conflict, never an ABI compatibility path.
    write(sources / "shared.ms", R"(
module shared;
print(999);
export record Item { var value:Int }
export var total:Int=0;
export def bump(x:Int):Int { total=total+x; return total; }
export def identity[T](x:T):T { return x; }
export def make():Unit->Int { var n=40; def next(u:Unit):Int { n+=1; return n; } return next; }
export val closure=make();
)");
    const auto changed_right = compile("right");
    bool rejected = false;
    try { (void)combine_libraries({left, changed_right}); }
    catch (const std::exception& e) {
      rejected = std::string(e.what()).find("Conflicting shared") != std::string::npos;
    }
    require(rejected, "conflicting shared sources require rebuilding dependents");
    fs::rename(sources, root / "unavailable");
    write(root / "consumer.ms", R"(
import left as l;
import right as r;
import shared as s;
val a=l.Same(5); val b=r.Same(true);
val item=s.Item(7); item.value=9;
print(a.value); print(b.flag); print(s.identity(item.value));
print(l.initial); print(r.initial); print(l.call()); print(r.call());
print(l.capture()); print(r.capture()); print("Same");
val left_reader:l.Read=a; val right_reader:r.Read=b;
print(left_reader.read()); print(right_reader.read());
val left_item:l.Read=item; val right_item:r.Read=item;
print(left_item.read()); print(right_item.read());
print(match l.mode() { case l.Fast => 1; case l.Slow => 2; });
print(match r.mode() { case r.Fast => 3; case r.Slow => 4; });
)");
    const auto execute = [&](const CompiledLibrary& library) {
      auto linked = link_with_modules("file", (root / "consumer.ms").string(), {},
                                     library.modules);
      require(linked.ok(), "source-free consumer linking: " + linked.tree.error.message);
      auto checked = check_with_base(std::move(linked.tree), library.checker);
      require(checked.ok(), "consumer checking: " + checked.error);
      return run(generate_with_library(std::move(checked), library));
    };
    const std::string expected = "100\n200\n300\n5\ntrue\n9\n1\n3\n13\n33\n41\n"
                                 "42\nSame\n15\n20\n109\n209\n1\n4\n";
    require(execute(merged) == expected, "diamond executes shared initialization and state once");
    require(execute(combine_libraries({public_left, public_right})) == expected,
            "public binary link succeeds after sources are removed");
    auto public_image = mulang_vm::Loader().load_bytes({merged.bytes.begin(), merged.bytes.end()});
    public_image.compiler_metadata.clear();
    bytecode::Image public_writer;
    static_cast<mulang_vm::BytecodeImage&>(public_writer) = std::move(public_image);
    const auto public_library = read_compiled_library(public_writer.encode());
    require(execute(public_library) == expected, "source-free modules, globals, generic functions and methods import from public contracts");
    require(execute(duplicate) == expected, "repeated library executes once");
    // The public binary remains linkable without recovering module IR.
    const auto roundtrip = read_compiled_library(merged.bytes);
    require(
        execute(combine_libraries({roundtrip, public_left})) == expected,
        "relink merged libraries without source or duplicate initialization");
    const auto reverse = combine_libraries({public_right, public_left});
    require(execute(reverse) == "100\n300\n200\n5\ntrue\n9\n3\n2\n13\n33\n41\n4"
                                "2\nSame\n15\n20\n109\n209\n1\n4\n",
            "module initialization follows dependency and input order");
    for (const auto &invalid :
         {"val x:l.Same=r.Same(true);", "val x:l.Mode=r.mode();",
          "val x:l.Read=r.Same(true);",
          "import shared as s;val x=s.Item(1);x.read();"}) {
      write(root / "consumer.ms", std::string("import left as l; import right as r;") + invalid);
      auto linked = link_with_modules("file", (root / "consumer.ms").string(), {}, merged.modules);
      require(linked.ok(), "negative consumer linking: " + linked.tree.error.message);
      const auto checked = check_with_base(std::move(linked.tree), merged.checker);
      require(!checked.ok(), "independent nominal/trait identities must reject: " + std::string(invalid));
    }
    const auto empty = generate_library(check(parse("")), {});
    require(empty.ok(), "empty library producer: " + empty.error);
    const auto empty_public = public_only(read_compiled_library(empty.bytes));
    require(combine_libraries({empty_public, empty_public})
                .checker.globals.items()
                .empty(),
            "empty public libraries link and deduplicate");
    fs::remove_all(root);
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\nArtifacts: " << root << '\n';
    return 1;
  }
}
