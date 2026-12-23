// Regression tests for the syntax designs implemented in C++ ahead of the
// self-hosted frontend: zero-argument functions, tuple val destructuring,
// recursive/wildcard/literal patterns and match expressions.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/linker.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_frontend/types.hpp"

namespace {

using namespace mulang_frontend;

int failures = 0;

void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    ++failures;
  }
}

int find_global(const CheckResult& checked, const std::string& name) {
  return checked.globals.find(name);
}

std::string global_type(const CheckResult& checked, const std::string& name) {
  const int index = find_global(checked, name);
  if (index < 0) { return "<missing>"; }
  return type_json(checked.types, checked.globals[index].type);
}

void expect_ok(const std::string& source, const std::string& name) {
  const CheckResult checked = check(parse(source));
  expect(checked.ok(), name + ": unexpected error: " + checked.error);
}

void expect_error(const std::string& source, const std::string& name) {
  const CheckResult checked = check(parse(source));
  expect(!checked.ok(), name + ": expected a type error");
}

}  // namespace

int main() {
  const std::string source = R"(
data Option[T] = None | Some { value : T };
record Point { x : Int, y : Int }
val (a, b) = (1, "x");
val (_, state) = (2, "ready");
val zero : () -> Int = $() => 1;
val inferred_zero = $() => "tick";
val one : Unit -> Int = $u => 1;
val option = match Some(1) {
    case None => 0;
    case Some { value } => value;
};
val pair = match Some((1, 2)) {
    case Some { value = (x, y) } => x + y;
    case None => 0;
};
val word = match 1 {
    case 0 => "zero";
    case _ => "other";
};
val flag = match true {
    case true => 1;
    case false => 0;
};
record Adder { value : Int }
implement Adder { def apply(self : Self, amount : Int) : Int { return self.value + amount; } }
record Ticker {}
implement Ticker { def apply(self : Self) : Int { return 1; } }
val adder = Adder(10);
val applied = adder(5);
val increment : Int -> Int = $n => n + 1;
val applied_function = increment.apply(1);
val applied_value = increment.apply;
val ticker = Ticker();
val ticked = ticker();
match Point(0, 3) {
    case Point { x = 0, y } => print(y);
    case _ => print(0);
}
)";
  const CheckResult checked = check(parse(source));
  expect(checked.ok(), "new syntax sample: " + checked.error);
  if (checked.ok()) {
    expect(global_type(checked, "a") == "[\"Int\",[]]", "tuple binding a");
    expect(global_type(checked, "b") == "[\"String\",[]]", "tuple binding b");
    expect(global_type(checked, "state") == "[\"String\",[]]",
           "underscore tuple binding");
    expect(global_type(checked, "zero") == "[\"Func\",[[\"Int\",[]]]]",
           "zero-argument function type");
    expect(global_type(checked, "inferred_zero") ==
               "[\"Func\",[[\"String\",[]]]]",
           "inferred zero-argument function type");
    expect(global_type(checked, "one") ==
               "[\"Func\",[[\"Unit\",[]],[\"Int\",[]]]]",
           "Unit argument stays distinct from zero arguments");
    expect(global_type(checked, "option") == "[\"Int\",[]]",
           "match expression result");
    expect(global_type(checked, "pair") == "[\"Int\",[]]",
           "tuple sub-pattern in match expression");
    expect(global_type(checked, "word") == "[\"String\",[]]",
           "literal and wildcard match expression");
    expect(global_type(checked, "flag") == "[\"Int\",[]]",
           "Bool literal exhaustiveness");
    expect(global_type(checked, "applied") == "[\"Int\",[]]",
           "object apply call");
    expect(global_type(checked, "applied_function") == "[\"Int\",[]]",
           "function .apply call");
    expect(global_type(checked, "applied_value") ==
               "[\"Func\",[[\"Int\",[]],[\"Int\",[]]]]",
           "function .apply value");
    expect(global_type(checked, "ticked") == "[\"Int\",[]]",
           "zero-argument object apply");
  }

  // AST shape checks for the new syntax.
  const ParseResult parsed = parse(source);
  expect(parsed.error.ok(), "parser accepts new syntax");
  bool saw_tuple_binding = false;
  bool saw_zero_lambda = false;
  bool saw_match_expression = false;
  bool saw_wildcard = false;
  bool saw_tuple_pattern = false;
  for (std::size_t i = 0; i < parsed.arena.size(); ++i) {
    const Tag tag = parsed.arena[static_cast<NodeId>(i)].tag;
    if (tag == Tag::STupleBinding) { saw_tuple_binding = true; }
    if (tag == Tag::EZeroLambda) { saw_zero_lambda = true; }
    if (tag == Tag::EMatch) { saw_match_expression = true; }
    if (tag == Tag::PWildcard) { saw_wildcard = true; }
    if (tag == Tag::PTuple) { saw_tuple_pattern = true; }
  }
  expect(saw_tuple_binding, "STupleBinding node");
  expect(saw_zero_lambda, "EZeroLambda node");
  expect(saw_match_expression, "EMatch node");
  expect(saw_wildcard, "PWildcard node");
  expect(saw_tuple_pattern, "PTuple pattern node");

  // Design boundaries and diagnostics.
  expect(!parse("var (a, b) = pair();").error.ok(),
         "var tuple destructuring is rejected");
  expect(!parse("val (a, b,) = pair();").error.ok(),
         "tuple binding trailing comma is rejected");
  expect(!parse("val x = match 1 { case (a, b,) => 1; };").error.ok(),
         "tuple pattern trailing comma is rejected");
  expect_error("val (a, b) = 1;", "tuple binding requires a tuple");
  expect_error("val (a,) = (1, 2);", "tuple binding arity");
  expect_error("val f : () -> Int = $() => \"x\";",
               "zero-argument lambda result type");
  expect_error("val f : () -> Int = $() => 1; val x = f(unit);",
               "zero-argument call rejects a Unit argument");
  expect_error("val f : Unit -> Int = $u => 1; val x = f();",
               "Unit function requires an explicit unit argument");
  expect_error("val x = match 1 { case 0 => 1; };",
               "non-exhaustive Int match");
  expect_error("val x = match true { case true => 1; };",
               "non-exhaustive Bool match");
  expect_ok("val x = match 1 { case 0 => 1; case _ => 2; };",
            "wildcard covers Int");

  const CheckResult located = check(parse("val x : Int = \"s\";\n"));
  expect(!located.ok() && located.error_line == 1 &&
             located.error_column > 0,
         "type errors carry a 1-based source position");

  // Qualified constructor patterns resolve through a module alias after linking.
  {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mulang-cpp-syntax-module";
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    std::filesystem::create_directories(directory / "dep", error);
    std::filesystem::create_directories(directory / "app", error);
    {
      std::ofstream dep(directory / "dep" / "option.ms");
      dep << "module dep.option;\n"
             "export data Option[T] = None | Some { value : T };\n";
    }
    {
      std::ofstream main(directory / "app" / "main.ms");
      main << "module app.main;\n"
              "import dep.option as option;\n"
              "val value : option.Option[Int] = option.Some(7);\n"
              "val unwrapped = match value {\n"
              "    case option.None => 0;\n"
              "    case option.Some { value = inner } => inner;\n"
              "};\n"
              "val nested : option.Option[option.Option[Int]] = option.Some(option.None());\n"
              "val nested_code = match nested {\n"
              "    case option.Some { value = option.None } => 1;\n"
              "    case _ => 0;\n"
              "};\n"
              "val tuple : Tuple[option.Option[Int], Int] = (value, 1);\n";
    }
    const LinkResult linked =
        link("file", (directory / "app" / "main.ms").string(),
                      {directory.string()});
    expect(linked.ok(), "qualified pattern module links: " +
                            linked.tree.error.message);
    if (linked.ok()) {
      const CheckResult module_checked = check(linked.tree);
      expect(module_checked.ok(),
             "qualified pattern module checks: " + module_checked.error);
      expect(global_type(module_checked, "unwrapped") == "[\"Int\",[]]",
             "qualified constructor pattern binding");
      expect(global_type(module_checked, "nested_code") == "[\"Int\",[]]",
             "qualified constructor in a nested pattern");
    }
    std::filesystem::remove_all(directory, error);
  }

  if (failures == 0) {
    std::cout << "syntax tests: all checks passed\n";
  }
  return failures == 0 ? 0 : 1;
}
