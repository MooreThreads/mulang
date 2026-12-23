// Native entry point for a relocatable, precompiled Mulang application bundle.
#include "mulang_vm/loader.hpp"
#include "mulang_vm/vm.hpp"
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>

#ifndef MULANG_APP_ENTRY
#error MULANG_APP_ENTRY must name the bundled bytecode relative to the executable
#endif

namespace {
void default_env(const char *name, const std::string &value) {
  const char *existing = std::getenv(name);
  if (!existing || !*existing)
    setenv(name, value.c_str(), 1);
}
}
int main(int argc, char **argv) {
  if (argc == 2 && std::string(argv[1]) == "--help") {
    std::cout << "Othello / AlphaZero\n"
                 "You play black. Click a legal square. R: new game; Esc: quit.\n"
                 "OTHELLO_SIMULATIONS controls search strength (default 50).\n";
    return 0;
  }
  try {
    const auto executable = std::filesystem::canonical("/proc/self/exe");
    const auto root = executable.parent_path();
    const auto entry = root / MULANG_APP_ENTRY;
    // Bind assets and native modules to this bundle, independently of cwd or
    // a development/install environment inherited from the invoking shell.
    setenv("MULANG_HOME", root.c_str(), 1);
    setenv("MULANG_EXT_PATH", (root / "lib").c_str(), 1);
    setenv("MULANG_VM_EXECUTABLE", executable.c_str(), 1);
    setenv("MULANG_VM_BYTECODE", entry.c_str(), 1);
    default_env("MULANG_VM_QUIET", "1");
    default_env("MULANG_GC_OLD_MAX_BYTES", "536870912");
    default_env("OPENBLAS_NUM_THREADS", "1");
    default_env("OTHELLO_DEVICE", "auto");
    default_env("OTHELLO_MODEL", (root / "share/alphazero.pt").string());
    default_env("MULANG_GAME_FONT", (root / "share/DejaVuSans.ttf").string());
    auto field = [](const std::string &s) {
      return std::to_string(s.size()) + "\n" + s;
    };
    std::string arguments = field(std::to_string(argc - 1));
    for (int i = 1; i < argc; ++i)
      arguments += field(argv[i]);
    setenv("MULANG_VM_ARGUMENTS", arguments.c_str(), 1);
    mulang_vm::Loader loader;
    auto image = loader.load_file(entry.string());
    mulang_vm::VM vm;
    vm.execute(image);
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "othello: " << error.what() << '\n';
    return 2;
  }
}
