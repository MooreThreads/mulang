#include "pass/pass.hpp"

#include <sstream>
#include <algorithm>
#include <utility>

namespace mulang::accel::pass {

std::string PassResult::summary() const {
  std::ostringstream output;
  for (std::size_t i = 0; i < errors.size(); ++i) {
    if (i != 0)
      output << '\n';
    output << errors[i];
  }
  return output.str();
}

bool ModulePassRegistry::register_pass(std::string name, Factory factory) {
  if (name.empty() || !factory)
    return false;
  return factories_.emplace(std::move(name), std::move(factory)).second;
}

std::unique_ptr<ModulePass>
ModulePassRegistry::create(std::string_view name) const {
  const auto found = factories_.find(std::string(name));
  return found == factories_.end() ? nullptr : found->second();
}

std::vector<std::string> ModulePassRegistry::names() const {
  std::vector<std::string> result;
  result.reserve(factories_.size());
  for (const auto &entry : factories_)
    result.push_back(entry.first);
  return result;
}

bool ConversionPassRegistry::register_pass(std::string name,
                                           Factory factory) {
  if (name.empty() || !factory)
    return false;
  return factories_.emplace(std::move(name), std::move(factory)).second;
}

std::unique_ptr<ConversionPass>
ConversionPassRegistry::create(std::string_view name) const {
  const auto found = factories_.find(std::string(name));
  return found == factories_.end() ? nullptr : found->second();
}

std::vector<std::string> ConversionPassRegistry::names() const {
  std::vector<std::string> result;
  result.reserve(factories_.size());
  for (const auto &entry : factories_)
    result.push_back(entry.first);
  return result;
}

void PassManager::add(std::unique_ptr<ModulePass> pass) {
  if (pass != nullptr)
    passes_.push_back(std::move(pass));
}

PassResult PassManager::run(ir::Module &module) const {
  PassResult result;
  for (const auto &pass : passes_) {
    PassResult current = pass->run(module);
    result.errors.insert(result.errors.end(), current.errors.begin(),
                         current.errors.end());
    if (!current.ok())
      break;
  }
  return result;
}

void ConversionPassManager::add(std::unique_ptr<ConversionPass> pass) {
  if (pass != nullptr)
    passes_.push_back(std::move(pass));
}

PassResult ConversionPassManager::run(const ir::Module &input,
                                      ir::Module &output) const {
  PassResult result;
  if (passes_.size() != 1) {
    result.errors.push_back(
        "ConversionPassManager currently requires exactly one conversion pass");
    return result;
  }
  return passes_.front()->run(input, output);
}

} // namespace mulang::accel::pass
