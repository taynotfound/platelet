// Input methods on X11, over IBus' D-Bus interface, which fcitx5 speaks too. Wayland has text-input-v3
// for this (wayland_linux.c). Nothing here runs, and no connection is made, before a text field has the
// caret, and a system without an input method only pays for looking at one file name.
#ifndef UI_LINUX_SHELL_UNITY
#define _POSIX_C_SOURCE 200809L
#endif
#include "shell_linux.h"

#if defined(UI_LINUX_SHELL_UNITY) && UI_LINUX_HAS_SHELL && UI_LINUX_HAS_TEXT_INPUT
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// libdbus is loaded once there is an input method to talk to, so that nobody else has it in memory and
// building needs none of its headers. What is used of it has not changed since its version 1.0.
typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;
typedef struct DBusMessageIter { void *room[16]; } DBusMessageIter; // the library's own is smaller
typedef uint32_t dbus_bool_t, dbus_uint32_t;
enum { DBUS_TYPE_INVALID = 0, DBUS_TYPE_BOOLEAN = 'b', DBUS_TYPE_INT32 = 'i', DBUS_TYPE_UINT32 = 'u', DBUS_TYPE_STRING = 's', DBUS_TYPE_OBJECT_PATH = 'o', DBUS_TYPE_VARIANT = 'v', DBUS_TYPE_STRUCT = 'r' };
enum { DBUS_MESSAGE_TYPE_METHOD_RETURN = 2, DBUS_MESSAGE_TYPE_ERROR = 3, DBUS_MESSAGE_TYPE_SIGNAL = 4 };
#define DBUS_CALLS(X) \
    X(dbus_bool_t, bus_set_unique_name, (DBusConnection *, const char *)) \
    X(void, connection_close, (DBusConnection *)) \
    X(void, connection_flush, (DBusConnection *)) \
    X(dbus_bool_t, connection_get_is_connected, (DBusConnection *)) \
    X(dbus_bool_t, connection_get_unix_fd, (DBusConnection *, int *)) \
    X(DBusConnection *, connection_open_private, (const char *, void *)) \
    X(DBusMessage *, connection_pop_message, (DBusConnection *)) \
    X(dbus_bool_t, connection_read_write, (DBusConnection *, int)) \
    X(dbus_bool_t, connection_send, (DBusConnection *, DBusMessage *, dbus_uint32_t *)) \
    X(DBusMessage *, connection_send_with_reply_and_block, (DBusConnection *, DBusMessage *, int, void *)) \
    X(void, connection_set_exit_on_disconnect, (DBusConnection *, dbus_bool_t)) \
    X(void, connection_unref, (DBusConnection *)) \
    X(dbus_bool_t, message_append_args, (DBusMessage *, int, ...)) \
    X(dbus_bool_t, message_append_args_valist, (DBusMessage *, int, va_list)) \
    X(dbus_bool_t, message_get_args, (DBusMessage *, void *, int, ...)) \
    X(dbus_uint32_t, message_get_reply_serial, (DBusMessage *)) \
    X(int, message_get_type, (DBusMessage *)) \
    X(dbus_bool_t, message_is_signal, (DBusMessage *, const char *, const char *)) \
    X(int, message_iter_get_arg_type, (DBusMessageIter *)) \
    X(void, message_iter_get_basic, (DBusMessageIter *, void *)) \
    X(dbus_bool_t, message_iter_init, (DBusMessage *, DBusMessageIter *)) \
    X(dbus_bool_t, message_iter_next, (DBusMessageIter *)) \
    X(void, message_iter_recurse, (DBusMessageIter *, DBusMessageIter *)) \
    X(DBusMessage *, message_new_method_call, (const char *, const char *, const char *, const char *)) \
    X(void, message_set_no_reply, (DBusMessage *, dbus_bool_t)) \
    X(void, message_unref, (DBusMessage *))
#define X(kind, name, takes) kind (*name) takes;
static struct { DBUS_CALLS(X) } db;
#undef X

static bool dbus_load(void) {
    static int state; // 1 once it is there, -1 when there is none
    if (state) return state > 0;
    void *lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    bool all = lib != NULL;
#define X(kind, name, takes) if (lib) { *(void **)&db.name = dlsym(lib, "dbus_" #name); all = all && db.name; }
    DBUS_CALLS(X)
#undef X
    state = all ? 1 : -1;
    return all;
}

#define IBUS_KEYS    64u
#define IBUS_WAIT_MS 500
#define IBUS_CONTEXT "org.freedesktop.IBus.InputContext"
enum { IBUS_CAP_PREEDIT = 1u, IBUS_CAP_FOCUS = 8u };
#define IBUS_RELEASE (1u << 30)

// A pressed key the input method has not answered for yet. Keys behind it wait too, to stay in order.
typedef struct IbusKey {
    uint32_t serial;
    uint8_t  detail;
    uint16_t state;
    bool     repeat;
    uint64_t at_ns;
} IbusKey;

struct UiLinuxIbus {
    DBusConnection *bus;
    char            path[256];
    bool            on;       // a text field has the caret
    bool            in;       // and the input method was told so
    uint64_t        tried_ns; // the last look for an input method that found none
    IbusKey         keys[IBUS_KEYS];
    uint32_t        count;
    int32_t         x, y, w, h;
};

// The daemon writes its address into a file named after the machine and the display.
static bool ibus_address(char *out, size_t cap) {
    const char *env = getenv("IBUS_ADDRESS");
    if (env && env[0]) return snprintf(out, cap, "%s", env) < (int)cap;
    const char *dpy = getenv("DISPLAY"), *colon = dpy ? strrchr(dpy, ':') : NULL;
    if (!colon) return false;
    char id[64] = "";
    FILE *m = fopen("/var/lib/dbus/machine-id", "re");
    if (!m) m = fopen("/etc/machine-id", "re");
    if (m && !fgets(id, sizeof id, m)) id[0] = '\0';
    if (m) fclose(m);
    id[strcspn(id, "\r\n")] = '\0';
    if (!id[0]) return false;
    const char *base = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    bool own = base && base[0];
    char name[1024];
    int n = snprintf(name, sizeof name, "%s%s/ibus/bus/%s-%.*s-%.*s", own ? base : home ? home : "", own ? "" : "/.config", id,
                     colon == dpy ? 4 : (int)(colon - dpy), colon == dpy ? "unix" : dpy, (int)strcspn(colon + 1, "."), colon + 1);
    FILE *f = n > 0 && n < (int)sizeof name ? fopen(name, "re") : NULL;
    if (!f) return false;
    char line[1024];
    bool found = false;
    while (!found && fgets(line, sizeof line, f)) {
        if (strncmp(line, "IBUS_ADDRESS=", 13) != 0) continue;
        line[strcspn(line, "\r\n")] = '\0';
        found = snprintf(out, cap, "%s", line + 13) < (int)cap;
    }
    fclose(f);
    return found;
}

static DBusMessage *ibus_ask(DBusConnection *bus, DBusMessage *m) {
    DBusMessage *r = m ? db.connection_send_with_reply_and_block(bus, m, IBUS_WAIT_MS, NULL) : NULL;
    if (m) db.message_unref(m);
    return r;
}

// Tells the input method something without waiting for an answer.
static void ibus_tell(UiLinuxIbus *b, const char *what, int first, ...) {
    DBusMessage *m = db.message_new_method_call("org.freedesktop.IBus", b->path, IBUS_CONTEXT, what);
    if (!m) return;
    va_list args;
    va_start(args, first);
    bool ok = first == DBUS_TYPE_INVALID || db.message_append_args_valist(m, first, args);
    va_end(args);
    db.message_set_no_reply(m, 1u);
    if (ok) db.connection_send(b->bus, m, NULL);
    db.message_unref(m);
}

static void ibus_close(UiLinuxIbus *b) {
    if (!b->bus) return;
    db.connection_close(b->bus);
    db.connection_unref(b->bus);
    b->bus = NULL;
    b->in = false;
}

static bool ibus_open(UiLinuxIbus *b) {
    if (b->bus) return true;
    uint64_t now = mono_ns();
    if (b->tried_ns && now - b->tried_ns < 10000000000ull) return false;
    b->tried_ns = now;
    char address[1024];
    if (!ibus_address(address, sizeof address) || !dbus_load()) return false;
    b->bus = db.connection_open_private(address, NULL);
    if (!b->bus) return false;
    db.connection_set_exit_on_disconnect(b->bus, 0u);
    // `dbus_bus_register` would wait 25 seconds for a daemon that hangs.
    const char *text = NULL;
    DBusMessage *r = ibus_ask(b->bus, db.message_new_method_call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello"));
    bool ok = r && db.message_get_args(r, NULL, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID) && db.bus_set_unique_name(b->bus, text);
    if (r) db.message_unref(r);
    if (ok) {
        const char *who = "platelet";
        DBusMessage *m = db.message_new_method_call("org.freedesktop.IBus", "/org/freedesktop/IBus", "org.freedesktop.IBus", "CreateInputContext");
        if (m) db.message_append_args(m, DBUS_TYPE_STRING, &who, DBUS_TYPE_INVALID);
        r = ibus_ask(b->bus, m);
        ok = r && db.message_get_args(r, NULL, DBUS_TYPE_OBJECT_PATH, &text, DBUS_TYPE_INVALID)
            && snprintf(b->path, sizeof b->path, "%s", text) < (int)sizeof b->path;
        if (r) db.message_unref(r);
    }
    if (!ok) { ibus_close(b); return false; }
    uint32_t caps = IBUS_CAP_PREEDIT | IBUS_CAP_FOCUS;
    ibus_tell(b, "SetCapabilities", DBUS_TYPE_UINT32, &caps, DBUS_TYPE_INVALID);
    return true;
}

static void ibus_preedit(LinuxShell *s, const char *text, uint32_t caret) {
    pthread_mutex_lock(&s->mu);
    uint32_t len = (uint32_t)ui_utf8_clamp((const uint8_t *)text, strlen(text), UI_IME_BUF_CAP - 1u);
    if (len > 0u || s->ime_preedit_len > 0u) {
        memcpy(s->ime_preedit, text, len);
        s->ime_preedit[len] = '\0';
        s->ime_preedit_len = len;
        // IBus counts characters, the window bytes.
        uint32_t at = 0u;
        while (at < len && (caret > 0u || ((uint8_t)text[at] & 0xC0u) == 0x80u)) {
            if (((uint8_t)text[at] & 0xC0u) != 0x80u) caret--;
            at++;
            while (at < len && ((uint8_t)text[at] & 0xC0u) == 0x80u) at++;
        }
        (void)ui_linux_push_locked(s, (HostEvent){ .kind = UI_EV_PREEDIT, .mods = len, .a = (int32_t)at, .b = (int32_t)at, .t_ns = mono_ns() });
    }
    pthread_mutex_unlock(&s->mu);
}

// Every key that still waits is handled as if there were no input method.
static void ibus_let_go(LinuxShell *s, UiLinuxIbus *b) {
    IbusKey keys[IBUS_KEYS];
    uint32_t n = b->count;
    memcpy(keys, b->keys, n * sizeof *keys);
    b->count = 0u;
    for (uint32_t i = 0; i < n; i++) x11_key_plain(s, keys[i].detail, keys[i].state, keys[i].repeat);
}

static void ibus_lost(LinuxShell *s, UiLinuxIbus *b) {
    ibus_close(b);
    b->tried_ns = mono_ns();
    ibus_preedit(s, "", 0u);
    ibus_let_go(s, b);
}

static void ibus_sync(UiLinuxIbus *b, bool on) {
    if (!b->bus || b->in == on) return;
    b->in = on;
    if (!on) ibus_tell(b, "Reset", DBUS_TYPE_INVALID);
    ibus_tell(b, on ? "FocusIn" : "FocusOut", DBUS_TYPE_INVALID);
}

// The caret of the field that is typed in, in points of the window, or that there is none.
UI_LINUX_INTERNAL uint64_t ui_linux_ibus_cursor(LinuxShell *s, UiImeCursor at) {
    if (s->no_key) return 0u;
    UiLinuxIbus *b = s->ibus;
    if (!b) {
        if (at.active == 0u) return 1u;
        b = s->ibus = calloc(1u, sizeof *b);
        if (!b) return 0u;
    }
    b->on = at.active != 0u;
    if (b->on && s->focused && ibus_open(b)) {
        ibus_sync(b, true);
        // The candidate window is placed on the screen, not in this window.
        xcb_translate_coordinates_reply_t *o = xcb_translate_coordinates_reply(
            s->xcb, xcb_translate_coordinates(s->xcb, s->xwin, s->xroot, 0, 0), NULL);
        float es = effective_scale(s);
        b->x = (o ? o->dst_x : 0) + clamp_fp16(at.x * es) / 16;
        b->y = (o ? o->dst_y : 0) + clamp_fp16(at.y * es) / 16;
        b->w = clamp_fp16(at.w * es) / 16;
        b->h = clamp_fp16(at.h * es) / 16;
        free(o);
        ibus_tell(b, "SetCursorLocation", DBUS_TYPE_INT32, &b->x, DBUS_TYPE_INT32, &b->y, DBUS_TYPE_INT32, &b->w, DBUS_TYPE_INT32, &b->h, DBUS_TYPE_INVALID);
    } else if (!b->on) ibus_sync(b, false);
    if (b->bus) db.connection_flush(b->bus);
    return 1u;
}

UI_LINUX_INTERNAL void ui_linux_ibus_focus(LinuxShell *s, bool on) {
    UiLinuxIbus *b = s->ibus;
    if (!b) return;
    if (on && b->on) (void)ibus_open(b);
    ibus_sync(b, on && b->on);
    if (!on) ibus_preedit(s, "", 0u);
    if (b->bus) db.connection_flush(b->bus);
}

// Offers a key to the input method. True when it was taken: it comes back through `x11_key_plain` if it
// turns out not to be wanted. Releases are only told, as Shift alone switches some of them.
UI_LINUX_INTERNAL bool ui_linux_ibus_key(LinuxShell *s, uint8_t detail, uint16_t state, uint32_t sym, bool repeat, bool down) {
    UiLinuxIbus *b = s->ibus;
    if (!b || !b->bus || !b->in) return false;
    uint32_t code = detail - 8u, mods = state | (down ? 0u : IBUS_RELEASE);
    if (!down) {
        ibus_tell(b, "ProcessKeyEvent", DBUS_TYPE_UINT32, &sym, DBUS_TYPE_UINT32, &code, DBUS_TYPE_UINT32, &mods, DBUS_TYPE_INVALID);
        db.connection_flush(b->bus);
        return true;
    }
    if (b->count == IBUS_KEYS) { ibus_lost(s, b); return false; }
    DBusMessage *m = db.message_new_method_call("org.freedesktop.IBus", b->path, IBUS_CONTEXT, "ProcessKeyEvent");
    dbus_uint32_t serial = 0u;
    bool sent = m && db.message_append_args(m, DBUS_TYPE_UINT32, &sym, DBUS_TYPE_UINT32, &code, DBUS_TYPE_UINT32, &mods, DBUS_TYPE_INVALID)
        && db.connection_send(b->bus, m, &serial);
    if (m) db.message_unref(m);
    if (!sent) { ibus_lost(s, b); return false; }
    db.connection_flush(b->bus);
    b->keys[b->count++] = (IbusKey){ serial, detail, state, repeat, mono_ns() };
    return true;
}

// An IBusText is a struct in a variant: its type's name, notes, the text and how it is marked.
static const char *ibus_text(DBusMessageIter *at) {
    DBusMessageIter in, part;
    const char *text = "";
    if (db.message_iter_get_arg_type(at) != DBUS_TYPE_VARIANT) return text;
    db.message_iter_recurse(at, &in);
    if (db.message_iter_get_arg_type(&in) != DBUS_TYPE_STRUCT) return text;
    db.message_iter_recurse(&in, &part);
    if (!db.message_iter_next(&part) || !db.message_iter_next(&part)) return text;
    if (db.message_iter_get_arg_type(&part) == DBUS_TYPE_STRING) db.message_iter_get_basic(&part, &text);
    return text;
}

static void ibus_signal(LinuxShell *s, DBusMessage *m) {
    DBusMessageIter at;
    bool any = db.message_iter_init(m, &at);
    if (db.message_is_signal(m, IBUS_CONTEXT, "CommitText") && any) {
        const char *text = ibus_text(&at);
        pthread_mutex_lock(&s->mu);
        ui_linux_ime_queue_commit_locked(s, (const uint8_t *)text, (uint32_t)strlen(text), s->ime_preedit_len > 0u, mono_ns());
        pthread_mutex_unlock(&s->mu);
    } else if ((db.message_is_signal(m, IBUS_CONTEXT, "UpdatePreeditText") || db.message_is_signal(m, IBUS_CONTEXT, "UpdatePreeditTextWithMode")) && any) {
        const char *text = ibus_text(&at);
        dbus_uint32_t caret = 0u;
        dbus_bool_t shown = 1u;
        if (db.message_iter_next(&at) && db.message_iter_get_arg_type(&at) == DBUS_TYPE_UINT32) db.message_iter_get_basic(&at, &caret);
        if (db.message_iter_next(&at) && db.message_iter_get_arg_type(&at) == DBUS_TYPE_BOOLEAN) db.message_iter_get_basic(&at, &shown);
        ibus_preedit(s, shown ? text : "", caret);
    } else if (db.message_is_signal(m, IBUS_CONTEXT, "HidePreeditText")) {
        ibus_preedit(s, "", 0u);
    } else if (db.message_is_signal(m, IBUS_CONTEXT, "ForwardKeyEvent")) {
        dbus_uint32_t sym, code, state;
        if (db.message_get_args(m, NULL, DBUS_TYPE_UINT32, &sym, DBUS_TYPE_UINT32, &code, DBUS_TYPE_UINT32, &state, DBUS_TYPE_INVALID)
            && (state & IBUS_RELEASE) == 0u && code < 248u) x11_key_plain(s, (uint8_t)(code + 8u), (uint16_t)state, false);
    }
}

UI_LINUX_INTERNAL int ui_linux_ibus_fd(const LinuxShell *s) {
    int fd = -1;
    if (s->ibus && s->ibus->bus && !db.connection_get_unix_fd(s->ibus->bus, &fd)) fd = -1;
    return fd;
}

UI_LINUX_INTERNAL void ui_linux_ibus_pump(LinuxShell *s) {
    UiLinuxIbus *b = s->ibus;
    if (!b || !b->bus) return;
    db.connection_read_write(b->bus, 0);
    DBusMessage *m;
    while (b->bus && (m = db.connection_pop_message(b->bus)) != NULL) {
        int kind = db.message_get_type(m);
        if (kind == DBUS_MESSAGE_TYPE_SIGNAL) ibus_signal(s, m);
        else if ((kind == DBUS_MESSAGE_TYPE_METHOD_RETURN || kind == DBUS_MESSAGE_TYPE_ERROR) && b->count > 0u && db.message_get_reply_serial(m) == b->keys[0].serial) {
            dbus_bool_t taken = 0u;
            if (kind == DBUS_MESSAGE_TYPE_METHOD_RETURN) (void)db.message_get_args(m, NULL, DBUS_TYPE_BOOLEAN, &taken, DBUS_TYPE_INVALID);
            IbusKey k = b->keys[0];
            memmove(b->keys, b->keys + 1, --b->count * sizeof *b->keys);
            if (!taken) x11_key_plain(s, k.detail, k.state, k.repeat);
        }
        db.message_unref(m);
    }
    if (b->bus && !db.connection_get_is_connected(b->bus)) ibus_lost(s, b);
    // One that hangs must not take the keyboard with it.
    if (b->count > 0u && mono_ns() - b->keys[0].at_ns > 2000000000ull) ibus_lost(s, b);
}

UI_LINUX_INTERNAL void ui_linux_ibus_free(LinuxShell *s) {
    if (!s->ibus) return;
    ibus_close(s->ibus);
    free(s->ibus);
    s->ibus = NULL;
}
#else
typedef int ui_linux_ibus_stub_t;
#endif
