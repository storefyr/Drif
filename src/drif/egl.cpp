// Drif: EGL del 1 — Wayland-glue via dlopen (libwayland-client), så biblioteket
// ikke har nogen link-afhængighed; surfaceless virker uden wayland overhovedet.
#include "state.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cerrno>
#include <dlfcn.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

namespace drif {

std::recursive_mutex &drifMutex();
void setError(GLenum e);

namespace wl {

// ---- minimal wayland-klient via dlopen ----
struct Iface { uint32_t dummy[8]; }; // wl_interface er opaque for os

extern "C" {
typedef void *(*wl_proxy_marshal_t)(void *proxy, uint32_t opcode, ...);
typedef void *(*wl_proxy_marshal_ctor_t)(void *proxy, uint32_t opcode, const void *interface, ...);
typedef void *(*wl_proxy_marshal_ctor_ver_t)(void *proxy, uint32_t opcode, const void *interface,
                                             uint32_t version, ...);
typedef int (*wl_proxy_add_listener_t)(void *proxy, void (**implementation)(void), void *data);
typedef void (*wl_proxy_destroy_t)(void *proxy);
typedef uint32_t (*wl_proxy_get_version_t)(void *proxy);
}

struct Lib {
    bool ok = false;
    void *handle = nullptr;
    void *(*display_connect)(const char *name) = nullptr;
    int (*display_disconnect)(void *d) = nullptr;
    int (*display_roundtrip)(void *d) = nullptr;
    int (*display_flush)(void *d) = nullptr;
    wl_proxy_marshal_ctor_t marshal_ctor = nullptr;
    wl_proxy_marshal_ctor_ver_t marshal_ctor_ver = nullptr;
    wl_proxy_marshal_t marshal = nullptr;
    wl_proxy_add_listener_t proxy_add_listener = nullptr;
    wl_proxy_destroy_t proxy_destroy = nullptr;
    wl_proxy_get_version_t proxy_get_version = nullptr;
    const void *iface_registry = nullptr;
    const void *iface_compositor = nullptr;
    const void *iface_shm = nullptr;
    const void *iface_surface = nullptr;
    const void *iface_shm_pool = nullptr;
    const void *iface_buffer = nullptr;
    const void *iface_callback = nullptr;
    void *(*shm_buffer_get)(void *buffer) = nullptr;
    int (*shm_buffer_get_width)(void *sb) = nullptr;
    int (*shm_buffer_get_height)(void *sb) = nullptr;
    int (*shm_buffer_get_stride)(void *sb) = nullptr;
    int (*shm_buffer_get_format)(void *sb) = nullptr;
    void *(*shm_buffer_get_data)(void *sb) = nullptr;
    void (*shm_buffer_destroy)(void *sb) = nullptr;
};

inline Lib &lib() {
    static Lib l;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        l.handle = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!l.handle) l.handle = dlopen("libwayland-client.so", RTLD_NOW | RTLD_LOCAL);
        if (!l.handle) return l;
        auto sym = [&](const char *n) { return dlsym(l.handle, n); };
        l.display_connect = (decltype(l.display_connect))sym("wl_display_connect");
        l.display_disconnect = (decltype(l.display_disconnect))sym("wl_display_disconnect");
        l.display_roundtrip = (decltype(l.display_roundtrip))sym("wl_display_roundtrip");
        l.display_flush = (decltype(l.display_flush))sym("wl_display_flush");
        l.marshal_ctor = (decltype(l.marshal_ctor))sym("wl_proxy_marshal_constructor");
        l.marshal_ctor_ver = (decltype(l.marshal_ctor_ver))sym("wl_proxy_marshal_constructor_versioned");
        l.marshal = (decltype(l.marshal))sym("wl_proxy_marshal");
        l.proxy_add_listener = (decltype(l.proxy_add_listener))sym("wl_proxy_add_listener");
        l.proxy_destroy = (decltype(l.proxy_destroy))sym("wl_proxy_destroy");
        l.proxy_get_version = (decltype(l.proxy_get_version))sym("wl_proxy_get_version");
        l.iface_registry = sym("wl_registry_interface");
        l.iface_compositor = sym("wl_compositor_interface");
        l.iface_shm = sym("wl_shm_interface");
        l.iface_surface = sym("wl_surface_interface");
        l.iface_shm_pool = sym("wl_shm_pool_interface");
        l.iface_buffer = sym("wl_buffer_interface");
        l.iface_callback = sym("wl_callback_interface");
        l.shm_buffer_get = (decltype(l.shm_buffer_get))sym("wl_shm_buffer_get");
        l.shm_buffer_get_width = (decltype(l.shm_buffer_get_width))sym("wl_shm_buffer_get_width");
        l.shm_buffer_get_height = (decltype(l.shm_buffer_get_height))sym("wl_shm_buffer_get_height");
        l.shm_buffer_get_stride = (decltype(l.shm_buffer_get_stride))sym("wl_shm_buffer_get_stride");
        l.shm_buffer_get_format = (decltype(l.shm_buffer_get_format))sym("wl_shm_buffer_get_format");
        l.shm_buffer_get_data = (decltype(l.shm_buffer_get_data))sym("wl_shm_buffer_get_data");
        l.shm_buffer_destroy = (decltype(l.shm_buffer_destroy))sym("wl_shm_buffer_destroy");
        l.ok = l.display_connect && l.marshal_ctor && l.marshal && l.proxy_add_listener &&
               l.iface_registry && l.iface_compositor && l.iface_shm && l.iface_surface &&
               l.iface_shm_pool && l.iface_buffer && l.shm_buffer_get && l.shm_buffer_get_data;
    }
    return l;
}

// request-opcodes
enum {
    WL_DISPLAY_GET_REGISTRY = 1,
    WL_DISPLAY_SYNC = 2,
    WL_REGISTRY_BIND = 0,
    WL_COMPOSITOR_CREATE_SURFACE = 0,
    WL_SHM_CREATE_POOL = 0,
    WL_SHM_POOL_CREATE_BUFFER = 0,
    WL_SHM_POOL_DESTROY = 1,
    WL_SURFACE_DESTROY = 0,
    WL_SURFACE_ATTACH = 1,
    WL_SURFACE_DAMAGE = 2,
    WL_SURFACE_FRAME = 3,
    WL_SURFACE_COMMIT = 6,
    WL_BUFFER_DESTROY = 0,
};

enum { WL_SHM_FORMAT_ARGB8888 = 0, WL_SHM_FORMAT_XRGB8888 = 1 };

struct RegistryGlobals {
    void *compositor = nullptr;
    void *shm = nullptr;
};

static void registryGlobal(void *data, void *registry, uint32_t name, const char *interface, uint32_t version) {
    RegistryGlobals *g = (RegistryGlobals *)data;
    Lib &l = lib();
    if (std::strcmp(interface, "wl_compositor") == 0 && !g->compositor) {
        g->compositor = l.marshal_ctor_ver(registry, WL_REGISTRY_BIND, l.iface_compositor,
                                           version < 4 ? version : 4, name);
    } else if (std::strcmp(interface, "wl_shm") == 0 && !g->shm) {
        g->shm = l.marshal_ctor_ver(registry, WL_REGISTRY_BIND, l.iface_shm, 1, name);
    }
}
static void registryGlobalRemove(void *, void *, uint32_t) {}

// wl_egl_window-layout (stabilt i alle libwayland-egl-versioner: surface, width, height, ...)
struct WlEglWindowLike {
    void *surface;
    int width;
    int height;
};

inline int createShmFd(size_t size) {
    int fd = (int)syscall(SYS_memfd_create, "drif-shm", 0);
    if (fd < 0) {
        char path[] = "/tmp/drif-shm-XXXXXX";
        fd = mkstemp(path);
        if (fd >= 0) unlink(path);
    }
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

} // namespace wl

} // namespace drif

// Drif: EGL del 2 — displays (wayland/surfaceless), configs, contexts, surfaces,
// present via wl_shm, EGLImages (wl_buffer), sync-objekter og alle drif_egl*.
#include "state.hpp"
#include "core_api.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sys/mman.h>
#include <unordered_map>
#include <vector>

namespace drif {

std::recursive_mutex &drifMutex();
void setError(GLenum e);


#define DRIF_LOCK() std::lock_guard<std::recursive_mutex> drifLock_(drifMutex())

struct Display {
    bool wayland = false;
    bool initialized = false;
    void *wlDisplay = nullptr;
    void *compositor = nullptr;
    void *shm = nullptr;
    int swapInterval = 1;
    EGLenum boundAPI = EGL_OPENGL_ES_API;
};

struct Surface {
    Display *dpy = nullptr;
    bool isWindow = false;
    int w = 0, h = 0;
    std::vector<uint8_t> color; // RGBA8, række 0 = bund
    std::vector<float> depth;
    // wayland window-state
    void *win = nullptr;      // wl_egl_window*
    void *wlSurface = nullptr;
    void *pool = nullptr;
    void *buffers[2] = {nullptr, nullptr};
    bool busy[2] = {false, false};
    int back = 0;
    int fd = -1;
    uint8_t *map = nullptr;
    size_t mapSize = 0;
};

struct Ctx {
    Display *dpy = nullptr;
    int version = 2;
};

struct SyncObj {
    bool signaled = true;
};

struct ImageObj {
    void *wlBuffer = nullptr;
    int w = 0, h = 0, stride = 0, format = 0;
    void *data = nullptr;
};

struct Cfg {
    int id, r, g, b, a, depth, stencil;
    uint32_t surfType;
};

const Cfg kConfigs[] = {
    {1, 8, 8, 8, 8, 24, 8, EGL_WINDOW_BIT | EGL_PBUFFER_BIT},
    {2, 8, 8, 8, 8, 24, 0, EGL_PBUFFER_BIT},
    {3, 8, 8, 8, 8, 16, 0, EGL_WINDOW_BIT | EGL_PBUFFER_BIT},
    {4, 8, 8, 8, 0, 24, 0, EGL_PBUFFER_BIT},
    {5, 8, 8, 8, 8, 0, 0, EGL_WINDOW_BIT | EGL_PBUFFER_BIT},
};
const int kNumConfigs = (int)(sizeof(kConfigs) / sizeof(kConfigs[0]));



inline EGLConfig cfgHandle(int i) { return (EGLConfig)(intptr_t)(i + 1); }
inline int cfgIndex(EGLConfig c) { return (int)(intptr_t)c - 1; }

std::unordered_map<void *, Display *> &displays() {
    static std::unordered_map<void *, Display *> m;
    return m;
}

thread_local Ctx *tlsCtx = nullptr;
thread_local Display *tlsDpy = nullptr;
thread_local Surface *tlsDraw = nullptr;
thread_local Surface *tlsRead = nullptr;

Display *getDisplay(EGLDisplay d) {
    if (d == EGL_NO_DISPLAY) return nullptr;
    return (Display *)d;
}

void ensureBacking(Surface *s) {
    size_t need = (size_t)s->w * s->h * 4;
    if (s->color.size() != need) s->color.assign(need, 0);
    if (s->depth.size() != (size_t)s->w * s->h) s->depth.assign((size_t)s->w * s->h, 1.0f);
}

void releaseWl(Surface *s) {
    wl::Lib &l = wl::lib();
    if (s->buffers[0] && l.proxy_destroy) {
        l.marshal(s->buffers[0], wl::WL_BUFFER_DESTROY);
        l.marshal(s->buffers[1], wl::WL_BUFFER_DESTROY);
    }
    if (s->pool && l.marshal) l.marshal(s->pool, wl::WL_SHM_POOL_DESTROY);
    s->buffers[0] = s->buffers[1] = nullptr;
    s->pool = nullptr;
    s->busy[0] = s->busy[1] = false;
    if (s->map) munmap(s->map, s->mapSize);
    s->map = nullptr;
    s->mapSize = 0;
    if (s->fd >= 0) close(s->fd);
    s->fd = -1;
}

void bufferReleaseCb(void *data, void *buffer) {
    Surface *s = (Surface *)data;
    if (buffer == s->buffers[0]) s->busy[0] = false;
    if (buffer == s->buffers[1]) s->busy[1] = false;
}

bool ensureWlPool(Surface *s) {
    wl::Lib &l = wl::lib();
    if (!l.ok || !s->dpy->shm) return false;
    wl::WlEglWindowLike *win = (wl::WlEglWindowLike *)s->win;
    int w = win->width, h = win->height;
    if (w <= 0 || h <= 0) return false;
    if (s->pool && s->w == w && s->h == h) return true;
    releaseWl(s);
    s->w = w;
    s->h = h;
    ensureBacking(s);
    size_t size = (size_t)w * h * 4 * 2;
    s->fd = wl::createShmFd(size);
    if (s->fd < 0) return false;
    s->map = (uint8_t *)mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, 0);
    if (s->map == MAP_FAILED) {
        s->map = nullptr;
        close(s->fd);
        s->fd = -1;
        return false;
    }
    s->mapSize = size;
    s->pool = l.marshal_ctor_ver(s->dpy->shm, wl::WL_SHM_CREATE_POOL, l.iface_shm_pool, 1, s->fd, (int32_t)size);
    if (!s->pool) return false;
    void (*listener[1])(void) = {(void (*)(void))bufferReleaseCb};
    for (int i = 0; i < 2; ++i) {
        s->buffers[i] = l.marshal_ctor_ver(s->pool, wl::WL_SHM_POOL_CREATE_BUFFER, l.iface_buffer, 1,
                                           (int32_t)(i * w * h * 4), (int32_t)w, (int32_t)h,
                                           (int32_t)(w * 4), (uint32_t)wl::WL_SHM_FORMAT_XRGB8888);
        if (!s->buffers[i]) return false;
        l.proxy_add_listener(s->buffers[i], listener, s);
    }
    return true;
}

bool present(Surface *s) {
    wl::Lib &l = wl::lib();
    if (!l.ok || !s->isWindow || !s->wlSurface) return true; // pbuffer: intet at præsentere
    if (!ensureWlPool(s)) return false;
    int back = s->back;
    if (s->busy[back]) {
        // vent på release
        if (l.display_roundtrip) l.display_roundtrip(s->dpy->wlDisplay);
        if (s->busy[back]) back = 1 - back;
        if (s->busy[back]) return false;
    }
    int w = s->w, h = s->h;
    uint8_t *dst = s->map + (size_t)back * w * h * 4;
    // kopier med lodret flip (wl_shm er top-ned, vores buffer er bund-op)
    for (int y = 0; y < h; ++y) {
        const uint8_t *src = &s->color[(size_t)y * w * 4];
        uint8_t *drow = dst + (size_t)(h - 1 - y) * w * 4;
        for (int x = 0; x < w; ++x) {
            drow[x * 4 + 0] = src[x * 4 + 2]; // B
            drow[x * 4 + 1] = src[x * 4 + 1]; // G
            drow[x * 4 + 2] = src[x * 4 + 0]; // R
            drow[x * 4 + 3] = 255;             // X
        }
    }
    l.marshal(s->wlSurface, wl::WL_SURFACE_ATTACH, s->buffers[back], 0, 0);
    l.marshal(s->wlSurface, wl::WL_SURFACE_DAMAGE, 0, 0, w, h);
    l.marshal(s->wlSurface, wl::WL_SURFACE_COMMIT);
    if (l.display_flush) l.display_flush(s->dpy->wlDisplay);
    s->busy[back] = true;
    s->back = 1 - back;
    return true;
}

struct RegistryGlobals {
    void *compositor = nullptr;
    void *shm = nullptr;
};

void registryGlobal(void *data, void *registry, uint32_t name, const char *interface, uint32_t version) {
    RegistryGlobals *g = (RegistryGlobals *)data;
    wl::Lib &l = wl::lib();
    if (std::strcmp(interface, "wl_compositor") == 0 && !g->compositor)
        g->compositor = l.marshal_ctor_ver(registry, wl::WL_REGISTRY_BIND, l.iface_compositor,
                                           version < 4 ? version : 4, name);
    else if (std::strcmp(interface, "wl_shm") == 0 && !g->shm)
        g->shm = l.marshal_ctor_ver(registry, wl::WL_REGISTRY_BIND, l.iface_shm, 1, name);
}
void registryGlobalRemove(void *, void *, uint32_t) {}

bool initWaylandDisplay(Display *d) {
    wl::Lib &l = wl::lib();
    if (!l.ok) return false;
    void (*listener[2])(void) = {(void (*)(void))registryGlobal, (void (*)(void))registryGlobalRemove};
    RegistryGlobals g;
    void *registry = l.marshal_ctor(d->wlDisplay, wl::WL_DISPLAY_GET_REGISTRY, l.iface_registry, listener);
    if (!registry) return false;
    l.proxy_add_listener(registry, listener, &g);
    if (l.display_roundtrip) l.display_roundtrip(d->wlDisplay);
    d->compositor = g.compositor;
    d->shm = g.shm;
    return d->compositor != nullptr && d->shm != nullptr;
}

Display *makeDisplay(bool wayland, void *native) {
    Display *d = new Display();
    d->wayland = wayland;
    d->wlDisplay = native;
    displays()[wayland ? native : (void *)d] = d;
    return d;
}

// ---------------- mål fra GL-laget ----------------
Target surfaceTargetOf(Surface *s) {
    if (!s) return Target{};
    ensureBacking(s);
    Target t;
    t.w = s->w;
    t.h = s->h;
    t.color = s->color.data();
    t.depth = s->depth.data();
    t.hasDepth = true;
    return t;
}

// ---------------- EGLImages ----------------
bool imageToTexture2D(void *image, TextureObj *tex) {
    ImageObj *im = (ImageObj *)image;
    if (!im || !im->data || im->w <= 0 || im->h <= 0) return false;
    if ((GLsizei)tex->levels.size() < 1) tex->levels.resize(1);
    TexLevel &lv = tex->levels[0];
    lv.w = im->w;
    lv.h = im->h;
    lv.rgba.assign((size_t)im->w * im->h * 4, 0);
    const uint8_t *src = (const uint8_t *)im->data;
    bool hasAlpha = im->format == wl::WL_SHM_FORMAT_ARGB8888;
    for (int i = 0; i < im->w * im->h; ++i) {
        const uint8_t *s = src + (size_t)i * 4; // BGRA/XRGB little-endian
        uint8_t *d = &lv.rgba[(size_t)i * 4];
        d[0] = s[2];
        d[1] = s[1];
        d[2] = s[0];
        d[3] = hasAlpha ? s[3] : 255;
    }
    tex->hasLevel0 = true;
    tex->minFilter = GL_NEAREST;
    tex->magFilter = GL_NEAREST;
    tex->wrapS = tex->wrapT = GL_CLAMP_TO_EDGE;
    return true;
}

bool imageToRenderbuffer(void *image, RenderbufferObj *rb) {
    ImageObj *im = (ImageObj *)image;
    if (!im || !im->data || im->w <= 0 || im->h <= 0) return false;
    rb->w = im->w;
    rb->h = im->h;
    rb->isDepth = false;
    rb->color.assign((size_t)im->w * im->h * 4, 0);
    bool hasAlpha = im->format == wl::WL_SHM_FORMAT_ARGB8888;
    const uint8_t *src = (const uint8_t *)im->data;
    for (int i = 0; i < im->w * im->h; ++i) {
        const uint8_t *s = src + (size_t)i * 4;
        uint8_t *d = &rb->color[(size_t)i * 4];
        d[0] = s[2];
        d[1] = s[1];
        d[2] = s[0];
        d[3] = hasAlpha ? s[3] : 255;
    }
    return true;
}

} // namespace drif

// Drif: EGL del 3 — alle drif_egl*-entry points (typerne Display/Surface/Ctx
// kommer fra den tidligere del af samme TU).
#include "state.hpp"
#include "core_api.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace drif {
namespace eglq {

thread_local EGLint err = EGL_SUCCESS;
inline void setE(EGLint e) {
    if (err == EGL_SUCCESS) err = e;
}

EGLDisplay lookupOrCreate(void *key, bool wayland, void *wlDisplay) {
    auto &m = displays();
    auto it = m.find(key);
    if (it != m.end()) return (EGLDisplay)it->second;
    Display *d = new Display();
    d->wayland = wayland;
    d->wlDisplay = wlDisplay;
    m[key] = d;
    return (EGLDisplay)d;
}

} // namespace eglq

} // namespace drif

using namespace drif;

// ============================ entry points ============================

EGLDisplay drif_eglGetDisplay(EGLNativeDisplayType display_id) {
    DRIF_LOCK();
    wl::Lib &l = wl::lib();
    void *wd = nullptr;
    bool wayland = false;
    if (display_id == EGL_DEFAULT_DISPLAY) {
        if (l.ok && l.display_connect) wd = l.display_connect(nullptr);
        wayland = wd != nullptr;
    } else {
        wd = (void *)display_id;
        wayland = true;
    }
    static char surfacelessKey;
    return eglq::lookupOrCreate(wayland ? wd : (void *)&surfacelessKey, wayland, wd);
}

EGLDisplay drif_eglGetPlatformDisplay(EGLenum platform, void *native_display, const EGLAttrib *) {
    DRIF_LOCK();
    wl::Lib &l = wl::lib();
    static char surfacelessKey;
    if (platform == EGL_PLATFORM_WAYLAND_KHR) {
        void *wd = native_display;
        if (!wd && l.ok && l.display_connect) wd = l.display_connect(nullptr);
        if (!wd) {
            eglq::setE(EGL_BAD_PARAMETER);
            return EGL_NO_DISPLAY;
        }
        return eglq::lookupOrCreate(wd, true, wd);
    }
    if (platform == EGL_PLATFORM_SURFACELESS_MESA) {
        return eglq::lookupOrCreate((void *)&surfacelessKey, false, nullptr);
    }
    eglq::setE(EGL_BAD_PARAMETER);
    return EGL_NO_DISPLAY;
}

EGLDisplay drif_eglGetPlatformDisplayEXT(EGLenum platform, void *native_display, const EGLint *attribs) {
    DRIF_LOCK();
    return drif_eglGetPlatformDisplay(platform, native_display, (const EGLAttrib *)attribs);
}

EGLBoolean drif_eglInitialize(EGLDisplay dpy, EGLint *major, EGLint *minor) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d) {
        eglq::setE(EGL_BAD_DISPLAY);
        return EGL_FALSE;
    }
    if (d->wayland && !d->compositor) {
        if (!initWaylandDisplay(d)) {
            eglq::setE(EGL_NOT_INITIALIZED);
            return EGL_FALSE;
        }
    }
    d->initialized = true;
    if (major) *major = 1;
    if (minor) *minor = 5;
    tlsDpy = d;
    return EGL_TRUE;
}

EGLBoolean drif_eglTerminate(EGLDisplay dpy) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d) {
        eglq::setE(EGL_BAD_DISPLAY);
        return EGL_FALSE;
    }
    d->initialized = false;
    return EGL_TRUE;
}

const char *drif_eglQueryString(EGLDisplay dpy, EGLint name) {
    DRIF_LOCK();
    static const char *clientApis = "OpenGL ES";
    static const char *clientExt =
        "EGL_EXT_platform_base EGL_KHR_platform_wayland EGL_MESA_platform_surfaceless "
        "EGL_KHR_surfaceless_context EGL_KHR_image_base EGL_KHR_fence_sync EGL_KHR_wait_sync "
        "EGL_KHR_swap_buffers_with_damage EGL_EXT_client_extensions";
    static const char *vendor = "Drif";
    static const char *version = "EGL 1.5 Drif 0.1.0";
    static const char *ext =
        "EGL_EXT_platform_base EGL_KHR_platform_wayland EGL_MESA_platform_surfaceless "
        "EGL_KHR_surfaceless_context EGL_KHR_image EGL_KHR_image_base EGL_KHR_gl_texture_2D_image "
        "EGL_KHR_fence_sync EGL_KHR_wait_sync EGL_KHR_swap_buffers_with_damage EGL_KHR_create_context";
    if (dpy == EGL_NO_DISPLAY) {
        if (name == EGL_CLIENT_APIS) return clientApis;
        if (name == EGL_EXTENSIONS) return clientExt;
        eglq::setE(EGL_BAD_DISPLAY);
        return nullptr;
    }
    Display *d = (Display *)dpy;
    if (!d || !d->initialized) {
        eglq::setE(EGL_NOT_INITIALIZED);
        return nullptr;
    }
    switch (name) {
    case EGL_VENDOR: return vendor;
    case EGL_VERSION: return version;
    case EGL_CLIENT_APIS: return clientApis;
    case EGL_EXTENSIONS: return ext;
    default:
        eglq::setE(EGL_BAD_PARAMETER);
        return nullptr;
    }
}

EGLBoolean drif_eglGetConfigs(EGLDisplay dpy, EGLConfig *configs, EGLint config_size, EGLint *num_config) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !d->initialized) {
        eglq::setE(EGL_NOT_INITIALIZED);
        return EGL_FALSE;
    }
    if (num_config) *num_config = kNumConfigs;
    if (configs)
        for (int i = 0; i < kNumConfigs && i < config_size; ++i) configs[i] = cfgHandle(i);
    return EGL_TRUE;
}

EGLBoolean drif_eglChooseConfig(EGLDisplay dpy, const EGLint *attrib_list, EGLConfig *configs,
                                EGLint config_size, EGLint *num_config) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !d->initialized) {
        eglq::setE(EGL_NOT_INITIALIZED);
        return EGL_FALSE;
    }
    uint32_t surfMask = EGL_WINDOW_BIT | EGL_PBUFFER_BIT;
    uint32_t rendMask = EGL_OPENGL_ES2_BIT;
    int minR = 0, minG = 0, minB = 0, minA = 0, minDepth = 0, minStencil = 0, minBuf = 0;
    bool wantConfigId = false;
    int configId = 0;
    if (attrib_list) {
        for (const EGLint *a = attrib_list; *a != EGL_NONE; a += 2) {
            switch (a[0]) {
            case EGL_SURFACE_TYPE: surfMask = (uint32_t)a[1]; break;
            case EGL_RENDERABLE_TYPE: rendMask = (uint32_t)a[1]; break;
            case EGL_RED_SIZE: minR = a[1]; break;
            case EGL_GREEN_SIZE: minG = a[1]; break;
            case EGL_BLUE_SIZE: minB = a[1]; break;
            case EGL_ALPHA_SIZE: minA = a[1]; break;
            case EGL_DEPTH_SIZE: minDepth = a[1]; break;
            case EGL_STENCIL_SIZE: minStencil = a[1]; break;
            case EGL_BUFFER_SIZE: minBuf = a[1]; break;
            case EGL_CONFIG_ID: wantConfigId = true; configId = a[1]; break;
            default: break;
            }
        }
    }
    std::vector<int> matched;
    for (int i = 0; i < kNumConfigs; ++i) {
        const Cfg &c = kConfigs[i];
        if ((c.surfType & surfMask) == 0) continue;
        if (!(rendMask & EGL_OPENGL_ES2_BIT)) continue;
        if (c.r < minR || c.g < minG || c.b < minB || c.a < minA) continue;
        if (c.depth < minDepth || c.stencil < minStencil) continue;
        if (c.r + c.g + c.b + c.a < minBuf) continue;
        if (wantConfigId && c.id != configId) continue;
        matched.push_back(i);
    }
    std::stable_sort(matched.begin(), matched.end(), [](int a, int b) {
        const Cfg &x = kConfigs[a], &y = kConfigs[b];
        int sx = x.r + x.g + x.b + x.a, sy = y.r + y.g + y.b + y.a;
        if (sx != sy) return sx < sy;
        return x.id < y.id;
    });
    if (num_config) *num_config = (EGLint)matched.size();
    if (configs)
        for (size_t i = 0; i < matched.size() && (int)i < config_size; ++i) configs[i] = cfgHandle(matched[i]);
    return EGL_TRUE;
}

EGLBoolean drif_eglGetConfigAttrib(EGLDisplay dpy, EGLConfig config, EGLint attribute, EGLint *value) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    int i = cfgIndex(config);
    if (!d || !d->initialized || i < 0 || i >= kNumConfigs || !value) {
        eglq::setE(EGL_BAD_CONFIG);
        return EGL_FALSE;
    }
    const Cfg &c = kConfigs[i];
    switch (attribute) {
    case EGL_BUFFER_SIZE: *value = c.r + c.g + c.b + c.a; break;
    case EGL_RED_SIZE: *value = c.r; break;
    case EGL_GREEN_SIZE: *value = c.g; break;
    case EGL_BLUE_SIZE: *value = c.b; break;
    case EGL_ALPHA_SIZE: *value = c.a; break;
    case EGL_DEPTH_SIZE: *value = c.depth; break;
    case EGL_STENCIL_SIZE: *value = c.stencil; break;
    case EGL_SURFACE_TYPE: *value = (EGLint)c.surfType; break;
    case EGL_RENDERABLE_TYPE: *value = EGL_OPENGL_ES2_BIT; break;
    case EGL_CONFIG_ID: *value = c.id; break;
    case EGL_SAMPLES: *value = 0; break;
    case EGL_SAMPLE_BUFFERS: *value = 0; break;
    case EGL_MIN_SWAP_INTERVAL: *value = 1; break;
    case EGL_MAX_SWAP_INTERVAL: *value = 10; break;
    case EGL_NATIVE_RENDERABLE: *value = EGL_TRUE; break;
    case EGL_LEVEL: *value = 0; break;
    case EGL_CONFIG_CAVEAT: *value = EGL_NONE; break;
    case EGL_MAX_PBUFFER_WIDTH: *value = 4096; break;
    case EGL_MAX_PBUFFER_HEIGHT: *value = 4096; break;
    case EGL_MAX_PBUFFER_PIXELS: *value = 4096 * 4096; break;
    default:
        eglq::setE(EGL_BAD_ATTRIBUTE);
        return EGL_FALSE;
    }
    return EGL_TRUE;
}

EGLSurface drif_eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config, EGLNativeWindowType win,
                                       const EGLint *) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    int ci = cfgIndex(config);
    if (!d || !d->initialized || !d->wayland) {
        eglq::setE(EGL_BAD_DISPLAY);
        return EGL_NO_SURFACE;
    }
    if (ci < 0 || ci >= kNumConfigs || !(kConfigs[ci].surfType & EGL_WINDOW_BIT)) {
        eglq::setE(EGL_BAD_MATCH);
        return EGL_NO_SURFACE;
    }
    if (!win) {
        eglq::setE(EGL_BAD_NATIVE_WINDOW);
        return EGL_NO_SURFACE;
    }
    wl::WlEglWindowLike *w = (wl::WlEglWindowLike *)win;
    if (w->width <= 0 || w->height <= 0) {
        eglq::setE(EGL_BAD_NATIVE_WINDOW);
        return EGL_NO_SURFACE;
    }
    Surface *s = new Surface();
    s->dpy = d;
    s->isWindow = true;
    s->w = w->width;
    s->h = w->height;
    s->win = win;
    s->wlSurface = w->surface;
    ensureBacking(s);
    return (EGLSurface)s;
}

EGLSurface drif_eglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint *attrib_list) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    int ci = cfgIndex(config);
    if (!d || !d->initialized) {
        eglq::setE(EGL_BAD_DISPLAY);
        return EGL_NO_SURFACE;
    }
    if (ci < 0 || ci >= kNumConfigs || !(kConfigs[ci].surfType & EGL_PBUFFER_BIT)) {
        eglq::setE(EGL_BAD_MATCH);
        return EGL_NO_SURFACE;
    }
    int w = 0, h = 0;
    if (attrib_list)
        for (const EGLint *a = attrib_list; *a != EGL_NONE; a += 2) {
            if (a[0] == EGL_WIDTH) w = a[1];
            if (a[0] == EGL_HEIGHT) h = a[1];
        }
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) {
        eglq::setE(EGL_BAD_ATTRIBUTE);
        return EGL_NO_SURFACE;
    }
    Surface *s = new Surface();
    s->dpy = d;
    s->isWindow = false;
    s->w = w;
    s->h = h;
    ensureBacking(s);
    return (EGLSurface)s;
}

EGLSurface drif_eglCreatePixmapSurface(EGLDisplay, EGLConfig, EGLNativePixmapType, const EGLint *) {
    DRIF_LOCK();
    eglq::setE(EGL_BAD_MATCH);
    return EGL_NO_SURFACE;
}

EGLSurface drif_eglCreatePbufferFromClientBuffer(EGLDisplay dpy, EGLenum buftype, EGLClientBuffer buffer,
                                                 EGLConfig config, const EGLint *) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    int ci = cfgIndex(config);
    if (!d || !d->initialized || ci < 0 || ci >= kNumConfigs || !(kConfigs[ci].surfType & EGL_PBUFFER_BIT)) {
        eglq::setE(EGL_BAD_MATCH);
        return EGL_NO_SURFACE;
    }
    if (buftype != EGL_WAYLAND_BUFFER_WL || !buffer) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_NO_SURFACE;
    }
    wl::Lib &l = wl::lib();
    if (!l.ok || !l.shm_buffer_get) {
        eglq::setE(EGL_BAD_ALLOC);
        return EGL_NO_SURFACE;
    }
    void *sb = l.shm_buffer_get(buffer);
    if (!sb) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_NO_SURFACE;
    }
    int w = l.shm_buffer_get_width(sb), h = l.shm_buffer_get_height(sb);
    if (w <= 0 || h <= 0) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_NO_SURFACE;
    }
    Surface *s = new Surface();
    s->dpy = d;
    s->isWindow = false;
    s->w = w;
    s->h = h;
    ensureBacking(s);
    return (EGLSurface)s;
}

EGLBoolean drif_eglDestroySurface(EGLDisplay dpy, EGLSurface surface) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    Surface *s = (Surface *)surface;
    if (!d || !s || s->dpy != d) {
        eglq::setE(EGL_BAD_SURFACE);
        return EGL_FALSE;
    }
    if (tlsDraw == s) tlsDraw = nullptr;
    if (tlsRead == s) tlsRead = nullptr;
    if (G().drawSurface == s) G().drawSurface = nullptr;
    if (G().readSurface == s) G().readSurface = nullptr;
    releaseWl(s);
    delete s;
    return EGL_TRUE;
}

EGLBoolean drif_eglQuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint *value) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    Surface *s = (Surface *)surface;
    if (!d || !s || s->dpy != d || !value) {
        eglq::setE(EGL_BAD_SURFACE);
        return EGL_FALSE;
    }
    switch (attribute) {
    case EGL_WIDTH:
        *value = s->isWindow && s->win ? ((wl::WlEglWindowLike *)s->win)->width : s->w;
        break;
    case EGL_HEIGHT:
        *value = s->isWindow && s->win ? ((wl::WlEglWindowLike *)s->win)->height : s->h;
        break;
    case EGL_RENDER_BUFFER: *value = EGL_BACK_BUFFER; break;
    case EGL_SWAP_BEHAVIOR: *value = EGL_BUFFER_DESTROYED; break;
    case EGL_TEXTURE_FORMAT: *value = EGL_NO_TEXTURE; break;
    case EGL_TEXTURE_TARGET: *value = EGL_NO_TEXTURE; break;
    case EGL_MIPMAP_TEXTURE: *value = EGL_FALSE; break;
    case EGL_MULTISAMPLE_RESOLVE: *value = EGL_MULTISAMPLE_RESOLVE_BOX_BIT; break;
    default:
        eglq::setE(EGL_BAD_ATTRIBUTE);
        return EGL_FALSE;
    }
    return EGL_TRUE;
}

EGLBoolean drif_eglSurfaceAttrib(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    Surface *s = (Surface *)surface;
    if (!d || !s || s->dpy != d) {
        eglq::setE(EGL_BAD_SURFACE);
        return EGL_FALSE;
    }
    if (attribute != EGL_RENDER_BUFFER && attribute != EGL_SWAP_BEHAVIOR && attribute != EGL_MULTISAMPLE_RESOLVE) {
        eglq::setE(EGL_BAD_ATTRIBUTE);
        return EGL_FALSE;
    }
    return EGL_TRUE;
}

EGLBoolean drif_eglBindTexImage(EGLDisplay, EGLSurface, EGLint) {
    DRIF_LOCK();
    eglq::setE(EGL_BAD_MATCH);
    return EGL_FALSE;
}
EGLBoolean drif_eglReleaseTexImage(EGLDisplay, EGLSurface, EGLint) {
    DRIF_LOCK();
    eglq::setE(EGL_BAD_MATCH);
    return EGL_FALSE;
}

EGLContext drif_eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext, const EGLint *attrib_list) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    int ci = cfgIndex(config);
    if (!d || !d->initialized || ci < 0 || ci >= kNumConfigs) {
        eglq::setE(EGL_BAD_CONFIG);
        return EGL_NO_CONTEXT;
    }
    int version = 2;
    if (attrib_list)
        for (const EGLint *a = attrib_list; *a != EGL_NONE; a += 2)
            if (a[0] == EGL_CONTEXT_CLIENT_VERSION) version = a[1];
    if (version != 2 && version != 3) {
        eglq::setE(EGL_BAD_ATTRIBUTE);
        return EGL_NO_CONTEXT;
    }
    Ctx *c = new Ctx();
    c->dpy = d;
    c->version = 2; // Drif kører GLES2-pipeline også for version 3
    return (EGLContext)c;
}

EGLBoolean drif_eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    Ctx *c = (Ctx *)ctx;
    if (!d || !c || c->dpy != d) {
        eglq::setE(EGL_BAD_CONTEXT);
        return EGL_FALSE;
    }
    if (tlsCtx == c) {
        tlsCtx = nullptr;
        tlsDraw = nullptr;
        tlsRead = nullptr;
        G().hasContext = false;
        G().drawSurface = nullptr;
        G().readSurface = nullptr;
    }
    delete c;
    return EGL_TRUE;
}

EGLBoolean drif_eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d) {
        eglq::setE(EGL_BAD_DISPLAY);
        return EGL_FALSE;
    }
    if (!ctx && !draw && !read) {
        tlsCtx = nullptr;
        tlsDraw = nullptr;
        tlsRead = nullptr;
        tlsDpy = d;
        G().hasContext = false;
        G().drawSurface = nullptr;
        G().readSurface = nullptr;
        return EGL_TRUE;
    }
    if (!d->initialized) {
        eglq::setE(EGL_NOT_INITIALIZED);
        return EGL_FALSE;
    }
    Ctx *c = (Ctx *)ctx;
    Surface *sd = (Surface *)draw;
    Surface *sr = (Surface *)read;
    if (c && (!d || c->dpy != d)) {
        eglq::setE(EGL_BAD_CONTEXT);
        return EGL_FALSE;
    }
    if ((sd && sd->dpy != d) || (sr && sr->dpy != d)) {
        eglq::setE(EGL_BAD_MATCH);
        return EGL_FALSE;
    }
    if (!c && (sd || sr)) {
        eglq::setE(EGL_BAD_MATCH);
        return EGL_FALSE;
    }
    tlsCtx = c;
    tlsDraw = sd;
    tlsRead = sr ? sr : sd;
    tlsDpy = d;
    G().hasContext = c != nullptr;
    G().drawSurface = sd;
    G().readSurface = sr ? sr : sd;
    if (sd) ensureBacking(sd);
    return EGL_TRUE;
}

EGLContext drif_eglGetCurrentContext(void) {
    DRIF_LOCK();
    return (EGLContext)tlsCtx;
}
EGLSurface drif_eglGetCurrentSurface(EGLint readdraw) {
    DRIF_LOCK();
    return (EGLSurface)(readdraw == 0x305A /*EGL_READ*/ ? tlsRead : tlsDraw);
}
EGLDisplay drif_eglGetCurrentDisplay(void) {
    DRIF_LOCK();
    return (EGLDisplay)tlsDpy;
}

EGLBoolean drif_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    Surface *s = (Surface *)surface;
    if (!d || !s || s->dpy != d) {
        eglq::setE(EGL_BAD_SURFACE);
        return EGL_FALSE;
    }
    if (!d->initialized) {
        eglq::setE(EGL_NOT_INITIALIZED);
        return EGL_FALSE;
    }
    return present(s) ? EGL_TRUE : EGL_FALSE;
}

EGLBoolean drif_eglSwapBuffersWithDamageKHR(EGLDisplay dpy, EGLSurface surface, const EGLint *, EGLint) {
    DRIF_LOCK();
    return drif_eglSwapBuffers(dpy, surface);
}

EGLBoolean drif_eglSwapInterval(EGLDisplay dpy, EGLint interval) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !d->initialized) {
        eglq::setE(EGL_NOT_INITIALIZED);
        return EGL_FALSE;
    }
    d->swapInterval = interval;
    return EGL_TRUE;
}

EGLBoolean drif_eglBindAPI(EGLenum api) {
    DRIF_LOCK();
    if (api != EGL_OPENGL_ES_API) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    return EGL_TRUE;
}
EGLenum drif_eglQueryAPI(void) {
    DRIF_LOCK();
    return EGL_OPENGL_ES_API;
}

EGLBoolean drif_eglWaitClient(void) {
    DRIF_LOCK();
    return EGL_TRUE;
}
EGLBoolean drif_eglWaitGL(void) {
    DRIF_LOCK();
    return EGL_TRUE;
}
EGLBoolean drif_eglWaitNative(EGLint) {
    DRIF_LOCK();
    return EGL_TRUE;
}
EGLBoolean drif_eglReleaseThread(void) {
    DRIF_LOCK();
    tlsCtx = nullptr;
    tlsDraw = nullptr;
    tlsRead = nullptr;
    tlsDpy = nullptr;
    return EGL_TRUE;
}

EGLint drif_eglGetError(void) {
    DRIF_LOCK();
    EGLint e = eglq::err;
    eglq::err = EGL_SUCCESS;
    return e;
}

__eglMustCastToProperFunctionPointerType drif_eglGetProcAddress(const char *procname) {
    DRIF_LOCK();
    if (!procname) return nullptr;
    static const std::unordered_map<std::string, uintptr_t> tab = [] {
        std::unordered_map<std::string, uintptr_t> m;
#define X(ret, name, params, args) m[#name] = (uintptr_t)&drif_##name;
#include <EGL/eglapi.inc>
#undef X
#define X(ret, name, params, args) m[#name] = (uintptr_t)&drif_##name;
#include <GLES2/gl2api.inc>
#undef X
        return m;
    }();
    auto it = tab.find(procname);
    if (it == tab.end()) return nullptr;
    return (__eglMustCastToProperFunctionPointerType)it->second;
}

EGLBoolean drif_eglQueryDevicesEXT(EGLint, void *, EGLint *num_devices) {
    DRIF_LOCK();
    if (num_devices) *num_devices = 0;
    return EGL_TRUE;
}

EGLBoolean drif_eglQueryDisplayAttribEXT(EGLDisplay, EGLint, EGLAttrib *) {
    DRIF_LOCK();
    eglq::setE(EGL_BAD_ATTRIBUTE);
    return EGL_FALSE;
}

// ---------------- sync ----------------
EGLSync drif_eglCreateSync(EGLDisplay dpy, EGLenum type, const EGLAttrib *) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !d->initialized) {
        eglq::setE(EGL_NOT_INITIALIZED);
        return EGL_NO_SYNC;
    }
    if (type != EGL_SYNC_FENCE) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_NO_SYNC;
    }
    return (EGLSync) new SyncObj();
}
EGLSyncKHR drif_eglCreateSyncKHR(EGLDisplay dpy, EGLenum type, const EGLint *attribs) {
    DRIF_LOCK();
    return (EGLSyncKHR)drif_eglCreateSync(dpy, type, (const EGLAttrib *)attribs);
}
EGLBoolean drif_eglDestroySync(EGLDisplay dpy, EGLSync sync) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !sync) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    delete (SyncObj *)sync;
    return EGL_TRUE;
}
EGLBoolean drif_eglDestroySyncKHR(EGLDisplay dpy, EGLSyncKHR sync) {
    DRIF_LOCK();
    return drif_eglDestroySync(dpy, (EGLSync)sync);
}
EGLint drif_eglClientWaitSync(EGLDisplay dpy, EGLSync sync, EGLint, EGLTime) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !sync) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    return ((SyncObj *)sync)->signaled ? EGL_TRUE : EGL_TIMEOUT_EXPIRED;
}
EGLint drif_eglClientWaitSyncKHR(EGLDisplay dpy, EGLSyncKHR sync, EGLint flags, EGLTime timeout) {
    DRIF_LOCK();
    return drif_eglClientWaitSync(dpy, (EGLSync)sync, flags, timeout);
}
EGLBoolean drif_eglGetSyncAttrib(EGLDisplay dpy, EGLSync sync, EGLint attribute, EGLint *value) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !sync || !value) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    switch (attribute) {
    case EGL_SYNC_STATUS: *value = EGL_SIGNALED; break;
    case EGL_SYNC_CONDITION: *value = EGL_CONDITION_SATISFIED; break;
    case EGL_SYNC_TYPE: *value = EGL_SYNC_FENCE; break;
    default:
        eglq::setE(EGL_BAD_ATTRIBUTE);
        return EGL_FALSE;
    }
    return EGL_TRUE;
}
EGLBoolean drif_eglGetSyncAttribKHR(EGLDisplay dpy, EGLSyncKHR sync, EGLint attribute, EGLint *value) {
    DRIF_LOCK();
    return drif_eglGetSyncAttrib(dpy, (EGLSync)sync, attribute, value);
}
EGLBoolean drif_eglWaitSyncKHR(EGLDisplay dpy, EGLSyncKHR sync, EGLint) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !sync) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    return EGL_TRUE;
}

// ---------------- images ----------------
static EGLImage createWlImage(EGLDisplay dpy, EGLClientBuffer buffer) {
    Display *d = (Display *)dpy;
    if (!d || !d->initialized || !buffer) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_NO_IMAGE;
    }
    wl::Lib &l = wl::lib();
    if (!l.ok || !l.shm_buffer_get || !l.shm_buffer_get_data) {
        eglq::setE(EGL_BAD_ALLOC);
        return EGL_NO_IMAGE;
    }
    void *sb = l.shm_buffer_get(buffer);
    if (!sb) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_NO_IMAGE;
    }
    ImageObj *im = new ImageObj();
    im->wlBuffer = buffer;
    im->w = l.shm_buffer_get_width(sb);
    im->h = l.shm_buffer_get_height(sb);
    im->stride = l.shm_buffer_get_stride(sb);
    im->format = l.shm_buffer_get_format(sb);
    im->data = l.shm_buffer_get_data(sb);
    if (im->w <= 0 || im->h <= 0 || !im->data) {
        delete im;
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_NO_IMAGE;
    }
    return (EGLImage)im;
}

EGLImage drif_eglCreateImage(EGLDisplay dpy, EGLContext, EGLenum target, EGLClientBuffer buffer, const EGLAttrib *) {
    DRIF_LOCK();
    if (target != EGL_WAYLAND_BUFFER_WL) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_NO_IMAGE;
    }
    return createWlImage(dpy, buffer);
}
EGLImageKHR drif_eglCreateImageKHR(EGLDisplay dpy, EGLContext ctx, EGLenum target, EGLClientBuffer buffer, const EGLint *attribs) {
    DRIF_LOCK();
    return (EGLImageKHR)drif_eglCreateImage(dpy, ctx, target, buffer, (const EGLAttrib *)attribs);
}
EGLBoolean drif_eglDestroyImage(EGLDisplay dpy, EGLImage image) {
    DRIF_LOCK();
    Display *d = (Display *)dpy;
    if (!d || !image) {
        eglq::setE(EGL_BAD_PARAMETER);
        return EGL_FALSE;
    }
    delete (ImageObj *)image;
    return EGL_TRUE;
}
EGLBoolean drif_eglDestroyImageKHR(EGLDisplay dpy, EGLImageKHR image) {
    DRIF_LOCK();
    return drif_eglDestroyImage(dpy, (EGLImage)image);
}


