#pragma once

#include <string>

#include "codegen/gpu/musa/mir_to_musa.hpp"

namespace mulang::accel::codegen::gpu::musa {

// Add a bridge node for a kernel already present in the MUSA module. A single
// VM artifact uses "mulang_device_launch"; a combined module needs distinct
// symbols for its bridges. Failure leaves the module unchanged.
bool add_launch_bridge(Module &module, const LaunchInfo &launch,
                       const std::string &symbol, std::string &error);

} // namespace mulang::accel::codegen::gpu::musa
