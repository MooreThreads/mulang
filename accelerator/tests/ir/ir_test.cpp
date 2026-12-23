#include <cstdlib>
#include <iostream>
#include <string>

#include "ir/parser.hpp"
#include "ir/printer.hpp"
#include "ir/verifier.hpp"

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "ir-test: " << message << '\n';
    std::exit(1);
  }
}

} // namespace

int main() {
  using namespace mulang::accel::ir;

  IRContext context;
  const std::string source = "module {\n"
                             "  %input = test.input : i32\n"
                             "  %sum = test.add %input, %input : i32\n"
                             "  test.return %sum\n"
                             "}\n";

  ParseResult parsed = parse_ir(source, context, "memory.ir");
  require(parsed.ok(), "valid generic IR should parse");
  require(verify(*parsed.module).ok(), "parsed IR should verify");

  const std::string printed = print_ir(*parsed.module);
  require(printed.find("test.input") != std::string::npos,
          "printer should preserve operation names");
  require(printed.find("%sum = test.add %input, %input : i32") !=
              std::string::npos,
          "printer should preserve SSA operands");

  IRContext builder_context;
  Module module(builder_context);
  IRBuilder builder(module.entry_block());
  Operation &input =
      builder.create("test.input", {}, {Type::i32()}, Location::unknown());
  input.result(0).set_name("input");
  Operation &add = builder.create(
      "test.add", {input.result(0), input.result(0)}, {Type::i32()});
  add.result(0).set_name("sum");
  require(verify(module).ok(), "builder-created IR should verify");
  require(input.result(0).use_count() == 2,
          "use-def list should contain both add operands");

  Operation &replacement_operation =
      builder.create("test.input", {}, {Type::i32()});
  Value replacement = replacement_operation.result(0);
  replacement.set_name("replacement");
  input.result(0).replace_all_uses_with(replacement);
  require(input.result(0).use_count() == 0,
          "replace_all_uses_with should remove old uses");
  require(replacement.use_count() == 2,
          "replace_all_uses_with should attach new uses");
  require(verify(module).ok(), "rewritten IR should verify");

  require(module.entry_block().erase(input), "dead input should be erasable");
  require(verify(module).ok(), "IR should verify after erasing an operation");

  Block &nested = add.add_region().add_block();
  Value argument = nested.add_argument(Type::i32(), "arg");
  require(argument.defining_block() == &nested,
          "block argument should point to its defining block");
  require(verify(module).ok(), "nested region should verify");

  std::cout << "accelerator IR core tests passed\n";
  return 0;
}
