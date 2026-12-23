add_library(mulang_frontend STATIC
  src/diagnostic.cpp
  src/ast.cpp
  src/ast_printer.cpp
  src/device_ast.cpp
  src/lexer.cpp
  src/parser.cpp
  src/types.cpp
  src/type_exit.cpp
  src/public_declarations.cpp
  src/checker.cpp
  src/coherence.cpp
  src/core.cpp
  src/core_templates.cpp
  src/linker.cpp
  src/library.cpp
  src/interfaces.cpp
  src/bytecode.cpp
  src/codegen.cpp
  src/binary_linker.cpp
  src/fingerprint.cpp
  src/cache.cpp
)
target_link_libraries(mulang_frontend PUBLIC mulang_bytecode)

target_include_directories(mulang_frontend
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../vm/include
)

target_compile_features(mulang_frontend PUBLIC cxx_std_17)

target_compile_options(mulang_frontend
  PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

add_executable(mulang-frontend tools/main.cpp)
target_link_libraries(mulang-frontend PRIVATE mulang_frontend mulang_aot)
target_compile_definitions(mulang-frontend PRIVATE
  MULANG_FRONTEND_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/.."
  MULANG_FRONTEND_VM_PATH="$<TARGET_FILE:mulang-vm>"
  MULANG_AOT_START_PATH="$<TARGET_FILE:mulang_aot_start>")
add_dependencies(mulang-frontend mulang_aot_start)

add_executable(mulang-type-benchmark tools/type_benchmark.cpp)
target_link_libraries(mulang-type-benchmark PRIVATE mulang_frontend)

if(BUILD_TESTING)
  add_test(NAME frontend-diagnostics-cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/diagnostics_cli_test.py
      $<TARGET_FILE:mulang-frontend>)
  add_executable(frontend-union-methods-test tests/union_methods_test.cpp)
  target_link_libraries(frontend-union-methods-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-union-methods COMMAND frontend-union-methods-test)
  add_test(NAME frontend-union-methods-cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/union_methods_cli_test.py
      $<TARGET_FILE:mulang-frontend>)
  add_executable(frontend-device-compiler-test tests/device_compiler_test.cpp)
  target_link_libraries(frontend-device-compiler-test PRIVATE mulang_frontend)
  target_compile_definitions(frontend-device-compiler-test PRIVATE
    MULANG_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
  add_test(NAME frontend-device-compiler COMMAND frontend-device-compiler-test)
  add_executable(frontend-match-type-bindings-test tests/match_type_bindings_test.cpp)
  target_link_libraries(frontend-match-type-bindings-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-match-type-bindings COMMAND frontend-match-type-bindings-test)
  add_test(NAME frontend-match-type-bindings-cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/match_type_bindings_cli_test.py
      $<TARGET_FILE:mulang-frontend>)
  add_test(NAME frontend-declaration-phases-cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/declaration_phases_cli_test.py
      $<TARGET_FILE:mulang-frontend>)
  add_test(NAME frontend-constant-generics-cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/constant_generics_cli_test.py
      $<TARGET_FILE:mulang-frontend>)
  add_executable(frontend-bounds-specialization-test tests/bounds_specialization_test.cpp)
  target_link_libraries(frontend-bounds-specialization-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-bounds-specialization COMMAND frontend-bounds-specialization-test)
  add_test(NAME frontend-bounds-specialization-cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/bounds_specialization_cli_test.py
      $<TARGET_FILE:mulang-frontend>)
  add_executable(frontend-coherence-test tests/coherence_test.cpp)
  target_link_libraries(frontend-coherence-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-coherence COMMAND frontend-coherence-test)
  add_test(NAME frontend-coherence-cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/coherence_cli_test.py
      $<TARGET_FILE:mulang-frontend>)
  add_executable(frontend-type-exit-test tests/type_exit_test.cpp)
  target_link_libraries(frontend-type-exit-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-type-exit COMMAND frontend-type-exit-test)
  add_test(NAME frontend-core-templates-cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/core_templates_cli_test.py
      $<TARGET_FILE:mulang-frontend>)
  add_executable(frontend-core-test tests/core_test.cpp)
  target_link_libraries(frontend-core-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-core COMMAND frontend-core-test)
  add_executable(frontend-checker-contract-test tests/checker_contract_test.cpp)
  target_link_libraries(frontend-checker-contract-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-checker-contract COMMAND frontend-checker-contract-test)
  add_executable(frontend-codegen-contract-test tests/codegen_contract_test.cpp)
  target_link_libraries(frontend-codegen-contract-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-codegen-contract COMMAND frontend-codegen-contract-test)
  add_executable(frontend-type-metadata-test tests/type_metadata_test.cpp)
  target_link_libraries(frontend-type-metadata-test PRIVATE mulang_frontend mulang_aot mulang_vm)
  add_test(NAME frontend-type-metadata COMMAND frontend-type-metadata-test)
  add_executable(frontend-visitor-test tests/visitor_test.cpp)
  target_link_libraries(frontend-visitor-test PRIVATE mulang_frontend)
  add_test(NAME frontend-visitor COMMAND frontend-visitor-test)
  add_executable(frontend-codegen-test tests/codegen_test.cpp)
  target_link_libraries(frontend-codegen-test PRIVATE mulang_frontend mulang_vm)
  add_dependencies(frontend-codegen-test mulang-frontend mulang-vm
    mulang_ext_std_math mulang_ext_std_string mulang_ext_std_io
    mulang_ext_std_binary mulang_ext_std_process mulang_ext_std_fs
    mulang_ext_std_tensor mulang_ext_std_time mulang_ext_std_json
    mulang_ext_std_toml mulang_ext_std_tensor_resident)
  add_test(NAME frontend-codegen COMMAND frontend-codegen-test
    ${CMAKE_CURRENT_SOURCE_DIR}/.. $<TARGET_FILE:mulang-frontend>
    $<TARGET_FILE_DIR:mulang_ext_std_tensor>)
  set_tests_properties(frontend-codegen PROPERTIES TIMEOUT 180)
  add_test(NAME frontend-tasks COMMAND frontend-codegen-test
    ${CMAKE_CURRENT_SOURCE_DIR}/.. $<TARGET_FILE:mulang-frontend>
    $<TARGET_FILE_DIR:mulang_ext_std_tensor> --tasks)
  set_tests_properties(frontend-tasks PROPERTIES TIMEOUT 90)
  add_executable(frontend-parser-test tests/parser_fixture_test.cpp)
  target_link_libraries(frontend-parser-test PRIVATE mulang_frontend)
  add_test(
    NAME frontend-parser
    COMMAND frontend-parser-test ${CMAKE_CURRENT_SOURCE_DIR}/..
  )
  add_executable(frontend-parser-edge-test tests/parser_edge_test.cpp)
  target_link_libraries(frontend-parser-edge-test PRIVATE mulang_frontend)
  add_test(NAME frontend-parser-edge COMMAND frontend-parser-edge-test)
  add_executable(frontend-checker-test tests/checker_fixture_test.cpp)
  target_link_libraries(frontend-checker-test PRIVATE mulang_frontend)
  add_test(
    NAME frontend-checker
    COMMAND frontend-checker-test ${CMAKE_CURRENT_SOURCE_DIR}/..
  )
  add_executable(frontend-module-test tests/module_fixture_test.cpp)
  target_link_libraries(frontend-module-test PRIVATE mulang_frontend)
  add_test(
    NAME frontend-modules
    COMMAND frontend-module-test ${CMAKE_CURRENT_SOURCE_DIR}/..
  )
  add_executable(frontend-syntax-test tests/syntax_test.cpp)
  target_link_libraries(frontend-syntax-test PRIVATE mulang_frontend)
  add_test(NAME frontend-syntax COMMAND frontend-syntax-test)
  add_executable(frontend-types-test tests/types_test.cpp)
  target_link_libraries(frontend-types-test PRIVATE mulang_frontend)
  add_test(NAME frontend-types COMMAND frontend-types-test)
  add_executable(frontend-type-properties-test tests/type_properties_test.cpp)
  target_link_libraries(frontend-type-properties-test PRIVATE mulang_frontend)
  add_test(NAME frontend-type-properties COMMAND frontend-type-properties-test)
  add_executable(frontend-base-test tests/base_test.cpp)
  target_link_libraries(frontend-base-test PRIVATE mulang_frontend)
  add_test(NAME frontend-base COMMAND frontend-base-test)
  add_executable(frontend-tensor-test tests/tensor_test.cpp)
  target_link_libraries(frontend-tensor-test PRIVATE mulang_frontend)
  add_test(
    NAME frontend-tensor
    COMMAND frontend-tensor-test ${CMAKE_CURRENT_SOURCE_DIR}/..)
  add_executable(frontend-multilibrary-test tests/multilibrary_test.cpp)
  target_link_libraries(frontend-multilibrary-test PRIVATE mulang_frontend mulang_vm)
  add_test(NAME frontend-multilibrary COMMAND frontend-multilibrary-test)
  add_test(NAME frontend-multilibrary-cli
           COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/multilibrary_cli_test.py
                   $<TARGET_FILE:mulang-frontend>)
  add_executable(frontend-library-test tests/library_test.cpp)
  target_link_libraries(frontend-library-test PRIVATE mulang_frontend)
  add_test(NAME frontend-library COMMAND frontend-library-test)
  add_executable(frontend-interfaces-test tests/interfaces_test.cpp)
  target_link_libraries(frontend-interfaces-test PRIVATE mulang_frontend)
  add_test(NAME frontend-interfaces COMMAND frontend-interfaces-test)
endif()
