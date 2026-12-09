cmake_minimum_required(VERSION 3.23)
project(PeachPupRuntime VERSION 0.1.0 LANGUAGES CXX)
include(CTest)
find_package(Threads REQUIRED)
add_library(peachpup_runtime STATIC
  src/core/runtime.cpp
  src/graph/blocks.cpp
  src/graph/collections.cpp
  src/graph/view.cpp
  src/persistence/description.cpp
  src/persistence/text_codec.cpp
  src/persistence/files.cpp
  src/persistence/checkpoint.cpp
  src/simulation/simulator.cpp)
add_library(PeachPup::Runtime ALIAS peachpup_runtime)
target_include_directories(peachpup_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(peachpup_runtime PUBLIC cxx_std_20)
target_link_libraries(peachpup_runtime PRIVATE Threads::Threads)
set_target_properties(peachpup_runtime PROPERTIES CXX_EXTENSIONS OFF)
add_executable(peachpup-runtime apps/main.cpp)
target_link_libraries(peachpup-runtime PRIVATE PeachPup::Runtime)
if(BUILD_TESTING AND PROJECT_IS_TOP_LEVEL)
  add_executable(peachpup_runtime_test tests/unit/runtime_test.cpp)
  target_link_libraries(peachpup_runtime_test PRIVATE PeachPup::Runtime)
  add_test(NAME runtime.smoke COMMAND peachpup_runtime_test)
  add_test(NAME runtime.cli COMMAND peachpup-runtime)
  add_executable(peachpup_blocks_test tests/unit/blocks_test.cpp)
  target_link_libraries(peachpup_blocks_test PRIVATE PeachPup::Runtime)
  add_test(NAME runtime.blocks COMMAND peachpup_blocks_test)
  add_executable(peachpup_persistence_test tests/unit/persistence_test.cpp)
  target_link_libraries(peachpup_persistence_test PRIVATE PeachPup::Runtime)
  add_test(NAME runtime.persistence COMMAND peachpup_persistence_test)
endif()
