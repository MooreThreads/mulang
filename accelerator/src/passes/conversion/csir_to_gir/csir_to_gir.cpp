#include "passes/conversion/csir_to_gir/csir_to_gir.hpp"

#include "ir/math_intrinsics.hpp"

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "csir/csir.hpp"
#include "gpu/gir/gir.hpp"
#include "gpu/gir/ops.hpp"

namespace mulang::accel::passes::conversion {
namespace {

using ir::Block;
using ir::Module;
using ir::Operation;
using ir::Type;
using ir::Value;

const Operation *find_operation(const Block &block, const std::string &name) {
  for (const auto &operation : block.operations()) {
    if (operation != nullptr && operation->name() == name)
      return operation.get();
  }
  return nullptr;
}

const std::string *attribute(const Operation *operation,
                             std::string_view name) {
  return operation == nullptr ? nullptr : operation->attribute(name);
}

bool has_canonical_sir(const Block &block) {
  return find_operation(block, "sir.axis") != nullptr ||
         find_operation(block, "sir.split") != nullptr ||
         find_operation(block, "sir.view") != nullptr;
}

std::string canonical_block_size(const Block &block) {
  for (const char *name : {"sir.launch", "sir.launch_config"}) {
    if (const Operation *launch = find_operation(block, name)) {
      if (const std::string *value = attribute(launch, "block_x"))
        return *value;
    }
  }
  if (const Operation *split = find_operation(block, "sir.split")) {
    if (const std::string *value = attribute(split, "size"))
      return *value;
  }
  return {};
}

std::string schedule_block_size(const Operation &schedule) {
  if (schedule.region_count() != 1 || schedule.region(0).block_count() != 1)
    return {};
  const Block &block = schedule.region(0).block(0);
  if (const auto *legacy = find_operation(block, "sir.block")) {
    if (legacy->generic_arguments().size() == 2 &&
        legacy->generic_arguments()[0] == "x")
      return legacy->generic_arguments()[1];
  }
  return canonical_block_size(block);
}

pass::PassResult validate_canonical_schedule(const Block &block) {
  pass::PassResult result;
  const char *required[] = {"sir.axis",       "sir.split", "sir.extent",
                            "sir.layout",     "sir.tile_layout",
                            "sir.input",      "sir.output", "sir.view",
                            "sir.load",       "sir.store"};
  for (const char *name : required) {
    if (find_operation(block, name) == nullptr)
      result.errors.push_back(std::string("canonical SIR is missing ") + name);
  }
  if (find_operation(block, "sir.launch") == nullptr &&
      find_operation(block, "sir.launch_config") == nullptr) {
    result.errors.push_back("canonical SIR is missing sir.launch or sir.launch_config");
  }
  if (const Operation *split = find_operation(block, "sir.split")) {
    const std::string *size = attribute(split, "size");
    if (size == nullptr || size->empty())
      result.errors.push_back("canonical SIR sir.split requires positive size");
  }
  return result;
}

std::string buffer_type(Value tensor) {
  const std::string spelling = tensor.type().spelling();
  if (spelling.find("tensor<") == 0)
    return "buffer<global, " + spelling.substr(7);
  return {};
}

Value find_mapped(const std::vector<std::pair<Value, Value>> &mapping,
                  Value source) {
  for (const auto &pair : mapping) {
    if (pair.first == source)
      return pair.second;
  }
  return {};
}

gir::OpKind arithmetic_kind(const std::string &name) {
  if (name == "cir.add")
    return gir::OpKind::FloatAdd;
  if (name == "cir.sub")
    return gir::OpKind::FloatSub;
  if (name == "cir.mul")
    return gir::OpKind::FloatMul;
  if (name == "cir.div")
    return gir::OpKind::FloatDiv;
  return gir::OpKind::Unknown;
}

using ValueMap = std::vector<std::pair<Value, Value>>;

bool lower_computation(const Operation &operation, Block &target,
                       ValueMap &mapping, pass::PassResult &result) {
  std::vector<Value> operands;
  for (std::size_t i = 0; i < operation.operand_count(); ++i) {
    Value mapped = find_mapped(mapping, operation.operand(i));
    if (!mapped.valid()) {
      result.errors.push_back("CIR operand was not mapped to GIR: " +
                              operation.name());
      return false;
    }
    operands.push_back(mapped);
  }

  const auto &op = operation.name();
  Value converted;
  if (op == "cir.cmp") {
    Operation &comparison = target.create_operation(
        gir::name(gir::OpKind::FloatCompare), operands, {Type::boolean()},
        operation.location());
    comparison.add_generic_argument(operation.generic_arguments()[0]);
    converted = comparison.result(0);
  } else if (op == "cir.if") {
    Operation &conditional = target.create_operation(
        gir::name(gir::OpKind::If), operands, {Type::f32()},
        operation.location());
    for (const auto &region : operation.regions()) {
      Block &branch = conditional.add_region().add_block();
      auto branch_mapping = mapping;
      for (const auto &nested : region->block(0).operations()) {
        if (!lower_computation(*nested, branch, branch_mapping, result))
          return false;
      }
    }
    converted = conditional.result(0);
  } else if (op == "cir.yield") {
    target.create_operation(gir::name(gir::OpKind::Yield), operands, {},
                            operation.location());
    return true;
  } else if (op == "cir.constant") {
    converted = gir::Builder::float_constant(
        target, operation.generic_arguments()[0], operation.location());
  } else if (const auto *intrinsic =
                 ir::find_math_intrinsic(op, &ir::MathIntrinsic::cir)) {
    converted = target
                    .create_operation(std::string(intrinsic->gir), operands,
                                      {Type::f32()}, operation.location())
                    .result(0);
  } else if (op == "cir.neg") {
    converted =
        target
            .create_operation(gir::name(gir::OpKind::FloatNeg), operands,
                              {Type::f32()}, operation.location())
            .result(0);
  } else if (op == "cir.relu") {
    converted = gir::Builder::float_relu(target, operands[0], operation.location());
  } else {
    const auto kind = arithmetic_kind(op);
    if (kind == gir::OpKind::Unknown) {
      result.errors.push_back("unsupported CIR operation in CSIRToGIR: " + op);
      return false;
    }
    converted = gir::Builder::float_binary(target, kind, operands[0], operands[1],
                                           operation.location());
  }
  if (!operation.result(0).name().empty())
    converted.set_name(operation.result(0).name() + "_value");
  mapping.emplace_back(operation.result(0), converted);
  return true;
}

pass::PassResult lower_graph(const Operation *graph, const Operation *schedule,
                             Module &output) {
  pass::PassResult result;
  const Block &schedule_body = schedule->region(0).block(0);
  if (has_canonical_sir(schedule_body)) {
    const auto canonical = validate_canonical_schedule(schedule_body);
    if (!canonical.ok())
      return canonical;
  }
  const std::string block_size = schedule_block_size(*schedule);
  if (block_size.empty()) {
    result.errors.push_back(has_canonical_sir(schedule_body)
                                ? "canonical SIR launch has no block_x or split size"
                                : "CSIRToGIR requires sir.block x <size>");
    return result;
  }

  const Block &graph_body = graph->region(0).block(0);
  std::size_t outputs = 0;
  for (const auto &operation : graph_body.operations())
    if (operation && operation->name() == "cir.output")
      ++outputs;
  if (outputs != 1) {
    result.errors.push_back(
        "CSIRToGIR requires exactly one cir.output per graph");
    return result;
  }
  const Operation *graph_output = find_operation(graph_body, "cir.output");
  const Value cir_output = graph_output->operand(0);
  const std::string output_type = buffer_type(cir_output);
  if (output_type.empty() || output_type.find("xf32>") == std::string::npos) {
    result.errors.push_back("CSIRToGIR currently requires f32 tensor output");
    return result;
  }

  Operation &kernel = gir::Builder::kernel(
      output, graph->symbol_name() + "_kernel", graph->location());
  kernel.add_generic_argument("source");
  kernel.add_generic_argument("@" + graph->symbol_name());
  if (!output.register_symbol(kernel)) {
    result.errors.push_back("duplicate GIR kernel symbol");
    return result;
  }
  Block &body = gir::Builder::body(kernel);

  std::vector<std::pair<Value, Value>> mapping;
  for (const auto &operation : graph_body.operations()) {
    if (operation == nullptr || operation->name() != "cir.input")
      continue;
    const Value tensor = operation->result(0);
    if (tensor.type() != cir_output.type()) {
      result.errors.push_back("CSIRToGIR requires matching input/output types");
      return result;
    }
    Value buffer = gir::Builder::input(body, Type::custom(buffer_type(tensor)),
                                       tensor.name(), operation->location());
    mapping.emplace_back(tensor, buffer);
  }

  Value output_value =
      gir::Builder::input(body, Type::custom(output_type),
                          cir_output.name().empty() ? "out" : cir_output.name(),
                          graph_output->location());
  Value size_value =
      gir::Builder::input(body, Type::index(), "N", graph->location());
  Value tile = gir::Builder::block_id(body, schedule->location());
  tile.set_name("tile");
  Value lane = gir::Builder::thread_id(body, schedule->location());
  lane.set_name("lane");
  Value stride = gir::Builder::constant(body, block_size, schedule->location());
  stride.set_name("block");
  Value index = gir::Builder::index_mul_add(body, tile, stride, lane,
                                            schedule->location());
  index.set_name("i");
  Value valid = gir::Builder::index_less_than(body, index, size_value,
                                              schedule->location());
  valid.set_name("valid");
  Block &condition_body =
      gir::Builder::if_body(body, valid, schedule->location());

  // A CIR tensor result becomes one scalar value in this thread. Only graph
  // inputs need loads; all intermediate results stay in the fused kernel.
  for (auto &pair : mapping) {
    pair.second = gir::Builder::load(condition_body, pair.second, index,
                                     graph->location());
  }
  for (const auto &operation_ptr : graph_body.operations()) {
    if (operation_ptr == nullptr)
      continue;
    const Operation &operation = *operation_ptr;
    if (operation.name() == "cir.input")
      continue;
    if (operation.name() == "cir.output") {
      Value value = find_mapped(mapping, operation.operand(0));
      if (!value.valid()) {
        result.errors.push_back("CIR output was not mapped to GIR");
        return result;
      }
      gir::Builder::store(condition_body, value, output_value, index,
                          operation.location());
      continue;
    }

    if (!lower_computation(operation, condition_body, mapping, result))
      return result;
  }

  gir::Builder::output(body, output_value, graph_output->location());
  gir::Builder::finish(body, graph->location());
  return result;
}

} // namespace

pass::PassResult CSIRToGIRPass::run(const ir::Module &input,
                                    ir::Module &output) {
  pass::PassResult result;
  const auto checked = csir::verify_csir(input);
  if (!checked.ok()) {
    result.errors.push_back(checked.summary());
    return result;
  }

  std::map<std::string, const Operation *> schedules;
  for (const auto &operation : input.entry_block().operations()) {
    if (!operation || operation->name() != "sir.schedule")
      continue;
    const auto &args = operation->generic_arguments();
    std::string graph;
    for (std::size_t i = 0; i + 1 < args.size(); ++i)
      if (args[i] == "for" && args[i + 1].size() > 1 && args[i + 1][0] == '@')
        graph = args[i + 1].substr(1);
    if (!schedules.emplace(graph, operation.get()).second) {
      result.errors.push_back("multiple SIR schedules for CIR graph: " + graph);
      return result;
    }
  }

  std::size_t graphs = 0;
  for (const auto &operation : input.entry_block().operations()) {
    if (!operation || operation->name() != "cir.graph")
      continue;
    ++graphs;
    const auto schedule = schedules.find(operation->symbol_name());
    if (schedule == schedules.end()) {
      result.errors.push_back("missing SIR schedule for CIR graph: " +
                              operation->symbol_name());
      return result;
    }
    result = lower_graph(operation.get(), schedule->second, output);
    if (!result.ok())
      return result;
  }
  if (graphs == 0) {
    result.errors.push_back("CSIRToGIR requires at least one cir.graph");
    return result;
  }
  const auto verified = gir::verify_gir(output);
  if (!verified.ok())
    result.errors.push_back(verified.summary());
  return result;
}

} // namespace mulang::accel::passes::conversion
