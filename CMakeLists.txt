cmake_minimum_required(VERSION 3.17)
project(xstd LANGUAGES CXX)

# Header-only interface library: link as xstd::xstd.
add_library(xstd INTERFACE)
add_library(xstd::xstd ALIAS xstd)
target_include_directories(xstd INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/includes)
target_compile_features(xstd INTERFACE cxx_std_20)

# Wide atomics may be lowered to out-of-line operations on Linux.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_link_libraries(xstd INTERFACE atomic)
endif()

# Darwin has no libatomic fallback for wide atomics. All Intel Macs have CX16.
if(APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND
   (CMAKE_OSX_ARCHITECTURES MATCHES "(^|;)x86_64(;|$)" OR
    (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")))
  target_compile_options(xstd INTERFACE $<$<COMPILE_LANGUAGE:CXX>:-Xarch_x86_64;-mcx16>)
endif()

# Portability on non-MSVC compilers.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(xstd INTERFACE
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-value>      # RNG discarding index.
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-function>   # Static helpers.
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-format-security>) # Custom logger.
endif()

# Opt-in NVCC host-header compatibility check; normal builds never probe CUDA.
# Configure with -DXSTD_BUILD_CUDA_CHECKS=ON, then build xstd_cuda_checks.
option(XSTD_BUILD_CUDA_CHECKS "Build the CUDA header compile check" OFF)
if(XSTD_BUILD_CUDA_CHECKS)
  enable_language(CUDA)
  add_library(xstd_cuda_checks OBJECT tests/cuda_check.cu)
  target_link_libraries(xstd_cuda_checks PRIVATE xstd::xstd)
  set_target_properties(xstd_cuda_checks PROPERTIES
    CUDA_STANDARD 20
    CUDA_STANDARD_REQUIRED YES
    CUDA_EXTENSIONS NO)

  # Match the host baseline used by the ordinary compile checks.
  if(CMAKE_CUDA_COMPILER_ID STREQUAL "NVIDIA" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU"
     AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(xstd_cuda_checks PRIVATE -Xcompiler=-march=haswell)
  endif()
endif()

# CI / development: compile every public header in one TU at the advertised
# C++20 floor. Headers wrapping external libraries are excluded.
option(XSTD_BUILD_CHECKS "Build the include-all compile check" OFF)
if(XSTD_BUILD_CHECKS)
  file(GLOB xstd_headers RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/includes/xstd
       ${CMAKE_CURRENT_SOURCE_DIR}/includes/xstd/*.hpp)
  list(REMOVE_ITEM xstd_headers
       gzip.hpp zstd.hpp                  # need zlib / libzstd
       plf_colony.hpp robin_hood.hpp)     # vendored, pulled in transitively
  list(SORT xstd_headers)
  set(tu_content "")
  foreach(header IN LISTS xstd_headers)
    string(APPEND tu_content "#include <xstd/${header}>\n")
  endforeach()
  string(APPEND tu_content "int main() { return 0; }\n")
  file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/include_all.cpp "${tu_content}")

  add_executable(xstd_include_all ${CMAKE_CURRENT_BINARY_DIR}/include_all.cpp)
  target_link_libraries(xstd_include_all PRIVATE xstd::xstd)

  # xstd assumes BMI2 / SSE4.2 / CX16 on AMD64; match upstream's -march baseline.
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(xstd_include_all PRIVATE -march=haswell)
  endif()

  # Each tests/<name>_test.cpp is a self-contained program; most are differential
  # (accelerated path against a scalar reference) rather than bare vectors.
  enable_testing()
  find_package(Threads REQUIRED)
  file(GLOB xstd_tests RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/tests
       ${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp)
  foreach(test_source IN LISTS xstd_tests)
    string(REGEX REPLACE "_test\\.cpp$" "" test_name ${test_source})
    add_executable(xstd_${test_name}_test tests/${test_source})
    target_link_libraries(xstd_${test_name}_test PRIVATE xstd::xstd)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
      target_compile_options(xstd_${test_name}_test PRIVATE -march=haswell)
    endif()
    add_test(NAME ${test_name} COMMAND xstd_${test_name}_test)
  endforeach()
  target_link_libraries(xstd_portability_test PRIVATE Threads::Threads)
endif()
