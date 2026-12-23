cmake_minimum_required(VERSION 3.20)

project(mulang_accelerator LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

set(MULANG_ACCEL_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include")

add_library(mulang_accel_ir STATIC
  src/ir/ir.cpp
  src/ir/parser.cpp
  src/ir/printer.cpp
  src/ir/verifier.cpp
)
target_include_directories(mulang_accel_ir PUBLIC "${MULANG_ACCEL_INCLUDE_DIR}")
target_compile_features(mulang_accel_ir PUBLIC cxx_std_17)
target_compile_options(mulang_accel_ir PRIVATE -Wall -Wextra -Wpedantic)

add_library(mulang_accel_csir STATIC
  src/csir/csir.cpp
  src/csir/printer.cpp
  src/csir/verifier.cpp
)
target_include_directories(mulang_accel_csir PUBLIC "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_csir PUBLIC mulang_accel_ir)
target_compile_features(mulang_accel_csir PUBLIC cxx_std_17)
target_compile_options(mulang_accel_csir PRIVATE -Wall -Wextra -Wpedantic)

set(MULANG_FRONTEND_BUILD_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../build/vm/frontend"
    CACHE PATH "Build directory containing libmulang_frontend.a")
set(MULANG_FRONTEND_LIBRARY
    "${MULANG_FRONTEND_BUILD_DIR}/libmulang_frontend.a")
set(MULANG_BYTECODE_LIBRARY
    "${CMAKE_CURRENT_SOURCE_DIR}/../build/vm/libmulang_bytecode.a")

if(TARGET mulang_frontend)
  set(MULANG_ACCEL_FRONTEND_TARGET mulang_frontend)
elseif(EXISTS "${MULANG_FRONTEND_LIBRARY}" AND
       EXISTS "${MULANG_BYTECODE_LIBRARY}")
  add_library(mulang_bytecode_for_accel STATIC IMPORTED)
  set_target_properties(mulang_bytecode_for_accel PROPERTIES
    IMPORTED_LOCATION "${MULANG_BYTECODE_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES
      "${CMAKE_CURRENT_SOURCE_DIR}/../vm/include")

  add_library(mulang_frontend_for_accel STATIC IMPORTED)
  set_target_properties(mulang_frontend_for_accel PROPERTIES
    IMPORTED_LOCATION "${MULANG_FRONTEND_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES
      "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/include")
  target_link_libraries(mulang_frontend_for_accel
    INTERFACE mulang_bytecode_for_accel)
  set(MULANG_ACCEL_FRONTEND_TARGET mulang_frontend_for_accel)
endif()

if(MULANG_ACCEL_FRONTEND_TARGET)
  target_sources(mulang_accel_csir PRIVATE src/csir/ast_to_csir.cpp)
  target_include_directories(mulang_accel_csir PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vm/include")
  target_link_libraries(mulang_accel_csir PUBLIC ${MULANG_ACCEL_FRONTEND_TARGET})
  set(MULANG_ACCEL_HAS_FRONTEND ON)
else()
  message(STATUS
    "Mulang frontend build not found; AST-to-CSIR builder tests are disabled")
  set(MULANG_ACCEL_HAS_FRONTEND OFF)
endif()

if(MULANG_ACCEL_HAS_FRONTEND)
  add_executable(accel-dslc tools/dslc/dslc.cpp)
  target_link_libraries(accel-dslc PRIVATE mulang_accel_csir)
  target_compile_features(accel-dslc PRIVATE cxx_std_17)
  target_compile_definitions(accel-dslc PRIVATE
    MULANG_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")

endif()

add_library(mulang_accel_gir STATIC
  src/gpu/gir/gir.cpp
  src/gpu/gir/printer.cpp
  src/gpu/gir/verifier.cpp
)
target_include_directories(mulang_accel_gir PUBLIC "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_gir PUBLIC mulang_accel_ir)
target_compile_features(mulang_accel_gir PUBLIC cxx_std_17)
target_compile_options(mulang_accel_gir PRIVATE -Wall -Wextra -Wpedantic)

add_library(mulang_accel_mir STATIC
  src/gpu/target/musa/mir/mir.cpp
  src/gpu/target/musa/mir/printer.cpp
  src/gpu/target/musa/mir/verifier.cpp
)
target_include_directories(mulang_accel_mir
  PUBLIC "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_mir PUBLIC mulang_accel_ir)
target_compile_features(mulang_accel_mir PUBLIC cxx_std_17)
target_compile_options(mulang_accel_mir PRIVATE -Wall -Wextra -Wpedantic)

add_library(mulang_accel_musa_codegen STATIC
  src/codegen/gpu/musa/musa_ir.cpp
  src/codegen/gpu/musa/musa_printer.cpp
  src/codegen/gpu/musa/mir_to_musa.cpp
  src/codegen/gpu/musa/launch_bridge.cpp
)
target_include_directories(mulang_accel_musa_codegen
  PUBLIC "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_musa_codegen
  PUBLIC mulang_accel_mir)
target_compile_features(mulang_accel_musa_codegen PUBLIC cxx_std_17)
target_compile_options(mulang_accel_musa_codegen PRIVATE
  -Wall -Wextra -Wpedantic)

add_library(mulang_accel_pass STATIC src/pass/pass.cpp)
target_include_directories(mulang_accel_pass PUBLIC "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_pass PUBLIC mulang_accel_ir)
target_compile_features(mulang_accel_pass PUBLIC cxx_std_17)
target_compile_options(mulang_accel_pass PRIVATE -Wall -Wextra -Wpedantic)

add_library(mulang_accel_passes_opfusion STATIC
  src/passes/opfusion/opfusion.cpp
)
target_include_directories(mulang_accel_passes_opfusion PUBLIC
  "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_passes_opfusion PUBLIC
  mulang_accel_pass mulang_accel_csir)
target_compile_features(mulang_accel_passes_opfusion PUBLIC cxx_std_17)
target_compile_options(mulang_accel_passes_opfusion PRIVATE
  -Wall -Wextra -Wpedantic)

add_library(mulang_accel_passes_select_launch_config STATIC
  src/passes/select_launch_config/select_launch_config.cpp
)
target_include_directories(mulang_accel_passes_select_launch_config PUBLIC
  "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_passes_select_launch_config PUBLIC
  mulang_accel_pass mulang_accel_csir)
target_compile_features(mulang_accel_passes_select_launch_config PUBLIC cxx_std_17)
target_compile_options(mulang_accel_passes_select_launch_config PRIVATE
  -Wall -Wextra -Wpedantic)

add_library(mulang_accel_passes_map_execution STATIC
  src/passes/map_execution/map_execution.cpp
)
target_include_directories(mulang_accel_passes_map_execution PUBLIC
  "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_passes_map_execution PUBLIC
  mulang_accel_pass mulang_accel_csir)
target_compile_features(mulang_accel_passes_map_execution PUBLIC cxx_std_17)
target_compile_options(mulang_accel_passes_map_execution PRIVATE
  -Wall -Wextra -Wpedantic)

add_library(mulang_accel_passes_plan_storage STATIC
  src/passes/plan_storage/plan_storage.cpp
)
target_include_directories(mulang_accel_passes_plan_storage PUBLIC
  "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_passes_plan_storage PUBLIC
  mulang_accel_pass mulang_accel_csir)
target_compile_features(mulang_accel_passes_plan_storage PUBLIC cxx_std_17)
target_compile_options(mulang_accel_passes_plan_storage PRIVATE
  -Wall -Wextra -Wpedantic)

add_library(mulang_accel_passes_conversion_csir_to_gir STATIC
  src/passes/conversion/csir_to_gir/csir_to_gir.cpp
)
target_include_directories(mulang_accel_passes_conversion_csir_to_gir PUBLIC
  "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_passes_conversion_csir_to_gir PUBLIC
  mulang_accel_pass mulang_accel_csir mulang_accel_gir)
target_compile_features(mulang_accel_passes_conversion_csir_to_gir PUBLIC cxx_std_17)
target_compile_options(mulang_accel_passes_conversion_csir_to_gir PRIVATE
  -Wall -Wextra -Wpedantic)

add_library(mulang_accel_passes_conversion_gir_to_mir STATIC
  src/passes/conversion/gir_to_mir/gir_to_mir.cpp
)
target_include_directories(mulang_accel_passes_conversion_gir_to_mir PUBLIC
  "${MULANG_ACCEL_INCLUDE_DIR}")
target_link_libraries(mulang_accel_passes_conversion_gir_to_mir PUBLIC
  mulang_accel_pass mulang_accel_gir mulang_accel_mir)
target_compile_features(mulang_accel_passes_conversion_gir_to_mir PUBLIC cxx_std_17)
target_compile_options(mulang_accel_passes_conversion_gir_to_mir PRIVATE
  -Wall -Wextra -Wpedantic)

add_executable(accel-opt tools/opt/opt.cpp)
target_link_libraries(accel-opt PRIVATE
  mulang_accel_pass
  mulang_accel_csir
  mulang_accel_gir
  mulang_accel_mir
  mulang_accel_passes_opfusion
  mulang_accel_passes_select_launch_config
  mulang_accel_passes_map_execution
  mulang_accel_passes_plan_storage
  mulang_accel_passes_conversion_csir_to_gir
  mulang_accel_passes_conversion_gir_to_mir)
target_compile_features(accel-opt PRIVATE cxx_std_17)

add_executable(accel-llc tools/llc/llc.cpp)
target_link_libraries(accel-llc PRIVATE mulang_accel_musa_codegen)
target_compile_features(accel-llc PRIVATE cxx_std_17)
target_compile_options(accel-llc PRIVATE -Wall -Wextra -Wpedantic)

if(MULANG_ACCEL_HAS_FRONTEND)
  add_library(mulang_accel_device_compiler STATIC
    src/compiler/device_compiler.cpp)
  target_include_directories(mulang_accel_device_compiler PUBLIC
    "${MULANG_ACCEL_INCLUDE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../frontend/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../vm/include")
  target_link_libraries(mulang_accel_device_compiler PUBLIC
    ${MULANG_ACCEL_FRONTEND_TARGET})
  target_compile_definitions(mulang_accel_device_compiler PRIVATE
    MULANG_ACCEL_DSLC_PATH="$<TARGET_FILE:accel-dslc>"
    MULANG_ACCEL_OPT_PATH="$<TARGET_FILE:accel-opt>"
    MULANG_ACCEL_LLC_PATH="$<TARGET_FILE:accel-llc>")
  add_dependencies(mulang_accel_device_compiler accel-dslc accel-opt accel-llc)
  target_compile_features(mulang_accel_device_compiler PUBLIC cxx_std_17)
  target_compile_options(mulang_accel_device_compiler PRIVATE
    -Wall -Wextra -Wpedantic)

endif()

if(BUILD_TESTING)
  add_executable(accelerator-ir-test tests/ir/ir_test.cpp)
  target_link_libraries(accelerator-ir-test PRIVATE mulang_accel_ir)
  target_compile_features(accelerator-ir-test PRIVATE cxx_std_17)
  add_test(NAME accelerator-ir COMMAND accelerator-ir-test)

  add_executable(accelerator-csir-test tests/csir/csir_test.cpp)
  target_link_libraries(accelerator-csir-test PRIVATE mulang_accel_csir)
  target_compile_features(accelerator-csir-test PRIVATE cxx_std_17)
  add_test(NAME accelerator-csir COMMAND accelerator-csir-test)

  add_executable(accelerator-gir-test tests/gpu/gir/gir_test.cpp)
  target_link_libraries(accelerator-gir-test PRIVATE mulang_accel_gir)
  target_compile_features(accelerator-gir-test PRIVATE cxx_std_17)
  add_test(NAME accelerator-gir COMMAND accelerator-gir-test)

  add_executable(accelerator-mir-test
    tests/passes/conversion/gir_to_mir/gir_to_mir_test.cpp)
  target_link_libraries(accelerator-mir-test PRIVATE
    mulang_accel_passes_conversion_gir_to_mir)
  target_compile_features(accelerator-mir-test PRIVATE cxx_std_17)
  add_test(NAME accelerator-mir COMMAND accelerator-mir-test)

  add_executable(accelerator-musa-codegen-test
    tests/codegen/gpu/musa/mir_to_musa_test.cpp)
  target_link_libraries(accelerator-musa-codegen-test PRIVATE
    mulang_accel_musa_codegen)
  target_compile_features(accelerator-musa-codegen-test PRIVATE cxx_std_17)
  add_test(NAME accelerator-musa-codegen
    COMMAND accelerator-musa-codegen-test)

  add_executable(accelerator-pass-test tests/pass/pass_test.cpp)
  target_link_libraries(accelerator-pass-test PRIVATE mulang_accel_pass)
  target_compile_features(accelerator-pass-test PRIVATE cxx_std_17)
  add_test(NAME accelerator-pass COMMAND accelerator-pass-test)

  add_executable(accelerator-opfusion-test
    tests/passes/opfusion/opfusion_test.cpp)
  target_link_libraries(accelerator-opfusion-test PRIVATE
    mulang_accel_passes_opfusion mulang_accel_csir)
  target_compile_features(accelerator-opfusion-test PRIVATE cxx_std_17)
  add_test(NAME accelerator-opfusion COMMAND accelerator-opfusion-test)

  add_executable(accelerator-csir-to-gir-test
    tests/passes/conversion/csir_to_gir/csir_to_gir_test.cpp)
  target_link_libraries(accelerator-csir-to-gir-test PRIVATE
    mulang_accel_passes_conversion_csir_to_gir)
  target_compile_features(accelerator-csir-to-gir-test PRIVATE cxx_std_17)
  add_test(NAME accelerator-csir-to-gir COMMAND accelerator-csir-to-gir-test)

  if(MULANG_ACCEL_HAS_FRONTEND)
    add_test(NAME accelerator-elementwise-examples
      COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/elementwise_examples_test.py"
        $<TARGET_FILE:accel-dslc>
        $<TARGET_FILE:accel-opt>
        $<TARGET_FILE:accel-llc>
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/elementwise/vector_arithmetic.ms"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/elementwise/vector_activation.ms"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/elementwise/vector_exp_log.ms"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/elementwise/vector_rounding.ms"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/elementwise/vector_selection.ms"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/elementwise/vector_trigonometric.ms")
    set_tests_properties(accelerator-elementwise-examples PROPERTIES TIMEOUT 180)

    add_test(NAME accelerator-opfusion-examples
      COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/examples/opfusion/run.py"
        --tools "$<TARGET_FILE_DIR:accel-opt>")
    set_tests_properties(accelerator-opfusion-examples PROPERTIES TIMEOUT 180)
  endif()
endif()

