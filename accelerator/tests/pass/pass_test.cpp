#include <cstdlib>
#include <iostream>
#include <memory>

#include "pass/pass.hpp"

namespace {

class AddMarkerPass final : public mulang::accel::pass::ModulePass {
public:
  std::string name() const override { return "add-marker"; }

  mulang::accel::pass::PassResult
  run(mulang::accel::ir::Module &module) override {
    module.entry_block().create_operation("test.marker");
    return {};
  }
};

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "pass-test: " << message << '\n';
    std::exit(1);
  }
}

} // namespace

int main() {
  mulang::accel::ir::IRContext context;
  mulang::accel::ir::Module module(context);

  mulang::accel::pass::PassManager manager;
  manager.add(std::make_unique<AddMarkerPass>());
  const auto result = manager.run(module);

  require(result.ok(), "pass manager should run a module pass");
  require(module.entry_block().operation_count() == 1,
          "module pass should mutate the module");

  std::cout << "accelerator pass manager tests passed\n";
  return 0;
}
