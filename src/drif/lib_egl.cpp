// Drif: libEGL.so.1 — tynde wrappers over libdrifgpu-kernen (egl* OG gl*,
// så både eglGetProcAddress og direkte gl*-link virker).
#include "core_api.h"

#define X(ret, name, params, args) extern "C" ret name params { return drif_##name args; }
#include <EGL/eglapi.inc>
#undef X
#define X(ret, name, params, args) extern "C" ret name params { return drif_##name args; }
#include <GLES2/gl2api.inc>
#undef X
