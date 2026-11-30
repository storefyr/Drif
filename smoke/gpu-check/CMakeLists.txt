# ============================================================================
#  Drif — drif-gpu-check: selftest (--selftest, kører uden hardware/Wayland)
#  + Wayland-smoke når WAYLAND_DISPLAY er sat. Linker de lige byggede
#  libEGL/libGLESv2 fra samme build.
# ============================================================================
cmake_minimum_required(VERSION 3.16)
project(drif_gpu_check LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(NOT TARGET EGL)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../src ${CMAKE_BINARY_DIR}/drif-src)
endif()

add_executable(drif-gpu-check main.cpp)
target_include_directories(drif-gpu-check PRIVATE ${CMAKE_SOURCE_DIR}/include/drif)
target_link_libraries(drif-gpu-check PRIVATE EGL GLESv2 ${CMAKE_DL_LIBS})
# Kør fra build-træet uden install: peg rpath på samme mappe som bibliotekerne
set_target_properties(drif-gpu-check PROPERTIES
  BUILD_RPATH "$ORIGIN;$<TARGET_FILE_DIR:EGL>"
  INSTALL_RPATH "${CMAKE_INSTALL_FULL_LIBDIR}")

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(drif-gpu-check PRIVATE -Wall -Wextra)
endif()

install(TARGETS drif-gpu-check RUNTIME DESTINATION bin)
