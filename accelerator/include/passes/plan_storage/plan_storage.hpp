#pragma once

#include <string>

#include "pass/pass.hpp"

namespace mulang::accel::passes {

// Completes the storage plan for elementwise kernels. Inputs and outputs are
// global-memory tensors in v1; later lowering will consult this plan when
// selecting address spaces and transfers.
class PlanStoragePass final : public pass::ModulePass {
public:
  std::string name() const override { return "PlanStorage"; }

  pass::PassResult run(ir::Module &module) override;
};

} // namespace mulang::accel::passes
