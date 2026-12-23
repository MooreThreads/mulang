#include "codegen/gpu/musa/launch_bridge.hpp"

#include <algorithm>
#include <charconv>
#include <system_error>

namespace mulang::accel::codegen::gpu::musa {

bool add_launch_bridge(Module &module, const LaunchInfo &launch,
                       const std::string &symbol, std::string &error) {
  const auto identifier = [](const std::string &name) {
    const auto letter = [](char c) {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    };
    return !name.empty() && letter(name.front()) &&
           std::all_of(name.begin(), name.end(), [&](char c) {
             return letter(c) || (c >= '0' && c <= '9');
           });
  };
  if (!identifier(symbol)) {
    error = "invalid MUSA launch bridge symbol: " + symbol;
    return false;
  }
  for (const auto &kernel : module.kernels) {
    if (kernel.name == symbol) {
      error = "launch bridge symbol conflicts with kernel: " + symbol;
      return false;
    }
  }
  for (const auto &bridge : module.bridges) {
    if (bridge.name == symbol) {
      error = "duplicate MUSA launch bridge symbol: " + symbol;
      return false;
    }
  }

  const auto kernel = std::find_if(
      module.kernels.begin(), module.kernels.end(),
      [&](const Kernel &value) { return value.name == launch.kernel_name; });
  if (kernel == module.kernels.end() || launch.size_name.empty() ||
      launch.size_name != kernel->size_name || launch.buffers.size() < 2 ||
      launch.buffers.size() != kernel->arguments.size()) {
    error = "launch bridge requires matching kernel and buffer arguments";
    return false;
  }
  int block_size = 0;
  const auto parsed = std::from_chars(
      launch.block_size.data(),
      launch.block_size.data() + launch.block_size.size(), block_size);
  if (parsed.ec != std::errc{} ||
      parsed.ptr != launch.block_size.data() + launch.block_size.size() ||
      block_size <= 0) {
    error = "launch bridge requires a positive integer block size";
    return false;
  }
  std::size_t outputs = 0;
  for (std::size_t i = 0; i < launch.buffers.size(); ++i) {
    const auto &buffer = launch.buffers[i];
    const auto &argument = kernel->arguments[i];
    if (buffer.name != argument.name || buffer.output != argument.output ||
        argument.type != "float") {
      error = "launch bridge requires matching F32 buffer arguments";
      return false;
    }
    outputs += buffer.output ? 1 : 0;
  }
  if (outputs != 1) {
    error = "launch bridge requires exactly one output buffer";
    return false;
  }
  module.bridges.push_back(
      {symbol, launch.kernel_name, kernel->arguments, block_size});
  return true;
}

} // namespace mulang::accel::codegen::gpu::musa
