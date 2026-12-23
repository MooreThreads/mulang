#include "mulang_frontend/codegen.hpp"

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "../src/fingerprint.hpp"
#include "mulang_frontend/cache.hpp"
#include "mulang_frontend/linker.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_vm/loader.hpp"
#include "mulang_vm/vm.hpp"
#include "mulang_tensor/backend.h"

namespace {
using namespace mulang_frontend;
namespace fs = std::filesystem;
int failures = 0;
int executions = 0;
fs::path directory;
std::string read(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot read " + path.string());
  }
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}
void write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary);
  output.write(text.data(), text.size());
  if (!output) {
    throw std::runtime_error("cannot write " + path.string());
  }
}
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}
struct Frames {
  std::string data;
  std::size_t offset = 0;
  std::string field() {
    const auto end = data.find('\n', offset);
    if (end == std::string::npos) {
      throw std::runtime_error("missing frame length");
    }
    const auto size = std::stoull(data.substr(offset, end - offset));
    offset = end + 1;
    if (size > data.size() - offset) {
      throw std::runtime_error("truncated frame");
    }
    const auto result = data.substr(offset, size);
    offset += size;
    return result;
  }
};
struct ProcessResult {
  int status;
  std::string out, error;
};
template <typename Child>
ProcessResult child_process(Child child) {
  const auto stdout_path = directory / "stdout",
             stderr_path = directory / "stderr";
  std::cout.flush();
  std::cerr.flush();
  const auto pid = fork();
  if (pid < 0) {
    throw std::runtime_error("fork failed");
  }
  if (pid == 0) {
    const int output =
        open(stdout_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    const int error =
        open(stderr_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (output < 0 || error < 0 || dup2(output, 1) < 0 || dup2(error, 2) < 0) {
      _exit(99);
    }
    close(output);
    close(error);
    try {
      const int status = child();
      std::cout.flush();
      std::cerr.flush();
      _exit(status);
    } catch (const std::exception& exception) {
      std::cerr << exception.what() << '\n';
      std::cerr.flush();
      _exit(98);
    }
  }
  int status;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      throw std::runtime_error("waitpid failed");
    }
  }
  return {WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status),
          read(stdout_path), read(stderr_path)};
}
void execute_bytes(const std::string& name, const CodegenResult& generated,
                   const std::string& expected, bool run = true,
                   bool stress_gc = false) {
  if (!generated.ok()) {
    expect(false, name + ": codegen: " + generated.error);
    return;
  }
  const auto path = directory / "program.mlgb";
  write(path, generated.bytes);
  mulang_vm::Loader loader;
  try {
    loader.load_file(path.string());
  } catch (const std::exception& error) {
    expect(false, name + ": loader: " + error.what());
    return;
  }
  if (!run) {
    return;
  }
  ++executions;
  const auto result = child_process([&]() {
    if (stress_gc) {
      setenv("MULANG_GC_STRESS", "1", 1);
    }
    mulang_vm::VM vm;
    vm.execute(loader.load_file(path.string()));
    return 0;
  });
  expect(result.status == 0 && result.out == expected,
         name + ": VM status=" + std::to_string(result.status) + " stderr=" +
             result.error + "\nexpected=" + expected + "actual=" + result.out);
}
void execute(const std::string& name, CheckResult checked,
             const std::string& expected, bool run = true,
             bool stress_gc = false) {
  if (!checked.ok()) {
    expect(false, name + ": checker: " + checked.error);
    return;
  }
  const auto generated = generate(checked);
  if (!generated.ok()) {
    expect(false, name + ": codegen: " + generated.error);
    return;
  }
  // Repeated generation must not retain mutable visitor/emitter state.
  expect(generate(checked).bytes == generated.bytes,
         name + ": deterministic bytecode");
  execute_bytes(name, generated, expected, run, stress_gc);
}
void source(const std::string& name, const std::string& text,
            const std::string& expected, bool stress_gc = false) {
  execute(name, check(parse(text)), expected, true, stress_gc);
}
void language(const fs::path& root) {
  Frames frames{read(root / "test/mulang/fixtures/language.frames")};
  int cases = 0;
  while (frames.offset < frames.data.size()) {
    const auto name = frames.field(), operation = frames.field(),
               text = frames.field(), expected = frames.field();
    ++cases;
    const auto parsed = parse(text);
    if (operation == "parse-error") {
      expect(!parsed.error.ok(), name + ": parser must reject");
      continue;
    }
    const auto checked = check(parsed);
    if (text.find("enum ") != std::string::npos && !checked.ok()) {
      // Retired runtime enum programs now require a source diagnostic; current
      // compile-time constant behavior is covered by the dedicated CLI test.
      expect(checked.error.find("Internal") == std::string::npos,
             name + ": enum migration diagnostic: " + checked.error);
      continue;
    }
    // These preserved programs relied on unchecked generic arithmetic or
    // top-level constructor redefinition. Assert their specific rejection;
    // current valid callback/constructor execution cases live in extensions().
    const std::vector<std::string> generic_arithmetic = {
        "Generic functions execute/49", "Generic functions compile/50",
        "Generic functions infer return type per instantiation/51",
        "Generic partial application infers type arguments/53",
        "Record methods execute/224", "Record repr executes/233"};
    if (std::find(generic_arithmetic.begin(), generic_arithmetic.end(), name) !=
        generic_arithmetic.end()) {
      expect(parsed.error.ok() && !checked.ok() &&
                 checked.error.find("Expected numeric type") != std::string::npos,
             name + ": unconstrained arithmetic must be rejected: " + checked.error);
      continue;
    }
    if (name == "Constructor values curry and respect shadowing in VM/212") {
      expect(parsed.error.ok() && !checked.ok() &&
                 checked.error.find("Duplicate function declaration: PairValue") !=
                     std::string::npos,
             name + ": constructor redefinition must be rejected: " + checked.error);
      continue;
    }
    if (operation == "type-error") {
      expect(!checked.ok(), name + ": checker must reject");
      continue;
    }
    expect(operation == "vm" || operation == "vm-compile",
           "known language operation");
    execute(name, checked, expected, operation == "vm");
  }
  std::cout << "C++ language fixtures: " << cases << '\n';
}
void corpus(const fs::path& root) {
  Frames frames{read(root / "test/mulang/fixtures/corpus.frames")};
  int cases = 0;
  while (frames.offset < frames.data.size()) {
    const auto path = frames.field(), expected = frames.field();
    ++cases;
    const auto linked = link("file", (root / path).string(),
                             {root.string(), (root / "stdlib").string()});
    if (!linked.ok()) {
      expect(false, path + ": linker: " + linked.tree.error.message);
      continue;
    }
    execute(path, check(linked.tree), expected);
  }
  std::cout << "C++ executable examples: " << cases << '\n';
}
std::string expand(std::string text, const std::string& case_dir,
                   const std::string& root) {
  for (const auto& replacement :
       std::vector<std::pair<std::string, std::string>>{{"${CASE}", case_dir},
                                                        {"${REPO}", root}}) {
    std::size_t at = 0;
    while ((at = text.find(replacement.first, at)) != std::string::npos) {
      text.replace(at, replacement.first.size(), replacement.second);
      at += replacement.second.size();
    }
  }
  return text;
}
void modules(const fs::path& root) {
  std::vector<fs::path> bundles;
  for (const auto& entry :
       fs::directory_iterator(root / "test/mulang/fixtures/modules")) {
    if (entry.path().extension() == ".frames") {
      bundles.push_back(entry.path());
    }
  }
  std::sort(bundles.begin(), bundles.end());
  int compiled = 0, gui = 0;
  for (const auto& bundle : bundles) {
    Frames frames{read(bundle)};
    const auto label = frames.field(), operation = frames.field(),
               entry = frames.field();
    const auto count = std::stoi(frames.field());
    std::vector<std::string> roots;
    const auto case_dir = directory / bundle.stem();
    fs::create_directories(case_dir);
    for (int i = 0; i < count; ++i) {
      roots.push_back(expand(frames.field(), case_dir.string(), root.string()));
    }
    const auto files = std::stoi(frames.field());
    std::vector<std::pair<fs::path, std::string>> materialized;
    for (int i = 0; i < files; ++i) {
      const auto path = frames.field(), text = frames.field();
      materialized.push_back(
          {case_dir / expand(path, case_dir.string(), root.string()),
           expand(text, case_dir.string(), root.string())});
      write(materialized.back().first, materialized.back().second);
    }
    const auto expected =
        expand(frames.field(), case_dir.string(), root.string());
    frames.field();
    if (operation != "vm" && operation != "vm-compile" && operation != "ui") {
      continue;
    }
    const auto linked = link(
        "file",
        (case_dir / expand(entry, case_dir.string(), root.string())).string(),
        roots);
    if (!linked.ok()) {
      expect(false, label + ": link: " + linked.tree.error.message);
      continue;
    }
    if (label == "Module import/export executes") {
      const auto checked = check(linked.tree);
      expect(!checked.ok() && checked.error.find("Expected numeric type") !=
                                 std::string::npos,
             label + ": unconstrained imported arithmetic must be rejected");
      continue;
    }
    // UI bundles still compile, but opening a display is outside headless
    // tests.
    execute(label, check(linked.tree), expected, operation == "vm");
    CacheOptions cache;
    cache.directory = (directory / "module-cache").string();
    cache.producer = "test-compiler-v1";
    const auto input =
        (case_dir / expand(entry, case_dir.string(), root.string())).string();
    const auto cold = compile_cached("file", input, roots, cache);
    const auto warm = compile_cached("file", input, roots, cache);
    expect(cold.ok() && warm.ok() && cold.bytes == warm.bytes,
           label + ": cold/warm compiled dependency equality: " + cold.error +
               warm.error);
    // Runtime fixtures can create files; replay with the original input tree.
    fs::remove_all(case_dir);
    fs::create_directories(case_dir);
    for (const auto& file : materialized) write(file.first, file.second);
    execute_bytes(label + " cached", warm, expected, operation == "vm");
    ++compiled;
    if (operation == "ui") {
      ++gui;
    }
  }
  std::cout << "C++ module bundles: " << compiled << " compiled (" << gui
            << " UI compile-only)\n";
}
void extensions() {
  source("zero arity and explicit apply",
         "val f:()->Int=$()=>42; print(f());print(f.apply()); val "
         "g:Unit->Int=$x=>7;print(g(unit));",
         "42\n42\n7\n");
  source("tuple evaluates once",
         "var n=0; def pair():Tuple[Int,Int]{n+=1;return "
         "(1,2);}val(a,b)=pair();print(a+b);print(n);",
         "3\n1\n");
  source("nested tuple pattern",
         "data O[T]=None|Some{value:T};val v:O[Tuple[Int,Int]]=Some((2,3));val "
         "x=match v{case Some{value=(a,b)}=>a+b;case None=>0;};print(x);",
         "5\n");
  source("literal match",
         "print(match 2{case 0=>0;case _=>42;}); match \"ok\"{case "
         "\"ok\"=>print(7);case _=>print(0);}",
         "42\n7\n");
  source("nested bare constructor dispatch", R"(
data Option[T] = None | Some { value : T };
def choose(v : Tuple[Option[Int], Bool]) : Int {
  return match v {
    case (None, _) => 0;
    case (Some { value }, true) => value;
    case (Some { value }, false) => 2;
  };
}
print(choose((Some(7), true)));
print(choose((Some(7), false)));
val empty : Option[Int] = None();
print(choose((empty, true)));
)", "7\n2\n0\n");
  source("match initializes continuing paths", R"(
data Choice = Left | Right;
def choose(v : Choice) : Int {
  var n : Int;
  match v { case Left => return 1; case Right => n = 2; }
  return n;
}
print(choose(Left())); print(choose(Right()));
)", "1\n2\n");
  source("inferred generic result from local binding", R"(
def id[T](x : T) { val local = x; return local; }
def forward[U](x : U) { return id(x); }
print(forward(7)); print(forward("ok"));
)", "7\nok\n");
  source("object apply partial",
         "record Add{value:Int}implement Add{def "
         "apply(self:Self,x:Int,y:Int):Int{return self.value+x+y;}}val "
         "a=Add(10);print(a(20,12));val f=a(20);print(f(12));",
         "42\n42\n");
  source("generic numeric add",
         "def add[T](a:T,b:T,op:T->T->T):T{return op(a,b);}"
         "print(add(1.5f,2.0f,$x:Float=>$y:Float=>x+y));"
         "print(add(1.5,2.0,$x:Double=>$y:Double=>x+y));"
         "print(add(1,2,$x:Int=>$y:Int=>x+y));",
         "3.5\n3.5\n3\n");
  source("generic callback partial application", R"(
def add[T](op : T -> T -> T, a : T, b : T) : T { return op(a, b); }
val inc : Int -> Int = add($x : Int => $y : Int => x + y, 1);
print(inc(2));
)", "3\n");
  source("generic record operations with explicit callbacks", R"(
record Vec3[T] { x : T, y : T, z : T }
implement Vec3[T] {
  def add(self : Self, other : Self, plus : T -> T -> T) : Self {
    return Vec3[T](plus(self.x, other.x), plus(self.y, other.y), plus(self.z, other.z));
  }
  def dot(self : Self, other : Self, plus : T -> T -> T, times : T -> T -> T) : T {
    return plus(plus(times(self.x, other.x), times(self.y, other.y)), times(self.z, other.z));
  }
}
val plus = $x : Double => $y : Double => x + y;
val times = $x : Double => $y : Double => x * y;
val a = Vec3(1.0, 2.0, 3.0);
val b = Vec3(10.0, 20.0, 30.0);
print(a.add(b, plus).x); print(a.dot(b, plus, times));
print(a.add(Vec3(100.0, 100.0, 100.1), plus));
)", "11.0\n140.0\nVec3 { x = 101.0, y = 102.0, z = 103.1 }\n");
  source("constructor currying and local shadowing", R"(
data Pair = PairValue { x : Int, y : Int };
val construct = PairValue;
val partial = construct(2);
match partial(5) { case PairValue { x, y } => print(x + y); }
data GenericPair[T] = GenericPairValue { x : T, y : T };
val generic = GenericPairValue[Int];
match generic(3)(4) { case GenericPairValue { x, y } => print(x + y); }
def shadow() : Int { val PairValue = $x : Int => x + 1; return PairValue(41); }
print(shadow());
data Counter = State { value : Int };
implement Counter {
  def value(self : Self) : Int { match self { case State { value } => return value; } }
}
val read = State(42).value; print(read());
)", "7\n7\n42\n42\n");
  source("loop closure cells",
         "val fs=new Array[Unit->Int](3,$u:Unit=>0);for(i in "
         "0:3){fs[i]=$u:Unit=>i;}print(fs[0](unit));print(fs[2](unit));",
         "0\n2\n");
  source("closure captures and tuples under moving GC",
         "def make():Unit->Int{var n=40;def step(u:Unit):Int{n+=1;return "
         "n;}return step;}"
         "val f=make();val(a,b)=(f(unit),f(unit));print(a);print(b);",
         "41\n42\n", true);
  source("staged call order",
         "var n=0;def f(a:Int):Int->Int{n+=1;return $b=>n+b;}def "
         "arg():Int{n+=10;return n;}print(f(1,arg()));print(n);",
         "22\n11\n");
  source("receiver snapshot",
         "record Box{value:Int}var b=Box(1);def change():Int{b=Box(10);return "
         "2;}print(b.value+change());",
         "3\n");
  source(
      "compound target once",
      "var n=0;val a=[1];def target():Array[Int]{n+=1;return a;}def "
      "index():Int{n+=10;return 0;}target()[index()]+=2;print(a[0]);print(n);",
      "3\n11\n");
  source("fresh visitors", "print(42);", "42\n");
  expect(!generate(check(parse("val x:Int=\"bad\";"))).ok(),
         "codegen rejects an invalid check result");
}
void current_module(const fs::path& root) {
  write(directory / "current/math.ms", R"(
module current.math;
export def add[T](combine : T -> T -> T, a : T, b : T) : T { return combine(a, b); }
export record Box[T] { value : T }
)");
  const auto input = directory / "current-main.ms";
  write(input, R"(
import current.math as math;
from current.math import add;
val f : Int -> Int -> Int = add[Int]($x : Int => $y : Int => x + y);
val b : math.Box[Int] = math.Box[Int](value = f(1, 2)); print(b.value);
)");
  const std::vector<std::string> roots{directory.string(), (root / "stdlib").string()};
  const auto linked = link("file", input.string(), roots);
  expect(linked.ok(), "current callback module links");
  if (!linked.ok()) { return; }
  execute("current callback module", check(linked.tree), "3\n");
  CacheOptions cache;
  cache.directory = (directory / "current-module-cache").string();
  cache.producer = "current-module-test-v1";
  const auto cold = compile_cached("file", input.string(), roots, cache);
  const auto warm = compile_cached("file", input.string(), roots, cache);
  expect(cold.ok() && warm.ok() && cold.bytes == warm.bytes,
         "current callback module cold/warm bytecode: " + cold.error + warm.error);
  execute_bytes("cached callback module", warm, "3\n");
}
void native(const fs::path& root) {
  const auto path = directory / "native.ms";
  auto cached = [&](const std::string& name, const std::string& expected) {
    CacheOptions cache;
    cache.directory = (directory / "native-cache").string();
    cache.producer = "test-compiler-v1";
    const std::vector<std::string> roots{root.string(),
                                         (root / "stdlib").string()};
    const auto first = compile_cached("file", path.string(), roots, cache);
    const auto second = compile_cached("file", path.string(), roots, cache);
    expect(first.ok() && second.ok() && first.bytes == second.bytes,
           name + ": cold/warm native bytecode equality: " + first.error +
               second.error);
    execute_bytes(name, second, expected);
  };
  write(path,
        "from std.tensor import F32,from_array;val "
        "x=from_array[F32,2]([1.0f,2.0f]);print(x.to_array());");
  const auto linked =
      link("file", path.string(), {root.string(), (root / "stdlib").string()});
  expect(linked.ok(), "Tensor links");
  if (linked.ok()) {
    execute("Tensor intrinsic/native", check(linked.tree), "[1.0, 2.0]\n");
  }
  cached("cached Tensor ABI", "[1.0, 2.0]\n");
  write(path,
        "from std.tensor import F64,from_array;import std.autodiff as ad;"
        "val x=from_array[F64,2]([1.0,2.0]);"
        "def objective(t:ad.Tape):Tensor[F64]{ad.watch(t,x);return x.sum();}"
        "val "
        "pass=ad.record(objective);ad.backward(pass);print(ad.grad(pass,x).to_"
        "array());");
  const auto ad =
      link("file", path.string(), {root.string(), (root / "stdlib").string()});
  expect(ad.ok(), "autodiff links");
  if (ad.ok()) {
    execute("autodiff native ABI", check(ad.tree), "[1.0, 1.0]\n");
  }
  cached("cached autodiff ABI", "[1.0, 1.0]\n");
  write(path,
        "import std.task as task;def "
        "work(ctx:task.Context[Int,Int],initial:Int):Unit{print(initial);}"
        "val t:task.Task[Int,Int]=task.spawn(work,42);print(task.join(t));");
  const auto tasks =
      link("file", path.string(), {root.string(), (root / "stdlib").string()});
  expect(tasks.ok(), "tasks link");
  if (tasks.ok()) {
    execute("task intrinsic ABI", check(tasks.tree), "42\n0\n");
  }
  cached("cached task ABI", "42\n0\n");
}
void task_regressions(const fs::path& root) {
  const auto path = directory / "task-regression.ms";
  const auto roots = std::vector<std::string>{root.string(), (root / "stdlib").string()};
  auto program = [&](const std::string& text) {
    write(path, "import std.task as task;\n" + text);
    auto linked = link("file", path.string(), roots);
    if (!linked.ok()) throw std::runtime_error("task regression link failed");
    return check(linked.tree);
  };
  auto run = [&](const std::string& name, const std::string& text,
                 const std::string& expected, const std::string& error = "", bool stress = false,
                 int task_limit = 0, int resource_bytes = 0, int resource_handles = 0) {
    const auto checked = program(text);
    expect(checked.ok(), name + ": check: " + checked.error);
    if (!checked.ok()) return;
    const auto generated = generate(checked);
    expect(generated.ok(), name + ": codegen: " + generated.error);
    if (!generated.ok()) return;
    const auto image_path = directory / "task.mlgb";
    write(image_path, generated.bytes);
    const auto result = child_process([&] {
      alarm(10); // A broken blocking budget must fail this test, not hang CTest.
      if (stress) setenv("MULANG_GC_STRESS", "1", 1);
      if (task_limit) setenv("MULANG_TASK_LIMIT", std::to_string(task_limit).c_str(), 1);
      if (resource_bytes) setenv("MULANG_RESOURCE_BYTES", std::to_string(resource_bytes).c_str(), 1);
      if (resource_handles) setenv("MULANG_RESOURCE_HANDLES", std::to_string(resource_handles).c_str(), 1);
      mulang_vm::Loader loader;
      mulang_vm::VM vm;
      vm.execute(loader.load_file(image_path.string()));
      return 0;
    });
    ++executions;
    expect(result.out == expected && (error.empty() ? result.status == 0 :
        result.status != 0 && result.error.find(error) != std::string::npos),
        name + ": status=" + std::to_string(result.status) + " stdout=" + result.out + " stderr=" + result.error);
  };
  for (const std::string type : {"Task", "Context"}) {
    const auto checked = program("val forged=task." + type + "[Int,Unit](id=1);");
    expect(!checked.ok() && checked.error.find("only be created by the runtime") != std::string::npos,
           "reject forged " + type);
  }
  run("oversized queue fails immediately", R"(
    def work(ctx:task.Context[String,Unit],n:Int):Unit{val x=task.receive_result(ctx);}
    val t=task.spawn_with(work,0,task.TaskOptions(1,1,4096,16));
    match task.send_result(t,"larger than queue") {
      case task.SendFailed{error}=>print(error.kind);case _=>print("unexpected");
    }
    task.close_input(t);print(task.join(t));
  )", "MessageTooLarge\n0\n");
  run("oversized message is not WouldBlock", R"(
    def work(ctx:task.Context[Int,Unit],n:Int):Unit{val x=task.receive_result(ctx);}
    val t=task.spawn_with(work,0,task.TaskOptions(1,1,1,4096));
    match task.try_send_result(t,42) {
      case task.SendFailed{error}=>print(error.kind);case _=>print("unexpected");
    }
    task.close_input(t);print(task.join(t));
  )", "MessageTooLarge\n0\n");
  run("raised budget accepts messages above one MiB", R"(
    def work(ctx:task.Context[Array[Int],Unit],n:Int):Unit{
      match task.receive_result(ctx){case task.TaskReceived{value}=>print(value.length());case _=>{}}
    }
    val t=task.spawn_with(work,0,task.TaskOptions(1,1,8388608,8388608));
    val result=task.send_result(t,new Array[Int](20000,0));print(task.join(t));
  )", "20000\n0\n");
  run("nested Tensor initial copies storage", R"(
    from std.tensor import F32,from_array;
    record Box{value:Tensor[F32,2]}
    def work(ctx:task.Context[Unit,Unit],box:Box):Unit{box.value.set(0,9.0f);}
    val x=from_array[F32,2]([1.0f,2.0f]);val t=task.spawn(work,Box(x));
    print(task.join(t));print(x.to_array());
  )", "0\n[1.0, 2.0]\n", "", true);
  run("Tensor messages copy storage in both directions", R"(
    from std.tensor import F32,from_array;
    record Box{value:Tensor[F32,2]}
    def work(ctx:task.Context[Box,Box],n:Int):Unit{
      match task.receive_result(ctx){case task.TaskReceived{value}=>{
        value.value.set(0,9.0f);val sent=task.emit_result(ctx,value);
      }case _=>{}}
    }
    val x=from_array[F32,2]([1.0f,2.0f]);val t=task.spawn(work,0);
    val sent=task.send_result(t,Box(x));
    match task.recv_result(t){case task.TaskReceived{value}=>print(value.value.to_array());case _=>{}}
    print(task.join(t));print(x.to_array());
  )", "[9.0, 2.0]\n0\n[1.0, 2.0]\n", "", true);
  run("shared receiver cannot mutate nested arrays", R"(
    record Box{values:Array[Int]}
    def work(ctx:task.Context[Unit,Unit],box:Box):Unit{box.values[0]=99;}
    val box=Box([1]);val t=task.spawn_shared(work,box);
    print(task.join(t));print(box.values[0]);print(task.error(t));
  )", "2\n1\nResourceAccessDenied: shared resource is read-only\n", "", true);
  run("shared sender alias cannot mutate", R"(
    def work(ctx:task.Context[Unit,Unit],values:Array[Int]):Unit{}
    val values=[1];val alias=values;val t=task.spawn_shared(work,values);
    val finished=task.join(t);alias[0]=2;
  )", "", "shared resource is read-only", true);
  run("Tensor view created before sharing stays readonly", R"(
    from std.tensor import F32,from_array;
    def work(ctx:task.Context[Unit,Unit],x:Tensor[F32,2,2]):Unit{}
    val x=from_array[F32,2,2]([1.0f,2.0f,3.0f,4.0f]);val view=x.transpose();
    val t=task.spawn_shared(work,x);val finished=task.join(t);view.set(0,0,9.0f);
  )", "", "shared resource is read-only", true);
  run("shared Tensor clone is independently mutable", R"(
    from std.tensor import F32,from_array;
    def work(ctx:task.Context[Unit,Unit],x:Tensor[F32,2]):Unit{
      val copy=x.clone();copy.set(0,9.0f);print(copy.to_array());
    }
    val x=from_array[F32,2]([1.0f,2.0f]);val t=task.spawn_shared(work,x);
    print(task.join(t));print(x.to_array());
  )", "[9.0, 2.0]\n0\n[1.0, 2.0]\n", "", true);
  run("shared payload rejects nested callable", R"(
    record Box{callback:Int->Int}
    def id(x:Int):Int{return x;}
    def work(ctx:task.Context[Unit,Unit],box:Box):Unit{}
    val t=task.spawn_shared(work,Box(id));
  )", "", "Unsupported shared payload");
  run("shared Tensor receiver cannot mutate storage", R"(
    from std.tensor import F32,from_array;
    def work(ctx:task.Context[Unit,Unit],x:Tensor[F32,2]):Unit{x.fill_uniform(1,0.0,1.0);}
    val x=from_array[F32,2]([1.0f,2.0f]);val t=task.spawn_shared(work,x);
    print(task.join(t));print(x.to_array());
  )", "2\n[1.0, 2.0]\n", "", true);
  run("SGD cannot mutate shared momentum alias", R"(
    from std.tensor import F32,from_array;
    def work(ctx:task.Context[Unit,Unit],x:Tensor[F32,2]):Unit{}
    val weights=from_array[F32,2]([1.0f,2.0f]);val grads=weights.clone();val momentum=weights.clone();
    val t=task.spawn_shared(work,momentum);val finished=task.join(t);
    weights.sgd_step(grads,momentum,0.1,0.9);
  )", "", "shared resource is read-only", true);
  run("native mutable Tensor argument checks shared storage", R"(
    from std.tensor import F32,from_array,parameter;
    def work(ctx:task.Context[Unit,Unit],x:Tensor[F32,2]):Unit{}
    val x=from_array[F32,2]([1.0f,2.0f]);val p=parameter("x",x);val data=p.read(unit);
    val t=task.spawn_shared(work,x);val finished=task.join(t);p.write(data);
  )", "", "shared resource is read-only", true);
  run("try_join publishes failure kind and message atomically", R"(
    def work(ctx:task.Context[Unit,Unit],n:Int):Unit{
      task.fail(ctx,task.TaskError("Example","failure"));
    }
    var failures=0;
    for(i in 0:200){
      val t=task.spawn(work,0);var done=false;
      while(not done){
        match task.try_join(t){
          case task.TaskRunning=>{}
          case task.TaskFinished{result}=>{
            match result{
              case task.TaskFailed{error}=>{
                if(error.kind=="Example" and error.message=="failure"){failures=failures+1;}
              }
              case _=>{}
            }
            done=true;
          }
        }
      }
    }
    print(failures);
  )", "200\n", "", false, 1);
  const auto denied_file = (directory / "worker-must-not-write").string();
  run("worker native IO denied before side effect", R"(
    import std.fs as fs;
    def work(ctx:task.Context[Unit,Unit],path:String):Unit{fs.write_text(path,"forbidden");}
    val t=task.spawn(work,")" + denied_file + R"(");
    print(task.join(t));print(fs.exists(")" + denied_file + R"("));
  )", "2\nfalse\n");
  run("worker audited math and string allowed", R"(
    import std.math as math;import std.string as str;
    def work(ctx:task.Context[Unit,Unit],n:Int):Unit{print(math.sqrt(4.0));print(str.length("ok"));}
    val t=task.spawn(work,0);print(task.join(t));
  )", "2.0\n2\n0\n");
  run("parent completion waits for descendants", R"(
    def spin(ctx:task.Context[Unit,Unit],n:Int):Unit{while(true){val x=n+1;}}
    def parent(ctx:task.Context[Unit,Unit],n:Int):Unit{val child=task.spawn(spin,0);}
    for(i in 0:50){val t=task.spawn(parent,0);val status=task.join(t);}
    print("finished");
  )", "finished\n", "", true);
  run("StartResult catches bad options and preserves the caller", R"(
    def work(ctx:task.Context[Unit,Unit],n:Int):Unit{}
    match task.spawn_with_result(work,0,task.TaskOptions(0,1,1024,1024)){
      case task.TaskStartFailed{error}=>print("rejected");case _=>print("unexpected");
    }
    match task.spawn_result(work,0){
      case task.TaskStarted{handle}=>print(task.join(handle));case _=>print("unexpected");
    }
  )", "rejected\n0\n", "", true);
  run("failed spawn move preserves ownership", R"(
    from std.tensor import F32,from_array;
    def spin(ctx:task.Context[Unit,Unit],n:Int):Unit{while(true){val x=n+1;}}
    def work(ctx:task.Context[Unit,Unit],x:task.Resource[Tensor[F32,2]]):Unit{}
    val blocker=task.spawn(spin,0);val owned=task.own(from_array[F32,2]([1.0f,2.0f]));
    match task.spawn_result(work,task.move(owned)){
      case task.TaskStartFailed{error}=>print(error.kind);case _=>print("unexpected");
    }
    task.get(owned).set(0,7.0f);print(task.get(owned).to_array());
    task.release(blocker);
  )", "TaskLimitExceeded\n[7.0, 2.0]\n", "", true, 1);
  expect(!program("val forged=task.Resource[Int]();").ok(), "Resource constructor is opaque");
  run("large shared resources bypass message-copy bytes", R"(
    from std.tensor import F32,zeros;
    def work(ctx:task.Context[Unit,Unit],resource:task.Resource[Tensor[F32,400000]]):Unit{
      print(task.get(resource).size());
    }
    val resource=task.share(zeros[F32,400000]());
    val t=task.spawn(work,resource);print(task.join(t));
  )", "400000\n0\n", "", true);
  run("unique resource move round trip", R"(
    from std.tensor import F32,from_array;
    type R=task.Resource[Tensor[F32,2]];
    def work(ctx:task.Context[R,R],n:Int):Unit{
      match task.receive_result(ctx){case task.TaskReceived{value}=>{
        task.get(value).set(0,9.0f);val sent=task.emit_result(ctx,task.move(value));
      }case _=>{}}
    }
    val owned=task.own(from_array[F32,2]([1.0f,2.0f]));val t=task.spawn(work,0);
    val sent=task.send_result(t,task.move(owned));
    match task.recv_result(t){case task.TaskReceived{value}=>print(task.get(value).to_array());case _=>{}}
    print(task.join(t));
  )", "[9.0, 2.0]\n0\n", "", true);
  run("move revokes preexisting Tensor aliases", R"(
    from std.tensor import F32,from_array;
    def work(ctx:task.Context[Unit,Unit],x:task.Resource[Tensor[F32,2,2]]):Unit{}
    val x=from_array[F32,2,2]([1.0f,2.0f,3.0f,4.0f]);val view=x.transpose();
    val owned=task.own(x);val t=task.spawn(work,task.move(owned));
    val finished=task.join(t);print(view.to_array());
  )", "", "ResourceMoved", true);
  run("failed nonblocking send retains unique ownership", R"(
    from std.tensor import F32,from_array;
    type R=task.Resource[Tensor[F32,2]];
    def spin(ctx:task.Context[R,Unit],n:Int):Unit{while(true){val x=n+1;}}
    val t=task.spawn_with(spin,0,task.TaskOptions(1,1,4096,4096));
    val first=task.share(from_array[F32,2]([0.0f,0.0f]));val sent=task.send_result(t,first);
    val second=task.own(from_array[F32,2]([1.0f,2.0f]));
    match task.try_send_result(t,task.move(second)){
      case task.SendWouldBlock=>print("full");case _=>print("unexpected");
    }
    task.get(second).set(0,7.0f);print(task.get(second).to_array());task.release(t);
  )", "full\n[7.0, 2.0]\n", "", true);
  run("failed payload validation retains unique ownership", R"(
    from std.tensor import F32,from_array;
    type R=task.Resource[Tensor[F32,2]];
    record Message{resource:R,callback:Int->Int}
    def id(x:Int):Int{return x;}
    def spin(ctx:task.Context[Message,Unit],n:Int):Unit{while(true){val x=n+1;}}
    val t=task.spawn(spin,0);val resource=task.own(from_array[F32,2]([1.0f,2.0f]));
    match task.send_result(t,Message(task.move(resource),id)){
      case task.SendFailed{error}=>print("rejected");case _=>print("unexpected");
    }
    print(task.get(resource).to_array());task.release(t);
  )", "rejected\n[1.0, 2.0]\n", "", true);
  run("shared resource close preserves other owners", R"(
    from std.tensor import F32,from_array;
    type R=task.Resource[Tensor[F32,2]];
    def work(ctx:task.Context[Unit,R],x:R):Unit{
      val sent=task.emit_result(ctx,x);task.close_resource(x);
    }
    val x=task.share(from_array[F32,2]([1.0f,2.0f]));val t=task.spawn(work,x);
    match task.recv_result(t){case task.TaskReceived{value}=>print(task.get(value).to_array());case _=>{}}
    print(task.join(t));print(task.get(x).to_array());
  )", "[1.0, 2.0]\n0\n[1.0, 2.0]\n", "", true);
  run("closed unique capability revokes raw aliases", R"(
    from std.tensor import F32,from_array;
    val x=from_array[F32,2]([1.0f,2.0f]);val r=task.own(x);task.close_resource(r);print(x.to_array());
  )", "", "ResourceClosed", true);
  run("explicit task release invalidates completed endpoints", R"(
    def work(ctx:task.Context[Unit,Unit],n:Int):Unit{}
    val t=task.spawn(work,0);val completed=task.join(t);task.release(t);print(task.join(t));
  )", "", "InvalidTaskHandle", true);
  run("resident shared input and moved result across tasks", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    type V=resident.Value[Tensor[F32,2]];type R=task.Resource[V];
    def work(ctx:task.Context[Unit,R],input:R):Unit{
      val value=resident.relu(task.get(input));val sent=task.emit_result(ctx,task.move(task.own(value)));
    }
    val region=resident.open(tensor.cpu());val x=resident.upload(region,from_array[F32,2]([-1.0f,2.0f]));
    val t=task.spawn(work,task.share(x));
    match task.recv_result(t){case task.TaskReceived{value}=>print(resident.to_host(task.get(value)).to_array());case _=>{}}
    print(task.join(t));
  )", "[0.0, 2.0]\n0\n", "", true);
  const bool has_gpu = mulang_tensor_backend_v1()->runtime->gpu_count() > 0;
  if (!has_gpu) std::cout << "SKIP: resident task GPU execution (no accessible MUSA device)\n";
  run("resident GPU owning capability transfer", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    type V=resident.Value[Tensor[F32,2]];type R=task.Resource[V];
    def work(ctx:task.Context[Unit,R],input:R):Unit{
      val output=resident.relu(task.get(input));val sent=task.emit_result(ctx,task.move(task.own(output)));
    }
    if(tensor.gpu_device_count()>0){
      val region=resident.open(tensor.gpu(0));val x=resident.upload(region,from_array[F32,2]([-1.0f,2.0f]));
      val t=task.spawn(work,task.share(x));
      match task.recv_result(t){case task.TaskReceived{value}=>print(resident.to_host(task.get(value)).to_array());case _=>{}}
      print(task.join(t));
    }else{print("unavailable");}
  )", has_gpu ? "[0.0, 2.0]\n0\n" : "unavailable\n", "", true);
  run("resident resource pins region against close", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    val region=resident.open(tensor.cpu());val x=resident.upload(region,from_array[F32,2]([1.0f,2.0f]));
    val shared=task.share(x);resident.close(region);
  )", "", "ResourceBusy", true);
  run("resident aliases are readonly after share", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    val region=resident.open(tensor.cpu());val x=resident.upload(region,from_array[F32,2]([1.0f,2.0f]));
    val alias=resident.retain(region,x);val shared=task.share(x);resident.copy_rows(0,x,alias);
  )", "", "shared resource is read-only", true);
  run("forged resident integers cannot act as capabilities", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    val forged=resident.Region(1,tensor.cpu());resident.synchronize(forged);
  )", "", "InvalidResourceHandle", true);
  run("resource byte admission is independent of queue bytes", R"(
    from std.tensor import F32,zeros;val x=task.own(zeros[F32,4]());
  )", "", "ResourceBudgetExceeded", true, 0, 8);
  run("resource handle admission is bounded", R"(
    from std.tensor import F32,zeros;
    val a=task.share(zeros[F32,2]());val b=task.share(zeros[F32,2]());
  )", "", "ResourceBudgetExceeded", true, 0, 0, 1);
  run("explicit unique close releases resource byte admission", R"(
    from std.tensor import F32,zeros;
    val a=task.own(zeros[F32,4]());task.close_resource(a);
    val b=task.own(zeros[F32,4]());print(task.get(b).size());
  )", "4\n", "", true, 0, 16);
  run("resident unique close releases its pin and region", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    val region=resident.open(tensor.cpu());val x=resident.upload(region,from_array[F32,2]([1.0f,2.0f]));
    val r=task.own(x);task.close_resource(r);resident.close(region);print("closed");
  )", "closed\n", "", true);
  run("queued move discard releases bytes despite stale sender aliases", R"(
    from std.tensor import F32,zeros;
    type R=task.Resource[Tensor[F32,4]];
    def spin(ctx:task.Context[R,Unit],n:Int):Unit{while(true){val x=n+1;}}
    val t=task.spawn(spin,0);val resource=task.own(zeros[F32,4]());
    val sent=task.send_result(t,task.move(resource));task.release(t);
    val next=task.own(zeros[F32,4]());print(task.get(next).size());
  )", "4\n", "", true, 0, 16);
  run("shared resident output outlives its creator and region owner", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    type R=task.Resource[resident.Value[Tensor[F32,2]]];
    def work(ctx:task.Context[Unit,R],n:Int):Unit{
      val region=resident.open(tensor.cpu());val x=resident.upload(region,from_array[F32,2]([1.0f,2.0f]));
      val sent=task.emit_result(ctx,task.share(x));
    }
    val t=task.spawn(work,0);print(task.join(t));
    match task.recv_result(t){case task.TaskReceived{value}=>print(resident.to_host(task.get(value)).to_array());case _=>{}}
  )", "0\n[1.0, 2.0]\n", "", true);
  run("every region of a retained resident capability is pinned", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    val a=resident.open(tensor.cpu());val b=resident.open(tensor.cpu());
    val x=resident.upload(a,from_array[F32,2]([1.0f,2.0f]));val first=task.share(x);
    val y=resident.retain(b,x);val second=task.share(y);resident.close(b);
  )", "", "ResourceBusy", true);
  run("round trip ownership does not revive old aliases", R"(
    from std.tensor import F32,from_array;type R=task.Resource[Tensor[F32,2]];
    def work(ctx:task.Context[Unit,R],x:R):Unit{val sent=task.emit_result(ctx,task.move(x));}
    val x=from_array[F32,2]([1.0f,2.0f]);val t=task.spawn(work,task.move(task.own(x)));
    match task.recv_result(t){case task.TaskReceived{value}=>print(task.get(value).to_array());case _=>{}}
    val finished=task.join(t);print(x.to_array());
  )", "[1.0, 2.0]\n", "ResourceMoved", true);
  run("native handle wrappers cannot masquerade as resident Value", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    record Wrapped { handle:Int }
    val region=resident.open(tensor.cpu());val x=resident.upload(region,from_array[F32,2]([1.0f,2.0f]));
    val invalid=task.share(Wrapped(x.handle));
  )", "", "Unsupported shared payload", true);
  run("resident capability validates the Value wrapper before projection", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    val region=resident.open(tensor.cpu());val x=resident.upload(region,from_array[F32,2]([1.0f,2.0f]));
    val fake=resident.Value[Tensor[F32,2]](x.handle,resident.Region(1,tensor.cpu()),[2]);
    val invalid=task.share(fake);
  )", "", "InvalidResourceHandle", true);

  run("concurrent resident readers reclaim temporary alias handles", R"(
    import std.tensor as tensor;import std.tensor.resident as resident;
    from std.tensor import F32,from_array;
    type R=task.Resource[resident.Value[Tensor[F32,2]]];
    def work(ctx:task.Context[Unit,Int],input:R):Unit{
      val x=task.get(input);
      for(i in 0:35){val alias=resident.retain(x.region,x);val index=resident.argmax(alias);}
      val sent=task.emit_result(ctx,resident.argmax(x));
    }
    val region=resident.open(tensor.cpu());val shared=task.share(resident.upload(region,from_array[F32,2]([1.0f,2.0f])));
    val a=task.spawn(work,shared);val b=task.spawn(work,shared);
    match task.recv_result(a){case task.TaskReceived{value}=>print(value);case _=>{}}
    match task.recv_result(b){case task.TaskReceived{value}=>print(value);case _=>{}}
    print(task.join(a));print(task.join(b));
  )", "1\n1\n0\n0\n", "", true);

}

void bytecode_contract() {
  const auto scalar = generate(check(parse("print(42);")));
  const auto tuple = generate(check(parse("val(a,b)=(1,2);print(a+b);")));
  expect(scalar.ok() && tuple.ok(), "version contract programs compile");
  if (!scalar.ok() || !tuple.ok()) {
    return;
  }
  expect(scalar.bytes.at(6) == 5 && tuple.bytes.at(6) == 5,
         "MLBC version includes the shared type contract");
  const auto path = directory / "version.mlgb";
  auto future = tuple.bytes;
  future[6] = 9;
  write(path, future);
  mulang_vm::Loader loader;
  bool rejected = false;
  try {
    loader.load_file(path.string());
  } catch (const mulang_vm::LoadError&) {
    rejected = true;
  }
  expect(rejected, "future MLBC version rejected");
  write(path, tuple.bytes);
  auto image = loader.load_file(path.string());
  auto& entry = image.codes.front();
  entry.register_count = 3;
  entry.instructions.clear();
  auto emit = [&](mulang_vm::Opcode op, std::initializer_list<int> operands) {
    entry.instructions.push_back(static_cast<std::uint8_t>(op));
    for (const int operand : operands) {
      entry.instructions.push_back(operand & 255);
      entry.instructions.push_back((operand >> 8) & 255);
    }
  };
  emit(mulang_vm::Opcode::LoadUnit, {0});
  emit(mulang_vm::Opcode::MakeTuple, {1, 1, 0});
  emit(mulang_vm::Opcode::LoadField, {2, 1, 1});
  emit(mulang_vm::Opcode::Return, {2});
  const auto result = child_process([&]() {
    mulang_vm::VM vm;
    vm.execute(image);
    return 0;
  });
  expect(result.status == 98 &&
             result.error.find("LOAD_FIELD tuple index out of range") !=
                 std::string::npos,
         "invalid tuple projection throws a VM error: " + result.error);
}

void compiled_libraries(const fs::path& root) {
  expect(fingerprint("") ==
             "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
         "SHA-256 empty input");
  expect(fingerprint("abc") ==
             "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
         "SHA-256 known vector");
  const auto folder = directory / "precompiled",
             dependency = folder / "pkg/helper.ms",
             library_path = folder / "pkg/api.ms", input = folder / "main.ms";
  const std::string helper =
      "module pkg.helper;export def increment(x:Int):Int{return x+1;}";
  const std::string library_source =
      "module pkg.api;from pkg.helper import increment;"
      "export record Box{var value:Int}"
      "export trait Value{def get(self:Self):Int;}"
      "implement Value for Box{def get(self:Self):Int{return self.value;}}"
      "export data O[T]=None|Some{value:T};"
      "export type Count=Int;"
      "export var counter:Count=40;print(\"initialize\");"
      "export def next():Int{counter=increment(counter);return counter;}"
      "export def make():Unit->Int{var n=0;def step(u:Unit):Int{n+=1;return "
      "n;}return step;}"
      "export def identity[T](x:T):T{return x;}";
  write(dependency, helper);
  write(library_path, library_source);
  write(
      input,
      "from pkg.api import Box,Value,O,None,Some,Count,next,make,identity;"
      "record Local{value:Int}val local=Local(7);val "
      "b=Box(identity(local.value));"
      "val as_trait:Value=b;print(as_trait.get());print(next());print(next());"
      "val f=make();print(f(unit));print(f(unit));"
      "val v:O[Count]=Some(9);print(match v{case Some{value=x}=>x;case "
      "None=>0;});");
  const std::vector<std::string> roots{folder.string(), root.string(),
                                       (root / "stdlib").string()};
  const auto generated = build_library("module", "pkg.api", roots);
  expect(generated.ok(), "precompile library: " + generated.error);
  if (!generated.ok()) return;
  const auto restored = read_compiled_library(generated.bytes);
  const auto before = mulang_vm::Loader().load_bytes(std::vector<std::uint8_t>(
      generated.bytes.begin(), generated.bytes.end()));
  // Neither direct nor transitive dependency source exists during import.
  fs::remove(dependency);
  fs::remove(library_path);
  const auto linked =
      link_with_modules("file", input.string(), roots, restored.modules);
  expect(linked.ok(), "binary import without any dependency source: " +
                          linked.tree.error.message);
  if (linked.ok()) {
    const auto checked = check_with_base(linked.tree, restored.checker);
    expect(checked.ok(),
           "binary types, generic templates and traits restored: " +
               checked.error);
    if (checked.ok()) {
      for (std::size_t i = 0; i < restored.checker.types.size(); ++i) {
        const auto& old_type = restored.checker.types[i];
        const auto& new_type = checked.types[i];
        expect(old_type.tag == new_type.tag && old_type.text == new_type.text &&
                   old_type.children == new_type.children,
               "cached checked type IDs remain stable");
      }
      const auto executable = generate_with_library(checked, restored);
      execute_bytes(
          "binary library initialization, closures, types and generics",
          executable, "initialize\n7\n41\n42\n1\n2\n9\n", true, true);
      if (executable.ok()) {
        const auto after =
            mulang_vm::Loader().load_bytes(std::vector<std::uint8_t>(
                executable.bytes.begin(), executable.bytes.end()));
        expect(after.entry.entry_code_id != before.entry.entry_code_id,
               "new entry is distinct from the library initializer");
        for (const auto& code : after.codes) {
          expect((code.flags & 1u) ==
                     (code.code_id == after.entry.entry_code_id ? 1u : 0u),
                 "entry flag follows the appended executable entry");
        }
        for (const auto& old_code : before.codes) {
          const auto code = std::find_if(
              after.codes.begin(), after.codes.end(), [&](const auto& item) {
                return item.code_id == old_code.code_id;
              });
          expect(
              code != after.codes.end() &&
                  code->instructions == old_code.instructions &&
                  code->const_refs == old_code.const_refs,
              "cached function IDs and instruction bytes are reused unchanged");
        }
        expect(after.record_types.size() > before.record_types.size(),
               "new record types appended to cached types");
        for (std::size_t i = 0; i < before.record_types.size(); ++i) {
          expect(
              before.record_types[i].type_id == after.record_types[i].type_id &&
                  before.record_types[i].name_sid ==
                      after.record_types[i].name_sid &&
                  before.record_types[i].field_name_sids ==
                      after.record_types[i].field_name_sids,
              "cached runtime type IDs and layout remain stable");
        }
      }
    }
  }
  auto bad = generated.bytes;
  bad[bad.size() / 2] ^= 1;
  bool rejected = false;
  try {
    read_compiled_library(bad);
  } catch (const std::exception&) {
    rejected = true;
  }
  expect(rejected, "corrupted bytecode library rejected by checksum");
  rejected = false;
  try {
    read_compiled_library(
        generated.bytes.substr(0, generated.bytes.size() - 1));
  } catch (const std::exception&) {
    rejected = true;
  }
  expect(rejected, "truncated bytecode library rejected");
  write(dependency, helper);
  write(library_path, library_source);
  CacheOptions options;
  options.directory = (directory / "producer-cache").string();
  options.producer = "compiler-v1";
  const auto first = compile_cached("file", input.string(), roots, options);
  options.producer = "compiler-v2";
  const auto second = compile_cached("file", input.string(), roots, options);
  int artifacts = 0;
  if (fs::exists(options.directory)) {
    for (const auto& item : fs::directory_iterator(options.directory))
      if (item.path().extension() == ".mlgb") ++artifacts;
  }
  expect(first.ok() && second.ok() && artifacts == 2,
         "compiler identity isolates dependency caches");
  options.directory = (directory / "blocked-cache").string();
  write(options.directory, "a file occupies the cache directory");
  expect(compile_cached("file", input.string(), roots, options).ok(),
         "unavailable automatic cache does not block compilation");
}
void cli(const fs::path& root, const std::string& frontend) {
  const auto source_path = directory / "input 中文\n.ms",
             output_path = directory / "output 中文\n.mlgb";
  write(source_path, "print(42);");
  // Poison every bootstrap override: the new entry points must not read them.
  setenv("MULANG_CLI_BYTECODE", "/nonexistent/self-hosted-compiler", 1);
  setenv("MULANG_PARSER_BYTECODE", "/nonexistent/self-hosted-parser", 1);
  setenv("MULANG_CHECKER_BYTECODE", "/nonexistent/self-hosted-checker", 1);
  auto invoke = [&](const std::vector<std::string>& arguments,
                    const std::string& executable) {
    return child_process([&]() {
      std::vector<char*> argv{const_cast<char*>(executable.c_str())};
      for (const auto& argument : arguments) {
        argv.push_back(const_cast<char*>(argument.c_str()));
      }
      argv.push_back(nullptr);
      execv(executable.c_str(), argv.data());
      return 97;
    });
  };

  const auto cached_folder = directory / "cli-cached",
             helper = cached_folder / "helper.ms",
             api = cached_folder / "api.ms", app = cached_folder / "main.ms",
             artifact = cached_folder / "prebuilt.mlgb";
  const std::string helper_source =
      "module helper;export def value():Int{return 40;}";
  const std::string api_source =
      "module api;from helper import value;export def answer(x:Int):Int{return "
      "value()+x;}";
  const std::string app_source = "from api import answer;print(answer(2));";
  write(helper, helper_source);
  write(api, api_source);
  write(app, app_source);
  auto call = [&](std::vector<std::string> args) {
    return invoke(args, frontend);
  };
  setenv("MULANG_CACHE_TRACE", "1", 1);
  auto cold = call({app.string()});
  expect(cold.status == 0 && cold.out == "42\n" &&
             cold.error.find("cache miss:") != std::string::npos,
         "automatic cold dependency cache: " + cold.error);
  auto warm = call({app.string()});
  expect(warm.status == 0 && warm.out == "42\n" &&
             warm.error.find("cache hit:") != std::string::npos,
         "automatic warm dependency cache: " + warm.error);
  auto typed = call({"--check", app.string()});
  expect(
      typed.status == 0 && typed.error.find("cache hit:") != std::string::npos,
      "typechecking also restores bytecode type IDs: " + typed.error);
  write(app, app_source + "print(answer(3));");
  warm = call({app.string()});
  expect(warm.status == 0 && warm.out == "42\n43\n" &&
             warm.error.find("cache hit:") != std::string::npos,
         "editing entry body preserves dependency cache");
  write(app, app_source);
  const auto stamp = fs::last_write_time(helper);
  write(helper, "module helper;export def value():Int{return 41;}");
  fs::last_write_time(helper, stamp);
  auto changed = call({app.string()});
  expect(
      changed.status == 0 && changed.out == "43\n" &&
          changed.error.find("cache miss:") != std::string::npos,
      "same-size same-timestamp transitive edit invalidates by content hash: " +
          changed.error);
  const auto bypass = call({"--no-cache", app.string()});
  expect(bypass.status == 0 && bypass.out == "43\n" &&
             bypass.error.find("cache ") == std::string::npos,
         "explicit cache bypass");
  auto built = call({"--root", cached_folder.string(), "--build-library",
                     artifact.string(), "api"});
  expect(built.status == 0 && built.out.empty(),
         "precompile module CLI: " + built.error);
  fs::remove(helper);
  fs::remove(api);
  auto binary = call({"--library", artifact.string(), app.string()});
  expect(
      binary.status == 0 && binary.out == "43\n",
      "CLI imports compiled code without dependency sources: " + binary.error);
  typed = call({"--library", artifact.string(), "--check", app.string()});
  expect(
      typed.status == 0,
      "CLI restores checked types without dependency sources: " + typed.error);
  write(app, "from api import answer;print(answer(\"wrong\"));");
  typed = call({"--library", artifact.string(), "--check", app.string()});
  expect(
      typed.status != 0 && typed.out.find("Type mismatch") != std::string::npos,
      "cached function signature rejects wrong argument type");
  auto inspected = call({"--inspect-library", artifact.string()});
  expect(inspected.status == 0 &&
             inspected.out.find("MLBC C++ library:") != std::string::npos,
         "inspect embedded library types and modules");
  write(helper, helper_source);
  write(api, api_source);
  write(app, app_source);
  // Restore the original dependency bytes, then corrupt the generated cache.
  auto rebuilt = call({app.string()});
  expect(rebuilt.status == 0, "cache rebuild after dependency rollback");
  const auto marker = rebuilt.error.find("cache miss: ");
  if (marker != std::string::npos) {
    auto filename = rebuilt.error.substr(marker + 12);
    filename = filename.substr(0, filename.find('\n'));
    write(filename, "broken cache");
    rebuilt = call({app.string()});
    expect(rebuilt.status == 0 && rebuilt.out == "42\n" &&
               rebuilt.error.find("cache miss:") != std::string::npos,
           "corrupt automatic cache rebuilds safely: " + rebuilt.error);
  } else
    expect(false, "rollback rebuild reports a cache miss");
  const auto fallback = directory / "fallback-modules";
  write(fallback / "helper.ms",
        "module helper;export def value():Int{return 10;}");
  fs::remove(helper);
  auto shadow = call({"--root", fallback.string(), app.string()});
  expect(shadow.status == 0 && shadow.out == "12\n",
         "dependency initially resolves from a later module root");
  write(helper, helper_source);
  shadow = call({"--root", fallback.string(), app.string()});
  expect(shadow.status == 0 && shadow.out == "42\n" &&
             shadow.error.find("cache miss:") != std::string::npos,
         "new higher-priority dependency invalidates cached path resolution");
  unsetenv("MULANG_CACHE_TRACE");
  auto result = invoke({source_path.string()}, (root / "bin/mlc").string());
  expect(result.status == 0 && result.out == "42\n",
         "default bin/mlc uses C++: " + result.error);
  result = invoke({"--frontend", "cpp", "--backend", "vm", "examples.fact"},
                  (root / "bin/mlc").string());
  expect(result.status == 0 && result.out == "720\n",
         "explicit C++ frontend and module entry: " + result.error);
  result =
      invoke({"--write-bytecode", output_path.string(), source_path.string()},
             frontend);
  expect(result.status == 0 && result.out.empty(),
         "write bytecode CLI: " + result.error);
  const auto image = read(output_path);
  result = invoke({"--emit-bytecode", source_path.string()}, frontend);
  expect(result.status == 0 && result.out == image,
         "emit/write produce identical bytes");
  for (const std::vector<std::string>& args :
       std::vector<std::vector<std::string>>{
           {"--check", "--emit-bytecode", source_path.string()},
           {"--write-bytecode"},
           {"--frontend", "mulang", source_path.string()},
           {"--backend", "python", source_path.string()},
           {"--unknown", source_path.string()}}) {
    expect(invoke(args, frontend).status == 2,
           "invalid CLI options are rejected");
  }
}
}  // namespace
int main(int argc, char** argv) {
  if (argc != 4 && !(argc == 5 && std::string(argv[4]) == "--tasks")) {
    std::cerr << "usage: frontend-codegen-test ROOT FRONTEND EXT_DIR [--tasks]\n";
    return 2;
  }
  std::string pattern =
      (fs::temp_directory_path() / "mulang-cpp-codegen-XXXXXX").string();
  std::vector<char> path(pattern.begin(), pattern.end());
  path.push_back(0);
  if (!mkdtemp(path.data())) {
    return 2;
  }
  directory = path.data();
  struct Cleanup {
    ~Cleanup() {
      std::error_code error;
      fs::remove_all(directory, error);
    }
  } cleanup;
  try {
    const auto root = fs::absolute(argv[1]);
    setenv("MULANG_EXT_PATH", argv[3], 1);
    setenv("MULANG_CPP_FRONTEND", argv[2], 1);
    setenv("MULANG_VM", (fs::path(argv[3]) / "mulang-vm").c_str(), 1);
    setenv("MULANG_CACHE_DIR", (directory / "cli-cache").c_str(), 1);
    if (argc == 5) {
      task_regressions(root);
    } else {
      language(root);
      corpus(root);
      modules(root);
      current_module(root);
      extensions();
      native(root);
      bytecode_contract();
      compiled_libraries(root);
      cli(root, argv[2]);
    }
    std::cout << "C++ codegen: " << executions << " VM executions, " << failures
              << " failure(s)\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return failures == 0 ? 0 : 1;
}
