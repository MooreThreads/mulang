#pragma once

#include <memory>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "ir/ir.hpp"

namespace mulang::accel::pass {

struct PassResult {
  std::vector<std::string> errors;

  bool ok() const noexcept { return errors.empty(); }
  std::string summary() const;
};

class ModulePass {
public:
  virtual ~ModulePass() = default;
  virtual std::string name() const = 0;
  virtual PassResult run(ir::Module &module) = 0;
};

class ModulePassRegistry {
public:
  using Factory = std::function<std::unique_ptr<ModulePass>()>;

  bool register_pass(std::string name, Factory factory);
  std::unique_ptr<ModulePass> create(std::string_view name) const;
  std::vector<std::string> names() const;

private:
  std::map<std::string, Factory> factories_;
};

class ConversionPass {
public:
  virtual ~ConversionPass() = default;
  virtual std::string name() const = 0;
  virtual PassResult run(const ir::Module &input, ir::Module &output) = 0;
};

class ConversionPassRegistry {
public:
  using Factory = std::function<std::unique_ptr<ConversionPass>()>;

  bool register_pass(std::string name, Factory factory);
  std::unique_ptr<ConversionPass> create(std::string_view name) const;
  std::vector<std::string> names() const;

private:
  std::map<std::string, Factory> factories_;
};

class PassManager {
public:
  void add(std::unique_ptr<ModulePass> pass);
  PassResult run(ir::Module &module) const;

private:
  std::vector<std::unique_ptr<ModulePass>> passes_;
};

class ConversionPassManager {
public:
  void add(std::unique_ptr<ConversionPass> pass);
  PassResult run(const ir::Module &input, ir::Module &output) const;

private:
  std::vector<std::unique_ptr<ConversionPass>> passes_;
};

} // namespace mulang::accel::pass
