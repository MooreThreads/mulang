#include <exception>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

#include "mulang_vm/loader.hpp"
#include "mulang_vm/object.hpp"
#include "mulang_vm/vm.hpp"

namespace {

void print_usage() {
  std::cerr << "Usage: mulang-vm <bytecode-file> [program arguments...]\n";
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    print_usage();
    return 1;
  }

  try {
    // The standard process module exposes argument bytes using length framing.
    // No source/option interpretation happens in the VM host.
    auto field = [](const std::string& value) { return std::to_string(value.size()) + "\n" + value; };
    std::string arguments = field(std::to_string(argc - 2));
    for (int i = 2; i < argc; ++i) { arguments += field(argv[i]); }
    setenv("MULANG_VM_ARGUMENTS", arguments.c_str(), 1);
    const std::string executable = std::filesystem::canonical("/proc/self/exe").string();
    setenv("MULANG_VM_EXECUTABLE", executable.c_str(), 1);
    const std::string path = std::filesystem::absolute(argv[1]).string();
    setenv("MULANG_VM_BYTECODE", path.c_str(), 1);
    mulang_vm::Loader loader;
    const mulang_vm::BytecodeImage image = loader.load_file(path);
    mulang_vm::VM vm;
    const mulang_vm::ObjPtr result = vm.execute(image);
    if (result && std::getenv("MULANG_VM_QUIET") == nullptr) {
      std::cerr << "Program result: " << mulang_vm::object_to_string(result) << '\n';
    }
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "mulang-vm error: " << ex.what() << '\n';
    return 2;
  }
}
