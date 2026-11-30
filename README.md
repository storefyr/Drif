# Drif

Drif er en **GPU-driver til Jolla Phone 2026** (aarch64, Sailfish OS, Wayland, Qt 5.6)
bygget som drop-in: `libEGL.so.1` + `libGLESv2.so.2` (EGL 1.5 / OpenGL ES 2.0) over en
fælles kerne `libdrifgpu.so.1`. Hele driveren er en software-rasterizer i C++17 uden
eksterne link-afhængigheder (libwayland dlopen'es ved køretid) — præsentation på skærmen
sker via `wl_shm`, så en ustabil hardware-GPU-driver aldrig kan crashe klienten.
Philosophien er den samme som i [Fastgrundr](../Fastgrundr): *stabilitet før acceleration*.

## Hvad driveren kan

- **EGL 1.5**: `eglGetDisplay`/`eglGetPlatformDisplay(EXT)` med platformene
  `EGL_PLATFORM_WAYLAND_KHR` (wl_display) og `EGL_PLATFORM_SURFACELESS_MESA`,
  configs, window-surfaces på `wl_egl_window` (present via wl_shm, double buffer),
  pbuffers, surfaceless-contexts, `EGL_KHR_image`/`EGL_WAYLAND_BUFFER_WL` (wl_shm-buffere
  importeres som teksturer), fence-syncs, `eglGetProcAddress`.
- **OpenGL ES 2.0**: komplet statisk API-surface — shaders (GLSL ES 1.00-subset med
  egen lexer/parser/træ-fortolker: attributter, uniforms, varyings, swizzles, arrays,
  for/while/if, discard, indbyggede funktioner), teksturer 2D (NEAREST/LINEAR, mipmaps,
  wrap, NPOT-regler per GLES2, BGRA-upload), buffere, `glDrawArrays`/`glDrawElements`
  (inkl. `GL_UNSIGNED_INT`), FBO'er med tekstur/renderbuffer-attachments, dybde-test,
  blend (alle faktorer/likninger), scissor, cull-face, `glReadPixels`, perspektiv-korrekt
  interpolation og klipning i clip-space.
- **Qt 5.6 / SDL2 / enhver EGL-klient** får dermed en fungerende GPU-sti på enheden.

## Repository-struktur

- `src/drif/` — kernen: `shader.cpp` (GLSL ES-subset), `pipeline.cpp` (klipning +
  rasterisering), `texture.cpp`, `gl_core.cpp`/`gl_objs.cpp` (GLES2-API), `egl.cpp`
  (EGL + Wayland via dlopen), `lib_egl.cpp`/`lib_gles2.cpp` (tynde wrappers)
- `include/drif/` — offentlige headers (EGL/, GLES2/, GLES3/, KHR/ + API-lister i
  `eglapi.inc`/`gl2api.inc`, som både prototyper, wrappers og `eglGetProcAddress`
  genereres fra — én enkeltkilde)
- `smoke/gpu-check/` — `drif-gpu-check`: `--selftest` (46 deterministiske scenarier,
  ingen hardware), `--info` (EGL/GL-strenge), ellers selftest + Wayland-smoke
  (120 frames på wl_shm) når `WAYLAND_DISPLAY` er sat
- `rpm/drif.spec` — RPM-spec (`drif` + `drif-devel`)
- `tools/build_rpm.sh` — bygger aarch64-RPM (Sailfish SDK `mb2`/`sfdk`, eller generisk
  `rpmbuild` med `cmake/aarch64-cross.toolchain.cmake`)
- `scripts/install.sh` — **on-device** install/opdatering (én kommando i telefonens terminal)
- `scripts/on-device-check.sh` — **on-device** røgtest: install + selftest + Wayland-smoke
  + kopier-venlig PASS/FAIL-rapport
- `cmake/` — toolchain-filer til cross-build (Sailfish og generisk Debian/Ubuntu/CI)
- `build/` — seneste committede aarch64-RPM
- `.github/workflows/build-rpm.yml` — CI: bygger + validerer RPM ved hver push/PR til
  `main`, kører `qemu-aarch64-static drif-gpu-check --selftest` (46/46), og publicerer
  RPM'en på GitHub-releasen `latest` ved push til `main`

## Build

```sh
# Native (udviklingsmaskine) — bygger kernen, libEGL.so.1, libGLESv2.so.2 og drif-gpu-check:
cmake -S . -B build-native && cmake --build build-native
./build-native/smoke/gpu-check/drif-gpu-check --selftest   # "[drif-selftest] OK scenarier=46/46"

# Cross til aarch64 uden Sailfish SDK (Debian/Ubuntu/CI):
RPM_BUILD_CMAKE_ARGS="-DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/aarch64-cross.toolchain.cmake" \
  ./tools/build_rpm.sh          # version læses fra rpm/drif.spec

# Med Sailfish SDK:
./tools/build_rpm.sh 0.1.0 SailfishOS-latest-aarch64
```

CI gør det samme automatisk: hver push/PR til `main` bygger og validerer
(`Architecture: aarch64`, AArch64-ELF i alle tre biblioteker + binæren, wrappers
pegende på kernen), kører qemu-selftesten, og push til `main` publicerer også
RPM'en på releasen `latest`.

## Installation på Jolla Phone 2026 (on-device)

**Én enkelt kommandolinje** i telefonens terminal — scriptet henter seneste
release-RPM og installerer (`devel-su` spørger om kodeord på terminalen, også når
scriptet pipes ind):

```sh
curl -fsSL https://raw.githubusercontent.com/storefyr/Drif/main/scripts/install.sh | sh
# eller en bestemt version, når releasen lige er pushet (venter hver 12. sekund):
curl -fsSL https://raw.githubusercontent.com/storefyr/Drif/main/scripts/install.sh | sh -s -- 0.1.0
```

Bagefter ligger driveren som `/usr/lib64/libEGL.so.1`, `/usr/lib64/libGLESv2.so.2`
(og kernen `/usr/lib64/libdrifgpu.so.1`) — klar til Qt 5.6/SDL2/EGL-klienter.

## Røgtest på enheden (on-device)

Også én enkelt kommandolinje:

```sh
curl -fsSL https://raw.githubusercontent.com/storefyr/Drif/main/scripts/on-device-check.sh | sh
```

Scriptet installerer seneste RPM, kører `drif-gpu-check` (selftest 46/46 + EGL/GL-info
+ Wayland-smoke hvis `WAYLAND_DISPLAY` er sat), og udskriver en kopier-venlig rapport
mellem `=== KOPIÉR FRA HER ===` / `=== KOPIÉR TIL HER ===` med PASS/FAIL på selftest og
Wayland-smoke. Rapporten gemmes også på enheden i `/tmp/drif-rapport.txt`, fuld log i
`/tmp/drif-gpu-check-run.log`.

Manuel smoke uden install: `drif-gpu-check --selftest`, `drif-gpu-check --info`,
`drif-gpu-check` (selftest + Wayland-smoke).

## Udvikling

- Debug på enheden/CI: `DRIF_DEBUG=1 drif-gpu-check --selftest` skriver
  draw/tri/sampler-spor til stderr.
- Nye GL/EGL-funktioner tilføjes ved at udvide listerne i
  `include/drif/GLES2/gl2api.inc` / `include/drif/EGL/eglapi.inc` — prototyper,
  wrappers og `eglGetProcAddress` følger automatisk med; kroppe skrives som
  `drif_<navn>` i `src/drif/`.

## Licens

GPLv3 — se [LICENSE](LICENSE).
