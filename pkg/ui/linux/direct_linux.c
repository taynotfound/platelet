// Pictures another process left on the graphics card, shown without a copy: they come as DMA-BUFs through a socket
// and go to the desktop on a surface of their own above the window. Only on Wayland. Platelet's, not Blood's.
#include "ui_linux.h"

#if UI_LINUX_HAS_WAYLAND_PROTO && UI_LINUX_HAS_SHELL
#include "shell_linux.h"
#include "third_party/linux-dmabuf-v1-client-protocol.h"
#include "direct.h"
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct { struct wl_buffer *buffer; uint32_t w, h; } Shown;
static struct {
    uint64_t host;
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_subcompositor *subs;
    struct zwp_linux_dmabuf_v1 *dmabuf;
    struct wl_surface *surface;
    struct wl_subsurface *sub;
    struct wp_viewport *port;
    struct wl_callback *turn;
    Shown pictures[DIRECT_PICTURES];
    uint32_t turn_of;
    int wire;
    bool up;
} d = { .wire = -1 };

static void tell(uint32_t kind, uint32_t which) {
    DirectNote note = { .kind = kind, .which = which };
    if (d.wire >= 0) (void)!send(d.wire, &note, sizeof note, MSG_DONTWAIT | MSG_NOSIGNAL);
}

static void on_release(void *unused, struct wl_buffer *b) {
    (void)unused;
    for (uint32_t i = 0; i < DIRECT_PICTURES; i++) if (d.pictures[i].buffer == b) tell(DIRECT_FREE, i);
}
static const struct wl_buffer_listener buffer_l = { .release = on_release };

static void on_turn(void *unused, struct wl_callback *cb, uint32_t time) {
    (void)unused; (void)time;
    wl_callback_destroy(cb);
    d.turn = NULL;
    tell(DIRECT_SEEN, d.turn_of);
}
static const struct wl_callback_listener turn_l = { .done = on_turn };

static void on_global(void *unused, struct wl_registry *r, uint32_t name, const char *what, uint32_t version) {
    (void)unused;
    if (!strcmp(what, wl_subcompositor_interface.name) && !d.subs) d.subs = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
    // From version 4 on the desktop would describe its cards at length; 3 names a buffer's layout, which is enough.
    else if (!strcmp(what, zwp_linux_dmabuf_v1_interface.name) && !d.dmabuf && version >= 3) d.dmabuf = wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, 3);
}
static void on_gone(void *unused, struct wl_registry *r, uint32_t name) { (void)unused; (void)r; (void)name; }
static const struct wl_registry_listener registry_l = { .global = on_global, .global_remove = on_gone };

static void forget_pictures(void) {
    for (int i = 0; i < DIRECT_PICTURES; i++) if (d.pictures[i].buffer) { wl_buffer_destroy(d.pictures[i].buffer); d.pictures[i] = (Shown){ 0 }; }
}

// Before the window's connection ends.
void ui_direct_close(struct wl_display *display) {
    if (!d.display || d.display != display) return;
    if (d.wire >= 0) close(d.wire);
    if (d.turn) wl_callback_destroy(d.turn);
    forget_pictures();
    if (d.port) wp_viewport_destroy(d.port);
    if (d.sub) wl_subsurface_destroy(d.sub);
    if (d.surface) wl_surface_destroy(d.surface);
    if (d.dmabuf) zwp_linux_dmabuf_v1_destroy(d.dmabuf);
    if (d.subs) wl_subcompositor_destroy(d.subs);
    if (d.registry) wl_registry_destroy(d.registry);
    memset(&d, 0, sizeof d);
    d.wire = -1;
}

static bool ready(LinuxShell *s, uint64_t host) {
    if (d.display) return d.host == host && d.surface;
    if (!s->wl_dpy || !s->wl_surf || !s->port_mgr) return false;
    d.display = s->wl_dpy;
    d.host = host;
    d.registry = wl_display_get_registry(s->wl_dpy);
    if (!d.registry) return false;
    wl_registry_add_listener(d.registry, &registry_l, NULL);
    if (wl_display_roundtrip(s->wl_dpy) < 0 || !d.subs || !d.dmabuf) return false;
    d.surface = wl_compositor_create_surface(s->wl_comp);
    d.sub = wl_subcompositor_get_subsurface(d.subs, d.surface, s->wl_surf);
    wl_subsurface_set_desync(d.sub);
    d.port = wp_viewporter_get_viewport(s->port_mgr, d.surface);
    // The pointer is the window's.
    struct wl_region *none = wl_compositor_create_region(s->wl_comp);
    wl_surface_set_input_region(d.surface, none);
    wl_region_destroy(none);
    // A new subsurface is there once its window draws again.
    wl_surface_commit(s->wl_surf);
    return true;
}

// Takes what the other side sent since: one message for each picture, with the picture itself.
static void take(void) {
    for (;;) {
        DirectNote note;
        struct iovec io = { &note, sizeof note };
        union { char room[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } u;
        struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = u.room, .msg_controllen = sizeof u.room };
        ssize_t n = recvmsg(d.wire, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        int fd = -1;
        struct cmsghdr *c = CMSG_FIRSTHDR(&m);
        if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS && c->cmsg_len == CMSG_LEN(sizeof fd)) memcpy(&fd, CMSG_DATA(c), sizeof fd);
        if (fd < 0) continue;
        if (n == (ssize_t)sizeof note && note.kind == DIRECT_PICTURE && note.which < DIRECT_PICTURES && note.w && note.h && note.w <= 8192 && note.h <= 8192) {
            Shown *p = &d.pictures[note.which];
            if (p->buffer) wl_buffer_destroy(p->buffer);
            struct zwp_linux_buffer_params_v1 *make = zwp_linux_dmabuf_v1_create_params(d.dmabuf);
            zwp_linux_buffer_params_v1_add(make, fd, 0, note.offset, note.stride, (uint32_t)(note.layout >> 32), (uint32_t)note.layout);
            p->buffer = zwp_linux_buffer_params_v1_create_immed(make, (int32_t)note.w, (int32_t)note.h, note.format, 0);
            zwp_linux_buffer_params_v1_destroy(make);
            p->w = note.w;
            p->h = note.h;
            if (p->buffer) wl_buffer_add_listener(p->buffer, &buffer_l, NULL);
        }
        close(fd);
    }
}

// Whether pictures can go this way; `path` is the socket they come through.
int32_t platelet_direct_open(uint64_t host, const uint8_t *path, uint64_t len) {
    BORROW_SHELL(s, host);
    struct sockaddr_un to = { .sun_family = AF_UNIX };
    if (!s || !ready(s, host) || len >= sizeof to.sun_path) return 0;
    if (d.wire >= 0) { close(d.wire); d.wire = -1; }
    forget_pictures();
    memcpy(to.sun_path, path, len);
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0;
    if (connect(fd, (struct sockaddr *)&to, sizeof to)) { close(fd); return 0; }
    d.wire = fd;
    return 1;
}

// Shows a picture over the part of the window that starts at x, y and is w by h points large.
int32_t platelet_direct_show(uint64_t host, uint32_t which, int32_t x, int32_t y, int32_t w, int32_t h) {
    BORROW_SHELL(s, host);
    if (!s || d.host != host || d.wire < 0 || which >= DIRECT_PICTURES || w < 1 || h < 1) return 0;
    take();
    if (!d.pictures[which].buffer) return 0;
    wl_subsurface_set_position(d.sub, x, y);
    wp_viewport_set_destination(d.port, w, h);
    wl_surface_attach(d.surface, d.pictures[which].buffer, 0, 0);
    wl_surface_damage_buffer(d.surface, 0, 0, INT32_MAX, INT32_MAX);
    if (d.turn) wl_callback_destroy(d.turn);
    d.turn = wl_surface_frame(d.surface);
    d.turn_of = which;
    wl_callback_add_listener(d.turn, &turn_l, NULL);
    wl_surface_commit(d.surface);
    if (!d.up) { d.up = true; wl_surface_commit(s->wl_surf); }
    (void)wl_display_flush(s->wl_dpy);
    return 1;
}

void platelet_direct_hide(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s || d.host != host || !d.up) return;
    d.up = false;
    wl_surface_attach(d.surface, NULL, 0, 0);
    wl_surface_commit(d.surface);
    (void)wl_display_flush(s->wl_dpy);
}
#else
#include <stdint.h>
int32_t platelet_direct_open(uint64_t host, const uint8_t *path, uint64_t len) { (void)host; (void)path; (void)len; return 0; }
int32_t platelet_direct_show(uint64_t host, uint32_t which, int32_t x, int32_t y, int32_t w, int32_t h) { (void)host; (void)which; (void)x; (void)y; (void)w; (void)h; return 0; }
void platelet_direct_hide(uint64_t host) { (void)host; }
#endif
