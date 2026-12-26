// See guard.h.
#include <fcntl.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "guard.h"
#include "lists.h"

#define STORE "secure"
enum { SLOW = 15, BRIEF = 10, LATER = 60 };

static GuardHost host;
static WebKitUserContentFilterStore *store;
static WebKitUserContentFilter *secure;
static int level = 1;
static bool first = true; // encryption is tried first
static bool stale = true, making;
static char *script, *seed;
static HostList bad;
static char *touched_file;
static GPtrArray *folders, *icon_folders;   // where each context keeps its data, and the signs of sites
static WebKitWebsiteDataManager *usual;
static bool forgot;
static GHashTable *touched; // sites the reader did something at

// What is known of the page in one view.
typedef struct {
    int id;
    bool alone;
    char *plain;      // the address as it was asked for, while encryption is tried
    guint slow;
    char *at, *from;  // the site it is at, and the one it came from
    char *going;      // where the load under way has got to
    gint64 since;
    bool cross;       // the reader lets others on the page have their cookies
    bool fresh;       // the reader, not the page, asked for the load under way
    bool handled;     // the reader did something on this page
    GPtrArray *hops;  // sites the way led through
    GHashTable *blocked;
    int total;
} Watch;

static void free_watch(gpointer p) {
    Watch *w = p;
    if (w->slow) g_source_remove(w->slow);
    g_free(w->plain); g_free(w->at); g_free(w->from); g_free(w->going);
    g_ptr_array_unref(w->hops);
    g_hash_table_unref(w->blocked);
    g_free(w);
}

static Watch *watch_of(WebKitWebView *web) { return g_object_get_data(G_OBJECT(web), "guard"); }

static char *name_in(const char *url) {
    GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
    char *h = u && g_uri_get_host(u) && *g_uri_get_host(u) ? g_ascii_strdown(g_uri_get_host(u), -1) : NULL;
    if (u) g_uri_unref(u);
    return h;
}

// The registered domain a host belongs to, or the host itself. NULL for what is no site of the web.
static char *site_of(const char *url) {
    if (!url || !(g_str_has_prefix(url, "http://") || g_str_has_prefix(url, "https://"))) return NULL;
    char *h = name_in(url);
    const char *base = h ? soup_tld_get_base_domain(h, NULL) : NULL;
    char *out = g_strdup(base ? base : h);
    g_free(h);
    return out;
}

/* ---- encryption first ---- */

// Hosts that have no certificate for good reasons: this computer, the home network, bare addresses, and onion
// sites, which encrypt by themselves. The same list stands in the rules below.
static bool near_home(const char *h) {
    if (!strchr(h, '.') || g_hostname_is_ip_address(h) || strchr(h, ':')) return true;
    const char *ends[] = { ".localhost", ".local", ".lan", ".internal", ".home.arpa", ".onion", NULL };
    for (int i = 0; ends[i]; i++) if (g_str_has_suffix(h, ends[i])) return true;
    return false;
}

static bool can_be_secure(const char *url) {
    if (!first || !g_str_has_prefix(url, "http://")) return false;
    GUri *u = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
    bool can = u && g_uri_get_host(u) && !near_home(g_uri_get_host(u)) && (g_uri_get_port(u) == -1 || g_uri_get_port(u) == 80);
    if (u) g_uri_unref(u);
    return can && !host.may("http", url, false);
}

static void add_free(const char *name, void *u) {
    GString *s = u;
    if (strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789.-_") != strlen(name)) return;
    g_string_append(s, ",{\"trigger\":{\"url-filter\":\"^http://");
    for (const char *c = name; *c; c++) { if (*c == '.') g_string_append(s, "\\\\"); g_string_append_c(s, *c); }
    g_string_append(s, "[:/]\"},\"action\":{\"type\":\"ignore-previous-rules\"}}");
}

// Rules for WebKit, which then changes the address before anything is sent. Only the page itself is meant, not
// what is in it.
static char *rules(void) {
    GString *s = g_string_new("[");
    if (first) {
        g_string_append(s, "{\"trigger\":{\"url-filter\":\"^http://[^/:]+(:80)?/\",\"resource-type\":[\"document\"],\"load-context\":[\"top-frame\"]},\"action\":{\"type\":\"make-https\"}}");
        const char *home[] = { "[^./:]+[:/]", "[0-9]+\\\\.[0-9]+\\\\.[0-9]+\\\\.[0-9]+[:/]", "\\\\[", "[^/:]+\\\\.localhost[:/]", "[^/:]+\\\\.local[:/]", "[^/:]+\\\\.lan[:/]",
            "[^/:]+\\\\.internal[:/]", "[^/:]+\\\\.home\\\\.arpa[:/]", "[^/:]+\\\\.onion[:/]", NULL };
        for (int i = 0; home[i]; i++) g_string_append_printf(s, ",{\"trigger\":{\"url-filter\":\"^http://%s\"},\"action\":{\"type\":\"ignore-previous-rules\"}}", home[i]);
        host.every("http", true, add_free, s);
    } else g_string_append(s, "{\"trigger\":{\"url-filter\":\"^platelet-none:\"},\"action\":{\"type\":\"block\"}}");
    g_string_append_c(s, ']');
    return g_string_free(s, FALSE);
}

static void on_made(GObject *o, GAsyncResult *r, gpointer u) {
    (void)o; (void)u;
    GError *e = NULL;
    WebKitUserContentFilter *f = webkit_user_content_filter_store_save_finish(store, r, &e);
    making = false;
    if (!f) { char *l = g_strdup_printf("log guard: %s", e->message); host.say(l); g_free(l); g_error_free(e); return; }
    if (secure) webkit_user_content_filter_unref(secure);
    secure = f;
    if (!stale) host.dress_all();
}

static void make(void) {
    if (!stale || making) return;
    stale = false;
    making = true;
    char *text = rules();
    GBytes *b = g_bytes_new_take(text, strlen(text));
    webkit_user_content_filter_store_save(store, STORE, b, NULL, on_made, NULL);
    g_bytes_unref(b);
}

static gboolean make_soon(gpointer u) { (void)u; make(); return G_SOURCE_REMOVE; }

static gboolean give_up(gpointer u) { *(bool *)u = true; return G_SOURCE_REMOVE; }
void guard_settle(void) {
    if (!stale && !making) return;
    bool late = false;
    guint timer = g_timeout_add_seconds(5, give_up, &late);
    while ((stale || making) && !late) { make(); g_main_context_iteration(NULL, TRUE); }
    if (late) host.say("log guard: the rules were not ready in time"); else g_source_remove(timer);
}

static void tell_stopped(Watch *w, const char *why, const char *url) {
    char *line = g_strdup_printf("stopped %d %s %s", w->id, why, url);
    host.say(line);
    g_free(line);
}

static void drop_plain(Watch *w) {
    if (w->slow) g_source_remove(w->slow);
    w->slow = 0;
    g_clear_pointer(&w->plain, g_free);
}

static gboolean too_slow(gpointer u) {
    WebKitWebView *web = u;
    Watch *w = watch_of(web);
    w->slow = 0;
    char *plain = g_steal_pointer(&w->plain);
    if (plain) { tell_stopped(w, "plain", plain); webkit_web_view_stop_loading(web); }
    g_free(plain);
    return G_SOURCE_REMOVE;
}

bool guard_failed(WebKitWebView *web, const char *url) {
    Watch *w = watch_of(web);
    if (!w || !w->plain) return false;
    char *asked = name_in(w->plain), *got = name_in(url);
    bool mine = g_str_has_prefix(url, "https://") && !g_strcmp0(asked, got);
    if (mine) tell_stopped(w, "plain", w->plain);
    drop_plain(w);
    g_free(asked); g_free(got);
    return mine;
}

/* ---- sites known to cheat ---- */

bool guard_stops(WebKitWebView *web, const char *url) {
    Watch *w = watch_of(web);
    if (!w || !url) return false;
    if (bad.text) {
        char *h = name_in(url);
        bool stop = h && hosts_have(&bad, h) && !host.may("danger", url, false);
        g_free(h);
        if (stop) { tell_stopped(w, "danger", url); return true; }
    }
    return false;
}

/* ---- sites that only pass the reader on ---- */

static void touch(const char *site) {
    if (!site || !touched || g_hash_table_contains(touched, site)) return;
    g_hash_table_add(touched, g_strdup(site));
    int fd = g_open(touched_file, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return;
    char *line = g_strconcat(site, "\n", NULL);
    if (write(fd, line, strlen(line)) < 0) host.say("log guard: a site could not be noted");
    g_free(line);
    close(fd);
}

// Before this was here nobody noted where the reader had been. Whatever has data then counts as wanted, or
// the first sign-in through another site would end that one's own.
static void on_known(GObject *o, GAsyncResult *r, gpointer u) {
    (void)u;
    GList *all = webkit_website_data_manager_fetch_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL);
    for (GList *l = all; l; l = l->next) touch(webkit_website_data_get_name(l->data));
    g_list_free_full(all, (GDestroyNotify)webkit_website_data_unref);
}

static void read_touched(WebKitWebsiteDataManager *data) {
    char *text = NULL;
    touched = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (!g_file_get_contents(touched_file, &text, NULL, NULL)) {
        // There from now on, so that this happens once.
        int fd = g_open(touched_file, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (fd >= 0) close(fd);
        if (data) webkit_website_data_manager_fetch(data, WEBKIT_WEBSITE_DATA_ALL, NULL, on_known, NULL);
        return;
    }
    char **lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) if (*lines[i]) g_hash_table_add(touched, g_strdup(lines[i]));
    g_strfreev(lines);
    g_free(text);
}

void guard_fresh(WebKitWebView *web) { Watch *w = watch_of(web); if (w) w->fresh = true; }

void guard_touched(WebKitWebView *web) {
    Watch *w = watch_of(web);
    if (!w || w->handled) return;
    w->handled = true;
    if (!w->alone) touch(w->at);
}

// Each data manager has a list of its own, as a site may only pass the reader on in one container.
static void on_doomed(GObject *o, GAsyncResult *r, gpointer u) {
    GPtrArray *doomed = u;
    GList *all = webkit_website_data_manager_fetch_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL), *gone = NULL;
    for (GList *l = all; l && g_getenv("PLATELET_DEBUG"); l = l->next) g_printerr("DATA %s %x\n", webkit_website_data_get_name(l->data), webkit_website_data_get_types(l->data));
    for (GList *l = all; l; l = l->next)
        for (guint i = 0; i < doomed->len; i++) if (!g_strcmp0(webkit_website_data_get_name(l->data), doomed->pdata[i])) { gone = g_list_prepend(gone, l->data); break; }
    if (gone) webkit_website_data_manager_remove(WEBKIT_WEBSITE_DATA_MANAGER(o), WEBKIT_WEBSITE_DATA_ALL, gone, NULL, NULL, NULL);
    g_list_free(gone);
    g_list_free_full(all, (GDestroyNotify)webkit_website_data_unref);
    g_ptr_array_unref(doomed);
}

static gboolean sweep_doomed(gpointer u) {
    GPtrArray *doomed = g_object_steal_data(u, "doomed");
    // One the reader has turned to in the meantime stays.
    for (guint i = doomed ? doomed->len : 0; i-- > 0;) if (g_hash_table_contains(touched, doomed->pdata[i])) g_ptr_array_remove_index_fast(doomed, i);
    if (doomed && doomed->len) webkit_website_data_manager_fetch(u, WEBKIT_WEBSITE_DATA_ALL, NULL, on_doomed, doomed);
    else if (doomed) g_ptr_array_unref(doomed);
    return G_SOURCE_REMOVE;
}

static void arrive(WebKitWebView *web, Watch *w, char *site) {
    WebKitWebsiteDataManager *m = webkit_web_context_get_website_data_manager(webkit_web_view_get_context(web));
    for (guint i = 0; i < w->hops->len; i++) {
        const char *hop = w->hops->pdata[i];
        if (w->alone || !level || !touched || !g_strcmp0(hop, site) || !g_strcmp0(hop, w->from) || g_hash_table_contains(touched, hop)) continue;
        GPtrArray *doomed = g_object_get_data(G_OBJECT(m), "doomed");
        if (!doomed) {
            g_object_set_data(G_OBJECT(m), "doomed", doomed = g_ptr_array_new_with_free_func(g_free));
            // Held until then, as the container may be deleted in the meantime.
            g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, g_getenv("PLATELET_DEBUG") ? 2 : LATER, sweep_doomed, g_object_ref(m), g_object_unref);
        }
        if (!g_ptr_array_find_with_equal_func(doomed, hop, g_str_equal, NULL)) g_ptr_array_add(doomed, g_strdup(hop));

    }
    g_ptr_array_set_size(w->hops, 0);
}

static void add_hop(Watch *w, const char *site) { if (site) g_ptr_array_add(w->hops, g_strdup(site)); }

void guard_moved(WebKitWebView *web, WebKitLoadEvent event) {
    Watch *w = watch_of(web);
    if (!w) return;
    char *site = site_of(webkit_web_view_get_uri(web));
    if (event == WEBKIT_LOAD_STARTED) {
        // Whoever is sent on at once, without having done anything, was only passing through.
        if (w->at && !w->fresh && !w->handled && g_get_monotonic_time() - w->since < BRIEF * G_USEC_PER_SEC) add_hop(w, w->at);
        else { g_ptr_array_set_size(w->hops, 0); g_free(w->from); w->from = g_strdup(w->at); }
        w->fresh = false;
        if (w->plain && !w->slow) w->slow = g_timeout_add_seconds(SLOW, too_slow, web);
    }
    if (event == WEBKIT_LOAD_REDIRECTED && g_strcmp0(site, w->going)) add_hop(w, w->going);
    if (event == WEBKIT_LOAD_STARTED || event == WEBKIT_LOAD_REDIRECTED) { g_free(w->going); w->going = g_strdup(site); }
    if (event == WEBKIT_LOAD_COMMITTED) {
        drop_plain(w);
        arrive(web, w, site);
        g_free(w->at);
        w->at = g_strdup(site);
        w->since = g_get_monotonic_time();
        w->handled = false;
        g_hash_table_remove_all(w->blocked);
        w->total = 0;
    }
    g_free(site);
}

static void drop_files(const char *folder) {
    GDir *d = g_dir_open(folder, 0, NULL);
    const char *name;
    while (d && (name = g_dir_read_name(d))) { char *f = g_build_filename(folder, name, NULL); g_unlink(f); g_free(f); }
    if (d) g_dir_close(d);
}

static bool names_site(const char *text, gsize size, const char *site) {
    gsize n = strlen(site);
    for (gsize i = 0; i + n <= size; i++)
        if (!memcmp(text + i, site, n) && (!i || !g_ascii_isalnum(text[i - 1]) || text[i - 1] == '.') && (i + n == size || !(g_ascii_isalnum(text[i + n]) || text[i + n] == '.' || text[i + n] == '-'))) return true;
    return false;
}

// WebKit leaves the folder of an emptied site behind, with the site's name in it.
static void drop_origins(const char *storage_folder, const char *site) {
    GDir *over = g_dir_open(storage_folder, 0, NULL);
    const char *a, *b;
    while (over && (a = g_dir_read_name(over))) {
        char *in = g_build_filename(storage_folder, a, NULL);
        GDir *d = g_dir_open(in, 0, NULL);
        while (d && (b = g_dir_read_name(d))) {
            char *at = g_build_filename(in, b, NULL), *file = g_build_filename(at, "origin", NULL), *text = NULL;
            gsize size = 0;
            // Only the empty ones: rmdir fails where anything else is left.
            if (g_file_get_contents(file, &text, &size, NULL) && names_site(text, size, site)) { g_unlink(file); if (g_rmdir(at)) g_file_set_contents_full(file, text, (gssize)size, G_FILE_SET_CONTENTS_NONE, 0600, NULL); }
            g_free(text); g_free(file); g_free(at);
        }
        if (d) g_dir_close(d);
        g_rmdir(in);
        g_free(in);
    }
    if (over) g_dir_close(over);
}

// WebKit empties these two files, but the old words stay in the parts it no longer uses. Both fill again by
// themselves: with the signs of sites, and with what it learns about trackers.
void guard_end(const GPtrArray *sites) {
    if (!forgot) return;
    for (guint f = 0; folders && f < folders->len; f++) {
        char *storage = g_build_filename(folders->pdata[f], "storage", NULL), *itp = g_build_filename(folders->pdata[f], "itp", NULL);
        for (guint i = 0; sites && i < sites->len; i++) { const char *base = soup_tld_get_base_domain(sites->pdata[i], NULL); drop_origins(storage, base ? base : sites->pdata[i]); }
        drop_files(itp);
        drop_files(icon_folders->pdata[f]);
        g_free(storage); g_free(itp);
    }
}

static void write_touched(void) {
    forgot = true;
    GString *s = g_string_new(NULL);
    GHashTableIter i;
    gpointer k;
    g_hash_table_iter_init(&i, touched);
    while (g_hash_table_iter_next(&i, &k, NULL)) g_string_append_printf(s, "%s\n", (char *)k);
    g_file_set_contents_full(touched_file, s->str, (gssize)s->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_string_free(s, TRUE);
}

void guard_forget(const char *name) {
    if (!touched) read_touched(NULL);
    const char *base = name ? soup_tld_get_base_domain(name, NULL) : NULL;
    if (name) g_hash_table_remove(touched, base ? base : name); else g_hash_table_remove_all(touched);
    write_touched();
}

void guard_keep(const char *names) {
    if (!touched) read_touched(NULL);
    char **keep = g_strsplit(names, " ", -1);
    GHashTableIter i;
    gpointer k;
    g_hash_table_iter_init(&i, touched);
    while (g_hash_table_iter_next(&i, &k, NULL)) {
        bool stays = false;
        for (int n = 0; keep[n] && !stays; n++) {
            const char *base = *keep[n] ? soup_tld_get_base_domain(keep[n], NULL) : NULL;
            stays = !strcmp(k, base ? base : keep[n]);
        }
        if (!stays) g_hash_table_iter_remove(&i);
    }
    g_strfreev(keep);
    write_touched();
}

/* ---- what was blocked ---- */

// Counted by page.c, which hears of it in the page's process: "host count host count ...".
static gboolean on_message(WebKitWebView *web, WebKitUserMessage *m, gpointer u) {
    (void)u;
    Watch *w = watch_of(web);
    if (!w || g_strcmp0(webkit_user_message_get_name(m), "blocked")) return FALSE;
    GVariant *v = webkit_user_message_get_parameters(m);
    if (!v || !g_variant_is_of_type(v, G_VARIANT_TYPE_STRING)) return FALSE;
    char **part = g_strsplit(g_variant_get_string(v, NULL), " ", -1);
    for (int i = 0; part[i] && part[i + 1]; i += 2) {
        int n = CLAMP(atoi(part[i + 1]), 0, 100000);
        w->total += n;
        // No page needs more names than anyone would read.
        if (g_hash_table_size(w->blocked) < 60 || g_hash_table_contains(w->blocked, part[i]))
            g_hash_table_replace(w->blocked, g_strdup(part[i]), GINT_TO_POINTER(n + GPOINTER_TO_INT(g_hash_table_lookup(w->blocked, part[i]))));
    }
    g_strfreev(part);
    return TRUE;
}

void guard_tell(WebKitWebView *web, int id) {
    Watch *w = watch_of(web);
    if (!w) return;
    GString *s = g_string_new(NULL);
    g_string_append_printf(s, "shield %d %d", id, w->total);
    GHashTableIter i;
    gpointer k, n;
    g_hash_table_iter_init(&i, w->blocked);
    while (g_hash_table_iter_next(&i, &k, &n)) g_string_append_printf(s, " %s %d", (char *)k, GPOINTER_TO_INT(n));
    host.say(s->str);
    g_string_free(s, TRUE);
}

/* ---- less to be known by ---- */

static void add_name(const char *name, void *u) { g_ptr_array_add(u, g_strdup_printf("*://%s/*", name)); }

static void put_script(WebKitUserContentManager *m, int how, bool gpc, const char *const *on, const char *const *off) {
    char *source = g_strdup_printf("(%s)(\"%s\", %d, %s);", script, seed, how, gpc ? "true" : "false");
    WebKitUserScript *s = webkit_user_script_new(source, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, on, off);
    webkit_user_content_manager_add_script(m, s);
    webkit_user_script_unref(s);
    g_free(source);
}

static void set_feature(WebKitSettings *s, const char *name, bool on) {
    static WebKitFeatureList *all;
    if (!all) all = webkit_settings_get_all_features();
    for (gsize i = 0; i < webkit_feature_list_get_length(all); i++) {
        WebKitFeature *f = webkit_feature_list_get(all, i);
        if (!strcmp(webkit_feature_get_identifier(f), name)) { webkit_settings_set_feature_enabled(s, f, on); return; }
    }
}

void guard_dress(WebKitWebView *web, WebKitUserContentManager *m, bool gpc) {
    // WebKit has the wish not to be sold itself since 2.54, switched off. Older ones get it from guard.js.
    set_feature(webkit_web_view_get_settings(web), "GlobalPrivacyControl", gpc);
    if (secure) webkit_user_content_manager_add_filter(m, secure);
    if (!script || (!level && !gpc)) return;
    GPtrArray *free_ = g_ptr_array_new_with_free_func(g_free);
    host.every("traits", false, add_name, free_);
    bool some = free_->len > 0;
    g_ptr_array_add(free_, NULL);
    const char *const *list = some ? (const char *const *)free_->pdata : NULL;
    put_script(m, level, gpc, NULL, list);
    if (some && gpc && level) put_script(m, 0, true, list, NULL);
    g_ptr_array_unref(free_);
}

static void settle_view(WebKitWebView *web) {
    WebKitSettings *s = webkit_web_view_get_settings(web);
    // Nothing is looked up, connected to or fetched before the reader asks for it. The reports of clicks are
    // stopped in page.c.
    const char *off[] = { "LinkPreconnect", "LinkDNSPrefetch", "LinkPreconnectEarlyHints", "LinkPrefetch", "SpeculationRulesPrefetch", "PrivateClickMeasurement", "PrivateTokenUsageByThirdParty", NULL };
    for (int i = 0; off[i]; i++) set_feature(s, off[i], false);
    // Workers cannot be reached by the script, so with the strict setting they cannot draw.
    set_feature(s, "OffscreenCanvasInWorkers", level < 2);
}

void guard_asked(WebKitWebView *web, const char *url) {
    Watch *w = watch_of(web);
    if (w && url && can_be_secure(url) && g_strcmp0(w->plain, url)) { drop_plain(w); w->plain = g_strdup(url); }
}

// WebKit keeps the cookies of others away from all pages or from none. So they are let in only while a page
// is open for which the reader wants them.
static GPtrArray *all_views;
static void let_in(WebKitWebContext *c) {
    bool open = false;
    for (guint i = 0; i < all_views->len; i++) { WebKitWebView *v = all_views->pdata[i]; open |= watch_of(v)->cross && webkit_web_view_get_context(v) == c; }
    WebKitWebsiteDataManager *m = webkit_web_context_get_website_data_manager(c);
    if (webkit_website_data_manager_get_itp_enabled(m) != open) return;
    webkit_website_data_manager_set_itp_enabled(m, !open);
    webkit_cookie_manager_set_accept_policy(webkit_web_context_get_cookie_manager(c), open ? WEBKIT_COOKIE_POLICY_ACCEPT_ALWAYS : WEBKIT_COOKIE_POLICY_ACCEPT_NO_THIRD_PARTY);
}

void guard_site(WebKitWebView *web, const char *url) {
    Watch *w = watch_of(web);
    if (!url || !w) return;
    w->cross = host.may("cross", url, false);
    let_in(webkit_web_view_get_context(web));
}

static void on_gone(WebKitWebView *web, gpointer u) {
    (void)u;
    if (!g_ptr_array_remove_fast(all_views, web)) return;
    let_in(webkit_web_view_get_context(web));
}

void guard_view(WebKitWebView *web, int id, bool alone) {
    Watch *w = g_new0(Watch, 1);
    w->id = id;
    w->alone = alone;
    w->hops = g_ptr_array_new_with_free_func(g_free);
    w->blocked = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_object_set_data_full(G_OBJECT(web), "guard", w, free_watch);
    g_signal_connect(web, "user-message-received", G_CALLBACK(on_message), NULL);
    if (!all_views) all_views = g_ptr_array_new();
    g_ptr_array_add(all_views, web);
    g_signal_connect(web, "destroy", G_CALLBACK(on_gone), NULL);
    settle_view(web);
    if (!touched && !alone) read_touched(usual);
}

/* ---- lines from the browser ---- */

void guard_folder(const char *data, const char *icons) {
    if (!folders) folders = g_ptr_array_new_with_free_func(g_free);
    if (!icon_folders) icon_folders = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < folders->len; i++) if (!strcmp(folders->pdata[i], data)) return;
    g_ptr_array_add(folders, g_strdup(data));
    g_ptr_array_add(icon_folders, g_strdup(icons));
}

void guard_start(const GuardHost *h, WebKitUserContentFilterStore *s, const char *data, WebKitWebsiteDataManager *m) {
    host = *h;
    store = s;
    touched_file = g_build_filename(data, "used-sites", NULL);
    usual = m;
    // New in every run, so that a changed drawing is no lasting mark either.
    seed = g_strdup_printf("%08x%08x%08x", g_random_int(), g_random_int(), g_random_int());
}

void guard_decided(const char *kind) {
    if (!strcmp(kind, "http")) { stale = true; g_idle_add(make_soon, NULL); }
    if (!strcmp(kind, "traits")) host.dress_all();
}

bool guard_run(const char *verb, const char *rest) {
    if (!strcmp(verb, "guard")) {
        // `guard LEVEL FIRST`: 0 is off, 1 the usual, 2 strict; and whether encryption is tried first.
        int l = 1, f = 1;
        if (sscanf(rest, "%d %d", &l, &f) < 1) return true;
        if (first != (f != 0)) { first = f != 0; stale = true; g_idle_add(make_soon, NULL); }
        if (level != l) { level = CLAMP(l, 0, 2); host.dress_all(); }
        return true;
    }
    if (!strcmp(verb, "guard-script")) {
        g_clear_pointer(&script, g_free);
        if (!g_file_get_contents(rest, &script, NULL, NULL)) host.say("log guard: its script is missing");
        host.dress_all();
        return true;
    }
    if (!strcmp(verb, "bad-hosts")) { hosts_open(&bad, rest); return true; }
    return false;
}
