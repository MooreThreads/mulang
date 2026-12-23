#pragma once

#include <memory>
#include <string>
#include <vector>

#include "ir/ir.hpp"
#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/device_ast.hpp"

namespace mulang::accel::csir {

struct ASTBuildError {
  std::string message;
  mulang_frontend::SourceSpan span;
};

struct ASTBuildResult {
  std::unique_ptr<ir::Module> module;
  std::vector<ASTBuildError> errors;

  bool ok() const noexcept { return errors.empty() && module != nullptr; }
};

// Lower only checked device definitions (SDeviceDef) from a Mulang frontend
// result. Host functions and host call sites are intentionally ignored.
ASTBuildResult
build_csir_from_checked_ast(const mulang_frontend::CheckResult &checked,
                            ir::IRContext &context, std::string file = {});

ASTBuildResult
build_csir_from_checked_ast(const mulang_frontend::CheckedDeviceAST &checked,
                            ir::IRContext &context, std::string file = {});

} // namespace mulang::accel::csir
