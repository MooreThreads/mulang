#pragma once

#include <string>

#include "pass/pass.hpp"

namespace mulang::accel::passes {

// Assigns the logical tile axis to blockIdx.x and the in-tile axis to
// threadIdx.x. This pass is intentionally target-specific while the frontend
// SIR remains thread-free.
class MapExecutionPass final : public pass::ModulePass {
public:
  std::string name() const override { return "MapExecution"; }

  pass::PassResult run(ir::Module &module) override;
};

} // namespace mulang::accel::passes
