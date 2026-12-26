// The window for screen readers on Linux: an AT-SPI2 application on the accessibility bus.
//
// Two parts, so that nobody pays for it who has no screen reader:
// 1. The watch. One plain socket to the session bus, in the shell's own poll, that hears whether
//    org.a11y.Status says IsEnabled or ScreenReaderEnabled. No thread, no library, no heap, and
//    it never starts the accessibility service by asking.
// 2. The server. Only while one of the two is on: a thread that loads libdbus, joins the
//    accessibility bus and answers for the tree. It alone owns the tree; the window's thread
//    hands over copies, so a slow or silent screen reader never holds a frame up.
#define _GNU_SOURCE
#include "ui_linux.h"
#include <errno.h>

#if UI_LINUX_HAS_SHELL
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static atomic_bool g_on;

// ---- 1. The watch ---------------------------------------------------------------------------

static struct {
    int      fd;
    bool     tried;
    bool     begun;     // the greeting's text lines are over, messages follow
    bool     enabled;   // IsEnabled
    bool     reader;    // ScreenReaderEnabled
    uint32_t serial;
    uint32_t skip;      // bytes left of a message too long for `in`
    uint32_t have;
    uint8_t  in[2048];
} g_watch = { .fd = -1 };

static void server_start(void);
static void server_stop(void);

static uint32_t put_u32(uint8_t *b, uint32_t at, uint32_t v) { memcpy(b + at, &v, 4); return at + 4u; }

static uint32_t put_str(uint8_t *b, uint32_t at, const char *s) {
    uint32_t n = (uint32_t)strlen(s);
    at = put_u32(b, at, n);
    memcpy(b + at, s, n + 1u);
    return at + n + 1u;
}

static uint32_t pad_to(uint8_t *b, uint32_t at, uint32_t to) {
    while (at % to) b[at++] = 0;
    return at;
}

// One method call with only string arguments: all the watch ever says.
static void watch_call(const char *to, const char *path, const char *iface, const char *member, const char *a, const char *b_) {
    uint8_t m[1024];
    uint32_t at = 0;
    m[at++] = 'l'; m[at++] = 1; m[at++] = 2 /* do not start the service */; m[at++] = 1;
    uint32_t body_at = at;
    at = put_u32(m, at, 0);
    at = put_u32(m, at, ++g_watch.serial);
    uint32_t fields_at = at;
    at = put_u32(m, at, 0);
    const struct { uint8_t code; char sig; const char *v; } f[] = {
        { 1, 'o', path }, { 2, 's', iface }, { 3, 's', member }, { 6, 's', to }, { 8, 'g', a ? (b_ ? "ss" : "s") : NULL },
    };
    for (size_t i = 0; i < sizeof f / sizeof *f; i++) {
        if (!f[i].v) continue;
        at = pad_to(m, at, 8);
        m[at++] = f[i].code; m[at++] = 1; m[at++] = (uint8_t)f[i].sig; m[at++] = 0;
        if (f[i].sig == 'g') {
            uint32_t n = (uint32_t)strlen(f[i].v);
            m[at++] = (uint8_t)n; memcpy(m + at, f[i].v, n + 1u); at += n + 1u;
        } else {
            at = put_str(m, at, f[i].v);
        }
    }
    put_u32(m, fields_at, at - fields_at - 4u);
    at = pad_to(m, at, 8);
    uint32_t from = at;
    if (a) at = put_str(m, at, a);
    if (b_) { at = pad_to(m, at, 4); at = put_str(m, at, b_); }
    put_u32(m, body_at, at - from);
    // The socket is new and nearly idle, so a short write means that the bus is gone.
    if (send(g_watch.fd, m, at, MSG_NOSIGNAL | MSG_DONTWAIT) != (ssize_t)at) { close(g_watch.fd); g_watch.fd = -1; }
}

#define SERIAL_ENABLED 4u
static void watch_ask(void) {
    // The serial says which answer is which: even for one property, odd for the other.
    if (g_watch.serial % 2u == 0u) g_watch.serial++;
    if (g_watch.fd >= 0) watch_call("org.a11y.Bus", "/org/a11y/bus", "org.freedesktop.DBus.Properties", "Get", "org.a11y.Status", "IsEnabled");
    if (g_watch.fd >= 0) watch_call("org.a11y.Bus", "/org/a11y/bus", "org.freedesktop.DBus.Properties", "Get", "org.a11y.Status", "ScreenReaderEnabled");
}

static void watch_open(void) {
    g_watch.tried = true;
    const char *bus = getenv("DBUS_SESSION_BUS_ADDRESS");
    struct sockaddr_un to = { .sun_family = AF_UNIX };
    size_t n = 0;
    char dflt[108];
    const char *p = bus ? strstr(bus, "unix:") : NULL;
    if (!bus && getenv("XDG_RUNTIME_DIR")) {
        snprintf(dflt, sizeof dflt, "unix:path=%s/bus", getenv("XDG_RUNTIME_DIR"));
        p = dflt;
    }
    if (!p) return;
    const char *path = strstr(p, "path="), *abst = strstr(p, "abstract=");
    const char *v = abst ? abst + 9 : path ? path + 5 : NULL;
    if (!v) return;
    if (abst) n = 1;
    while (*v && *v != ',' && *v != ';' && n + 1 < sizeof to.sun_path) {
        unsigned c;
        if (*v == '%' && sscanf(v + 1, "%2x", &c) == 1) { to.sun_path[n++] = (char)c; v += 3; } else to.sun_path[n++] = *v++;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return;
    if (connect(fd, (struct sockaddr *)&to, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n + (abst ? 0 : 1))) != 0) { close(fd); return; }
    g_watch.fd = fd;
    // Everything at once: the bus reads on after BEGIN, so nothing here waits for an answer.
    char uid[16], hex[33] = "", hello[96];
    snprintf(uid, sizeof uid, "%u", (unsigned)getuid());
    for (size_t i = 0; uid[i]; i++) snprintf(hex + i * 2, 3, "%02x", (unsigned char)uid[i]);
    int len = snprintf(hello + 1, sizeof hello - 1, "AUTH EXTERNAL %s\r\nBEGIN\r\n", hex) + 1;
    hello[0] = 0;
    if (send(fd, hello, (size_t)len, MSG_NOSIGNAL) != len) { close(fd); g_watch.fd = -1; return; }
    const char *b = "org.freedesktop.DBus", *bp = "/org/freedesktop/DBus";
    if (g_watch.fd >= 0) watch_call(b, bp, b, "Hello", NULL, NULL);
    if (g_watch.fd >= 0) watch_call(b, bp, b, "AddMatch", "type='signal',path='/org/a11y/bus',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'", NULL);
    if (g_watch.fd >= 0) watch_call(b, bp, b, "AddMatch", "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.a11y.Bus'", NULL);
    watch_ask();
}

static uint32_t get_u32(const uint8_t *b) { uint32_t v; memcpy(&v, b, 4); return v; }

static void watch_message(const uint8_t *m, uint32_t head, uint32_t body) {
    if (m[0] != 'l') return;    // the bus answers in our own byte order
    if (m[1] == 4) {            // a signal: something about the service changed, so ask again
        // NameAcquired comes once, right after the greeting, and says nothing.
        if (memmem(m, head, "PropertiesChanged", 17) || memmem(m, head, "NameOwnerChanged", 16)) watch_ask();
        return;
    }
    if (m[1] != 2 && m[1] != 3) return;
    uint32_t to = 0, at = 16, end = 16 + get_u32(m + 12);
    while (at + 8 <= end) {     // the header's fields, looking for REPLY_SERIAL
        at = (at + 7u) & ~7u;
        if (at + 8 > end) break;
        uint8_t code = m[at], sig = m[at + 2];
        at += 4;
        if (code == 5 && sig == 'u') { to = get_u32(m + at); break; }
        if (sig == 'g') at += 2u + m[at];
        else if (sig == 'u') at = ((at + 3u) & ~3u) + 4u;
        else at = ((at + 3u) & ~3u) + 5u + get_u32(m + ((at + 3u) & ~3u));
    }
    if (to < SERIAL_ENABLED) return;    // Hello and the two matches
    // A variant with a truth value; an error means that nobody runs the service.
    bool yes = m[1] == 2 && body == 8 && m[head] == 1 && m[head + 1] == 'b' && get_u32(m + head + 4) != 0;
    if (to % 2u == 0u) g_watch.enabled = yes; else g_watch.reader = yes;
    bool on = g_watch.enabled || g_watch.reader;
    if (on && !atomic_load(&g_on)) { atomic_store(&g_on, true); server_start(); }
    else if (!on && atomic_load(&g_on)) { atomic_store(&g_on, false); server_stop(); }
}

int ui_linux_a11y_fd(void) {
    if (!g_watch.tried) watch_open();
    return g_watch.fd;
}

void ui_linux_a11y_ready(void) {
    for (;;) {
        if (g_watch.fd < 0) return;
        ssize_t n = recv(g_watch.fd, g_watch.in + g_watch.have, sizeof g_watch.in - g_watch.have, MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        if (n <= 0) { close(g_watch.fd); g_watch.fd = -1; return; }
        g_watch.have += (uint32_t)n;
        for (;;) {
            uint32_t used = 0;
            if (g_watch.skip) {
                used = g_watch.skip < g_watch.have ? g_watch.skip : g_watch.have;
                g_watch.skip -= used;
            } else if (!g_watch.begun) {
                uint8_t *nl = memchr(g_watch.in, '\n', g_watch.have);
                if (!nl) break;
                if (memcmp(g_watch.in, "OK ", 3)) { close(g_watch.fd); g_watch.fd = -1; return; }
                g_watch.begun = true;
                used = (uint32_t)(nl - g_watch.in) + 1u;
            } else {
                if (g_watch.have < 16) break;
                uint32_t head = (16u + get_u32(g_watch.in + 12) + 7u) & ~7u, body = get_u32(g_watch.in + 4);
                if (head > (1u << 26) || body > (1u << 27)) { close(g_watch.fd); g_watch.fd = -1; return; }
                if (head + body > sizeof g_watch.in) { g_watch.skip = head + body; continue; }
                if (head + body > g_watch.have) break;
                watch_message(g_watch.in, head, body);
                if (g_watch.fd < 0) return;
                used = head + body;
            }
            g_watch.have -= used;
            memmove(g_watch.in, g_watch.in + used, g_watch.have);
            if (!g_watch.have) break;
        }
    }
}

bool ui_linux_a11y_on(void) { return atomic_load_explicit(&g_on, memory_order_relaxed); }

// ---- 2. The server --------------------------------------------------------------------------

// libdbus is opened by hand, so that the program neither needs nor loads it without a reader.
// Its few calls and types are written out here (they have not changed since 1.0), so that
// building needs no D-Bus headers either.
typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;
typedef uint32_t dbus_bool_t;
typedef struct { const char *name, *message; unsigned bits; void *pad; } DBusError;
typedef struct { void *p1, *p2; uint32_t u; int i1, i2, i3, i4, i5, i6, i7, i8, i9, i10, i11; int pad1; void *pad2, *pad3; } DBusMessageIter;
typedef int (*DBusFilter)(DBusConnection *, DBusMessage *, void *);
enum { DBUS_HANDLED = 0, DBUS_NOT_YET_HANDLED = 1, DBUS_NEED_MEMORY = 2, DBUS_CALL = 1, DBUS_BUS_SESSION = 0, DBUS_DATA_REMAINS = 0 };
enum { DBUS_TYPE_STRING = 's', DBUS_TYPE_OBJECT_PATH = 'o', DBUS_TYPE_INT16 = 'n', DBUS_TYPE_INT32 = 'i', DBUS_TYPE_UINT32 = 'u',
    DBUS_TYPE_BOOLEAN = 'b', DBUS_TYPE_DOUBLE = 'd', DBUS_TYPE_VARIANT = 'v', DBUS_TYPE_ARRAY = 'a', DBUS_TYPE_STRUCT = 'r', DBUS_TYPE_DICT_ENTRY = 'e' };
#define DBUS_CALLS(X) \
    X(dbus_bool_t, dbus_threads_init_default, (void)) \
    X(void, dbus_error_init, (DBusError *)) \
    X(void, dbus_error_free, (DBusError *)) \
    X(DBusConnection *, dbus_bus_get_private, (int, DBusError *)) \
    X(dbus_bool_t, dbus_bus_register, (DBusConnection *, DBusError *)) \
    X(const char *, dbus_bus_get_unique_name, (DBusConnection *)) \
    X(DBusConnection *, dbus_connection_open_private, (const char *, DBusError *)) \
    X(void, dbus_connection_set_exit_on_disconnect, (DBusConnection *, dbus_bool_t)) \
    X(void, dbus_connection_close, (DBusConnection *)) \
    X(void, dbus_connection_unref, (DBusConnection *)) \
    X(dbus_bool_t, dbus_connection_get_unix_fd, (DBusConnection *, int *)) \
    X(dbus_bool_t, dbus_connection_read_write, (DBusConnection *, int)) \
    X(int, dbus_connection_dispatch, (DBusConnection *)) \
    X(dbus_bool_t, dbus_connection_has_messages_to_send, (DBusConnection *)) \
    X(dbus_bool_t, dbus_connection_add_filter, (DBusConnection *, DBusFilter, void *, void (*)(void *))) \
    X(dbus_bool_t, dbus_connection_send, (DBusConnection *, DBusMessage *, uint32_t *)) \
    X(void, dbus_connection_flush, (DBusConnection *)) \
    X(DBusMessage *, dbus_connection_send_with_reply_and_block, (DBusConnection *, DBusMessage *, int, DBusError *)) \
    X(DBusMessage *, dbus_message_new_method_call, (const char *, const char *, const char *, const char *)) \
    X(DBusMessage *, dbus_message_new_method_return, (DBusMessage *)) \
    X(DBusMessage *, dbus_message_new_error, (DBusMessage *, const char *, const char *)) \
    X(DBusMessage *, dbus_message_new_signal, (const char *, const char *, const char *)) \
    X(void, dbus_message_unref, (DBusMessage *)) \
    X(int, dbus_message_get_type, (DBusMessage *)) \
    X(const char *, dbus_message_get_path, (DBusMessage *)) \
    X(const char *, dbus_message_get_interface, (DBusMessage *)) \
    X(const char *, dbus_message_get_member, (DBusMessage *)) \
    X(dbus_bool_t, dbus_message_get_no_reply, (DBusMessage *)) \
    X(dbus_bool_t, dbus_message_iter_init, (DBusMessage *, DBusMessageIter *)) \
    X(void, dbus_message_iter_init_append, (DBusMessage *, DBusMessageIter *)) \
    X(dbus_bool_t, dbus_message_iter_append_basic, (DBusMessageIter *, int, const void *)) \
    X(dbus_bool_t, dbus_message_iter_open_container, (DBusMessageIter *, int, const char *, DBusMessageIter *)) \
    X(dbus_bool_t, dbus_message_iter_close_container, (DBusMessageIter *, DBusMessageIter *)) \
    X(int, dbus_message_iter_get_arg_type, (DBusMessageIter *)) \
    X(void, dbus_message_iter_get_basic, (DBusMessageIter *, void *)) \
    X(void, dbus_message_iter_recurse, (DBusMessageIter *, DBusMessageIter *)) \
    X(dbus_bool_t, dbus_message_iter_next, (DBusMessageIter *))
#define X(ret, name, args) static ret (*p_##name) args;
DBUS_CALLS(X)
#undef X

typedef struct Node {
    uint64_t id, parent;
    char    *name, *value;
    float    x, y, w, h;        // beside the parent
    uint32_t a, b;              // a field's selection, a link's place in its text, or place in a list
    uint32_t level;             // of a heading
    uint8_t  role, flags;
} Node;

typedef struct Tree { Node *n; uint32_t len; uint64_t focus; } Tree;

enum { TREE_UI = UI_LINUX_A11Y_WINDOW, TREE_PAGE = UI_LINUX_A11Y_PAGE, TREES };

typedef struct Win {
    struct Win *next;
    uint64_t host;
    uint32_t no;
    char     title[256];
    bool     active;
    float    x, y;
    Tree     t[TREES];
    uint64_t focus;             // what was last said to have the focus
} Win;

enum { M_TREE, M_WINDOW, M_GONE, M_SAY, M_STOP };
typedef struct Mail {
    struct Mail *next;
    int      kind, which;
    uint64_t host;
    Tree     tree;
    char    *text;
    bool     active, polite;
    float    x, y;
} Mail;

static pthread_mutex_t g_mail_mu = PTHREAD_MUTEX_INITIALIZER;
static Mail  *g_mail, **g_mail_end = &g_mail;
static int    g_mail_fd = -1;
static bool   g_serving;        // guarded by g_mail_mu: a server thread reads the mail

// All of this belongs to the server's thread.
static DBusConnection *g_bus;
static Win     *g_wins;
static uint32_t g_win_no;
static int32_t  g_app_id;
static char     g_up_bus[256], g_up_path[256];  // the desktop, our parent

#define ROOT "/org/a11y/atspi/accessible/root"
#define NONE "/org/a11y/atspi/null"
#define A11Y "org.a11y.atspi."

static void tree_free(Tree *t) {
    for (uint32_t i = 0; i < t->len; i++) { free(t->n[i].name); free(t->n[i].value); }
    free(t->n);
    *t = (Tree){ 0 };
}

static void post(Mail m) {
    Mail *copy = malloc(sizeof m);
    pthread_mutex_lock(&g_mail_mu);
    if (copy && g_serving) {
        *copy = m;
        copy->next = NULL;
        *g_mail_end = copy;
        g_mail_end = &copy->next;
        uint64_t one = 1;
        (void)!write(g_mail_fd, &one, 8);
        pthread_mutex_unlock(&g_mail_mu);
        return;
    }
    pthread_mutex_unlock(&g_mail_mu);
    free(copy);
    tree_free(&m.tree);
    free(m.text);
}

// A copy that is sound UTF-8 whatever comes in: libdbus ends the program over a bad string.
static char *clean_copy(const uint8_t *s, uint64_t total, uint32_t at, uint32_t len) {
    if (!s || !len || at > total || len > total - at) return NULL;
    char *out = malloc((size_t)len * 3u + 1u);
    if (!out) return NULL;
    const uint8_t *p = s + at, *end = p + len;
    size_t n = 0;
    while (p < end) {
        uint32_t k = *p < 0x80 ? 1 : *p >= 0xc2 && *p < 0xe0 ? 2 : *p >= 0xe0 && *p < 0xf0 ? 3 : *p >= 0xf0 && *p < 0xf5 ? 4 : 0;
        bool ok = k && *p && (size_t)(end - p) >= k;
        for (uint32_t i = 1; ok && i < k; i++) ok = (p[i] & 0xc0) == 0x80;
        if (ok && k == 3) ok = !(p[0] == 0xe0 && p[1] < 0xa0) && !(p[0] == 0xed && p[1] >= 0xa0);
        if (ok && k == 4) ok = !(p[0] == 0xf0 && p[1] < 0x90) && !(p[0] == 0xf4 && p[1] >= 0x90);
        if (ok) { memcpy(out + n, p, k); n += k; p += k; } else { memcpy(out + n, "\xef\xbf\xbd", 3); n += 3; p++; }
    }
    out[n] = 0;
    return out;
}

bool ui_linux_a11y_update(uint64_t host, int which, const UiA11yNode *nodes, uint64_t count, const uint8_t *text, uint64_t text_len, uint64_t focus) {
    if (!ui_linux_a11y_on() || count > 200000u) return false;
    Tree t = { .n = calloc(count ? count : 1, sizeof(Node)), .focus = focus };
    if (!t.n) return false;
    for (uint64_t i = 0; i < count; i++) {
        const UiA11yNode *f = &nodes[i];
        if (!f->id) continue;
        Node *n = &t.n[t.len++];
        *n = (Node){ .id = f->id, .parent = f->parent, .x = f->x, .y = f->y, .w = f->w, .h = f->h, .a = f->pos_in_set, .b = f->set_size,
            .level = f->pad, .role = f->role, .flags = f->flags };
        n->name = clean_copy(text, text_len, f->label_at, f->label_len);
        // What a password field holds stays in the program, whoever fills the tree.
        if (f->role != UI_A11Y_ROLE_PASSWORD) n->value = clean_copy(text, text_len, f->value_at, f->value_len);
    }
    post((Mail){ .kind = M_TREE, .which = which, .host = host, .tree = t });
    return true;
}

void ui_linux_a11y_window(uint64_t host, const char *title, bool active, float x, float y) {
    post((Mail){ .kind = M_WINDOW, .host = host, .text = clean_copy((const uint8_t *)title, strlen(title), 0, (uint32_t)strlen(title)), .active = active, .x = x, .y = y });
}

bool ui_linux_a11y_announce(uint64_t host, const uint8_t *text, uint64_t len, bool polite) {
    if (!ui_linux_a11y_on() || !len || len > 65536u) return false;
    post((Mail){ .kind = M_SAY, .host = host, .text = clean_copy(text, len, 0, (uint32_t)len), .polite = polite });
    return true;
}

void ui_linux_a11y_gone(uint64_t host) { if (ui_linux_a11y_on()) post((Mail){ .kind = M_GONE, .host = host }); }

// -- Finding things

typedef struct Spot { Win *w; Node *n; } Spot;  // neither: the program; no node: the window

static Node *node_of(Win *w, uint64_t id) {
    for (int k = 0; k < TREES; k++) for (uint32_t i = 0; i < w->t[k].len; i++) if (w->t[k].n[i].id == id) return &w->t[k].n[i];
    return NULL;
}

static bool find_spot(const char *path, Spot *s) {
    *s = (Spot){ 0 };
    if (!strcmp(path, ROOT)) return true;
    unsigned no; unsigned long long id = 0;
    int got = sscanf(path, "/org/a11y/atspi/accessible/w%u_%llx", &no, &id);
    if (got < 1) return false;
    for (s->w = g_wins; s->w && s->w->no != no; s->w = s->w->next) {}
    if (!s->w) return false;
    return got == 1 || (s->n = node_of(s->w, id)) != NULL;
}

static void path_of(char out[96], Win *w, uint64_t id) {
    if (!w) snprintf(out, 96, ROOT);
    else if (!id) snprintf(out, 96, "/org/a11y/atspi/accessible/w%u", w->no);
    else snprintf(out, 96, "/org/a11y/atspi/accessible/w%u_%llx", w->no, (unsigned long long)id);
}

// Children of a node, or of the window when `n` is NULL. A parent that is not there counts as the window.
static bool is_child(Win *w, Node *c, Node *n) {
    if (n) return c->parent == n->id && c != n;
    return c->parent == 0 || !node_of(w, c->parent);
}

static uint32_t count_children(Win *w, Node *n) {
    uint32_t c = 0;
    for (int k = 0; k < TREES; k++) for (uint32_t i = 0; i < w->t[k].len; i++) c += is_child(w, &w->t[k].n[i], n);
    return c;
}

static Node *child_at(Win *w, Node *n, int32_t at) {
    for (int k = 0; k < TREES; k++) for (uint32_t i = 0; i < w->t[k].len; i++)
        if (is_child(w, &w->t[k].n[i], n) && at-- == 0) return &w->t[k].n[i];
    return NULL;
}

static Node *parent_of(Win *w, Node *n) { return n->parent ? node_of(w, n->parent) : NULL; }

static int32_t index_of(Win *w, Node *n) {
    Node *up = parent_of(w, n);
    int32_t at = 0;
    for (int k = 0; k < TREES; k++) for (uint32_t i = 0; i < w->t[k].len; i++) {
        if (&w->t[k].n[i] == n) return at;
        at += is_child(w, &w->t[k].n[i], up);
    }
    return -1;
}

static void place_of(Win *w, Node *n, bool screen, int32_t out[4]) {
    float x = 0, y = 0;
    // A tree that loops must not hang the thread.
    int deep = 0;
    for (Node *u = n; u && deep < 128; u = parent_of(w, u), deep++) { x += u->x; y += u->y; }
    if (screen) { x += w->x; y += w->y; }
    out[0] = (int32_t)x; out[1] = (int32_t)y; out[2] = n ? (int32_t)n->w : 0; out[3] = n ? (int32_t)n->h : 0;
    if (!n) for (uint32_t i = 0; i < w->t[TREE_UI].len; i++) {
        Node *c = &w->t[TREE_UI].n[i];
        if (!c->parent && c->w > out[2]) out[2] = (int32_t)c->w;
        if (!c->parent && c->y + c->h > out[3]) out[3] = (int32_t)(c->y + c->h);
    }
}

// -- What things are

static const struct { uint8_t atspi; const char *name; } ROLES[] = {
    [UI_A11Y_ROLE_GROUP] = { 39, "panel" }, [UI_A11Y_ROLE_GRID] = { 39, "panel" }, [UI_A11Y_ROLE_SCROLL_VIEW] = { 49, "scroll pane" },
    [UI_A11Y_ROLE_LIST] = { 31, "list" }, [UI_A11Y_ROLE_LIST_ITEM] = { 32, "list item" }, [UI_A11Y_ROLE_HEADING] = { 83, "heading" },
    [UI_A11Y_ROLE_LABEL] = { 29, "label" }, [UI_A11Y_ROLE_BUTTON] = { 43, "push button" }, [UI_A11Y_ROLE_TEXT_FIELD] = { 79, "entry" },
    [UI_A11Y_ROLE_SWITCH] = { 7, "check box" }, [UI_A11Y_ROLE_DIALOG] = { 16, "dialog" }, [UI_A11Y_ROLE_EMBED] = { 39, "panel" },
    [UI_A11Y_ROLE_LINK] = { 88, "link" }, [UI_A11Y_ROLE_IMAGE] = { 27, "image" }, [UI_A11Y_ROLE_TAB] = { 37, "page tab" },
    [UI_A11Y_ROLE_TAB_LIST] = { 38, "page tab list" }, [UI_A11Y_ROLE_MENU] = { 33, "menu" }, [UI_A11Y_ROLE_MENU_ITEM] = { 35, "menu item" },
    [UI_A11Y_ROLE_PASSWORD] = { 40, "password text" }, [UI_A11Y_ROLE_PARAGRAPH] = { 73, "paragraph" },
    [UI_A11Y_ROLE_DOCUMENT] = { 95, "document web" }, [UI_A11Y_ROLE_QUOTE] = { 105, "block quote" },
};

static uint32_t role_of(Spot s) {
    if (!s.w) return 75;
    if (!s.n) return 23;
    return s.n->role < sizeof ROLES / sizeof *ROLES ? ROLES[s.n->role].atspi : 39;
}

static const char *role_name(Spot s) {
    if (!s.w) return "application";
    if (!s.n) return "frame";
    return s.n->role < sizeof ROLES / sizeof *ROLES ? ROLES[s.n->role].name : "panel";
}

static bool acts(Node *n) {
    return n && (n->role == UI_A11Y_ROLE_BUTTON || n->role == UI_A11Y_ROLE_SWITCH || n->role == UI_A11Y_ROLE_LINK || n->role == UI_A11Y_ROLE_TAB || n->role == UI_A11Y_ROLE_MENU_ITEM);
}

static bool writes(Node *n) { return n && (n->role == UI_A11Y_ROLE_TEXT_FIELD || n->role == UI_A11Y_ROLE_PASSWORD); }

// Whether the text is a page's block, whose `value` holds where its lines begin.
static bool is_block(Node *n) {
    return n && (n->role == UI_A11Y_ROLE_PARAGRAPH || n->role == UI_A11Y_ROLE_QUOTE || n->role == UI_A11Y_ROLE_HEADING || n->role == UI_A11Y_ROLE_LIST_ITEM);
}

static bool has_text(Node *n) { return writes(n) || is_block(n) || (n && (n->role == UI_A11Y_ROLE_LABEL || n->role == UI_A11Y_ROLE_LINK)); }

static const char *text_of(Node *n) {
    const char *t = n->role == UI_A11Y_ROLE_PASSWORD ? NULL : n->role == UI_A11Y_ROLE_TEXT_FIELD ? n->value : n->name;
    return t ? t : "";
}

static uint64_t states_of(Spot s) {
#define S(bit) (1ull << (bit))
    uint64_t v = S(8) | S(24) | S(25) | S(30);      // enabled, sensitive, showing, visible
    if (!s.w) return v;
    if (!s.n) return v | (s.w->active ? S(1) : 0) | S(11);
    Node *n = s.n;
    if (n->flags & UI_A11Y_FLAG_DISABLED) v &= ~(S(8) | S(24));
    if (acts(n) || writes(n) || n->role == UI_A11Y_ROLE_DOCUMENT || n->role == UI_A11Y_ROLE_EMBED) v |= S(11);
    if (n->id == s.w->focus && s.w->active) v |= S(12);
    if (n->role == UI_A11Y_ROLE_SWITCH) v |= S(41);
    if (n->flags & UI_A11Y_FLAG_CHECKED) v |= S(4);
    if (n->flags & UI_A11Y_FLAG_EXPANDED) v |= S(9) | S(10);
    if (n->flags & (UI_A11Y_FLAG_SELECTABLE | UI_A11Y_FLAG_SELECTED) || n->role == UI_A11Y_ROLE_TAB) v |= S(22);
    if (n->flags & UI_A11Y_FLAG_SELECTED) v |= S(23);
    if (n->role == UI_A11Y_ROLE_SWITCH && n->value && !strcmp(n->value, "mixed")) v |= S(32);
    if (writes(n)) v |= S(26) | (n->flags & UI_A11Y_FLAG_READ_ONLY ? S(43) : S(7));
    return v;
}

// -- Text, counted in letters as AT-SPI does

static int32_t letters(const char *s, size_t bytes) {
    int32_t n = 0;
    for (size_t i = 0; i < bytes && s[i]; i++) n += ((uint8_t)s[i] & 0xc0) != 0x80;
    return n;
}
static size_t byte_at(const char *s, int32_t letter) {
    size_t i = 0;
    while (s[i] && letter > 0) { i++; while (((uint8_t)s[i] & 0xc0) == 0x80) i++; letter--; }
    return i;
}
static int32_t text_len(Node *n) { return letters(text_of(n), SIZE_MAX); }
static bool marks(Node *n) { return n->role == UI_A11Y_ROLE_TEXT_FIELD || is_block(n); }
static int32_t caret_of(Node *n) { return marks(n) ? letters(text_of(n), n->b) : 0; }
static int32_t anchor_of(Node *n) { return marks(n) ? letters(text_of(n), n->a) : 0; }

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n'; }

// The piece of text around byte `at`: 0 letter, 1 word, 2 sentence, 3 line, 4 all of it.
static void piece(Node *n, size_t at, int size, size_t *from, size_t *to) {
    const char *t = text_of(n);
    size_t len = strlen(t);
    if (at > len) at = len;
    *from = 0; *to = len;
    if (size == 0) {
        *from = at; *to = at;
        if (at < len) { (*to)++; while (((uint8_t)t[*to] & 0xc0) == 0x80) (*to)++; }
    } else if (size == 1) {
        size_t a = at, b = at;
        while (a > 0 && !(is_space(t[a - 1]) && !is_space(t[a]))) a--;
        while (b < len && !is_space(t[b])) b++;
        while (b < len && is_space(t[b])) b++;
        *from = a; *to = b;
    } else if (size == 2) {
        size_t a = at, b = at;
        while (a > 0 && !(a > 1 && is_space(t[a - 1]) && strchr(".!?", t[a - 2]))) a--;
        while (b < len && !(b > at && is_space(t[b - 1]) && strchr(".!?", b > 1 ? t[b - 2] : ' '))) b++;
        *from = a; *to = b;
    } else if (size == 3 && is_block(n) && n->value) {
        for (const char *p = n->value; *p;) {
            size_t v = strtoul(p, (char **)&p, 10);
            if (v <= at && v <= len) *from = v; else if (v > at) { if (v < len) *to = v; break; }
            if (*p) p++;
        }
    }
}

// -- Answers

typedef DBusMessageIter It;
static void add(It *i, int type, const void *v) { p_dbus_message_iter_append_basic(i, type, v); }
static void add_s(It *i, const char *s) { add(i, DBUS_TYPE_STRING, &s); }
static void add_i(It *i, int32_t v) { add(i, DBUS_TYPE_INT32, &v); }
static void add_u(It *i, uint32_t v) { add(i, DBUS_TYPE_UINT32, &v); }
static void add_b(It *i, bool b) { dbus_bool_t v = b; add(i, DBUS_TYPE_BOOLEAN, &v); }
static void open_(It *i, int type, const char *sig, It *sub) { p_dbus_message_iter_open_container(i, type, sig, sub); }
static void close_(It *i, It *sub) { p_dbus_message_iter_close_container(i, sub); }

static void add_ref(It *i, const char *bus, const char *path) {
    It s;
    open_(i, DBUS_TYPE_STRUCT, NULL, &s);
    add_s(&s, bus);
    add(&s, DBUS_TYPE_OBJECT_PATH, &path);
    close_(i, &s);
}
static void add_spot(It *i, Win *w, Node *n) {
    char p[96];
    path_of(p, w, n ? n->id : 0);
    add_ref(i, p_dbus_bus_get_unique_name(g_bus), p);
}
static void add_nobody(It *i) { add_ref(i, "", NONE); }

static void signal_(const char *path, const char *iface, const char *member, const char *detail, int32_t a, int32_t b, const char *text, Spot *kid) {
    DBusMessage *m = p_dbus_message_new_signal(path, iface, member);
    if (!m) return;
    It i, v, d;
    p_dbus_message_iter_init_append(m, &i);
    add_s(&i, detail); add_i(&i, a); add_i(&i, b);
    if (kid) { open_(&i, DBUS_TYPE_VARIANT, "(so)", &v); add_spot(&v, kid->w, kid->n); }
    else if (text) { open_(&i, DBUS_TYPE_VARIANT, "s", &v); add_s(&v, text); }
    else { open_(&i, DBUS_TYPE_VARIANT, "i", &v); add_i(&v, 0); }
    close_(&i, &v);
    open_(&i, DBUS_TYPE_ARRAY, "{sv}", &d);
    close_(&i, &d);
    p_dbus_connection_send(g_bus, m, NULL);
    p_dbus_message_unref(m);
}

static void object_signal(Win *w, uint64_t id, const char *member, const char *detail, int32_t a, int32_t b, const char *text) {
    char p[96];
    path_of(p, w, id);
    signal_(p, A11Y "Event.Object", member, detail, a, b, text, NULL);
}

static const char *title_of(Win *w) { return w->title[0] ? w->title : "Platelet"; }

static const char *name_of(Spot s) {
    if (!s.w) return "Platelet";
    if (!s.n) return title_of(s.w);
    return s.n->name ? s.n->name : "";
}

static bool offers(Spot s, const char *iface) {
    if (!strcmp(iface, "Accessible")) return true;
    if (!strcmp(iface, "Application")) return !s.w;
    if (!strcmp(iface, "Component")) return s.w != NULL;
    if (!strcmp(iface, "Action")) return acts(s.n);
    if (!strcmp(iface, "Text")) return has_text(s.n);
    if (!strcmp(iface, "Hypertext")) return is_block(s.n);
    if (!strcmp(iface, "Hyperlink")) return s.n && s.n->role == UI_A11Y_ROLE_LINK;
    return false;
}
static const char *const IFACES[] = { "Accessible", "Application", "Component", "Action", "Text", "Hypertext", "Hyperlink" };

// One property as a variant; false when there is none of that name.
static bool add_prop(It *i, Spot s, const char *iface, const char *name) {
    It v;
#define PROP(sig, ...) { open_(i, DBUS_TYPE_VARIANT, sig, &v); __VA_ARGS__; close_(i, &v); return true; }
    if (!strcmp(iface, "Accessible")) {
        if (!strcmp(name, "Name")) PROP("s", add_s(&v, name_of(s)))
        if (!strcmp(name, "Description")) {
            // The state a control names beside its label, as a choice's current value.
            bool say = s.n && s.n->value && acts(s.n) && s.n->role != UI_A11Y_ROLE_LINK && strcmp(s.n->value, "mixed");
            PROP("s", add_s(&v, say ? s.n->value : ""))
        }
        if (!strcmp(name, "Locale")) PROP("s", add_s(&v, ""))
        if (!strcmp(name, "AccessibleId") || !strcmp(name, "HelpText")) PROP("s", add_s(&v, ""))
        if (!strcmp(name, "Parent")) {
            open_(i, DBUS_TYPE_VARIANT, "(so)", &v);
            if (!s.w) add_ref(&v, g_up_bus, g_up_path[0] ? g_up_path : NONE);
            else if (!s.n) add_spot(&v, NULL, NULL);
            else add_spot(&v, s.w, parent_of(s.w, s.n));
            close_(i, &v);
            return true;
        }
        if (!strcmp(name, "ChildCount")) {
            uint32_t c = 0;
            if (s.w) c = count_children(s.w, s.n); else for (Win *w = g_wins; w; w = w->next) c++;
            PROP("i", add_i(&v, (int32_t)c))
        }
    } else if (!strcmp(iface, "Application")) {
        if (!strcmp(name, "ToolkitName")) PROP("s", add_s(&v, "Platelet"))
        if (!strcmp(name, "Version")) PROP("s", add_s(&v, "1"))
        if (!strcmp(name, "AtspiVersion")) PROP("s", add_s(&v, "2.1"))
        if (!strcmp(name, "Id")) PROP("i", add_i(&v, g_app_id))
    } else if (!strcmp(iface, "Action")) {
        if (!strcmp(name, "NActions")) PROP("i", add_i(&v, 1))
    } else if (!strcmp(iface, "Text") && has_text(s.n)) {
        if (!strcmp(name, "CharacterCount")) PROP("i", add_i(&v, text_len(s.n)))
        if (!strcmp(name, "CaretOffset")) PROP("i", add_i(&v, caret_of(s.n)))
    } else if (!strcmp(iface, "Hyperlink") && s.n) {
        if (!strcmp(name, "NAnchors")) PROP("n", int16_t one = 1; add(&v, DBUS_TYPE_INT16, &one))
        if (!strcmp(name, "StartIndex") || !strcmp(name, "EndIndex")) {
            Node *up = parent_of(s.w, s.n);
            PROP("i", add_i(&v, up ? letters(text_of(up), name[0] == 'S' ? s.n->a : s.n->b) : 0))
        }
    }
    return false;
}

static const char *const PROPS[][2] = {
    { "Accessible", "Name" }, { "Accessible", "Description" }, { "Accessible", "Parent" }, { "Accessible", "ChildCount" }, { "Accessible", "Locale" },
    { "Accessible", "AccessibleId" }, { "Accessible", "HelpText" }, { "Application", "ToolkitName" }, { "Application", "Version" }, { "Application", "AtspiVersion" }, { "Application", "Id" },
    { "Action", "NActions" }, { "Text", "CharacterCount" }, { "Text", "CaretOffset" }, { "Hyperlink", "NAnchors" }, { "Hyperlink", "StartIndex" }, { "Hyperlink", "EndIndex" },
};

static const char *short_iface(const char *full) { return !strncmp(full, A11Y, sizeof A11Y - 1) ? full + sizeof A11Y - 1 : full; }

static bool int_arg(It *a, int32_t *v) {
    int t = p_dbus_message_iter_get_arg_type(a);
    if (t != DBUS_TYPE_INT32 && t != DBUS_TYPE_UINT32) return false;
    p_dbus_message_iter_get_basic(a, v);
    p_dbus_message_iter_next(a);
    return true;
}

static Spot at_point(Win *w, Node *under, int32_t x, int32_t y, bool screen) {
    Spot best = { w, NULL };
    int32_t area = INT32_MAX;
    for (int k = 0; k < TREES; k++) for (uint32_t i = 0; i < w->t[k].len; i++) {
        Node *n = &w->t[k].n[i];
        bool inside = !under;
        for (Node *u = n; u && !inside; u = parent_of(w, u)) inside = u == under;
        int32_t r[4];
        if (!inside) continue;
        place_of(w, n, screen, r);
        if (x < r[0] || y < r[1] || x >= r[0] + r[2] || y >= r[1] + r[3]) continue;
        // The smallest one there is the innermost.
        int32_t size = r[2] * r[3];
        if (size <= area) { area = size; best.n = n; }
    }
    return best;
}

static bool reach(Spot s, uint32_t act) {
    if (!s.n || (s.n->flags & UI_A11Y_FLAG_DISABLED)) return false;
    ui_linux_a11y_act(s.w->host, act, s.n->id);
    return true;
}

static void add_text_piece(It *o, Node *n, size_t from, size_t to) {
    const char *t = text_of(n);
    char *part = strndup(t + from, to - from);
    add_s(o, part ? part : "");
    free(part);
    add_i(o, letters(t, from));
    add_i(o, letters(t, to));
}

static bool answer_text(Spot s, const char *m, It *a, It *o) {
    Node *n = s.n;
    const char *t = text_of(n);
    int32_t p = 0, q = 0;
    It d;
    if (!strcmp(m, "GetText")) {
        if (!int_arg(a, &p) || !int_arg(a, &q)) return false;
        size_t from = byte_at(t, p), to = q < 0 ? strlen(t) : byte_at(t, q);
        char *part = strndup(t + from, to > from ? to - from : 0);
        add_s(o, part ? part : "");
        free(part);
    } else if (!strcmp(m, "GetStringAtOffset") || !strcmp(m, "GetTextAtOffset") || !strcmp(m, "GetTextBeforeOffset") || !strcmp(m, "GetTextAfterOffset")) {
        if (!int_arg(a, &p) || !int_arg(a, &q)) return false;
        // The older calls count each size twice, for its start and its end.
        int size = !strcmp(m, "GetStringAtOffset") ? q : (q + 1) / 2;
        size_t from, to;
        piece(n, byte_at(t, p), size, &from, &to);
        if (!strcmp(m, "GetTextBeforeOffset")) { size_t was = from; piece(n, from ? from - 1 : 0, size, &from, &to); to = was; }
        if (!strcmp(m, "GetTextAfterOffset")) { if (to < strlen(t)) piece(n, to, size, &from, &to); else from = to; }
        add_text_piece(o, n, from, to);
    } else if (!strcmp(m, "GetCharacterAtOffset")) {
        if (!int_arg(a, &p)) return false;
        const uint8_t *c = (const uint8_t *)t + byte_at(t, p);
        int32_t u = *c;
        if (*c >= 0xf0) u = (c[0] & 7) << 18 | (c[1] & 63) << 12 | (c[2] & 63) << 6 | (c[3] & 63);
        else if (*c >= 0xe0) u = (c[0] & 15) << 12 | (c[1] & 63) << 6 | (c[2] & 63);
        else if (*c >= 0xc0) u = (c[0] & 31) << 6 | (c[1] & 63);
        add_i(o, u);
    } else if (!strcmp(m, "GetNSelections")) add_i(o, caret_of(n) != anchor_of(n));
    else if (!strcmp(m, "GetSelection")) {
        int32_t c = caret_of(n), h = anchor_of(n);
        add_i(o, c < h ? c : h); add_i(o, c < h ? h : c);
    } else if (!strcmp(m, "SetCaretOffset") || !strcmp(m, "AddSelection") || !strcmp(m, "RemoveSelection") || !strcmp(m, "SetSelection") || !strcmp(m, "ScrollSubstringTo") || !strcmp(m, "ScrollSubstringToPoint")) add_b(o, false);
    else if (!strcmp(m, "GetAttributes") || !strcmp(m, "GetAttributeRun")) {
        if (!strcmp(m, "GetAttributeRun") || true) { open_(o, DBUS_TYPE_ARRAY, "{ss}", &d); close_(o, &d); }
        add_i(o, 0); add_i(o, text_len(n));
    } else if (!strcmp(m, "GetDefaultAttributes") || !strcmp(m, "GetDefaultAttributeSet")) { open_(o, DBUS_TYPE_ARRAY, "{ss}", &d); close_(o, &d); }
    else if (!strcmp(m, "GetAttributeValue")) add_s(o, "");
    else if (!strcmp(m, "GetOffsetAtPoint")) add_i(o, -1);
    else if (!strcmp(m, "GetCharacterExtents") || !strcmp(m, "GetRangeExtents")) {
        // The place of the whole thing: only the drawing knows where a single letter is.
        int32_t r[4], kind = 0;
        if (!strcmp(m, "GetRangeExtents")) int_arg(a, &q);
        int_arg(a, &p); int_arg(a, &kind);
        place_of(s.w, n, kind == 0, r);
        for (int i = 0; i < 4; i++) add_i(o, r[i]);
    } else return false;
    return true;
}

static Node *link_at(Win *w, Node *n, int32_t at) {
    for (uint32_t i = 0; ; i++) {
        Node *c = child_at(w, n, (int32_t)i);
        if (!c) return NULL;
        if (c->role == UI_A11Y_ROLE_LINK && at-- == 0) return c;
    }
}

// Fills in the answer to one call; false when there is no such thing.
static bool answer(Spot s, const char *iface, const char *m, It *a, It *o) {
    It l;
    int32_t p = 0, q = 0, k = 0;
    if (!strcmp(iface, "Accessible")) {
        if (!strcmp(m, "GetChildAtIndex")) {
            if (!int_arg(a, &p)) return false;
            if (!s.w) {
                Win *w = g_wins;
                while (w && p-- > 0) w = w->next;
                if (w) add_spot(o, w, NULL); else add_nobody(o);
            } else {
                Node *c = p < 0 ? NULL : child_at(s.w, s.n, p);
                if (c) add_spot(o, s.w, c); else add_nobody(o);
            }
        } else if (!strcmp(m, "GetChildren")) {
            open_(o, DBUS_TYPE_ARRAY, "(so)", &l);
            if (!s.w) for (Win *w = g_wins; w; w = w->next) add_spot(&l, w, NULL);
            else for (int t = 0; t < TREES; t++) for (uint32_t i = 0; i < s.w->t[t].len; i++)
                if (is_child(s.w, &s.w->t[t].n[i], s.n)) add_spot(&l, s.w, &s.w->t[t].n[i]);
            close_(o, &l);
        } else if (!strcmp(m, "GetIndexInParent")) {
            if (s.n) p = index_of(s.w, s.n); else if (!s.w) p = -1; else for (Win *w = g_wins; w && w != s.w; w = w->next) p++;
            add_i(o, p);
        } else if (!strcmp(m, "GetRelationSet")) { open_(o, DBUS_TYPE_ARRAY, "(ua(so))", &l); close_(o, &l); }
        else if (!strcmp(m, "GetRole")) add_u(o, role_of(s));
        else if (!strcmp(m, "GetRoleName") || !strcmp(m, "GetLocalizedRoleName")) add_s(o, role_name(s));
        else if (!strcmp(m, "GetState")) {
            uint64_t v = states_of(s);
            open_(o, DBUS_TYPE_ARRAY, "u", &l);
            add_u(&l, (uint32_t)v); add_u(&l, (uint32_t)(v >> 32));
            close_(o, &l);
        } else if (!strcmp(m, "GetAttributes")) {
            const char *kv[4][2]; int n = 0; char num[3][16];
            kv[n][0] = "toolkit"; kv[n++][1] = "Platelet";
            if (s.n && s.n->role == UI_A11Y_ROLE_HEADING && s.n->level) { snprintf(num[0], 16, "%u", s.n->level); kv[n][0] = "level"; kv[n++][1] = num[0]; }
            if (s.n && !marks(s.n) && s.n->role != UI_A11Y_ROLE_LINK && s.n->b) {
                snprintf(num[1], 16, "%u", s.n->a); snprintf(num[2], 16, "%u", s.n->b);
                kv[n][0] = "posinset"; kv[n++][1] = num[1]; kv[n][0] = "setsize"; kv[n++][1] = num[2];
            }
            open_(o, DBUS_TYPE_ARRAY, "{ss}", &l);
            for (int i = 0; i < n; i++) { It e; open_(&l, DBUS_TYPE_DICT_ENTRY, NULL, &e); add_s(&e, kv[i][0]); add_s(&e, kv[i][1]); close_(&l, &e); }
            close_(o, &l);
        } else if (!strcmp(m, "GetApplication")) add_spot(o, NULL, NULL);
        else if (!strcmp(m, "GetInterfaces")) {
            open_(o, DBUS_TYPE_ARRAY, "s", &l);
            for (size_t i = 0; i < sizeof IFACES / sizeof *IFACES; i++) if (offers(s, IFACES[i])) {
                char full[64];
                snprintf(full, sizeof full, A11Y "%s", IFACES[i]);
                add_s(&l, full);
            }
            close_(o, &l);
        } else return false;
    } else if (!strcmp(iface, "Application")) {
        if (!strcmp(m, "GetLocale")) add_s(o, ""); else return false;
    } else if (!strcmp(iface, "Component")) {
        int32_t r[4];
        if (!strcmp(m, "GetExtents")) { int_arg(a, &k); place_of(s.w, s.n, k == 0, r); open_(o, DBUS_TYPE_STRUCT, NULL, &l); for (int i = 0; i < 4; i++) add_i(&l, r[i]); close_(o, &l); }
        else if (!strcmp(m, "GetPosition")) { int_arg(a, &k); place_of(s.w, s.n, k == 0, r); add_i(o, r[0]); add_i(o, r[1]); }
        else if (!strcmp(m, "GetSize")) { place_of(s.w, s.n, false, r); add_i(o, r[2]); add_i(o, r[3]); }
        else if (!strcmp(m, "Contains")) { int_arg(a, &p); int_arg(a, &q); int_arg(a, &k); place_of(s.w, s.n, k == 0, r); add_b(o, p >= r[0] && q >= r[1] && p < r[0] + r[2] && q < r[1] + r[3]); }
        else if (!strcmp(m, "GetAccessibleAtPoint")) { int_arg(a, &p); int_arg(a, &q); int_arg(a, &k); Spot h = at_point(s.w, s.n, p, q, k == 0); add_spot(o, h.w, h.n); }
        else if (!strcmp(m, "GetLayer")) add_u(o, s.n ? 3 : 7);
        else if (!strcmp(m, "GetMDIZOrder")) { int16_t z = 0; add(o, DBUS_TYPE_INT16, &z); }
        else if (!strcmp(m, "GetAlpha")) { double one = 1; add(o, DBUS_TYPE_DOUBLE, &one); }
        else if (!strcmp(m, "GrabFocus")) add_b(o, (states_of(s) >> 11 & 1) && reach(s, UI_A11Y_ACT_FOCUS));
        else if (!strcmp(m, "ScrollTo") || !strcmp(m, "ScrollToPoint") || !strcmp(m, "SetExtents") || !strcmp(m, "SetPosition") || !strcmp(m, "SetSize")) add_b(o, false);
        else return false;
    } else if (!strcmp(iface, "Action") && acts(s.n)) {
        const char *what = s.n->role == UI_A11Y_ROLE_LINK ? "jump" : s.n->role == UI_A11Y_ROLE_SWITCH ? "toggle" : "click";
        if (!strcmp(m, "GetName") || !strcmp(m, "GetLocalizedName")) add_s(o, what);
        else if (!strcmp(m, "GetDescription") || !strcmp(m, "GetKeyBinding")) add_s(o, "");
        else if (!strcmp(m, "GetActions")) {
            It e;
            open_(o, DBUS_TYPE_ARRAY, "(sss)", &l);
            open_(&l, DBUS_TYPE_STRUCT, NULL, &e); add_s(&e, what); add_s(&e, ""); add_s(&e, ""); close_(&l, &e);
            close_(o, &l);
        } else if (!strcmp(m, "DoAction")) { int_arg(a, &p); add_b(o, p == 0 && reach(s, UI_A11Y_ACT_PRESS)); }
        else return false;
    } else if (!strcmp(iface, "Text") && has_text(s.n)) return answer_text(s, m, a, o);
    else if (!strcmp(iface, "Hypertext") && s.n) {
        if (!strcmp(m, "GetNLinks")) { while (link_at(s.w, s.n, p)) p++; add_i(o, p); }
        else if (!strcmp(m, "GetLink")) { int_arg(a, &p); Node *c = link_at(s.w, s.n, p); if (c) add_spot(o, s.w, c); else add_nobody(o); }
        else if (!strcmp(m, "GetLinkIndex")) {
            int_arg(a, &p);
            size_t at = byte_at(text_of(s.n), p);
            Node *c;
            for (k = 0; (c = link_at(s.w, s.n, k)) && !(c->a <= at && at < c->b); k++) {}
            add_i(o, c ? k : -1);
        } else return false;
    } else if (!strcmp(iface, "Hyperlink") && s.n) {
        if (!strcmp(m, "GetObject")) add_spot(o, s.w, s.n);
        else if (!strcmp(m, "GetURI")) add_s(o, s.n->value ? s.n->value : "");
        else if (!strcmp(m, "IsValid")) add_b(o, true);
        else return false;
    } else return false;
    return true;
}

static int on_message(DBusConnection *c, DBusMessage *m, void *data) {
    (void)data;
    if (p_dbus_message_get_type(m) != DBUS_CALL) return DBUS_NOT_YET_HANDLED;
    const char *path = p_dbus_message_get_path(m), *full = p_dbus_message_get_interface(m), *member = p_dbus_message_get_member(m);
    if (!path || !full || !member || !strcmp(full, "org.freedesktop.DBus.Peer")) return DBUS_NOT_YET_HANDLED;
    DBusMessage *r = p_dbus_message_new_method_return(m);
    if (!r) return DBUS_NEED_MEMORY;
    It a, o, d, e;
    p_dbus_message_iter_init(m, &a);
    p_dbus_message_iter_init_append(r, &o);
    Spot s;
    bool ok = false;
    if (!strcmp(path, "/org/a11y/atspi/cache") && !strcmp(member, "GetItems")) {
        // Nothing to keep: a reader asks for what it wants, as with Qt.
        open_(&o, DBUS_TYPE_ARRAY, "((so)(so)(so)iiassusau)", &d);
        close_(&o, &d);
        ok = true;
    } else if (find_spot(path, &s)) {
        if (!strcmp(full, "org.freedesktop.DBus.Properties")) {
            const char *of = "", *name = "";
            if (p_dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_STRING) { p_dbus_message_iter_get_basic(&a, &of); p_dbus_message_iter_next(&a); }
            of = short_iface(of);
            if (!strcmp(member, "GetAll")) {
                open_(&o, DBUS_TYPE_ARRAY, "{sv}", &d);
                for (size_t i = 0; offers(s, of) && i < sizeof PROPS / sizeof *PROPS; i++) if (!strcmp(PROPS[i][0], of)) {
                    open_(&d, DBUS_TYPE_DICT_ENTRY, NULL, &e);
                    add_s(&e, PROPS[i][1]);
                    add_prop(&e, s, of, PROPS[i][1]);
                    close_(&d, &e);
                }
                close_(&o, &d);
                ok = true;
            } else if (p_dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_STRING) {
                p_dbus_message_iter_get_basic(&a, &name);
                if (!strcmp(member, "Get")) ok = offers(s, of) && add_prop(&o, s, of, name);
                else if (!strcmp(member, "Set") && !s.w && !strcmp(name, "Id")) {
                    // The registry numbers its programs this way.
                    p_dbus_message_iter_next(&a);
                    if (p_dbus_message_iter_get_arg_type(&a) == DBUS_TYPE_VARIANT) { p_dbus_message_iter_recurse(&a, &d); int_arg(&d, &g_app_id); ok = true; }
                }
            }
        } else ok = answer(s, short_iface(full), member, &a, &o);
    }
    if (!ok) { p_dbus_message_unref(r); r = p_dbus_message_new_error(m, "org.freedesktop.DBus.Error.UnknownMethod", "There is nothing like that here."); }
    if (r && !p_dbus_message_get_no_reply(m)) p_dbus_connection_send(c, r, NULL);
    if (r) p_dbus_message_unref(r);
    return DBUS_HANDLED;
}

// -- Changes

static void say_focus(Win *w) {
    uint64_t now = 0;
    // A page's caret holds the focus when the controls do not.
    if (w->active) {
        now = w->t[TREE_UI].focus;
        if (!now || !node_of(w, now)) now = w->t[TREE_PAGE].focus;
        if (now && !node_of(w, now)) now = 0;
    }
    if (now == w->focus) return;
    if (w->focus) object_signal(w, w->focus, "StateChanged", "focused", 0, 0, NULL);
    w->focus = now;
    if (now) object_signal(w, now, "StateChanged", "focused", 1, 0, NULL);
}

static void say_text(Win *w, Node *was, Node *n) {
    const char *a = text_of(was), *b = text_of(n);
    if (strcmp(a, b)) {
        size_t la = strlen(a), lb = strlen(b), head = 0, tail = 0;
        while (a[head] && a[head] == b[head]) head++;
        while (head && ((uint8_t)a[head] & 0xc0) == 0x80) head--;
        while (tail < la - head && tail < lb - head && a[la - 1 - tail] == b[lb - 1 - tail]) tail++;
        while (tail && ((uint8_t)a[la - tail] & 0xc0) == 0x80) tail--;
        int32_t at = letters(a, head);
        char *gone = strndup(a + head, la - tail - head), *come = strndup(b + head, lb - tail - head);
        if (gone && *gone) object_signal(w, n->id, "TextChanged", "delete", at, letters(gone, SIZE_MAX), gone);
        if (come && *come) object_signal(w, n->id, "TextChanged", "insert", at, letters(come, SIZE_MAX), come);
        free(gone); free(come);
    }
    if (caret_of(was) != caret_of(n)) object_signal(w, n->id, "TextCaretMoved", "", caret_of(n), 0, NULL);
    if ((was->a != was->b || n->a != n->b) && (was->a != n->a || was->b != n->b)) object_signal(w, n->id, "TextSelectionChanged", "", 0, 0, NULL);
}

static void say_kids(Win *w, uint64_t up, bool more, Node *n, int32_t at) {
    char p[96];
    path_of(p, w, up);
    Spot kid = { w, n };
    signal_(p, A11Y "Event.Object", "ChildrenChanged", more ? "add" : "remove", at, 0, NULL, &kid);
}

static void take_tree(Win *w, int which, Tree t) {
    Tree was = w->t[which];
    w->t[which] = t;
    for (uint32_t i = 0; i < was.len; i++) {
        Node *o = &was.n[i];
        // Only the top of what went away: its insides went with it.
        if (!node_of(w, o->id) && (!o->parent || node_of(w, o->parent))) say_kids(w, o->parent, false, o, 0);
    }
    uint32_t hint = 0;
    for (uint32_t i = 0; i < t.len; i++) {
        Node *n = &t.n[i], *o = NULL;
        // The order hardly changes, so the search starts where the last one ended.
        for (uint32_t k = 0; k < was.len && !o; k++) { uint32_t at = (hint + k) % was.len; if (was.n[at].id == n->id) { o = &was.n[at]; hint = at + 1; } }
        if (!o) {
            Node *up = parent_of(w, n);
            bool new_up = false;
            if (up && was.len) { new_up = true; for (uint32_t k = 0; k < was.len && new_up; k++) new_up = was.n[k].id != up->id; }
            if (!new_up) say_kids(w, n->parent, true, n, index_of(w, n));
            continue;
        }
        Spot so = { w, o }, sn = { w, n };
        if (strcmp(o->name ? o->name : "", n->name ? n->name : "")) object_signal(w, n->id, "PropertyChange", "accessible-name", 0, 0, name_of(sn));
        if (o->role != n->role) object_signal(w, n->id, "PropertyChange", "accessible-role", 0, 0, NULL);
        uint64_t diff = (states_of(so) ^ states_of(sn)), now = states_of(sn);
        static const struct { int bit; const char *name; } SAID[] = { { 4, "checked" }, { 8, "enabled" }, { 24, "sensitive" }, { 10, "expanded" }, { 23, "selected" }, { 32, "indeterminate" } };
        for (size_t k = 0; k < sizeof SAID / sizeof *SAID; k++) if (diff >> SAID[k].bit & 1) object_signal(w, n->id, "StateChanged", SAID[k].name, now >> SAID[k].bit & 1, 0, NULL);
        if (writes(n) || (which == TREE_PAGE && is_block(n))) say_text(w, o, n);
    }
    uint64_t had = w->focus;
    say_focus(w);
    // A caret that comes with the focus is said once more, after it: that is when readers listen.
    Node *n = w->focus && w->focus != had ? node_of(w, w->focus) : NULL;
    if (n && which == TREE_PAGE && is_block(n)) object_signal(w, n->id, "TextCaretMoved", "", caret_of(n), 0, NULL);
    tree_free(&was);
}

// The page's caret moved, and nothing else.
static void take_caret(Win *w, Tree *t) {
    Node *n = t->len ? node_of(w, t->n[0].id) : NULL;
    if (!n) return;
    Node was = *n;
    if (marks(n)) { n->a = t->n[0].a; n->b = t->n[0].b; }
    w->t[TREE_PAGE].focus = n->id;
    uint64_t had = w->focus;
    say_focus(w);
    // Readers take a caret only from what has the focus, so it is said after that, and again when
    // the entry is a new one though its own caret stands where it stood.
    if (w->focus == n->id && w->focus != had && caret_of(&was) == caret_of(n) && has_text(n)) object_signal(w, n->id, "TextCaretMoved", "", caret_of(n), 0, NULL);
    if (has_text(n)) say_text(w, &was, n);
}

static Win *win_of(uint64_t host) {
    for (Win *w = g_wins; w; w = w->next) if (w->host == host) return w;
    Win *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    w->host = host;
    w->no = ++g_win_no;
    Win **end = &g_wins;
    int32_t at = 0;
    while (*end) { end = &(*end)->next; at++; }
    *end = w;
    Spot kid = { w, NULL };
    signal_(ROOT, A11Y "Event.Object", "ChildrenChanged", "add", at, 0, NULL, &kid);
    return w;
}

static void drop_win(uint64_t host) {
    int32_t at = 0;
    for (Win **p = &g_wins; *p; p = &(*p)->next, at++) {
        if ((*p)->host != host) continue;
        Win *w = *p;
        Spot kid = { w, NULL };
        signal_(ROOT, A11Y "Event.Object", "ChildrenChanged", "remove", at, 0, NULL, &kid);
        *p = w->next;
        for (int k = 0; k < TREES; k++) tree_free(&w->t[k]);
        free(w);
        return;
    }
}

static void take_window(Win *w, Mail *m) {
    char p[96];
    path_of(p, w, 0);
    const char *title = m->text ? m->text : "";
    w->x = m->x; w->y = m->y;
    if (strncmp(title, w->title, sizeof w->title - 4)) {
        snprintf(w->title, sizeof w->title - 3, "%s", title);
        // The cut may fall inside a letter.
        size_t n = strlen(w->title);
        while (n && ((uint8_t)w->title[n - 1] & 0xc0) == 0x80) n--;
        if (n && (uint8_t)w->title[n - 1] >= 0xc0) { size_t need = (uint8_t)w->title[n - 1] >= 0xf0 ? 4 : (uint8_t)w->title[n - 1] >= 0xe0 ? 3 : 2; if (strlen(w->title) - (n - 1) < need) w->title[n - 1] = 0; }
        signal_(p, A11Y "Event.Object", "PropertyChange", "accessible-name", 0, 0, title_of(w), NULL);
    }
    if (m->active != w->active) {
        w->active = m->active;
        signal_(p, A11Y "Event.Window", w->active ? "Activate" : "Deactivate", "", 0, 0, title_of(w), NULL);
        signal_(p, A11Y "Event.Object", "StateChanged", "active", w->active, 0, NULL, NULL);
        say_focus(w);
    }
}

// -- The thread

static bool load_dbus(void) {
    static bool ready;
    if (ready) return true;
    void *lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return false;
#define X(ret, name, args) if (!(p_##name = (__typeof__(p_##name))dlsym(lib, #name))) return false;
    DBUS_CALLS(X)
#undef X
    p_dbus_threads_init_default();
    return ready = true;
}

static DBusConnection *join_bus(void) {
    DBusError err;
    p_dbus_error_init(&err);
    char where[512] = "";
    const char *env = getenv("AT_SPI_BUS_ADDRESS");
    if (env) snprintf(where, sizeof where, "%s", env);
    else {
        DBusConnection *s = p_dbus_bus_get_private(DBUS_BUS_SESSION, &err);
        if (!s) { p_dbus_error_free(&err); return NULL; }
        p_dbus_connection_set_exit_on_disconnect(s, 0);
        DBusMessage *q = p_dbus_message_new_method_call("org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress");
        DBusMessage *r = q ? p_dbus_connection_send_with_reply_and_block(s, q, 5000, &err) : NULL;
        const char *v = NULL;
        It i;
        if (r && p_dbus_message_iter_init(r, &i) && p_dbus_message_iter_get_arg_type(&i) == DBUS_TYPE_STRING) { p_dbus_message_iter_get_basic(&i, &v); snprintf(where, sizeof where, "%s", v); }
        if (r) p_dbus_message_unref(r);
        if (q) p_dbus_message_unref(q);
        p_dbus_connection_close(s);
        p_dbus_connection_unref(s);
    }
    p_dbus_error_free(&err);
    if (!where[0]) return NULL;
    DBusConnection *c = p_dbus_connection_open_private(where, &err);
    if (!c) { p_dbus_error_free(&err); return NULL; }
    p_dbus_connection_set_exit_on_disconnect(c, 0);
    if (!p_dbus_bus_register(c, &err)) { p_dbus_error_free(&err); p_dbus_connection_close(c); p_dbus_connection_unref(c); return NULL; }
    return c;
}

// Tells the registry about us; its answer is our parent, the desktop.
static void join_desktop(void) {
    DBusError err;
    p_dbus_error_init(&err);
    DBusMessage *q = p_dbus_message_new_method_call(A11Y "Registry", ROOT, A11Y "Socket", "Embed");
    if (!q) return;
    It i, s;
    p_dbus_message_iter_init_append(q, &i);
    add_spot(&i, NULL, NULL);
    DBusMessage *r = p_dbus_connection_send_with_reply_and_block(g_bus, q, 5000, &err);
    p_dbus_message_unref(q);
    p_dbus_error_free(&err);
    if (!r) return;
    if (p_dbus_message_iter_init(r, &i) && p_dbus_message_iter_get_arg_type(&i) == DBUS_TYPE_STRUCT) {
        const char *v = NULL;
        p_dbus_message_iter_recurse(&i, &s);
        if (p_dbus_message_iter_get_arg_type(&s) == DBUS_TYPE_STRING) { p_dbus_message_iter_get_basic(&s, &v); snprintf(g_up_bus, sizeof g_up_bus, "%s", v); }
        if (p_dbus_message_iter_next(&s) && p_dbus_message_iter_get_arg_type(&s) == DBUS_TYPE_OBJECT_PATH) { p_dbus_message_iter_get_basic(&s, &v); snprintf(g_up_path, sizeof g_up_path, "%s", v); }
    }
    p_dbus_message_unref(r);
}

static void *serve(void *arg) {
    (void)arg;
    g_bus = load_dbus() ? join_bus() : NULL;
    if (g_bus) {
        p_dbus_connection_add_filter(g_bus, on_message, NULL, NULL);
        join_desktop();
    }
    int fd = -1;
    if (g_bus) p_dbus_connection_get_unix_fd(g_bus, &fd);
    for (bool run = true; run;) {
        struct pollfd w[2] = { { .fd = g_mail_fd, .events = POLLIN }, { .fd = fd, .events = POLLIN } };
        if (g_bus && p_dbus_connection_has_messages_to_send(g_bus)) w[1].events |= POLLOUT;
        poll(w, 2, -1);
        if (w[0].revents) {
            uint64_t n;
            (void)!read(g_mail_fd, &n, 8);
            pthread_mutex_lock(&g_mail_mu);
            Mail *m = g_mail;
            g_mail = NULL;
            g_mail_end = &g_mail;
            pthread_mutex_unlock(&g_mail_mu);
            while (m) {
                Mail *next = m->next;
                Win *v = NULL;
                if (m->kind == M_STOP) run = false;
                else if (!run || !g_bus) {}
                else if (m->kind == M_GONE) drop_win(m->host);
                else if ((v = win_of(m->host))) {
                    if (m->kind == M_TREE && m->which == UI_LINUX_A11Y_CARET) take_caret(v, &m->tree);
                    else if (m->kind == M_TREE) { take_tree(v, m->which, m->tree); m->tree = (Tree){ 0 }; }
                    else if (m->kind == M_WINDOW) take_window(v, m);
                    else if (m->kind == M_SAY && m->text) object_signal(v, 0, "Announcement", "", m->polite ? 1 : 2, 0, m->text);
                }
                tree_free(&m->tree);
                free(m->text);
                free(m);
                m = next;
            }
        }
        if (g_bus) {
            // The reader's bus went away: stop answering, and wait to be told that it is over.
            if (!p_dbus_connection_read_write(g_bus, 0)) { fd = -1; if (w[1].revents) w[1].revents = 0; }
            while (p_dbus_connection_dispatch(g_bus) == DBUS_DATA_REMAINS) {}
        }
    }
    while (g_wins) drop_win(g_wins->host);
    if (g_bus) {
        p_dbus_connection_flush(g_bus);
        p_dbus_connection_close(g_bus);
        p_dbus_connection_unref(g_bus);
        g_bus = NULL;
    }
    pthread_mutex_lock(&g_mail_mu);
    g_serving = false;
    pthread_mutex_unlock(&g_mail_mu);
    // Turned on again while this one was ending.
    if (ui_linux_a11y_on()) server_start();
    return NULL;
}

static void server_start(void) {
    pthread_mutex_lock(&g_mail_mu);
    bool start = !g_serving;
    if (g_mail_fd < 0) g_mail_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (g_mail_fd < 0) start = false;
    if (start) {
        g_serving = true;
        pthread_attr_t at;
        pthread_t t;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 256u * 1024u);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&t, &at, serve, NULL) != 0) g_serving = false;
        pthread_attr_destroy(&at);
    }
    pthread_mutex_unlock(&g_mail_mu);
}

static void server_stop(void) { post((Mail){ .kind = M_STOP }); }

#else

int  ui_linux_a11y_fd(void) { return -1; }
void ui_linux_a11y_ready(void) {}
bool ui_linux_a11y_on(void) { return false; }
void ui_linux_a11y_window(uint64_t host, const char *title, bool active, float x, float y) { (void)host; (void)title; (void)active; (void)x; (void)y; }
void ui_linux_a11y_gone(uint64_t host) { (void)host; }
bool ui_linux_a11y_update(uint64_t host, int which, const UiA11yNode *nodes, uint64_t count, const uint8_t *text, uint64_t text_len, uint64_t focus) {
    (void)host; (void)which; (void)nodes; (void)count; (void)text; (void)text_len; (void)focus;
    errno = ENOSYS;
    return false;
}
bool ui_linux_a11y_announce(uint64_t host, const uint8_t *text, uint64_t len, bool polite) {
    (void)host; (void)text; (void)len; (void)polite;
    errno = ENOSYS;
    return false;
}

#endif
