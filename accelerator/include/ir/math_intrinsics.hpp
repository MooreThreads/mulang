#pragma once

#include <cstddef>
#include <string_view>

namespace mulang::accel::ir {

struct MathIntrinsic {
  std::string_view builtin;
  std::string_view cir;
  std::string_view gir;
  std::string_view mir;
  std::size_t arity;
};

inline constexpr MathIntrinsic math_intrinsics[] = {
#define MULANG_MATH_INTRINSIC(GIR, MIR, FUNCTION, MIR_NAME, ARITY)             \
  {#FUNCTION, "cir." #FUNCTION, "gir." #FUNCTION, "mir." #MIR_NAME, ARITY},
#include "ir/math_intrinsics.def"
#undef MULANG_MATH_INTRINSIC
};

inline const MathIntrinsic *
find_math_intrinsic(std::string_view name,
                    std::string_view MathIntrinsic::*field) {
  for (const auto &intrinsic : math_intrinsics) {
    if (intrinsic.*field == name)
      return &intrinsic;
  }
  return nullptr;
}

} // namespace mulang::accel::ir
