#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/core_templates.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include "mulang_vm/vm.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace mulang_frontend;
namespace {
void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}
core::Module lower(const std::string& source) {
  auto checked = check(parse(source));
  require(checked.ok(), checked.error);
  return core::lower(std::move(checked));
}
std::string run(core::Module module) {
  const auto result = generate_core(std::move(module));
  require(result.ok(), result.error);
  std::ostringstream output;
  auto* previous = std::cout.rdbuf(output.rdbuf());
  try {
    mulang_vm::VM vm;
    vm.execute(mulang_vm::Loader().load_bytes({result.bytes.begin(), result.bytes.end()}));
  } catch (...) { std::cout.rdbuf(previous); throw; }
  std::cout.rdbuf(previous);
  return output.str();
}
template<class F> void rejects(const core::Module& source, F mutation, const std::string& expected) {
  auto module = source;
  mutation(module);
  const auto result = generate_core(std::move(module));
  require(!result.ok() && result.bytes.empty() && result.error.find(expected) != std::string::npos,
          "expected Core rejection " + expected + ", got " + result.error);
}
}

int main() {
  try {
    auto checked_template = check(parse("def id[T](x:T):T{return x;}", "definition.ms"));
    const auto templates = core::capture_templates(checked_template);
    require(!templates.empty(), "generic definition captured");
    auto changed = templates.front();
    for (auto& node : changed.nodes) {
      node.span.source = "other/location.ms";
      node.span.origins.push_back({"import", "definition", "consumer.ms", 7, 2});
    }
    require(core::same_template_definition(templates.front(), changed),
            "diagnostic provenance does not change template identity");
    auto variable = std::find_if(changed.nodes.begin(), changed.nodes.end(),
                                [](const auto& n) { return n.tag == core::Op::Variable; });
    require(variable != changed.nodes.end(), "template contains variable reference");
    variable->text = "different";
    require(!core::same_template_definition(templates.front(), changed),
            "template comparison still rejects a changed body");
    auto module = lower(R"(
record Box { value:Int }
implement Box { def get(self:Self):Int { return self.value; } }
def id[T](x:T):T { return x; }
def add(x:Int,y:Int):Int { return x+y; }
val box=Box(id[Int](7));
print(box.get());
val plus=add(box.value); print(plus(5));
val zero=$()=>3; print(zero());
for (x in [1,2]) { print(x); }
)");
    bool ordinary=false, generic=false, method=false, lambda=false;
    for (const auto& f : module.functions) {
      ordinary |= f.kind == core::FunctionKind::Ordinary;
      generic |= f.kind == core::FunctionKind::ErasedGeneric;
      method |= f.kind == core::FunctionKind::Method;
      lambda |= f.kind == core::FunctionKind::Lambda;
    }
    require(ordinary && generic && method && lambda, "all function kinds enter Core");
    require(std::any_of(module.nodes.begin(), module.nodes.end(), [](const auto& n) { return n.tag == core::Op::TypeApply; }), "type application has an explicit Core operation");
    const auto dump = core::print(module);
    require(dump == core::print(module) && dump.find("mulang-core-v1") == 0 && dump.find("call=constructor") != std::string::npos,
            "deterministic Core dump with resolved call evidence");

    // Destroy the original executable syntax and operation tables. The Core
    // program still executes; changing a Core literal changes its output.
    module.context.tree = ParseResult{};
    module.context.expression_types.clear();
    module.context.declaration_types.clear();
    module.context.calls.clear(); module.context.members.clear();
    module.context.iterations.clear();
    for (auto& node : module.nodes) if (node.tag == core::Op::Int && node.text == "7") node.text = "8";
    require(run(module) == "8\n13\n3\n1\n2\n", "emitter consumes Core independently of source AST");

    rejects(module, [](auto& m) { m.root = -1; }, "invalid root");
    rejects(module, [](auto& m) { m.nodes[m.root].children.push_back(999999); }, "invalid child");
    rejects(module, [](auto& m) { m.nodes[m.root].children.push_back(m.root); }, "cyclic");
    rejects(module, [](auto& m) { m.nodes[m.root].tag = static_cast<core::Op>(65535); }, "invalid operation");
    rejects(module, [](auto& m) { m.calls.clear(); }, "Missing checked call");
    rejects(module, [](auto& m) { m.calls.begin()->second.result = 4; }, "Checked call disagrees");
    rejects(module, [](auto& m) { m.calls.begin()->second.argument_order[0] = 99; }, "argument order");
    rejects(module, [](auto& m) {
      for (auto& n : m.nodes) if (n.tag == core::Op::Int && n.text == "3") { n.type = 0; return; }
    }, "Missing checked expression");
    rejects(module, [](auto& m) { m.members.clear(); }, "Missing checked member");
    rejects(module, [](auto& m) {
      for (auto& v : m.members) if (v.field_index < 0) { v.dispatch = "bogus"; return; }
    }, "method dispatch");
    rejects(module, [](auto& m) { m.iterations.clear(); }, "Missing checked iteration");

    require(run(lower(R"(
var count=0;
def mark(x:Int):Int { count+=1; print(x); return x; }
record Pair { a:Int,b:Int }
val pair=Pair(b=mark(2),a=mark(1));
print(pair.a); print(pair.b); print(count);
var data=[4];
def array():Array[Int] { count+=1; return data; }
array()[0]+=3; print(data[0]); print(count);
print(false and (mark(9)==9));
)")) == "2\n1\n1\n2\n2\n7\n3\nfalse\n", "named arguments, update and short-circuit evaluation order");

    require(run(lower(R"(
def make(x:Int):Int->Int { var n=x; def step(d:Int):Int { n+=d; return n; } return step; }
val f=make(1); print(f(2)); print(f(3));
)")) == "3\n6\n", "captured mutable binding survives Core lowering");
    require(run(lower(R"(
data Option[T] = None | Some { value:T };
val make=Some; val x=make(1); val y=make(true); print(x); print(y);
)")) == "Some { value = 1 }\nSome { value = true }\n", "generic constructor alias keeps binders and instantiates each call");
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
