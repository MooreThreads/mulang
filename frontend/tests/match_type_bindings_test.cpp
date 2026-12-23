#include <iostream>
#include <sstream>
#include <stdexcept>

#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include "mulang_vm/vm.hpp"

using namespace mulang_frontend;
namespace {
void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}
core::Module fixture() {
  auto checked = check(parse(R"(
record Box{value:Int}
def read(x:Int|String):Int {return match x{case n:Int=>n+1;case s:String=>2;};}
def project(x:Box|Int):Int {return match x{case b:Box=>b.value;case n:Int=>n;};}
print(read(3));print(read("s"));print(project(Box(7)));
)"));
  require(checked.ok(), checked.error);
  return core::lower(std::move(checked));
}
std::string execute(const mulang_vm::BytecodeImage& image) {
  std::ostringstream output;
  auto* previous = std::cout.rdbuf(output.rdbuf());
  try {
    mulang_vm::VM vm;
    vm.execute(image);
  } catch (...) {
    std::cout.rdbuf(previous);
    throw;
  }
  std::cout.rdbuf(previous);
  return output.str();
}
template <class F>
void rejects(F operation, const std::string& expected) {
  try {
    operation();
  } catch (const std::exception& error) {
    require(std::string(error.what()).find(expected) != std::string::npos,
            "expected " + expected + ", got " + error.what());
    return;
  }
  throw std::runtime_error("expected rejection: " + expected);
}
}  // namespace
int main() {
  try {
    auto module = fixture();
    auto untyped = module;
    untyped.context.tree = ParseResult{};
    untyped.context.expression_types.clear();
    untyped.context.declaration_types.clear();
    untyped.context.calls.clear();
    untyped.context.members.clear();
    const auto generated = generate_core(std::move(untyped));
    require(generated.ok(), generated.error);
    auto image = mulang_vm::Loader().load_bytes(
        {generated.bytes.begin(), generated.bytes.end()});
    require(image.header.minor_version == 7,
            "runtime pattern tests require MLBC 1.7");
    require(execute(image) == "4\n2\n7\n",
            "typed Core executes without source AST");
    int tests = 0;
    for (const auto& code : image.codes) {
      const auto* signature =
          mulang_vm::find_code_types(image.type_metadata, code.code_id);
      require(signature && signature->complete,
              "complete CodeTypes for every generated body");
      for (const auto& inst :
           mulang_vm::instruction_shapes(code.instructions)) {
        if (code.instructions[inst.pc] !=
            static_cast<unsigned>(mulang_vm::Opcode::TestType))
          continue;
        ++tests;
        bool typed = false;
        for (const auto& definition : signature->definitions)
          if (definition.pc == inst.pc && definition.value.type == 4)
            typed = true;
        require(typed,
                "TEST_TYPE defines Bool without a guessed register type");
        auto bytes = code.instructions;
        bytes[inst.pc + 5] = 255;
        rejects([&] { mulang_vm::instruction_shapes(bytes); }, "selector");
        bytes.resize(inst.pc + 9);
        rejects([&] { mulang_vm::instruction_shapes(bytes); }, "truncated");
        bytes = code.instructions;
        bytes[inst.pc + 5] =
            static_cast<unsigned>(mulang_vm::RuntimeTypeKind::Int);
        bytes[inst.pc + 6] = 1;
        rejects([&] { mulang_vm::instruction_shapes(bytes); }, "nominal id");
      }
    }
    require(tests >= 4, "scalar and nominal runtime test instructions");
    for (const auto kind : {0, 1, 2}) {
      auto invalid = module;
      for (auto& node : invalid.nodes) {
        if (node.tag != core::Op::PatternTypeBind) continue;
        if (kind == 0) node.declared_type = 0;
        if (kind == 1) node.type = 4;
        if (kind == 2) invalid.nodes[node.children[0]].declared_type = 4;
        break;
      }
      const auto result = generate_core(std::move(invalid));
      require(!result.ok() && result.bytes.empty(),
              "invalid Core type evidence is rejected");
    }
    std::cout << "match type binding contract tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
