#pragma once

#include "mulang_frontend/codegen.hpp"

namespace mulang_frontend {
struct CacheOptions {
  bool enabled = true;
  bool trace = false;
  std::string directory;
  std::string producer;
};

// A module input builds that module and its dependencies. A file input builds
// the dependency closure of its imports, leaving the file body to the caller.
CodegenResult build_library(const std::string &mode, const std::string &input,
                            const std::vector<std::string> &roots,
                            const std::vector<CompiledLibrary> &libraries = {},
                            DeviceCompiler device_compiler = {});
CodegenResult compile_cached(const std::string& mode, const std::string& input,
                             const std::vector<std::string>& roots,
                             const CacheOptions& options,
                             DeviceCompiler device_compiler = {});
CheckResult check_cached(const std::string& mode, const std::string& input,
                         const std::vector<std::string>& roots,
                         const CacheOptions& options);
}  // namespace mulang_frontend
