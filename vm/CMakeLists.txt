cmake_minimum_required(VERSION 3.20)

project(mulang_vm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Keep both build-tree executables and bootstrap/install.sh copies relocatable.
set(CMAKE_BUILD_RPATH_USE_ORIGIN TRUE)
set(CMAKE_BUILD_RPATH "$ORIGIN;$ORIGIN/../lib")
set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")
include(CTest)
add_library(mulang_bytecode STATIC src/loader.cpp src/type_metadata.cpp)
target_include_directories(mulang_bytecode PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../tensor" "${CMAKE_CURRENT_BINARY_DIR}/tensor")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../gc" "${CMAKE_CURRENT_BINARY_DIR}/gc")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../runtime" "${CMAKE_CURRENT_BINARY_DIR}/runtime")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../aot" "${CMAKE_CURRENT_BINARY_DIR}/aot")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../frontend" "${CMAKE_CURRENT_BINARY_DIR}/frontend")
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../accelerator"
                 "${CMAKE_CURRENT_BINARY_DIR}/accelerator")

# The frontend library stays target-independent.  The compiler executable is
# the composition point that adds the accelerator device-artifact callback.
if(TARGET mulang_accel_device_compiler AND TARGET mulang-frontend)
  target_include_directories(mulang-frontend PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../accelerator/include")
  target_compile_definitions(mulang-frontend PRIVATE MULANG_HAS_ACCELERATOR=1)
  add_dependencies(mulang-frontend accel-dslc accel-opt accel-llc)
  target_link_libraries(mulang-frontend PRIVATE mulang_accel_device_compiler)
endif()

option(MULANG_VM_ENABLE_SDL "Build the vendored SDL3 external module scaffold" ON)

if(MULANG_VM_ENABLE_SDL)
  set(MULANG_VM_SDL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL")
  if(EXISTS "${MULANG_VM_SDL_SOURCE_DIR}/CMakeLists.txt")
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
    set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
    set(SDL_DIALOG OFF CACHE BOOL "" FORCE)
    set(SDL_GPU OFF CACHE BOOL "" FORCE)
    set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
    set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
    set(SDL_JOYSTICK OFF CACHE BOOL "" FORCE)
    set(SDL_OPENGL OFF CACHE BOOL "" FORCE)
    set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
    set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
    set(SDL_TRAY OFF CACHE BOOL "" FORCE)
    set(SDL_UNIX_CONSOLE_BUILD OFF CACHE BOOL "" FORCE)
    set(SDL_VULKAN OFF CACHE BOOL "" FORCE)
    set(SDL_RENDER_VULKAN OFF CACHE BOOL "" FORCE)
    set(SDL_WAYLAND OFF CACHE BOOL "" FORCE)
    set(SDL_WAYLAND_LIBDECOR OFF CACHE BOOL "" FORCE)
    set(SDL_X11 ON CACHE BOOL "" FORCE)
    set(SDL_X11_XCURSOR ON CACHE BOOL "" FORCE)
    set(SDL_X11_XDBE OFF CACHE BOOL "" FORCE)
    set(SDL_X11_XFIXES OFF CACHE BOOL "" FORCE)
    set(SDL_X11_XINPUT ON CACHE BOOL "" FORCE)
    set(SDL_X11_XRANDR OFF CACHE BOOL "" FORCE)
    set(SDL_X11_XSCRNSAVER ON CACHE BOOL "" FORCE)
    set(SDL_X11_XSHAPE OFF CACHE BOOL "" FORCE)
    set(SDL_X11_XSYNC OFF CACHE BOOL "" FORCE)
    set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)
    set(SDL_KMSDRM OFF CACHE BOOL "" FORCE)
    set(SDL_RPI OFF CACHE BOOL "" FORCE)
    set(SDL_ROCKCHIP OFF CACHE BOOL "" FORCE)
    add_subdirectory("${MULANG_VM_SDL_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/third_party/SDL" EXCLUDE_FROM_ALL)
  else()
    message(WARNING "MULANG_VM_ENABLE_SDL is ON but vendored SDL3 was not found at ${MULANG_VM_SDL_SOURCE_DIR}")
  endif()
endif()

add_library(mulang_vm STATIC
  src/external_module.cpp
  src/heap.cpp
  src/object.cpp
  src/resource.cpp
  src/vm_resource.cpp
  src/tensor.cpp
  src/autodiff.cpp
  src/vm.cpp
)

target_include_directories(mulang_vm
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(mulang_vm
  PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

add_executable(mulang-vm
  src/main.cpp
)

target_link_libraries(mulang-vm PRIVATE mulang_vm)

if(BUILD_TESTING)
  add_test(NAME aot-scalar
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/../aot/tests/run_aot_tests.sh
      $<TARGET_FILE:mulang-frontend>
      $<TARGET_FILE:mulang-vm>
      ${CMAKE_CURRENT_SOURCE_DIR}/..
      ${CMAKE_CURRENT_BINARY_DIR}/aot-test)
  set_tests_properties(aot-scalar PROPERTIES TIMEOUT 120)
endif()

add_executable(tau src/tau.cpp)
target_compile_definitions(tau PRIVATE MULANG_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")

find_package(Threads REQUIRED)

target_link_libraries(mulang_vm
  PUBLIC
    mulang_bytecode
    mulang_gc
    Threads::Threads
    mulang_tensor
    dl
)

add_library(mulang_ext_std_math SHARED
  ext/std_math.cpp
)

find_package(PkgConfig REQUIRED)
pkg_check_modules(PCRE2 QUIET IMPORTED_TARGET libpcre2-8)
pkg_check_modules(ICU_UC QUIET IMPORTED_TARGET icu-uc)
if(TARGET PkgConfig::PCRE2 AND TARGET PkgConfig::ICU_UC)
  add_library(mulang_ext_std_tokenizer SHARED ext/std_tokenizer.cpp)
  target_include_directories(mulang_ext_std_tokenizer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(mulang_ext_std_tokenizer PRIVATE PkgConfig::PCRE2 PkgConfig::ICU_UC)
  if(BUILD_TESTING)
    add_executable(tokenizer-test tests/tokenizer_test.cpp)
    target_include_directories(tokenizer-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(tokenizer-test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
    add_dependencies(tokenizer-test mulang_ext_std_tokenizer)
    add_test(NAME tokenizer-native COMMAND tokenizer-test $<TARGET_FILE:mulang_ext_std_tokenizer>)
  endif()
else()
  message(STATUS "std.tokenizer disabled: PCRE2 and ICU development packages required")
endif()

add_library(mulang_ext_std_tensor_resident SHARED ext/std_tensor_resident.cpp)
target_include_directories(mulang_ext_std_tensor_resident PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(mulang_ext_std_tensor_resident PRIVATE mulang_tensor)
set_target_properties(mulang_ext_std_tensor_resident PROPERTIES
  BUILD_RPATH "$ORIGIN;$ORIGIN/tensor" BUILD_RPATH_USE_ORIGIN TRUE INSTALL_RPATH "$ORIGIN")

add_library(mulang_ext_std_tensor_ops SHARED ext/std_tensor_ops.cpp)
target_include_directories(mulang_ext_std_tensor_ops PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(mulang_ext_std_tensor_ops PRIVATE mulang_tensor)
set_target_properties(mulang_ext_std_tensor_ops PROPERTIES
  BUILD_RPATH "$ORIGIN;$ORIGIN/tensor" BUILD_RPATH_USE_ORIGIN TRUE INSTALL_RPATH "$ORIGIN")

add_library(mulang_ext_std_tensor SHARED ext/std_tensor.cpp)
target_include_directories(mulang_ext_std_tensor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(mulang_ext_std_tensor PRIVATE mulang_tensor Threads::Threads)
set_target_properties(mulang_ext_std_tensor PROPERTIES
  BUILD_RPATH "$ORIGIN;$ORIGIN/tensor" BUILD_RPATH_USE_ORIGIN TRUE INSTALL_RPATH "$ORIGIN")

target_include_directories(mulang_ext_std_math
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(mulang_ext_std_math
  PRIVATE
    m
)

add_library(mulang_ext_std_time SHARED
  ext/std_time.cpp
)

target_include_directories(mulang_ext_std_time
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_library(mulang_ext_std_fs SHARED
  ext/std_fs.cpp
)

target_include_directories(mulang_ext_std_fs
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_library(mulang_ext_std_string SHARED
  ext/std_string.cpp
)

target_include_directories(mulang_ext_std_string
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_library(mulang_ext_std_io SHARED ext/std_io.cpp)
target_include_directories(mulang_ext_std_io PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_library(mulang_ext_std_binary SHARED ext/std_binary.cpp)
target_include_directories(mulang_ext_std_binary PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_library(mulang_ext_std_process SHARED ext/std_process.cpp)
target_include_directories(mulang_ext_std_process PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_library(mulang_ext_std_toml SHARED ext/std_toml.cpp)
target_include_directories(mulang_ext_std_toml PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus)

add_library(mulang_ext_std_json SHARED ext/std_json.cpp)
target_include_directories(mulang_ext_std_json PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(TARGET SDL3::SDL3)
  set(MULANG_VM_SDL_TTF_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL_ttf")
  if(EXISTS "${MULANG_VM_SDL_TTF_SOURCE_DIR}/CMakeLists.txt")
    set(SDLTTF_INSTALL OFF CACHE BOOL "" FORCE)
    set(SDLTTF_SAMPLES OFF CACHE BOOL "" FORCE)
    set(SDLTTF_VENDORED OFF CACHE BOOL "" FORCE)
    set(SDLTTF_HARFBUZZ OFF CACHE BOOL "" FORCE)
    set(SDLTTF_PLUTOSVG OFF CACHE BOOL "" FORCE)
    add_subdirectory("${MULANG_VM_SDL_TTF_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/third_party/SDL_ttf" EXCLUDE_FROM_ALL)
  else()
    find_package(SDL3_ttf CONFIG QUIET)
  endif()

  add_library(mulang_ext_ui_sdl SHARED
    ext/ui_sdl.cpp
  )

  target_include_directories(mulang_ext_ui_sdl
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/include
  )

  target_compile_options(mulang_ext_ui_sdl
    PRIVATE
      -Wall
      -Wextra
      -Wpedantic
  )

  target_link_libraries(mulang_ext_ui_sdl
    PRIVATE
      SDL3::SDL3
  )

  set(MULANG_VM_SDL_TTF_TARGET "")
  if(TARGET SDL3_ttf::SDL3_ttf)
    set(MULANG_VM_SDL_TTF_TARGET SDL3_ttf::SDL3_ttf)
  elseif(TARGET SDL3_ttf-shared)
    set(MULANG_VM_SDL_TTF_TARGET SDL3_ttf-shared)
  endif()

  if(MULANG_VM_SDL_TTF_TARGET)
    target_compile_definitions(mulang_ext_ui_sdl
      PRIVATE
        MULANG_VM_HAS_SDL_TTF=1
    )

    target_link_libraries(mulang_ext_ui_sdl
      PRIVATE
        ${MULANG_VM_SDL_TTF_TARGET}
    )
  endif()

  add_library(mulang_ext_mugame_sdl SHARED
    ext/mugame_sdl.cpp
  )

  target_include_directories(mulang_ext_mugame_sdl
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/include
  )

  target_compile_options(mulang_ext_mugame_sdl
    PRIVATE
      -Wall
      -Wextra
      -Wpedantic
  )

  target_link_libraries(mulang_ext_mugame_sdl
    PRIVATE
      SDL3::SDL3
  )

  if(MULANG_VM_SDL_TTF_TARGET)
    target_compile_definitions(mulang_ext_mugame_sdl
      PRIVATE
        MULANG_GAME_HAS_TTF=1
    )

    target_link_libraries(mulang_ext_mugame_sdl
      PRIVATE
        ${MULANG_VM_SDL_TTF_TARGET}
    )
  endif()

  # Streaming-texture uploads read pixels from a borrowed Tensor view, so the
  # mugame module needs the Tensor backend header next to its SDL includes.
  target_include_directories(mulang_ext_mugame_sdl
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/../tensor/include
  )
endif()

# Offscreen EGL/GLES renderer used by mugame games for GLSL shaders; skips
# cleanly on hosts without EGL or GLESv2 development support.
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
  pkg_check_modules(MUGL_EGL IMPORTED_TARGET egl)
  pkg_check_modules(MUGL_GLESV2 IMPORTED_TARGET glesv2)
endif()
if(TARGET PkgConfig::MUGL_EGL AND TARGET PkgConfig::MUGL_GLESV2)
  add_library(mulang_ext_mugl SHARED
    ext/mugl.cpp
  )

  target_include_directories(mulang_ext_mugl
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/include
      ${CMAKE_CURRENT_SOURCE_DIR}/../tensor/include
  )

  target_compile_options(mulang_ext_mugl
    PRIVATE
      -Wall
      -Wextra
      -Wpedantic
  )

  target_link_libraries(mulang_ext_mugl
    PRIVATE
      PkgConfig::MUGL_EGL
      PkgConfig::MUGL_GLESV2
  )
else()
  message(WARNING "EGL or GLESv2 not found; skipping the mugl offscreen GL module")
endif()

add_executable(bcdump
  src/bcdump.cpp
)

target_link_libraries(bcdump PRIVATE mulang_vm)

if(BUILD_TESTING)
  add_executable(gc-bench tests/gc_bench.cpp)
  target_link_libraries(gc-bench PRIVATE mulang_vm)
  add_executable(vm-gc-test tests/vm_gc_test.cpp)
  target_link_libraries(vm-gc-test PRIVATE mulang_vm)
  add_test(NAME vm-gc-helpers COMMAND vm-gc-test)
  set_tests_properties(vm-gc-helpers PROPERTIES TIMEOUT 60)
  add_executable(gc-test tests/gc_test.cpp)
  target_link_libraries(gc-test PRIVATE mulang_vm)
  foreach(workers 1 2 4)
    add_test(NAME gc-workers-${workers} COMMAND gc-test ${workers})
    set_tests_properties(gc-workers-${workers} PROPERTIES TIMEOUT 60)
  endforeach()
  add_executable(gc-runtime-test tests/gc_runtime_test.cpp)
  target_link_libraries(gc-runtime-test PRIVATE mulang_vm)
  add_test(NAME gc-runtime COMMAND gc-runtime-test)
  set_tests_properties(gc-runtime PROPERTIES TIMEOUT 30)
  add_executable(gc-multithread-test tests/gc_multithread_test.cpp)
  target_link_libraries(gc-multithread-test PRIVATE mulang_vm)
  add_test(NAME gc-multithread COMMAND gc-multithread-test)
  set_tests_properties(gc-multithread PROPERTIES TIMEOUT 120)
  add_executable(gc-lifecycle-test tests/gc_lifecycle_test.cpp)
  target_link_libraries(gc-lifecycle-test PRIVATE mulang_vm)
  foreach(scenario detach attach registration concurrent-detach metadata)
    add_test(NAME gc-lifecycle-${scenario} COMMAND gc-lifecycle-test ${scenario})
    set_tests_properties(gc-lifecycle-${scenario} PROPERTIES TIMEOUT 30)
  endforeach()
  add_executable(vm-task-test tests/vm_task_test.cpp)
  target_link_libraries(vm-task-test PRIVATE mulang_vm)
  add_test(NAME vm-tasks COMMAND vm-task-test)
  set_tests_properties(vm-tasks PROPERTIES TIMEOUT 60)
  foreach(scenario cancel-join concurrent-join execute-return cancel-send cancel-recv channel-gc channel-budget stale-handles lifecycle completed-retention)
    add_test(NAME vm-tasks-${scenario} COMMAND vm-task-test ${scenario})
    set_tests_properties(vm-tasks-${scenario} PROPERTIES TIMEOUT 30)
  endforeach()
  set_tests_properties(vm-tasks-completed-retention PROPERTIES TIMEOUT 60)
  add_executable(heap-test tests/heap_test.cpp)
  target_link_libraries(heap-test PRIVATE mulang_vm)
  add_test(NAME heap-adaptive-gc COMMAND heap-test)
  add_executable(tau-test tests/tau_test.cpp)
  target_include_directories(tau-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(tau-test PRIVATE dl)
  add_test(NAME native-toml COMMAND tau-test --toml $<TARGET_FILE:mulang_ext_std_toml>)
  add_test(NAME tau-project COMMAND tau-test
    $<TARGET_FILE:mulang-vm>
    ${CMAKE_CURRENT_SOURCE_DIR}/../build/bootstrap/tau.mlgb
    ${CMAKE_CURRENT_SOURCE_DIR}/..)
  set_tests_properties(tau-project PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # Register each repository test target independently: the serial aggregate
  # exceeds its timeout before reaching the Tensor suites. Read names from the
  # manifest so adding a suite also adds it to CTest.
  set(mulang_test_manifest ${CMAKE_CURRENT_SOURCE_DIR}/../tau.toml)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${mulang_test_manifest})
  file(READ ${mulang_test_manifest} mulang_test_manifest_text)
  string(REGEX MATCHALL "\\[\\[test\\]\\][ \t\r\n]+name[ \t]*=[ \t]*\"[^\"]+\""
    mulang_test_entries "${mulang_test_manifest_text}")
  string(REGEX MATCHALL "\\[\\[test\\]\\]" mulang_test_tables "${mulang_test_manifest_text}")
  list(LENGTH mulang_test_entries mulang_test_count)
  list(LENGTH mulang_test_tables mulang_test_table_count)
  if(mulang_test_count EQUAL 0 OR NOT mulang_test_count EQUAL mulang_test_table_count)
    message(FATAL_ERROR "Expected a name immediately after each [[test]] in tau.toml")
  endif()
  foreach(mulang_test_entry IN LISTS mulang_test_entries)
    string(REGEX REPLACE ".*\"([^\"]+)\"$" "\\1" mulang_test_name "${mulang_test_entry}")
    add_test(NAME mulang-unit-${mulang_test_name} COMMAND tau-test --units
      $<TARGET_FILE:mulang-vm>
      ${CMAKE_CURRENT_SOURCE_DIR}/../build/bootstrap/tau.mlgb
      ${CMAKE_CURRENT_SOURCE_DIR}/..
      ${CMAKE_CURRENT_SOURCE_DIR}/..
      ${mulang_test_name})
    set_tests_properties(mulang-unit-${mulang_test_name} PROPERTIES
      SKIP_RETURN_CODE 77 TIMEOUT 1800)
  endforeach()
  # These two suites build the same cached frontend driver.
  set_tests_properties(mulang-unit-frontend mulang-unit-modules PROPERTIES
    RESOURCE_LOCK mulang_frontend_driver)
endif()

if(BUILD_TESTING)
  add_executable(tensor-test tests/tensor_test.cpp)
  target_link_libraries(tensor-test PRIVATE mulang_vm)
  add_test(NAME tensor-runtime COMMAND tensor-test)
  add_executable(tensor-math-test tests/tensor_math_test.cpp)
  target_link_libraries(tensor-math-test PRIVATE mulang_vm)
  add_test(NAME tensor-math COMMAND tensor-math-test)
  add_executable(autodiff-test tests/autodiff_test.cpp)
  target_link_libraries(autodiff-test PRIVATE mulang_vm)
  add_test(NAME autodiff-runtime COMMAND autodiff-test)
  add_executable(tensor-external-test tests/tensor_external_test.cpp)
  target_include_directories(tensor-external-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/../tensor/include)
  target_link_libraries(tensor-external-test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  add_dependencies(tensor-external-test mulang_ext_std_tensor)
  add_test(NAME tensor-external COMMAND tensor-external-test $<TARGET_FILE:mulang_ext_std_tensor>)
  set_tests_properties(tensor-external PROPERTIES TIMEOUT 30)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME tensor-pytorch-mnist COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/../tensor/tests/pytorch_checkpoint_test.py
      $<TARGET_FILE:mulang_tensor> --root ${CMAKE_CURRENT_SOURCE_DIR}/..
      --vm $<TARGET_FILE:mulang-vm> --cli ${CMAKE_CURRENT_SOURCE_DIR}/../build/bootstrap/cli.mlgb)
    set_tests_properties(tensor-pytorch-mnist PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
  endif()
endif()
