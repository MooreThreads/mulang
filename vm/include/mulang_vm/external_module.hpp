#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "mulang_vm/external_abi.h"
#include "mulang_vm/image.hpp"

namespace mulang_vm {

class ExternalModuleError : public std::runtime_error {
 public:
  explicit ExternalModuleError(const std::string& message) : std::runtime_error(message) {}
};

struct ResolvedExternalFunction {
  std::uint32_t module_runtime_id;
  std::uint32_t function_index;
  std::string display_name;
};

class ExternalModuleRegistry {
 public:
  ExternalModuleRegistry() = default;
  ~ExternalModuleRegistry();

  ExternalModuleRegistry(const ExternalModuleRegistry&) = delete;
  ExternalModuleRegistry& operator=(const ExternalModuleRegistry&) = delete;
  ExternalModuleRegistry(ExternalModuleRegistry&&) = delete;
  ExternalModuleRegistry& operator=(ExternalModuleRegistry&&) = delete;

  ResolvedExternalFunction resolve(const BytecodeImage& image, const ExternalFunctionRef& function_ref);
  const MLGExtFunctionDecl& function(std::uint32_t module_runtime_id, std::uint32_t function_index) const;
  bool isolated_allowed(std::uint32_t module_runtime_id, std::uint32_t function_index) const;

 private:
  struct LoadedExternalModule {
    std::string module_name;
    void* handle = nullptr;
    const MLGExtModule* module = nullptr;
    std::unordered_map<std::string, std::uint32_t> function_indices;
  };

  std::uint32_t ensure_module_loaded(const std::string& module_name);
  static void validate_signature(
      const std::string& module_name,
      const ExternalFunctionRef& expected,
      const MLGExtFunctionDecl& actual);

  std::vector<LoadedExternalModule> modules_;
  std::unordered_map<std::string, std::uint32_t> module_ids_;
};

}  // namespace mulang_vm
