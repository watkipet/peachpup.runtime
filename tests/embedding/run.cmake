# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.23)
set(generator_options -G "${GENERATOR}")
if(GENERATOR_PLATFORM)
  list(APPEND generator_options -A "${GENERATOR_PLATFORM}")
endif()
if(GENERATOR_TOOLSET)
  list(APPEND generator_options -T "${GENERATOR_TOOLSET}")
endif()
if(NOT GENERATOR MATCHES "Visual Studio")
  list(APPEND generator_options "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${SOURCE}/tests/embedding" -B "${BUILD}"
  ${generator_options} "-DCMAKE_BUILD_TYPE=${CONFIG}" "-DPEACHPUP_RUNTIME_SOURCE=${SOURCE}"
  "-DPEACHPUP_OS_EXECUTABLE=${OS_EXECUTABLE}" -DBUILD_TESTING=ON
  COMMAND_ERROR_IS_FATAL ANY)
if(CONFIG)
  set(build_config --config "${CONFIG}")
  set(test_config -C "${CONFIG}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${BUILD}" ${build_config} --parallel 4
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${BUILD}" ${test_config}
  --output-on-failure --no-tests=error COMMAND_ERROR_IS_FATAL ANY)
