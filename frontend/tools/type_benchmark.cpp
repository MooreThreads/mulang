// Reproducible micro-benchmarks for type-system hot paths. This is a tool,
// not a CTest: numbers are machine-specific and should be recorded with the
// same build flags when comparing changes.
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "mulang_frontend/checker.hpp"
#include "mulang_frontend/parser.hpp"
#include "mulang_frontend/types.hpp"

namespace {

using namespace mulang_frontend;

using Clock = std::chrono::steady_clock;

// Canonical primitive IDs are part of the public type graph contract.
constexpr TypeId kInt = 1;
constexpr TypeId kFloat = 2;
constexpr TypeId kDouble = 3;
constexpr TypeId kBool = 4;
constexpr TypeId kString = 5;
constexpr TypeId kUnit = 6;

void report(const std::string& name, std::size_t operations,
            Clock::duration elapsed) {
  const auto nanoseconds =
      std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
  const double total_ms =
      static_cast<double>(nanoseconds) / 1000000.0;
  const double per_op =
      operations == 0 ? 0.0 : static_cast<double>(nanoseconds) / operations;
  std::cout << name << ": operations=" << operations
            << " total_ms=" << total_ms << " ns_per_op=" << per_op << "\n";
}

void intern_benchmark() {
  constexpr std::size_t kDepth = 4000;
  TypeArena arena;
  const auto start = Clock::now();
  TypeId current = kInt;
  for (std::size_t i = 0; i < kDepth; ++i) {
    current = arena.intern(TypeTag::Array, {current});
  }
  report("type_intern_nested_array", kDepth, Clock::now() - start);
  std::cout << "  arena_size=" << arena.size() << "\n";

  const std::vector<TypeId> members = {kInt, kFloat, kDouble, kBool,
                                       kString, kUnit};
  const auto union_start = Clock::now();
  for (std::size_t i = 0; i < 2000; ++i) {
    std::vector<TypeId> rotated;
    for (std::size_t j = 0; j < members.size(); ++j) {
      rotated.push_back(members[(j + i) % members.size()]);
    }
    (void)arena.intern(TypeTag::Union, std::move(rotated));
  }
  report("type_intern_union_rotation", 2000, Clock::now() - union_start);
}

std::string generated_program(std::size_t declarations) {
  std::string source;
  for (std::size_t i = 0; i < declarations; ++i) {
    source += "record R" + std::to_string(i) + " { x : Int, y : Int }\n";
  }
  for (std::size_t i = 0; i < declarations; ++i) {
    source += "def f" + std::to_string(i) + "(x : Int) : Int { return x + " +
              std::to_string(i) + "; }\n";
  }
  source += "val result : Int = f0(1);\n";
  return source;
}

void checker_benchmark() {
  constexpr std::size_t kDeclarations = 250;
  const std::string source = generated_program(kDeclarations);
  const auto start = Clock::now();
  const CheckResult checked = check(parse(source));
  report("checker_generated_declarations", kDeclarations,
         Clock::now() - start);
  std::cout << "  ok=" << (checked.ok() ? 1 : 0)
            << " globals=" << checked.globals.count()
            << " types=" << checked.types.size()
            << " diagnostics=" << checked.diagnostics.size() << "\n";
}

}  // namespace

int main() {
  intern_benchmark();
  checker_benchmark();
  return 0;
}
