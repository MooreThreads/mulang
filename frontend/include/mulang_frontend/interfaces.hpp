// MLMI serializable module interfaces (new_parser/interface_cache.ms).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "mulang_vm/module_interface.hpp"

namespace mulang_frontend {

using mulang_vm::ModuleInterface;
using mulang_vm::StringTable;

struct InterfacesReadResult {
  bool ok = false;
  std::vector<ModuleInterface> modules;
  std::string error;
};

InterfacesReadResult read_interfaces(std::string_view data);
std::string write_interfaces(const std::vector<ModuleInterface>& modules);

}  // namespace mulang_frontend
