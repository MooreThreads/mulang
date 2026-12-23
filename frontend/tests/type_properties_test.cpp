// Property-style regressions for the C++ type system: union normalization is
// order/nesting/duplicate insensitive, composite types stay invariant, and a
// successful check never leaves Unknown/InferVar/Deferred/Error in the public
// result.
#include <algorithm>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "mulang_frontend/checker.hpp"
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

CheckResult checked(const std::string& source) {
  return check(parse(source));
}

bool concrete_state(const CheckResult& result) {
  for (const Binding& binding : result.globals.items()) {
    const TypeTag tag = result.types[binding.type].tag;
    if (tag == TypeTag::Unknown || tag == TypeTag::InferVar ||
        tag == TypeTag::Deferred || tag == TypeTag::Error) {
      return false;
    }
  }
  for (const TypeId type : result.expression_types) {
    if (type < 0) continue;
    const TypeTag tag = result.types[type].tag;
    if (tag == TypeTag::Unknown || tag == TypeTag::InferVar ||
        tag == TypeTag::Deferred || tag == TypeTag::Error) {
      return false;
    }
  }
  return true;
}

std::string global_type(const CheckResult& result, const std::string& name) {
  const int index = result.globals.find(name);
  return index < 0 ? "<missing>"
                   : type_json(result.types, result.globals[index].type);
}

struct Member {
  const char* type;
  const char* value;
};

const std::vector<Member> kMembers = {
    {"Int", "1"},       {"Float", "1.5f"}, {"Double", "1.5"},
    {"Bool", "true"},   {"String", "\"x\""}, {"Unit", "unit"},
};

const char* literal_for(const std::string& type) {
  for (const Member& member : kMembers) {
    if (type == member.type) return member.value;
  }
  return "0";
}

std::string join(const std::vector<std::string>& values, const char* sep) {
  std::string out;
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i) out += sep;
    out += values[i];
  }
  return out;
}

std::string sorted_key(std::vector<std::string> values) {
  std::sort(values.begin(), values.end());
  return join(values, ",");
}

void union_properties() {
  std::mt19937_64 rng(0x5eed);
  std::map<std::string, std::string> canonical;
  for (int iteration = 0; iteration < 200; ++iteration) {
    std::vector<std::string> values;
    const int count = 2 + static_cast<int>(rng() % 4);
    for (int i = 0; i < count; ++i) {
      values.push_back(kMembers[rng() % kMembers.size()].type);
    }
    std::shuffle(values.begin(), values.end(), rng);
    const std::string type_text = join(values, " | ");
    const std::string value = literal_for(values[0]);
    const std::string source = "type U = " + type_text +
                               "; val x : U = " + value + ";";
    const CheckResult result = checked(source);
    const std::string label = "union " + type_text;
    expect(result.ok(), label + ": " + result.error);
    if (!result.ok()) continue;
    expect(concrete_state(result), label + ": unresolved public state");
    const std::string key = sorted_key(values);
    const std::string json = global_type(result, "x");
    auto found = canonical.find(key);
    if (found == canonical.end()) {
      canonical.emplace(key, json);
    } else {
      expect(found->second == json,
             label + ": union normalization differs: " + json + " vs " +
                 found->second);
    }
  }

  const CheckResult nested = checked(
      "type U = ((Bool | Int) | (Float | Int)); val x : U = true;");
  expect(nested.ok(), "nested union: " + nested.error);
  if (nested.ok()) {
    expect(global_type(nested, "x") ==
               "[\"Union\",[[\"Int\",[]],[\"Float\",[]],[\"Bool\",[]]]]",
           "nested union normalizes to the member set: " +
               global_type(nested, "x"));
  }
  const CheckResult duplicate =
      checked("type U = Int | Int; val x : U = 1;");
  expect(duplicate.ok(), "duplicate union: " + duplicate.error);
  if (duplicate.ok()) {
    expect(global_type(duplicate, "x") == "[\"Int\",[]]",
           "single-member union collapses");
  }
}

void invariance_properties() {
  const std::vector<Member> members = {
      {"Int", "1"}, {"Float", "1.5f"}, {"Double", "1.5"}, {"Bool", "true"}};
  for (const Member& a : members) {
    for (const Member& b : members) {
      if (std::string(a.type) == b.type) continue;
      const std::string source =
          std::string("val xs : Array[") + a.type + "] = [" + a.value +
          "]; val ys : Array[" + b.type + "] = xs;";
      expect(!checked(source).ok(),
             std::string("Array invariance failed for ") + a.type + " -> " +
                 b.type);
      const std::string boxed =
          std::string("record Box[T] { value : T } val x : Box[") + a.type +
          "] = Box(" + a.value + "); val y : Box[" + b.type + "] = x;";
      expect(!checked(boxed).ok(),
             std::string("generic invariance failed for ") + a.type + " -> " +
                 b.type);
    }
    const std::string union_array =
        std::string("type U = ") + a.type +
        " | String; val xs : Array[" + a.type + "] = [" + a.value +
        "]; val ys : Array[U] = xs;";
    expect(!checked(union_array).ok(),
           std::string("union Array invariance failed for ") + a.type);
  }
}

void valid_properties() {
  const std::vector<std::string> sources = {
      "data Option[T] = None | Some { value : T };"
      "val x : Option[Int] = None();",
      "def id[T](x : T) : T { return x; } val n : Int = id(1);",
      "record Box[T] { value : T } val b : Box[Int] = Box(1);"
      "val n : Int = b.value;",
      "val pair : Tuple[(Int), (String)] = (1, \"x\");"
      "val (a, b) = pair; val n : Int = a;",
      "type U = Int | Float | Double;"
      "val values : Array[U] = [1, 1.5f, 1.5];",
  };
  for (const std::string& source : sources) {
    const CheckResult result = checked(source);
    expect(result.ok(), "valid property source: " + result.error + " | " +
                            source);
    if (result.ok()) {
      expect(concrete_state(result),
             "valid property source leaves unresolved state");
    }
  }
}

void invalid_properties() {
  const std::vector<std::string> sources = {
      "val x : Int = \"bad\";",
      "def f(b : Bool) : Int { if (b) { return 1; } }",
      "type U = Int | Float; val xs : Array[Int] = [1];"
      "val ys : Array[U] = xs;",
      "data Option[T] = None | Some { value : T };"
      "def f(x : Option[Int]) : Int {"
      "match x { case Some { value = 0 } => return 1; case None => return 0;"
      "} }",
      "def bad[T](x : T) : Int { return x; }",
  };
  for (const std::string& source : sources) {
    expect(!checked(source).ok(), "invalid property source accepted: " + source);
  }
}

}  // namespace

int main() {
  union_properties();
  invariance_properties();
  valid_properties();
  invalid_properties();
  if (failures != 0) {
    std::cerr << failures << " type property check(s) failed\n";
    return 1;
  }
  std::cout << "type property tests: all checks passed\n";
  return 0;
}
