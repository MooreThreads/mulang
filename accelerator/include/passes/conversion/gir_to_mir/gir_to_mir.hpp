#pragma once

#include <string>

#include "pass/pass.hpp"

namespace mulang::accel::passes::conversion {

class GIRToMIRPass final : public pass::ConversionPass {
public:
  std::string name() const override { return "convert-gir-to-mir"; }

  pass::PassResult run(const ir::Module &input, ir::Module &output) override;
};

} // namespace mulang::accel::passes::conversion
