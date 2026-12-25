// Encrypted DNS for programs that only know proxies. See names.h.
#include <libsoup/soup.h>
#include <stdbool.h>
#include <string.h>
#include "lists.h"
#include "names.h"

const char *const names_home[] = {"localhost", "*.localhost", "127.0.0.0/8", "::1", "*.local", "*.lan", "*.home.arpa", "*.internal", NULL};

enum { ASK_MAX = 512, KEEP_MIN = 30, KEEP_MAX = 3600, KNOWN_MAX = 2000, HELD = 30 };
struct known { GList *at; gint64 until; };

static GMutex lock;
static GHashTable *known;
static char *server, *way;

static void free_ips(gpointer l) { g_list_free_full(l, g_object_unref); }
static void free_known(gpointer p) { struct known *k = p; free_ips(k->at); g_free(k); }
static GList *copy_ips(GList *l) { return g_list_copy_deep(l, (GCopyFunc)(void (*)(void))g_object_ref, NULL); }

// The question for one name, or 0 if that is no name.
static gsize question(const char *name, guint16 type, guint8 *q) {
    static const guint8 head[12] = {0, 0, 1, 0, 0, 1};
    gsize n = sizeof head, len = strlen(name);
    if (len && name[len - 1] == '.') len--;
    if (!len || len > 253) return 0;
    memcpy(q, head, sizeof head);
    for (gsize i = 0; i <= len;) {
        gsize e = i;
        while (e < len && name[e] != '.') e++;
        if (e == i || e - i > 63) return 0;
        q[n++] = (guint8)(e - i);
        memcpy(q + n, name + i, e - i);
        n += e - i;
        i = e + 1;
    }
    q[n++] = 0; q[n++] = 0; q[n++] = (guint8)type; q[n++] = 0; q[n++] = 1;
    return n;
}

static gsize past_name(const guint8 *b, gsize n, gsize i) {
    while (i < n) {
        if (!b[i]) return i + 1;
        if (b[i] >= 0xc0) return i + 2;
        i += (gsize)b[i] + 1;
    }
    return n + 1;
}

// The name at I, which may go on elsewhere in the answer.
static bool name_at(const guint8 *b, gsize n, gsize i, char *out) {
    gsize len = 0;
    for (int jumps = 0; i < n && jumps < 20;) {
        if (!b[i]) { if (len) len--; out[len] = 0; return len > 0; }
        if (b[i] >= 0xc0) { if (i + 1 >= n) return false; i = (gsize)(b[i] & 63) << 8 | b[i + 1]; jumps++; continue; }
        if (i + b[i] >= n || len + b[i] + 1 > 254) return false;
        memcpy(out + len, b + i + 1, b[i]);
        len += b[i];
        out[len++] = '.';
        i += (gsize)b[i] + 1;
    }
    return false;
}

static HostList trackers; // under the lock

void names_block(const char *list) { g_mutex_lock(&lock); hosts_open(&trackers, list); if (known) g_hash_table_remove_all(known); g_mutex_unlock(&lock); }

// Some trackers get a name below the site they watch, which leads to one of their own. Only here can that be
// seen. A whole site that is kept by such a company is left alone, or it could not be opened.
static bool hidden_tracker(const char *asked, const char *real) {
    const char *a = soup_tld_get_base_domain(asked, NULL), *r = soup_tld_get_base_domain(real, NULL);
    if (!a || !r || !g_ascii_strcasecmp(a, r) || !g_ascii_strcasecmp(asked, a) || !g_ascii_strncasecmp(asked, "www.", 4)) return false;
    g_mutex_lock(&lock);
    bool is = hosts_have(&trackers, real) && !hosts_have(&trackers, asked);
    g_mutex_unlock(&lock);
    return is;
}

// The addresses in an answer. Names that only point to others are followed by the server.
static GList *addresses(const char *name, const guint8 *b, gsize n, guint16 type, guint32 *keep, bool *hidden) {
    if (n < 12 || (b[3] & 15)) return NULL;
    guint asked = b[4] << 8 | b[5], told = b[6] << 8 | b[7];
    gsize i = 12;
    GList *out = NULL;
    while (asked--) i = past_name(b, n, i) + 4;
    while (told--) {
        i = past_name(b, n, i);
        if (i + 10 > n) break;
        guint kind = b[i] << 8 | b[i + 1], len = b[i + 8] << 8 | b[i + 9];
        guint32 ttl = (guint32)b[i + 4] << 24 | (guint32)b[i + 5] << 16 | (guint32)b[i + 6] << 8 | b[i + 7];
        i += 10;
        if (i + len > n) break;
        char real[256];
        if (kind == 5 && name_at(b, n, i, real) && hidden_tracker(name, real)) { *hidden = true; break; }
        if (kind == type && len == (type == 1 ? 4 : 16)) {
            out = g_list_append(out, g_inet_address_new_from_bytes(b + i, type == 1 ? G_SOCKET_FAMILY_IPV4 : G_SOCKET_FAMILY_IPV6));
            *keep = MIN(*keep, ttl);
        }
        i += len;
    }
    if (*hidden) { g_list_free_full(out, g_object_unref); return NULL; }
    return out;
}

static GList *ask(const char *to, const char *name, guint16 type, guint32 *keep, bool *hidden) {
    guint8 q[ASK_MAX];
    gsize n = question(name, type, q);
    SoupMessage *m = n ? soup_message_new("POST", to) : NULL;
    if (!m) return NULL;
    // Never through the system's proxy: the session would need a name looked up to reach it.
    static GPrivate mine = G_PRIVATE_INIT(g_object_unref);
    SoupSession *s = g_private_get(&mine);
    if (!s) { s = soup_session_new_with_options("timeout", 8, "proxy-resolver", NULL, NULL); g_private_set(&mine, s); }
    GBytes *body = g_bytes_new(q, n);
    soup_message_set_request_body_from_bytes(m, "application/dns-message", body);
    soup_message_headers_replace(soup_message_get_request_headers(m), "Accept", "application/dns-message");
    soup_message_add_flags(m, SOUP_MESSAGE_NO_REDIRECT);
    GBytes *got = soup_session_send_and_read(s, m, NULL, NULL);
    gsize len = 0;
    const guint8 *b = got ? g_bytes_get_data(got, &len) : NULL;
    GList *out = b && soup_message_get_status(m) == 200 ? addresses(name, b, len, type, keep, hidden) : NULL;
    if (got) g_bytes_unref(got);
    g_bytes_unref(body);
    g_object_unref(m);
    return out;
}

static GList *look_up(const char *host) {
    GInetAddress *plain = g_inet_address_new_from_string(host);
    if (plain) return g_list_append(NULL, plain);
    char *name = g_ascii_strdown(host, -1);
    g_mutex_lock(&lock);
    struct known *k = g_hash_table_lookup(known, name);
    GList *out = k && k->until > g_get_monotonic_time() ? copy_ips(k->at) : NULL;
    char *to = g_strdup(server);
    g_mutex_unlock(&lock);
    if (!out && to) {
        guint32 keep = KEEP_MAX;
        bool hidden = false;
        out = ask(to, name, 1, &keep, &hidden);
        if (!out && !hidden) out = ask(to, name, 28, &keep, &hidden);
        g_mutex_lock(&lock);
        if (out && !g_strcmp0(to, server)) {
            if (g_hash_table_size(known) >= KNOWN_MAX) g_hash_table_remove_all(known);
            k = g_new0(struct known, 1);
            k->at = copy_ips(out);
            k->until = g_get_monotonic_time() + (gint64)MAX(keep, KEEP_MIN) * G_USEC_PER_SEC;
            g_hash_table_replace(known, g_strdup(name), k);
        }
        g_mutex_unlock(&lock);
    }
    g_free(to);
    g_free(name);
    return out;
}

struct half { GSocketConnection *from, *to; };

static gpointer pass(gpointer p) {
    struct half *h = p;
    GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(h->from));
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(h->to));
    char part[16384];
    gssize n;
    while ((n = g_input_stream_read(in, part, sizeof part, NULL, NULL)) > 0)
        if (!g_output_stream_write_all(out, part, (gsize)n, NULL, NULL, NULL)) break;
    // A side that has said all may still be listening. After a fault neither is.
    g_socket_shutdown(g_socket_connection_get_socket(h->to), n < 0, TRUE, NULL);
    if (n) g_socket_shutdown(g_socket_connection_get_socket(h->from), TRUE, TRUE, NULL);
    return NULL;
}

static bool take(GInputStream *in, guint8 *to, gsize n) { gsize got; return g_input_stream_read_all(in, to, n, &got, NULL, NULL) && got == n; }

static bool at_home(const char *host) {
    static const char *const ends[] = {"localhost", ".localhost", ".local", ".lan", ".home.arpa", ".internal", NULL};
    char *name = g_ascii_strdown(host, -1);
    bool yes = !strcmp(name, ends[0]);
    for (int i = 1; ends[i]; i++) yes |= g_str_has_suffix(name, ends[i]);
    g_free(name);
    return yes;
}

GSocketConnection *names_connect(const char *host, guint16 port, bool *known_host) {
    GSocketConnection *far = NULL;
    g_mutex_lock(&lock);
    bool safe = server && *server;
    g_mutex_unlock(&lock);
    *known_host = true;
    if (!safe || at_home(host)) {
        GSocketClient *k = g_socket_client_new();
        GError *e = NULL;
        // Without a server of the reader's own, what the system says holds, its proxy included.
        g_socket_client_set_enable_proxy(k, !safe);
        g_socket_client_set_timeout(k, 10);
        GSocketConnectable *to = g_network_address_new(host, port);
        far = g_socket_client_connect(k, to, NULL, &e);
        if (e) *known_host = e->domain != G_RESOLVER_ERROR;
        g_clear_error(&e);
        g_object_unref(to);
        g_object_unref(k);
        return far;
    }
    GList *ips = look_up(host);
    *known_host = ips != NULL;
    for (GList *i = ips; i && !far; i = i->next) {
        GSocketClient *k = g_socket_client_new();
        g_socket_client_set_enable_proxy(k, FALSE);
        g_socket_client_set_timeout(k, 10);
        GSocketAddress *a = g_inet_socket_address_new(i->data, port);
        far = g_socket_client_connect(k, G_SOCKET_CONNECTABLE(a), NULL, NULL);
        g_object_unref(a);
        g_object_unref(k);
    }
    free_ips(ips);
    return far;
}

static gpointer serve(gpointer p) {
    GSocketConnection *c = p, *far = NULL;
    GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(c));
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(c));
    guint8 b[256], len = 0, port[2];
    char host[256] = "";
    GSocket *s = g_socket_connection_get_socket(c);
    g_socket_set_timeout(s, HELD);
    if (!take(in, b, 2) || b[0] != 5 || !take(in, b + 2, b[1]) || !g_output_stream_write_all(out, "\5\0", 2, NULL, NULL, NULL)) goto end;
    if (!take(in, b, 4) || b[0] != 5 || b[1] != 1) goto end;
    if (b[3] == 3) {
        if (!take(in, &len, 1) || !take(in, (guint8 *)host, len)) goto end;
        host[len] = 0;
    } else if (b[3] == 1 || b[3] == 4) {
        if (!take(in, b, b[3] == 1 ? 4 : 16)) goto end;
        GInetAddress *a = g_inet_address_new_from_bytes(b, b[3] == 1 ? G_SOCKET_FAMILY_IPV4 : G_SOCKET_FAMILY_IPV6);
        char *t = g_inet_address_to_string(a);
        g_strlcpy(host, t, sizeof host);
        g_free(t);
        g_object_unref(a);
    } else goto end;
    if (!take(in, port, 2)) goto end;
    bool known_host;
    far = names_connect(host, (guint16)(port[0] << 8 | port[1]), &known_host);
    // 4: no such host. 5: it does not answer.
    guint8 say[10] = {5, far ? 0 : known_host ? 5 : 4, 0, 1};
    if (!g_output_stream_write_all(out, say, sizeof say, NULL, NULL, NULL) || !far) goto end;
    g_socket_set_timeout(s, 0);
    g_socket_set_timeout(g_socket_connection_get_socket(far), 0);
    struct half up = {c, far}, down = {far, c};
    GThread *t = g_thread_try_new("names-up", pass, &up, NULL);
    if (t) { pass(&down); g_thread_join(t); }
end:
    if (far) g_object_unref(far);
    g_object_unref(c);
    return NULL;
}

static gpointer listen_on(gpointer l) {
    GSocketConnection *c;
    while ((c = g_socket_listener_accept(l, NULL, NULL, NULL))) {
        GThread *t = g_thread_try_new("names", serve, c, NULL);
        if (t) g_thread_unref(t); else g_object_unref(c);
    }
    return NULL;
}

void names_ask(const char *to) {
    g_mutex_lock(&lock);
    if (!known) known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_known);
    if (g_strcmp0(server, to)) { g_hash_table_remove_all(known); g_free(server); server = g_strdup(to); }
    g_mutex_unlock(&lock);
}

const char *names_way(const char *to) {
    names_ask(to);
    if (way) return way;
    GSocketListener *l = g_socket_listener_new();
    GInetAddress *here = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
    GSocketAddress *any = g_inet_socket_address_new(here, 0), *at = NULL;
    if (g_socket_listener_add_address(l, any, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL, &at, NULL)) {
        way = g_strdup_printf("socks5://127.0.0.1:%u", g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(at)));
        g_thread_unref(g_thread_new("names-door", listen_on, l));
        g_object_unref(at);
    } else g_object_unref(l);
    g_object_unref(any);
    g_object_unref(here);
    return way;
}
