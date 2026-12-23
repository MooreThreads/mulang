#pragma once

#include <string>

#include "pass/pass.hpp"

namespace mulang::accel::passes::conversion {

class CSIRToGIRPass final : public pass::ConversionPass {
public:
  std::string name() const override { return "lower-csir-to-gir"; }

  pass::PassResult run(const ir::Module &input, ir::Module &output) override;
};

} // namespace mulang::accel::passes::conversion
