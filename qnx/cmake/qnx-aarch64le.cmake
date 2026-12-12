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

# Dependencies built for QNX but not part of the SDK (libzmq, libyaml, check)
# live in a staging directory. Point QNX_STAGE at its per architecture root,
# for example ~/stage/aarch64le.
if(DEFINED ENV{QNX_STAGE})
  list(APPEND CMAKE_FIND_ROOT_PATH $ENV{QNX_STAGE})
  set(ENV{PKG_CONFIG_LIBDIR} "$ENV{QNX_STAGE}/usr/local/lib/pkgconfig")
  set(ENV{PKG_CONFIG_SYSROOT_DIR} "$ENV{QNX_STAGE}")
else()
  # Never fall back to the build host: its Linux libraries and headers
  # would leak into the QNX build through pkg-config.
  set(ENV{PKG_CONFIG_LIBDIR} "$ENV{QNX_TARGET}/aarch64le/usr/lib/pkgconfig")
  set(ENV{PKG_CONFIG_SYSROOT_DIR} "$ENV{QNX_TARGET}")
endif()
