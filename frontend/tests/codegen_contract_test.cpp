#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include "mulang_vm/vm.hpp"
#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace mulang_frontend;
namespace {
void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}
CheckResult checked() {
  auto result = check(parse(R"(
record Box[T] { value:T, flag:Bool }
record Other { value:Int, flag:Bool }
implement Box[T] { def get(self:Self):T { return self.value; }
                   def other(self:Self):T { return self.value; } }
def id[T](x:T):T { return x; }
val box=Box(flag=true,value=id(7));
val widened:Int|Bool=7;
print(box.get()); print(box.flag);
for (x in [1,2]) { print(x); }
)"));
  require(result.ok(), result.error);
  return result;
}
template<class Mutation> void rejects(Mutation mutate, const std::string& expected) {
  auto result = checked();
  mutate(result);
  const auto generated = generate(std::move(result));
  require(!generated.ok() && generated.bytes.empty() && generated.error.find(expected) != std::string::npos,
          "expected rejection " + expected + ", got " + generated.error);
}
}
int main() {
  try {
    auto generated = generate(checked());
    require(generated.ok(), generated.error);
    std::ostringstream output;
    auto* previous = std::cout.rdbuf(output.rdbuf());
    try {
      mulang_vm::VM vm;
      vm.execute(mulang_vm::Loader().load_bytes({generated.bytes.begin(), generated.bytes.end()}));
    } catch (...) { std::cout.rdbuf(previous); throw; }
    std::cout.rdbuf(previous);
    require(output.str() == "7\ntrue\n1\n2\n", "checked named/generic calls, members and iteration: " + output.str());
    auto annotations = checked();
    for (std::size_t i = 0; i < annotations.tree.arena.size(); ++i)
      if (annotations.tree.arena[i].tag == Tag::TNamedType) annotations.tree.arena[i].text = "NoSuchType";
    require(generate(std::move(annotations)).ok(), "codegen must consume checked signatures instead of parsing annotations");
    rejects([](auto& c) { c.expression_types.clear(); }, "Missing checked expression");
    rejects([](auto& c) { c.declaration_types.clear(); }, "Missing checked declaration");
    rejects([](auto& c) { c.calls.clear(); }, "Missing checked call");
    rejects([](auto& c) { c.members.clear(); }, "Missing checked member");
    rejects([](auto& c) { c.iterations.clear(); }, "Missing checked iteration");
    rejects([](auto& c) { c.conversions.clear(); }, "Missing checked conversion");
    rejects([](auto& c) { c.expected_types.clear(); }, "Missing checked expected type");
    rejects([](auto& c) { c.calls.begin()->second.result = 4; }, "Checked call disagrees");
    rejects([](auto& c) {
      auto call = std::find_if(c.calls.begin(), c.calls.end(), [](const auto& item) { return item.second.kind == CallKind::Constructor; });
      require(call != c.calls.end(), "constructor fixture");
      for (const auto& d : c.declarations)
        if (d.kind == Tag::SRecordDef && d.name == "Other") { call->second.target = d.node; return; }
      throw std::runtime_error("other constructor fixture");
    }, "Checked constructor result");

    rejects([](auto& c) { c.calls.begin()->second.argument_order[0] = 99; }, "argument order");
    rejects([](auto& c) {
      auto method = std::find_if(c.members.begin(), c.members.end(), [](const auto& m) { return m.name == "get"; });
      require(method != c.members.end(), "dispatch fixture");
      method->dispatch = "other";
    }, "Checked method dispatch");
    rejects([](auto& c) {
      auto field = std::find_if(c.members.begin(), c.members.end(), [](const auto& m) { return m.field_index == 0; });
      require(field != c.members.end(), "field fixture");
      field->field_index = 1;
    }, "Checked field offset");
    rejects([](auto& c) {
      auto method = std::find_if(c.members.begin(), c.members.end(), [](const auto& m) { return m.name == "get"; });
      require(method != c.members.end(), "method fixture");
      for (const auto& d : c.declarations)
        if (d.kind == Tag::Method && d.name == "other") { method->declaration = d.node; return; }
      throw std::runtime_error("other method fixture");
    }, "Checked method declaration");
    return 0;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
