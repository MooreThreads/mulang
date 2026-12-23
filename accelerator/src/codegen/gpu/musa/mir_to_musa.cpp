#include "codegen/gpu/musa/mir_to_musa.hpp"

#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <utility>

#include "gpu/target/musa/mir/mir.hpp"
#include "gpu/target/musa/mir/ops.hpp"

namespace mulang::accel::codegen::gpu::musa {
namespace {

namespace mir = ::mulang::accel::gpu::target::musa::mir;

class KernelBuilder {
public:
  KernelBuilder(const ir::Operation &kernel, CodegenResult &result,
                Kernel &output, LaunchInfo &launch)
      : kernel_(kernel), result_(result), output_(output), launch_(launch) {
    register_emitters();
  }

  bool run() {
    if (kernel_.region_count() != 1 || kernel_.region(0).block_count() != 1) {
      error("mir.kernel must contain one body block");
      return false;
    }
    collect_signature();
    if (!result_.ok())
      return false;
    emit_body(kernel_.region(0).block(0), output_.body);
    return result_.ok();
  }

private:
  using Handler = bool (KernelBuilder::*)(const ir::Operation &,
                                          std::vector<Operation> &);

  void register_emitters() {
    emitters_[mir::OpKind::Input] = &KernelBuilder::emit_input;
    emitters_[mir::OpKind::Output] = &KernelBuilder::emit_output;
    emitters_[mir::OpKind::Return] = &KernelBuilder::emit_return;
    emitters_[mir::OpKind::BlockIndex] = &KernelBuilder::emit_index_builtin;
    emitters_[mir::OpKind::ThreadIndex] = &KernelBuilder::emit_index_builtin;
    emitters_[mir::OpKind::Constant] = &KernelBuilder::emit_constant;
    emitters_[mir::OpKind::FloatConstantF32] = &KernelBuilder::emit_constant;
    emitters_[mir::OpKind::IndexMulAdd] = &KernelBuilder::emit_mul_add;
    emitters_[mir::OpKind::IndexLessThan] = &KernelBuilder::emit_less_than;
    emitters_[mir::OpKind::GlobalLoadF32] = &KernelBuilder::emit_load;
    emitters_[mir::OpKind::GlobalStoreF32] = &KernelBuilder::emit_store;
    emitters_[mir::OpKind::FloatAddF32] = &KernelBuilder::emit_float_binary;
    emitters_[mir::OpKind::FloatSubF32] = &KernelBuilder::emit_float_binary;
    emitters_[mir::OpKind::FloatMulF32] = &KernelBuilder::emit_float_binary;
    emitters_[mir::OpKind::FloatDivF32] = &KernelBuilder::emit_float_binary;
    emitters_[mir::OpKind::FloatReluF32] = &KernelBuilder::emit_float_unary;
    emitters_[mir::OpKind::FloatNegF32] = &KernelBuilder::emit_float_unary;
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  emitters_[mir::OpKind::MIR] = &KernelBuilder::emit_math_call;
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
    emitters_[mir::OpKind::FloatCompare] = &KernelBuilder::emit_compare;
    emitters_[mir::OpKind::If] = &KernelBuilder::emit_if;
  }

  void error(std::string message) {
    result_.errors.push_back(std::move(message));
  }

  std::string value_name(const ir::Value &value) const {
    if (!value.name().empty())
      return value.name();
    return "v" + std::to_string(value.id());
  }

  std::string operand(const ir::Operation &operation, std::size_t index) const {
    return index < operation.operand_count()
               ? value_name(operation.operand(index))
               : std::string{};
  }

  std::string buffer_operand(const ir::Operation &operation,
                             std::size_t index) const {
    const std::string name = operand(operation, index);
    if (mir::kind(operation) == mir::OpKind::GlobalStoreF32 && index == 1 &&
        !output_source_name_.empty() && name == output_source_name_)
      return output_buffer_name_;
    return name;
  }

  void collect_signature() {
    const auto &attributes = kernel_.generic_arguments();
    if (!attributes.empty()) {
      if (attributes.size() != 2 || attributes[0] != "source" ||
          attributes[1].size() < 2 || attributes[1][0] != '@') {
        error("mir.kernel expects optional source @function metadata");
        return;
      }
      launch_.source_name = attributes[1].substr(1);
    }
    for (const auto &operation : kernel_.region(0).block(0).operations()) {
      if (operation == nullptr || mir::kind(*operation) != mir::OpKind::Input ||
          operation->result_count() != 1)
        continue;
      const ir::Value value = operation->result(0);
      const std::string spelling = value.type().spelling();
      if (spelling.find("buffer<") == 0) {
        launch_.buffers.push_back({value_name(value), false});
      } else if (spelling == "index") {
        launch_.size_name = value_name(value);
      }
    }

    launch_.kernel_name = kernel_.symbol_name();
    for (const auto &operation : kernel_.region(0).block(0).operations()) {
      if (operation != nullptr &&
          mir::kind(*operation) == mir::OpKind::Constant &&
          operation->generic_arguments().size() == 1) {
        launch_.block_size = operation->generic_arguments()[0];
      }
    }

    if (launch_.kernel_name.empty())
      error("mir.kernel must have a symbol");
    if (launch_.buffers.size() < 2)
      error("MUSA codegen requires at least one input and one output buffer");
    if (launch_.size_name.empty())
      error("MUSA codegen requires an index size argument");
    if (launch_.block_size.empty())
      error("MUSA codegen requires a block-size constant");

    std::size_t output_count = 0;
    std::string output_source_name;
    for (const auto &operation : kernel_.region(0).block(0).operations()) {
      if (operation != nullptr &&
          mir::kind(*operation) == mir::OpKind::Output &&
          operation->operand_count() == 1) {
        ++output_count;
        output_source_name = value_name(operation->operand(0));
      }
    }
    if (output_count != 1)
      error("MUSA codegen requires exactly one output buffer");
    if (output_count == 1) {
      std::size_t output_index = launch_.buffers.size();
      for (std::size_t i = 0; i < launch_.buffers.size(); ++i)
        if (launch_.buffers[i].name == output_source_name)
          output_index = i;
      if (output_index == launch_.buffers.size()) {
        error("MUSA output does not refer to a buffer argument");
      } else {
        output_source_name_ = output_source_name;
        launch_.buffers[output_index].output = true;
        bool duplicate = false;
        for (std::size_t i = 0; i < launch_.buffers.size(); ++i)
          duplicate |= i != output_index &&
                       launch_.buffers[i].name == output_source_name;
        output_buffer_name_ = output_source_name;
        if (duplicate) {
          output_buffer_name_ += "_out";
          launch_.buffers[output_index].name = output_buffer_name_;
        }
      }
    }

    output_.name = launch_.kernel_name;
    output_.size_name = launch_.size_name;
    for (const auto &buffer : launch_.buffers)
      output_.arguments.push_back({buffer.name, "float", buffer.output});
  }

  void emit_body(const ir::Block &block, std::vector<Operation> &output,
                 const std::string &yield_target = {}) {
    for (const auto &operation : block.operations()) {
      if (operation == nullptr)
        continue;
      const auto kind = mir::kind(*operation);
      if (kind == mir::OpKind::Yield && !yield_target.empty()) {
        output.push_back(
            {OpKind::Assign, yield_target, {operand(*operation, 0)}, {}, {}});
        continue;
      }
      const auto it = emitters_.find(kind);
      if (it == emitters_.end()) {
        error("no MUSA emitter registered for " + operation->name());
        continue;
      }
      (this->*(it->second))(*operation, output);
    }
  }

  bool emit_input(const ir::Operation &, std::vector<Operation> &) {
    return true;
  }

  bool emit_output(const ir::Operation &, std::vector<Operation> &) {
    return true;
  }

  bool emit_return(const ir::Operation &, std::vector<Operation> &output) {
    output.push_back({OpKind::Return, {}, {}, {}, {}});
    return true;
  }

  bool emit_index_builtin(const ir::Operation &operation,
                          std::vector<Operation> &output) {
    if (operation.result_count() != 1 ||
        operation.generic_arguments().size() != 1 ||
        operation.generic_arguments()[0] != "x") {
      error("MIR index builtin requires axis x and one result");
      return false;
    }
    output.push_back({mir::kind(operation) == mir::OpKind::BlockIndex
                          ? OpKind::BlockIndex
                          : OpKind::ThreadIndex,
                      value_name(operation.result(0)),
                      {},
                      {},
                      {}});
    return true;
  }

  bool emit_constant(const ir::Operation &operation,
                     std::vector<Operation> &output) {
    if (operation.result_count() != 1 ||
        operation.generic_arguments().size() != 1) {
      error("mir.constant requires one result and one literal");
      return false;
    }
    output.push_back({mir::kind(operation) == mir::OpKind::FloatConstantF32
                          ? OpKind::ConstantF32
                          : OpKind::Constant,
                      value_name(operation.result(0)),
                      {},
                      operation.generic_arguments()[0],
                      {}});
    return true;
  }

  bool emit_mul_add(const ir::Operation &operation,
                    std::vector<Operation> &output) {
    if (operation.operand_count() != 3 || operation.result_count() != 1) {
      error("mir.index.mul_add requires three operands and one result");
      return false;
    }
    output.push_back(
        {OpKind::IndexMulAdd,
         value_name(operation.result(0)),
         {operand(operation, 0), operand(operation, 1), operand(operation, 2)},
         {},
         {}});
    return true;
  }

  bool emit_less_than(const ir::Operation &operation,
                      std::vector<Operation> &output) {
    if (operation.operand_count() != 2 || operation.result_count() != 1) {
      error("mir.index.less_than requires two operands and one result");
      return false;
    }
    output.push_back({OpKind::LessThan,
                      value_name(operation.result(0)),
                      {operand(operation, 0), operand(operation, 1)},
                      {},
                      {}});
    return true;
  }

  bool emit_load(const ir::Operation &operation,
                 std::vector<Operation> &output) {
    if (operation.operand_count() != 2 || operation.result_count() != 1) {
      error("mir.global_load_f32 requires buffer, index and result");
      return false;
    }
    output.push_back({OpKind::LoadF32,
                      value_name(operation.result(0)),
                      {buffer_operand(operation, 0), operand(operation, 1)},
                      {},
                      {}});
    return true;
  }

  bool emit_store(const ir::Operation &operation,
                  std::vector<Operation> &output) {
    if (operation.operand_count() != 3) {
      error("mir.global_store_f32 requires value, buffer and index");
      return false;
    }
    output.push_back(
        {OpKind::StoreF32,
         {},
         {operand(operation, 0), buffer_operand(operation, 1),
          operand(operation, 2)},
         {},
         {}});
    return true;
  }

  bool emit_float_binary(const ir::Operation &operation,
                         std::vector<Operation> &output) {
    if (operation.operand_count() != 2 || operation.result_count() != 1) {
      error(operation.name() + " requires two operands and one result");
      return false;
    }
    OpKind kind = OpKind::AddF32;
    switch (mir::kind(operation)) {
    case mir::OpKind::FloatSubF32:
      kind = OpKind::SubF32;
      break;
    case mir::OpKind::FloatMulF32:
      kind = OpKind::MulF32;
      break;
    case mir::OpKind::FloatDivF32:
      kind = OpKind::DivF32;
      break;
    default:
      break;
    }
    output.push_back({kind,
                      value_name(operation.result(0)),
                      {operand(operation, 0), operand(operation, 1)},
                      {},
                      {}});
    return true;
  }

  bool emit_float_unary(const ir::Operation &operation,
                        std::vector<Operation> &output) {
    if (operation.operand_count() != 1 || operation.result_count() != 1) {
      error("MIR floating unary operation requires one operand and one result");
      return false;
    }
    output.push_back({mir::kind(operation) == mir::OpKind::FloatNegF32
                          ? OpKind::NegF32
                          : OpKind::ReluF32,
                      value_name(operation.result(0)),
                      {operand(operation, 0)},
                      {},
                      {}});
    return true;
  }

  bool emit_math_call(const ir::Operation &operation,
                      std::vector<Operation> &output) {
    OpKind kind;
    switch (mir::kind(operation)) {
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  case mir::OpKind::MIR:                                                       \
    kind = OpKind::MIR;                                                        \
    break;
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
    default:
      error("unsupported MIR math intrinsic: " + operation.name());
      return false;
    }
    std::vector<std::string> operands;
    for (std::size_t i = 0; i < operation.operand_count(); ++i)
      operands.push_back(operand(operation, i));
    output.push_back(
        {kind, value_name(operation.result(0)), std::move(operands), {}, {}});
    return true;
  }

  bool emit_compare(const ir::Operation &operation,
                    std::vector<Operation> &output) {
    const std::string symbol(
        ir::comparison_symbol(operation.generic_arguments()[0]));
    output.push_back({OpKind::FloatCompare,
                      value_name(operation.result(0)),
                      {operand(operation, 0), operand(operation, 1)},
                      symbol,
                      {}});
    return true;
  }

  bool emit_if(const ir::Operation &operation, std::vector<Operation> &output) {
    Operation converted{OpKind::If, {}, {operand(operation, 0)}, {}, {}};
    if (operation.result_count() == 1)
      converted.result = value_name(operation.result(0));
    emit_body(operation.region(0).block(0), converted.body, converted.result);
    if (operation.region_count() == 2)
      emit_body(operation.region(1).block(0), converted.else_body,
                converted.result);
    output.push_back(std::move(converted));
    return true;
  }

  const ir::Operation &kernel_;
  CodegenResult &result_;
  Kernel &output_;
  LaunchInfo &launch_;
  std::map<mir::OpKind, Handler> emitters_;
  std::string output_source_name_;
  std::string output_buffer_name_;
};

} // namespace

std::string CodegenResult::summary() const {
  std::ostringstream output;
  for (std::size_t i = 0; i < errors.size(); ++i) {
    if (i != 0)
      output << '\n';
    output << errors[i];
  }
  return output.str();
}

CodegenResult emit_musa_module(const ir::Module &module) {
  CodegenResult result;
  const auto verified =
      ::mulang::accel::gpu::target::musa::mir::verify_mir(module);
  if (!verified.ok()) {
    result.errors.push_back(verified.summary());
    return result;
  }

  result.module = std::make_unique<Module>();
  for (const auto &operation : module.entry_block().operations()) {
    Kernel &output = result.module->kernels.emplace_back();
    LaunchInfo &launch = result.launches.emplace_back();
    KernelBuilder builder(*operation, result, output, launch);
    if (!builder.run()) {
      result.module.reset();
      result.launches.clear();
      break;
    }
  }
  return result;
}

bool write_launch_metadata(const LaunchInfo &launch, const std::string &path,
                           std::string &error) {
  std::ofstream output(path);
  if (!output) {
    error = "cannot write launch metadata: " + path;
    return false;
  }
  output << "mulang-device-launch-v1\n"
         << "source_name " << std::quoted(launch.source_name) << '\n'
         << "kernel_name " << std::quoted(launch.kernel_name) << '\n'
         << "size_name " << std::quoted(launch.size_name) << '\n'
         << "block_size " << launch.block_size << '\n';
  for (const auto &buffer : launch.buffers)
    output << "buffer " << std::quoted(buffer.name) << ' '
           << (buffer.output ? "output" : "input") << '\n';
  output.close();
  if (!output) {
    error = "cannot write launch metadata: " + path;
    return false;
  }
  return true;
}

} // namespace mulang::accel::codegen::gpu::musa
