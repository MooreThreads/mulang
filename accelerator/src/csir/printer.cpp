#include "csir/csir.hpp"

#include <ostream>
#include <sstream>
#include <string>

namespace mulang::accel::csir {
namespace {

std::string value_name(ir::Value value) {
  if (!value.valid())
    return "%invalid";
  if (!value.name().empty())
    return "%" + value.name();
  return "%v" + std::to_string(value.id());
}

void print_operation(const ir::Operation &operation, std::ostream &output,
                     std::size_t indent);

void print_generic_operation(const ir::Operation &operation,
                             std::ostream &output, std::size_t indent) {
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
  if (!operation.symbol_name().empty())
    output << " @" << operation.symbol_name();
  for (const std::string &argument : operation.generic_arguments())
    output << ' ' << argument;
  for (std::size_t i = 0; i < operation.operand_count(); ++i) {
    if (i == 0 && operation.generic_arguments().empty())
      output << ' ';
    else
      output << ", ";
    output << value_name(operation.operand(i));
  }
  if (operation.has_type_annotation())
    output << " : " << operation.type_annotation().spelling();
  else if (operation.result_count() != 0)
    output << " : " << operation.result(0).type().spelling();

  if (operation.region_count() == 0) {
    output << '\n';
    return;
  }
  output << " {\n";
  for (std::size_t i = 0; i < operation.region_count(); ++i) {
    if (i != 0)
      output << std::string(indent, ' ') << "} else {\n";
    for (const auto &block : operation.region(i).blocks()) {
      for (const auto &nested : block->operations())
        print_operation(*nested, output, indent + 2);
    }
  }
  output << std::string(indent, ' ') << "}\n";
}

void print_sir_operation(const ir::Operation &operation, std::ostream &output,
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
  if (!operation.symbol_name().empty())
    output << " @" << operation.symbol_name();

  bool has_token = !operation.symbol_name().empty();
  if (operation.name() == "sir.schedule") {
    const auto &arguments = operation.generic_arguments();
    for (std::size_t i = 0; i + 1 < arguments.size(); ++i) {
      if (arguments[i] == "for" && arguments[i + 1].size() > 1 &&
          arguments[i + 1][0] == '@') {
        output << " for " << arguments[i + 1];
        i++;
        has_token = true;
      }
    }
  } else {
    for (const std::string &argument : operation.generic_arguments()) {
      output << (has_token ? " " : " ") << argument;
      has_token = true;
    }
  }
  for (std::size_t i = 0; i < operation.operand_count(); ++i) {
    const bool comma_before_first = i == 0 && !operation.generic_arguments().empty();
    output << (comma_before_first ? ", " :
               (has_token ? (i == 0 ? " " : ", ") : " "))
           << value_name(operation.operand(i));
    has_token = true;
  }
  if (!operation.attributes().empty()) {
    output << " {";
    for (std::size_t i = 0; i < operation.attributes().size(); ++i) {
      if (i != 0)
        output << ", ";
      output << operation.attributes()[i].first << " = "
             << operation.attributes()[i].second;
    }
    output << "}";
  }
  if (operation.has_type_annotation())
    output << " : " << operation.type_annotation().spelling();
  else if (operation.result_count() != 0) {
    output << " : ";
    for (std::size_t i = 0; i < operation.result_count(); ++i) {
      if (i != 0)
        output << ", ";
      output << operation.result(i).type().spelling();
    }
  }

  if (operation.region_count() == 0) {
    output << '\n';
    return;
  }
  output << " {\n";
  for (std::size_t i = 0; i < operation.region_count(); ++i) {
    if (i != 0)
      output << std::string(indent, ' ') << "} else {\n";
    for (const auto &block : operation.region(i).blocks())
      for (const auto &nested : block->operations())
        print_operation(*nested, output, indent + 2);
  }
  output << std::string(indent, ' ') << "}\n";
}

bool is_sir_operation(const ir::Operation &operation) {
  return operation.name().compare(0, 4, "sir.") == 0;
}

void print_operation(const ir::Operation &operation, std::ostream &output,
                     std::size_t indent) {
  if (is_sir_operation(operation)) {
    print_sir_operation(operation, output, indent);
  } else {
    print_generic_operation(operation, output, indent);
  }
}

} // namespace

void print_csir(const ir::Module &module, std::ostream &output) {
  output << "module {\n";
  for (const auto &operation : module.entry_block().operations())
    print_operation(*operation, output, 2);
  output << "}\n";
}

std::string print_csir(const ir::Module &module) {
  std::ostringstream output;
  print_csir(module, output);
  return output.str();
}

} // namespace mulang::accel::csir
