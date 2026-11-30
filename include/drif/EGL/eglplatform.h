#ifndef __eglplatform_h_
#define __eglplatform_h_

/* Drif EGL-platform: Wayland (Jolla Phone 2026 / Sailfish OS) + surfaceless.
   Native display = wl_display*, native window = wl_egl_window*, pixmap = tom. */

#include <KHR/khrplatform.h>

#ifndef EGLAPI
#define EGLAPI
#endif
#ifndef EGLAPIENTRY
#define EGLAPIENTRY
#endif
#ifndef EGLAPIENTRYP
#define EGLAPIENTRYP EGLAPIENTRY *
#endif

typedef void *EGLNativeDisplayType;
typedef void *EGLNativeWindowType;
typedef void *EGLNativePixmapType;

typedef khronos_int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef void *EGLDisplay;
typedef void *EGLSurface;
typedef void *EGLClientBuffer;
typedef void *EGLSync;
typedef void *EGLImage;
typedef khronos_intptr_t EGLAttrib;
typedef khronos_utime_nanoseconds_t EGLTime;
typedef void *EGLSyncKHR;
typedef void *EGLImageKHR;
typedef void *EGLClientBuffer;

#define EGL_DEFAULT_DISPLAY ((EGLNativeDisplayType)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_NO_SYNC ((EGLSync)0)
#define EGL_NO_SYNC_KHR ((EGLSyncKHR)0)
#define EGL_NO_IMAGE ((EGLImage)0)
#define EGL_NO_IMAGE_KHR ((EGLImageKHR)0)

#endif
