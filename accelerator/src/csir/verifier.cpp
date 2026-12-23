#include "csir/csir.hpp"

#include "ir/math_intrinsics.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace mulang::accel::csir {
namespace {

using ir::Block;
using ir::Module;
using ir::Operation;
using ir::Value;
using ir::VerificationResult;

void add_error(VerificationResult &result, const Operation &operation,
               std::string message) {
  result.errors.push_back(
      ir::VerificationError{std::move(message), operation.location()});
}

bool has_argument(const Operation &operation, std::string_view value) {
  const auto &arguments = operation.generic_arguments();
  return std::find(arguments.begin(), arguments.end(), value) !=
         arguments.end();
}

std::string schedule_graph_symbol(const Operation &schedule) {
  const auto &arguments = schedule.generic_arguments();
  for (std::size_t i = 0; i + 1 < arguments.size(); ++i) {
    if (arguments[i] == "for" && arguments[i + 1].size() > 1 &&
        arguments[i + 1][0] == '@') {
      return arguments[i + 1].substr(1);
    }
  }
  return {};
}

bool has_cir_type(const Value &value) {
  return value.valid() && value.type().valid() &&
         value.type().spelling().find("tensor<") == 0;
}

bool is_cir_computation(std::string_view name) {
  return name == "cir.add" || name == "cir.sub" || name == "cir.mul" ||
         name == "cir.div" || name == "cir.matmul" || name == "cir.relu" ||
         name == "cir.neg" ||
         ir::find_math_intrinsic(name, &ir::MathIntrinsic::cir) != nullptr;
}

void verify_cir_block(const Block &block, VerificationResult &result,
                      bool yields_value);

void verify_cir_graph(const Operation &graph, VerificationResult &result) {
  if (graph.symbol_name().empty()) {
    add_error(result, graph, "cir.graph must have a symbol name");
  }
  if (graph.region_count() != 1) {
    add_error(result, graph, "cir.graph must contain exactly one region");
    return;
  }

  const auto &region = graph.region(0);
  if (region.block_count() != 1) {
    add_error(result, graph,
              "cir.graph must contain exactly one computation block");
    return;
  }

  verify_cir_block(region.block(0), result, false);
}

void verify_cir_block(const Block &block, VerificationResult &result,
                      bool yields_value) {
  bool has_output = false;
  for (const auto &operation_ptr : block.operations()) {
    if (operation_ptr == nullptr)
      continue;
    const Operation &operation = *operation_ptr;

    for (const auto &operand : operation.operands()) {
      const Block *scope = &block;
      while (scope && operand->value().defining_block() != scope) {
        const Operation *parent = scope->parent_region()->parent_operation();
        scope = parent ? parent->parent_block() : nullptr;
      }
      if (!scope)
        add_error(result, operation, "CIR operand is outside its graph or branch");
    }

    if (operation.name() == "cir.if") {
      if (operation.result_count() != 1 || !has_cir_type(operation.result(0))) {
        add_error(result, operation, "cir.if expects one tensor result");
      } else if (ir::verify_conditional_regions(operation, "cir.yield", result)) {
        for (const auto &branch : operation.regions())
          verify_cir_block(branch->block(0), result, true);
      }
      continue;
    }

    if (operation.name() == "cir.yield" && yields_value &&
        operation_ptr == block.operations().back())
      continue;

    if (operation.name() == "cir.cmp") {
      const auto &arguments = operation.generic_arguments();
      if (arguments.size() != 1 || ir::comparison_symbol(arguments[0]).empty() ||
          operation.operand_count() != 2 || operation.result_count() != 1 ||
          !has_cir_type(operation.operand(0)) ||
          operation.operand(0).type() != operation.operand(1).type() ||
          operation.result(0).type() != ir::Type::boolean()) {
        add_error(result, operation,
                  "cir.cmp expects a predicate, matching tensor operands and a bool result");
      }
      continue;
    }

    if (operation.name() == "cir.input" && !yields_value) {
      if (operation.operand_count() != 0 || operation.result_count() != 1) {
        add_error(result, operation,
                  "cir.input expects no operands and one result");
      } else if (!has_cir_type(operation.result(0))) {
        add_error(result, operation,
                  "cir.input result must have a tensor type");
      }
      continue;
    }

    if (operation.name() == "cir.output" && !yields_value) {
      if (operation.operand_count() != 1 || operation.result_count() != 0) {
        add_error(result, operation,
                  "cir.output expects one operand and no results");
      } else if (!has_cir_type(operation.operand(0))) {
        add_error(result, operation,
                  "cir.output operand must have a tensor type");
      }
      has_output = true;
      continue;
    }

    if (operation.name() == "cir.constant") {
      if (operation.operand_count() != 0 || operation.result_count() != 1 ||
          operation.generic_arguments().size() != 1 ||
          !has_cir_type(operation.result(0))) {
        add_error(result, operation,
                  "cir.constant expects one literal and one tensor result");
      }
      continue;
    }

    if (!is_cir_computation(operation.name())) {
      add_error(result, operation,
                "operation '" + operation.name() +
                    "' is not allowed in a CIR computation graph");
      continue;
    }

    const auto *intrinsic =
        ir::find_math_intrinsic(operation.name(), &ir::MathIntrinsic::cir);
    const std::size_t expected_operands =
        intrinsic
            ? intrinsic->arity
            : (operation.name() == "cir.relu" || operation.name() == "cir.neg"
                   ? 1
                   : 2);
    if (operation.operand_count() != expected_operands ||
        operation.result_count() != 1) {
      add_error(result, operation,
                "CIR computation has an invalid operand/result count");
      continue;
    }
    for (std::size_t i = 0; i < operation.operand_count(); ++i) {
      if (!has_cir_type(operation.operand(i))) {
        add_error(result, operation,
                  "CIR computation operands must have tensor types");
      }

    }
    if (!has_cir_type(operation.result(0))) {
      add_error(result, operation,
                "CIR computation result must have a tensor type");
    }
    if (intrinsic || operation.name() == "cir.neg") {
      const auto type = operation.result(0).type();
      for (std::size_t i = 0; i < operation.operand_count(); ++i) {
        if (operation.operand(i).type() != type)
          add_error(result, operation,
                    operation.name() +
                        " operand and result tensor types must match");
      }
      const auto &spelling = type.spelling();
      if (intrinsic && (spelling.size() < 5 ||
                        spelling.compare(spelling.size() - 5, 5, "xf32>") != 0))
        add_error(result, operation,
                  operation.name() + " requires F32 tensor values");
      if (!operation.generic_arguments().empty() ||
          operation.region_count() != 0)
        add_error(result, operation,
                  operation.name() + " expects only SSA operands");
    }
  }

  if (!yields_value && !has_output)
    add_error(result, *block.parent_region()->parent_operation(),
              "cir.graph must contain a cir.output");
}

bool has_attribute(const Operation &operation, std::string_view name) {
  return operation.attribute(name) != nullptr;
}

bool is_type(const Value &value, std::string_view spelling) {
  return value.valid() && value.type().spelling() == spelling;
}

void verify_canonical_operation(const Operation &operation,
                               VerificationResult &result) {
  const auto name = operation.name();
  auto require = [&](bool condition, std::string message) {
    if (!condition)
      add_error(result, operation, std::move(message));
  };
  if (name == "sir.axis") {
    require(operation.result_count() == 1 && is_type(operation.result(0), "!sir.axis") &&
                operation.operand_count() == 0 && operation.generic_arguments().size() == 1,
            "sir.axis expects cir reference and one !sir.axis result");
    require(has_attribute(operation, "dim"), "sir.axis requires dim attribute");
  } else if (name == "sir.split") {
    require(operation.operand_count() == 1 && operation.result_count() == 2 &&
                is_type(operation.result(0), "!sir.axis") &&
                is_type(operation.result(1), "!sir.axis"),
            "sir.split expects one axis operand and two axis results");
    require(has_attribute(operation, "size"), "sir.split requires size attribute");
  } else if (name == "sir.extent") {
    require(operation.operand_count() == 1 && operation.result_count() == 1 &&
                is_type(operation.result(0), "index"),
            "sir.extent expects one axis operand and index result");
  } else if (name == "sir.layout") {
    require(operation.operand_count() == 1 && operation.result_count() == 1 &&
                is_type(operation.result(0), "!sir.layout") &&
                has_attribute(operation, "strides"),
            "sir.layout expects extent, layout result, and strides");
  } else if (name == "sir.tile_layout") {
    require(operation.operand_count() == 3 && operation.result_count() == 1 &&
                is_type(operation.result(0), "!sir.layout"),
            "sir.tile_layout expects layout and two axis operands");
  } else if (name == "sir.input") {
    require(operation.operand_count() == 1 && operation.result_count() == 1 &&
                is_type(operation.result(0), "!sir.buffer") &&
                operation.generic_arguments().size() == 1,
            "sir.input expects cir reference, layout, and buffer result");
    require(has_attribute(operation, "space"), "sir.input requires space attribute");
  } else if (name == "sir.output") {
    require(operation.operand_count() == 1 && operation.result_count() == 1 &&
                is_type(operation.result(0), "!sir.buffer"),
            "sir.output expects layout and buffer result");
    require(has_attribute(operation, "space"), "sir.output requires space attribute");
  } else if (name == "sir.view") {
    require(operation.operand_count() == 2 && operation.result_count() == 1 &&
                is_type(operation.result(0), "!sir.view"),
            "sir.view expects buffer and layout operands");
  } else if (name == "sir.cache_read") {
    require(operation.operand_count() == 1 && operation.result_count() == 0,
            "sir.cache_read expects one view operand");
    require(has_attribute(operation, "space"), "sir.cache_read requires space attribute");
  } else if (name == "sir.writeback") {
    require(operation.operand_count() == 1 && operation.result_count() == 0 &&
                operation.generic_arguments().size() == 1,
            "sir.writeback expects cir reference and one view operand");
  } else if (name == "sir.launch_config") {
    require(operation.operand_count() == 1 && operation.result_count() == 0,
            "sir.launch_config expects one grid operand");
    require(has_attribute(operation, "block_x"),
            "sir.launch_config requires block_x attribute");
  } else if (name == "sir.launch") {
    require(operation.operand_count() == 1 && operation.result_count() == 1 &&
                is_type(operation.result(0), "!sir.launch"),
            "sir.launch expects grid operand and launch result");
    require(has_attribute(operation, "block_x"), "sir.launch requires block_x attribute");
  }
}

void verify_sir_schedule(const Operation &schedule,
                         VerificationResult &result) {
  if (schedule.symbol_name().empty()) {
    add_error(result, schedule, "sir.schedule must have a symbol name");
  }
  if (!has_argument(schedule, "for")) {
    add_error(result, schedule,
              "sir.schedule must identify a CIR graph with 'for @name'");
  }
  if (schedule.region_count() != 1 || schedule.region(0).block_count() != 1) {
    add_error(result, schedule,
              "sir.schedule must contain exactly one schedule block");
    return;
  }

  const Block &block = schedule.region(0).block(0);
  std::size_t target_count = 0;
  std::size_t scheduling_operation_count = 0;
  for (const auto &operation_ptr : block.operations()) {
    if (operation_ptr == nullptr)
      continue;
    const Operation &operation = *operation_ptr;

    if (operation.name() == "sir.target") {
      ++target_count;
      if (operation.generic_arguments().size() != 1 ||
          operation.generic_arguments()[0] != "musa") {
        add_error(result, operation, "the only supported SIR target is 'musa'");
      }
      continue;
    }

    if (operation.name() == "sir.exec" || operation.name() == "sir.grid" ||
        operation.name() == "sir.block" || operation.name() == "sir.bind" ||
        operation.name() == "sir.tile" || operation.name() == "sir.tail" ||
        operation.name() == "sir.storage" || operation.name() == "sir.vectorize" ||
        operation.name() == "sir.pipeline" || operation.name() == "sir.launch_config" ||
        operation.name() == "sir.axis" || operation.name() == "sir.split" ||
        operation.name() == "sir.extent" || operation.name() == "sir.layout" ||
        operation.name() == "sir.tile_layout" || operation.name() == "sir.input" ||
        operation.name() == "sir.output" || operation.name() == "sir.view" ||
        operation.name() == "sir.cache_read" || operation.name() == "sir.writeback" ||
        operation.name() == "sir.launch" || operation.name() == "sir.load" ||
        operation.name() == "sir.store") {
      ++scheduling_operation_count;
      if (operation.name() == "sir.bind") {
        const bool legacy = operation.generic_arguments().size() == 2 &&
                            operation.operand_count() == 0;
        const bool canonical = operation.operand_count() == 2 &&
                               operation.generic_arguments().empty() &&
                               operation.attribute("unit") != nullptr &&
                               operation.attribute("axis") != nullptr &&
                               operation.attribute("distribution") != nullptr;
        if (!legacy && !canonical)
          add_error(result, operation,
                    "sir.bind expects two generic names or two SSA operands with unit, axis, distribution attributes");
      }
      if (operation.name() == "sir.load" || operation.name() == "sir.store") {
        if (operation.operand_count() != 1 || operation.result_count() != 0)
          add_error(result, operation,
                    operation.name() + " expects one view operand and no results");
        if (operation.attribute("space") == nullptr)
          add_error(result, operation, operation.name() + " requires space attribute");
      }
      if (operation.name() != "sir.target" && operation.name() != "sir.exec" &&
          operation.name() != "sir.grid" && operation.name() != "sir.block" &&
          operation.name() != "sir.bind" && operation.name() != "sir.tile" &&
          operation.name() != "sir.tail" && operation.name() != "sir.storage" &&
          operation.name() != "sir.vectorize" && operation.name() != "sir.pipeline")
        verify_canonical_operation(operation, result);
      continue;
    }

    add_error(result, operation,
              "operation '" + operation.name() +
                  "' is not allowed in a SIR schedule");
  }

  if (target_count != 1)
    add_error(result, schedule,
              "sir.schedule must contain exactly one sir.target");
  if (scheduling_operation_count == 0)
    add_error(result, schedule,
              "sir.schedule must contain scheduling information");
}

std::string fusion_graph_symbol(const Operation &fusion,
                                std::string_view role) {
  const auto &arguments = fusion.generic_arguments();
  for (std::size_t i = 0; i + 1 < arguments.size(); ++i) {
    if (arguments[i] == role && arguments[i + 1].size() > 1 &&
        arguments[i + 1][0] == '@')
      return arguments[i + 1].substr(1);
  }
  return {};
}

void verify_sir_fusion(const Operation &fusion,
                       VerificationResult &result) {
  if (fusion.symbol_name().empty())
    add_error(result, fusion, "sir.fusion must have a symbol name");
  if (fusion_graph_symbol(fusion, "producer").empty() ||
      fusion_graph_symbol(fusion, "consumer").empty()) {
    add_error(result, fusion,
              "sir.fusion must identify producer and consumer graphs");
  }
  if (fusion.region_count() != 1 || fusion.region(0).block_count() != 1) {
    add_error(result, fusion,
              "sir.fusion must contain exactly one fusion block");
    return;
  }

  const Block &block = fusion.region(0).block(0);
  std::size_t target_count = 0;
  std::size_t kind_count = 0;
  std::size_t intermediate_count = 0;
  for (const auto &operation_ptr : block.operations()) {
    if (operation_ptr == nullptr)
      continue;
    const Operation &operation = *operation_ptr;
    if (operation.name() == "sir.target") {
      ++target_count;
      if (operation.generic_arguments().size() != 1 ||
          operation.generic_arguments()[0] != "musa") {
        add_error(result, operation, "the only supported SIR target is 'musa'");
      }
      continue;
    }
    if (operation.name() == "sir.kind") {
      ++kind_count;
      if (operation.generic_arguments().size() != 1 ||
          operation.generic_arguments()[0] != "elementwise") {
        add_error(result, operation,
                  "the only supported fusion kind is 'elementwise'");
      }
      continue;
    }
    if (operation.name() == "sir.intermediate") {
      ++intermediate_count;
      if (operation.generic_arguments().size() != 1 ||
          operation.generic_arguments()[0] != "register") {
        add_error(result, operation,
                  "the only supported fusion intermediate is 'register'");
      }
      continue;
    }
    if (operation.name() == "sir.used" ||
        operation.name() == "sir.status") {
      if (operation.generic_arguments().size() != 1) {
        add_error(result, operation,
                  operation.name() + " expects one argument");
      }
      continue;
    }
    add_error(result, operation,
              "operation '" + operation.name() +
                  "' is not allowed in a SIR fusion declaration");
  }
  if (target_count != 1)
    add_error(result, fusion,
              "sir.fusion must contain exactly one sir.target");
  if (kind_count != 1)
    add_error(result, fusion,
              "sir.fusion must contain exactly one sir.kind");
  if (intermediate_count != 1)
    add_error(result, fusion,
              "sir.fusion must contain exactly one sir.intermediate");
}

} // namespace

ir::VerificationResult verify_csir(const ir::Module &module) {
  VerificationResult result = ir::verify(module);
  if (!result.ok())
    return result;

  std::set<std::string> graph_symbols;
  std::set<std::string> schedule_symbols;
  std::set<std::string> fusion_symbols;
  std::vector<const Operation *> schedules;
  std::vector<const Operation *> fusions;

  for (const auto &operation_ptr : module.entry_block().operations()) {
    if (operation_ptr == nullptr)
      continue;
    const Operation &operation = *operation_ptr;

    if (operation.name() == "cir.graph") {
      if (!graph_symbols.insert(operation.symbol_name()).second) {
        add_error(result, operation, "duplicate CIR graph symbol");
      }
      verify_cir_graph(operation, result);
      continue;
    }

    if (operation.name() == "sir.schedule") {
      if (!schedule_symbols.insert(operation.symbol_name()).second) {
        add_error(result, operation, "duplicate SIR schedule symbol");
      }
      verify_sir_schedule(operation, result);
      schedules.push_back(&operation);
      continue;
    }

    if (operation.name() == "sir.fusion") {
      if (!fusion_symbols.insert(operation.symbol_name()).second) {
        add_error(result, operation, "duplicate SIR fusion symbol");
      }
      verify_sir_fusion(operation, result);
      fusions.push_back(&operation);
      continue;
    }

    add_error(result, operation,
              "CSIR module may contain only cir.graph and sir.schedule");
  }

  for (const Operation *schedule : schedules) {
    const std::string graph = schedule_graph_symbol(*schedule);
    if (graph.empty() || graph_symbols.count(graph) == 0) {
      add_error(result, *schedule,
                "SIR schedule refers to an unknown CIR graph in this module");
    }
  }

  for (const Operation *fusion : fusions) {
    const std::string producer = fusion_graph_symbol(*fusion, "producer");
    const std::string consumer = fusion_graph_symbol(*fusion, "consumer");
    if (producer.empty() || graph_symbols.count(producer) == 0)
      add_error(result, *fusion,
                "SIR fusion refers to an unknown producer CIR graph");
    if (consumer.empty() || graph_symbols.count(consumer) == 0)
      add_error(result, *fusion,
                "SIR fusion refers to an unknown consumer CIR graph");
  }

  return result;
}

} // namespace mulang::accel::csir
