# ============================================================================
#  Drif — GPU-driver (software-EGL/OpenGL ES 2.0) til Jolla Phone 2026.
#  Rod-CMake. Bygger kernen (libdrifgpu.so.1), de offentlige
#  libEGL.so.1/libGLESv2.so.2-wrappers og drif-gpu-check.
#  Cross til aarch64: se cmake/aarch64-cross.toolchain.cmake og tools/build_rpm.sh.
# ============================================================================
cmake_minimum_required(VERSION 3.16)
project(drif LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(DRIF_BUILD_CHECK "Byg drif-gpu-check (selftest/røgtest)" ON)

add_subdirectory(src)
if(DRIF_BUILD_CHECK)
  add_subdirectory(smoke/gpu-check)
endif()
