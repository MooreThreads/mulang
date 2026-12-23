#include <iostream>
#include <sstream>
#include <stdexcept>

#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include "mulang_vm/vm.hpp"
using namespace mulang_frontend;
namespace {
void require(bool ok, const std::string& message) {
  if (!ok) throw std::runtime_error(message);
}
core::Module fixture() {
  auto checked = check(parse(R"(
record A{n:Int}record B{n:Int}
implement A{def foo(self:Self,b:Self):Int{return self.n+b.n;}def __eq__(self:Self,b:Self):Bool{return self.n==b.n;}}
implement B{def foo(self:Self,b:Self):Int{return self.n+b.n+1;}def __eq__(self:Self,b:Self):Bool{return self.n==b.n;}}
def call(a:A|B,b:A|B):Int{return a.foo(b);}
def eq(a:A|B,b:A|B):Bool{return a==b;}
def size(a:Array[Int]|Array[String]):Int{return a.length();}
print(call(A(2),A(3)));print(call(B(2),B(3)));print(eq(A(1),B(1)));print(size([1,2]));
)"));
  require(checked.ok(), checked.error);
  return core::lower(std::move(checked));
}
std::string execute(const mulang_vm::BytecodeImage& image) {
  std::ostringstream out;
  auto* previous = std::cout.rdbuf(out.rdbuf());
  try {
    mulang_vm::VM vm;
    vm.execute(image);
  } catch (...) {
    std::cout.rdbuf(previous);
    throw;
  }
  std::cout.rdbuf(previous);
  return out.str();
}
}  // namespace
int main() {
  try {
    auto module = fixture();
    require(module.union_dispatches.size() == 3,
            "explicit Core union dispatch tables");
    auto erased = module;
    erased.context.tree = ParseResult{};
    erased.context.expression_types.clear();
    erased.context.declaration_types.clear();
    erased.context.calls.clear();
    erased.context.members.clear();
    erased.context.union_dispatches.clear();
    const auto generated = generate_core(std::move(erased));
    require(generated.ok(), generated.error);
    const auto image = mulang_vm::Loader().load_bytes(
        {generated.bytes.begin(), generated.bytes.end()});
    require(image.header.minor_version == 8, "FAIL requires MLBC 1.8");
    require(execute(image) == "5\n6\nfalse\n2\n",
            "Core union calls without the source AST");
    int failures = 0;
    for (const auto& code : image.codes) {
      const auto* signature =
          mulang_vm::find_code_types(image.type_metadata, code.code_id);
      require(signature && signature->complete,
              "complete CodeTypes for union wrappers");
      for (const auto& inst :
           mulang_vm::instruction_shapes(code.instructions)) {
        if (code.instructions[inst.pc] !=
            static_cast<unsigned>(mulang_vm::Opcode::Fail))
          continue;
        ++failures;
        require(inst.next - inst.pc == 5 && inst.dst < 0,
                "FAIL has no register definitions");
        auto truncated = code.instructions;
        truncated.resize(inst.pc + 4);
        bool rejected = false;
        try {
          mulang_vm::instruction_shapes(truncated);
        } catch (const std::exception&) {
          rejected = true;
        }
        require(rejected, "truncated FAIL is rejected");
      }
    }
    require(failures >= 3, "receiver and Self mismatch failure paths");
    for (int mutation = 0; mutation < 6; ++mutation) {
      auto invalid = module;
      auto& dispatch = invalid.union_dispatches[0];
      if (mutation == 0) dispatch.cases.pop_back();
      if (mutation == 1) dispatch.self_parameters[0] = false;
      if (mutation == 2)
        dispatch.cases[1].method.owner = dispatch.cases[0].method.owner;
      if (mutation == 3) dispatch.shared_dispatch = true;
      if (mutation == 4) dispatch.cases[0].method.declaration = 999999;
      if (mutation == 5)
        for (auto& member : invalid.members)
          if (member.union_dispatch >= 0) {
            member.union_dispatch = 999999;
            break;
          }
      const auto result = generate_core(std::move(invalid));
      require(!result.ok() && result.bytes.empty(),
              "damaged Core union evidence is rejected");
    }
    std::cout << "union method contract tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
