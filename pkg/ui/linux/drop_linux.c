// Files dragged onto the window from another program: XDND, the list of files either protocol brings,
// and handing them on. Wayland's own part is in wayland_linux.c, beside the clipboard it shares its objects with.
#ifndef UI_LINUX_SHELL_UNITY
#define _POSIX_C_SOURCE 200809L
#endif
#include "shell_linux.h"

#if defined(UI_LINUX_SHELL_UNITY) && UI_LINUX_HAS_SHELL && UI_LINUX_HAS_TEXT_INPUT
#include <sys/stat.h>

// Hands on the next file as a commit of its own, since one holds a path but not a long list. The next one
// follows when the host has taken this one, and a line break after the last.
UI_LINUX_INTERNAL void ui_linux_drop_next_locked(LinuxShell *s) {
    if (!s->drop) return;
    const char *path = s->drop + s->drop_at;
    size_t n = strlen(path);
    bool last = n == 0u;
    uint32_t queued = ui_ime_commit_queue_push(&s->ime_commits, (const uint8_t *)(last ? "\n" : path), last ? 1u : (uint32_t)n);
    bool sent = queued > 0u && push_locked(s, (HostEvent){
        .kind = UI_EV_COMMIT, .mods = UI_COMMIT_DROPPED, .a = clamp_fp16(s->drop_x), .b = clamp_fp16(s->drop_y), .t_ns = mono_ns() });
    if (queued > 0u && !sent) ui_ime_commit_queue_unpush(&s->ime_commits);
    s->drop_at += n + 1u;
    if (last || !sent) { free(s->drop); s->drop = NULL; }
}

static int hex_of(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Takes a `text/uri-list`. Only plain files of this computer count: a folder has no bytes to send, and a
// path with a control character in it could be taken for more than one.
UI_LINUX_INTERNAL void ui_linux_drop(LinuxShell *s, const char *list, size_t len, double x, double y) {
    char *out = malloc(len + 2u);
    if (!out) return;
    size_t used = 0u;
    for (size_t i = 0u; i < len;) {
        size_t end = i;
        while (end < len && list[end] != '\n' && list[end] != '\r' && list[end] != '\0') end++;
        size_t at = i;
        i = end + 1u;
        if (end - at < 8u || memcmp(list + at, "file://", 7u) != 0) continue;
        at += 7u;
        size_t host = at;
        while (at < end && list[at] != '/') at++;
        if (at != host && !(at - host == 9u && memcmp(list + host, "localhost", 9u) == 0)) {
            char name[256] = { 0 };
            if (gethostname(name, sizeof(name) - 1u) != 0 || strlen(name) != at - host || memcmp(name, list + host, at - host) != 0) continue;
        }
        char *path = out + used;
        size_t n = 0u;
        bool good = at < end;
        for (; at < end && good; at++) {
            int hi, lo;
            char c = list[at];
            if (c == '%' && at + 2u < end && (hi = hex_of(list[at + 1u])) >= 0 && (lo = hex_of(list[at + 2u])) >= 0) {
                c = (char)(hi * 16 + lo);
                at += 2u;
            }
            if ((unsigned char)c < 32u || c == 127) good = false;
            path[n++] = c;
        }
        path[n] = '\0';
        struct stat st;
        if (good && n < UI_IME_BUF_CAP && ui_utf8_clamp((const uint8_t *)path, n, n) == n && stat(path, &st) == 0 && S_ISREG(st.st_mode)) used += n + 1u;
    }
    if (used == 0u) { free(out); return; }
    out[used] = '\0';
    push_point(s, EV_MOVE, xkb_mods(s->xkb_st), x, y);
    pthread_mutex_lock(&s->mu);
    // Whoever drops again before the first files were taken means the new ones.
    bool idle = s->drop == NULL;
    free(s->drop);
    s->drop = out;
    s->drop_at = 0u;
    s->drop_x = x;
    s->drop_y = y;
    if (idle) ui_linux_drop_next_locked(s);
    pthread_mutex_unlock(&s->mu);
    signal_wake(s);
}

typedef struct X11Drop {
    xcb_atom_t aware, enter, position, status, leave, drop, finished, selection, copy, list, types;
    xcb_window_t from; // the program dragging, or none
    bool files;
    int16_t root_x, root_y;
} X11Drop;

UI_LINUX_INTERNAL void ui_linux_x11_drop_open(LinuxShell *s) {
    X11Drop *d = calloc(1u, sizeof(*d));
    if (!d) return;
    xcb_atom_t *const atoms[] = { &d->aware, &d->enter, &d->position, &d->status, &d->leave, &d->drop, &d->finished, &d->selection, &d->copy, &d->list, &d->types };
    static const char *const names[] = { "XdndAware", "XdndEnter", "XdndPosition", "XdndStatus", "XdndLeave", "XdndDrop", "XdndFinished", "XdndSelection", "XdndActionCopy", "text/uri-list", "XdndTypeList" };
    xcb_intern_atom_cookie_t asked[11];
    for (int i = 0; i < 11; i++) asked[i] = xcb_intern_atom(s->xcb, 0, (uint16_t)strlen(names[i]), names[i]);
    for (int i = 0; i < 11; i++) {
        xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(s->xcb, asked[i], NULL);
        *atoms[i] = r ? r->atom : XCB_ATOM_NONE;
        free(r);
    }
    uint32_t version = 5u;
    xcb_change_property(s->xcb, XCB_PROP_MODE_REPLACE, s->xwin, d->aware, XCB_ATOM_ATOM, 32, 1, &version);
    s->x11_drop = d;
}

static void x11_drop_tell(LinuxShell *s, xcb_atom_t what, uint32_t yes) {
    X11Drop *d = s->x11_drop;
    bool status = what == d->status;
    xcb_client_message_event_t m = { .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = d->from, .type = what };
    m.data.data32[0] = s->xwin;
    m.data.data32[1] = yes; // in a status, bit 1 stays off: no more news is needed while the pointer is in the empty rectangle
    m.data.data32[status ? 4 : 2] = yes ? d->copy : XCB_ATOM_NONE;
    (void)xcb_send_event(s->xcb, 0, d->from, XCB_EVENT_MASK_NO_EVENT, (const char *)&m);
    (void)xcb_flush(s->xcb);
}

static xcb_get_property_reply_t *x11_drop_read(LinuxShell *s, xcb_window_t of, xcb_atom_t what, bool gone) {
    return xcb_get_property_reply(s->xcb, xcb_get_property(s->xcb, gone, of, what, XCB_GET_PROPERTY_TYPE_ANY, 0, 1u << 18), NULL);
}

UI_LINUX_INTERNAL void ui_linux_x11_drop_message(LinuxShell *s, const xcb_client_message_event_t *m) {
    X11Drop *d = s->x11_drop;
    if (!d || m->format != 32) return;
    const uint32_t *v = m->data.data32;
    if (m->type == d->enter) {
        d->from = v[0];
        d->files = v[2] == d->list || v[3] == d->list || v[4] == d->list;
        // More than three kinds are in a property of the other window.
        xcb_get_property_reply_t *r = (v[1] & 1u) ? x11_drop_read(s, d->from, d->types, false) : NULL;
        if (r && r->format == 32) {
            const xcb_atom_t *kinds = xcb_get_property_value(r);
            for (uint32_t i = 0u; i < r->value_len; i++) if (kinds[i] == d->list) d->files = true;
        }
        free(r);
    } else if (d->from == XCB_WINDOW_NONE || v[0] != d->from) {
        return;
    } else if (m->type == d->position) {
        d->root_x = (int16_t)(v[2] >> 16);
        d->root_y = (int16_t)(v[2] & 0xffffu);
        x11_drop_tell(s, d->status, d->files);
    } else if (m->type == d->leave) {
        d->from = XCB_WINDOW_NONE;
    } else if (m->type == d->drop) {
        if (d->files) {
            xcb_convert_selection(s->xcb, s->xwin, d->selection, d->list, d->selection, v[2]);
            (void)xcb_flush(s->xcb);
        } else {
            x11_drop_tell(s, d->finished, 0u);
            d->from = XCB_WINDOW_NONE;
        }
    }
}

UI_LINUX_INTERNAL bool ui_linux_x11_drop_data(LinuxShell *s, const xcb_selection_notify_event_t *sn) {
    X11Drop *d = s->x11_drop;
    if (!d || sn->selection != d->selection) return false;
    if (d->from == XCB_WINDOW_NONE) return true;
    xcb_get_property_reply_t *r = sn->property != XCB_ATOM_NONE ? x11_drop_read(s, s->xwin, sn->property, true) : NULL;
    bool good = r && r->type == d->list && r->format == 8;
    x11_drop_tell(s, d->finished, good);
    d->from = XCB_WINDOW_NONE;
    if (good) {
        xcb_translate_coordinates_reply_t *at = xcb_translate_coordinates_reply(s->xcb, xcb_translate_coordinates(s->xcb, s->xroot, s->xwin, d->root_x, d->root_y), NULL);
        if (at) ui_linux_drop(s, xcb_get_property_value(r), (size_t)xcb_get_property_value_length(r), at->dst_x / effective_scale(s), at->dst_y / effective_scale(s));
        free(at);
    }
    free(r);
    return true;
}
#else
typedef int ui_linux_drop_stub_t;
#endif
