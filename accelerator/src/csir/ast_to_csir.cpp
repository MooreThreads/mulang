#include "csir/ast_to_csir.hpp"

#include "ir/math_intrinsics.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mulang::accel::csir {
namespace {

namespace frontend = mulang_frontend;

using frontend::Arena;
using frontend::Node;
using frontend::NodeId;
using frontend::Tag;
using frontend::Type;

class Builder {
public:
  Builder(const frontend::ParseResult &tree, const frontend::TypeArena &types,
          ir::IRContext &context, std::string file)
      : tree_(tree), types_(types), context_(context), file_(std::move(file)) {}

  ASTBuildResult run() {
    ASTBuildResult result;
    result.module = std::make_unique<ir::Module>(context_);
    const Node &root = arena()[tree_.root];
    std::size_t kernel_count = 0;
    for (NodeId declaration : root.children) {
      if (arena()[declaration].tag != Tag::SDeviceDef)
        continue;
      ++kernel_count;
      lower_device(declaration, *result.module, result);
    }
    std::set<std::string> devices;
    collect_device_names(tree_.root, devices);
    std::vector<NodeId> specialized;
    collect_specialized_calls(tree_.root, devices, specialized);
    for (NodeId call : specialized) {
      const Node &callee = node(node(call).children[0]);
      const auto declaration = std::find_if(
          root.children.begin(), root.children.end(), [&](NodeId id) {
            return arena()[id].tag == Tag::SDeviceDef &&
                   arena()[id].text == callee.text;
          });
      if (declaration != root.children.end())
        lower_specialized_call(call, arena()[*declaration], *result.module,
                               result);
    }
    lower_fusions(*result.module, result);
    if (kernel_count == 0) {
      result.errors.push_back({"checked AST contains no device kernel", {}});
      result.module.reset();
      return result;
    }
    return result;
  }

private:
  const Arena &arena() const { return tree_.arena; }
  const Node &node(NodeId id) const { return arena()[id]; }

  void error(ASTBuildResult &result, NodeId id, std::string message) const {
    ASTBuildError diagnostic;
    diagnostic.message = std::move(message);
    if (id >= 0 && static_cast<std::size_t>(id) < arena().size()) {
      diagnostic.span = node(id).span;
    }
    result.errors.push_back(std::move(diagnostic));
  }

  std::string scalar_type(NodeId id) const {
    const Node &value = node(id);
    if (value.tag == Tag::ConstArg && !value.children.empty())
      return scalar_type(value.children[0]);
    if (value.tag == Tag::ConstName || value.tag == Tag::Name)
      return value.text;
    return value.text;
  }

  std::string cir_type(NodeId id) const {
    const Node &value = node(id);
    if (value.tag == Tag::Some && !value.children.empty())
      return cir_type(value.children[0]);
    if (value.tag == Tag::TResolvedType) {
      const auto type_id = std::atoi(value.text.c_str());
      if (type_id >= 0 && static_cast<std::size_t>(type_id) < types_.size()) {
        const Type &resolved = types_[type_id];
        if (resolved.tag == mulang_vm::TypeTag::Tensor &&
            resolved.children.size() >= 2) {
          const std::string dtype = type_text(resolved.children[0]);
          return "tensor<?x" + dtype + ">";
        }
      }
    }
    if (value.tag != Tag::TAppliedType || value.children.empty())
      return {};

    const auto &arguments = node(value.children[0]).children;
    if (arguments.size() < 2 ||
        (value.text != "Tensor" && value.text != "gtensor")) {
      return {};
    }

    std::string dtype = scalar_type(arguments[0]);
    if (dtype == "F32" ||
        (dtype.size() >= 3 && dtype.compare(dtype.size() - 3, 3, "F32") == 0))
      dtype = "f32";
    else if (dtype == "F64" || (dtype.size() >= 3 &&
                                dtype.compare(dtype.size() - 3, 3, "F64") == 0))
      dtype = "f64";
    else if (dtype == "F16" || (dtype.size() >= 3 &&
                                dtype.compare(dtype.size() - 3, 3, "F16") == 0))
      dtype = "f16";
    else if (dtype == "I32" || (dtype.size() >= 3 &&
                                dtype.compare(dtype.size() - 3, 3, "I32") == 0))
      dtype = "i32";
    else
      dtype = "unknown";

    const std::string dimension =
        (value.text == "gtensor" && arguments.size() >= 3)
            ? "?"
            : (scalar_type(arguments[1]) == "_" ? "?" : scalar_type(arguments[1]));
    return "tensor<" + dimension + "x" + dtype + ">";
  }

  std::string type_text(mulang_frontend::TypeId id) const {
    if (id < 0 || static_cast<std::size_t>(id) >= types_.size())
      return "unknown";
    const Type &value = types_[id];
    if (!value.text.empty())
      return value.text;
    return "unknown";
  }

  struct AssignmentMatch {
    bool found = false;
    std::string output;
    NodeId source = 0;
    NodeId index = 0;
  };


  struct FusionDecl {
    std::string name;
    std::string producer;
    std::string consumer;
    NodeId source = 0;
    bool used = false;
  };

  bool composition(NodeId id, std::string &producer,
                   std::string &consumer) const {
    const Node &value = node(id);
    if (value.tag != Tag::EBinOp || value.text != "GtGt" ||
        value.children.size() != 2)
      return false;
    const Node &left = node(value.children[0]);
    const Node &right = node(value.children[1]);
    if (left.tag != Tag::EVar || right.tag != Tag::EVar)
      return false;
    producer = left.text;
    consumer = right.text;
    return true;
  }

  void collect_device_names(NodeId id,
                            std::set<std::string> &devices) const {
    const Node &value = node(id);
    if (value.tag == Tag::SDeviceDef)
      devices.insert(value.text);
    for (NodeId child : value.children)
      collect_device_names(child, devices);
  }

  void collect_fusions(NodeId id, const std::set<std::string> &devices,
                       std::vector<FusionDecl> &fusions) const {
    const Node &value = node(id);
    if (value.tag == Tag::SVar && value.children.size() >= 3) {
      const Node &initializer = node(value.children[2]);
      if (initializer.tag == Tag::Some && !initializer.children.empty()) {
        std::string producer;
        std::string consumer;
        if (composition(initializer.children[0], producer, consumer) &&
            devices.count(producer) != 0 && devices.count(consumer) != 0) {
          FusionDecl fusion{value.text, producer, consumer, id, false};
          fusion.used = has_composition_call(id, value.text);
          // Calls may occur outside the declaration subtree, especially for a
          // module-level composition. The complete tree is scanned below.
          fusions.push_back(std::move(fusion));
        }
      }
    }
    for (NodeId child : value.children)
      collect_fusions(child, devices, fusions);
  }

  bool has_composition_call(NodeId id, const std::string &name) const {
    const Node &value = node(id);
    if (value.tag == Tag::ECall && value.children.size() == 2) {
      const Node &callee = node(value.children[0]);
      if (callee.tag == Tag::EVar && callee.text == name)
        return true;
    }
    for (NodeId child : value.children) {
      if (has_composition_call(child, name))
        return true;
    }
    return false;
  }

  void mark_fusion_uses(NodeId id, std::vector<FusionDecl> &fusions) const {
    const Node &value = node(id);
    if (value.tag == Tag::ECall && value.children.size() == 2) {
      const Node &callee = node(value.children[0]);
      if (callee.tag == Tag::EVar) {
        for (FusionDecl &fusion : fusions) {
          if (fusion.name == callee.text)
            fusion.used = true;
        }
      }
    }
    for (NodeId child : value.children)
      mark_fusion_uses(child, fusions);
  }

  void add_fusion(const FusionDecl &fusion, ir::Module &module,
                  ASTBuildResult &result) const {
    ir::Operation &operation = module.entry_block().create_operation(
        "sir.fusion", {}, {}, location(fusion.source), fusion.name);
    operation.add_generic_argument("producer");
    operation.add_generic_argument("@" + fusion.producer);
    operation.add_generic_argument("consumer");
    operation.add_generic_argument("@" + fusion.consumer);
    operation.add_generic_argument("used");
    operation.add_generic_argument(fusion.used ? "true" : "false");

    ir::Block &block = operation.add_region().add_block();
    ir::Operation &target = block.create_operation("sir.target");
    target.add_generic_argument("musa");
    ir::Operation &kind = block.create_operation("sir.kind");
    kind.add_generic_argument("elementwise");
    ir::Operation &intermediate = block.create_operation("sir.intermediate");
    intermediate.add_generic_argument("register");
    ir::Operation &used = block.create_operation("sir.used");
    used.add_generic_argument(fusion.used ? "true" : "false");
    (void)result;
  }

  void lower_fusions(ir::Module &module, ASTBuildResult &result) const {
    std::set<std::string> devices;
    collect_device_names(tree_.root, devices);
    std::vector<FusionDecl> fusions;
    collect_fusions(tree_.root, devices, fusions);
    mark_fusion_uses(tree_.root, fusions);

    std::set<std::string> names;
    for (const FusionDecl &fusion : fusions) {
      if (!names.insert(fusion.name).second) {
        error(result, fusion.source,
              "duplicate device fusion declaration: " + fusion.name);
        continue;
      }
      add_fusion(fusion, module, result);
    }
  }

  struct Tiling {
    std::set<NodeId> divisions;
    std::optional<int> width;
    std::string runtime_width;
    std::string output_buffer;
  };

  bool device_argument_requires_specialization(
      NodeId id, const std::set<std::string> &devices) const {
    const Node &value = node(id);
    if (value.tag == Tag::EVar || value.tag == Tag::EInt ||
        value.tag == Tag::EFloat || value.tag == Tag::EDouble)
      return false;
    if (value.tag == Tag::ECall && value.children.size() == 2) {
      const Node &callee = node(value.children[0]);
      if (callee.tag == Tag::EVar && devices.count(callee.text) != 0)
        return false;
    }
    return true;
  }

  bool specialized_call(NodeId id, const std::set<std::string> &devices,
                        std::string &kernel) const {
    const Node &call = node(id);
    if (call.tag != Tag::ECall || call.children.size() != 2)
      return false;
    const Node &callee = node(call.children[0]);
    if (callee.tag != Tag::EVar || devices.count(callee.text) == 0)
      return false;
    const Node &arguments = node(call.children[1]);
    if (arguments.tag != Tag::List)
      return false;
    for (NodeId argument : arguments.children) {
      const Node &item = node(argument);
      if (item.tag == Tag::PositionalArg && item.children.size() == 1 &&
          device_argument_requires_specialization(item.children[0], devices)) {
        kernel = callee.text;
        return true;
      }
    }
    return false;
  }

  void collect_argument_names(NodeId id, std::vector<std::string> &names) const {
    const Node &value = node(id);
    if (value.tag == Tag::EVar) {
      if (value.text != "g" &&
          std::find(names.begin(), names.end(), value.text) == names.end())
        names.push_back(value.text);
      return;
    }
    if (value.tag == Tag::EBinOp && value.text == "Div" &&
        value.children.size() == 2) {
      // The divisor is a tile expression. It is represented in SIR metadata,
      // rather than becoming a scalar device input or cir.div.
      collect_argument_names(value.children[0], names);
      return;
    }
    if (value.tag == Tag::ECall && value.children.size() == 2) {
      const Node &arguments = node(value.children[1]);
      if (arguments.tag == Tag::List) {
        for (NodeId argument : arguments.children) {
          const Node &item = node(argument);
          if (item.tag == Tag::PositionalArg && item.children.size() == 1)
            collect_argument_names(item.children[0], names);
        }
      }
      return;
    }
    for (NodeId child : value.children)
      collect_argument_names(child, names);
  }

  void analyze_call_tiling(NodeId id, Tiling &tiling) const {
    const Node &value = node(id);
    if (value.tag == Tag::EBinOp && value.text == "Div" &&
        value.children.size() == 2) {
      tiling.divisions.insert(id);
      const Node &divisor = node(value.children[1]);
      if (divisor.tag == Tag::EInt) {
        int size = 0;
        const auto parsed = std::from_chars(
            divisor.text.data(), divisor.text.data() + divisor.text.size(), size);
        if (parsed.ec == std::errc{} && parsed.ptr == divisor.text.data() + divisor.text.size() &&
            size > 0)
          tiling.width = size;
      } else if (divisor.tag == Tag::EVar) {
        tiling.runtime_width = divisor.text;
      }
      analyze_call_tiling(value.children[0], tiling);
      return;
    }
    for (NodeId child : value.children)
      analyze_call_tiling(child, tiling);
  }

  void collect_specialized_calls(NodeId id, const std::set<std::string> &devices,
                                 std::vector<NodeId> &calls) const {
    std::string kernel;
    if (specialized_call(id, devices, kernel))
      calls.push_back(id);
    for (NodeId child : node(id).children)
      collect_specialized_calls(child, devices, calls);
  }

  void find_assignment(NodeId id, AssignmentMatch &match) const {
    if (match.found)
      return;
    const Node &value = node(id);
    if (value.tag == Tag::SSubscriptAssign && value.children.size() >= 3) {
      const Node &target = node(value.children[0]);
      if (target.tag == Tag::EVar) {
        match = {true, target.text, id, value.children[1]};
        return;
      }
    }
    for (NodeId child : value.children)
      find_assignment(child, match);
  }


  bool assignment(NodeId id, std::string &output, NodeId &index,
                  NodeId &value) const {
    const Node &assignment_node = node(id);
    if (assignment_node.tag != Tag::SSubscriptAssign ||
        assignment_node.children.size() < 3)
      return false;
    const Node &target = node(assignment_node.children[0]);
    if (target.tag != Tag::EVar)
      return false;
    output = target.text;
    index = assignment_node.children[1];
    value = assignment_node.children[2];
    return true;
  }

  bool is_builtin_call(NodeId id, std::string_view name) const {
    const Node &call = node(id);
    if (call.tag != Tag::ECall || call.children.size() != 2)
      return false;
    const Node &callee = node(call.children[0]);
    return callee.tag == Tag::EFieldAccess && callee.text == name &&
           callee.children.size() == 1 &&
           node(callee.children[0]).tag == Tag::EVar &&
           node(callee.children[0]).text == "g";
  }

  bool full_slice(NodeId id) const {
    const Node &value = node(id);
    return value.tag == Tag::List && value.children.empty();
  }

  // The host checker leaves device expressions to accel-dslc. Resolve the
  // tensor / tiler overload in source order, before lowering numeric division.
  struct DeviceValue {
    enum Kind { Other, Tensor, Integer, Layout } kind = Other;
    std::optional<int>
        constant;       // Integer value or validated rank-one tile size.
    std::string buffer; // Underlying allocation for a tensor view.
  };
  using DeviceScope = std::map<std::string, DeviceValue>;

  static std::optional<int> checked_integer(std::int64_t n) {
    if (n < std::numeric_limits<int>::min() ||
        n > std::numeric_limits<int>::max())
      return {};
    return static_cast<int>(n);
  }

  DeviceValue device_value(NodeId id, const DeviceScope &scope, Tiling &tiling,
                           ASTBuildResult &result) const {
    const auto &v = node(id);
    if (v.tag == Tag::EVar) {
      auto it = scope.find(v.text);
      return it == scope.end() ? DeviceValue{} : it->second;
    }
    if (v.tag == Tag::EInt) {
      int n;
      const char *end = v.text.data() + v.text.size();
      auto parsed = std::from_chars(v.text.data(), end, n);
      if (parsed.ec == std::errc{} && parsed.ptr == end)
        return {DeviceValue::Integer, n, {}};
      return {DeviceValue::Integer, {}, {}};
    }
    if (is_builtin_call(id, "layout")) {
      const auto &args = node(v.children[1]).children;
      if (args.size() == 1 && node(args[0]).tag == Tag::PositionalArg) {
        const auto &literal = node(node(args[0]).children.at(0));
        if (literal.tag == Tag::EArrayLiteral && literal.children.size() == 2) {
          const auto &shape = node(literal.children[0]).children;
          const auto &stride = node(literal.children[1]).children;
          if (shape.size() == 1 && stride.size() == 1) {
            const auto size = device_value(shape[0], scope, tiling, result);
            const auto step = device_value(stride[0], scope, tiling, result);
            if (size.kind == DeviceValue::Integer &&
                size.constant.value_or(0) > 0 &&
                step.kind == DeviceValue::Integer && step.constant == 1)
              return {DeviceValue::Layout, size.constant, {}};
          }
        }
      }
      error(result, id,
            "elementwise tiler requires g.layout([positive constant size] : "
            "[1])");
      return {};
    }
    if (is_builtin_call(id, "size") || is_builtin_call(id, "ceildiv"))
      return {DeviceValue::Integer, {}, {}};
    if (is_builtin_call(id, "zeros_like"))
      return {DeviceValue::Tensor, {}, {}};

    if (v.tag == Tag::EBinOp && v.children.size() == 2) {
      const auto lhs = device_value(v.children[0], scope, tiling, result);
      const auto rhs = device_value(v.children[1], scope, tiling, result);
      if (v.text == "Div" && lhs.kind == DeviceValue::Tensor &&
          (rhs.kind == DeviceValue::Integer ||
           rhs.kind == DeviceValue::Layout)) {
        if (rhs.constant.value_or(0) <= 0)
          error(result, v.children[1],
                "tile size must be a positive compile-time integer");
        else if (tiling.width && tiling.width != rhs.constant)
          error(result, id,
                "elementwise tensor views must use the same tile size");
        else {
          tiling.width = rhs.constant;
          tiling.divisions.insert(id);
        }
        return lhs;
      }
      if (lhs.kind == DeviceValue::Layout || rhs.kind == DeviceValue::Layout) {
        error(result, id, "layout operand requires tensor / layout");
        return {};
      }
      if (lhs.kind == DeviceValue::Tensor || rhs.kind == DeviceValue::Tensor)
        return {DeviceValue::Tensor, {}, {}};
      if (lhs.kind == DeviceValue::Integer &&
          rhs.kind == DeviceValue::Integer) {
        DeviceValue value{DeviceValue::Integer, {}, {}};
        if (lhs.constant && rhs.constant) {
          const std::int64_t a = *lhs.constant, b = *rhs.constant;
          if (v.text == "Add")
            value.constant = checked_integer(a + b);
          if (v.text == "Sub")
            value.constant = checked_integer(a - b);
          if (v.text == "Mul")
            value.constant = checked_integer(a * b);
          if (v.text == "Div" && b != 0)
            value.constant = checked_integer(a / b);
        }
        return value;
      }
      return {};
    }
    if (v.tag == Tag::EUnaryOp && v.text == "Neg") {
      auto operand = device_value(v.children.at(0), scope, tiling, result);
      operand.buffer.clear();
      if (operand.kind == DeviceValue::Integer && operand.constant)
        operand.constant = checked_integer(-std::int64_t(*operand.constant));
      return operand;
    }

    // Visit call arguments and conditional branches as well as top-level
    // initializers: a tile division can be nested inside an expression.
    bool tensor = false;
    for (NodeId child : v.children)
      tensor |= device_value(child, scope, tiling, result).kind ==
                DeviceValue::Tensor;
    if (tensor && v.tag != Tag::ESubscript)
      return {DeviceValue::Tensor, {}, {}};
    return {};
  }

  void analyze_tiles(NodeId body, DeviceScope scope,
                     const AssignmentMatch &store, Tiling &tiling,
                     ASTBuildResult &result) const {
    for (NodeId id : node(body).children) {
      const auto &stmt = node(id);
      if (stmt.tag == Tag::SVar && stmt.children.size() >= 3) {
        const auto &init = node(stmt.children[2]);
        if (init.tag != Tag::Some || init.children.empty())
          continue;
        NodeId expr = init.children.front();
        auto value = device_value(expr, scope, tiling, result);
        if (is_builtin_call(expr, "zeros_like"))
          value.buffer = stmt.text;
        if (node(stmt.children[0]).tag == Tag::Mutable)
          value.constant.reset();
        scope.insert_or_assign(stmt.text, std::move(value));
      } else if (stmt.tag == Tag::SIf && stmt.children.size() == 3) {
        device_value(stmt.children[0], scope, tiling, result);
        analyze_tiles(stmt.children[1], scope, store, tiling, result);
        const auto &otherwise = node(stmt.children[2]);
        if (otherwise.tag == Tag::Some)
          analyze_tiles(otherwise.children.at(0), scope, store, tiling, result);
      } else {
        if (id == store.source) {
          auto it = scope.find(store.output);
          if (it != scope.end())
            tiling.output_buffer = it->second.buffer;
        }
        device_value(id, scope, tiling, result);
      }
    }
  }

  bool same_expression(NodeId left, NodeId right) const {
    const Node &a = node(left);
    const Node &b = node(right);
    if (a.tag != b.tag || a.text != b.text ||
        a.children.size() != b.children.size())
      return false;
    for (std::size_t i = 0; i < a.children.size(); ++i) {
      if (!same_expression(a.children[i], b.children[i]))
        return false;
    }
    return true;
  }

  struct ExpressionState {
    const std::map<std::string, ir::Value> &inputs;
    const std::map<std::string, NodeId> &bindings;
    ir::Block &block;
    ir::Type type;
    ASTBuildResult &result;
    NodeId index;
    const Tiling &tiling;
    std::vector<std::string> active_bindings;
    std::map<std::string, ir::Value> locals;
    bool zero_initialized;
  };

  ir::Value lower_expression(NodeId id, ExpressionState &state) const {
    const Node &value = node(id);

    if (state.tiling.divisions.count(id))
      return lower_expression(value.children[0], state);

    if (value.tag == Tag::ESubscript && value.children.size() == 2) {
      const Node &indices = node(value.children[1]);
      if (indices.children.size() != 1 ||
          !same_expression(indices.children[0], state.index)) {
        error(state.result, id,
              "elementwise input must use the same index as the output");
        return {};
      }
      const Node &base = node(value.children[0]);
      if (base.tag == Tag::EVar) {
        const auto input = state.inputs.find(base.text);
        if (input != state.inputs.end())
          return input->second;
      }
      error(state.result, id,
            "device expression must index a gtensor kernel parameter");
      return {};
    }

    if (value.tag == Tag::EVar) {
      const auto local = state.locals.find(value.text);
      if (local != state.locals.end())
        return local->second;

      const auto input = state.inputs.find(value.text);
      if (input != state.inputs.end())
        return input->second;

      const auto binding = state.bindings.find(value.text);
      if (binding == state.bindings.end()) {
        error(state.result, id,
              "device expression refers to an unknown local value: " +
                  value.text);
        return {};
      }
      if (std::find(state.active_bindings.begin(), state.active_bindings.end(),
                    value.text) != state.active_bindings.end()) {
        error(state.result, id, "cyclic device local value: " + value.text);
        return {};
      }
      state.active_bindings.push_back(value.text);
      ir::Value lowered = lower_expression(binding->second, state);
      state.active_bindings.pop_back();
      if (lowered.valid()) {
        if (lowered.name().empty())
          lowered.set_name(value.text);
        state.locals.emplace(value.text, lowered);
      }
      return lowered;
    }

    if (value.tag == Tag::EInt || value.tag == Tag::EFloat ||
        value.tag == Tag::EDouble) {
      // A tensor-typed constant broadcasts one scalar over the graph domain.
      ir::Operation &constant = state.block.create_operation(
          "cir.constant", {}, {state.type}, location(id));
      constant.add_generic_argument(value.text);
      return constant.result(0);
    }

    if (value.tag == Tag::ECall && value.children.size() == 2) {
      const Node &callee = node(value.children[0]);
      const bool cast = callee.tag == Tag::EVar && callee.text == "cvtFloat";
      const auto *intrinsic =
          is_builtin_call(id, callee.text)
              ? ir::find_math_intrinsic(callee.text,
                                        &ir::MathIntrinsic::builtin)
              : nullptr;
      if (!cast && !intrinsic) {
        error(state.result, id, "unsupported function call in device expression");
        return {};
      }
      const std::size_t arity = cast ? 1 : intrinsic->arity;
      const Node &arguments = node(value.children[1]);
      if (arguments.tag != Tag::List || arguments.children.size() != arity) {
        error(state.result, id,
              arity == 1 ? "device call expects exactly one positional argument"
                         : "device call expects exactly " +
                               std::to_string(arity) + " positional arguments");
        return {};
      }
      std::vector<ir::Value> operands;
      for (NodeId argument_id : arguments.children) {
        const Node &argument = node(argument_id);
        if (argument.tag != Tag::PositionalArg ||
            argument.children.size() != 1) {
          error(state.result, id, "device call requires positional arguments");
          return {};
        }
        ir::Value operand = lower_expression(argument.children[0], state);
        if (!operand.valid())
          return {};
        if (operand.type() != state.type && operand.type() != ir::Type::f32()) {
          error(state.result, id,
                "device call operand must match the output element type");
          return {};
        }
        operands.push_back(operand);
      }
      if (cast)
        return operands[0];
      const std::string &type = state.type.spelling();
      if (type.size() < 5 || type.compare(type.size() - 5, 5, "xf32>") != 0) {
        error(state.result, id,
              "g." + std::string(intrinsic->builtin) +
                  " requires F32 elementwise operands");
        return {};
      }
      return state.block
          .create_operation(std::string(intrinsic->cir), operands, {state.type},
                            location(id))
          .result(0);
    }

    if (value.tag == Tag::EUnaryOp && value.text == "Neg" &&
        value.children.size() == 1) {
      ir::Value operand = lower_expression(value.children[0], state);
      if (!operand.valid())
        return {};
      if (operand.type() != state.type && operand.type() != ir::Type::f32()) {
        error(state.result, id, "device negation requires a numeric operand");
        return {};
      }
      return state.block
          .create_operation("cir.neg", {operand}, {state.type}, location(id))
          .result(0);
    }

    if (value.tag == Tag::EBinOp && value.children.size() == 2) {
      const std::string operation = [&]() {
        if (value.text == "Add")
          return std::string("cir.add");
        if (value.text == "Sub")
          return std::string("cir.sub");
        if (value.text == "Mul")
          return std::string("cir.mul");
        if (value.text == "Div")
          return std::string("cir.div");
        return std::string{};
      }();
      std::string predicate;
      if (operation.empty() && value.text.size() == 2) {
        predicate = value.text;
        predicate[0] = static_cast<char>(std::tolower(
            static_cast<unsigned char>(predicate[0])));
      }
      if (operation.empty() && ir::comparison_symbol(predicate).empty()) {
        error(state.result, id,
              "unsupported binary operation in device expression: " +
                  value.text);
        return {};
      }
      ir::Value left = lower_expression(value.children[0], state);
      ir::Value right = lower_expression(value.children[1], state);
      if (!left.valid() || !right.valid())
        return {};
      if ((left.type() != state.type && left.type() != ir::Type::f32()) ||
          (right.type() != state.type && right.type() != ir::Type::f32())) {
        error(state.result, id, "device binary operands must be numeric");
        return {};
      }
      if (!predicate.empty()) {
        ir::Operation &comparison = state.block.create_operation(
            "cir.cmp", {left, right}, {ir::Type::boolean()}, location(id));
        comparison.add_generic_argument(predicate);
        return comparison.result(0);
      }
      return state.block
          .create_operation(operation, {left, right}, {state.type}, location(id))
          .result(0);
    }

    if (value.tag == Tag::EConditional && value.children.size() == 3) {
      const ir::Value condition = lower_expression(value.children[0], state);
      if (!condition.valid())
        return {};
      if (condition.type() != ir::Type::boolean()) {
        error(state.result, id, "device conditional expects a bool condition");
        return {};
      }
      ir::Operation &select = state.block.create_operation(
          "cir.if", {condition}, {state.type}, location(id));
      for (NodeId branch : {value.children[1], value.children[2]}) {
        ir::Block &region = select.add_region().add_block();
        ExpressionState branch_state{
            state.inputs, state.bindings,        region,       state.type,
            state.result, state.index,           state.tiling, {},
            state.locals, state.zero_initialized};
        ir::Value branch_value = lower_expression(branch, branch_state);
        if (!branch_value.valid())
          return {};
        if (branch_value.type() != state.type) {
          error(state.result, id,
                "device conditional branches must match the output type");
          return {};
        }
        region.create_operation("cir.yield", {branch_value}, {}, location(id));
      }
      return select.result(0);
    }

    error(state.result, id, "unsupported expression in device kernel");
    return {};
  }

  bool lower_statement(NodeId id, const std::string &output_name,
                       ExpressionState &state, ir::Value &output) const {
    const Node &statement = node(id);
    if (statement.tag == Tag::SVar && statement.children.size() >= 3) {
      const Node &initializer = node(statement.children[2]);
      if (node(statement.children[0]).tag == Tag::Immutable &&
          initializer.tag == Tag::Some && initializer.children.size() == 1) {
        ir::Value value = lower_expression(initializer.children[0], state);
        if (!value.valid())
          return false;
        state.locals.insert_or_assign(statement.text, value);
        return true;
      }
    }

    std::string target;
    NodeId index = 0;
    NodeId value = 0;
    if (assignment(id, target, index, value)) {
      if (target != output_name ||
          (!full_slice(index) && !same_expression(index, state.index))) {
        error(state.result, id,
              "elementwise stores must use the returned tensor and its index");
        return false;
      }
      output = lower_expression(value, state);
      if (output.valid() && output.type() != state.type) {
        error(state.result, id,
              "elementwise store value must match the output type");
        return false;
      }
      return output.valid();
    }

    if (statement.tag != Tag::SIf || statement.children.size() != 3) {
      error(state.result, id, "unsupported elementwise device statement");
      return false;
    }

    const ir::Value condition = lower_expression(statement.children[0], state);
    if (!condition.valid())
      return false;
    if (condition.type() != ir::Type::boolean()) {
      error(state.result, id, "device if expects a boolean condition");
      return false;
    }

    ir::Operation &branch = state.block.create_operation(
        "cir.if", {condition}, {state.type}, location(id));
    const Node &otherwise = node(statement.children[2]);
    const NodeId bodies[] = {
        statement.children[1],
        otherwise.tag == Tag::Some ? otherwise.children[0] : -1};
    for (NodeId body : bodies) {
      ir::Block &block = branch.add_region().add_block();
      ExpressionState nested{
          state.inputs, state.bindings,        block,        state.type,
          state.result, state.index,           state.tiling, {},
          state.locals, state.zero_initialized};
      ir::Value branch_output = output;
      if (body >= 0 &&
          !lower_statements(body, output_name, nested, branch_output))
        return false;
      if (!branch_output.valid()) {
        if (!state.zero_initialized) {
          error(state.result, id,
                "device if branch has no value for the output tensor");
          return false;
        }
        auto &zero = block.create_operation("cir.constant", {}, {state.type},
                                            location(id));
        zero.add_generic_argument("0.0");
        branch_output = zero.result(0);
      }
      block.create_operation("cir.yield", {branch_output}, {}, location(id));
    }
    output = branch.result(0);
    return true;
  }

  bool lower_statements(NodeId body, const std::string &output_name,
                        ExpressionState &state, ir::Value &output) const {
    for (NodeId statement : node(body).children) {
      if (!lower_statement(statement, output_name, state, output))
        return false;
    }
    return true;
  }

  std::string returned_name(NodeId id) const {
    const Node &value = node(id);
    if (value.tag == Tag::SReturn && !value.children.empty()) {
      const Node &returned = node(value.children[0]);
      if (returned.tag == Tag::EVar)
        return returned.text;
    }
    for (NodeId child : value.children) {
      const std::string name = returned_name(child);
      if (!name.empty())
        return name;
    }
    return {};
  }

  std::string expression_text(NodeId id) const {
    const Node &value = node(id);
    if (value.tag == Tag::EVar || value.tag == Tag::EInt ||
        value.tag == Tag::EFloat || value.tag == Tag::EDouble)
      return value.text;
    if (value.tag == Tag::ECall && value.children.size() == 2) {
      const Node &callee = node(value.children[0]);
      const Node &arguments = node(value.children[1]);
      if (callee.tag == Tag::EFieldAccess && callee.text == "ceildiv" &&
          arguments.tag == Tag::List && arguments.children.size() == 2) {
        return "ceildiv_n_T";
      }
    }
    return {};
  }

  bool launch_config(NodeId id, std::string &grid, std::string &block) const {
    const Node &statement = node(id);
    if (statement.tag != Tag::SExpr || statement.children.size() != 1 ||
        !is_builtin_call(statement.children[0], "launch_config"))
      return false;
    const Node &call = node(statement.children[0]);
    const Node &arguments = node(call.children[1]);
    if (arguments.tag != Tag::List)
      return false;
    for (NodeId argument_id : arguments.children) {
      const Node &argument = node(argument_id);
      if (argument.tag != Tag::NamedArg || argument.children.size() != 1)
        continue;
      const std::string value = expression_text(argument.children[0]);
      if (argument.text == "grid")
        grid = value;
      else if (argument.text == "block")
        block = value;
    }
    return !grid.empty() && !block.empty();
  }

  bool is_launch_config_statement(NodeId id) const {
    std::string grid;
    std::string block;
    return launch_config(id, grid, block);
  }

  void add_schedule(const Node &device, NodeId body,
                    const std::map<std::string, ir::Value> &inputs,
                    ir::Value cir_output, int tile_size, ir::Module &module,
                    ASTBuildResult &result,
                    std::string schedule_name = {},
                    std::string runtime_tile = {},
                    std::string for_graph = {}) const {
    if (schedule_name.empty())
      schedule_name = device.text + "_musa";
    if (for_graph.empty())
      for_graph = device.text;
    ir::Operation &schedule = module.entry_block().create_operation(
        "sir.schedule", {}, {}, location(body), schedule_name);
    schedule.add_generic_argument("for");
    schedule.add_generic_argument("@" + for_graph);
    if (!module.register_symbol(schedule)) {
      error(result, body, "duplicate SIR schedule symbol: " + schedule_name);
      return;
    }

    const std::string cir_output_name =
        cir_output.valid() && !cir_output.name().empty() ? cir_output.name() : "out";

    std::string requested_grid;
    std::string requested_block;
    bool has_launch_config = false;
    for (NodeId statement_id : node(body).children) {
      std::string grid;
      std::string block_size;
      if (launch_config(statement_id, grid, block_size)) {
        requested_grid = std::move(grid);
        requested_block = std::move(block_size);
        has_launch_config = true;
        break;
      }
    }

    ir::Block &block = schedule.add_region().add_block();
    ir::Operation &target = block.create_operation("sir.target");
    target.add_generic_argument("musa");
    ir::Operation &execution = block.create_operation("sir.exec");
    execution.add_generic_argument("elementwise");

    ir::Operation &axis_op = block.create_operation("sir.axis");
    axis_op.add_generic_argument("cir(%" + cir_output_name + ")");
    axis_op.add_attribute("dim", "0");
    axis_op.add_result(ir::Type::custom("!sir.axis"), "i");
    const ir::Value axis = axis_op.result(0);

    ir::Operation &split = block.create_operation(
        "sir.split", {axis}, {ir::Type::custom("!sir.axis"),
                                ir::Type::custom("!sir.axis")});
    split.result(0).set_name("inner");
    split.result(1).set_name("tile");
    split.add_attribute("size", std::to_string(tile_size));
    if (!runtime_tile.empty())
      split.add_attribute("runtime", runtime_tile);

    ir::Operation &extent_op = block.create_operation(
        "sir.extent", {axis}, {ir::Type::index()});
    extent_op.result(0).set_name("n");
    const ir::Value extent = extent_op.result(0);
    ir::Operation &tile_extent_op = block.create_operation(
        "sir.extent", {split.result(1)}, {ir::Type::index()});
    tile_extent_op.result(0).set_name("requested_grid");
    const ir::Value tile_extent = tile_extent_op.result(0);

    if (has_launch_config) {
      ir::Operation &launch = block.create_operation(
          "sir.launch_config", {tile_extent}, {}, location(body));
      launch.add_attribute("block_x", requested_block);
      launch.add_attribute("grid", requested_grid);
    }

    ir::Operation &base_op = block.create_operation(
        "sir.layout", {extent}, {ir::Type::custom("!sir.layout")}, location(body));
    base_op.result(0).set_name("base");
    base_op.add_attribute("strides", "[1]");
    const ir::Value base = base_op.result(0);
    ir::Operation &tiled_op = block.create_operation(
        "sir.tile_layout", {base, split.result(0), split.result(1)},
        {ir::Type::custom("!sir.layout")}, location(body));
    tiled_op.result(0).set_name("tiled");
    const ir::Value tiled = tiled_op.result(0);

    for (const auto &entry : inputs) {
      const std::string &parameter = entry.first;
      ir::Operation &input = block.create_operation(
          "sir.input", {base}, {ir::Type::custom("!sir.buffer")}, location(body));
      input.add_generic_argument("cir(%" + parameter + ")");
      input.add_attribute("space", "global");
      input.result(0).set_name(parameter + "_buf");
      ir::Operation &view = block.create_operation(
          "sir.view", {input.result(0), tiled},
          {ir::Type::custom("!sir.view")}, location(body));
      view.result(0).set_name(parameter + "t");
      ir::Operation &read = block.create_operation(
          "sir.cache_read", {view.result(0)}, {}, location(body));
      read.add_attribute("space", "register");
    }

    ir::Operation &output = block.create_operation(
        "sir.output", {base}, {ir::Type::custom("!sir.buffer")}, location(body));
    output.add_attribute("space", "global");
    output.result(0).set_name(cir_output_name + "_buf");
    ir::Operation &out_view = block.create_operation(
        "sir.view", {output.result(0), tiled},
        {ir::Type::custom("!sir.view")}, location(body));
    out_view.result(0).set_name(cir_output_name + "_view");
    ir::Operation &writeback = block.create_operation(
        "sir.writeback", {out_view.result(0)}, {}, location(body));
    writeback.add_generic_argument("cir(%" + cir_output_name + ")");
  }

  NodeId returned_expression(NodeId id) const {
    const Node &value = node(id);
    if (value.tag == Tag::SReturn && value.children.size() == 1)
      return value.children[0];
    for (NodeId child : value.children) {
      const NodeId found = returned_expression(child);
      if (found >= 0)
        return found;
    }
    return -1;
  }

  void lower_specialized_call(NodeId call_id, const Node &device,
                              ir::Module &module,
                              ASTBuildResult &result) const {
    const Node &call = node(call_id);
    const Node &arguments = node(call.children[1]);
    const Node &parameters = node(device.children[1]);
    const Node &body = node(device.children[3]);
    std::string kernel;
    if (!specialized_call(call_id, [&] {
          std::set<std::string> devices;
          collect_device_names(tree_.root, devices);
          return devices;
        }(), kernel))
      return;

    std::vector<std::string> input_names;
    for (NodeId argument : arguments.children) {
      const Node &item = node(argument);
      if (item.tag == Tag::PositionalArg && item.children.size() == 1)
        collect_argument_names(item.children[0], input_names);
    }

    const std::string graph_name =
        kernel + "__dsae_" + std::to_string(call.span.line) + "_" +
        std::to_string(call.span.column);
    ir::Operation &graph = module.entry_block().create_operation(
        "cir.graph", {}, {}, location(call_id), graph_name);
    if (!module.register_symbol(graph)) {
      error(result, call_id, "duplicate DSAE CIR graph symbol: " + graph_name);
      return;
    }
    ir::Block &block = graph.add_region().add_block();
    std::map<std::string, ir::Value> inputs;
    std::string input_type;
    for (NodeId parameter : parameters.children) {
      const Node &formal = node(parameter);
      if (formal.tag == Tag::Param && formal.children.size() >= 2) {
        input_type = cir_type(formal.children[1]);
        if (!input_type.empty())
          break;
      }
    }
    if (input_type.empty())
      input_type = "tensor<?xf32>";
    for (const std::string &name : input_names) {
      ir::Operation &input = block.create_operation(
          "cir.input", {}, {ir::Type::custom(input_type)}, location(call_id));
      ir::Value value = input.result(0);
      value.set_name(name);
      inputs.emplace(name, value);
    }

    Tiling tiling;
    for (NodeId argument : arguments.children) {
      const Node &item = node(argument);
      if (item.tag == Tag::PositionalArg && item.children.size() == 1)
        analyze_call_tiling(item.children[0], tiling);
    }
    const std::string result_type = cir_type(device.children[2]);
    if (result_type.empty()) {
      error(result, call_id, "DSAE kernel has an unsupported tensor result type");
      return;
    }
    std::map<std::string, NodeId> bindings;
    ExpressionState state{
        inputs, bindings, block, ir::Type::custom(result_type), result, -1,
        tiling, {}, {}, false};

    if (arguments.children.size() != parameters.children.size()) {
      error(result, call_id, "DSAE kernel argument count does not match declaration");
      return;
    }
    for (std::size_t i = 0; i < parameters.children.size(); ++i) {
      const Node &formal = node(parameters.children[i]);
      const Node &actual = node(arguments.children[i]);
      if (formal.tag != Tag::Param || actual.tag != Tag::PositionalArg ||
          actual.children.size() != 1)
        continue;
      ir::Value value = lower_expression(actual.children[0], state);
      if (!value.valid())
        return;
      state.locals[formal.text] = value;
    }

    const std::string returned = returned_name(device.children[3]);
    AssignmentMatch match;
    find_assignment(device.children[3], match);
    if (!match.found && returned.empty()) {
      error(result, call_id, "DSAE kernel has no tensor result");
      return;
    }
    if (!match.found) {
      match.output = returned;
      match.source = device.children[3];
      match.index = -1;
    }
    ir::Value output;
    bool in_computation = false;
    for (NodeId statement_id : body.children) {
      const Node &statement = node(statement_id);
      if (statement.tag == Tag::SReturn) {
        break;
      }
      if (!in_computation && statement.tag == Tag::SVar &&
          statement.children.size() >= 3) {
        const Node &initializer = node(statement.children[2]);
        if (initializer.tag == Tag::Some && initializer.children.size() == 1) {
          bindings.insert_or_assign(statement.text, initializer.children[0]);
          if (statement.text == match.output)
            state.zero_initialized =
                is_builtin_call(initializer.children[0], "zeros_like");
          continue;
        }
      }
      if (is_launch_config_statement(statement_id))
        continue;
      in_computation = true;
      if (!lower_statement(statement_id, match.output, state, output))
        return;
    }
    if (!output.valid()) {
      if (!returned.empty()) {
        const auto local = state.locals.find(returned);
        if (local != state.locals.end())
          output = local->second;
        else {
          const auto input = inputs.find(returned);
          if (input != inputs.end())
            output = input->second;
        }
      }
    }
    if (!output.valid()) {
      error(result, call_id, "DSAE kernel does not compute a tensor output");
      return;
    }
    output.set_name("out");
    block.create_operation("cir.output", {output}, {}, location(call_id));
    add_schedule(device, device.children[3], inputs, output,
                 tiling.width.value_or(128), module, result, graph_name + "_musa",
                 tiling.runtime_width, graph_name);
  }

  void lower_device(NodeId id, ir::Module &module,
                    ASTBuildResult &result) const {
    const Node &device = node(id);
    if (device.children.size() < 4) {
      error(result, id, "malformed device kernel AST");
      return;
    }
    const Node &target = node(device.children[0]);
    if (target.text != "musa") {
      error(result, id, "CSIR builder currently supports target musa only");
      return;
    }

    const Node &parameters = node(device.children[1]);
    const Node &body = node(device.children[3]);
    if (parameters.tag != Tag::List || body.tag != Tag::List) {
      error(result, id, "malformed device kernel parameters or body");
      return;
    }

    const std::string result_type = cir_type(device.children[2]);
    if (result_type.empty()) {
      error(result, device.children[2],
            "device kernel return type is not a supported tensor type");
      return;
    }

    ir::Operation &graph = module.entry_block().create_operation(
        "cir.graph", {}, {}, location(id), device.text);
    if (!module.register_symbol(graph)) {
      error(result, id, "duplicate CIR graph symbol: " + device.text);
      return;
    }
    ir::Block &block = graph.add_region().add_block();

    std::map<std::string, ir::Value> inputs;
    for (NodeId parameter_id : parameters.children) {
      const Node &parameter = node(parameter_id);
      if (parameter.tag != Tag::Param || parameter.children.size() < 2)
        continue;
      const std::string type = cir_type(parameter.children[1]);
      if (type.empty()) {
        error(result, parameter_id,
              "device kernel parameter is not a supported tensor type");
        continue;
      }
      ir::Operation &input = block.create_operation(
          "cir.input", {}, {ir::Type::custom(type)}, location(parameter_id));
      ir::Value value = input.result(0);
      value.set_name(parameter.text);
      inputs.emplace(parameter.text, value);
    }

    const std::string returned = returned_name(device.children[3]);
    AssignmentMatch match;
    find_assignment(device.children[3], match);
    if (!match.found && returned.empty()) {
      error(result, device.children[3],
            "CSIR builder requires an elementwise tensor assignment");
      return;
    }
    if (!match.found) {
      match.output = returned;
      match.source = device.children[3];
      match.index = -1;
    }
    DeviceScope scope;
    for (const auto &input : inputs)
      scope[input.first] = {DeviceValue::Tensor, {}, input.first};
    Tiling tiling;
    const auto errors_before = result.errors.size();
    analyze_tiles(device.children[3], std::move(scope), match, tiling, result);
    if (result.errors.size() != errors_before)
      return;
    const auto &expected_return =
        tiling.output_buffer.empty() ? match.output : tiling.output_buffer;
    if (!returned.empty() && returned != expected_return) {
      error(result, match.source,
            "elementwise output does not match the returned value");
      return;
    }

    std::map<std::string, NodeId> bindings;
    ExpressionState state{
        inputs, bindings,    block,  ir::Type::custom(result_type),
        result, match.index, tiling, {},
        {},     false};
    ir::Value output;
    bool in_computation = false;
    for (NodeId statement_id : body.children) {
      const Node &statement = node(statement_id);
      if (statement.tag == Tag::SReturn && statement.children.size() == 1) {
        if (!output.valid())
          output = lower_expression(statement.children[0], state);
        break;
      }
      if (!in_computation && statement.tag == Tag::SVar &&
          statement.children.size() >= 3) {
        const Node &initializer = node(statement.children[2]);
        if (initializer.tag == Tag::Some && initializer.children.size() == 1) {
          const NodeId initial = initializer.children[0];
          bindings.insert_or_assign(statement.text, initial);
          if (statement.text == expected_return)
            state.zero_initialized = is_builtin_call(initial, "zeros_like");
          continue;
        }
      }
      if (is_launch_config_statement(statement_id))
        continue;
      in_computation = true;
      if (!lower_statement(statement_id, match.output, state, output))
        return;
    }

    if (!output.valid()) {
      error(result, match.source, "device kernel does not compute a tensor output");
      return;
    }
    if (output.defining_operation()->name() != "cir.input")
      output.set_name(match.output);
    block.create_operation("cir.output", {output}, {}, location(match.source));
    add_schedule(device, device.children[3], inputs, output,
                 tiling.width.value_or(128), module, result);
  }

  ir::Location location(NodeId id) const {
    const auto &span = node(id).span;
    return {file_, static_cast<std::size_t>(span.line),
            static_cast<std::size_t>(span.column)};
  }

  const frontend::ParseResult &tree_;
  const frontend::TypeArena &types_;
  ir::IRContext &context_;
  std::string file_;
};

} // namespace

ASTBuildResult build_csir_from_checked_ast(const frontend::CheckResult &checked,
                                           ir::IRContext &context,
                                           std::string file) {
  if (!checked.ok()) {
    ASTBuildResult result;
    result.errors.push_back(
        {"cannot lower a failed frontend check result", {}});
    return result;
  }
  return Builder(checked.tree, checked.types, context, std::move(file)).run();
}

ASTBuildResult
build_csir_from_checked_ast(const frontend::CheckedDeviceAST &checked,
                            ir::IRContext &context, std::string file) {
  return Builder(checked.tree, checked.types, context, std::move(file)).run();
}

} // namespace mulang::accel::csir
