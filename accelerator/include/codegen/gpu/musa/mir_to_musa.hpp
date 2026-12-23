#pragma once

#include <string>
#include <vector>

#include <memory>

#include "codegen/gpu/musa/musa_ir.hpp"

#include "ir/ir.hpp"

namespace mulang::accel::codegen::gpu::musa {

struct KernelBufferArgument {
  std::string name;
  bool output = false;
};

struct LaunchInfo {
  std::string source_name;
  std::string kernel_name;
  std::vector<KernelBufferArgument> buffers;
  std::string size_name;
  std::string block_size;
};

struct CodegenResult {
  std::unique_ptr<Module> module;
  std::vector<LaunchInfo> launches;
  std::vector<std::string> errors;

  bool ok() const noexcept { return errors.empty() && module != nullptr; }
  std::string summary() const;
};

CodegenResult emit_musa_module(const ir::Module &module);

// Write the launch metadata produced while lowering one selected kernel. The
// file is consumed by the Mulang device compiler after accel-llc exits.
bool write_launch_metadata(const LaunchInfo &launch, const std::string &path,
                           std::string &error);

} // namespace mulang::accel::codegen::gpu::musa
