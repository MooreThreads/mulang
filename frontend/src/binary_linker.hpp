#pragma once
#include "mulang_frontend/codegen.hpp"
namespace mulang_frontend {
CompiledLibrary
link_binary_libraries(const std::vector<CompiledLibrary> &libraries);
}
