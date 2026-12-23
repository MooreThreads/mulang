#pragma once

#include <string_view>
#include <utility>

namespace mulang_frontend {

// These exact linked declarations have VM implementations. Their source
// bodies are ABI stubs; both checker and codegen must use the same allowlist.
inline int task_intrinsic(std::string_view name) {
  constexpr std::string_view prefix = "__mod_std__task__";
  if (name.substr(0, prefix.size()) != prefix) { return -1; }
  name.remove_prefix(prefix.size());
  static constexpr std::pair<std::string_view, int> operations[] = {
      {"spawn", 57},
      {"spawn_value", 57},
      {"join", 58},
      {"cancel", 59},
      {"cancelled", 60},
      {"error", 61},
      {"send", 96},
      {"try_send", 97},
      {"receive", 98},
      {"try_receive", 99},
      {"emit", 100},
      {"try_emit", 101},
      {"recv", 102},
      {"try_recv", 103},
      {"close_input", 104},
      {"spawn_shared", 105},
      {"join_result", 106},
      {"try_join", 107},
      {"fail", 108},
      {"send_result", 109},
      {"try_send_result", 110},
      {"receive_result", 111},
      {"try_receive_result", 112},
      {"emit_result", 113},
      {"try_emit_result", 114},
      {"recv_result", 115},
      {"try_recv_result", 116},
      {"spawn_with", 117},
      {"spawn_result", 118},
      {"spawn_with_result", 119},
      {"spawn_shared_result", 120},
      {"own", 121},
      {"share", 122},
      {"move", 123},
      {"get", 124},
      {"close_resource", 125},
      {"release", 126},
  };
  for (const auto& operation : operations) {
    if (operation.first == name) { return operation.second; }
  }
  return -1;
}

}  // namespace mulang_frontend
