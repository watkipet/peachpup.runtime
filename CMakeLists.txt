cmake_minimum_required(VERSION 3.23)
project(PeachPupRuntime VERSION 0.1.0 LANGUAGES CXX)
include(CTest)
include(cmake/NativeSources.cmake)
find_package(Threads REQUIRED)

option(PEACHPUP_BUILD_TEXT_CODEC "Build the optional PeachPup graph text codec" ${PROJECT_IS_TOP_LEVEL})
option(PEACHPUP_BUILD_STANDALONE "Build the standalone simulated OS executable" ${PROJECT_IS_TOP_LEVEL})
option(PEACHPUP_BUILD_VIEWER "Build the optional browser graph viewer" ${PROJECT_IS_TOP_LEVEL})

add_library(peachpup_runtime STATIC
  src/core/runtime.cpp
  src/core/extensions.cpp
  src/core/toolchain.cpp
  src/core/scheduler.cpp
  src/graph/blocks.cpp
  src/graph/collections.cpp
  src/graph/enumeration.cpp
  src/graph/modification.cpp
  src/graph/view.cpp
  src/persistence/description.cpp
  src/persistence/files.cpp
  src/persistence/checkpoint.cpp
  src/simulation/simulator.cpp)
if(WIN32)
  target_sources(peachpup_runtime PRIVATE src/platform/library_windows.cpp src/platform/process_windows.cpp)
else()
  target_sources(peachpup_runtime PRIVATE src/platform/library_posix.cpp src/platform/process_posix.cpp)
endif()
add_library(PeachPup::Runtime ALIAS peachpup_runtime)
target_include_directories(peachpup_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(peachpup_runtime PUBLIC cxx_std_20)
target_link_libraries(peachpup_runtime PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
set_target_properties(peachpup_runtime PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)

# Each codec is its own module and depends on the core, independently of the executable.
if(PEACHPUP_BUILD_TEXT_CODEC)
  add_library(peachpup_graph_text MODULE src/persistence/text_codec.cpp)
  target_link_libraries(peachpup_graph_text PRIVATE PeachPup::Runtime)
  set_target_properties(peachpup_graph_text PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden)
endif()

if(PEACHPUP_BUILD_VIEWER)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    src/viewer/web/index.html src/viewer/web/styles.css src/viewer/web/app.js)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/viewer/web/index.html" VIEWER_HTML)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/viewer/web/styles.css" VIEWER_STYLES)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/viewer/web/app.js" VIEWER_SCRIPT)
  configure_file(src/viewer/assets.hpp.in generated/viewer/assets.hpp @ONLY)
  add_library(peachpup_viewer STATIC src/viewer/server.cpp)
  add_library(PeachPup::Viewer ALIAS peachpup_viewer)
  target_include_directories(peachpup_viewer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/viewer")
  target_link_libraries(peachpup_viewer PUBLIC PeachPup::Runtime PRIVATE Threads::Threads)
  target_compile_options(peachpup_viewer PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
  if(WIN32)
    target_sources(peachpup_viewer PRIVATE src/viewer/platform_windows.cpp)
    target_link_libraries(peachpup_viewer PRIVATE ws2_32 shell32)
  else()
    target_sources(peachpup_viewer PRIVATE src/viewer/platform_posix.cpp)
  endif()
endif()

if(PEACHPUP_BUILD_STANDALONE)
  add_library(peachpup_os STATIC src/os/bootstrap.cpp)
  target_link_libraries(peachpup_os PUBLIC PeachPup::Runtime)
  add_executable(peachpup-runtime apps/main.cpp)
  target_link_libraries(peachpup-runtime PRIVATE peachpup_os)
  if(TARGET peachpup_viewer)
    target_link_libraries(peachpup-runtime PRIVATE PeachPup::Viewer)
    target_compile_definitions(peachpup-runtime PRIVATE PEACHPUP_HAS_VIEWER)
  endif()
  if(TARGET peachpup_graph_text)
    target_compile_definitions(peachpup-runtime PRIVATE PEACHPUP_TEXT_CODEC_FILENAME="$<TARGET_FILE_NAME:peachpup_graph_text>")
    add_dependencies(peachpup-runtime peachpup_graph_text)
  else()
    target_compile_definitions(peachpup-runtime PRIVATE PEACHPUP_TEXT_CODEC_FILENAME="")
  endif()
endif()

if(BUILD_TESTING AND PROJECT_IS_TOP_LEVEL)
  add_executable(peachpup_runtime_test tests/unit/runtime_test.cpp)
  target_link_libraries(peachpup_runtime_test PRIVATE PeachPup::Runtime)
  add_test(NAME runtime.smoke COMMAND peachpup_runtime_test)
  if(TARGET peachpup-runtime)
    add_test(NAME runtime.cli COMMAND peachpup-runtime)
  endif()
  add_executable(peachpup_blocks_test tests/unit/blocks_test.cpp)
  target_link_libraries(peachpup_blocks_test PRIVATE PeachPup::Runtime)
  add_test(NAME runtime.blocks COMMAND peachpup_blocks_test)
  if(TARGET peachpup_graph_text)
    add_executable(peachpup_persistence_test tests/unit/persistence_test.cpp)
    target_link_libraries(peachpup_persistence_test PRIVATE PeachPup::Runtime)
    add_test(NAME runtime.persistence COMMAND peachpup_persistence_test "$<TARGET_FILE:peachpup_graph_text>")
  endif()
  if(TARGET peachpup_viewer AND TARGET peachpup-runtime AND TARGET peachpup_graph_text)
    find_package(Python3 3.9 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
      add_test(NAME runtime.viewer
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/viewer_smoke.py"
          "$<TARGET_FILE:peachpup-runtime>" --view-graph
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/embedding/echo.ppgraph" --web-no-open)
      set_tests_properties(runtime.viewer PROPERTIES TIMEOUT 15)
      find_package(Git QUIET)
      if(Git_FOUND)
        add_executable(peachpup_editor_test tests/editor_host.cpp)
        target_link_libraries(peachpup_editor_test PRIVATE PeachPup::Viewer)
        add_test(NAME runtime.editor COMMAND "${Python3_EXECUTABLE}"
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/editor.py" "$<TARGET_FILE:peachpup_editor_test>")
        set_tests_properties(runtime.editor PROPERTIES TIMEOUT 120)
      endif()
    endif()
  endif()
  if(TARGET peachpup-runtime AND TARGET peachpup_graph_text)
    set(bootstrap_executable "$<TARGET_FILE:peachpup-runtime>")
  endif()
  add_test(NAME runtime.embedding
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}"
      "-DBUILD=${CMAKE_CURRENT_BINARY_DIR}/embedded-consumer"
      "-DGENERATOR=${CMAKE_GENERATOR}" "-DGENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
      "-DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}" "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
      "-DCONFIG=$<CONFIG>" "-DOS_EXECUTABLE=${bootstrap_executable}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/embedding/run.cmake")
endif()
