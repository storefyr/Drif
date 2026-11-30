# ============================================================================
#  Generisk cross-toolchain til Debian/Ubuntu-baserede maskiner og CI
#  (f.eks. GitHub Actions) — IKKE Sailfish SDK. Drif har ingen eksterne
#  link-afhængigheder (libwayland dlopen'es ved køretid), så der kræves kun:
#    sudo apt-get install gcc-aarch64-linux-gnu g++-aarch64-linux-gnu
#
#  Brug:
#    RPM_BUILD_CMAKE_ARGS="-DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/aarch64-cross.toolchain.cmake" \
#      ./tools/build_rpm.sh
# ============================================================================
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)

if(NOT DEFINED CROSS_SYSROOT)
  set(CROSS_SYSROOT "$ENV{CROSS_SYSROOT}")
endif()
if(NOT CROSS_SYSROOT)
  set(CROSS_SYSROOT "/opt/arm64-sysroot")
endif()

set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu ${CROSS_SYSROOT}/usr /usr)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(ENV{PKG_CONFIG_SYSROOT_DIR} "${CROSS_SYSROOT}")
set(ENV{PKG_CONFIG_LIBDIR} "${CROSS_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${CROSS_SYSROOT}/usr/share/pkgconfig:/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig")

# Runtime-afhængigheder (libwayland-client, libstdc++) findes først på
# mål-enheden (Jolla Phone 2026) — tillad ubesatte symboler ved link.
set(CMAKE_EXE_LINKER_FLAGS "-Wl,--allow-shlib-undefined")
set(CMAKE_SHARED_LINKER_FLAGS "-Wl,--allow-shlib-undefined")
