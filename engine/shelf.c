// Page storage (`localStorage`) of other browsers. Some sites keep their sign-in there and not in cookies.
//
// Firefox has a small database for each site. Chromium has one LevelDB for all: sorted tables and a log, in which the
// entry with the highest number counts. All of it is read as if written by a stranger, so every length is checked.
#include "shelf.h"
#include <openssl/crypto.h>
#include <string.h>

enum { PAIRS = 4000, FILES = 2000 };
#define PAIR_BYTES ((gsize)6 << 20)

static void wipe(gpointer p) { if (p) { OPENSSL_cleanse(p, strlen(p)); g_free(p); } }
static void free_shelf(gpointer p) { Shelf *s = p; g_free(s->origin); g_ptr_array_unref(s->pairs); g_free(s); }

static bool wanted(const char *origin, char **sites, const char *(*site_of)(const char *)) {
    if (!g_str_has_prefix(origin, "https://")) return false;
    const char *host = origin + 8;
    if (!*host || strlen(host) > 253) return false;
    for (const char *c = host; *c; c++) if (!g_ascii_isalnum(*c) && *c != '.' && *c != '-') return false;
    return g_strv_contains((const char *const *)sites, site_of(host));
}

static void add(GPtrArray *to, const char *origin, char *key, char *value) {
    Shelf *s = NULL;
    for (guint i = 0; i < to->len; i++) if (!strcmp(((Shelf *)to->pdata[i])->origin, origin)) s = to->pdata[i];
    if (key && value && !s) {
        s = g_new0(Shelf, 1);
        s->origin = g_strdup(origin);
        s->pairs = g_ptr_array_new_with_free_func(wipe);
        g_ptr_array_add(to, s);
    }
    if (!key || !value || s->pairs->len >= PAIRS * 2) { wipe(key); wipe(value); return; }
    g_ptr_array_add(s->pairs, key);
    g_ptr_array_add(s->pairs, value);
}

// ---- Firefox

static void read_fox(GPtrArray *to, const char *folder, char **sites, const char *(*site_of)(const char *)) {
    char *all = g_build_filename(folder, "storage", "default", NULL);
    GDir *d = g_dir_open(all, 0, NULL);
    for (const char *name; d && (name = g_dir_read_name(d));) {
        // With ^ it belongs to a container, or to a page inside another.
        if (!g_str_has_prefix(name, "https+++") || strchr(name, '^')) continue;
        char *origin = g_strconcat("https://", name + 8, NULL);
        char *file = g_build_filename(all, name, "ls", "data.sqlite", NULL);
        sqlite3 *q = wanted(origin, sites, site_of) && g_file_test(file, G_FILE_TEST_IS_REGULAR) ? db_borrow(file) : NULL;
        sqlite3_stmt *s = NULL;
        if (q && sqlite3_prepare_v2(q, "SELECT key, value, conversion_type, compression_type FROM data", -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
            const char *key = (const char *)sqlite3_column_text(s, 0);
            const uint8_t *b = sqlite3_column_blob(s, 1);
            gsize n = (gsize)sqlite3_column_bytes(s, 1);
            GByteArray *open = g_byte_array_new();
            bool ok = key && g_utf8_validate(key, -1, NULL) && n <= PAIR_BYTES;
            if (ok && sqlite3_column_int(s, 3) == 1) ok = snappy(b, n, open); else if (ok && n) g_byte_array_append(open, b, (guint)n);
            char *value = NULL;
            if (ok && sqlite3_column_int(s, 2) == 1) { if (g_utf8_validate((char *)open->data, open->len, NULL) || !open->len) value = g_strndup(open->len ? (char *)open->data : "", open->len); }
            else if (ok) value = g_convert((char *)open->data, open->len & ~1u, "UTF-8", "UTF-16LE", NULL, NULL, NULL);
            if (open->len) OPENSSL_cleanse(open->data, open->len);
            g_byte_array_unref(open);
            add(to, origin, g_strdup(ok ? key : NULL), value);
        }
        sqlite3_finalize(s);
        sqlite3_close(q);
        g_free(file);
        g_free(origin);
    }
    if (d) g_dir_close(d);
    g_free(all);
}

// ---- Chromium

typedef struct { guint64 seq; bool gone; char *value; gsize n; } Entry;
typedef struct { GHashTable *found; char **sites; const char *(*site_of)(const char *); } Table;
static void free_entry(gpointer p) { Entry *e = p; if (e->value) { OPENSSL_cleanse(e->value, e->n); g_free(e->value); } g_free(e); }

static guint64 le64(const uint8_t *b) { guint64 n = 0; for (int i = 7; i >= 0; i--) n = n << 8 | b[i]; return n; }
static uint32_t le32(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
// A number in 7-bit pieces. False at the end of the data.
static bool number(const uint8_t *b, gsize n, gsize *at, guint64 *out) {
    *out = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (*at >= n) return false;
        uint8_t c = b[(*at)++];
        *out |= (guint64)(c & 127) << shift;
        if (!(c & 128)) return true;
    }
    return false;
}

// A key is `_ORIGIN\0` and the page's own key.
static void entry(Table *t, const uint8_t *key, gsize n, guint64 seq, bool gone, const uint8_t *value, gsize size) {
    const uint8_t *end = n > 9 && key[0] == '_' ? memchr(key, 0, n) : NULL;
    if (!end || end - key > 300 || (gsize)(end - key) + 2 > n || size > PAIR_BYTES || g_hash_table_size(t->found) > 200000) return;
    if (!wanted((const char *)key + 1, t->sites, t->site_of)) return;
    GBytes *name = g_bytes_new(key, n);
    Entry *had = g_hash_table_lookup(t->found, name);
    if (had && had->seq >= seq) { g_bytes_unref(name); return; }
    Entry *e = g_new0(Entry, 1);
    e->seq = seq; e->gone = gone; e->n = size;
    e->value = gone ? NULL : g_memdup2(value, size);
    g_hash_table_replace(t->found, name, e);
}

typedef void (*Each)(Table *t, const uint8_t *file, gsize n, const uint8_t *key, gsize kn, const uint8_t *value, gsize vn);

static void block(Table *t, const uint8_t *file, gsize n, guint64 at, guint64 size, Each each) {
    if (at > n || size > n - at || n - at - size < 5) return;
    GByteArray *open = NULL;
    const uint8_t *b = file + at;
    uint8_t kind = b[size];
    if (kind == 1) {
        open = g_byte_array_new();
        if (!snappy(b, size, open)) { g_byte_array_unref(open); return; }
        b = open->data; size = open->len;
    } else if (kind) return;
    if (size >= 4) {
        guint64 marks = le32(b + size - 4), end = marks * 4 + 4 <= size ? size - marks * 4 - 4 : 0;
        GByteArray *key = g_byte_array_new();
        for (gsize i = 0; i < end;) {
            guint64 same, more, len;
            if (!number(b, end, &i, &same) || !number(b, end, &i, &more) || !number(b, end, &i, &len)) break;
            if (same > key->len || more > end - i || len > end - i - more || same + more > 1 << 20) break;
            g_byte_array_set_size(key, (guint)same);
            if (more) g_byte_array_append(key, b + i, (guint)more);
            i += more;
            each(t, file, n, key->data, key->len, b + i, len);
            i += len;
        }
        g_byte_array_unref(key);
    }
    if (open) g_byte_array_unref(open);
}

static void on_pair(Table *t, const uint8_t *file, gsize n, const uint8_t *key, gsize kn, const uint8_t *value, gsize vn) {
    (void)file; (void)n;
    if (kn < 8) return;
    guint64 tail = le64(key + kn - 8);
    entry(t, key, kn - 8, tail >> 8, !(tail & 255), value, vn);
}
static void on_index(Table *t, const uint8_t *file, gsize n, const uint8_t *key, gsize kn, const uint8_t *value, gsize vn) {
    (void)key; (void)kn;
    gsize i = 0;
    guint64 at, size;
    if (number(value, vn, &i, &at) && number(value, vn, &i, &size)) block(t, file, n, at, size, on_pair);
}

static void read_table(Table *t, const uint8_t *b, gsize n) {
    if (n < 48 || le64(b + n - 8) != 0xdb4775248b80fb57ull) return;
    const uint8_t *foot = b + n - 48;
    gsize i = 0;
    guint64 skip, at, size;
    if (number(foot, 40, &i, &skip) && number(foot, 40, &i, &skip) && number(foot, 40, &i, &at) && number(foot, 40, &i, &size)) block(t, b, n, at, size, on_index);
}

static void batch(Table *t, const uint8_t *b, gsize n) {
    if (n < 12) return;
    guint64 seq = le64(b);
    gsize i = 12;
    for (uint32_t left = le32(b + 8); left && i < n; left--, seq++) {
        uint8_t kind = b[i++];
        guint64 kn, vn = 0;
        if (kind > 1 || !number(b, n, &i, &kn) || kn > n - i) return;
        const uint8_t *key = b + i;
        i += kn;
        if (kind && (!number(b, n, &i, &vn) || vn > n - i)) return;
        entry(t, key, kn, seq, !kind, b + i, vn);
        i += vn;
    }
}

static void read_log(Table *t, const uint8_t *b, gsize n) {
    GByteArray *whole = g_byte_array_new();
    for (gsize i = 0; i + 7 <= n;) {
        gsize room = 32768 - i % 32768;
        if (room < 7) { i += room; continue; }
        gsize len = b[i + 4] | (gsize)b[i + 5] << 8;
        uint8_t kind = b[i + 6];
        if (!kind && !len) { i += room; continue; }
        if (len > room - 7 || len > n - i - 7) break;
        if (kind == 1 || kind == 2) g_byte_array_set_size(whole, 0);
        if (len && whole->len < 64u << 20) g_byte_array_append(whole, b + i + 7, (guint)len);
        if (kind == 1 || kind == 4) batch(t, whole->data, whole->len);
        i += 7 + len;
    }
    g_byte_array_unref(whole);
}

// Text is marked as 16-bit or as Latin-1.
static char *text(const uint8_t *b, gsize n) {
    if (!n || b[0] > 1) return NULL;
    char *s = g_convert((const char *)b + 1, (gssize)(b[0] ? n - 1 : (n - 1) & ~(gsize)1), "UTF-8", b[0] ? "ISO-8859-1" : "UTF-16LE", NULL, NULL, NULL);
    return s;
}

static void read_chrome(GPtrArray *to, const char *folder, char **sites, const char *(*site_of)(const char *)) {
    char *all = g_build_filename(folder, "Local Storage", "leveldb", NULL);
    GDir *d = g_dir_open(all, 0, NULL);
    Table t = { g_hash_table_new_full(g_bytes_hash, g_bytes_equal, (GDestroyNotify)g_bytes_unref, free_entry), sites, site_of };
    int files = 0;
    for (const char *name; d && (name = g_dir_read_name(d)) && files < FILES;) {
        bool log = g_str_has_suffix(name, ".log");
        if (!log && !g_str_has_suffix(name, ".ldb") && !g_str_has_suffix(name, ".sst")) continue;
        files++;
        char *path = g_build_filename(all, name, NULL);
        gsize n = 0;
        char *b = file_read(path, (gsize)64 << 20, &n);
        if (b && log) read_log(&t, (const uint8_t *)b, n); else if (b) read_table(&t, (const uint8_t *)b, n);
        if (b) OPENSSL_cleanse(b, n);
        g_free(b);
        g_free(path);
    }
    if (d) g_dir_close(d);
    g_free(all);
    GHashTableIter i;
    gpointer k, v;
    g_hash_table_iter_init(&i, t.found);
    while (g_hash_table_iter_next(&i, &k, &v)) {
        Entry *e = v;
        gsize n;
        const uint8_t *key = g_bytes_get_data(k, &n);
        gsize lead = strlen((const char *)key) + 1;
        if (!e->gone) add(to, (const char *)key + 1, text(key + lead, n - lead), text((const uint8_t *)e->value, e->n));
    }
    g_hash_table_unref(t.found);
}

GPtrArray *shelf_read(const Place *place, char **sites, const char *(*site_of)(const char *)) {
    GPtrArray *to = g_ptr_array_new_with_free_func(free_shelf);
    if (place->kind == 'f') read_fox(to, place->path, sites, site_of); else read_chrome(to, place->path, sites, site_of);
    return to;
}

// ---- into this browser

typedef struct { GtkWidget *window; char *script, *flat; void (*done)(gpointer); void (*got)(const char *, gpointer); gpointer u; bool ran; guint late; } Put;

static gboolean put_away(gpointer u) {
    Put *p = u;
    if (p->late) g_source_remove(p->late);
    g_signal_handlers_disconnect_by_data(gtk_bin_get_child(GTK_BIN(p->window)), p);
    gtk_widget_destroy(p->window);
    wipe(p->script);
    if (p->got) p->got(p->flat, p->u); else p->done(p->u);
    wipe(p->flat);
    g_free(p);
    return G_SOURCE_REMOVE;
}
static void on_ran(GObject *o, GAsyncResult *r, gpointer u) {
    JSCValue *v = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    if (v && jsc_value_is_string(v)) ((Put *)u)->flat = jsc_value_to_string(v);
    if (v) g_object_unref(v);
    g_idle_add(put_away, u);
}
// A page that did not even load, as when its process died. Once the script was sent there is always an answer.
static gboolean on_late(gpointer u) {
    Put *p = u;
    p->late = 0;
    if (!p->ran) { p->ran = true; g_idle_add(put_away, p); }
    return G_SOURCE_REMOVE;
}
static void on_load(WebKitWebView *web, WebKitLoadEvent e, gpointer u) {
    Put *p = u;
    if (e != WEBKIT_LOAD_FINISHED || p->ran) return;
    p->ran = true;
    webkit_web_view_evaluate_javascript(web, p->script, -1, NULL, NULL, NULL, on_ran, p);
}

static void quote(GString *to, const char *s) {
    g_string_append_c(to, '"');
    for (const char *c = s; *c; c = g_utf8_next_char(c)) {
        gunichar u = g_utf8_get_char(c);
        if (u == '"' || u == '\\' || u < 32 || u == 0x2028 || u == 0x2029) g_string_append_printf(to, "\\u%04x", u); else g_string_append_unichar(to, u);
    }
    g_string_append_c(to, '"');
}

// An empty page in the site's name, for a script to run there. It is handed over as text, so nothing is asked of the site.
static void in_its_name(WebKitWebContext *to, const char *origin, Put *p) {
    WebKitWebView *web = g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", to, NULL);
    p->window = gtk_offscreen_window_new();
    gtk_container_add(GTK_CONTAINER(p->window), GTK_WIDGET(web));
    g_signal_connect(web, "load-changed", G_CALLBACK(on_load), p);
    p->late = g_timeout_add_seconds(15, on_late, p);
    char *at = g_strconcat(origin, "/", NULL);
    webkit_web_view_load_html(web, "<!doctype html>", at);
    g_free(at);
}

void shelf_get(WebKitWebContext *from, const char *origin, void (*got)(const char *, gpointer), gpointer u) {
    Put *p = g_new0(Put, 1);
    p->script = g_strdup("(() => { const t = Array.from(localStorage, (_, i) => localStorage.key(i)).flatMap(k => [k, localStorage.getItem(k)]).map(s => s.replace(/\\\\/g, '\\\\\\\\').replace(/\\n/g, '\\\\n').replace(/\\r/g, '\\\\r').replace(/\\t/g, '\\\\t')).join('\\t'); return t.length > 4e6 ? '' : t; })()");
    p->got = got;
    p->u = u;
    in_its_name(from, origin, p);
}

void shelf_put(WebKitWebContext *to, const Shelf *s, void (*done)(gpointer), gpointer u) {
    GString *js = g_string_new("{ const a = [");
    for (guint i = 0; i < s->pairs->len; i++) { if (i) g_string_append_c(js, ','); quote(js, s->pairs->pdata[i]); }
    g_string_append(js, "];");
    if (s->over) g_string_append(js, " localStorage.clear();");
    g_string_append(js, " for (let i = 0; i < a.length; i += 2) try { if (localStorage.getItem(a[i]) === null) localStorage.setItem(a[i], a[i + 1]); } catch { } }");
    Put *p = g_new0(Put, 1);
    p->script = g_string_free(js, FALSE);
    p->done = done;
    p->u = u;
    in_its_name(to, s->origin, p);
}
