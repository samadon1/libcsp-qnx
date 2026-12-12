# cspd, the client interface for it, and the test tools. QNX only.
#
#   cmake -S cspd -B build/cspd-<arch> -DCSP_SOURCE_DIR=<patched libcsp tree> \
#         -DCMAKE_TOOLCHAIN_FILE=qnx/cmake/qnx-<arch>.cmake
cmake_minimum_required(VERSION 3.20)
project(cspd C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "QNX")
  message(FATAL_ERROR "cspd uses QNX resource managers and message passing and only builds for QNX")
endif()

set(CSP_SOURCE_DIR "" CACHE PATH "libcsp source tree with the QNX patches applied")
if(NOT EXISTS "${CSP_SOURCE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Set CSP_SOURCE_DIR to the patched libcsp tree (build.sh does this)")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
add_compile_options(-Wall -Wextra)

add_subdirectory(${CSP_SOURCE_DIR} libcsp EXCLUDE_FROM_ALL)

# Interface a node links to reach the bus through cspd
add_library(csp_qnxbus STATIC lib/csp_if_qnxbus.c)
target_include_directories(csp_qnxbus PUBLIC include)
target_link_libraries(csp_qnxbus PUBLIC csp)

add_executable(cspd src/cspd.c)
target_link_libraries(cspd PRIVATE csp_qnxbus secpol slog2)

add_executable(cspnode tools/cspnode.c)
target_link_libraries(cspnode PRIVATE csp_qnxbus)

add_executable(busprobe tools/busprobe.c)
target_include_directories(busprobe PRIVATE include)
target_link_libraries(busprobe PRIVATE csp)

add_executable(csptap tools/csptap.c)

add_executable(busstress tools/busstress.c)
target_include_directories(busstress PRIVATE include)
target_link_libraries(busstress PRIVATE csp)

# The demo subsystems that run on this bus
add_subdirectory(../demo demo)
