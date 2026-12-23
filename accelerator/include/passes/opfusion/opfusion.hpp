#pragma once

#include <string>

#include "pass/pass.hpp"

namespace mulang::accel::passes {

// Fuse reachable producer/consumer pairs recorded by sir.fusion into a new
// CIR graph. The first implementation supports single-input, single-output
// elementwise graphs with a register-resident intermediate value.
class OpFusionPass final : public pass::ModulePass {
public:
  std::string name() const override { return "OpFusion"; }

  pass::PassResult run(ir::Module &module) override;
};

} // namespace mulang::accel::passes
