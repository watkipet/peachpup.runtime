cmake_minimum_required(VERSION 3.23)
project(PeachPupEmbeddedConsumer LANGUAGES C CXX)
include(CTest)

add_subdirectory("${PEACHPUP_RUNTIME_SOURCE}" runtime EXCLUDE_FROM_ALL)
if(TARGET peachpup-runtime OR TARGET peachpup_graph_text OR TARGET peachpup_viewer)
  message(FATAL_ERROR "The independent embedded project must build the core by itself")
endif()

add_library(fixture_c MODULE native.c)
target_include_directories(fixture_c PRIVATE "${PEACHPUP_RUNTIME_SOURCE}/include")
add_library(fixture_cpp MODULE native.cpp)
target_link_libraries(fixture_cpp PRIVATE PeachPup::Runtime)
set_target_properties(fixture_cpp PROPERTIES CXX_VISIBILITY_PRESET hidden)

peachpup_native_sources(fixture_c SOURCES fixture.echo=native.c
  OPTIONS "PEACHPUP_RUNTIME_SOURCE=${PEACHPUP_RUNTIME_SOURCE}")
peachpup_native_sources(fixture_cpp SOURCES fixture.maker=native.cpp
  OPTIONS "PEACHPUP_RUNTIME_SOURCE=${PEACHPUP_RUNTIME_SOURCE}")

add_executable(embedded_consumer main.cpp)
target_link_libraries(embedded_consumer PRIVATE PeachPup::Runtime)
add_test(NAME embedded.runtime COMMAND embedded_consumer "$<TARGET_FILE:fixture_c>" "$<TARGET_FILE:fixture_cpp>")
if(PEACHPUP_OS_EXECUTABLE)
  add_test(NAME simulated_os.boot COMMAND "${PEACHPUP_OS_EXECUTABLE}" --run-graph
    "${CMAKE_CURRENT_SOURCE_DIR}/echo.ppgraph" --native fixture.echo "$<TARGET_FILE:fixture_c>"
    --text source "hello from disk")
  set_tests_properties(simulated_os.boot PROPERTIES PASS_REGULAR_EXPRESSION "result: hello from disk")
endif()
