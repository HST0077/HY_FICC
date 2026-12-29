cmake_minimum_required(VERSION 3.16)
project(ir_pricing_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(IR_BUILD_PYTHON "Build pybind11 Python bindings" ON)
find_package(Threads REQUIRED)
find_package(OpenMP)

add_library(ir_pricing INTERFACE)
target_include_directories(ir_pricing INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ir_pricing INTERFACE Threads::Threads)
if(OpenMP_CXX_FOUND)
  target_link_libraries(ir_pricing INTERFACE OpenMP::OpenMP_CXX)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_executable(ficc_core app/main.cpp)
target_link_libraries(ficc_core PRIVATE ir_pricing)

add_executable(ir_pricing_tests tests/engine_tests.cpp)
target_link_libraries(ir_pricing_tests PRIVATE ir_pricing)
enable_testing()
add_test(NAME ir_pricing_tests COMMAND ir_pricing_tests)

if(IR_BUILD_PYTHON)
  find_package(Python3 COMPONENTS Interpreter Development.Module QUIET)
  if(Python3_FOUND)
    execute_process(
      COMMAND ${Python3_EXECUTABLE} -m pybind11 --cmakedir
      OUTPUT_VARIABLE PYBIND11_CMAKE_DIR
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
    if(PYBIND11_CMAKE_DIR)
      list(APPEND CMAKE_PREFIX_PATH ${PYBIND11_CMAKE_DIR})
    endif()
  endif()
  find_package(pybind11 CONFIG QUIET)
  if(pybind11_FOUND)
    pybind11_add_module(ficc_pricing bindings/python_api.cpp)
    target_link_libraries(ficc_pricing PRIVATE ir_pricing)
    set_target_properties(ficc_pricing PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
  else()
    message(WARNING "pybind11 not found; building only the command-line engine.")
  endif()
endif()
