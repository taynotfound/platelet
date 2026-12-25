#include "borrow.h"
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <string.h>

#define SLAB 4096
#define PARTS 30000000

Pool *pool_new(void) {
    Pool *p = g_new0(Pool, 1);
    p->slabs = g_ptr_array_new_with_free_func(g_free);
    p->used = SLAB;
    return p;
}
void pool_free(Pool *p) { if (p) { g_ptr_array_unref(p->slabs); g_free(p); } }
J *json_new(Pool *p, char kind) {
    if (p->count++ > PARTS) return NULL;
    if (p->used == SLAB) { g_ptr_array_add(p->slabs, g_new0(J, SLAB)); p->used = 0; }
    J *j = &((J *)p->slabs->pdata[p->slabs->len - 1])[p->used++];
    j->kind = kind;
    return j;
}

typedef struct { Pool *p; char *at, *end; } Reader;

static void blank(Reader *r) { while (r->at < r->end && (*r->at == ' ' || *r->at == '\n' || *r->at == '\r' || *r->at == '\t')) r->at++; }

static bool hex4(Reader *r, gunichar *u) {
    if (r->end - r->at < 4) return false;
    *u = 0;
    for (int i = 0; i < 4; i++) { int d = g_ascii_xdigit_value(r->at[i]); if (d < 0) return false; *u = *u * 16 + (gunichar)d; }
    r->at += 4;
    return true;
}

// The reader stands behind the opening quote. What is written out never gets longer than it was.
static const char *json_text(Reader *r) {
    char *start = r->at, *o = r->at;
    while (r->at < r->end) {
        char c = *r->at++;
        if (c == '"') { *o = 0; return start; }
        if (c != '\\') { *o++ = c ? c : ' '; continue; }
        if (r->at >= r->end) return NULL;
        c = *r->at++;
        if (c == 'u') {
            gunichar u, low;
            if (!hex4(r, &u)) return NULL;
            if (u >= 0xD800 && u < 0xDC00 && r->end - r->at > 6 && r->at[0] == '\\' && r->at[1] == 'u') {
                char *back = r->at;
                r->at += 2;
                if (!hex4(r, &low)) return NULL;
                if (low >= 0xDC00 && low < 0xE000) u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00); else r->at = back;
            }
            if (u == 0 || (u >= 0xD800 && u < 0xE000)) u = 0xFFFD;
            o += g_unichar_to_utf8(u, o);
        } else *o++ = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
    }
    return NULL;
}

static J *json_value(Reader *r, int deep) {
    blank(r);
    if (r->at >= r->end || deep > 200) return NULL;
    char c = *r->at;
    J *j = json_new(r->p, '0');
    if (!j) return NULL;
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        j->kind = c == '{' ? 'o' : 'a';
        J **last = &j->first;
        r->at++;
        blank(r);
        if (r->at < r->end && *r->at == close) { r->at++; return j; }
        while (true) {
            const char *key = NULL;
            blank(r);
            if (c == '{') {
                if (r->at >= r->end || *r->at++ != '"' || !(key = json_text(r))) return NULL;
                blank(r);
                if (r->at >= r->end || *r->at++ != ':') return NULL;
            }
            J *v = json_value(r, deep + 1);
            if (!v) return NULL;
            v->key = key;
            *last = v;
            last = &v->next;
            blank(r);
            if (r->at >= r->end) return NULL;
            char d = *r->at++;
            if (d == close) return j;
            if (d != ',') return NULL;
        }
    }
    if (c == '"') { r->at++; j->kind = 's'; return (j->s = json_text(r)) ? j : NULL; }
    gsize left = (gsize)(r->end - r->at);
    if (left >= 4 && !memcmp(r->at, "true", 4)) { r->at += 4; j->kind = 'b'; j->on = true; return j; }
    if (left >= 5 && !memcmp(r->at, "false", 5)) { r->at += 5; j->kind = 'b'; j->on = false; return j; }
    if (left >= 4 && !memcmp(r->at, "null", 4)) { r->at += 4; return j; }
    if (c != '-' && !g_ascii_isdigit(c)) return NULL;
    char *end;
    j->kind = 'n';
    j->n = g_ascii_strtod(r->at, &end);
    if (end == r->at || end > r->end) return NULL;
    r->at = end;
    return j;
}

J *json_read(Pool *p, char *text, gsize n) {
    Reader r = { p, text, text + n };
    if (n >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) r.at += 3;
    return json_value(&r, 0);
}
J *json_get(const J *o, const char *key) {
    if (o && o->kind == 'o') for (J *j = o->first; j; j = j->next) if (!strcmp(j->key, key)) return j;
    return NULL;
}
const char *json_str(const J *o, const char *key) { J *j = json_get(o, key); return j && j->kind == 's' ? j->s : ""; }
double json_num(const J *o, const char *key, double otherwise) { J *j = json_get(o, key); return j && j->kind == 'n' && isfinite(j->n) ? j->n : otherwise; }
bool json_on(const J *o, const char *key) { J *j = json_get(o, key); return j && j->kind == 'b' && j->on; }

char *file_read(const char *path, gsize limit, gsize *n) {
    GStatBuf st;
    char *text = NULL;
    if (g_stat(path, &st) || !S_ISREG(st.st_mode) || (gsize)st.st_size > limit) return NULL;
    return g_file_get_contents(path, &text, n, NULL) ? text : NULL;
}

char *lz4_moz(const uint8_t *b, gsize n, gsize *out) {
    if (n < 12 || memcmp(b, "mozLz40", 8)) return NULL;
    gsize size = b[8] | (gsize)b[9] << 8 | (gsize)b[10] << 16 | (gsize)b[11] << 24, o = 0, i = 12;
    if (size > 256u << 20) return NULL;
    char *to = g_try_malloc(size + 1);
    if (!to) return NULL;
    while (i < n) {
        uint8_t token = b[i++], more;
        gsize run = token >> 4, far = (token & 15) + 4;
        if (run == 15) do { if (i >= n) goto bad; more = b[i++]; run += more; } while (more == 255);
        if (run > n - i || run > size - o) goto bad;
        memcpy(to + o, b + i, run);
        o += run; i += run;
        if (i >= n) break;
        if (n - i < 2) goto bad;
        gsize back = b[i] | (gsize)b[i + 1] << 8;
        i += 2;
        if ((token & 15) == 15) do { if (i >= n) goto bad; more = b[i++]; far += more; } while (more == 255);
        if (!back || back > o || far > size - o) goto bad;
        for (; far; far--, o++) to[o] = to[o - back];
    }
    if (o != size) goto bad;
    to[o] = 0;
    *out = o;
    return to;
bad:
    g_free(to);
    return NULL;
}

J *json_file(Pool *p, const char *path, char **text) {
    gsize n = 0, un = 0;
    char *raw = file_read(path, 256u << 20, &n);
    *text = raw;
    if (!raw) return NULL;
    if (n > 8 && !memcmp(raw, "mozLz40", 8)) {
        *text = lz4_moz((uint8_t *)raw, n, &un);
        g_free(raw);
        if (!*text) return NULL;
        n = un;
    }
    return json_read(p, *text, n);
}

static bool copy(const char *from, const char *to) {
    GFile *a = g_file_new_for_path(from), *b = g_file_new_for_path(to);
    bool ok = g_file_copy(a, b, G_FILE_COPY_OVERWRITE | G_FILE_COPY_TARGET_DEFAULT_PERMS, NULL, NULL, NULL, NULL);
    g_object_unref(a); g_object_unref(b);
    return ok;
}

sqlite3 *db_borrow(const char *file) {
    GStatBuf st;
    if (g_stat(file, &st) || !S_ISREG(st.st_mode) || st.st_size > 2LL << 30) return NULL;
    // Only the owner may look into this folder. Large ones do not go to memory, where /tmp often is.
    char *base = g_build_filename(st.st_size > 32 << 20 ? g_get_user_cache_dir() : g_get_user_runtime_dir(), "platelet-XXXXXX", NULL);
    char *folder = g_mkdtemp_full(base, 0700) ? base : g_dir_make_tmp("platelet-XXXXXX", NULL);
    if (!folder) { g_free(base); return NULL; }
    char *db = g_build_filename(folder, "db", NULL), *wal = g_strconcat(db, "-wal", NULL), *shm = g_strconcat(db, "-shm", NULL), *from = g_strconcat(file, "-wal", NULL);
    sqlite3 *d = NULL;
    if (copy(file, db)) {
        copy(from, wal);
        bool ok = sqlite3_open_v2(db, &d, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK;
        // Files made by a stranger must not call functions through their schema.
        if (ok) {
            sqlite3_db_config(d, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
            sqlite3_db_config(d, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, NULL);
            sqlite3_limit(d, SQLITE_LIMIT_LENGTH, 64 << 20);
            // One owner, so that nothing else has to be opened by name once the files are gone.
            ok = sqlite3_exec(d, "PRAGMA locking_mode=EXCLUSIVE; PRAGMA temp_store=MEMORY; SELECT count(*) FROM sqlite_master", NULL, NULL, NULL) == SQLITE_OK;
        }
        if (!ok) { sqlite3_close(d); d = NULL; }
    }
    g_unlink(db); g_unlink(wal); g_unlink(shm);
    g_rmdir(folder);
    g_free(db); g_free(wal); g_free(shm); g_free(from);
    if (folder != base) g_free(folder);
    g_free(base);
    return d;
}

bool db_has(sqlite3 *d, const char *table, const char *column) {
    sqlite3_stmt *s = NULL;
    bool yes = false;
    if (sqlite3_prepare_v2(d, "SELECT 1 FROM pragma_table_info(?1) WHERE name = ?2", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, table, -1, SQLITE_STATIC);
        sqlite3_bind_text(s, 2, column, -1, SQLITE_STATIC);
        yes = sqlite3_step(s) == SQLITE_ROW;
    }
    sqlite3_finalize(s);
    return yes;
}

char *line_safe(const char *s) {
    GString *o = g_string_new(NULL);
    char *good = g_utf8_make_valid(s ? s : "", -1);
    for (char *c = good; *c; c++) {
        if (*c == '\n') g_string_append(o, "\\n");
        else if (*c == '\t') g_string_append(o, "\\t");
        else if (*c == '\\') g_string_append(o, "\\\\");
        else if (*c != '\r') g_string_append_c(o, *c);
    }
    OPENSSL_cleanse(good, strlen(good));
    g_free(good);
    return g_string_free(o, FALSE);
}

// Where browsers live. The first letter says what the folder is seen from: the home or the settings.
static const struct { char kind; const char *at, *browser, *app, *flat; } roots[] = {
    { 'f', "~.mozilla/firefox", "Firefox", NULL, NULL }, { 'f', "+mozilla/firefox", "Firefox", NULL, NULL },
    { 'f', "~snap/firefox/common/.mozilla/firefox", "Firefox (Snap)", NULL, NULL },
    { 'f', "~.var/app/org.mozilla.firefox/.mozilla/firefox", "Firefox (Flatpak)", NULL, NULL },
    { 'f', "~.var/app/org.mozilla.firefox/config/mozilla/firefox", "Firefox (Flatpak)", NULL, NULL },
    { 'f', "~.librewolf", "LibreWolf", NULL, NULL }, { 'f', "+librewolf/librewolf", "LibreWolf", NULL, NULL },
    { 'f', "~.var/app/io.gitlab.librewolf-community/.librewolf", "LibreWolf (Flatpak)", NULL, NULL },
    { 'f', "~.zen", "Zen", NULL, NULL }, { 'f', "+zen", "Zen", NULL, NULL }, { 'f', "~.var/app/app.zen_browser.zen/.zen", "Zen (Flatpak)", NULL, NULL },
    { 'f', "~.waterfox", "Waterfox", NULL, NULL }, { 'f', "~.floorp", "Floorp", NULL, NULL },
    { 'c', "+google-chrome", "Chrome", "chrome", NULL }, { 'c', "+chromium", "Chromium", "chromium", NULL },
    { 'c', "+BraveSoftware/Brave-Browser", "Brave", "brave", NULL }, { 'c', "+vivaldi", "Vivaldi", "vivaldi", NULL },
    { 'c', "+microsoft-edge", "Edge", "edge", NULL }, { 'c', "+opera", "Opera", "opera", NULL }, { 'c', "+thorium", "Thorium", "chromium", NULL },
    { 'c', "~snap/chromium/common/chromium", "Chromium (Snap)", "chromium", NULL },
    { 'c', "~.var/app/com.google.Chrome/config/google-chrome", "Chrome (Flatpak)", "chrome", "com.google.Chrome" },
    { 'c', "~.var/app/org.chromium.Chromium/config/chromium", "Chromium (Flatpak)", "chromium", "org.chromium.Chromium" },
    { 'c', "~.var/app/com.brave.Browser/config/BraveSoftware/Brave-Browser", "Brave (Flatpak)", "brave", "com.brave.Browser" },
    { 'c', "~.var/app/com.vivaldi.Vivaldi/config/vivaldi", "Vivaldi (Flatpak)", "vivaldi", "com.vivaldi.Vivaldi" },
    { 'c', "~.var/app/com.microsoft.Edge/config/microsoft-edge", "Edge (Flatpak)", "edge", "com.microsoft.Edge" },
};

void place_free(gpointer v) { Place *p = v; g_free(p->path); g_free(p->browser); g_free(p->name); g_free(p); }

static bool there(const char *folder, const char *file) {
    char *f = g_build_filename(folder, file, NULL);
    bool ok = g_file_test(f, G_FILE_TEST_IS_REGULAR);
    g_free(f);
    return ok;
}

static void add_place(GPtrArray *all, guint r, char *path, const char *name) {
    Place *p = g_new0(Place, 1);
    p->kind = roots[r].kind; p->path = path; p->browser = g_strdup(roots[r].browser); p->name = g_strdup(name);
    p->app = roots[r].app; p->flat = roots[r].flat;
    g_ptr_array_add(all, p);
}

static void find_foxes(GPtrArray *all, guint r, const char *root) {
    char *ini = g_build_filename(root, "profiles.ini", NULL);
    GKeyFile *k = g_key_file_new();
    g_key_file_load_from_file(k, ini, G_KEY_FILE_NONE, NULL);
    char **groups = g_key_file_get_groups(k, NULL);
    GDir *d = g_dir_open(root, 0, NULL);
    for (const char *e; d && all->len < 60 && (e = g_dir_read_name(d));) {
        char *path = g_build_filename(root, e, NULL);
        // A profile that was never used has no history yet.
        if (!there(path, "places.sqlite") || g_file_test(path, G_FILE_TEST_IS_SYMLINK)) { g_free(path); continue; }
        char *name = NULL;
        for (char **g = groups; *g && !name; g++) {
            char *at = g_key_file_get_string(k, *g, "Path", NULL);
            if (at && g_str_has_suffix(at, e)) name = g_key_file_get_string(k, *g, "Name", NULL);
            g_free(at);
        }
        add_place(all, r, path, name ? name : e);
        g_free(name);
    }
    if (d) g_dir_close(d);
    g_strfreev(groups);
    g_key_file_free(k);
    g_free(ini);
}

static void find_chromes(GPtrArray *all, guint r, const char *root) {
    char *state = g_build_filename(root, "Local State", NULL), *text = NULL;
    Pool *pool = pool_new();
    J *names = json_get(json_get(json_file(pool, state, &text), "profile"), "info_cache");
    // Opera keeps its one profile right there.
    if (there(root, "Preferences")) add_place(all, r, g_strdup(root), "");
    GDir *d = g_dir_open(root, 0, NULL);
    for (const char *e; d && all->len < 60 && (e = g_dir_read_name(d));) {
        if (strcmp(e, "Default") && !g_str_has_prefix(e, "Profile ")) continue;
        char *path = g_build_filename(root, e, NULL);
        if (!there(path, "Preferences")) { g_free(path); continue; }
        const char *name = json_str(json_get(names, e), "name");
        char *good = g_utf8_make_valid(*name ? name : e, -1);
        add_place(all, r, path, good);
        g_free(good);
    }
    if (d) g_dir_close(d);
    pool_free(pool);
    g_free(text); g_free(state);
}

GPtrArray *places_find(const char *home, const char *config) {
    GPtrArray *all = g_ptr_array_new_with_free_func(place_free);
    for (guint r = 0; r < G_N_ELEMENTS(roots); r++) {
        char *root = g_build_filename(*roots[r].at == '~' ? home : config, roots[r].at + 1, NULL);
        if (g_file_test(root, G_FILE_TEST_IS_DIR)) { if (roots[r].kind == 'f') find_foxes(all, r, root); else find_chromes(all, r, root); }
        g_free(root);
    }
    return all;
}

Place *place_named(GPtrArray *all, const char *path) {
    for (guint i = 0; i < all->len; i++) if (!strcmp(((Place *)all->pdata[i])->path, path)) return all->pdata[i];
    return NULL;
}

// The desktop's keyrings

static GVariant *bus(GDBusConnection *c, const char *who, const char *path, const char *iface, const char *what, GVariant *args, int wait) {
    return g_dbus_connection_call_sync(c, who, path, iface, what, args, NULL, G_DBUS_CALL_FLAGS_NONE, wait, NULL, NULL);
}

static void from_secret(uint8_t out[16], const char *secret, gsize n) {
    PKCS5_PBKDF2_HMAC_SHA1(secret, (int)n, (const uint8_t *)"saltysalt", 9, 1, 16, out);
}

#define SECRETS "org.freedesktop.secrets"

typedef struct { GMainLoop *loop; bool done; } Asked;
static void on_answered(GDBusConnection *c, const char *from, const char *path, const char *iface, const char *name, GVariant *args, gpointer u) {
    (void)c; (void)from; (void)path; (void)iface; (void)name; (void)args;
    Asked *a = u;
    a->done = true;
    g_main_loop_quit(a->loop);
}
static gboolean on_patience_over(gpointer u) { Asked *a = u; g_main_loop_quit(a->loop); return G_SOURCE_REMOVE; }

// Lets the keyring ask the reader for its password, for two minutes at most.
static void prompt(GDBusConnection *c, const char *path) {
    if (!strcmp(path, "/")) return;
    GMainContext *own = g_main_context_new();
    g_main_context_push_thread_default(own);
    Asked a = { g_main_loop_new(own, FALSE), false };
    guint sub = g_dbus_connection_signal_subscribe(c, SECRETS, "org.freedesktop.Secret.Prompt", "Completed", path, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_answered, &a, NULL);
    GVariant *r = bus(c, SECRETS, path, "org.freedesktop.Secret.Prompt", "Prompt", g_variant_new("(s)", ""), 20000);
    if (r) {
        g_variant_unref(r);
        GSource *t = g_timeout_source_new_seconds(120);
        g_source_set_callback(t, on_patience_over, &a, NULL);
        g_source_attach(t, own);
        if (!a.done) g_main_loop_run(a.loop);
        g_source_destroy(t);
        g_source_unref(t);
    }
    g_dbus_connection_signal_unsubscribe(c, sub);
    g_main_loop_unref(a.loop);
    g_main_context_pop_thread_default(own);
    g_main_context_unref(own);
}

// The secret with this attribute, from GNOME's keyring, KeePassXC or KDE's newer wallet.
static GBytes *ring_find(GDBusConnection *c, const char *session, const char *key, const char *value) {
    GVariantBuilder want;
    g_variant_builder_init(&want, G_VARIANT_TYPE("a{ss}"));
    g_variant_builder_add(&want, "{ss}", key, value);
    GVariant *r = bus(c, SECRETS, "/org/freedesktop/secrets", "org.freedesktop.Secret.Service", "SearchItems", g_variant_new("(a{ss})", &want), 20000);
    if (!r || !g_variant_is_of_type(r, G_VARIANT_TYPE("(aoao)"))) { if (r) g_variant_unref(r); return NULL; }
    GVariant *open = g_variant_get_child_value(r, 0), *shut = g_variant_get_child_value(r, 1);
    char *item = NULL;
    if (g_variant_n_children(open)) g_variant_get_child(open, 0, "o", &item);
    else if (g_variant_n_children(shut)) {
        g_variant_get_child(shut, 0, "o", &item);
        GVariantBuilder one;
        g_variant_builder_init(&one, G_VARIANT_TYPE("ao"));
        g_variant_builder_add(&one, "o", item);
        GVariant *u = bus(c, SECRETS, "/org/freedesktop/secrets", "org.freedesktop.Secret.Service", "Unlock", g_variant_new("(ao)", &one), 20000);
        if (u) { const char *ask = "/"; if (g_variant_is_of_type(u, G_VARIANT_TYPE("(aoo)"))) g_variant_get_child(u, 1, "&o", &ask); prompt(c, ask); g_variant_unref(u); }
    }
    g_variant_unref(open); g_variant_unref(shut); g_variant_unref(r);
    GBytes *out = NULL;
    if (item && (r = bus(c, SECRETS, item, "org.freedesktop.Secret.Item", "GetSecret", g_variant_new("(o)", session), 20000))) {
        if (g_variant_is_of_type(r, G_VARIANT_TYPE("((oayays))"))) {
            GVariant *all = g_variant_get_child_value(r, 0), *v = g_variant_get_child_value(all, 2);
            gsize n;
            const char *s = g_variant_get_fixed_array(v, &n, 1);
            if (n && n < 4096) out = g_bytes_new(s, n);
            g_variant_unref(v); g_variant_unref(all);
        }
        g_variant_unref(r);
    }
    g_free(item);
    return out;
}

static const struct { const char *app, *names[3], *label; } brands[] = {
    { "chrome", { "chrome", NULL }, "Chrome" }, { "chromium", { "chromium", NULL }, "Chromium" }, { "brave", { "brave", NULL }, "Brave" },
    // These have at times gone by the name of what they are built on.
    { "vivaldi", { "vivaldi", "chrome", NULL }, "Vivaldi" }, { "edge", { "microsoft-edge", "chromium", NULL }, "Microsoft Edge" }, { "opera", { "opera", "chromium", NULL }, "Opera" },
};

static void wallet(GDBusConnection *c, const char *who, const char *path, const char *label, Keys *k) {
    GVariant *r = bus(c, who, path, "org.kde.KWallet", "networkWallet", NULL, 5000);
    if (!r) return;
    const char *name = NULL;
    if (g_variant_is_of_type(r, G_VARIANT_TYPE("(s)"))) g_variant_get(r, "(&s)", &name);
    GVariant *h = name ? bus(c, who, path, "org.kde.KWallet", "open", g_variant_new("(sxs)", name, (gint64)0, "Platelet"), 120000) : NULL;
    g_variant_unref(r);
    gint32 handle = -1;
    if (h && g_variant_is_of_type(h, G_VARIANT_TYPE("(i)"))) g_variant_get(h, "(i)", &handle);
    if (h) g_variant_unref(h);
    if (handle < 0) return;
    char *folder = g_strdup_printf("%s Keys", label), *entry = g_strdup_printf("%s Safe Storage", label);
    r = bus(c, who, path, "org.kde.KWallet", "readPassword", g_variant_new("(isss)", handle, folder, entry, "Platelet"), 20000);
    if (r) {
        const char *s = "";
        if (g_variant_is_of_type(r, G_VARIANT_TYPE("(s)"))) g_variant_get(r, "(&s)", &s);
        if (*s && k->rings < 2) from_secret(k->ring[k->rings++], s, strlen(s));
        g_variant_unref(r);
    }
    if ((r = bus(c, who, path, "org.kde.KWallet", "close", g_variant_new("(ibs)", handle, FALSE, "Platelet"), 5000))) g_variant_unref(r);
    g_free(folder); g_free(entry);
}

void keys_get(const Place *p, Keys *k) {
    memset(k, 0, sizeof *k);
    // What Chromium falls back to on a desktop without a keyring.
    from_secret(k->old, "peanuts", 7);
    guint b = 0;
    while (b < G_N_ELEMENTS(brands) && g_strcmp0(brands[b].app, p->app)) b++;
    if (b == G_N_ELEMENTS(brands)) return;
    GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!c) { k->why = "This desktop's keyring could not be reached."; return; }
    g_dbus_connection_set_exit_on_close(c, FALSE);
    GVariant *r = bus(c, SECRETS, "/org/freedesktop/secrets", "org.freedesktop.Secret.Service", "OpenSession", g_variant_new("(sv)", "plain", g_variant_new_string("")), 20000);
    if (r && g_variant_is_of_type(r, G_VARIANT_TYPE("(vo)"))) {
        const char *session;
        g_variant_get_child(r, 1, "&o", &session);
        for (int i = 0; brands[b].names[i] && !k->rings; i++) {
            GBytes *s = ring_find(c, session, "application", brands[b].names[i]);
            if (!s) continue;
            gsize n;
            const void *d = g_bytes_get_data(s, &n);
            from_secret(k->ring[k->rings++], d, n);
            g_bytes_unref(s);
        }
        // Newer ones in a Flatpak get theirs through the desktop's portal, which keeps it by the program's name.
        GBytes *s = p->flat ? ring_find(c, session, "app_id", p->flat) : NULL;
        if (s) {
            gsize n, len = 32;
            const void *d = g_bytes_get_data(s, &n);
            EVP_PKEY_CTX *x = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
            k->has_gate = x && EVP_PKEY_derive_init(x) > 0 && EVP_PKEY_CTX_set_hkdf_md(x, EVP_sha256()) > 0
                && EVP_PKEY_CTX_set1_hkdf_salt(x, (const uint8_t *)"fdo_portal_secret_salt", 22) > 0 && EVP_PKEY_CTX_set1_hkdf_key(x, d, (int)n) > 0
                && EVP_PKEY_CTX_add1_hkdf_info(x, (const uint8_t *)"HKDF-SHA-256 AES-256-GCM", 24) > 0 && EVP_PKEY_derive(x, k->gate, &len) > 0;
            EVP_PKEY_CTX_free(x);
            g_bytes_unref(s);
        }
    }
    if (r) g_variant_unref(r);
    if (!k->rings) wallet(c, "org.kde.kwalletd6", "/modules/kwalletd6", brands[b].label, k);
    if (!k->rings) wallet(c, "org.kde.kwalletd5", "/modules/kwalletd5", brands[b].label, k);
    if (!k->rings && !k->has_gate) k->why = "The desktop's keyring has no key for this browser, or stayed locked.";
    g_object_unref(c);
}

static char *cbc(const uint8_t key[16], const uint8_t *b, gsize n, gsize *out) {
    uint8_t iv[16];
    memset(iv, ' ', 16);
    char *to = g_malloc(n + 17);
    int a = 0, z = 0;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    bool ok = n && n % 16 == 0 && EVP_DecryptInit_ex(c, EVP_aes_128_cbc(), NULL, key, iv) && EVP_DecryptUpdate(c, (uint8_t *)to, &a, b, (int)n) && EVP_DecryptFinal_ex(c, (uint8_t *)to + a, &z);
    EVP_CIPHER_CTX_free(c);
    if (!ok) { OPENSSL_cleanse(to, n); g_free(to); return NULL; }
    *out = (gsize)(a + z);
    to[a + z] = 0;
    return to;
}

static char *gcm(const uint8_t key[32], const uint8_t *b, gsize n, gsize *out) {
    if (n < 28) return NULL;
    gsize body = n - 28;
    char *to = g_malloc(body + 1);
    int a = 0, z = 0;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    bool ok = EVP_DecryptInit_ex(c, EVP_aes_256_gcm(), NULL, key, b) && EVP_DecryptUpdate(c, (uint8_t *)to, &a, b + 12, (int)body)
        && EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, (void *)(b + 12 + body)) && EVP_DecryptFinal_ex(c, (uint8_t *)to + a, &z);
    EVP_CIPHER_CTX_free(c);
    if (!ok) { OPENSSL_cleanse(to, body); g_free(to); return NULL; }
    *out = body;
    to[body] = 0;
    return to;
}

char *keys_open(const Keys *k, const uint8_t *b, gsize n, gsize *out) {
    if (n < 3 || n > 16 << 20) return NULL;
    if (!memcmp(b, "v12", 3)) return k->has_gate ? gcm(k->gate, b + 3, n - 3, out) : NULL;
    if (memcmp(b, "v10", 3) && memcmp(b, "v11", 3)) return NULL;
    char *s = NULL;
    // A wrong key passes the padding check once in 256 times. Whoever calls checks what came out.
    for (int i = 0; i < k->rings && !s && b[2] == '1'; i++) s = cbc(k->ring[i], b + 3, n - 3, out);
    if (!s && b[2] == '0') s = cbc(k->old, b + 3, n - 3, out);
    if (!s) { uint8_t none[16]; from_secret(none, "", 0); s = cbc(none, b + 3, n - 3, out); }
    return s;
}
