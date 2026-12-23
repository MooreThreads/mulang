#pragma once

#include <string>

namespace mulang_aot {

enum class OutputFormat {
  Asm,
  Object,
  Executable,
  Shared,
};

struct Options {
  OutputFormat format = OutputFormat::Executable;
  std::string output;
  std::string cc = "gcc";
  std::string cxx = "g++";
  std::string start_library;
  bool keep_asm = false;
  bool debug = false;
};

struct Result {
  bool ok = false;
  std::string error;
  std::string assembly;
  std::string command;
};

// Compiles one whole-program MLBC image to AArch64 GNU assembly and,
// depending on Options::format, drives gcc/g++ to produce an object or
// executable. The compiler itself never writes ELF or invokes as/ld directly.
Result compile(const std::string& mlbc, const Options& options);

}  // namespace mulang_aot
