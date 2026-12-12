# Benchmark tools. Built by build.sh against the patched libcsp tree, with the
# staged ZeroMQ so that the same binary can use all three transports:
#
#   cmake -S bench -B build/bench-<arch> -DCSP_SOURCE_DIR=<patched libcsp tree> \
#         -DCMAKE_TOOLCHAIN_FILE=qnx/cmake/qnx-<arch>.cmake
cmake_minimum_required(VERSION 3.20)
project(cspbench C)

set(CSP_SOURCE_DIR "" CACHE PATH "libcsp source tree with the QNX patches applied")
if(NOT CSP_SOURCE_DIR)
  message(FATAL_ERROR "Set CSP_SOURCE_DIR to the patched libcsp tree (build.sh does this)")
endif()

set(CMAKE_C_STANDARD 11)
add_compile_options(-Wall -Wextra -O2)
add_subdirectory(${CSP_SOURCE_DIR} libcsp EXCLUDE_FROM_ALL)

add_executable(cspbench cspbench.c ../cspd/lib/csp_if_qnxbus.c)
target_include_directories(cspbench PRIVATE ../cspd/include)
target_link_libraries(cspbench PRIVATE csp)
if(LIBZMQ_FOUND)
  target_compile_definitions(cspbench PRIVATE BENCH_HAVE_ZMQ)
endif()

add_executable(trustcheck trustcheck.c ../cspd/lib/csp_if_qnxbus.c)
target_include_directories(trustcheck PRIVATE ../cspd/include)
target_link_libraries(trustcheck PRIVATE csp)
if(LIBZMQ_FOUND)
  target_compile_definitions(trustcheck PRIVATE BENCH_HAVE_ZMQ)
endif()
