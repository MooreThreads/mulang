#include "codegen/gpu/musa/musa_printer.hpp"

#include <ostream>
#include <sstream>
#include <string>

namespace mulang::accel::codegen::gpu::musa {
namespace {

std::string value_or_literal(const Operation &operation, std::size_t index) {
  return index < operation.operands.size() ? operation.operands[index] : "";
}

void print_math_call(const Operation &operation, const char *function,
                     std::ostream &output, const std::string &prefix) {
  output << prefix << "const float " << operation.result << " = " << function
         << '(';
  for (std::size_t i = 0; i < operation.operands.size(); ++i) {
    if (i != 0)
      output << ", ";
    output << operation.operands[i];
  }
  output << ");\n";
}

void print_operation(const Operation &operation, std::ostream &output,
                     std::size_t indent) {
  const std::string prefix(indent, ' ');
  switch (operation.kind) {
  case OpKind::BlockIndex:
    output << prefix << "const int " << operation.result
           << " = static_cast<int>(blockIdx.x);\n";
    break;
  case OpKind::ThreadIndex:
    output << prefix << "const int " << operation.result
           << " = static_cast<int>(threadIdx.x);\n";
    break;
  case OpKind::Constant:
    output << prefix << "const int " << operation.result << " = "
           << operation.literal << ";\n";
    break;
  case OpKind::ConstantF32:
    output << prefix << "const float " << operation.result
           << " = static_cast<float>(" << operation.literal << ");\n";
    break;
  case OpKind::ReluF32:
    output << prefix << "const float " << operation.result << " = ("
           << value_or_literal(operation, 0) << " > 0.0f ? "
           << value_or_literal(operation, 0) << " : 0.0f);\n";
    break;
  case OpKind::NegF32:
    output << prefix << "const float " << operation.result << " = -"
           << value_or_literal(operation, 0) << ";\n";
    break;
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  case OpKind::MIR:                                                            \
    print_math_call(operation, #FUNCTION, output, prefix);                     \
    break;
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  case OpKind::IndexMulAdd:
    output << prefix << "const int " << operation.result << " = "
           << value_or_literal(operation, 0) << " * "
           << value_or_literal(operation, 1) << " + "
           << value_or_literal(operation, 2) << ";\n";
    break;
  case OpKind::LessThan:
    output << prefix << "const bool " << operation.result << " = "
           << value_or_literal(operation, 0) << " < "
           << value_or_literal(operation, 1) << ";\n";
    break;
  case OpKind::LoadF32:
    output << prefix << "const float " << operation.result << " = "
           << value_or_literal(operation, 0) << "["
           << value_or_literal(operation, 1) << "];\n";
    break;
  case OpKind::StoreF32:
    output << prefix << value_or_literal(operation, 1) << "["
           << value_or_literal(operation, 2)
           << "] = " << value_or_literal(operation, 0) << ";\n";
    break;
  case OpKind::AddF32:
  case OpKind::SubF32:
  case OpKind::MulF32:
  case OpKind::DivF32: {
    const char symbol = operation.kind == OpKind::AddF32   ? '+'
                        : operation.kind == OpKind::SubF32 ? '-'
                        : operation.kind == OpKind::MulF32 ? '*'
                                                           : '/';
    output << prefix << "const float " << operation.result << " = "
           << value_or_literal(operation, 0) << " " << symbol << " "
           << value_or_literal(operation, 1) << ";\n";
    break;
  }
  case OpKind::FloatCompare:
    output << prefix << "const bool " << operation.result << " = "
           << value_or_literal(operation, 0) << " " << operation.literal
           << " " << value_or_literal(operation, 1) << ";\n";
    break;
  case OpKind::If:
    if (!operation.result.empty())
      output << prefix << "float " << operation.result << ";\n";
    output << prefix << "if (" << value_or_literal(operation, 0) << ") {\n";
    for (const auto &nested : operation.body)
      print_operation(nested, output, indent + 2);
    if (!operation.else_body.empty()) {
      output << prefix << "} else {\n";
      for (const auto &nested : operation.else_body)
        print_operation(nested, output, indent + 2);
    }
    output << prefix << "}\n";
    break;
  case OpKind::Assign:
    output << prefix << operation.result << " = "
           << value_or_literal(operation, 0) << ";\n";
    break;
  case OpKind::Return:
    output << prefix << "return;\n";
    break;
  }
}

void print_launch_bridge(const LaunchBridge &bridge, std::ostream &output) {
  output << "\nextern \"C\" int " << bridge.name
         << "(const void* const* host_buffers, int n) {\n"
         << "  if (!host_buffers || n < 0) return 1;\n"
         << "  if (n == 0) return 0;\n";
  for (std::size_t i = 0; i < bridge.arguments.size(); ++i) {
    const bool is_output = bridge.arguments[i].output;
    const std::string type = is_output ? "float*" : "const float*";
    output << "  " << type << " host_" << i << " = static_cast<" << type
           << ">(const_cast<void*>(host_buffers[" << i << "]));\n"
           << "  float* device_" << i << " = nullptr;\n";
  }
  output << "  auto cleanup = [&]() {\n";
  for (std::size_t i = 0; i < bridge.arguments.size(); ++i)
    output << "    if (device_" << i << ") musaFree(device_" << i << ");\n";
  output << "  };\n";
  for (std::size_t i = 0; i < bridge.arguments.size(); ++i) {
    output << "  if (musaMalloc(&device_" << i
           << ", static_cast<std::size_t>(n) * sizeof(float)) != musaSuccess) "
              "{ cleanup(); return 2; }\n";
  }
  for (std::size_t i = 0; i < bridge.arguments.size(); ++i) {
    if (bridge.arguments[i].output)
      continue;
    output << "  if (musaMemcpy(device_" << i << ", host_" << i
           << ", static_cast<std::size_t>(n) * sizeof(float), "
              "musaMemcpyHostToDevice) != musaSuccess) "
              "{ cleanup(); return 3; }\n";
  }
  // Avoid overflowing int when n is near its maximum value.
  output << "  " << bridge.kernel_name << "<<<1 + (n - 1) / "
         << bridge.block_size << ", " << bridge.block_size << ">>> (";
  for (std::size_t i = 0; i < bridge.arguments.size(); ++i) {
    if (i != 0)
      output << ", ";
    output << "device_" << i;
  }
  output << ", n);\n"
         << "  if (musaDeviceSynchronize() != musaSuccess) "
            "{ cleanup(); return 4; }\n";
  for (std::size_t i = 0; i < bridge.arguments.size(); ++i) {
    if (!bridge.arguments[i].output)
      continue;
    output << "  if (musaMemcpy(host_" << i << ", device_" << i
           << ", static_cast<std::size_t>(n) * sizeof(float), "
              "musaMemcpyDeviceToHost) != musaSuccess) "
              "{ cleanup(); return 5; }\n";
  }
  output << "  cleanup();\n  return 0;\n}\n";
}

} // namespace

void print_musa(const Module &module, std::ostream &output) {
  output << "#include <musa_runtime.h>\n#include <cmath>\n";
  if (!module.bridges.empty())
    output << "#include <cstddef>\n";
  output << '\n';
  for (const auto &kernel : module.kernels) {
    output << "extern \"C\" __global__ void " << kernel.name << "(\n";
    for (const auto &argument : kernel.arguments) {
      output << "    " << (argument.output ? "" : "const ") << argument.type
             << "* " << argument.name << ",\n";
    }
    if (!kernel.arguments.empty())
      output << "    int " << kernel.size_name << ") {\n";
    else
      output << ") {\n";
    for (const auto &operation : kernel.body)
      print_operation(operation, output, 2);
    output << "}\n";
  }
  for (const auto &bridge : module.bridges)
    print_launch_bridge(bridge, output);
}

std::string print_musa(const Module &module) {
  std::ostringstream output;
  print_musa(module, output);
  return output.str();
}

} // namespace mulang::accel::codegen::gpu::musa
