// Drif: libGLESv2.so.2 — tynde wrappers over libdrifgpu-kernen (gl*).
#include "core_api.h"

#define X(ret, name, params, args) extern "C" ret name params { return drif_##name args; }
#include <GLES2/gl2api.inc>
#undef X
