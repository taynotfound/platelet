// Sign-ins of other browsers: the cookies and page storage (shelf.c) of the sites the reader picks, read and handed to WebKit in
// this process. The browser window only learns which sites there are.
//
//   signins-look PATH                 answered by `signins 0 SITE COUNT ...`, or `signins-bad 0 WHY`
//   signins-take PATH SITE SITE ...   answered by `signins-in 0 COUNT`
// with tabs between, PATH being a browser's profile as `platelet-webkit move find` names it.
#include "borrow.h"
#include "shelf.h"
#include "signins.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <string.h>

typedef struct { char *host, *name, *value, *path; gint64 end; bool secure, closed; int same; } Crumb;
typedef struct { char *path, **sites; const char *why; GPtrArray *found; WebKitCookieManager *to; WebKitWebContext *home; GPtrArray *shelves; guint shelf; void (*tell)(const char *line); int left, taken; } Work;

static void free_crumb(gpointer p) {
    Crumb *c = p;
    if (c->value) OPENSSL_cleanse(c->value, strlen(c->value));
    g_free(c->host); g_free(c->name); g_free(c->value); g_free(c->path); g_free(c);
}
static void free_work(Work *w) { g_ptr_array_unref(w->found); if (w->shelves) g_ptr_array_unref(w->shelves); g_object_unref(w->home); g_strfreev(w->sites); g_free(w->path); g_object_unref(w->to); g_free(w); }

static const char *site_of(const char *host) {
    if (*host == '.') host++;
    const char *base = soup_tld_get_base_domain(host, NULL);
    return base ? base : host;
}

static void add(Work *w, const char *host, const char *name, char *value, const char *path, gint64 end, bool secure, bool closed, int same) {
    bool good = host && name && value && path && *host && *path == '/' && g_utf8_validate(host, -1, NULL) && !strpbrk(host, " \t\r\n;/") && !strpbrk(name, "\t\r\n;") && !strpbrk(value, "\r\n;")
        && strlen(name) + strlen(value) < 8192 && (!end || end > g_get_real_time() / G_USEC_PER_SEC) && w->found->len < 50000;
    // Without sites this is a look around; with them, only theirs are taken.
    if (good && w->sites) good = g_strv_contains((const char *const *)w->sites, site_of(host));
    if (!good) { if (value) { OPENSSL_cleanse(value, strlen(value)); g_free(value); } return; }
    Crumb *c = g_new0(Crumb, 1);
    c->host = g_strdup(host); c->name = g_strdup(name); c->path = g_strdup(path); c->value = value;
    c->end = end; c->secure = secure; c->closed = closed; c->same = same;
    g_ptr_array_add(w->found, c);
}

#define TEXT(i) ((const char *)sqlite3_column_text(s, i))

static void read_fox(Work *w, const char *folder) {
    char *file = g_build_filename(folder, "cookies.sqlite", NULL);
    sqlite3 *d = db_borrow(file);
    sqlite3_stmt *s = NULL;
    // Those with attributes belong to a container, a private window or a page inside another.
    if (d && sqlite3_prepare_v2(d, "SELECT host, name, value, path, expiry, isSecure, isHttpOnly, sameSite FROM moz_cookies WHERE originAttributes = ''", -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
        gint64 end = sqlite3_column_int64(s, 4);
        // Newer versions count milliseconds.
        if (end > 100000000000) end /= 1000;
        add(w, TEXT(0), TEXT(1), g_strdup(w->sites ? TEXT(2) : ""), TEXT(3), end, sqlite3_column_int(s, 5), sqlite3_column_int(s, 6), sqlite3_column_int(s, 7));
    }
    else w->why = "The sign-ins of this browser could not be read.";
    sqlite3_finalize(s);
    sqlite3_close(d);
    g_free(file);
}

static void read_chrome(Work *w, const Place *place) {
    char *file = g_build_filename(place->path, "Network/Cookies", NULL);
    if (!g_file_test(file, G_FILE_TEST_IS_REGULAR)) { g_free(file); file = g_build_filename(place->path, "Cookies", NULL); }
    sqlite3 *d = db_borrow(file);
    sqlite3_stmt *s = NULL;
    Keys keys;
    int version = 0, sealed = 0, opened = 0;
    if (w->sites) keys_get(place, &keys); else memset(&keys, 0, sizeof keys);
    if (d && sqlite3_prepare_v2(d, "SELECT value FROM meta WHERE key = 'version'", -1, &s, NULL) == SQLITE_OK && sqlite3_step(s) == SQLITE_ROW) version = sqlite3_column_int(s, 0);
    sqlite3_finalize(s);
    s = NULL;
    const char *sql = d && db_has(d, "cookies", "top_frame_site_key") ? "SELECT host_key, name, value, path, expires_utc, is_secure, is_httponly, samesite, encrypted_value FROM cookies WHERE top_frame_site_key = ''"
        : "SELECT host_key, name, value, path, expires_utc, is_secure, is_httponly, samesite, encrypted_value FROM cookies";
    if (d && sqlite3_prepare_v2(d, sql, -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
        const char *host = TEXT(0);
        char *value = NULL;
        gsize n = (gsize)sqlite3_column_bytes(s, 8), len = 0;
        if (!host || (w->sites && !g_strv_contains((const char *const *)w->sites, site_of(host)))) continue;
        if (!w->sites || !n) value = g_strdup(w->sites && TEXT(2) ? TEXT(2) : "");
        else {
            sealed++;
            char *open = keys_open(&keys, sqlite3_column_blob(s, 8), n, &len);
            // Newer versions put the host's hash first, so that a cookie cannot be moved to another site.
            uint8_t hash[32];
            gsize skip = version >= 24 ? 32 : 0;
            EVP_Digest(host, strlen(host), hash, NULL, EVP_sha256(), NULL);
            if (open && len >= skip && (!skip || !memcmp(open, hash, 32)) && !memchr(open + skip, 0, len - skip) && g_utf8_validate(open + skip, (gssize)(len - skip), NULL)) { value = g_strndup(open + skip, len - skip); opened++; }
            if (open) { OPENSSL_cleanse(open, len); g_free(open); }
            if (!value) continue;
        }
        gint64 end = sqlite3_column_int64(s, 4);
        add(w, host, TEXT(1), value, TEXT(3), end ? end / 1000000 - 11644473600 : 0, sqlite3_column_int(s, 5), sqlite3_column_int(s, 6), sqlite3_column_int(s, 7));
    }
    else w->why = "The sign-ins of this browser could not be read.";
    if (sealed && !opened) w->why = keys.why ? keys.why : "These sign-ins could not be opened.";
    OPENSSL_cleanse(&keys, sizeof keys);
    sqlite3_finalize(s);
    sqlite3_close(d);
    g_free(file);
}

static void finish(Work *w) {
    char *line = g_strdup_printf("signins-in 0 %d", w->taken);
    w->tell(line);
    g_free(line);
    free_work(w);
}
static void on_added(GObject *o, GAsyncResult *r, gpointer u) {
    Work *w = u;
    if (webkit_cookie_manager_add_cookie_finish(WEBKIT_COOKIE_MANAGER(o), r, NULL)) w->taken++;
    if (--w->left == 0) finish(w);
}

// One site after the other, as each takes a page of its own for a moment.
static void on_put(gpointer u) {
    Work *w = u;
    w->taken++;
    if (w->shelf < w->shelves->len) shelf_put(w->home, w->shelves->pdata[w->shelf++], on_put, w);
    if (--w->left == 0) finish(w);
}

static gboolean on_read(gpointer u) {
    Work *w = u;
    if (w->why) {
        char *line = g_strdup_printf("signins-bad 0 %s", w->why);
        w->tell(line);
        g_free(line);
        free_work(w);
    } else if (!w->sites) {
        GHashTable *count = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        for (guint i = 0; i < w->found->len; i++) {
            const char *site = site_of(((Crumb *)w->found->pdata[i])->host);
            g_hash_table_replace(count, g_strdup(site), GINT_TO_POINTER(GPOINTER_TO_INT(g_hash_table_lookup(count, site)) + 1));
        }
        GList *names = g_list_sort(g_hash_table_get_keys(count), (GCompareFunc)strcmp);
        GString *line = g_string_new("signins 0 ");
        for (GList *l = names; l; l = l->next) g_string_append_printf(line, "%s%s\t%d", l == names ? "" : "\t", (char *)l->data, GPOINTER_TO_INT(g_hash_table_lookup(count, l->data)));
        w->tell(line->str);
        g_string_free(line, TRUE);
        g_list_free(names);
        g_hash_table_unref(count);
        free_work(w);
    } else if (!w->found->len && !w->shelves->len) finish(w);
    else {
        w->left = (int)(w->found->len + w->shelves->len);
        // Counted before, as the work may be over and freed with the last of them.
        guint crumbs = w->found->len;
        if (w->shelves->len) shelf_put(w->home, w->shelves->pdata[w->shelf++], on_put, w);
        for (guint i = 0; i < crumbs; i++) {
            Crumb *c = w->found->pdata[i];
            SoupCookie *k = soup_cookie_new(c->name, c->value, c->host, c->path, -1);
            if (c->end) { GDateTime *t = g_date_time_new_from_unix_utc(c->end); if (t) { soup_cookie_set_expires(k, t); g_date_time_unref(t); } }
            soup_cookie_set_secure(k, c->secure);
            soup_cookie_set_http_only(k, c->closed);
            // One that says nothing is treated as browsers do now. "None" is only believed of safe ones.
            soup_cookie_set_same_site_policy(k, c->same == 2 ? SOUP_SAME_SITE_POLICY_STRICT : c->same == 0 && c->secure ? SOUP_SAME_SITE_POLICY_NONE : SOUP_SAME_SITE_POLICY_LAX);
            webkit_cookie_manager_add_cookie(w->to, k, NULL, on_added, w);
            soup_cookie_free(k);
        }
    }
    return G_SOURCE_REMOVE;
}

// In a thread of its own, as a locked keyring may wait for its owner.
static gpointer read_all(gpointer u) {
    Work *w = u;
    GPtrArray *all = places_find(g_get_home_dir(), g_get_user_config_dir());
    Place *p = place_named(all, w->path);
    if (!p) w->why = "That browser is gone.";
    else if (p->kind == 'f') read_fox(w, p->path);
    else read_chrome(w, p);
    if (p && w->sites && !w->why) w->shelves = shelf_read(p, w->sites, site_of);
    g_ptr_array_unref(all);
    g_idle_add(on_read, w);
    return NULL;
}

bool signins_line(const char *verb, const char *rest, WebKitWebContext *home, void (*tell)(const char *line)) {
    bool take = !strcmp(verb, "signins-take");
    if (!take && strcmp(verb, "signins-look")) return false;
    Work *w = g_new0(Work, 1);
    char **parts = g_strsplit(rest, "\t", -1);
    w->path = g_strdup(parts[0] ? parts[0] : "");
    if (take) w->sites = g_strdupv(parts[0] ? parts + 1 : parts);
    w->found = g_ptr_array_new_with_free_func(free_crumb);
    w->home = g_object_ref(home);
    w->to = g_object_ref(webkit_web_context_get_cookie_manager(home));
    w->tell = tell;
    g_strfreev(parts);
    g_thread_unref(g_thread_new("signins", read_all, w));
    return true;
}
