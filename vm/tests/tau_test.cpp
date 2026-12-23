#include "mulang_vm/external_abi.h"

#include <cerrno>
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
void check(bool condition, const std::string& message) {
  if (!condition) { throw std::runtime_error(message); }
}
void write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path()); std::ofstream stream(path, std::ios::binary);
  stream << text; check(bool(stream), "cannot write " + path.string());
}
std::string read(const fs::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}
MLGExtValue string_value(const std::string& value) {
  MLGExtValue result{}; result.tag = MLG_EXT_STRING;
  result.as.string = {value.data(), static_cast<uint32_t>(value.size())}; return result;
}
MLGExtValue int_value(int64_t value) {
  MLGExtValue result{}; result.tag = MLG_EXT_I64; result.as.i64 = value; return result;
}
void test_toml(const char* library) {
  void* handle = dlopen(library, RTLD_NOW | RTLD_LOCAL);
  check(handle != nullptr, "cannot load TOML extension");
  auto init = reinterpret_cast<const MLGExtModule* (*)()>(dlsym(handle, "mulang_ext_init_v1"));
  check(init != nullptr, "TOML extension has no entry point"); const auto* module = init();
  const auto invoke = [module](const std::string& name, const std::vector<MLGExtValue>& args, bool success = true) {
    for (uint32_t i = 0; i < module->function_count; ++i) {
      const auto& function = module->functions[i];
      if (name == function.name) {
        MLGExtValue result{}; MLGExtError error{};
        const bool actual = function.call(args.data(), args.size(), &result, &error);
        check(actual == success, name + ": " + (error.message ? error.message : "unexpected result")); return result;
      }
    }
    throw std::runtime_error("missing TOML function: " + name);
  };
  const std::string source = "inline.toml";
  const std::string document = "title = \"\"\"你好\nworld\"\"\"\ncount = 0x2a\nflag = true\npi = 1.5\n"
      "date = 2026-10-15\ntime = 12:34:56\nstamp = 2026-10-15T12:34:56Z\n"
      "nested.\"a.b\" = 'literal'\nitems = [{name='one'}, {name='two'}]\n";
  const auto root = invoke("parse", {string_value(document), string_value(source)});
  check(root.as.i64 > 0, "valid full TOML syntax must parse");
  const auto get = [&invoke](MLGExtValue node, const std::string& key) { return invoke("get", {node, string_value(key)}); };
  check(invoke("integer", {get(root, "count")}).as.i64 == 42, "TOML integer");
  check(invoke("boolean", {get(root, "flag")}).as.boolean, "TOML boolean");
  check(invoke("floating", {get(root, "pi")}).as.f64 == 1.5, "TOML float");
  auto text = invoke("text", {get(root, "title")});
  check(std::string(text.as.string.data, text.as.string.length) == "你好\nworld", "multiline UTF-8 TOML");
  for (const std::string key : {"date", "time", "stamp"}) {
    auto kind = invoke("kind", {get(root, key)});
    check(std::string(kind.as.string.data, kind.as.string.length) == (key == "stamp" ? "datetime" : key), "TOML temporal type");
  }
  const auto nested = get(root, "nested"); text = invoke("text", {get(nested, "a.b")});
  check(std::string(text.as.string.data, text.as.string.length) == "literal", "quoted dotted keys");
  const auto items = get(root, "items"); check(invoke("size", {items}).as.i64 == 2, "TOML array size");
  const auto second = invoke("at", {items, int_value(1)}); text = invoke("text", {get(second, "name")});
  check(std::string(text.as.string.data, text.as.string.length) == "two", "inline tables in arrays");
  check(get(root, "absent").as.i64 == 0 && invoke("at", {items, int_value(-1)}).as.i64 == 0, "missing TOML nodes");
  invoke("text", {root}, false); invoke("release", {root}); invoke("kind", {nested}, false);
  const std::string bad = "x=1\nx=2\n";
  check(invoke("parse", {string_value(bad), string_value(source)}).as.i64 == 0, "duplicate keys must fail");
  text = invoke("error", {});
  check(std::string(text.as.string.data, text.as.string.length).find(source) != std::string::npos, "parse error source location");
  const auto fresh = invoke("parse", {string_value(document), string_value(source)});
  invoke("kind", {root}, false); invoke("release", {fresh});
  dlclose(handle); std::cout << "PASS: TOML syntax, types, errors, document lifetime\n";
}

struct Suite {
  fs::path root, vm, bytecode, home;
  int calls = 0;
  Suite(const char* vm_path, const char* bytecode_path, const char* home_path)
      : vm(fs::absolute(vm_path)), bytecode(fs::absolute(bytecode_path)), home(fs::absolute(home_path)) {
    char pattern[] = "/tmp/mulang-tau-test-XXXXXX"; const char* path = mkdtemp(pattern);
    check(path != nullptr, "mkdtemp failed"); root = fs::path(path) / "work 中文 $(touch injected)";
    fs::create_directories(root);
  }
  ~Suite() { if (!root.empty()) { std::error_code ec; fs::remove_all(root.parent_path(), ec); } }
  struct Result { int status; std::string text; };
  Result run(const fs::path& cwd, const std::vector<std::string>& args) {
    const auto log = root.parent_path() / ("output-" + std::to_string(++calls));
    const pid_t pid = fork(); check(pid >= 0, "fork failed");
    if (pid == 0) {
      const int fd = open(log.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
      if (fd < 0 || chdir(cwd.c_str()) != 0 || dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) { _exit(126); }
      close(fd);
      const auto extensions = fs::is_directory(home / "lib") ? home / "lib" : vm.parent_path();
      setenv("MULANG_HOME", home.c_str(), 1); setenv("MULANG_EXT_PATH", extensions.c_str(), 1);
      setenv("MULANG_VM", vm.c_str(), 1); setenv("MULANG_TAU_BYTECODE", bytecode.c_str(), 1);
      setenv("MULANG_VM_QUIET", "1", 1); setenv("PATH", "/nonexistent", 1);
      setenv("MULANG_CLASSPATH", "/deliberately-invalid-classpath", 1);
      std::vector<std::string> storage = {(vm.parent_path() / "tau").string()}; storage.insert(storage.end(), args.begin(), args.end());
      std::vector<char*> argv; for (auto& arg : storage) { argv.push_back(arg.data()); } argv.push_back(nullptr);
      execv(argv[0], argv.data()); _exit(127);
    }
    int status = 0; pid_t waited;
    do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
    check(waited == pid, "waitpid failed"); return {WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status), read(log)};
  }
  Result expect(const fs::path& cwd, const std::vector<std::string>& args, int status, const std::string& contains) {
    auto result = run(cwd, args);
    check(result.status == status && result.text.find(contains) != std::string::npos,
          "tau " + (args.empty() ? "" : args[0]) + ": expected exit " + std::to_string(status) + " containing " + contains + "\n" + result.text);
    return result;
  }
  fs::path package(const std::string& name, const std::string& extra = "", const std::string& program = "print(42);\n") {
    const auto path = root / name;
    write(path / "tau.toml", "[package]\nname='" + name + "'\nversion='0.1.0'\n" + extra);
    fs::create_directories(path / "src"); if (!program.empty()) { write(path / "src/main.ms", program); } return path;
  }
  void tests() {
    expect(root, {"--help"}, 0, "Tau"); expect(root, {"--version"}, 0, "tau 0.1.0");
    expect(root, {"build"}, 1, "cannot find tau.toml"); expect(root, {"unknown"}, 1, "unknown command");
    expect(root, {"new", "hello"}, 0, "Created"); const auto hello = root / "hello";
    expect(root, {"new", "hello"}, 1, "already exists"); expect(hello, {"init"}, 1, "overwrite");
    expect(hello, {"build"}, 0, "Built"); check(read(hello / "build/tau/hello.mlgb").substr(0, 4) == "MLBC", "build must produce bytecode");
    const auto first = read(hello / "build/tau/hello.mlgb"); expect(hello, {"build"}, 0, "Built");
    check(first == read(hello / "build/tau/hello.mlgb"), "repeated builds must be identical");
    expect(hello, {"run"}, 0, "Hello, Mulang!"); expect(hello / "src", {"check"}, 0, "Checked");
    expect(root, {"run", "--manifest-path", (hello / "tau.toml").string()}, 0, "Hello, Mulang!");
    write(hello / "tests/ok.ms", "import std.process as p; if (6*7 != 42) { p.exit(1); }\n");
    expect(hello, {"test"}, 0, "1 passed, 0 failed");
    write(hello / "tests/bad.ms", "import std.process as p; p.exit(9);\n"); expect(hello, {"test"}, 1, "1 passed, 1 failed");
    write(hello / "src/main.ms", "import std.process as p; print(p.arguments()); print(p.working_directory()); p.exit(23);\n");
    const std::string argument = "space 中文 ; $(touch injected)\n\"quote\"";
    auto result = expect(hello, {"run", "--", argument, ""}, 23, argument);
    check(result.text.find(argument + "0\n\n" + hello.string()) != std::string::npos
          && !fs::exists(hello / "injected"), "run must preserve empty arguments, cwd, and avoid shell evaluation");
    write(hello / "build/keep", "preserved"); expect(hello, {"clean"}, 0, "Cleaned");
    check(!fs::exists(hello / "build/tau") && fs::exists(hello / "build/keep"), "clean must remove only build/tau");
    const auto outside = root / "outside"; write(outside / "keep", "preserved");
    fs::create_directory_symlink(outside, hello / "build/tau");
    expect(hello, {"clean"}, 1, "symlink"); check(fs::exists(outside / "keep"), "clean must reject redirected output");

    auto multi = package("multi", "[[bin]]\nname='one'\npath='src/one.ms'\n[[bin]]\nname='two'\npath='src/two.ms'\n", "");
    write(multi / "src/one.ms", "print(1);\n"); write(multi / "src/two.ms", "print(2);\n");
    expect(multi, {"build"}, 0, "two.mlgb"); expect(multi, {"run"}, 1, "--bin");
    expect(multi, {"run", "--bin", "two"}, 0, "2\n"); expect(multi, {"build", "--bin", "absent"}, 1, "unknown binary");

    const auto mismatch = package("mismatch", "[[bin]]\nname='app'\npath='src/nested/main.ms'\n", "");
    write(mismatch / "src/nested/main.ms", "module main; print(0);\n");
    expect(mismatch, {"build"}, 1, "Module name mismatch");
    const auto testnested = package("testnested");
    write(testnested / "tests/nested/helper.ms", "module nested.helper; export def answer() : Int { return 42; }\n");
    write(testnested / "tests/nested/verify.ms", "module nested.verify; from nested.helper import answer; import std.process as p; if (answer() != 42) { p.exit(1); }\n");
    expect(testnested, {"test"}, 0, "2 passed, 0 failed");

    const auto extensions = package("extensions", "", "from emu.user import answer; print(answer());\n");
    write(extensions / "src/emu/user.ms", "module emu.user; export def answer() : Int { return 42; }\n");
    expect(extensions, {"run"}, 0, "42\n");

    const auto framework = package("framework");
    write(framework / "tests/cases.ms",
      "import std.test as t; import std.fs as fs; var n=0;\n"
      "def first(u:Unit):Unit { n+=1; t.check(t.int,\"isolated first\",1,n); }\n"
      "def bad(u:Unit):Unit { fs.write_text(\"failed-dir.txt\",t.temp_dir()); t.check(t.int,\"wrong answer\",42,41); }\n"
      "def broken(u:Unit):Unit { fs.write_text(\"crashed-dir.txt\",t.temp_dir()); val a=new Array[Int](0); print(a[0]); }\n"
      "def after(u:Unit):Unit { n+=1; t.check(t.int,\"isolated after\",1,n); }\n"
      "def skipped(u:Unit):Unit { fs.write_text(\"skipped-dir.txt\",t.temp_dir()); t.skip(\"pending port\"); }\n"
      "t.run(\"sample\",[t.group(\"unit\",[t.test_case(\"first\",first),t.test_case(\"bad\",bad),t.test_case(\"broken\",broken),t.test_case(\"after\",after),t.test_case(\"skipped\",skipped)])]);\n");
    auto failures = expect(framework, {"test"}, 1, "2 passed, 2 failed, 1 skipped");
    check(failures.text.find("expected: 42") != std::string::npos
          && failures.text.find("actual:   41") != std::string::npos
          && failures.text.find("PASS sample/unit/after") != std::string::npos, "assertion diagnostics and failure isolation");
    for (const std::string name : {"failed-dir.txt", "crashed-dir.txt", "skipped-dir.txt"}) {
      check(!fs::exists(read(framework / name)), "case temporary directories must be cleaned after failure, crash, or skip");
    }
    expect(framework, {"test", "--filter", "after"}, 0, "1 passed, 0 failed, 0 skipped");
    expect(framework, {"test", "--filter", "absent"}, 1, "no test cases matched");
    expect(framework, {"test", "--test", "cases", "--filter", "first"}, 0, "PASS sample/unit/first");
    expect(framework, {"test", "--test", "missing"}, 1, "unknown test target");
    expect(framework, {"run", "--filter", "after"}, 1, "only supported by test");
    write(framework / "tests/cases.ms", "import std.test as t; def ok(u:Unit):Unit {} t.run(\"s\",[t.group(\"g\",[t.test_case(\"duplicate\",ok),t.test_case(\"duplicate\",ok)])]);\n");
    expect(framework, {"test"}, 1, "duplicate test case");
    write(framework / "tests/long.ms", "import std.test as t; def large(u:Unit):Unit { var text=\"x\"; for(i in 0:17) { text=text+text; } t.check(t.string,\"full comparison\",text,text+\"different\"); } t.run(\"large\",[t.group(\"g\",[t.test_case(\"difference after prefix\",large)])]);\n");
    auto long_failure = expect(framework, {"test", "--test", "long"}, 1, "131072 bytes");
    check(long_failure.text.size() < 4096, "large values must compare fully but produce bounded diagnostics");

    const auto targets = package("testtargets", "test-root='spec'\n[[test]]\nname='unit'\npath='spec/unit.ms'\n");
    write(targets / "spec/unit.ms", "import std.test as t; from support.helper import answer; def ok(u:Unit):Unit { t.check(t.int,\"helper\",42,answer()); } t.run(\"target\",[t.group(\"g\",[t.test_case(\"ok\",ok)])]);\n");
    write(targets / "spec/support/helper.ms", "module support.helper; export def answer():Int { return 42; }\n");
    write(targets / "spec/fixtures/invalid.ms", "val x = ;\n");
    expect(targets, {"test"}, 0, "1 passed, 0 failed, 0 skipped");
    expect(targets, {"test", "--test", "unit"}, 0, "PASS target/g/ok");
    const auto overlapping = package("overlapping", "source-root='.'\n", "");
    write(overlapping / "tests/ok.ms", "print(42);\n");
    expect(overlapping, {"test"}, 0, "1 passed, 0 failed");

    auto lib = package("lib", "", ""); write(lib / "src/data/value.ms", "module data.value; export def answer() : Int { return 42; }\n");
    expect(lib, {"build"}, 0, "Checked lib"); expect(lib, {"run"}, 1, "one binary");
    const auto app = package("app", "[dependencies]\nlib={path='../lib'}\n", "from data.value import answer; print(answer());\n");
    expect(app, {"run"}, 0, "42\n");
    write(app / "src/data/value.ms", "print(0);\n"); expect(app, {"build"}, 1, "module conflict"); fs::remove(app / "src/data/value.ms");
    write(app / "src/std/math.ms", "print(0);\n"); expect(app, {"build"}, 1, "reserved standard-library namespace"); fs::remove(app / "src/std/math.ms");
    write(lib / "tau.toml", "[package]\nname='lib'\n[dependencies]\napp={path='../app'}\n");
    expect(app, {"build"}, 1, "dependency cycle");
    write(lib / "tau.toml", "[package]\nname='wrong'\n"); expect(app, {"build"}, 1, "declares package name wrong");

    const auto shared = package("shared", "", "");
    write(shared / "src/shared/value.ms", "module shared.value; export def answer() : Int { return 42; }\n");
    package("left", "[dependencies]\nshared={path='../shared'}\n", "");
    const auto right = package("right", "[dependencies]\nshared={path='../shared'}\n", "");
    const auto diamond = package("diamond", "[dependencies]\nleft={path='../left'}\nright={path='../right'}\n",
                                 "from shared.value import answer; print(answer());\n");
    expect(diamond, {"run"}, 0, "42\n");
    const auto other = package("other", "", "");
    write(other / "tau.toml", "[package]\nname='shared'\nversion='2.0.0'\n");
    write(right / "tau.toml", "[package]\nname='right'\n[dependencies]\nshared={path='../other'}\n");
    expect(diamond, {"build"}, 1, "package conflict for shared");

    const auto linked = package("linked", "", "");
    fs::create_directory_symlink(outside, linked / "src/escape");
    expect(linked, {"build"}, 1, "source symlink escapes");
    fs::remove(linked / "src/escape"); fs::create_directory_symlink(linked / "src", linked / "src/cycle");
    expect(linked, {"build"}, 1, "source directory cycle");

    const auto invalid = package("invalid");
    expect(root, {"new", "--unknown"}, 1, "unexpected argument");
    expect(invalid, {"build", "--bin", ""}, 1, "empty value");
    expect(invalid, {"check", "--manifest-path", ""}, 1, "empty value");
    for (const auto& sample : std::vector<std::pair<std::string, std::string>>{
      {"[package\n", "tau.toml"},
      {"[package]\nname='invalid'\nname='duplicate'\n", "tau.toml"},
      {"[package]\nname=42\n", "must be a TOML string"},
      {"[package]\nname='invalid'\ntypo='x'\n", "unknown field"},
      {"[package]\nname='invalid'\nsource-root='../lib/src'\n", "escapes"},
      {"[package]\nname='invalid'\n[[bin]]\nname='../escape'\npath='src/main.ms'\n", "invalid target name"},
      {"[package]\nname='invalid'\n[[bin]]\nname='escape'\npath='../hello/src/main.ms'\n", "escapes"},
      {"[package]\nname='invalid'\n[[bin]]\nname='same'\npath='src/main.ms'\n[[bin]]\nname='same'\npath='src/main.ms'\n", "duplicate target"},
      {"[package]\nname='invalid'\n[dependencies]\nlib='1.0'\n", "must be a TOML table"}}) {
      write(invalid / "tau.toml", sample.first); expect(invalid, {"build"}, 1, sample.second);
    }
    const auto malformed = package("malformed", "", "val x : Int = \"bad\";\n");
    expect(malformed, {"check"}, 1, "tau:"); expect(malformed, {"build"}, 1, "tau:");
    check(!fs::exists(malformed / "build/tau/malformed.mlgb"), "failed compilation must not publish bytecode");
    std::cout << "PASS: " << calls << " Tau commands with no OCaml/Python/PATH tools\n";
  }
};
int main(int argc, char** argv) {
  try {
    if (argc == 3 && std::string(argv[1]) == "--toml") { test_toml(argv[2]); return 0; }
    if ((argc == 6 || argc == 7) && std::string(argv[1]) == "--units") {
      if (!fs::exists(argv[3])) { std::cerr << "Tau bytecode absent; run bootstrap/build.sh first\n"; return 77; }
      // Tau compiles the whole test target in-process. Large resident Tensor
      // imports exceed the VM's application default; keep this test/compiler
      // budget local and honor explicitly configured limits.
      if (!std::getenv("MULANG_GC_OLD_MAX_BYTES")) {
        setenv("MULANG_GC_OLD_MAX_BYTES", "1073741824", 1);
      }
      Suite suite(argv[2], argv[3], argv[4]);
      std::vector<std::string> args = {"test"};
      if (argc == 7) { args.insert(args.end(), {"--test", argv[6]}); }
      auto result = suite.expect(fs::absolute(argv[5]), args, 0, "0 failed");
      if (argc == 7) {
        check(result.text.find("Suite ") != std::string::npos,
              "selected unit suite must execute");
      } else {
        check(result.text.find("Suite framework:") != std::string::npos
            && result.text.find("Suite stdlib:") != std::string::npos
            && result.text.find("Suite compiler:") != std::string::npos
            && result.text.find("Suite frontend:") != std::string::npos
            && result.text.find("Suite language:") != std::string::npos
            && result.text.find("Suite modules:") != std::string::npos
            && result.text.find("Suite backend:") != std::string::npos, "all migrated unit suites must execute");
      }
      std::cout << "PASS: migrated Mulang unit suites via tau test without PATH tools\n"; return 0;
    }
    check(argc == 4, "usage: tau-test VM BYTECODE HOME, or tau-test --toml LIBRARY");
    if (!fs::exists(argv[2])) { std::cerr << "Tau bytecode absent; run bootstrap/build.sh first\n"; return 77; }
    Suite suite(argv[1], argv[2], argv[3]); suite.tests(); return 0;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
