add_library(mulang_gc SHARED
  src/gc_space.cpp
  src/gc_workers.cpp
  src/gc_host.cpp
  src/gc_runtime.cpp
  src/gc_core.cpp
  src/gc_abi.cpp
)
target_include_directories(mulang_gc
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_features(mulang_gc PUBLIC cxx_std_17)
target_compile_options(mulang_gc PRIVATE -Wall -Wextra -Wpedantic)
find_package(Threads REQUIRED)
target_link_libraries(mulang_gc PUBLIC Threads::Threads)
set_target_properties(mulang_gc PROPERTIES
  BUILD_RPATH "$ORIGIN" BUILD_RPATH_USE_ORIGIN TRUE INSTALL_RPATH "$ORIGIN")

# A static archive shares the same sources for builds that do not want a
# runtime DSO (used by the standalone/install paths).
add_library(mulang_gc_static STATIC
  src/gc_space.cpp
  src/gc_workers.cpp
  src/gc_host.cpp
  src/gc_runtime.cpp
  src/gc_core.cpp
  src/gc_abi.cpp
)
target_include_directories(mulang_gc_static
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_features(mulang_gc_static PUBLIC cxx_std_17)
target_link_libraries(mulang_gc_static PUBLIC Threads::Threads)

if(BUILD_TESTING)
  add_executable(gc-abi-test tests/gc_abi_test.cpp)
  target_link_libraries(gc-abi-test PRIVATE mulang_gc)
  add_test(NAME gc-abi COMMAND gc-abi-test)
endif()
