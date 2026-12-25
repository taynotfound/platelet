// See steer.h.
#include "steer.h"
#include <JavaScriptCore/JavaScript.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/random.h>
#include "names.h"

// In the library, but only declared in a header that is not installed.
typedef bool (*ShouldStop)(JSContextRef, void *);
extern void JSContextGroupSetExecutionTimeLimit(JSContextGroupRef, double, ShouldStop, void *);

enum { HOLD = 30, HEAD_MAX = 65536, HOPS_MAX = 8, LOGINS_MAX = 3 };
static const char *const NAMES[STEER_KINDS] = {"web", "alone", "own", "app"};
static const char *DEAD = "socks5://127.0.0.1:9";

static SteerHost host;
static char *folder, *door, *app_way, *ways[STEER_KINDS], words[STEER_KINDS][33];
static guint16 own_port;

// ---- Questions to the main thread

static GMutex line_lock;
static GPtrArray *lines;
static guint epoch; // counts how often everything was cut
static GMutex ask_lock;
static GCond ask_done;

static guint this_epoch(void) { g_mutex_lock(&line_lock); guint e = epoch; g_mutex_unlock(&line_lock); return e; }

SteerAsk *steer_ref(SteerAsk *a) { g_atomic_int_inc(&a->refs); return a; }

static void wipe(char *s) { if (s) { explicit_bzero(s, strlen(s)); g_free(s); } }

void steer_unref(SteerAsk *a) {
    if (!g_atomic_int_dec_and_test(&a->refs)) return;
    g_free(a->host); g_free(a->proxy); g_free(a->realm);
    wipe(a->user); wipe(a->pass);
    if (a->hops) g_ptr_array_unref(a->hops);
    g_free(a);
}

static gboolean ask_main(gpointer a) { host.ask(a); return G_SOURCE_REMOVE; }

static SteerAsk *new_ask(int who, const char *to, guint16 port) {
    static int count;
    SteerAsk *a = g_new0(SteerAsk, 1);
    a->id = (guint)g_atomic_int_add(&count, 1) + 1;
    a->who = who; a->host = g_strdup(to); a->port = port; a->refs = 1;
    return a;
}

// Waits for as long as the main thread wants to think. It sets the limit, and always answers.
static void ask(SteerAsk *a) {
    g_main_context_invoke_full(NULL, G_PRIORITY_DEFAULT, ask_main, steer_ref(a), (GDestroyNotify)steer_unref);
    g_mutex_lock(&ask_lock);
    while (!a->done) g_cond_wait(&ask_done, &ask_lock);
    g_mutex_unlock(&ask_lock);
}

static void answered(SteerAsk *a) { a->done = true; g_cond_broadcast(&ask_done); g_mutex_unlock(&ask_lock); }

void steer_answer(SteerAsk *a, int way, GPtrArray *hops) {
    g_mutex_lock(&ask_lock);
    if (a->done) { g_mutex_unlock(&ask_lock); if (hops) g_ptr_array_unref(hops); return; }
    a->way = way;
    a->hops = hops;
    a->epoch = this_epoch();
    answered(a);
}

void steer_login(SteerAsk *a, const char *user, const char *pass) {
    g_mutex_lock(&ask_lock);
    if (!a->done) { a->user = g_strdup(user); a->pass = g_strdup(user && !pass ? "" : pass); }
    answered(a);
}

typedef struct { guint id; char *host, *error; guint16 port; } News;
static gboolean tell_main(gpointer p) { News *n = p; host.told(n->id, n->host, n->port, n->error); g_free(n->host); g_free(n->error); g_free(n); return G_SOURCE_REMOVE; }
static void tell(guint id, const char *to, guint16 port, const char *error) {
    News *n = g_new(News, 1);
    *n = (News){ id, g_strdup(to), g_strdup(error), port };
    g_main_context_invoke(NULL, tell_main, n);
}

// ---- Proxies

// Names end up in lines of text, so nothing that could end a line.
static bool plain(const char *s) {
    if (!s || !*s || strlen(s) > 255) return false;
    for (const char *c = s; *c; c++) if ((guchar)*c <= ' ' || *c == 127 || strchr("/\\@\"'<>", *c)) return false;
    return true;
}

SteerHop *steer_hop(const char *kind, const char *to, int port) {
    static const struct { const char *name; int kind; } KINDS[] = { { "direct", HOP_DIRECT }, { "http", HOP_HTTP }, { "proxy", HOP_HTTP }, { "https", HOP_HTTPS }, { "socks", HOP_SOCKS5 }, { "socks5", HOP_SOCKS5 }, { "socks4", HOP_SOCKS4 } };
    for (guint i = 0; kind && i < G_N_ELEMENTS(KINDS); i++) {
        if (g_ascii_strcasecmp(kind, KINDS[i].name)) continue;
        if (KINDS[i].kind != HOP_DIRECT && (!plain(to) || port < 1 || port > 65535)) return NULL;
        SteerHop *h = g_new0(SteerHop, 1);
        h->kind = KINDS[i].kind;
        h->port = (guint16)port;
        // An address of the sixth version comes in brackets, as in links.
        if (h->kind != HOP_DIRECT) h->host = *to == '[' && g_str_has_suffix(to, "]") ? g_strndup(to + 1, strlen(to) - 2) : g_strdup(to);
        return h;
    }
    return NULL;
}

void steer_hop_free(gpointer p) { SteerHop *h = p; if (!h) return; g_free(h->host); wipe(h->user); wipe(h->pass); wipe(h->header); g_free(h); }

static char *name_hop(const SteerHop *h) { return g_strdup_printf("%d %s:%u", h->kind, h->host ? h->host : "", h->port); }

// `PROXY a:1; HTTPS b:2; DIRECT`, as these scripts answer.
static GPtrArray *read_hops(const char *text) {
    GPtrArray *out = g_ptr_array_new_with_free_func(steer_hop_free);
    char **part = g_strsplit(text, ";", HOPS_MAX * 4);
    for (char **p = part; *p && out->len < HOPS_MAX; p++) {
        char *s = g_strstrip(*p), *gap = strpbrk(s, " \t"), *to = gap ? g_strstrip(gap + 1) : NULL, *colon = to ? strrchr(to, ':') : NULL;
        if (gap) *gap = 0;
        if (!*s) continue;
        if (colon) *colon = 0;
        // In these scripts, SOCKS without a number means the fourth version.
        SteerHop *h = steer_hop(!g_ascii_strcasecmp(s, "SOCKS") ? "socks4" : s, to, colon ? atoi(colon + 1) : 0);
        if (h) g_ptr_array_add(out, h);
    }
    g_strfreev(part);
    return out;
}

// ---- The script that chooses

// It comes from the extension, or from a server the extension names, so it runs in a world with nothing in
// it but these functions, which it may replace: no page, no files, no network, and one second. Names are never looked up for it,
// as that would tell the network which hosts are visited.
static const char *PRELUDE =
    "var dnsDomainIs = (h, d) => { h = String(h).toLowerCase(); d = String(d).toLowerCase(); return h.length >= d.length && h.endsWith(d); };"
    "var isPlainHostName = h => !String(h).includes('.') && !String(h).includes(':');"
    "var localHostOrDomainIs = (h, f) => h === f || (isPlainHostName(h) && String(f).startsWith(h + '.'));"
    "var convert_addr = a => { const m = /^(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})\\.(\\d{1,3})$/.exec(a); return m && m.slice(1).every(x => x < 256) ? ((m[1] << 24) | (m[2] << 16) | (m[3] << 8) | m[4]) >>> 0 : null; };"
    "var dnsResolve = h => convert_addr(h) === null ? (String(h) === 'localhost' ? '127.0.0.1' : null) : h, dnsResolveEx = h => dnsResolve(h) || '', isResolvable = h => dnsResolve(h) !== null, isResolvableEx = isResolvable;"
    "var isInNet = (h, p, m) => { h = convert_addr(dnsResolve(h)); p = convert_addr(p); m = convert_addr(m); return h !== null && p !== null && m !== null && ((h & m) >>> 0) === ((p & m) >>> 0); };"
    "var isInNetEx = (h, r) => { const [a, n] = String(r).split('/'); const bits = +n; return isInNet(h, a, [0, 8, 16, 24].map(k => 256 - 2 ** (8 - Math.min(8, Math.max(0, bits - k)))).join('.')); };"
    "var myIpAddress = () => '127.0.0.1', myIpAddressEx = myIpAddress, dnsDomainLevels = h => String(h).split('.').length - 1, sortIpAddressList = l => l, getClientVersion = () => '1.0';"
    "var shExpMatch = (s, p) => { s = String(s); p = String(p); let i = 0, j = 0, star = -1, at = 0;"
    " while (i < s.length) { if (j < p.length && (p[j] === '?' || (p[j] === s[i] && p[j] !== '*'))) { i++; j++; } else if (p[j] === '*') { star = j++; at = i; } else if (star >= 0) { j = star + 1; i = ++at; } else return false; }"
    " while (p[j] === '*') j++; return j === p.length; };"
    "var __when = a => { const utc = a[a.length - 1] === 'GMT'; if (utc) a = a.slice(0, -1); const n = new Date(); return [a, utc ? [n.getUTCDay(), n.getUTCHours(), n.getUTCMinutes(), n.getUTCSeconds(), n.getUTCDate(), n.getUTCMonth(), n.getUTCFullYear()] : [n.getDay(), n.getHours(), n.getMinutes(), n.getSeconds(), n.getDate(), n.getMonth(), n.getFullYear()]]; };"
    "var __in = (x, a, b) => a <= b ? x >= a && x <= b : x >= a || x <= b;"
    "var weekdayRange = (...l) => { const D = ['SUN','MON','TUE','WED','THU','FRI','SAT'], [a, n] = __when(l); return __in(n[0], D.indexOf(a[0]), D.indexOf(a[1] ?? a[0])); };"
    "var timeRange = (...l) => { const [a, n] = __when(l), now = n[1] * 3600 + n[2] * 60 + n[3], s = (h, m = 0, x = 0) => h * 3600 + m * 60 + x;"
    " if (a.length === 1) return n[1] === a[0]; if (a.length === 2) return __in(now, s(a[0]), s(a[1]) - 1); if (a.length === 4) return __in(now, s(a[0], a[1]), s(a[2], a[3]) - 1); return __in(now, s(a[0], a[1], a[2]), s(a[3], a[4], a[5])); };"
    "var dateRange = (...l) => { const M = ['JAN','FEB','MAR','APR','MAY','JUN','JUL','AUG','SEP','OCT','NOV','DEC'], [a, n] = __when(l);"
    " const read = p => { const r = {}; for (const x of p) if (typeof x === 'string') r.m = M.indexOf(x); else if (x > 31) r.y = x; else r.d = x; return r; };"
    " const now = r => (r.y === undefined ? 0 : n[6] * 10000) + (r.m === undefined ? 0 : n[5] * 100) + (r.d === undefined ? 0 : n[4]), num = r => (r.y ?? 0) * 10000 + (r.m ?? 0) * 100 + (r.d ?? 0);"
    " const half = a.length > 1 && a.length % 2 === 0 ? a.length / 2 : a.length, f = read(a.slice(0, half)), t = half < a.length ? read(a.slice(half)) : f; return __in(now(f), num(f), num(t)); };"
    "var alert = () => {};";

static GMutex pac_lock;
static JSGlobalContextRef pac;
static char *pac_text;
static int pac_late;

static bool stop_script(JSContextRef c, void *u) { (void)c; (void)u; return true; }

void steer_script(const char *text) {
    g_mutex_lock(&pac_lock);
    if (g_strcmp0(text, pac_text)) {
        g_free(pac_text);
        pac_text = g_strdup(text);
        if (pac) { JSGlobalContextRelease(pac); pac = NULL; }
        pac_late = 0;
    }
    g_mutex_unlock(&pac_lock);
}

static bool run(const char *source, JSValueRef *out) {
    JSStringRef s = JSStringCreateWithUTF8CString(source);
    JSValueRef error = NULL, v = JSEvaluateScript(pac, s, NULL, NULL, 1, &error);
    JSStringRelease(s);
    if (out) *out = v;
    return v && !error;
}

// What the script says about a host, or NULL when it fails or takes too long.
static char *ask_script(const char *to, guint16 port) {
    char *out = NULL;
    g_mutex_lock(&pac_lock);
    // One that is stuck would hold every connection up for a second each.
    if (!pac_text || pac_late >= 3) { g_mutex_unlock(&pac_lock); return NULL; }
    gint64 from = g_get_monotonic_time();
    bool ok = true;
    if (!pac) {
        JSContextGroupRef group = JSContextGroupCreate();
        JSContextGroupSetExecutionTimeLimit(group, 1.0, stop_script, NULL);
        pac = JSGlobalContextCreateInGroup(group, NULL);
        JSContextGroupRelease(group);
        ok = run(PRELUDE, NULL) && run(pac_text, NULL);
        // Half a script must not decide later.
        if (!ok) { JSGlobalContextRelease(pac); pac = NULL; }
    }
    if (ok) {
        bool six = strchr(to, ':') != NULL, usual = port == 443 || port == 80;
        char *at = usual ? g_strdup("") : g_strdup_printf(":%u", port);
        // `to` is a name that passed `plain`, so it cannot end the text it stands in.
        char *call = g_strdup_printf("(r => r === '' ? 'DIRECT' : r)(FindProxyForURL('%s://%s%s%s%s/', '%s'))", port == 80 ? "http" : "https", six ? "[" : "", to, six ? "]" : "", at, to);
        JSValueRef v = NULL;
        if (run(call, &v) && JSValueIsString(pac, v)) {
            JSStringRef s = JSValueToStringCopy(pac, v, NULL);
            size_t n = s ? JSStringGetMaximumUTF8CStringSize(s) : 0;
            if (n && n < HEAD_MAX) { out = g_malloc(n); JSStringGetUTF8CString(s, out, n); }
            if (s) JSStringRelease(s);
        }
        g_free(at); g_free(call);
    }
    if (g_get_monotonic_time() - from > 900000) pac_late++; else if (out) pac_late = 0;
    g_mutex_unlock(&pac_lock);
    return out;
}

// ---- Connections

typedef struct { GSocket *near, *far; int who; } Line;

static void shut(GSocket *s) { if (s) g_socket_shutdown(s, TRUE, TRUE, NULL); }

void steer_cut(void) {
    g_mutex_lock(&line_lock);
    epoch++;
    for (guint i = 0; lines && i < lines->len; i++) { Line *l = lines->pdata[i]; if (l->who != STEER_OWN) { shut(l->near); shut(l->far); } }
    g_mutex_unlock(&line_lock);
}

// The logins proxies took, by proxy. They live here and nowhere else.
static GMutex login_lock;
static GHashTable *logins;
static void free_login(gpointer s) { wipe(s); }

void steer_forget(void) { g_mutex_lock(&login_lock); if (logins) g_hash_table_remove_all(logins); g_mutex_unlock(&login_lock); }

static char *known_login(const char *proxy) {
    g_mutex_lock(&login_lock);
    char *s = logins ? g_strdup(g_hash_table_lookup(logins, proxy)) : NULL;
    g_mutex_unlock(&login_lock);
    return s;
}

static void keep_login(const char *proxy, const char *login) {
    g_mutex_lock(&login_lock);
    if (!logins) logins = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_login);
    if (login) g_hash_table_replace(logins, g_strdup(proxy), g_strdup(login)); else g_hash_table_remove(logins, proxy);
    g_mutex_unlock(&login_lock);
}

// Reads up to the empty line that ends an HTTP head, and not a byte more.
static char *read_head(GInputStream *in, const char *begun) {
    GString *s = g_string_new(begun);
    char c;
    while (s->len < HEAD_MAX && g_input_stream_read(in, &c, 1, NULL, NULL) == 1) {
        g_string_append_c(s, c);
        if (c == '\n' && g_str_has_suffix(s->str, "\r\n\r\n")) return g_string_free(s, FALSE);
    }
    explicit_bzero(s->str, s->len);
    g_string_free(s, TRUE);
    return NULL;
}

// The value of a header in a head, or NULL.
static char *header(const char *head, const char *name) {
    size_t n = strlen(name);
    for (const char *l = strstr(head, "\r\n"); l && l[2] && l[2] != '\r'; l = strstr(l + 2, "\r\n"))
        if (!g_ascii_strncasecmp(l + 2, name, n) && l[2 + n] == ':') return g_strstrip(g_strndup(l + 3 + n, strcspn(l + 3 + n, "\r\n")));
    return NULL;
}

static bool say(GIOStream *s, const char *text) { return g_output_stream_write_all(g_io_stream_get_output_stream(s), text, strlen(text), NULL, NULL, NULL); }

static char *authority(const char *to, guint16 port) { return g_strdup_printf(strchr(to, ':') ? "[%s]:%u" : "%s:%u", to, port); }

// A request for a plain page, written for its server, or with `whole` for a proxy that takes no tunnels to
// such pages. Only one request goes over the line then, as the next would need the same work.
static char *rewrite(const char *head, const char *to, guint16 port, bool whole, const char *login) {
    size_t n = strcspn(head, " ");
    const char *what = head + n + (head[n] == ' ');
    if (g_str_has_prefix(what, "http://")) { what += 7; what += strcspn(what, "/ ?"); }
    size_t m = strcspn(what, " \r");
    char *at = authority(to, port);
    GString *s = g_string_new_len(head, (gssize)n);
    g_string_append_printf(s, " %s%s%s%.*s HTTP/1.1\r\n", whole ? "http://" : "", whole ? at : "", *what == '/' ? "" : "/", (int)m, what);
    g_free(at);
    static const char *const OUT[] = {"proxy-connection:", "proxy-authorization:", "connection:", "keep-alive:"};
    for (const char *l = strstr(head, "\r\n"); l && l[2] && l[2] != '\r'; l = strstr(l + 2, "\r\n")) {
        bool drop = false;
        for (guint i = 0; i < G_N_ELEMENTS(OUT); i++) drop |= !g_ascii_strncasecmp(l + 2, OUT[i], strlen(OUT[i]));
        if (!drop) g_string_append_printf(s, "%.*s\r\n", (int)strcspn(l + 2, "\r\n"), l + 2);
    }
    if (whole && login) g_string_append_printf(s, "Proxy-Authorization: %s\r\n", login);
    g_string_append(s, "Connection: close\r\n\r\n");
    return g_string_free(s, FALSE);
}

typedef struct { GSocketConnection *wire; GIOStream *far; bool whole, sealed; char *login, *hop; } Far;

static void end_far(Far *f) {
    g_clear_object(&f->far);
    g_clear_object(&f->wire);
    f->whole = f->sealed = false;
}

static bool reach(Far *f, const SteerHop *h) {
    bool known;
    f->wire = names_connect(h->host, h->port, &known);
    if (!f->wire) return false;
    GSocket *s = g_socket_connection_get_socket(f->wire);
    g_socket_set_timeout(s, HOLD);
    g_socket_set_keepalive(s, TRUE);
    if (h->kind != HOP_HTTPS) { f->far = g_object_ref(G_IO_STREAM(f->wire)); return true; }
    GSocketConnectable *name = g_network_address_new(h->host, h->port);
    // Nobody may stand in for the proxy: a certificate that does not fit ends the attempt.
    GIOStream *tls = g_tls_client_connection_new(G_IO_STREAM(f->wire), name, NULL);
    g_object_unref(name);
    if (!tls) return false;
    const char *speaks[] = {"http/1.1", NULL};
    g_tls_connection_set_advertised_protocols(G_TLS_CONNECTION(tls), speaks);
    // Some end the line without saying goodbye. What travels inside has its own end.
    g_tls_connection_set_require_close_notify(G_TLS_CONNECTION(tls), FALSE);
    f->far = tls;
    f->sealed = true;
    return g_tls_connection_handshake(G_TLS_CONNECTION(tls), NULL, NULL);
}

static bool through_socks(Far *f, const SteerHop *h, const char *to, guint16 port) {
    GInetSocketAddress *a = G_INET_SOCKET_ADDRESS(g_socket_connection_get_remote_address(f->wire, NULL));
    GProxy *p = g_proxy_get_default_for_protocol(h->kind == HOP_SOCKS5 ? "socks5" : "socks4a");
    if (!a || !p) { g_clear_object(&a); g_clear_object(&p); return false; }
    // The proxy gets the name itself, so that nobody else is asked for it.
    GProxyAddress *way = G_PROXY_ADDRESS(g_proxy_address_new(g_inet_socket_address_get_address(a), h->port, h->kind == HOP_SOCKS5 ? "socks5" : "socks4a", to, port, h->user, h->pass));
    GIOStream *s = g_proxy_connect(p, f->far, way, NULL, NULL);
    g_object_unref(way); g_object_unref(p); g_object_unref(a);
    if (!s) return false;
    g_object_unref(f->far);
    f->far = s;
    return true;
}

static char *basic(const char *user, const char *pass) {
    char *both = g_strdup_printf("%s:%s", user, pass), *text = g_base64_encode((guchar *)both, strlen(both)), *all = g_strdup_printf("Basic %s", text);
    wipe(both); wipe(text);
    return all;
}

// The login the extension has for this proxy, or NULL.
static char *ask_login(int who, const SteerHop *h, const char *to, guint16 port, const char *realm, int tries, guint *id) {
    SteerAsk *a = new_ask(who, to, port);
    if (*id) a->id = *id; else *id = a->id;
    a->proxy = g_strdup(h->host); a->proxy_port = h->port; a->secure = h->kind == HOP_HTTPS; a->realm = g_strdup(realm); a->tries = tries;
    ask(a);
    char *login = a->user ? basic(a->user, a->pass) : NULL;
    steer_unref(a);
    return login;
}

static bool one_line(const char *s) { return s && *s && !strpbrk(s, "\r\n"); }

static bool through_http(Far *f, const SteerHop *h, const char *to, guint16 port, int who) {
    char *name = name_hop(h), *at = authority(to, port), *login = one_line(h->header) ? g_strdup(h->header) : h->user ? basic(h->user, h->pass ? h->pass : "") : known_login(name);
    bool ok = false, asked = false;
    guint id = 0;
    for (int tries = 0; !ok && tries <= LOGINS_MAX; tries++) {
        if (!f->far && !reach(f, h)) break;
        char *line = g_strdup_printf("CONNECT %s HTTP/1.1\r\nHost: %s\r\n%s%s%s\r\n", at, at, login ? "Proxy-Authorization: " : "", login ? login : "", login ? "\r\n" : "");
        bool sent = say(f->far, line);
        wipe(line);
        char *head = sent ? read_head(g_io_stream_get_input_stream(f->far), NULL) : NULL;
        int code = head && g_str_has_prefix(head, "HTTP/1.") && strlen(head) > 12 ? atoi(head + 9) : 0;
        if (code >= 200 && code < 300) ok = true;
        else if (code == 407 && tries < LOGINS_MAX) {
            // Many proxies hang up after this, so the next try has a line of its own.
            end_far(f);
            keep_login(name, NULL);
            char *want = header(head, "Proxy-Authenticate"), *realm = want ? strstr(want, "realm=\"") : NULL;
            if (realm) { realm += 7; realm[strcspn(realm, "\"")] = 0; }
            wipe(login);
            login = !want || !g_ascii_strncasecmp(want, "Basic", 5) ? ask_login(who, h, to, port, realm ? realm : "", tries, &id) : NULL;
            asked = login != NULL;
            g_free(want);
            if (!login) { g_free(head); break; }
        } else if (code >= 400 && code != 407 && port == 80) {
            // It opens tunnels to safe pages only. Plain ones it fetches itself when asked in the old manner.
            end_far(f);
            if (!login) { login = ask_login(who, h, to, port, "", tries, &id); asked = login != NULL; }
            ok = f->whole = reach(f, h);
            if (ok) f->login = g_strdup(login);
            g_free(head);
            break;
        } else { g_free(head); break; }
        g_free(head);
    }
    if (ok && asked) keep_login(name, login);
    if (id) tell(id, to, port, ok ? NULL : "net::ERR_TUNNEL_CONNECTION_FAILED");
    wipe(login);
    g_free(name); g_free(at);
    return ok;
}

// Which way to go, as hops, or NULL for none.
static GPtrArray *find_way(int who, const char *to, guint16 port, guint *when) {
    GPtrArray *hops = NULL;
    SteerAsk *a = new_ask(who, to, port);
    ask(a);
    if (when) *when = a->epoch;
    if (a->way == WAY_DIRECT) { hops = g_ptr_array_new_with_free_func(steer_hop_free); g_ptr_array_add(hops, steer_hop("direct", NULL, 0)); }
    else if (a->way == WAY_HOPS) { hops = a->hops; a->hops = NULL; }
    else if (a->way == WAY_SCRIPT) { char *s = ask_script(to, port); if (s) hops = read_hops(s); g_free(s); }
    steer_unref(a);
    if (hops && !hops->len) { g_ptr_array_unref(hops); hops = NULL; }
    return hops;
}

static bool this_machine(const char *to) {
    GInetAddress *a = g_inet_address_new_from_string(to);
    char *name = g_ascii_strdown(to, -1);
    bool yes = a ? g_inet_address_get_is_loopback(a) : !strcmp(name, "localhost") || g_str_has_suffix(name, ".localhost");
    g_free(name);
    g_clear_object(&a);
    return yes;
}

// 0 when connected, and otherwise the word SOCKS has for it.
static guint8 connect_to(Far *f, int who, const char *to, guint16 port, guint *when) {
    bool known = true;
    GPtrArray *hops;
    if (this_machine(to)) { hops = g_ptr_array_new_with_free_func(steer_hop_free); g_ptr_array_add(hops, steer_hop("direct", NULL, 0)); }
    else hops = find_way(who, to, port, when);
    if (!hops) return 2;
    guint8 word = 1;
    for (guint i = 0; i < hops->len && word; i++) {
        const SteerHop *h = hops->pdata[i];
        // Extensions may name a direct way as the last resort. It would show who is visiting whom just when
        // the proxy is down, so it only counts where it comes first.
        if (h->kind == HOP_DIRECT) {
            if (i) continue;
            f->wire = names_connect(to, port, &known);
            if (f->wire) { f->far = g_object_ref(G_IO_STREAM(f->wire)); word = 0; } else word = known ? 5 : 4;
            if (word) break;
        } else {
            bool ok = h->kind == HOP_HTTP || h->kind == HOP_HTTPS ? through_http(f, h, to, port, who) : reach(f, h) && through_socks(f, h, to, port);
            if (ok) word = 0;
            else { end_far(f); tell(0, h->host, h->port, "net::ERR_PROXY_CONNECTION_FAILED"); }
        }
        if (!word) f->hop = name_hop(h);
    }
    g_ptr_array_unref(hops);
    return word;
}

// Whether a new request would still go the way this connection went.
static bool still_right(int who, const char *to, guint16 port, const char *hop) {
    if (this_machine(to)) return true;
    GPtrArray *hops = find_way(who, to, port, NULL);
    bool ok = false;
    for (guint i = 0; hops && !ok && i < hops->len; i++) {
        const SteerHop *h = hops->pdata[i];
        char *name = name_hop(h);
        ok = !strcmp(name, hop) && (h->kind != HOP_DIRECT || i == 0);
        g_free(name);
    }
    if (hops) g_ptr_array_unref(hops);
    return ok;
}

typedef struct { GIOStream *from, *to; GSocket *from_wire, *to_wire; gint64 *last; const char *host, *hop; guint16 port; int who; bool up, sealed; } Half;

static gpointer pass(gpointer p) {
    Half *h = p;
    GInputStream *in = g_io_stream_get_input_stream(h->from);
    GOutputStream *out = g_io_stream_get_output_stream(h->to);
    char part[16384];
    gssize n;
    bool cut = false;
    while ((n = g_input_stream_read(in, part, sizeof part, NULL, NULL)) > 0) {
        gint64 now = g_get_monotonic_time(), last = __atomic_exchange_n(h->last, now, __ATOMIC_RELAXED);
        // After a pause this is likely a new request on an old connection, and the way may have changed
        // since. The browser tries again when the connection ends here.
        if (h->up && now - last > 2 * G_USEC_PER_SEC && !still_right(h->who, h->host, h->port, h->hop)) { cut = true; break; }
        if (!g_output_stream_write_all(out, part, (gsize)n, NULL, NULL, NULL)) { cut = true; break; }
    }
    // The browser may have said all and still listen, unless the line is sealed: that has no half end.
    if (h->up && !cut && n == 0 && !h->sealed) g_socket_shutdown(h->to_wire, FALSE, TRUE, NULL);
    else if (!h->up && !cut && n == 0) { g_socket_shutdown(h->to_wire, FALSE, TRUE, NULL); shut(h->from_wire); }
    else { shut(h->from_wire); shut(h->to_wire); }
    return NULL;
}

static bool take(GInputStream *in, guint8 *to, gsize n) { gsize got; return g_input_stream_read_all(in, to, n, &got, NULL, NULL) && got == n; }

static int who_is(const char *name, const char *word) {
    int who = -1;
    for (int i = 0; i < STEER_KINDS; i++) if (!strcmp(name, NAMES[i]) && strlen(word) == 32) {
        guint differ = 0;
        for (int j = 0; j < 32; j++) differ |= (guint)(words[i][j] ^ word[j]);
        if (!differ) who = i;
    }
    return who;
}

// SOCKS5 with a name and a password: other programs and other people on this computer can reach the door too,
// and without it they could use the proxy the reader pays for. Web pages cannot speak this at all.
static int greet_socks(GInputStream *in, GOutputStream *out, char *to, guint16 *port) {
    guint8 b[512], n = 0;
    if (!take(in, &n, 1) || !take(in, b, n)) return -1;
    if (!memchr(b, 2, n)) { g_output_stream_write_all(out, "\5\377", 2, NULL, NULL, NULL); return -1; }
    char name[256], word[256];
    if (!g_output_stream_write_all(out, "\5\2", 2, NULL, NULL, NULL) || !take(in, b, 2) || b[0] != 1) return -1;
    n = b[1];
    if (!take(in, (guint8 *)name, n) || !take(in, b, 1)) return -1;
    name[n] = 0;
    n = b[0];
    if (!take(in, (guint8 *)word, n)) return -1;
    word[n] = 0;
    int who = who_is(name, word);
    if (!g_output_stream_write_all(out, who < 0 ? "\1\1" : "\1\0", 2, NULL, NULL, NULL) || who < 0) return -1;
    if (!take(in, b, 4) || b[0] != 5 || b[1] != 1) return -1;
    guint8 kind = b[3];
    if (kind == 3) {
        if (!take(in, &n, 1) || !take(in, (guint8 *)to, n)) return -1;
        to[n] = 0;
    } else if (kind == 1 || kind == 4) {
        if (!take(in, b, kind == 1 ? 4 : 16)) return -1;
        GInetAddress *a = g_inet_address_new_from_bytes(b, kind == 1 ? G_SOCKET_FAMILY_IPV4 : G_SOCKET_FAMILY_IPV6);
        char *t = g_inet_address_to_string(a);
        g_strlcpy(to, t, 256);
        g_free(t);
        g_object_unref(a);
    } else return -1;
    if (!take(in, b, 2)) return -1;
    *port = (guint16)(b[0] << 8 | b[1]);
    return who;
}

// The engine for calls knows logins only for proxies that speak HTTP. Returns the head of a request for a
// plain page in `page`, which is then passed on.
static int greet_http(GIOStream *c, char first, char *to, guint16 *port, char **page) {
    char begun[2] = {first, 0}, *head = read_head(g_io_stream_get_input_stream(c), begun);
    if (!head) return -1;
    char *login = header(head, "Proxy-Authorization");
    int who = -1;
    if (login && !g_ascii_strncasecmp(login, "Basic ", 6)) {
        gsize n = 0;
        guchar *raw = g_base64_decode(login + 6, &n);
        char *both = g_strndup((char *)raw, n), *colon = strchr(both, ':');
        if (colon) { *colon = 0; who = who_is(both, colon + 1); }
        g_free(raw); g_free(both);
    }
    g_free(login);
    if (who < 0) { say(c, "HTTP/1.1 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"Platelet\"\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"); g_free(head); return -1; }
    bool tunnel = g_str_has_prefix(head, "CONNECT ");
    const char *at = strchr(head, ' ') + 1;
    if (!tunnel) at = g_str_has_prefix(at, "http://") ? at + 7 : "";
    char *place = g_strndup(at, strcspn(at, "/ ?\r")), *colon = strrchr(place, ':');
    if (colon && !strchr(colon, ']')) { *colon = 0; *port = (guint16)atoi(colon + 1); } else *port = 80;
    size_t n = strlen(place);
    if (*place == '[' && n > 2) g_strlcpy(to, place + 1, MIN(n - 1, 256)); else g_strlcpy(to, place, 256);
    g_free(place);
    if (tunnel) g_free(head); else *page = head;
    return who;
}

static gpointer serve(gpointer p) {
    GSocketConnection *c = p;
    GIOStream *near = G_IO_STREAM(c);
    GInputStream *in = g_io_stream_get_input_stream(near);
    GOutputStream *out = g_io_stream_get_output_stream(near);
    GSocket *s = g_socket_connection_get_socket(c);
    g_socket_set_timeout(s, HOLD);
    char to[256] = "", *page = NULL;
    guint8 first = 0;
    guint16 port = 0;
    Far f = {0};
    int who = -1;
    if (take(in, &first, 1)) who = first == 5 ? greet_socks(in, out, to, &port) : g_ascii_isupper(first) ? greet_http(near, (char)first, to, &port, &page) : -1;
    if (who < 0) goto end;
    guint now = this_epoch();
    guint8 word = plain(to) && port ? connect_to(&f, who, to, port, &now) : 1;
    Line *l = NULL;
    if (!word) {
        g_mutex_lock(&line_lock);
        // Who steers has changed while this was being connected.
        if (now != epoch && who != STEER_OWN) word = 2;
        else {
            l = g_new(Line, 1);
            *l = (Line){ s, g_socket_connection_get_socket(f.wire), who };
            g_ptr_array_add(lines, l);
        }
        g_mutex_unlock(&line_lock);
    }
    bool ok;
    if (first == 5) { guint8 told[10] = {5, word, 0, 1}; ok = g_output_stream_write_all(out, told, sizeof told, NULL, NULL, NULL); }
    // A page that could not be fetched gets no answer, as Chromium would show ours in the page's place.
    else ok = say(near, word && page ? "" : word ? "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" : page ? "" : "HTTP/1.1 200 OK\r\n\r\n");
    if (ok && !word) {
        if (f.whole && !page) page = read_head(in, NULL);
        if (page) { char *head = rewrite(page, to, port, f.whole, f.login); ok = say(f.far, head); wipe(head); } else ok = !f.whole;
    }
    if (ok && !word) {
        GSocket *far = g_socket_connection_get_socket(f.wire);
        g_socket_set_timeout(s, 0);
        g_socket_set_timeout(far, 0);
        gint64 last = g_get_monotonic_time();
        Half up = {near, f.far, s, far, &last, to, f.hop, port, who, true, f.sealed}, down = {f.far, near, far, s, &last, to, f.hop, port, who, false, f.sealed};
        GThread *t = g_thread_try_new("steer-up", pass, &up, NULL);
        if (t) { pass(&down); g_thread_join(t); }
    }
    if (l) { g_mutex_lock(&line_lock); g_ptr_array_remove_fast(lines, l); g_mutex_unlock(&line_lock); g_free(l); }
end:
    g_free(page); g_free(f.hop); wipe(f.login);
    end_far(&f);
    g_object_unref(c);
    return NULL;
}

static gpointer listen_on(gpointer l) {
    GSocketConnection *c;
    while ((c = g_socket_listener_accept(l, NULL, NULL, NULL))) {
        GThread *t = g_thread_try_new("steer", serve, c, NULL);
        if (t) g_thread_unref(t); else g_object_unref(c);
    }
    return NULL;
}

static bool new_word(char *to) {
    guint8 raw[16];
    if (getrandom(raw, sizeof raw, 0) != sizeof raw) return false;
    for (guint i = 0; i < sizeof raw; i++) g_snprintf(to + i * 2, 3, "%02x", raw[i]);
    return true;
}

static void open_door(void) {
    static bool tried;
    if (tried) return;
    tried = true;
    lines = g_ptr_array_new();
    for (int i = 0; i < STEER_KINDS; i++) if (!new_word(words[i])) return;
    GSocketListener *l = g_socket_listener_new();
    GInetAddress *here = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
    GSocketAddress *any = g_inet_socket_address_new(here, 0), *at = NULL;
    if (g_socket_listener_add_address(l, any, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL, &at, NULL)) {
        own_port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(at));
        for (int i = 0; i < STEER_KINDS; i++) ways[i] = g_strdup_printf("socks5://%s:%s@127.0.0.1:%u", NAMES[i], words[i], own_port);
        app_way = g_strdup_printf("http://%s:%s@127.0.0.1:%u", NAMES[STEER_APP], words[STEER_APP], own_port);
        // The folder is private, on no disk where the system keeps it in memory, and goes when Platelet ends.
        char *file = g_build_filename(folder, "steer", NULL);
        if (g_file_set_contents_full(file, ways[STEER_APP], -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL)) door = file; else g_free(file);
        g_thread_unref(g_thread_new("steer-door", listen_on, l));
        g_object_unref(at);
    } else g_object_unref(l);
    g_object_unref(any);
    g_object_unref(here);
}

const char *steer_way(int who) { open_door(); return ways[who] ? ways[who] : DEAD; }
const char *steer_door(void) { open_door(); return door ? door : "/nonexistent"; }
const char *steer_app_way(void) { open_door(); return app_way ? app_way : "http://127.0.0.1:9"; }

void steer_start(const SteerHost *h, const char *where) { host = *h; folder = g_strdup(where); }
