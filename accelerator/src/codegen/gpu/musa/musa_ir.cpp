#include "codegen/gpu/musa/musa_ir.hpp"

namespace mulang::accel::codegen::gpu::musa {

const char *op_name(OpKind kind) {
  switch (kind) {
  case OpKind::BlockIndex:
    return "block_index";
  case OpKind::ThreadIndex:
    return "thread_index";
  case OpKind::Constant:
    return "constant";
  case OpKind::IndexMulAdd:
    return "index_mul_add";
  case OpKind::LessThan:
    return "less_than";
  case OpKind::LoadF32:
    return "load_f32";
  case OpKind::StoreF32:
    return "store_f32";
  case OpKind::AddF32:
    return "add_f32";
  case OpKind::SubF32:
    return "sub_f32";
  case OpKind::MulF32:
    return "mul_f32";
  case OpKind::DivF32:
    return "div_f32";
  case OpKind::ConstantF32:
    return "constant_f32";
  case OpKind::ReluF32:
    return "relu_f32";
  case OpKind::NegF32:
    return "neg_f32";
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  case OpKind::MIR:                                                            \
    return #MIR_NAME;
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
  case OpKind::FloatCompare:
    return "float_compare";
  case OpKind::If:
    return "if";
  case OpKind::Assign:
    return "assign";
  case OpKind::Return:
    return "return";
  }
  return "unknown";
}

} // namespace mulang::accel::codegen::gpu::musa
