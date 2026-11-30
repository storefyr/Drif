#ifndef __gl2platform_h_
#define __gl2platform_h_

/* Drif GLES-platform-typer. */

#include <KHR/khrplatform.h>

#ifndef GL_API
#define GL_API
#endif
#ifndef GL_APIENTRY
#define GL_APIENTRY
#endif
#ifndef GL_APICALL
#define GL_APICALL
#endif
#ifndef GL_APIENTRYP
#define GL_APIENTRYP GL_APIENTRY *
#endif

typedef khronos_int32_t GLint;
typedef khronos_uint32_t GLuint;
typedef khronos_int32_t GLenum;
typedef khronos_float_t GLfloat;
typedef khronos_int32_t GLsizei;
typedef khronos_uint32_t GLbitfield;
typedef khronos_int32_t GLclampx;
typedef khronos_float_t GLclampf;
typedef khronos_uint8_t GLboolean;
typedef khronos_int8_t GLbyte;
typedef khronos_uint8_t GLubyte;
typedef khronos_int16_t GLshort;
typedef khronos_uint16_t GLushort;
typedef khronos_int32_t GLfixed;
typedef khronos_intptr_t GLintptr;
typedef khronos_intptr_t GLsizeiptr;
typedef char GLchar;
typedef khronos_int64_t GLint64;
typedef khronos_uint64_t GLuint64;
typedef struct __GLsync *GLsync;
typedef void GLvoid;

#endif
