#include <cstdlib>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
std::string environment(const char* name, const std::string& fallback) {
  const char* value = std::getenv(name); return value ? value : fallback;
}
int main(int argc, char** argv) {
  try {
    // This host only locates the VM and precompiled tool. All project semantics
    // belong to tau/main.ms, not to the native launcher.
    const auto executable = fs::canonical("/proc/self/exe");
    auto home = executable.parent_path().parent_path();
    if (!fs::is_directory(home / "stdlib")) { home = MULANG_SOURCE_ROOT; }
    home = environment("MULANG_HOME", home.string());
    auto vm = home / "build/vm/mulang-vm";
    if (!fs::is_regular_file(vm)) { vm = home / "bin/mulang-vm"; }
    auto bytecode = home / "build/bootstrap/tau.mlgb";
    if (!fs::is_regular_file(bytecode)) { bytecode = home / "bootstrap/tau.mlgb"; }
    const std::string vm_path = environment("MULANG_VM", vm.string());
    const std::string tool_path = environment("MULANG_TAU_BYTECODE", bytecode.string());
    if (!fs::is_regular_file(tool_path)) {
      std::cerr << "Tau bytecode not found; run bootstrap/build.sh first.\n"; return 2;
    }
    setenv("MULANG_HOME", home.c_str(), 1);
    if (!std::getenv("MULANG_EXT_PATH")) { setenv("MULANG_EXT_PATH", (home / "lib").c_str(), 1); }
    setenv("MULANG_VM_QUIET", "1", 1);
    std::vector<std::string> storage = {vm_path, tool_path};
    for (int i = 1; i < argc; ++i) { storage.emplace_back(argv[i]); }
    std::vector<char*> arguments;
    for (auto& value : storage) { arguments.push_back(value.data()); }
    arguments.push_back(nullptr); execvp(arguments[0], arguments.data());
    perror("tau: cannot start VM"); return 127;
  } catch (const std::exception& error) { std::cerr << "tau: " << error.what() << '\n'; return 2; }
}
