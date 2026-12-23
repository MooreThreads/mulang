#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/core.hpp"
#include "mulang_frontend/linker.hpp"

namespace mulang_frontend {

struct CodegenResult {
  std::string bytes;
  std::string error;
  int line = 0;
  int column = 0;
  std::vector<std::string> musa_sources{};
  Diagnostic diagnostic{DiagnosticCode::Codegen};
  bool ok() const { return error.empty(); }
};

// The frontend owns the host bytecode format.  The accelerator backend is
// supplied as a callback so the frontend library does not depend on a target
// compiler or on the MUSA SDK.  This keeps ordinary CPU-only builds intact.
struct DeviceArtifactArgument {
  std::uint8_t kind = 1;
  std::uint8_t direction = 1;
};

struct DeviceArtifact {
  std::string name;
  std::string target;
  std::string symbol;
  std::uint32_t block_size = 0;
  std::vector<DeviceArtifactArgument> arguments;
  // The exact MUSA source used to produce binary.  Normal bytecode generation
  // embeds binary; --print-musa exposes this source for inspection.
  std::string source;
  std::vector<std::uint8_t> binary;
};

using DeviceCompiler = std::function<std::vector<DeviceArtifact>(
    const CheckResult&, std::string& error)>;

// Whole-program C++ compilation. Consumes the checked AST and its type table;
// emits MLBC bytes directly, without running a self-hosted compiler.
CodegenResult generate(CheckResult checked,
                       DeviceCompiler device_compiler = {});
// Explicit Core entry for passes and tools. The module is verified before emit.
CodegenResult generate_core(core::Module module,
                            DeviceCompiler device_compiler = {});

struct CompiledLibrary {
  CheckerBase checker;
  std::vector<ModuleInterface> modules;
  // Input source contains its SHA-256 digest here, not the original text.
  std::vector<SourceInput> inputs;
  std::string bytes;
  // Empty for a library imported through public symbols/types alone.
  std::string generator_state;
  ParseResult link_tree;
};

// All interfaces, checked type IDs, templates and code live in this MLBC file.
CodegenResult generate_library(CheckResult checked,
                               const std::vector<ModuleInterface>& modules,
                               const std::vector<SourceInput>& inputs = {},
                               DeviceCompiler device_compiler = {});
CompiledLibrary read_compiled_library(std::string_view bytes);
// Module IR link: verifies and coalesces shared modules, then emits one image.
// Does not read dependency source files or concatenate independently numbered
// VM instructions. The regular checker/codegen creates final session handles.
CompiledLibrary combine_libraries(const std::vector<CompiledLibrary>& libraries);
CodegenResult generate_library_with_libraries(
    ParseResult tree, const std::vector<mulang_vm::ModuleInterface> &modules,
    const std::vector<SourceInput> &inputs,
    const std::vector<CompiledLibrary> &libraries,
    DeviceCompiler device_compiler = {});
CodegenResult generate_with_library(CheckResult checked,
                                    const CompiledLibrary& library,
                                    DeviceCompiler device_compiler = {});

}  // namespace mulang_frontend
