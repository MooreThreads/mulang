#include "mulang_vm/external_module.hpp"

#include <algorithm>
#include <cstdlib>
#include <dlfcn.h>

#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace mulang_vm {

namespace {

using InitFn = const MLGExtModule* (*)();

std::string module_to_library_stem(const std::string& module_name) {
  std::string stem = "mulang_ext_";
  for (char ch : module_name) {
    stem.push_back(ch == '.' ? '_' : ch);
  }
  return stem;
}

std::vector<std::string> split_search_path(const char* value) {
  if (value == nullptr || *value == '\0') {
    return {};
  }
  std::vector<std::string> parts;
  std::string current;
  for (const char* it = value; *it != '\0'; ++it) {
    if (*it == ':') {
      if (!current.empty()) {
        parts.push_back(current);
        current.clear();
      }
      continue;
    }
    current.push_back(*it);
  }
  if (!current.empty()) {
    parts.push_back(current);
  }
  return parts;
}

std::string executable_dir() {
  Dl_info info{};
  if (dladdr(reinterpret_cast<void*>(&module_to_library_stem), &info) == 0 || info.dli_fname == nullptr) {
    return ".";
  }
  std::string path(info.dli_fname);
  const std::size_t pos = path.find_last_of('/');
  return pos == std::string::npos ? "." : path.substr(0, pos);
}

std::vector<std::string> search_dirs() {
  std::vector<std::string> dirs = split_search_path(std::getenv("MULANG_EXT_PATH"));
  dirs.push_back(executable_dir());
  dirs.push_back(".");
  return dirs;
}

std::string library_filename(const std::string& stem) {
#if defined(__APPLE__)
  return "lib" + stem + ".dylib";
#elif defined(_WIN32)
  return stem + ".dll";
#else
  return "lib" + stem + ".so";
#endif
}

std::string expect_string(const std::vector<std::string>& strings, std::uint32_t index, const char* label) {
  if (index >= strings.size()) {
    throw ExternalModuleError(std::string(label) + " string index out of range");
  }
  return strings[index];
}

MLGExtValueTag abi_tag(ExternalValueTag tag) {
  return static_cast<MLGExtValueTag>(tag);
}

}  // namespace

ExternalModuleRegistry::~ExternalModuleRegistry() {
  for (LoadedExternalModule& module : modules_) {
    if (module.handle != nullptr) {
      dlclose(module.handle);
      module.handle = nullptr;
    }
  }
}

ResolvedExternalFunction ExternalModuleRegistry::resolve(
    const BytecodeImage& image,
    const ExternalFunctionRef& function_ref) {
  const std::string module_name = expect_string(image.strings, function_ref.module_name_sid, "External module");
  const std::string symbol_name = expect_string(image.strings, function_ref.symbol_name_sid, "External function");
  const std::uint32_t module_runtime_id = ensure_module_loaded(module_name);
  const LoadedExternalModule& module = modules_[module_runtime_id];
  const auto found = module.function_indices.find(symbol_name);
  if (found == module.function_indices.end()) {
    throw ExternalModuleError("External function not found: " + module_name + "." + symbol_name);
  }
  validate_signature(module_name, function_ref, module.module->functions[found->second]);
  return ResolvedExternalFunction{module_runtime_id, found->second, module_name + "." + symbol_name};
}

const MLGExtFunctionDecl& ExternalModuleRegistry::function(
    std::uint32_t module_runtime_id,
    std::uint32_t function_index) const {
  if (module_runtime_id >= modules_.size()) {
    throw ExternalModuleError("External module id out of range");
  }
  const LoadedExternalModule& module = modules_[module_runtime_id];
  if (function_index >= module.module->function_count) {
    throw ExternalModuleError("External function index out of range");
  }
  return module.module->functions[function_index];
}

bool ExternalModuleRegistry::isolated_allowed(std::uint32_t module, std::uint32_t index) const {
  const auto& decl = function(module, index);
  const auto& name = modules_[module].module_name;
  // Audited functions only; resident operations additionally require sealed
  // capabilities checked by the VM. Modules initialize on the embedding/main
  // thread before tasks start. Unknown APIs deny.
  static const std::unordered_map<std::string, std::vector<std::string>> allowed{
    {"std.math", {"sin", "cos", "tan", "asin", "acos", "atan", "atan2",
                  "sinh", "cosh", "tanh", "asinh", "acosh", "atanh", "exp2",
                  "expm1", "log2", "log1p", "cbrt", "trunc", "fabs", "fmod",
                  "remainder", "hypot", "copysign", "fdim", "fmax", "fmin",
                  "erf", "erfc", "gamma", "sqrt", "pow", "exp", "log", "log10",
                  "floor", "ceil", "round", "radians", "degrees", "isfinite",
                  "isinf", "isnan"}},
    {"std.string", {"length", "byte_at", "substring", "index_of_from",
                    "starts_with", "ends_with", "trim"}},
    {"std.time", {"hour_raw", "minute_raw", "second_raw", "millisecond_raw",
                  "monotonic_ns", "sleep_ms"}},
    // The VM validates sealed Region/Value arguments before these calls.
    // Packed-weight operations remain excluded until their registry migrates.
    {"std.tensor.resident", {"_open", "_close", "_kind", "_index", "_sync", "_stats",
                             "_upload", "_download", "_allocate", "_reshape", "_retain", "_slice",
                             "_norm", "_batch_norm", "_silu", "_relu", "_tanh", "_softmax",
                             "_conv2d", "_affine", "_multiply", "_add", "_rope", "_copy_rows",
                             "_attention", "_argmax"}}
  };
  const auto found = allowed.find(name);
  return found != allowed.end() && std::find(found->second.begin(), found->second.end(), decl.name) != found->second.end();
}

std::uint32_t ExternalModuleRegistry::ensure_module_loaded(const std::string& module_name) {
  const auto found = module_ids_.find(module_name);
  if (found != module_ids_.end()) {
    return found->second;
  }

  const std::string filename = library_filename(module_to_library_stem(module_name));
  void* handle = nullptr;
  std::string last_error;
  for (const std::string& dir : search_dirs()) {
    const std::string path = dir + "/" + filename;
    handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle != nullptr) {
      break;
    }
    if (const char* error = dlerror()) {
      last_error = error;
    }
  }
  if (handle == nullptr) {
    throw ExternalModuleError("Failed to load external module " + module_name + ": " + last_error);
  }

  dlerror();
  void* symbol = dlsym(handle, "mulang_ext_init_v1");
  if (const char* error = dlerror()) {
    dlclose(handle);
    throw ExternalModuleError("External module init symbol missing for " + module_name + ": " + std::string(error));
  }
  const auto init = reinterpret_cast<InitFn>(symbol);
  const MLGExtModule* module = init();
  if (module == nullptr) {
    dlclose(handle);
    throw ExternalModuleError("External module returned null descriptor: " + module_name);
  }
  if (module->abi_version != MLG_EXT_ABI_VERSION) {
    dlclose(handle);
    throw ExternalModuleError("External module ABI mismatch: " + module_name);
  }
  if (module->module_name == nullptr || module_name != module->module_name) {
    dlclose(handle);
    throw ExternalModuleError("External module name mismatch: expected " + module_name);
  }

  LoadedExternalModule loaded;
  loaded.module_name = module_name;
  loaded.handle = handle;
  loaded.module = module;
  for (std::uint32_t i = 0; i < module->function_count; ++i) {
    const MLGExtFunctionDecl& function = module->functions[i];
    if (function.name == nullptr || function.call == nullptr) {
      dlclose(handle);
      throw ExternalModuleError("External module has invalid function entry: " + module_name);
    }
    loaded.function_indices.emplace(function.name, i);
  }

  const std::uint32_t module_runtime_id = static_cast<std::uint32_t>(modules_.size());
  modules_.push_back(std::move(loaded));
  module_ids_.emplace(module_name, module_runtime_id);
  return module_runtime_id;
}

void ExternalModuleRegistry::validate_signature(
    const std::string& module_name,
    const ExternalFunctionRef& expected,
    const MLGExtFunctionDecl& actual) {
  if (actual.arity != expected.param_tags.size()) {
    throw ExternalModuleError("External function arity mismatch in module " + module_name);
  }
  if (actual.return_tag != abi_tag(expected.return_tag)) {
    throw ExternalModuleError("External function return type mismatch in module " + module_name);
  }
  if (actual.param_tags == nullptr && actual.arity != 0) {
    throw ExternalModuleError("External function param type table missing in module " + module_name);
  }
  for (std::uint32_t i = 0; i < actual.arity; ++i) {
    if (actual.param_tags[i] != abi_tag(expected.param_tags[i])) {
      throw ExternalModuleError("External function parameter type mismatch in module " + module_name);
    }
  }
}

}  // namespace mulang_vm
