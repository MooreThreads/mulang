// Type-system soundness regressions for the C++ golden frontend.
//
// These tests intentionally assert rejection of programs that used to be
// accepted because value conversion was applied recursively inside composite
// types.  Keep them independent from test/mulang fixtures: the frozen
// self-hosted data must not be regenerated from current behaviour.
#include <iostream>
#include <stdexcept>
#include <string>

#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/parser.hpp"

namespace {

using namespace mulang_frontend;

int failures = 0;

void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    ++failures;
  }
}

CheckResult checked(const std::string& source) {
  return check(parse(source));
}

void expect_ok(const std::string& source, const std::string& name) {
  const CheckResult result = checked(source);
  expect(result.ok(), name + ": unexpected error: " + result.error);
}

void expect_error(const std::string& source, const std::string& name) {
  ParseResult tree = parse(source);
  expect(tree.error.ok(), name + ": expected valid syntax: " + tree.error.message);
  const CheckResult result = check(std::move(tree));
  expect(!result.ok(), name + ": expected a type error");
  bool marked = false;
  for (const auto& type : result.types.items())
    marked = marked || type.tag == TypeTag::Error;
  expect(marked, name + ": failed check has an Error recovery type");
}

void expect_error_containing(const std::string& source, const std::string& text,
                             const std::string& name) {
  const CheckResult result = checked(source);
  expect(!result.ok() && result.error.find(text) != std::string::npos,
         name + ": expected '" + text + "', got '" + result.error + "'");
  bool marked = false;
  for (const auto& type : result.types.items())
    marked = marked || type.tag == TypeTag::Error;
  expect(marked, name + ": failed check has an Error recovery type");
}

const char* kTraitPrelude = R"(
trait Read { def read(self : Self) : Int; }
record A { value : Int }
record B { other : String }
implement Read for A { def read(self : Self) : Int { return self.value; } }
implement Read for B { def read(self : Self) : Int { return 0; } }
)";

}  // namespace

int main() {
  {
    std::string source;
    for (int i = 0; i < 100; ++i)
      source += "def completed" + std::to_string(i) +
                "(x:Int):Int { if (x>0) { return 1; } else { return 2; } } ";
    const auto result = checked(source);
    expect(result.ok(), "large closure return checking: " + result.error);
    if (result.ok()) {
      const auto snapshot = write_checker_base(result.base);
      expect(snapshot.size() < 1024 * 1024,
             "completed function records do not inflate the checkpoint: " +
                 std::to_string(snapshot.size()));
      expect(read_checker_base(snapshot).globals.count() == result.globals.count(),
             "shared completed function records round-trip through checkpoints");
    }
  }
  {
    // Local index 0 has no meaning outside its source graph. Members absent
    // from the type graph still participate in external reference resolution.
    TypeArena first, second, consumer;
    const auto a = first.nominal(TypeTag::Record, "Box", {}, 0);
    const auto b = second.nominal(TypeTag::Record, "Box", {}, 0);
    const std::vector<DeclarationReference> a_refs{
        {0, "module:A/record:Box"}, {1, "module:A/record:Box/field:value"}};
    const std::vector<DeclarationReference> b_refs{
        {0, "module:B/record:Box"}, {1, "module:B/record:Box/field:value"}};
    const auto imported_a = consumer.import_graph(first, a_refs);
    const auto imported_b = consumer.import_graph(second, b_refs);
    expect(imported_a.declarations.at(0) != imported_b.declarations.at(0),
           "different modules resolve equal local declaration indices separately");
    expect(imported_a.declarations.at(1) != imported_b.declarations.at(1),
           "different modules resolve equal local member indices separately");
    expect(consumer[imported_a.types[a]].declaration == imported_a.declarations.at(0) &&
           consumer[imported_b.types[b]].declaration == imported_b.declarations.at(0),
           "type graph consumes resolved session handles");
    TypeArena reread;
    reread.nominal(TypeTag::Record, "Box", {}, 19);
    const auto again = consumer.import_graph(reread, {
        {19, "module:A/record:Box"}, {27, "module:A/record:Box/field:value"}});
    expect(again.declarations.at(19) == imported_a.declarations.at(0) &&
           again.declarations.at(27) == imported_a.declarations.at(1),
           "same external references reuse handles despite different file indices");
    expect(consumer.fresh_decl() > imported_a.declarations.at(1) &&
           consumer.fresh_decl() > imported_b.declarations.at(1),
           "member handles are reserved even when absent from the type graph");
    const auto before = consumer.size();
    bool conflict = false;
    try { consumer.import_graph(first, {{0, "ref:a"}, {0, "ref:b"}}); }
    catch (const std::invalid_argument&) { conflict = true; }
    expect(conflict && consumer.size() == before,
           "conflicting references are rejected without mutating the session");

    TypeArena anonymous_a, anonymous_b, anonymous_consumer;
    anonymous_a.nominal(TypeTag::Record, "Anonymous", {}, 0);
    anonymous_b.nominal(TypeTag::Record, "Anonymous", {}, 0);
    anonymous_a.parameter(TypeTag::TypeParam, "T", 0, 0);
    anonymous_b.parameter(TypeTag::TypeParam, "T", 0, 0);
    const auto local_a = anonymous_consumer.import_graph(anonymous_a, {{1, ""}});
    const auto local_b = anonymous_consumer.import_graph(anonymous_b, {{1, ""}});
    const auto local_again = anonymous_consumer.import_graph(anonymous_a, {{1, ""}});
    expect(local_a.declarations.at(0) != local_b.declarations.at(0) &&
           local_a.declarations.at(1) != local_b.declarations.at(1),
           "unnamed declarations never merge by name or file index");
    expect(local_a.declarations == local_again.declarations &&
           local_a.binders == local_again.binders,
           "same in-memory anonymous graph is resolved consistently");
    expect(local_a.binders.at(0) != local_b.binders.at(0),
           "independent graphs never share binder handles by numeric equality");
    for (const auto& declaration : anonymous_consumer.declaration_keys())
      expect(!declaration.second.empty(), "anonymous provenance is not a serialized key");
    TypeArena fork_a = anonymous_a, fork_b = anonymous_a;
    fork_a.nominal(TypeTag::Record, "LocalA", {}, 1);
    fork_b.nominal(TypeTag::Record, "LocalB", {}, 1);
    fork_a.parameter(TypeTag::TypeParam, "A", 1, 0);
    fork_b.parameter(TypeTag::TypeParam, "B", 1, 0);
    const auto imported_fork_a = anonymous_consumer.import_graph(fork_a);
    const auto imported_fork_b = anonymous_consumer.import_graph(fork_b);
    expect(imported_fork_a.declarations.at(0) == imported_fork_b.declarations.at(0) &&
           imported_fork_a.declarations.at(1) != imported_fork_b.declarations.at(1) &&
           imported_fork_a.binders.at(1) != imported_fork_b.binders.at(1),
           "forks share inherited declarations but keep later local allocations distinct");
    TypeArena inherited = anonymous_a;
    const auto inherited_map = inherited.import_graph(anonymous_a, {{1, ""}});
    expect(inherited_map.declarations.at(0) == 0 && inherited_map.binders.at(0) == 0,
           "checker-base copies preserve existing session handles by provenance");
  }
  expect_ok(
      "def forward(x:Int):Int { return later(x); } "
      "def later(x:Int):Int { return x; } forward(1);",
      "annotated top-level functions support forward calls");
  expect_ok(
      "def even(x:Int):Bool { if (x == 0) { return true; } "
      "return odd(x - 1); } "
      "def odd(x:Int):Bool { if (x == 0) { return false; } "
      "return even(x - 1); } even(4);",
      "simple annotated functions support mutual recursion");
  expect_ok(
      "def unwrap(x:Box):Box { return x; } "
      "record Box { value:Int } unwrap(Box(1));",
      "simple record signatures support forward calls");
  expect_ok(
      "record MutualA { b:MutualB } record MutualB { a:MutualA }",
      "mutually recursive record declarations are visible in one pass");
  expect_ok(
      "def alias_get(x:Alias):Alias { return x; } "
      "type Alias = Int; alias_get(1);",
      "closed aliases support forward calls");
  expect_ok(
      "def generic_forward[U](x:U):U { return identity(x); } "
      "def identity[T](x:T):T { return x; } generic_forward(1);",
      "unconstrained generic functions support forward calls");
  expect_ok("def bounded_forward[T:D](x:T):T { return x; } "
            "trait D {def n(self:Self):Int;} record One {} implement D for One "
            "{def n(self:Self):Int{return 1;}} bounded_forward(One());",
            "simple bounded generic functions support forward calls");
  expect_ok(
      "def trait_forward[T:Marker](x:T):T { return x; } "
      "trait Marker { def get(self:Self):Int; }",
      "simple trait bounds support forward calls");
  expect_error_containing(
      "record Once { value:Int } "
      "trait ReadOnce { def read(self:Self):Int; } "
      "implement ReadOnce for Once { def read(self:Self):Int { return self.value; } } "
      "implement ReadOnce for Once { def read(self:Self):Int { return self.value; } }",
      "Duplicate trait implementation", "trait implementations are coherent");
  expect_ok(
      "record Dual { value:Int } "
      "trait ReadA { def read(self:Self):Int; } "
      "trait ReadB { def read(self:Self):Int; } "
      "implement ReadA for Dual { def read(self:Self):Int { return self.value; } } "
      "implement ReadB for Dual { def read(self:Self):Int { return self.value; } }",
      "distinct traits may own same-named methods");
  expect_error_containing(
      "record Amb { value:Int } "
      "trait AmbA { def read(self:Self):Int; } "
      "trait AmbB { def read(self:Self):Int; } "
      "implement AmbA for Amb { def read(self:Self):Int { return self.value; } } "
      "implement AmbB for Amb { def read(self:Self):Int { return self.value; } } "
      "val amb=Amb(1); amb.read();",
      "Ambiguous method", "concrete same-named trait methods are rejected");
  expect_ok(
      "trait ReadBound { def get(self:Self):Int; } "
      "def use_bound[T:ReadBound](x:T):Int { return x.get(); }",
      "trait bounds provide generic method capabilities");
  expect_ok(
      "data EqualityChoice = EqualityLeft | EqualityRight; "
      "val left = EqualityLeft(); val right = EqualityRight(); "
      "val same = left == right;",
      "equal values of the same union type are comparable");
  expect_error_containing(
      "data EqualityChoice = EqualityLeft | EqualityRight; "
      "val left = EqualityLeft(); val n = 1; val bad = left == n;",
      "same type", "data equality rejects a mismatched operand");
  {
    // Two separately compiled graphs deliberately reuse all local IDs and
    // diagnostic names. Only explicit relocation makes them safe to combine.
    TypeArena first, second, combined;
    const auto t1 = first.parameter(TypeTag::TypeParam, "T", 0, 0);
    const auto r1 = first.nominal(TypeTag::Record, "Box", {t1});
    const auto t2 = second.parameter(TypeTag::TypeParam, "T", 0, 0);
    const auto r2 = second.nominal(TypeTag::Record, "Box", {t2});
    const auto a = combined.import_graph(first);
    const auto b = combined.import_graph(second);
    expect(a.declarations.at(first[r1].declaration) !=
               b.declarations.at(second[r2].declaration),
           "independent nominal declarations relocate separately");
    expect(a.binders.at(0) != b.binders.at(0),
           "independent binders relocate separately");
    expect(combined[a.types[r1]].children[0] == a.types[t1] &&
               combined[b.types[r2]].children[0] == b.types[t2],
           "type children use the owning graph's relocation");
    const auto ca = combined.nominal(TypeTag::Record, "Box", {1},
                                    combined[a.types[r1]].declaration);
    const auto cb = combined.nominal(TypeTag::Record, "Box", {1},
                                    combined[b.types[r2]].declaration);
    const auto sum = combined.intern(TypeTag::Union, {ca, cb});
    expect(combined[sum].tag == TypeTag::Union &&
               combined[sum].children.size() == 2,
           "union keeps same-spelled declarations with distinct identities");
    CheckerBase base;
    base.types = combined;
    base.globals.put(Binding{"a", ca, false, true, false});
    base.globals.put(Binding{"b", cb, false, true, false});
    expect(!check_with_base(parse("var saved = a; saved = b;"), base).ok(),
           "assignment rejects relocated same-spelled nominal types");
    expect(check_with_base(parse("var saved = a; saved = a;"), base).ok(),
           "assignment accepts the same relocated declaration");
    expect(combined.nominal(TypeTag::Record, "Box", {1},
                            combined[a.types[r1]].declaration) == ca,
           "explicit identity interning reuses an existing application");
    TypeArena recursive;
    const auto rec = recursive.nominal(TypeTag::Record, "Recursive", {});
    recursive[rec].children = {rec};
    const auto relocated = combined.import_graph(recursive);
    expect(combined[relocated.types[rec]].children[0] == relocated.types[rec],
           "recursive type edges relocate without traversal recursion");
    const auto size = combined.size();
    recursive[rec].children = {999999};
    bool rejected = false;
    try { combined.import_graph(recursive); }
    catch (const std::invalid_argument&) { rejected = true; }
    expect(rejected && combined.size() == size,
           "invalid graph import leaves the destination unchanged");
    TypeArena legacy;
    const auto lr = legacy.add(TypeTag::Record, "Box", {});
    const auto l = combined.import_graph(legacy);
    expect(combined[l.types[lr]].declaration >= 0 &&
               combined[l.types[lr]].declaration != combined[ca].declaration,
           "legacy nominal graph gets fresh import-local identity");
    TypeArena unresolved;
    unresolved.add(TypeTag::InferVar, "session-local", {});
    const auto unresolved_map = combined.import_graph(unresolved);
    expect(combined[unresolved_map.types[7]].tag == TypeTag::InferVar,
           "generic library inference placeholders remain graph-local");
  }
  {
    const auto checked_box = checked(
        "record Box[T] { value:T } val a=Box(1); val b=Box(true);");
    expect(checked_box.ok(), "generic declaration identity producer");
    DeclId declaration = kNoDecl;
    for (const auto& t : checked_box.types.items()) {
      if (t.tag != TypeTag::Record || t.text != "Box") continue;
      if (declaration == kNoDecl) declaration = t.declaration;
      expect(declaration >= 0 && declaration == t.declaration,
             "generic applications share their declaration identity");
    }
  }
  {
    const auto result = checked(R"(
def first[T](x : T) : T { return x; }
def second[T](x : T) { return first[T](x); }
def pair[T,U](x : T, y : U) : U { return y; }
record Size[N:Int] {}
record OtherSize[N:Int] {}
record Shape[Dims:Int...] {}
record OtherShape[Dims:Int...] {}
val n:Int=second(1); val s:String=second("ok");
)");
    expect(result.ok(), "independent binders and symbolic forwarding: " + result.error);
    std::vector<TypeId> ts, ns, packs;
    for (std::size_t i = 0; i < result.types.size(); ++i) {
      const auto& t = result.types[static_cast<TypeId>(i)];
      if (t.tag == TypeTag::TypeParam && t.text == "T") ts.push_back(i);
      if (t.tag == TypeTag::ConstParam && t.text == "N") ns.push_back(i);
      if (t.tag == TypeTag::ConstPack && t.text == "Dims") packs.push_back(i);
    }
    expect(ts.size() == 3, "same-name T parameters are independent declarations");
    expect(ns.size() == 2, "constant parameters retain independent identities");
    expect(packs.size() == 2, "constant packs retain independent identities");
    auto arena = result.types;
    if (ts.size() >= 2) {
      expect(arena[ts[0]].binder != arena[ts[1]].binder,
             "binder IDs do not come from a parameter's spelling");
      const auto sum = arena.intern(TypeTag::Union, {ts[0], ts[1]});
      expect(arena[sum].tag == TypeTag::Union && arena[sum].children.size() == 2,
             "union normalization does not collapse distinct rigid parameters");
      expect(arena.parameter(TypeTag::TypeParam, "renamed", arena[ts[0]].binder,
                             arena[ts[0]].parameter_index) == ts[0],
             "parameter interning uses identity rather than diagnostic name");
    }
    for (const auto& t : result.types.items())
      if (t.tag == TypeTag::TypeParam || t.tag == TypeTag::ConstParam ||
          t.tag == TypeTag::ConstPack)
        expect(t.binder >= 0 && t.parameter_index >= 0,
               "source generic parameters have explicit binder/ordinal");
  }
  expect_error_containing(R"(
def wrong[T,U](x:T,y:U):T { return y; }
)", "Return type mismatch", "different parameter ordinals remain rigid");

  // A single concrete value may still be converted to its trait type.
  expect_ok(std::string(kTraitPrelude) + R"(
val reader : Read = A(7);
print(reader.read());
)", "single value to trait");

  // ... but the conversion must not leak into a mutable array element type.
  expect_error(std::string(kTraitPrelude) + R"(
val xs : Array[A] = [A(1)];
val ys : Array[Read] = xs;
ys[0] = B("oops");
)", "trait conversion through Array");

  // ... nor into a function parameter position.
  expect_error(std::string(kTraitPrelude) + R"(
def only_a(x : A) : Int { return x.value; }
val f : Read -> Int = only_a;
)", "trait conversion through function parameter");

  // The opposite direction (a Read reader assigned to an A consumer) is also
  // not a value conversion: function signatures are invariant in this version.
  expect_ok(std::string(kTraitPrelude) + R"(
def read_any(x : Read) : Int { return x.read(); }
val f : Read -> Int = read_any;
)", "exact function signature");
  expect_error(std::string(kTraitPrelude) + R"(
def read_any(x : Read) : Int { return x.read(); }
val f : A -> Int = read_any;
)", "trait conversion through function contravariance");

  // Nominal generic arguments and tuples stay invariant too.
  expect_error(std::string(kTraitPrelude) + R"(
record Box[T] { value : T }
val a : Box[A] = Box(A(1));
val b : Box[Read] = a;
)", "trait conversion through nominal argument");
  expect_error(std::string(kTraitPrelude) + R"(
val a : Tuple[(A)] = (A(1));
val b : Tuple[(Read)] = a;
)", "trait conversion through Tuple");

  // Enum domains/members are compile-time constants, not value types.
  expect_error(R"(
enum Format = Fast | Precise;
val exact : Fast = Fast();
val general : Format = exact;
)",
               "enum case to enum");
  expect_error(R"(
enum Format = Fast | Precise;
val xs : Array[Fast] = [Fast()];
val ys : Array[Format] = xs;
)", "enum conversion through Array");

  // Union inclusion is still a top-level assignment relationship.
  expect_ok(R"(
type Num = Int | Float | Double;
val n : Num = 1;
val values : Array[Num] = [1, 2.5f, 3.0];
)", "union injection");
  expect_error(R"(
val xs : Array[Int] = [1];
val ys : Array[Int | Float] = xs;
)", "union conversion through Array");

  // Nominal applications are validated at every annotation position, not
  // only when a field or method is later used.
  expect_ok(R"(
record Box[T] { value : T }
record Size[N : Int] { value : Int }
var a : Box[Int];
var b : Size[2];
)", "well-formed nominal applications");
  expect_error(R"(
record Box[T] { value : T }
var a : Box;
)", "bare generic record type");
  expect_error(R"(
record Box[T] { value : T }
var a : Box[Int, String];
)", "too many generic arguments");
  expect_error(R"(
record Box[T] { value : T }
var a : Box[2];
)", "const argument for type parameter");
  expect_error(R"(
record Size[N : Int] { value : Int }
var a : Size[String];
)", "type argument for const parameter");

  // Top-level declarations share one namespace for nominal types, constructors
  // and value bindings.  Alias redefinition stays as before: aliases are
  // transparent and the latest declaration wins.
  expect_error(R"(
record A { x : Int }
record A { y : String }
val a = A(1);
)", "duplicate record declaration");
  expect_error(R"(
def f(x : Int) : Int { return x; }
def f(x : String) : String { return x; }
)", "duplicate function declaration");
  expect_error(R"(
val x = 1;
val x = 2;
)", "duplicate variable declaration");
  expect_error(R"(
data A = Shared;
data B = Shared;
)", "duplicate constructor across data types");
  expect_error(R"(
record A { x : Int }
def A(x : Int) : Int { return x; }
)", "record and function share a name");
  expect_ok(R"(
type A = Int;
type A = Bool;
val x : A = true;
)", "transparent alias redefinition stays allowed");

  // Infer by omitting an annotation. '_' has no user-visible type-hole role;
  // internal inference variables still solve nullary generic constructors.
  expect_ok(R"(
val x = 1;
print(x + 1);
)", "omitted annotation infers the initializer type");
  expect_error(R"(
val x = 1;
val s : String = x;
)", "inferred type rejects incompatible use");
  for (const std::string source : {
      "val x : _ = 1;",
      "var x : _ = 1;",
      "val xs : Array[_] = [1];",
      "val xs : Array[Array[_]] = [[1]];",
      "val f : _ -> Int = $x : Int => x;",
      "val f : Int -> _ = $x : Int => x;",
      "def f(x : _) : Int { return 1; }",
      "def f() : _ { return 1; }",
      "type Value = _;",
      "record R { value : _ }",
      "val f = $x : _ => x;",
      "def id[T](x : T) : T { return x; } val n = id[_](1);",
      "record Box[T] { value : T } val b = Box[_](1);",
  }) {
    expect_error_containing(source, "Type placeholder '_' is not supported",
                            "reject source type placeholder: " + source);
  }
  expect_ok(R"(
data Option[T] = None | Some { value : T };
val x : Option[Int] = None();
val y : Option[String] = None();
)", "nullary constructor solved by expected type");
  expect_error(R"(
data Option[T] = None | Some { value : T };
val y = None();
)", "nullary constructor without expected type");
  expect_error(R"(
data Option[T] = None | Some { value : T };
val y = None();
val a : Option[Int] = y;
val b : Option[String] = y;
)", "nullary constructor cannot be reused at two types");

  // Control-flow: a non-Unit function must return on every reachable path;
  // entering a function resets the loop context.
  expect_error(R"(
def f(b : Bool) : Int {
    if (b) { return 1; }
}
)", "missing return on one path");
  expect_ok(R"(
def f(b : Bool) : Int {
    if (b) { return 1; } else { return 2; }
}
)", "if/else returns on all paths");
  expect_ok(R"(
data Option[T] = None | Some { value : T };
def f(x : Option[Int]) : Int {
    match x {
        case None => return 0;
        case Some { value } => return value;
    }
}
)", "match returns on all branches");
  expect_error(R"(
while (false) { def f() : Unit { break; } }
)", "nested function must not inherit the outer loop context");
  expect_error(R"(
def f(b : Bool) : Int {
    while (b) {
        if (b) { break; } else { return 1; }
    }
}
)", "break is not a function return");
  expect_error_containing(R"(
def f() : Unit {
    return unit;
    val bad : _ = 1;
}
)", "Type placeholder '_' is not supported",
                          "unreachable statements remain type-checked");
  expect_ok(R"(
def f() : Unit { print(1); }
)", "Unit function may fall through");

  // Binding identity: block shadowing restores the outer binding, while
  // branch-local and pattern bindings never escape their scope.
  expect_ok(R"(
val x = 1;
if (true) {
    val x = "s";
    print(x);
}
print(x + 1);
)", "block shadowing keeps the outer binding");
  expect_error(R"(
val x = 1;
if (true) {
    var y = 2;
}
print(y);
)", "block-local variable does not escape");
  expect_error(R"(
data Maybe = Some { value : Int };
match Some(1) { case Some { value } => print(value); }
print(value);
)", "pattern binding does not escape match");
  expect_ok(R"(
var y : Int;
if (true) { y = 1; } else { y = 2; }
print(y + 1);
)", "both branches initialize an outer variable");
  expect_error(R"(
var y : Int;
if (true) { y = 1; }
print(y + 1);
)", "one-sided branch does not initialize an outer variable");

  // Generic bodies are checked symbolically at definition time, including
  // functions that are never called and generic methods.
  expect_ok(R"(
def id[T](x : T) : T { return x; }
val n : Int = id(1);
)", "generic identity body");
  expect_error(R"(
def bad[T](x : T) : Int { return x; }
)", "generic body cannot treat T as Int");
  expect_error(R"(
def call[T](x : T) : Int { return x.read(); }
)", "generic body cannot call an unconstrained member");
  expect_ok(R"(
def id[T](x : T) : T { return x; }
def wrap[T](x : T) : T { return id[T](x); }
val n : Int = wrap(1);
)", "generic body calls another generic symbolically");
  expect_ok(R"(
record Box[T] { value : T }
def get[T](b : Box[T]) : T { return b.value; }
val n : Int = get(Box(1));
)", "generic body reads a generic record field");
  expect_ok(R"(
record Box[T] { value : T }
implement Box[U] {
    def get(self : Self) : U { return self.value; }
}
val n : Int = Box(1).get();
)", "generic method body keeps the owner parameter");
  expect_error(R"(
record Box[T] { value : T }
implement Box[U] {
    def bad(self : Self) : Int { return self.value; }
}
)", "generic method cannot treat U as Int");

  // Coverage is field-aware: a constrained constructor pattern does not cover
  // the whole constructor, while multiple cases and Bool fields may.
  const char* option = R"(
data Option[T] = None | Some { value : T };
)";
  expect_error(std::string(option) + R"(
def f(x : Option[Int]) : Int {
    match x {
        case Some { value = 0 } => return 1;
        case None => return 0;
    }
}
)", "field-constrained constructor is not exhaustive");
  expect_error_containing(std::string(option) + R"(
def f(x : Option[Int]) : Int {
    match x {
        case Some { value = 0 } => return 1;
        case None => return 0;
    }
}
)", "missing Some { value = _ }", "coverage witness for constrained fields");
  expect_error_containing(std::string(option) + R"(
def f(x : Option[Bool]) : Int {
    match x {
        case Some { value = true } => return 1;
        case None => return 0;
    }
}
)", "missing Some { value = false }", "coverage witness for Bool field");
  expect_ok(std::string(option) + R"(
def f(x : Option[Bool]) : Int {
    match x {
        case Some { value = true } => return 1;
        case Some { value = false } => return 0;
        case None => return 2;
    }
}
)", "multiple cases and Bool fields cover a constructor");
  expect_ok(std::string(option) + R"(
def f(x : Option[Int]) : Int {
    match x {
        case Some { value = 0 } => return 1;
        case Some { value } => return value;
        case None => return 0;
    }
}
)", "wildcard field completes constructor coverage");
  expect_error(std::string(option) + R"(
def f(x : Option[Int]) : Int {
    match x {
        case _ => return 0;
        case None => return 1;
    }
}
)", "case after wildcard is unreachable");
  expect_error(std::string(option) + R"(
def f(x : Option[Int]) : Int {
    match x {
        case None => return 0;
        case None => return 1;
        case Some { value } => return value;
    }
}
)", "exact duplicate case is unreachable");
  expect_error(R"(
def f(b : Bool) : Int {
    match b {
        case true => return 1;
        case true => return 2;
        case false => return 0;
    }
}
)", "duplicate Bool literal is unreachable");

  expect_error_containing(R"(
record R { x : Int }
def f(v : R) : Int {
  match v { case R { x = 0, x = _ } => return 1; }
}
)", "Duplicate pattern field", "repeated field cannot fake exhaustiveness");
  expect_error_containing(R"(
type Value = Int;
record R { x : Value }
val r = R(1);
type Value = String;
match r { case R { x } => print(x + "unsafe"); }
)", "changes an existing nominal type", "alias redefinition cannot reinterpret a field");
  expect_error_containing(R"(
type Value = Int;
data D[T] = Wrap { x : Tuple[T, Value] };
val d = Wrap((true, 1));
type Value = String;
)", "changes an existing nominal type", "alias change cannot reinterpret generic data");
  expect_error_containing(R"(
type Value = Int;
record R {}
implement R { def value(self : Self) : Value { return 1; } }
type Value = String;
)", "changes an existing nominal type", "alias change cannot reinterpret a method");
  expect_ok(R"(
type Value = Int;
record R { x : Value }
type Value = Bool;
val r = R(true);
type Value = Bool;
)", "unused nominal declarations keep use-site alias expansion");
  expect_ok(R"(
trait D {def n(self:Self):Int;} record One {} implement D for One {def n(self:Self):Int{return 1;}}
record Box[T : D] { x : T }
def id[T : D](x : Box[T]) : Box[T] { return x; }
type Unrelated = Int;
type Unrelated = Bool;
)",
            "unrelated aliases do not invalidate bounded symbolic instances");
  expect_error(R"(
record Size[N : Int] { value : Int }
implement Size[T] { def read(self : Self) : Int { return 0; } }
)", "implementation owner preserves parameter kinds");
  expect_error(R"(
record Size[N : Int] { value : Int }
trait Read { def read(self : Self) : Int; }
implement Read for Size[T] { def read(self : Self) : Int { return 0; } }
)", "trait implementation owner preserves parameter kinds");
  expect_error_containing(R"(
def f[N : Int](x : Int) : Int { return x; }
val n = f[Missing](1);
)", "Unknown type or const generic argument", "unused const arguments must resolve");
  expect_error_containing(R"(
def bad[T](x : T) { print(missing); return x; }
)", "Unbound variable", "uncalled generic without return annotation is checked");
  expect_error(R"(
def bad[T](x : T) { return x + 1; }
)", "unannotated generic cannot assume numeric operations");
  expect_error(R"(
def bad[T](x : T, flag : Bool) { if (flag) { return x; } }
)", "inferred generic return still requires all paths");
  expect_error_containing(R"(
def recursive[T](x : T) { return recursive(x); }
)", "requires explicit parameter and return types", "unannotated generic recursion terminates");
  expect_ok(R"(
def id[T](x : T) { val local = x; return local; }
val a : Int = id(1);
val b : String = id[String]("s");
)", "generic result inference checks locals and substitutes rigid parameters");
  expect_ok(R"(
def choose[T](x : T, flag : Bool) {
  if (flag) { return x; } else { val y = x; return y; }
}
val a : Int = choose(1, true);
)", "generic result inference checks branch bodies");
  expect_ok(R"(
def id[T](x : T) { return x; }
def forward[U](x : U) { return id(x); }
val n : Int = forward(1);
val s : String = forward("s");
)", "symbolic generic parameters can be forwarded to another generic");
  expect_error_containing(R"(
trait D {def n(self:Self):Int;} record One {} implement D for One {def n(self:Self):Int{return 1;}}
def bounded[T : D](x : T) : Unit { return unit; }
def bad[U](x : U) : Unit { return bounded[U](x); }
)",
                          "violates bound",
                          "unconstrained rigid arguments cannot bypass bounds");
  expect_ok(R"(
trait D {def n(self:Self):Int;} record One {} implement D for One {def n(self:Self):Int{return 1;}}
def bounded[T : D](x : T) : Unit { return unit; }
def forwarded[U : D](x : U) : Unit { return bounded[U](x); }
forwarded(One());
)",
            "bounded rigid arguments carry their declared evidence");
  expect_error_containing(R"(
def bad[T](x : T) { return secret; }
def caller() : Int { val secret = 1; return bad(1); }
)", "Unbound variable", "generic body cannot capture a caller local");
  expect_ok(R"(
val f = $x : Int => x;
val xs = [[1, 2]];
print(f(xs[0][0]));
)", "nested values infer without type placeholders");
  expect_error(R"(
val xs = [[1]];
val ys : Array[Array[String]] = xs;
)", "inferred nested types remain invariant");
  expect_ok(R"(
data Choice = Left | Right;
var n : Int;
match Left() { case Left => n = 1; case Right => n = 2; }
print(n);
)", "exhaustive match initializes on every branch");
  expect_error(R"(
data Choice = Left | Right;
var n : Int;
match Left() { case Left => n = 1; case Right => print(0); }
print(n);
)", "match initialization still requires every branch");
  expect_ok(R"(
data Choice = Left | Right;
def f(v : Choice) : Int {
  var n : Int;
  match v { case Left => return 0; case Right => n = 2; }
  return n;
}
def g(flag : Bool) : Int {
  var n : Int;
  if (flag) { return 0; } else { n = 2; }
  return n;
}
)", "returning branches do not erase initialization on continuing paths");
  expect_ok(R"(
val n = match (true, false) {
  case (true, _) => 1;
  case (false, _) => 2;
};
)", "top-level tuple patterns");
  expect_ok(std::string(option) + R"(
val n = match Some((true, false)) {
  case Some { value = (true, _) } => 1;
  case Some { value = (false, _) } => 2;
  case None => 3;
};
)", "nested tuple coverage");
  expect_ok(std::string(option) + R"(
val n = match Some(Some(true)) {
  case Some { value = Some { value = true } } => 1;
  case Some { value = Some { value = false } } => 2;
  case Some { value = None {} } => 3;
  case None => 4;
};
)", "recursive constructor coverage");
  expect_error_containing(std::string(option) + R"(
record R { value : Option[Int] }
val n = match R(Some(1)) { case R { value = None } => 0; };
)", "Non-exhaustive", "nested bare constructor does not bind every value");
  expect_ok(std::string(option) + R"(
val n = match (Some(1), true) {
  case (None, _) => 0;
  case (Some { value }, _) => value;
};
)", "nested bare constructors resolve before binding");
  expect_error_containing(R"(
val n = match (true, false) {
  case (true, _) => 1;
  case (false, _) => 2;
  case (_, _) => 3;
};
)", "Unreachable", "joint tuple coverage makes fallback unreachable");
  expect_error_containing(R"(
val n = match 0 { case 0 => 1; case -0 => 2; case _ => 3; };
)", "Unreachable", "integer patterns compare by value");
  expect_error_containing(R"(
data E = A | B;
val e : E = A();
val n = match e { case A => 1; case B => 2; case _ => 3; };
)",
                          "Unreachable",
                          "all enum constructors make fallback unreachable");
  expect_error(R"(
record R { x : Int }
record S { x : Int }
match R(1) { case S { x } => print(x); }
)", "record patterns preserve nominal identity");
  expect_error(std::string(option) + R"(
val value : Option[String] = Some("s");
match value { case Some { value = 0 } => print(0); case _ => print(1); }
)", "pattern literals use instantiated field types");

  // An independent finite truth table catches loss of correlations between
  // fields: each accepted row must add values, and all four values must match.
  for (int first = 0; first < 9; ++first) {
    for (int second = 0; second < 9; ++second) {
      unsigned covered = 0;
      bool reachable = true;
      std::string source = "record Flags { a : Bool, b : Bool } "
                           "val n = match Flags(true, false) { ";
      for (const int pattern : {first, second}) {
        const int a = pattern / 3, b = pattern % 3;
        unsigned values = 0;
        for (int value = 0; value < 4; ++value) {
          if ((a == 0 || (a == 2) == ((value & 2) != 0)) &&
              (b == 0 || (b == 2) == ((value & 1) != 0))) {
            values |= 1u << value;
          }
        }
        reachable = reachable && (values & ~covered) != 0;
        covered |= values;
        const auto spelling = [](int v) {
          return v == 0 ? "_" : v == 1 ? "false" : "true";
        };
        source += std::string("case Flags { a = ") + spelling(a) +
                  ", b = " + spelling(b) + " } => 0; ";
      }
      source += "};";
      expect(checked(source).ok() == (reachable && covered == 15),
             "Bool product truth table " + std::to_string(first) + "," +
             std::to_string(second));
    }
  }

  // The C++ golden exposes a typed artifact: per-node binding ids and
  // declaration targets, plus the generic instantiation chain.
  {
    const CheckResult artifact = checked(R"(
record A { x : Int }
val a = A(1);
val y = a.x;
print(y);
)");
    expect(artifact.ok(), "typed artifact sample: " + artifact.error);
    const int a_index = artifact.globals.find("a");
    expect(a_index >= 0, "typed artifact has binding a");
    const int a_id = a_index >= 0 ? artifact.globals[a_index].id : -1;
    bool saw_var = false;
    bool saw_ctor = false;
    bool saw_field = false;
    for (std::size_t i = 0; i < artifact.tree.arena.size(); ++i) {
      const Node& node = artifact.tree.arena[static_cast<NodeId>(i)];
      if (node.tag == Tag::EVar && node.text == "a") {
        saw_var = true;
        expect(artifact.expression_bindings[i] == a_id,
               "EVar a records its BindingId");
      }
      if (node.tag == Tag::ECall && !node.children.empty() &&
          artifact.tree.arena[node.children[0]].text == "A") {
        saw_ctor = true;
        expect(artifact.expression_declarations[i] >= 0,
               "constructor call records a declaration");
        expect(artifact.expression_declaration_ids[i] >= 0,
               "constructor call records an independent DeclId");
      }
      if (node.tag == Tag::EFieldAccess && node.text == "x") {
        saw_field = true;
        expect(artifact.expression_declarations[i] >= 0,
               "field access records a declaration");
        const auto target = artifact.expression_declaration_ids[i];
        expect(target >= 0, "field access records an independent member DeclId");
        bool owned_field = false;
        for (const auto& declaration : artifact.declarations)
          if (declaration.id == target)
            owned_field = declaration.kind == Tag::Field && declaration.owner >= 0;
        expect(owned_field, "field identity names a field with an owner");
      }
    }
    expect(saw_var && saw_ctor && saw_field, "typed artifact covers references");
    expect(artifact.expression_bindings.size() == artifact.tree.arena.size(),
           "binding artifact is parallel to the AST");
    expect(artifact.expression_declarations.size() == artifact.tree.arena.size(),
           "declaration artifact is parallel to the AST");
    bool concrete = true;
    for (const TypeId typ : artifact.expression_types) {
      if (typ < 0) { continue; }
      const TypeTag tag = artifact.types[typ].tag;
      if (tag == TypeTag::Unknown || tag == TypeTag::InferVar ||
          tag == TypeTag::Deferred) {
        concrete = false;
      }
    }
    expect(concrete, "accepted program has no unresolved expression types");
  }
  {
    const CheckResult artifact = checked(R"(
def id[T](x : T) : T { return x; }
val n : Int = id(1);
)");
    expect(artifact.ok(), "instantiation sample: " + artifact.error);
    bool found = false;
    for (const std::string& entry : artifact.instantiation_chain) {
      if (entry == "id") { found = true; }
    }
    expect(found, "generic instantiation chain records id");
  }

  // Independent top-level statement failures are collected while the public
  // single-error result keeps the first failure.
  {
    const CheckResult checked = mulang_frontend::check(mulang_frontend::parse(R"(
val a : Int = "x";
val b : Bool = 1;
)"));
    expect(!checked.ok(), "multi-error sample fails");
    expect(checked.diagnostics.size() >= 2,
           "independent top-level errors produce multiple diagnostics");
    bool first_a = false;
    bool second_b = false;
    for (const Diagnostic& diagnostic : checked.diagnostics) {
      if (diagnostic.message.find("a") != std::string::npos) first_a = true;
      if (diagnostic.message.find("b") != std::string::npos) second_b = true;
    }
    expect(first_a && second_b, "multi-error diagnostics name both bindings");
    expect(checked.error.find("a") != std::string::npos,
           "single-error result keeps the first failure");
    const std::string json = mulang_frontend::check_to_json(checked);
    expect(json.find("\"diagnostics\"") != std::string::npos,
           "multi-error JSON exposes the diagnostics array");
  }

  if (failures != 0) {
    std::cerr << failures << " type-system test(s) failed\n";
    return 1;
  }
  std::cout << "type-system tests: all checks passed\n";
  return 0;
}
