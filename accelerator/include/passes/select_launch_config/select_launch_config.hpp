#pragma once

#include <string>

#include "pass/pass.hpp"

namespace mulang::accel::passes {

// Reads the logical tile size recorded by accel-dslc and selects the v1
// elementwise launch shape. For the current one-dimensional F32 backend the
// block size is one thread per logical element, so block_x is the tile width.
class SelectLaunchConfigPass final : public pass::ModulePass {
public:
  std::string name() const override { return "SelectLaunchConfig"; }

  pass::PassResult run(ir::Module &module) override;
};

} // namespace mulang::accel::passes
