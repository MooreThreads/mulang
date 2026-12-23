#include "passes/opfusion/opfusion.hpp"

#include "csir/csir.hpp"
#include "ir/math_intrinsics.hpp"

#include <charconv>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mulang::accel::passes {
namespace {

using ir::Block;
using ir::Module;
using ir::Operation;
using ir::Type;
using ir::Value;

struct GraphView {
  Operation *operation = nullptr;
  Block *block = nullptr;
  std::vector<Operation *> inputs;
  Operation *output = nullptr;
  Value output_value;
};

struct FusionView {
  Operation *operation = nullptr;
  std::string name;
  std::string producer;
  std::string consumer;
  bool used = true;
};

void error(pass::PassResult &result, const Operation &operation,
           std::string message) {
  std::string diagnostic;
  if (!operation.location().file.empty()) {
    diagnostic = operation.location().file + ":" +
                 std::to_string(operation.location().line) + ":" +
                 std::to_string(operation.location().column) + ": ";
  }
  result.errors.push_back(std::move(diagnostic) + std::move(message));
}

std::string argument_after(const Operation &operation, std::string_view key) {
  const auto &arguments = operation.generic_arguments();
  for (std::size_t i = 0; i + 1 < arguments.size(); ++i) {
    if (arguments[i] == key)
      return arguments[i + 1];
  }
  return {};
}

std::string strip_symbol(std::string value) {
  if (!value.empty() && value.front() == '@')
    value.erase(value.begin());
  return value;
}

bool read_fusion(const Operation &operation, FusionView &fusion,
                 pass::PassResult &result) {
  fusion.operation = const_cast<Operation *>(&operation);
  fusion.name = operation.symbol_name();
  fusion.producer = strip_symbol(argument_after(operation, "producer"));
  fusion.consumer = strip_symbol(argument_after(operation, "consumer"));
  const std::string used = argument_after(operation, "used");
  if (!used.empty())
    fusion.used = used == "true";

  if (fusion.name.empty() || fusion.producer.empty() ||
      fusion.consumer.empty()) {
    error(result, operation,
          "OpFusion requires a named producer and consumer in sir.fusion");
    return false;
  }
  if (fusion.producer == fusion.consumer) {
    error(result, operation, "OpFusion does not support self-composition");
    return false;
  }
  return true;
}

Operation *find_graph(Module &module, const std::string &name) {
  for (auto &operation : module.entry_block().operations()) {
    if (operation != nullptr && operation->name() == "cir.graph" &&
        operation->symbol_name() == name)
      return operation.get();
  }
  return nullptr;
}

Operation *find_schedule(Module &module, const std::string &graph) {
  for (auto &operation : module.entry_block().operations()) {
    if (operation == nullptr || operation->name() != "sir.schedule")
      continue;
    if (argument_after(*operation, "for") == "@" + graph)
      return operation.get();
  }
  return nullptr;
}

bool inspect_graph(Operation &graph, GraphView &view,
                   pass::PassResult &result) {
  view.operation = &graph;
  if (graph.region_count() != 1 || graph.region(0).block_count() != 1) {
    error(result, graph,
          "OpFusion requires producer and consumer graphs with one block");
    return false;
  }
  view.block = &graph.region(0).block(0);
  for (auto &operation : view.block->operations()) {
    if (operation == nullptr)
      continue;
    if (operation->name() == "cir.input") {
      view.inputs.push_back(operation.get());
    } else if (operation->name() == "cir.output") {
      if (view.output != nullptr) {
        error(result, graph, "OpFusion requires exactly one graph output");
        return false;
      }
      view.output = operation.get();
      if (operation->operand_count() != 1) {
        error(result, *operation, "cir.output must have one operand");
        return false;
      }
      view.output_value = operation->operand(0);
    }
  }
  if (view.inputs.size() != 1 || view.output == nullptr ||
      !view.output_value.valid()) {
    error(result, graph,
          "OpFusion currently supports exactly one input and one output");
    return false;
  }
  return true;
}

bool is_computation(const Operation &operation) {
  return operation.name() == "cir.add" || operation.name() == "cir.sub" ||
         operation.name() == "cir.mul" || operation.name() == "cir.div" ||
         operation.name() == "cir.relu" || operation.name() == "cir.neg" ||
         ir::find_math_intrinsic(operation.name(), &ir::MathIntrinsic::cir) ||
         operation.name() == "cir.constant" || operation.name() == "cir.cmp" ||
         operation.name() == "cir.if" || operation.name() == "cir.yield";
}

bool is_register_intermediate(const Operation &fusion) {
  if (fusion.region_count() != 1 || fusion.region(0).block_count() != 1)
    return false;
  const Block &block = fusion.region(0).block(0);
  for (const auto &operation : block.operations()) {
    if (operation != nullptr && operation->name() == "sir.intermediate")
      return operation->generic_arguments().size() == 1 &&
             operation->generic_arguments()[0] == "register";
  }
  return false;
}

bool compatible(GraphView &producer, GraphView &consumer,
                const Operation &fusion, pass::PassResult &result) {
  if (producer.inputs.front()->result_count() != 1 ||
      consumer.inputs.front()->result_count() != 1) {
    error(result, fusion, "OpFusion graph inputs must produce one value");
    return false;
  }
  if (producer.output_value.type() !=
      consumer.inputs.front()->result(0).type()) {
    error(result, fusion,
          "OpFusion producer output and consumer input types must match");
    return false;
  }
  if (producer.output_value.type() != consumer.output_value.type()) {
    error(result, fusion,
          "OpFusion currently requires the fused output type to match the "
          "producer type");
    return false;
  }
  for (Operation *input : producer.inputs) {
    if (input->result(0).type().spelling().find("tensor<") != 0) {
      error(result, *input, "OpFusion requires tensor graph inputs");
      return false;
    }
  }
  return true;
}

bool map_value(const std::map<std::uint64_t, Value> &values, Value source,
               Value &mapped) {
  const auto found = values.find(source.id());
  if (found == values.end())
    return false;
  mapped = found->second;
  return mapped.valid();
}

std::string unique_result_name(const Block &block, std::string preferred) {
  if (preferred.empty())
    preferred = "v";
  auto exists = [&](const std::string &name) {
    for (const Block *scope = &block; scope != nullptr;) {
      for (const auto &operation : scope->operations()) {
        for (const auto &result : operation->results())
          if (result->name_ == name)
            return true;
      }
      const Operation *parent = scope->parent_region()->parent_operation();
      scope = parent ? parent->parent_block() : nullptr;
    }
    return false;
  };
  if (!exists(preferred))
    return preferred;
  for (std::size_t suffix = 1;; ++suffix) {
    const std::string candidate = preferred + "_" + std::to_string(suffix);
    if (!exists(candidate))
      return candidate;
  }
}

bool clone_operation(const Operation &source, Block &destination,
                     std::map<std::uint64_t, Value> &values,
                     pass::PassResult &result) {
  if (!is_computation(source)) {
    error(result, source,
          "OpFusion encountered an unsupported operation in a computation "
          "graph: " +
              source.name());
    return false;
  }
  std::vector<Value> operands;
  operands.reserve(source.operand_count());
  for (std::size_t i = 0; i < source.operand_count(); ++i) {
    Value mapped;
    if (!map_value(values, source.operand(i), mapped)) {
      error(result, source,
            "OpFusion encountered an operand that is not available in SSA map");
      return false;
    }
    operands.push_back(mapped);
  }
  std::vector<Type> result_types;
  result_types.reserve(source.result_count());
  for (const auto &value : source.results())
    result_types.push_back(value->type_);
  Operation &copy = destination.create_operation(
      source.name(), operands, result_types, source.location());
  for (const std::string &argument : source.generic_arguments())
    copy.add_generic_argument(argument);
  for (const auto &attribute : source.attributes())
    copy.add_attribute(attribute.first, attribute.second);
  if (source.has_type_annotation())
    copy.set_type_annotation(source.type_annotation());
  for (std::size_t i = 0; i < source.result_count(); ++i)
    copy.result(i).set_name(
        unique_result_name(destination, source.result(i).name()));
  for (const auto &region : source.regions()) {
    Block &branch = copy.add_region().add_block();
    auto branch_values = values;
    for (const auto &operation : region->block(0).operations()) {
      if (!clone_operation(*operation, branch, branch_values, result))
        return false;
    }
  }
  for (std::size_t i = 0; i < source.result_count(); ++i)
    values[source.result(i).id()] = copy.result(i);
  return true;
}

struct SchedulePlan {
  bool canonical = false;
  int tile = 0;
  bool explicit_launch = false;
};

std::string cir_ref(Value value) {
  const std::string name = value.name().empty()
                               ? "v" + std::to_string(value.id())
                               : value.name();
  return "cir(%" + name + ")";
}

bool has_argument(const Operation &op, const std::string &arg) {
  return op.generic_arguments().size() == 1 &&
         op.generic_arguments().front() == arg;
}

bool has_attribute(const Operation &op, std::string_view key,
                   std::string_view value) {
  const auto *attr = op.attribute(key);
  return attr && *attr == value;
}

int positive_attribute(const Operation &op, std::string_view key) {
  const auto *attr = op.attribute(key);
  if (!attr)
    return 0;
  int value = 0;
  const auto *end = attr->data() + attr->size();
  const auto parsed = std::from_chars(attr->data(), end, value);
  return parsed.ec == std::errc{} && parsed.ptr == end && value > 0 ? value : 0;
}

bool operands_are(const Operation &op, std::initializer_list<Value> values) {
  if (op.operand_count() != values.size())
    return false;
  std::size_t index = 0;
  for (Value value : values)
    if (op.operand(index++) != value)
      return false;
  return true;
}

bool inspect_schedule(const Operation &schedule, const GraphView &graph,
                      SchedulePlan &plan, pass::PassResult &result) {
  const Block &block = schedule.region(0).block(0);
  std::map<std::string_view, std::vector<const Operation *>> operations;
  for (const auto &op : block.operations())
    operations[op->name()].push_back(op.get());
  auto single = [&](std::string_view name) -> const Operation * {
    auto found = operations.find(name);
    return found != operations.end() && found->second.size() == 1
               ? found->second.front()
               : nullptr;
  };
  plan.canonical = operations.count("sir.axis") || operations.count("sir.split") ||
                   operations.count("sir.view");
  if (!plan.canonical)
    return true;
  auto reject = [&](const char *reason) {
    error(result, schedule, std::string("OpFusion: ") + reason + " in @" +
                                schedule.symbol_name());
    return false;
  };
  const auto tensor = Type::custom("tensor<?xf32>");
  const Value graph_input = graph.inputs.front()->result(0);
  if (graph_input.type() != tensor || graph.output_value.type() != tensor)
    return reject("expected one-dimensional dynamic F32 input and output");
  const auto *target = single("sir.target");
  const auto *exec = single("sir.exec");
  const auto *axis = single("sir.axis");
  const auto *split = single("sir.split");
  const auto *base = single("sir.layout");
  const auto *tiled = single("sir.tile_layout");
  const auto *input = single("sir.input");
  const auto *output = single("sir.output");
  const auto *write = single("sir.writeback");
  const auto *read = single("sir.cache_read");
  const auto *launch = single("sir.launch_config");
  const auto &views = operations["sir.view"];
  const auto &extents = operations["sir.extent"];
  if (!target || !exec || !axis || !split || !base || !tiled || !input ||
      !output || !write || views.size() != 2 || extents.empty() ||
      extents.size() > 2 ||
      block.operation_count() != 11 + extents.size() + (read != nullptr) +
                                     (launch != nullptr))
    return reject("expected an initial single-tile elementwise schedule");
  for (const auto &op : block.operations()) {
    // Avoid normalizing away metadata or regions that this subset cannot honor.
    const auto &name = op->name();
    const bool launch_op = op.get() == launch;
    const std::size_t expected_attrs =
        launch_op ? (op->attribute("grid") ? 2 : 1)
                  : (op.get() == axis || op.get() == split || op.get() == base ||
                     op.get() == input || op.get() == output || op.get() == read);
    const bool reference = op.get() == axis || op.get() == input || op.get() == write;
    if (op->region_count() != 0 || op->has_type_annotation() ||
        op->attributes().size() != expected_attrs ||
        (!reference && name != "sir.target" && name != "sir.exec" &&
         !op->generic_arguments().empty()))
      return reject("unsupported schedule metadata");
  }
  if (!has_argument(*target, "musa") || !has_argument(*exec, "elementwise") ||
      !has_argument(*axis, cir_ref(graph.output_value)) ||
      !has_attribute(*axis, "dim", "0") || !operands_are(*split, {axis->result(0)}) ||
      !has_attribute(*base, "strides", "[1]") ||
      !operands_are(*tiled, {base->result(0), split->result(0), split->result(1)}))
    return reject("expected logical axis zero and a unit-stride tiled layout");
  plan.tile = positive_attribute(*split, "size");
  if (plan.tile == 0)
    return reject("expected a positive logical tile size");
  const Operation *length = nullptr;
  const Operation *grid = nullptr;
  for (const auto *extent : extents) {
    if (operands_are(*extent, {axis->result(0)}) && !length)
      length = extent;
    else if (operands_are(*extent, {split->result(1)}) && !grid)
      grid = extent;
    else
      return reject("unexpected extent definition");
  }
  if (!length || !operands_are(*base, {length->result(0)}) ||
      !has_argument(*input, cir_ref(graph_input)) ||
      !operands_are(*input, {base->result(0)}) ||
      !operands_are(*output, {base->result(0)}) ||
      !has_attribute(*input, "space", "global") ||
      !has_attribute(*output, "space", "global"))
    return reject("expected matching global input and output layouts");
  const Operation *input_view = nullptr;
  const Operation *output_view = nullptr;
  for (const auto *view : views) {
    if (operands_are(*view, {input->result(0), tiled->result(0)}))
      input_view = view;
    else if (operands_are(*view, {output->result(0), tiled->result(0)}))
      output_view = view;
  }
  if (!input_view || !output_view ||
      (read && (!operands_are(*read, {input_view->result(0)}) ||
                !has_attribute(*read, "space", "register"))) ||
      !has_argument(*write, cir_ref(graph.output_value)) ||
      !operands_are(*write, {output_view->result(0)}))
    return reject("unsupported input read or output writeback");
  if (launch && (!grid || !operands_are(*launch, {grid->result(0)}) ||
                 positive_attribute(*launch, "block_x") != plan.tile ||
                 (launch->attribute("grid") &&
                  !has_attribute(*launch, "grid", "ceildiv_n_T"))))
    return reject("unsupported launch configuration (requires grid = tile count and block_x = tile size)");
  plan.explicit_launch = launch != nullptr;
  return true;
}

void build_schedule(Operation &schedule, Value input, Value output,
                    const SchedulePlan &plan) {
  Block &block = schedule.add_region().add_block();
  auto make = [&](const char *name, const std::vector<Value> &operands = {},
                  const std::vector<Type> &results = {}) -> Operation & {
    return block.create_operation(name, operands, results, schedule.location());
  };
  const auto axis_type = Type::custom("!sir.axis");
  const auto layout_type = Type::custom("!sir.layout");
  const auto buffer_type = Type::custom("!sir.buffer");
  const auto view_type = Type::custom("!sir.view");
  make("sir.target").add_generic_argument("musa");
  make("sir.exec").add_generic_argument("elementwise");
  auto &axis = make("sir.axis");
  axis.add_generic_argument(cir_ref(output));
  axis.add_attribute("dim", "0");
  const Value i = axis.add_result(axis_type, "i");
  auto &split = make("sir.split", {i});
  split.add_attribute("size", std::to_string(plan.tile));
  const Value inner = split.add_result(axis_type, "inner");
  const Value tile = split.add_result(axis_type, "tile");
  const Value n = make("sir.extent", {i}).add_result(Type::index(), "n");
  // The existing SelectLaunchConfig and MapExecution use these result names.
  const Value grid = make("sir.extent", {tile}).add_result(Type::index(), "requested_grid");
  if (plan.explicit_launch)
    make("sir.launch_config", {grid}).add_attribute("block_x", std::to_string(plan.tile));
  auto &layout = make("sir.layout", {n});
  layout.add_attribute("strides", "[1]");
  const Value base = layout.add_result(layout_type, "base");
  const Value tiled = make("sir.tile_layout", {base, inner, tile}).add_result(layout_type, "tiled");
  auto &input_op = make("sir.input", {base});
  input_op.add_generic_argument(cir_ref(input));
  input_op.add_attribute("space", "global");
  const Value in_buf = input_op.add_result(buffer_type, "in_buf");
  auto &output_op = make("sir.output", {base});
  output_op.add_attribute("space", "global");
  const Value out_buf = output_op.add_result(buffer_type, "out_buf");
  const Value in_view = make("sir.view", {in_buf, tiled}).add_result(view_type, "in_view");
  const Value out_view = make("sir.view", {out_buf, tiled}).add_result(view_type, "out_view");
  make("sir.cache_read", {in_view}).add_attribute("space", "register");
  make("sir.writeback", {out_view}).add_generic_argument(cir_ref(output));
}

void copy_legacy_schedule(const Operation &source, Operation &schedule) {
  Block &destination = schedule.add_region().add_block();
  for (const auto &operation : source.region(0).block(0).operations()) {
    auto &copy = destination.create_operation(operation->name(), {}, {}, operation->location());
    for (const auto &argument : operation->generic_arguments())
      copy.add_generic_argument(argument);
  }
}

bool fuse_one(Module &module, const FusionView &fusion,
              pass::PassResult &result) {
  if (!fusion.used)
    return true;
  if (!is_register_intermediate(*fusion.operation)) {
    error(result, *fusion.operation,
          "OpFusion currently supports only register intermediates");
    return false;
  }
  Operation *producer_operation = find_graph(module, fusion.producer);
  Operation *consumer_operation = find_graph(module, fusion.consumer);
  if (producer_operation == nullptr || consumer_operation == nullptr) {
    error(result, *fusion.operation,
          "OpFusion producer or consumer graph was not found");
    return false;
  }
  Operation *producer_schedule = find_schedule(module, fusion.producer);
  Operation *consumer_schedule = find_schedule(module, fusion.consumer);
  if (producer_schedule == nullptr || consumer_schedule == nullptr) {
    error(result, *fusion.operation,
          "OpFusion requires schedules for producer and consumer graphs");
    return false;
  }
  const std::string schedule_name = fusion.name + "_musa";
  Block &request = fusion.operation->region(0).block(0);
  for (const auto &op : request.operations()) {
    if (op->name() != "sir.status")
      continue;
    const auto *schedule = find_schedule(module, fusion.name);
    if (has_argument(*op, "applied") && find_graph(module, fusion.name) &&
        schedule && schedule->symbol_name() == schedule_name)
      return true;
    error(result, *fusion.operation, "OpFusion request has an inconsistent status");
    return false;
  }
  for (const auto &op : module.entry_block().operations()) {
    // The legacy request and its generated graph share a name.
    if (op.get() != fusion.operation &&
        (op->symbol_name() == fusion.name || op->symbol_name() == schedule_name)) {
      error(result, *fusion.operation,
            "OpFusion result symbol already exists for " + fusion.name);
      return false;
    }
  }

  GraphView producer;
  GraphView consumer;
  SchedulePlan producer_plan;
  SchedulePlan consumer_plan;
  if (!inspect_graph(*producer_operation, producer, result) ||
      !inspect_graph(*consumer_operation, consumer, result) ||
      !compatible(producer, consumer, *fusion.operation, result) ||
      !inspect_schedule(*producer_schedule, producer, producer_plan, result) ||
      !inspect_schedule(*consumer_schedule, consumer, consumer_plan, result))
    return false;
  if (producer_plan.canonical != consumer_plan.canonical) {
    error(result, *fusion.operation, "OpFusion cannot mix legacy and SSA schedules");
    return false;
  }
  if (producer_plan.canonical && producer_plan.tile != consumer_plan.tile) {
    error(result, *fusion.operation,
          "OpFusion logical tile size mismatch: producer " +
              std::to_string(producer_plan.tile) + ", consumer " +
              std::to_string(consumer_plan.tile));
    return false;
  }
  producer_plan.explicit_launch |= consumer_plan.explicit_launch;

  // Build and verify both results before making either visible in the module.
  Module generated(module.context());
  Operation &graph = generated.entry_block().create_operation(
      "cir.graph", {}, {}, fusion.operation->location(), fusion.name);
  Block &block = graph.add_region().add_block();
  std::map<std::uint64_t, Value> values;

  const auto clone_input = [&](Operation *source) {
    Operation &copy = block.create_operation(
        "cir.input", {}, {source->result(0).type()}, source->location());
    copy.result(0).set_name(source->result(0).name());
    values[source->result(0).id()] = copy.result(0);
  };
  clone_input(producer.inputs.front());

  Value producer_output;
  for (const auto &operation : producer.block->operations()) {
    if (operation == nullptr || operation.get() == producer.inputs.front() ||
        operation.get() == producer.output)
      continue;
    if (!clone_operation(*operation, block, values, result))
      return false;
  }
  if (!map_value(values, producer.output_value, producer_output)) {
    error(result, *fusion.operation,
          "OpFusion could not map the producer output value");
    return false;
  }

  bool consumer_input_mapped = false;
  Value fused_output;
  for (const auto &operation : consumer.block->operations()) {
    if (operation == nullptr || operation.get() == consumer.output)
      continue;
    if (operation.get() == consumer.inputs.front()) {
      values[operation->result(0).id()] = producer_output;
      consumer_input_mapped = true;
      continue;
    }
    if (!clone_operation(*operation, block, values, result))
      return false;
  }
  if (!consumer_input_mapped ||
      !map_value(values, consumer.output_value, fused_output)) {
    error(result, *fusion.operation,
          "OpFusion could not map the consumer input or output value");
    return false;
  }
  block.create_operation("cir.output", {fused_output}, {},
                         consumer.output->location());

  Operation &schedule = generated.entry_block().create_operation(
      "sir.schedule", {}, {}, consumer_schedule->location(), schedule_name);
  schedule.add_generic_argument("for");
  schedule.add_generic_argument("@" + fusion.name);
  if (producer_plan.canonical)
    build_schedule(schedule, block.operation(0).result(0), fused_output, producer_plan);
  else
    copy_legacy_schedule(*consumer_schedule, schedule);

  const auto checked = csir::verify_csir(generated);
  if (!checked.ok()) {
    result.errors.push_back(checked.summary());
    return false;
  }
  for (auto &op : generated.entry_block().operations()) {
    module.register_symbol(*op);
    module.entry_block().append(std::move(op));
  }
  generated.entry_block().operations().clear();
  request.create_operation("sir.status", {}, {}, fusion.operation->location())
      .add_generic_argument("applied");
  return true;
}

} // namespace

pass::PassResult OpFusionPass::run(ir::Module &module) {
  pass::PassResult result;
  const auto checked = csir::verify_csir(module);
  if (!checked.ok()) {
    result.errors.push_back(checked.summary());
    return result;
  }
  std::vector<FusionView> fusions;
  for (auto &operation : module.entry_block().operations()) {
    if (operation == nullptr || operation->name() != "sir.fusion")
      continue;
    FusionView fusion;
    if (read_fusion(*operation, fusion, result))
      fusions.push_back(std::move(fusion));
  }
  if (!result.ok())
    return result;
  for (const FusionView &fusion : fusions) {
    if (!fuse_one(module, fusion, result))
      break;
  }
  return result;
}

} // namespace mulang::accel::passes
