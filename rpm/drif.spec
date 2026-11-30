# ============================================================================
# RPM-spec til Drif — GPU-driver (software-EGL/OpenGL ES 2.0) til
# Jolla Phone 2026 (aarch64, Sailfish OS, Wayland).
#
# Bygges med Sailfish SDK (mb2/sfdk) til aarch64, eller generisk rpmbuild
# (tools/build_rpm.sh). Kilde-tarball (Source0) laves af tools/build_rpm.sh
# via `git archive`.
# ============================================================================

%define debug_package %{nil}

Name:           drif
Version:        0.1.0
Release:        1
Summary:        GPU-driver (software-EGL 1.5 / OpenGL ES 2.0) til Jolla Phone 2026
License:        GPL-3.0-or-later
URL:            https://github.com/storefyr/Drif
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  cmake >= 3.16
BuildRequires:  make
BuildRequires:  gcc-c++

%description
Drif er en komplet, stabil GPU-driver til Jolla Phone 2026 som drop-in:
libEGL.so.1 + libGLESv2.so.2 (EGL 1.5 / OpenGL ES 2.0) over en fælles kerne
libdrifgpu.so.1 med software-rasterizer (GLSL ES 1.00-subset, teksturer med
mipmaps, FBO, dybde/blend, perspektiv-korrekt interpolation), Wayland-platform
(wl_display/wl_egl_window via wl_shm, dlopen — ingen link-afhængigheder) og
surfaceless-context. Ingen eksterne køretidsafhængigheder ud over libc/libstdc++.

Qt 5.6, SDL2 og andre EGL/GLES-klienter får dermed en GPU-sti, der ikke kan
crashe af ustabil hardware-driver — præsentation sker via wl_shm.

Indeholder også drif-gpu-check: --selftest kører 46 deterministiske scenarier
uden hardware (kører også under qemu-aarch64 i CI), --info viser EGL/GL-strenge,
og uden argumenter kører den selftest + Wayland-smoke når WAYLAND_DISPLAY er sat.

%package devel
Summary:        Udviklerfiler til Drif (EGL/GLES-headers + .so-symlinks)
Requires:       %{name}%{?_isa} = %{version}-%{release}

%description devel
Headers (EGL/, GLES2/, GLES3/, KHR/) og libEGL.so/libGLESv2.so-symlinks,
så klienter kan bygge med -lEGL -lGLESv2.

%prep
%setup -q -n %{name}-%{version}

%build
# lib64 er standard på Sailfish aarch64; sæt det eksplicit så samme spec virker
# både i Sailfish SDK og ved generisk cross-rpmbuild.
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_LIBDIR=lib64
cmake --build build --parallel

%install
DESTDIR=%{buildroot} cmake --install build --prefix /usr

%files
%license LICENSE
%{_libdir}/libdrifgpu.so.1
%{_libdir}/libdrifgpu.so.1.0.0
%{_libdir}/libEGL.so.1
%{_libdir}/libEGL.so.1.0.0
%{_libdir}/libGLESv2.so.2
%{_libdir}/libGLESv2.so.2.0.0
%{_bindir}/drif-gpu-check

%files devel
%{_includedir}/EGL/
%{_includedir}/GLES2/
%{_includedir}/GLES3/
%{_includedir}/KHR/
%{_libdir}/libEGL.so
%{_libdir}/libGLESv2.so
