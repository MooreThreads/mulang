#pragma once

#include <string>
#include <vector>

#include "mulang_frontend/codegen.hpp"

namespace mulang::accel::compiler {

struct DeviceToolchain {
  std::string dslc;
  std::string opt;
  std::string llc;
  std::string mcc;
};

DeviceToolchain default_device_toolchain();

// Compile checked device definitions through the public accelerator tools:
// accel-dslc -> accel-opt -> accel-llc -> mcc. The VM only sees
// DeviceArtifact and does not depend on accelerator IR classes or the MUSA
// SDK.
std::vector<mulang_frontend::DeviceArtifact>
compile_device_artifacts(const mulang_frontend::CheckResult &checked,
                         std::string &error);

std::vector<mulang_frontend::DeviceArtifact>
compile_device_artifacts(const mulang_frontend::CheckResult &checked,
                         const DeviceToolchain &tools, std::string &error);

// The --print-musa path uses the same tools without invoking mcc. Returned
// artifacts have source and launch metadata but no native binary.
std::vector<mulang_frontend::DeviceArtifact>
generate_device_sources(const mulang_frontend::CheckResult &checked,
                        std::string &error);

} // namespace mulang::accel::compiler
