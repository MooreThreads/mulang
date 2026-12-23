find_package(Threads REQUIRED)

add_library(mulang_runtime SHARED
  src/aot_runtime.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../vm/src/object.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../vm/src/heap.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../vm/src/resource.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../vm/src/tensor.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../vm/src/autodiff.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../vm/src/external_module.cpp
)
target_include_directories(mulang_runtime
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../vm/include
          ${CMAKE_CURRENT_SOURCE_DIR}/../tensor/include
)
target_compile_features(mulang_runtime PUBLIC cxx_std_17)
target_compile_options(mulang_runtime PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(mulang_runtime
  PUBLIC mulang_gc mulang_tensor mulang_bytecode Threads::Threads
  PRIVATE ${CMAKE_DL_LIBS}
)
set_target_properties(mulang_runtime PROPERTIES
  BUILD_RPATH "$ORIGIN;$ORIGIN/gc;$ORIGIN/tensor"
  BUILD_RPATH_USE_ORIGIN TRUE INSTALL_RPATH "$ORIGIN")

if(BUILD_TESTING)
  add_executable(runtime-test tests/runtime_test.cpp)
  target_link_libraries(runtime-test PRIVATE mulang_runtime)
  add_test(NAME runtime-objects COMMAND runtime-test)
endif()
