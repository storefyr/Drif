#pragma once
// Drif: deklarationer af kerne-API'en (drif_*) — samme lister som de offentlige
// headers, så libEGL.so.1/libGLESv2.so.2-wrappers og eglGetProcAddress altid
// peger på præcis samme funktioner.
#include <EGL/egl.h>
#include <GLES2/gl2.h>

#ifndef DRIF_API
#define DRIF_API __attribute__((visibility("default")))
#endif

#define X(ret, name, params, args) extern "C" DRIF_API ret drif_##name params;
#include <EGL/eglapi.inc>
#undef X
#define X(ret, name, params, args) extern "C" DRIF_API ret drif_##name params;
#include <GLES2/gl2api.inc>
#undef X
