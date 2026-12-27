// WebKit's window side gets each picture of a page as a buffer on the graphics card, and copies it into memory with
// gbm_bo_map. For a film in full screen that and the way back take longer than a screen shows a picture. So this
// stands in for gbm_bo_map: it copies the picture on the card into a buffer of ours, which takes a third of a
// millisecond, and the browser's window hands that to the desktop (pkg/ui/linux/direct_linux.c). WebKit's own buffer
// cannot be handed on, as WebKit draws into it again while it may still be on the screen.
// Whatever does not work leads back to the usual way.
#define _GNU_SOURCE
#include "direct.h"
#include "../pkg/ui/linux/direct.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <errno.h>
#include <glib-unix.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

struct gbm_bo;
struct gbm_device;
#define XRGB 0x34325258u
#define ARGB 0x34325241u
#define SCANOUT 1u
#define RENDERING 4u
#define READ 1u

typedef struct { struct gbm_bo *bo; EGLImage image; GLuint texture, frame; int w, h; bool told, held; } Picture;
static Picture own[DIRECT_PICTURES], theirs[8];
static struct gbm_device *card;
static EGLDisplay display;
static EGLContext context;
static int door = -1, wire = -1, want_w, want_h, got = -1, last = -1, waits_for = -1;
static guint watch;
static bool on, broken, plain;
static void (*next)(void);
static void *nothing;
#define NOTHING ((size_t)8192 * 8192 * 4)

static void *in_gbm(const char *name) {
    static void *lib;
    if (!lib) lib = dlopen("libgbm.so.1", RTLD_NOW | RTLD_GLOBAL);
    return lib ? dlsym(lib, name) : NULL;
}
#define GBM(result, name, ...) static result (*name##_)(__VA_ARGS__); if (!name##_) name##_ = (result (*)(__VA_ARGS__))in_gbm(#name)

static PFNEGLGETPROCADDRESSPROC find;
#define GL(type, name) static type name##_; if (!name##_) name##_ = (type)find(#name)

static bool wrap(Picture *p, struct gbm_bo *bo, int w, int h) {
    GL(PFNEGLCREATEIMAGEKHRPROC, eglCreateImageKHR); GL(PFNEGLDESTROYIMAGEKHRPROC, eglDestroyImageKHR);
    GL(PFNGLEGLIMAGETARGETTEXTURE2DOESPROC, glEGLImageTargetTexture2DOES); GL(PFNGLGENTEXTURESPROC, glGenTextures);
    GL(PFNGLBINDTEXTUREPROC, glBindTexture); GL(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers); GL(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer);
    GL(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D); GL(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus);
    if (p->image) eglDestroyImageKHR_(display, p->image);
    p->bo = bo; p->w = w; p->h = h;
    p->image = eglCreateImageKHR_(display, EGL_NO_CONTEXT, EGL_NATIVE_PIXMAP_KHR, (EGLClientBuffer)bo, NULL);
    if (!p->image) { p->bo = NULL; return false; }
    if (!p->texture) { glGenTextures_(1, &p->texture); glGenFramebuffers_(1, &p->frame); }
    glBindTexture_(GL_TEXTURE_2D, p->texture);
    glEGLImageTargetTexture2DOES_(GL_TEXTURE_2D, p->image);
    glBindFramebuffer_(GL_FRAMEBUFFER, p->frame);
    glFramebufferTexture2D_(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, p->texture, 0);
    return glCheckFramebufferStatus_(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static bool start(void) {
    void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    find = egl ? (PFNEGLGETPROCADDRESSPROC)dlsym(egl, "eglGetProcAddress") : NULL;
    if (!find) return false;
    GL(PFNEGLGETPLATFORMDISPLAYEXTPROC, eglGetPlatformDisplayEXT); GL(PFNEGLINITIALIZEPROC, eglInitialize);
    GL(PFNEGLBINDAPIPROC, eglBindAPI); GL(PFNEGLCREATECONTEXTPROC, eglCreateContext);
    if (!eglGetPlatformDisplayEXT_ || !eglInitialize_ || !eglCreateContext_) return false;
    display = eglGetPlatformDisplayEXT_(EGL_PLATFORM_GBM_KHR, card, NULL);
    if (!display || !eglInitialize_(display, NULL, NULL) || !eglBindAPI_(EGL_OPENGL_ES_API)) return false;
    context = eglCreateContext_(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, (EGLint[]){ EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE });
    return context != EGL_NO_CONTEXT;
}

static bool tell_of(int which) {
    GBM(int, gbm_bo_get_fd, struct gbm_bo *); GBM(uint32_t, gbm_bo_get_stride, struct gbm_bo *);
    GBM(uint64_t, gbm_bo_get_modifier, struct gbm_bo *);
    Picture *p = &own[which];
    int fd = gbm_bo_get_fd_(p->bo);
    if (fd < 0) return false;
    DirectNote note = { .kind = DIRECT_PICTURE, .which = (uint32_t)which, .w = (uint32_t)p->w, .h = (uint32_t)p->h,
        .stride = gbm_bo_get_stride_(p->bo), .format = XRGB, .layout = gbm_bo_get_modifier_(p->bo) };
    struct iovec io = { &note, sizeof note };
    union { char room[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } u = { 0 };
    struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = u.room, .msg_controllen = sizeof u.room };
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof fd);
    memcpy(CMSG_DATA(c), &fd, sizeof fd);
    p->told = sendmsg(wire, &m, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)sizeof note;
    close(fd);
    return p->told;
}

// Copies `bo` into a buffer of ours nobody looks at.
static int copy(struct gbm_bo *bo, int w, int h) {
    GBM(struct gbm_bo *, gbm_bo_create, struct gbm_device *, uint32_t, uint32_t, uint32_t, uint32_t); GBM(void, gbm_bo_destroy, struct gbm_bo *);
    int to = 0;
    while (to < DIRECT_PICTURES && own[to].held) to++;
    if (to == DIRECT_PICTURES || !card) return -1;
    if (!context && !start()) { broken = true; return -1; }
    GL(PFNEGLMAKECURRENTPROC, eglMakeCurrent); GL(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer);
    GL(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer); GL(PFNGLFLUSHPROC, glFlush);
    if (!eglMakeCurrent_(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) { broken = true; return -1; }
    Picture *from = NULL, *o = &own[to];
    for (size_t i = 0; i < G_N_ELEMENTS(theirs); i++) if (theirs[i].bo == bo && theirs[i].w == w && theirs[i].h == h) from = &theirs[i];
    bool good = true;
    if (!from) {
        static unsigned turn;
        from = &theirs[turn++ % G_N_ELEMENTS(theirs)];
        good = wrap(from, bo, w, h);
    }
    if (good && (o->w != w || o->h != h || !o->bo)) {
        struct gbm_bo *was = o->bo, *made = gbm_bo_create_(card, (uint32_t)w, (uint32_t)h, XRGB, RENDERING | SCANOUT);
        o->told = false;
        good = made && wrap(o, made, w, h);
        if (!good) { if (made) gbm_bo_destroy_(made); o->bo = NULL; o->w = 0; }
        if (was) gbm_bo_destroy_(was);
    }
    if (good) {
        glBindFramebuffer_(GL_READ_FRAMEBUFFER, from->frame);
        glBindFramebuffer_(GL_DRAW_FRAMEBUFFER, o->frame);
        // In these buffers WebKit draws from the bottom up, and turns the picture when it paints it.
        glBlitFramebuffer_(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glFlush_();
    }
    eglMakeCurrent_(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (!good || (!o->told && !tell_of(to))) { broken = true; return -1; }
    return to;
}

// WebKit calls these four; the names have to be found in this program before those of the library.
#define OURS __attribute__((visibility("default"), used))
struct gbm_bo *gbm_bo_import(struct gbm_device *device, uint32_t type, void *what, uint32_t use);
OURS struct gbm_bo *gbm_bo_import(struct gbm_device *device, uint32_t type, void *what, uint32_t use) {
    static struct gbm_bo *(*real)(struct gbm_device *, uint32_t, void *, uint32_t);
    if (!real) real = (struct gbm_bo *(*)(struct gbm_device *, uint32_t, void *, uint32_t))in_gbm("gbm_bo_import");
    card = device;
    return real ? real(device, type, what, use) : NULL;
}

void gbm_bo_destroy(struct gbm_bo *bo);
OURS void gbm_bo_destroy(struct gbm_bo *bo) {
    static void (*real)(struct gbm_bo *);
    if (!real) real = (void (*)(struct gbm_bo *))in_gbm("gbm_bo_destroy");
    // Another buffer may get the same address.
    for (size_t i = 0; i < G_N_ELEMENTS(theirs); i++) if (theirs[i].bo == bo) theirs[i].bo = NULL;
    if (real) real(bo);
}

void *gbm_bo_map(struct gbm_bo *bo, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t flags, uint32_t *stride, void **data);
OURS void *gbm_bo_map(struct gbm_bo *bo, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t flags, uint32_t *stride, void **data) {
    GBM(uint32_t, gbm_bo_get_format, struct gbm_bo *);
    static void *(*real)(struct gbm_bo *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, void **);
    if (!real) real = (void *(*)(struct gbm_bo *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, void **))in_gbm("gbm_bo_map");
    // GTK draws the page by its own clock as well, and is often first. Each picture comes here only once.
    bool ours = (int)w == want_w && (int)h == want_h;
    if (ours && direct_on() && !x && !y && (gbm_bo_get_format_(bo) == XRGB || gbm_bo_get_format_(bo) == ARGB)) {
        if (!nothing) nothing = mmap(NULL, NOTHING, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (nothing == MAP_FAILED) { nothing = NULL; broken = true; }
        else if ((got = copy(bo, (int)w, (int)h)) >= 0) {
            last = got;
            *stride = w * 4;
            *data = nothing;
            return nothing;
        }
    }
    if (plain || ours) last = got = -1;
    return real ? real(bo, x, y, w, h, flags, stride, data) : NULL;
}

void gbm_bo_unmap(struct gbm_bo *bo, void *data);
OURS void gbm_bo_unmap(struct gbm_bo *bo, void *data) {
    static void (*real)(struct gbm_bo *, void *);
    if (!real) real = (void (*)(struct gbm_bo *, void *))in_gbm("gbm_bo_unmap");
    if (real && (!nothing || data != nothing)) real(bo, data);
}

static void go_on(void) {
    waits_for = -1;
    if (next) next();
}

static void hang_up(void) {
    if (watch) { g_source_remove(watch); watch = 0; }
    if (wire >= 0) { close(wire); wire = -1; }
    for (int i = 0; i < DIRECT_PICTURES; i++) own[i].told = own[i].held = false;
    if (waits_for >= 0) go_on();
}

static gboolean heard(gint fd, GIOCondition how, gpointer unused) {
    (void)how; (void)unused;
    for (;;) {
        DirectNote note;
        ssize_t n = recv(fd, &note, sizeof note, MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return G_SOURCE_CONTINUE;
        if (n != (ssize_t)sizeof note) { watch = 0; hang_up(); return G_SOURCE_REMOVE; }
        if (note.which >= DIRECT_PICTURES) continue;
        if (note.kind == DIRECT_FREE) own[note.which].held = false;
        if (note.kind == DIRECT_SEEN && waits_for == (int)note.which) go_on();
    }
}

void direct_listen(const char *folder) {
    struct sockaddr_un at = { .sun_family = AF_UNIX };
    if (snprintf(at.sun_path, sizeof at.sun_path, "%s/pictures", folder) >= (int)sizeof at.sun_path) return;
    door = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (door >= 0 && (bind(door, (struct sockaddr *)&at, sizeof at) || listen(door, 1))) { close(door); door = -1; }
}

void direct_set(bool want, void (*go)(void)) {
    next = go;
    if (want && door >= 0) {
        int came = accept4(door, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (came >= 0) { hang_up(); wire = came; broken = false; watch = g_unix_fd_add(wire, G_IO_IN | G_IO_HUP | G_IO_ERR, heard, NULL); }
    }
    on = want && wire >= 0;
    if (!on) got = -1;
    if (!on && waits_for >= 0) go_on();
}

bool direct_on(void) { return on && !broken && wire >= 0; }
void direct_begin(int w, int h) { want_w = w; want_h = h; }

int direct_end(void) {
    int which = got;
    got = -1;
    if (which >= 0) { own[which].held = true; waits_for = which; }
    return which;
}

void direct_plain(bool begins) { plain = begins; }

bool direct_read(uint8_t *to, int w, int h) {
    static void *(*map)(struct gbm_bo *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, void **);
    static void (*unmap)(struct gbm_bo *, void *);
    if (last < 0 || own[last].w != w || own[last].h != h || !own[last].bo) return false;
    if (!map) map = (void *(*)(struct gbm_bo *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, void **))in_gbm("gbm_bo_map");
    if (!unmap) unmap = (void (*)(struct gbm_bo *, void *))in_gbm("gbm_bo_unmap");
    uint32_t stride = 0;
    void *data = NULL;
    const uint8_t *from = map ? map(own[last].bo, 0, 0, (uint32_t)w, (uint32_t)h, READ, &stride, &data) : NULL;
    if (!from) return false;
    for (int y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)(void *)(to + (size_t)y * (size_t)w * 4);
        memcpy(row, from + (size_t)y * stride, (size_t)w * 4);
        for (int x = 0; x < w; x++) row[x] |= 0xff000000u;
    }
    unmap(own[last].bo, data);
    return true;
}
