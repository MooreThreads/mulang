#include <iostream>
#include <string>

#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/lexer.hpp"
#include "mulang_frontend/parser.hpp"

namespace {

using namespace mulang_frontend;
int failures = 0;

void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

const Node* find_in(const ParseResult& parsed, NodeId id, Tag tag,
                   const std::string& text) {
  const Node& node = parsed.arena[id];
  if (node.tag == tag && node.text == text) { return &node; }
  for (const NodeId child : node.children) {
    if (const Node* found = find_in(parsed, child, tag, text)) { return found; }
  }
  return nullptr;
}

const Node* find(const ParseResult& parsed, Tag tag, const std::string& text) {
  return find_in(parsed, parsed.root, tag, text);
}

void expect_slice(const ParseResult& parsed, const std::string& source,
                  Tag tag, const std::string& text, const std::string& slice) {
  const Node* node = find(parsed, tag, text);
  expect(node != nullptr, std::string("missing ") + tag_name(tag) + " " + text);
  if (!node) { return; }
  const std::size_t begin = source.find(slice);
  expect(begin != std::string::npos, "test slice is present in source");
  if (begin == std::string::npos) { return; }
  const std::size_t end = begin + slice.size();
  expect(node->span.offset == static_cast<int>(begin) &&
             node->span.end_offset == static_cast<int>(end),
         std::string(tag_name(tag)) + " source byte range: " + slice);
  int line = 1;
  int column = 1;
  for (std::size_t i = 0; i <= source.size(); ++i) {
    if (i == begin) {
      expect(node->span.line == line && node->span.column == column,
             "source start line/byte column: " + slice);
    }
    if (i == end) {
      expect(node->span.end_line == line && node->span.end_column == column,
             "source end line/byte column: " + slice);
      break;
    }
    if (source[i] == '\n') {
      ++line;
      column = 1;
    } else {
      ++column;
    }
  }
}

void tuple_types() {
  const std::string source = R"(
record Point { x : Int }
type Pair[T, U] = Tuple[T, U];
val point : Tuple[Point] = (Point(1),);
val pair : Pair[Int, String] = (1, "one");
val nested : Tuple[Tuple[Point], Int | String, () -> Int] =
    ((Point(2),), 1, $() => 3);
def first[T, U](pair : Tuple[T, U]) : Tuple[T, U] { return pair; }
)";
  const ParseResult parsed = parse(source);
  expect(parsed.error.ok(), "named and generic Tuple arguments parse");
  const CheckResult checked = check(parsed);
  expect(checked.ok(), "Tuple annotations check: " + checked.error);
  const Node* tuple = find(parsed, Tag::TTupleType, "");
  if (tuple) {
    const Node& items = parsed.arena[tuple->children[0]];
    expect(items.children.size() == 2 &&
               parsed.arena[items.children[0]].tag == Tag::TNamedType &&
               parsed.arena[items.children[0]].text == "T" &&
               parsed.arena[items.children[1]].tag == Tag::TNamedType &&
               parsed.arena[items.children[1]].text == "U",
           "Tuple arguments are types rather than ambiguous constants");
  } else {
    expect(false, "Tuple AST is present");
  }
  for (const std::string& source : {
           "type Bad = Tuple[1];", "type Bad = Tuple[-1];",
           "type Bad = Tuple[Ns...];", "type Bad = Tuple[Int,];"}) {
    expect(!parse(source).error.ok(), "reject non-type or trailing Tuple item");
  }
  const ParseResult nominal = parse("type Boxed[T] = Box[T];");
  expect(nominal.error.ok() && find(nominal, Tag::ConstName, "T"),
         "nominal generic arguments preserve the legacy ambiguous AST");
}

void patterns() {
  const ParseResult grouped = parse(R"(
match value {
    case ((None)) => print(0);
    case ((x), (y,)) => print(x);
    case Some { value = (inner) } => print(inner);
    case Some { value = option.None } => print(1);
    case (option.Some, _) => print(2);
}
)");
  expect(grouped.error.ok(), "grouped, tuple and qualified patterns parse");
  expect(find(grouped, Tag::PConstructor, "None") != nullptr &&
             !find(grouped, Tag::PBind, "None"),
         "grouping preserves top-level constructor interpretation");
  expect(find(grouped, Tag::PBind, "x") && find(grouped, Tag::PBind, "y") &&
             find(grouped, Tag::Name, "inner"),
         "grouping preserves tuple and field bindings");
  expect(find(grouped, Tag::PConstructor, "option.None") &&
             find(grouped, Tag::PConstructor, "option.Some") &&
             !find(grouped, Tag::Name, "option.None") &&
             !find(grouped, Tag::PBind, "option.Some"),
         "qualified nested names are always constructor patterns");
  const CheckResult checked = check(parse(R"(
data State = Ready | Waiting;
val state : State = Ready();
val code = match state { case ((Ready)) => 1; case Waiting => 0; };
)"));
  expect(checked.ok(), "parenthesized constructors check: " + checked.error);
  expect(!check(parse("val x = match 1 { case ((value)) => value; };")).ok(),
         "parentheses cannot introduce a top-level whole-value binding");
}

void source_ranges() {
  const std::string source = R"ms(# header
val text = "字\n\"";
val hex = 0x0_FF;
val binary = 0b1_0_1;
val raw = """first
第二行""";
val fn : () -> String = $() => "done";
record Entry { key : String, value : Int }
def get(entry : Entry, fallback : Int) : Int { return entry.value; }
match true { case true => print(1); case _ => print(0); }
val selected = match true { case _ => 1; };
)ms";
  const ParseResult parsed = parse(source);
  expect(parsed.error.ok(), "source range example parses");
  expect_slice(parsed, source, Tag::EString, "字\n\"", R"("字\n\"")");
  expect_slice(parsed, source, Tag::EInt, "255", "0x0_FF");
  expect_slice(parsed, source, Tag::EInt, "5", "0b1_0_1");
  expect_slice(parsed, source, Tag::EString, "first\n第二行",
               "\"\"\"first\n第二行\"\"\"");
  expect_slice(parsed, source, Tag::EString, "done", "\"done\"");
  expect_slice(parsed, source, Tag::TStringType, "", "String");
  expect_slice(parsed, source, Tag::Field, "value", "value : Int");
  expect_slice(parsed, source, Tag::Param, "fallback", "fallback : Int");
  expect_slice(parsed, source, Tag::MatchCase, "", "case true => print(1);");
  expect_slice(parsed, source, Tag::MatchExprCase, "", "case _ => 1;");
  const Node& root = parsed.arena[parsed.root];
  expect(root.span.offset == static_cast<int>(source.find("val text")) &&
             root.span.end_offset == static_cast<int>(source.size() - 1),
         "program range contains every statement and excludes comments/whitespace");
  const LexResult lexed = lex(source);
  expect(lexed.error.ok(), "source range lexer succeeds");
  for (const Token& token : lexed.tokens) {
    expect(token.offset <= token.end_offset &&
               token.end_offset <= static_cast<int>(source.size()),
           "token source range stays within input");
    if (token.kind == Tok::Eof) {
      expect(token.offset == static_cast<int>(source.size()) &&
                 token.end_offset == token.offset,
             "EOF is an empty range at end of input");
    }
  }
}

void device_functions() {
  const ParseResult parsed = parse(R"(
@target=musa
def device_add(x : gtensor[F32, _], y : gtensor[F32, _],) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val n = g.size(x);
    val lane = g.arange(0, 4);
    if (lane < n) { out[lane] = x[lane] + y[lane]; }
    return out;
}
def host_add(x : Int, y : Int) : Int { return x + y; }
)");
  expect(parsed.error.ok(), "target device function syntax parses");
  expect(find(parsed, Tag::SDeviceDef, "device_add") != nullptr,
         "device function has a distinct AST node");
  expect(find(parsed, Tag::EFieldAccess, "zeros_like") != nullptr &&
             find(parsed, Tag::EFieldAccess, "arange") != nullptr,
         "device DSL calls preserve g. field access");

  const CheckResult checked = check(parse(R"(
@target=musa
def identity(x : Int) : Int { return x; }
val value = identity(1);
)"));
  expect(checked.ok(), "device function signature checks: " + checked.error);
  expect(!parse(R"(
@target(musa)
def identity(x : Int) : Int { return x; }
)").error.ok(), "parenthesized target annotation is rejected");
}

}  // namespace

int main() {
  tuple_types();
  patterns();
  source_ranges();
  device_functions();
  std::cout << "parser edge tests: " << failures << " failure(s)\n";
  return failures == 0 ? 0 : 1;
}
