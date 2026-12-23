#include "ir/printer.hpp"

#include <ostream>
#include <sstream>
#include <string>

namespace mulang::accel::ir {
namespace {

std::string value_name(Value value) {
  if (!value.valid())
    return "%invalid";
  if (!value.name().empty())
    return "%" + value.name();
  return "%v" + std::to_string(value.id());
}

void print_block(const Block &block, std::ostream &output, std::size_t indent);

void print_operation(const Operation &operation, std::ostream &output,
                     std::size_t indent) {
  output << std::string(indent, ' ');
  if (operation.result_count() != 0) {
    for (std::size_t i = 0; i < operation.result_count(); ++i) {
      if (i != 0)
        output << ", ";
      output << value_name(operation.result(i));
    }
    output << " = ";
  }

  output << operation.name();
  if (!operation.symbol_name().empty()) {
    output << " @" << operation.symbol_name();
  }

  bool needs_comma = false;
  for (const std::string &argument : operation.generic_arguments()) {
    output << (needs_comma ? ", " : " ") << argument;
    needs_comma = true;
  }
  for (std::size_t i = 0; i < operation.operand_count(); ++i) {
    output << (needs_comma ? ", " : " ") << value_name(operation.operand(i));
    needs_comma = true;
  }

  if (!operation.attributes().empty()) {
    output << (needs_comma ? " " : " ") << "{";
    for (std::size_t i = 0; i < operation.attributes().size(); ++i) {
      if (i != 0)
        output << ", ";
      const auto &attribute = operation.attributes()[i];
      output << attribute.first << " = " << attribute.second;
    }
    output << "}";
  }

  if (operation.has_type_annotation()) {
    output << " : " << operation.type_annotation().spelling();
  } else if (operation.result_count() != 0) {
    output << " : " << operation.result(0).type().spelling();
  }

  if (operation.region_count() == 0) {
    output << '\n';
    return;
  }

  output << " {\n";
  for (std::size_t i = 0; i < operation.region_count(); ++i) {
    if (i != 0)
      output << std::string(indent, ' ') << "} else {\n";
    const Region &region = operation.region(i);
    for (const auto &block : region.blocks()) {
      print_block(*block, output, indent + 2);
    }
  }
  output << std::string(indent, ' ') << "}\n";
}

void print_block(const Block &block, std::ostream &output, std::size_t indent) {
  for (const auto &operation : block.operations()) {
    print_operation(*operation, output, indent);
  }
}

} // namespace

void print_ir(const Module &module, std::ostream &output) {
  output << "module {\n";
  print_block(module.entry_block(), output, 2);
  output << "}\n";
}

std::string print_ir(const Module &module) {
  std::ostringstream output;
  print_ir(module, output);
  return output.str();
}

} // namespace mulang::accel::ir
