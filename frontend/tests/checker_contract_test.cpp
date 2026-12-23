#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/codegen.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include "mulang_vm/vm.hpp"
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace mulang_frontend;
namespace {
void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}
void accepts(const char* label, const char* source) {
  const auto result = check(parse(source));
  require(result.ok(), std::string(label) + ": " + result.error);
}
void rejects(const char* label, const char* source, const char* diagnostic) {
  const auto result = check(parse(source));
  require(!result.ok() && result.error.find(diagnostic) != std::string::npos,
          std::string(label) + ": expected " + diagnostic + ", got " + result.error);
}
void executes(const char* source, const char* expected) {
  auto checked = check(parse(source));
  require(checked.ok(), checked.error);
  const auto code = generate(std::move(checked));
  require(code.ok(), code.error);
  std::ostringstream output;
  auto* previous = std::cout.rdbuf(output.rdbuf());
  try {
    mulang_vm::VM vm;
    vm.execute(mulang_vm::Loader().load_bytes({code.bytes.begin(), code.bytes.end()}));
  } catch (...) { std::cout.rdbuf(previous); throw; }
  std::cout.rdbuf(previous);
  require(output.str() == expected, "unexpected VM output: " + output.str());
}
}
int main() {
  try {
    accepts("partial application", "def add(x:Int,y:Int):Int{return x+y;}val f:Int->Int=add(1);f(2);");
    accepts("returned closure", "def make(x:Int):Int->Int{return $y=>x+y;}val f=make(1);f(2);");
    accepts("zero arity closure return", "def make():()->Int{return $()=>3;}make()();");
    accepts("mutable captured cell", "def make():()->Int{var x=1;def next():Int{x+=1;return x;}return next;}make()();");
    accepts("capture after continuing branch initialization", "def f(b:Bool):Int{var x:Int;if(b){return 0;}else{x=1;}def get():Int{return x;}return get();}f(false);");
    accepts("branch binding identity", "var x:Int;if(true){x=1;var x=false;}else{x=2;}print(x);");
    accepts("returning match branch initialization", "def f(b:Bool):Int{var x:Int;match(b){case true=>{return 0;}case false=>{x=2;}}return x;}f(false);");
    accepts("shadowed outer return", "def f():Int{def f():Bool{return true;}return 1;}f();");
    accepts("shadowed outer branch returns", "def f():Int{def f():Bool{return true;}if(true){return 1;}else{return 2;}}f();");
    accepts("shadowed inferred outer returns", "def f(){def f():Bool{return true;}if(true){return 1;}else{return 2;}}val x:Int=f();");
    accepts("shadowed outer match returns", "def f(b:Bool):Int{def f():Bool{return true;}match(b){case true=>{return 1;}case false=>{return 2;}}}f(true);");
    accepts("shadowed outer loop returns", "def f():Int{def f():Bool{return true;}while(false){return 1;}return 2;}f();");
    accepts("function binding restored after block", "def pick():Int{return 3;}if(true){def pick():Bool{return true;}pick();}val x:Int=pick();");
    accepts("generic inferred branch closure returns", "def make[T](x:T){if(true){return $()=>x;}else{return $()=>x;}}val f:()->Int=make(3);f();");
    accepts("generic branch closure returns", "def make[T](x:T):()->T{if(true){return $()=>x;}else{return $()=>x;}}val f:()->Int=make(3);f();");
    rejects("wrong partial argument", "def add(x:Int,y:Int):Int{return x+y;}add(1)(true);", "Type mismatch in call");
    rejects("invariant partial signature", "def add(x:Int,y:Int):Int{return x+y;}val f:Bool->Int=add(1);", "Type mismatch in variable declaration");
    rejects("wrong returned closure", "def make():Int->Int{return $x=>true;}", "Type mismatch");
    rejects("wrong captured cell assignment", "var x=1;def change():Unit{x=true;return unit;}", "Type mismatch");
    rejects("captured function cell keeps its signature", "var f:Int->Int=$x=>x;def change():Unit{f=$y=>true;return unit;}", "Type mismatch");
    rejects("immutable capture assignment", "val x=1;def change():Unit{x=2;return unit;}", "immutable");
    rejects("uninitialized capture", "var x:Int;def get():Int{return x;}x=1;", "before initialization");
    rejects("branch incomplete capture initialization", "def f(b:Bool):Int{var x:Int;if(b){x=1;}def get():Int{return x;}return get();}", "before initialization");
    rejects("loop cannot establish initialization", "var x:Int;while(false){x=1;}print(x);", "before initialization");
    rejects("branch local cannot escape", "if(true){val x=1;}else{val x=2;}print(x);", "Unbound variable");
    rejects("nested function cannot break outer loop", "while(true){def f():Unit{break;}break;}", "only allowed inside loops");
    rejects("wrong shadowed outer return", "def f():Int{def f():Bool{return true;}return true;}", "Return type mismatch");
    rejects("wrong shadowed outer branch return", "def f():Int{def f():Bool{return true;}if(true){return 1;}else{return false;}}", "Return type mismatch");
    rejects("inconsistent inferred shadowed returns", "def f(){def f():Bool{return true;}if(true){return 1;}else{return false;}}f();", "Inconsistent return types");
    rejects("wrong function after scope restoration", "def pick():Int{return 3;}if(true){def pick():Bool{return true;}pick();}val x:Bool=pick();", "Type mismatch in variable declaration");
    executes("def f():Int{def f():Bool{return true;}if(true){return 1;}else{return 2;}}print(f());", "1\n");
    executes("def make():()->Int{var x=1;def next():Int{x+=1;return x;}return next;}val next=make();val other=make();print(next());print(next());print(other());", "2\n3\n2\n");
    executes("def pick():Int{return 3;}if(true){def pick():Bool{return true;}print(pick());}print(pick());", "true\n3\n");
    return 0;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
