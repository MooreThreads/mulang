add_library(mulang_aot STATIC
  src/aot.cpp
)
target_link_libraries(mulang_aot PUBLIC mulang_bytecode)
target_include_directories(mulang_aot
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_features(mulang_aot PUBLIC cxx_std_17)
target_compile_options(mulang_aot PRIVATE -Wall -Wextra -Wpedantic)

# Small C++ launcher and print helpers for the first AOT slice.  It is
# intentionally separate from the VM runtime: the generated program only
# needs main() and the scalar print helpers for now.
add_library(mulang_aot_start STATIC
  runtime/aot_main.cpp
)
target_compile_features(mulang_aot_start PUBLIC cxx_std_17)
set_target_properties(mulang_aot_start PROPERTIES POSITION_INDEPENDENT_CODE ON)
