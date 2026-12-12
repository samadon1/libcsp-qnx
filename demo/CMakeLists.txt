# The demo. Two halves, picked by the system being built for:
#
#   QNX    subsystem and satsup. Built as part of cspd (see cspd/CMakeLists.txt).
#   Linux  gs, the ground station, against an untouched upstream libcsp:
#          cmake -S demo -B build/ground -DCSP_SOURCE_DIR=<upstream libcsp>
cmake_minimum_required(VERSION 3.20)
project(csp_demo C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)

if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
  add_executable(subsystem qnx/subsystem.c)
  target_link_libraries(subsystem PRIVATE csp_qnxbus m)
  add_executable(satsup qnx/satsup.c)
else()
  set(CSP_SOURCE_DIR "" CACHE PATH "upstream libcsp source tree, unmodified")
  if(NOT EXISTS "${CSP_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Set CSP_SOURCE_DIR to an upstream libcsp checkout")
  endif()
  add_subdirectory(${CSP_SOURCE_DIR} libcsp EXCLUDE_FROM_ALL)
  add_executable(gs ground/gs.c)
  target_link_libraries(gs PRIVATE csp)
endif()
