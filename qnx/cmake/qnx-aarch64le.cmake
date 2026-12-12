# CMake toolchain file for QNX 8.0, aarch64le.
# Source qnxsdp-env.sh first so QNX_HOST and QNX_TARGET are set.
set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_SYSTEM_VERSION 8.0.0)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER qcc)
set(CMAKE_C_COMPILER_TARGET gcc_ntoaarch64le)
set(CMAKE_CXX_COMPILER q++)
set(CMAKE_CXX_COMPILER_TARGET gcc_ntoaarch64le_cxx)

set(CMAKE_SYSROOT $ENV{QNX_TARGET})
set(CMAKE_FIND_ROOT_PATH $ENV{QNX_TARGET} $ENV{QNX_TARGET}/aarch64le)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Only look for dependencies inside the QNX SDK. Without this, pkg-config
# finds the build host's Linux libraries and their headers leak into the build.
set(ENV{PKG_CONFIG_LIBDIR} "$ENV{QNX_TARGET}/aarch64le/usr/lib/pkgconfig")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "$ENV{QNX_TARGET}")
