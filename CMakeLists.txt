cmake_minimum_required(VERSION 3.16)
project(orderbook CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(LOB_BUILD_TESTS  "Build unit/scenario tests"           ON)
option(LOB_BUILD_BENCH  "Build the benchmark harness"         ON)
option(LOB_BUILD_PYTHON "Build the pybind11 module"           ON)
option(LOB_USE_CATCH2   "Fetch real Catch2 v3 instead of the bundled micro-framework" OFF)
option(LOB_NATIVE_ARCH  "Compile with -march=native (Release)" ON)

# ---- engine: header-only interface library ---------------------------------
add_library(lob INTERFACE)
target_include_directories(lob INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/cpp/include)
# Debug builds compile the full-book invariant sweep into every operation.
target_compile_definitions(lob INTERFACE $<$<CONFIG:Debug>:LOB_ENABLE_INVARIANTS>)

# Release optimization flags (recorded in the README results table).
set(LOB_RELEASE_FLAGS "")
if(NOT MSVC)
  list(APPEND LOB_RELEASE_FLAGS $<$<CONFIG:Release>:-O3>)
  if(LOB_NATIVE_ARCH)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-march=native" LOB_HAS_MARCH_NATIVE)
    if(LOB_HAS_MARCH_NATIVE)
      list(APPEND LOB_RELEASE_FLAGS $<$<CONFIG:Release>:-march=native>)
    endif()
  endif()
endif()

# ---- tests ------------------------------------------------------------------
if(LOB_BUILD_TESTS)
  enable_testing()
  add_executable(lob_tests
    cpp/tests/test_main.cpp
    cpp/tests/test_pool.cpp
    cpp/tests/test_level.cpp
    cpp/tests/test_map.cpp
    cpp/tests/test_book.cpp
    cpp/tests/test_engine.cpp
    cpp/tests/test_differential.cpp)
  target_link_libraries(lob_tests PRIVATE lob)
  target_include_directories(lob_tests PRIVATE cpp/tests)
  target_compile_options(lob_tests PRIVATE ${LOB_RELEASE_FLAGS})

  if(LOB_USE_CATCH2)
    include(FetchContent)
    FetchContent_Declare(Catch2
      GIT_REPOSITORY https://github.com/catchorg/Catch2.git
      GIT_TAG v3.5.2)
    FetchContent_MakeAvailable(Catch2)
    target_link_libraries(lob_tests PRIVATE Catch2::Catch2WithMain)
    target_compile_definitions(lob_tests PRIVATE LOB_USE_CATCH2)
  endif()

  add_test(NAME lob_tests COMMAND lob_tests)
endif()

# ---- benchmark --------------------------------------------------------------
if(LOB_BUILD_BENCH)
  add_executable(lob_bench cpp/bench/bench_main.cpp)
  target_link_libraries(lob_bench PRIVATE lob)
  target_compile_options(lob_bench PRIVATE ${LOB_RELEASE_FLAGS})
endif()

# ---- pybind11 module --------------------------------------------------------
if(LOB_BUILD_PYTHON)
  # Locate pybind11's CMake config via the installed Python package
  # (pip install pybind11). Skipped gracefully if unavailable.
  find_package(Python3 COMPONENTS Interpreter Development.Module QUIET)
  if(Python3_FOUND)
    execute_process(
      COMMAND ${Python3_EXECUTABLE} -m pybind11 --cmakedir
      OUTPUT_VARIABLE _pybind11_dir
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
      RESULT_VARIABLE _pybind11_rc)
    if(_pybind11_rc EQUAL 0)
      list(APPEND CMAKE_PREFIX_PATH "${_pybind11_dir}")
      find_package(pybind11 CONFIG QUIET)
    endif()
  endif()
  if(pybind11_FOUND)
    pybind11_add_module(lob_engine python/bindings.cpp)
    target_link_libraries(lob_engine PRIVATE lob)
    target_compile_options(lob_engine PRIVATE ${LOB_RELEASE_FLAGS})
  else()
    message(STATUS "pybind11 not found — skipping Python module "
                   "(pip install pybind11, then re-run cmake)")
  endif()
endif()
