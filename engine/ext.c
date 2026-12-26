#include "ext.h"
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

#define SCHEME "platelet-ext"
#define MAX_FILE (64u << 20)

typedef struct { guint32 at, packed, size; int method; } Entry;
typedef struct { char *id; char **allow, **block; char **js, **css; bool all_frames, start, main; } Script;
typedef struct {
    char *id, *world, *handler, *shim, *shim_page;
    GBytes *zip;
    GHashTable *files;
    GHashTable *joined;  // page scripts that load modules, by path, with those put in
    JSCValue *manifest;
    GPtrArray *scripts, *hosts, *open;  // Script*, char*, char* patterns pages may load
    WebKitWebView *background;
    bool ready, first;
    GPtrArray *views;    // the extension's own pages, background included
    GPtrArray *waiting;  // messages for a background page that is still loading
    JSCValue *store[3];
    JSCValue *menus;     // its entries for the page's menu, as it last listed them
    int lent;            // the tab it was called in, and that tab's site then
    char *lent_to;
    GPtrArray *more;     // what the reader allowed after installing: permissions and host patterns
    char *words;
    struct Question *question;
    // For extensions that steer the connection:
    bool steers;         // whether it may ask for that at all
    bool listens;        // it wants to be asked about every connection
    WebKitWebView *offscreen; // a page of its own that nobody sees
    WebKitScriptMessageReply *offscreen_reply;
    char *wish, *script; // its proxy settings: as it wrote them, and as a script that chooses
} Ext;
// Something the extension asked for that the reader has yet to answer.
typedef struct Question { WebKitScriptMessageReply *reply; JSCContext *js; GPtrArray *wants; } Question;
// A message on its way to several pages; the first real answer wins.
typedef struct { WebKitScriptMessageReply *reply; JSCContext *js; int left; bool done, passed; } Ask;
typedef struct { Ext *ext; WebKitWebView *from; char *json; Ask *ask; bool fetch; } Later;

static const char *AREAS[3] = { "local", "sync", "session" };
static GPtrArray *all;
static WebKitWebContext *context;
static JSCContext *json;
static char *shim_source, *data_dir;
static ExtHost host;

// ---- The package

static guint32 u32(const guint8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (guint32)p[3] << 24; }
static guint32 u16(const guint8 *p) { return p[0] | p[1] << 8; }

static GHashTable *read_index(GBytes *zip) {
    gsize n;
    const guint8 *b = g_bytes_get_data(zip, &n);
    if (n < 22) return NULL;
    gsize e = n - 22;
    for (gsize low = n > 65557 ? n - 65557 : 0; u32(b + e) != 0x06054b50; e--) if (e == low) return NULL;
    guint count = u16(b + e + 10);
    guint32 dir_size = u32(b + e + 12), dir_at = u32(b + e + 16);
    // A .crx has a signature in front of the package, which shifts every offset.
    if ((guint64)dir_at + dir_size > e) return NULL;
    gsize shift = e - dir_size - dir_at, at = shift + dir_at;
    GHashTable *files = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    for (guint i = 0; i < count; i++) {
        if (at + 46 > e || u32(b + at) != 0x02014b50) break;
        guint name = u16(b + at + 28);
        if (at + 46 + name > e) break;
        Entry *f = g_new(Entry, 1);
        *f = (Entry){ .at = (guint32)(u32(b + at + 42) + shift), .packed = u32(b + at + 20), .size = u32(b + at + 24), .method = (int)u16(b + at + 10) };
        g_hash_table_replace(files, g_strndup((const char *)b + at + 46, name), f);
        at += 46 + name + u16(b + at + 30) + u16(b + at + 32);
    }
    return files;
}

static GBytes *read_file(Ext *x, const char *path) {
    while (*path == '/') path++;
    if (g_str_has_prefix(path, "./")) path += 2;
    Entry *f = g_hash_table_lookup(x->files, path);
    if (!f || f->size > MAX_FILE) return NULL;
    gsize n;
    const guint8 *b = g_bytes_get_data(x->zip, &n);
    if ((guint64)f->at + 30 > n || u32(b + f->at) != 0x04034b50) return NULL;
    guint64 at = (guint64)f->at + 30 + u16(b + f->at + 26) + u16(b + f->at + 28);
    if (at + f->packed > n) return NULL;
    if (f->method == 0) return g_bytes_new_from_bytes(x->zip, at, f->packed);
    if (f->method != 8) return NULL;
    guint8 *out = g_malloc(f->size + 1);
    gsize in_at = 0, out_at = 0;
    GConverter *z = G_CONVERTER(g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW));
    GConverterResult r = G_CONVERTER_CONVERTED;
    while (r == G_CONVERTER_CONVERTED && out_at <= f->size) {
        gsize got = 0, put = 0;
        r = g_converter_convert(z, b + at + in_at, f->packed - in_at, out + out_at, f->size + 1 - out_at, G_CONVERTER_INPUT_AT_END, &got, &put, NULL);
        in_at += got;
        out_at += put;
    }
    g_object_unref(z);
    if (r != G_CONVERTER_FINISHED || out_at != f->size) { g_free(out); return NULL; }
    return g_bytes_new_take(out, out_at);
}

static char *read_text(Ext *x, const char *path) {
    GBytes *b = read_file(x, path);
    if (!b) return NULL;
    gsize n;
    const char *s = g_bytes_get_data(b, &n);
    if (n >= 3 && !memcmp(s, "\xef\xbb\xbf", 3)) { s += 3; n -= 3; }
    char *t = g_utf8_make_valid(s ? s : "", (gssize)n);
    g_bytes_unref(b);
    return t;
}

// ---- Modules

static char *joiner; // modules-all.js
void ext_modules(const char *path) { g_free(joiner); joiner = g_strdup(path); }

static JSCValue *give_text(const char *path, gpointer x) {
    char *t = read_text(x, path);
    JSCValue *v = t ? jsc_value_new_string(jsc_context_get_current(), t) : jsc_value_new_null(jsc_context_get_current());
    g_free(t);
    return v;
}

static char *give_names(gpointer x) {
    GString *s = g_string_new(NULL);
    GHashTableIter i; gpointer name;
    for (g_hash_table_iter_init(&i, ((Ext *)x)->files); g_hash_table_iter_next(&i, &name, NULL);) if (!strpbrk(name, "\r\n")) g_string_append_printf(s, "%s\n", (char *)name);
    return g_string_free(s, FALSE);
}

// The text of a script that runs in a page. One that loads modules gets them put in front, see modules.js.
static char *read_script_text(Ext *x, const char *path) {
    if (!x->joined) x->joined = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    const char *known = g_hash_table_lookup(x->joined, path);
    if (known) return g_strdup(known);
    char *text = read_text(x, path), *program = NULL;
    static GRegex *call;
    if (!call) call = g_regex_new("\\bimport\\s*(/\\*.*?\\*/\\s*)?\\(", G_REGEX_OPTIMIZE, 0, NULL);
    if (!text || !joiner || !g_regex_match(call, text, 0, NULL) || !g_file_get_contents(joiner, &program, NULL, NULL)) return text;
    // In a context of its own, as the code of a big extension takes memory that is only needed now.
    JSCContext *js = jsc_context_new();
    JSCValue *make = jsc_context_evaluate(js, program, -1);
    JSCValue *read = jsc_value_new_function(js, "read", G_CALLBACK(give_text), x, NULL, JSC_TYPE_VALUE, 1, G_TYPE_STRING);
    JSCValue *list = jsc_value_new_function(js, "list", G_CALLBACK(give_names), x, NULL, G_TYPE_STRING, 0);
    JSCValue *join = jsc_value_is_function(make) ? jsc_value_function_call(make, JSC_TYPE_VALUE, read, JSC_TYPE_VALUE, list, G_TYPE_NONE) : NULL;
    JSCValue *out = join && jsc_value_is_function(join) ? jsc_value_function_call(join, G_TYPE_STRING, path, G_TYPE_STRING, text, G_TYPE_NONE) : NULL;
    JSCException *wrong = jsc_context_get_exception(js);
    if (wrong) g_printerr("modules of %s: %s\n", x->id, jsc_exception_get_message(wrong));
    if (out && jsc_value_is_string(out)) { g_free(text); text = jsc_value_to_string(out); }
    g_hash_table_insert(x->joined, g_strdup(path), g_strdup(text));
    g_clear_object(&out); g_clear_object(&join); g_object_unref(read); g_object_unref(list); g_object_unref(make); g_object_unref(js);
    g_free(program);
    return text;
}

// ---- JSON

static JSCValue *parse(const char *s) {
    JSCValue *v = jsc_value_new_from_json(json, s);
    jsc_context_clear_exception(json);
    return v;
}

static JSCValue *get(JSCValue *o, const char *name) {
    if (!o || !jsc_value_is_object(o)) return NULL;
    JSCValue *v = jsc_value_object_get_property(o, name);
    if (jsc_value_is_undefined(v) || jsc_value_is_null(v)) { g_object_unref(v); return NULL; }
    return v;
}

static char *get_text(JSCValue *o, const char *name) {
    JSCValue *v = get(o, name);
    char *s = v && jsc_value_is_string(v) ? jsc_value_to_string(v) : NULL;
    g_clear_object(&v);
    return s;
}

static bool get_bool(JSCValue *o, const char *name) {
    JSCValue *v = get(o, name);
    bool b = v && jsc_value_to_boolean(v);
    g_clear_object(&v);
    return b;
}

static int get_int(JSCValue *o, const char *name) {
    JSCValue *v = get(o, name);
    int n = v && jsc_value_is_number(v) ? jsc_value_to_int32(v) : 0;
    g_clear_object(&v);
    return n;
}

static char *to_json(JSCValue *v) { char *s = v ? jsc_value_to_json(v, 0) : NULL; return s ? s : g_strdup("null"); }

static GPtrArray *get_list(JSCValue *o, const char *name) {
    GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
    JSCValue *v = get(o, name);
    if (v && jsc_value_is_array(v)) {
        int n = get_int(v, "length");
        for (int i = 0; i < n; i++) {
            JSCValue *e = jsc_value_object_get_property_at_index(v, (guint)i);
            if (jsc_value_is_string(e)) g_ptr_array_add(a, jsc_value_to_string(e));
            g_object_unref(e);
        }
    }
    g_clear_object(&v);
    return a;
}

static char **finish(GPtrArray *a) { g_ptr_array_add(a, NULL); return (char **)g_ptr_array_free(a, FALSE); }

// Adds a match pattern in the forms WebKit takes. Things that are not patterns are left out.
static void add_pattern(GPtrArray *to, const char *p) {
    if (!strcmp(p, "<all_urls>")) p = "*://*/*";
    if (g_str_has_prefix(p, "*://")) {
        g_ptr_array_add(to, g_strconcat("https", p + 1, NULL));
        g_ptr_array_add(to, g_strconcat("http", p + 1, NULL));
    } else if (g_str_has_prefix(p, "https://") || g_str_has_prefix(p, "http://")) g_ptr_array_add(to, g_strdup(p));
}

static char **get_patterns(JSCValue *o, const char *name) {
    GPtrArray *in = get_list(o, name), *out = g_ptr_array_new();
    for (guint i = 0; i < in->len; i++) add_pattern(out, in->pdata[i]);
    g_ptr_array_unref(in);
    return finish(out);
}

// ---- Page scripts

static void free_script(gpointer p) {
    Script *s = p;
    g_free(s->id); g_strfreev(s->allow); g_strfreev(s->block); g_strfreev(s->js); g_strfreev(s->css);
    g_free(s);
}

static Script *read_script(JSCValue *o, const char *id) {
    Script *s = g_new0(Script, 1);
    s->id = g_strdup(id);
    s->allow = get_patterns(o, "matches");
    JSCValue *old = get(o, "exclude_matches");
    s->block = get_patterns(o, old ? "exclude_matches" : "excludeMatches");
    // <all_urls> does not mean the extensions' own pages.
    guint n = s->block ? g_strv_length(s->block) : 0;
    s->block = g_renew(char *, s->block, n + 2);
    s->block[n] = g_strdup("platelet-ext://*/*");
    s->block[n + 1] = NULL;
    g_clear_object(&old);
    s->js = finish(get_list(o, "js"));
    s->css = finish(get_list(o, "css"));
    s->all_frames = get_bool(o, "all_frames") || get_bool(o, "allFrames");
    char *when = get_text(o, "run_at"), *world = get_text(o, "world");
    if (!when) when = get_text(o, "runAt");
    s->start = when && !strcmp(when, "document_start");
    s->main = world && !strcmp(world, "MAIN");
    g_free(when); g_free(world);
    return s;
}

static void on_message_free(gpointer p, GClosure *c) { (void)c; g_free(p); }
static gboolean on_message(WebKitUserContentManager *m, JSCValue *value, WebKitScriptMessageReply *reply, gpointer id);
static void start_background(Ext *x);

// Lets code in `world` reach this extension's half of the bridge. The page itself never can.
static void connect_bridge(Ext *x, WebKitUserContentManager *m, const char *world) {
    char *signal = g_strdup_printf("script-message-with-reply-received::%s", x->handler);
    char *mark = g_strdup_printf("bridge-%s", x->handler);
    if (!g_object_get_data(G_OBJECT(m), mark)) {
        g_object_set_data(G_OBJECT(m), mark, m);
        // By name, not pointer: the view may outlive the extension.
        g_signal_connect_data(m, signal, G_CALLBACK(on_message), g_strdup(x->id), on_message_free, 0);
        webkit_user_content_manager_register_script_message_handler_with_reply(m, x->handler, world);
    }
    g_free(signal); g_free(mark);
}

static void add_js(WebKitUserContentManager *m, const char *source, bool all_frames, bool start, const char *world, char **allow, char **block) {
    WebKitUserContentInjectedFrames f = all_frames ? WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES : WEBKIT_USER_CONTENT_INJECT_TOP_FRAME;
    WebKitUserScriptInjectionTime t = start ? WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START : WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END;
    const char *const *a = (const char *const *)allow, *const *b = (const char *const *)block;
    WebKitUserScript *s = world ? webkit_user_script_new_for_world(source, f, t, world, a, b) : webkit_user_script_new(source, f, t, a, b);
    webkit_user_content_manager_add_script(m, s);
    webkit_user_script_unref(s);
}

void ext_dress(WebKitUserContentManager *m) {
    webkit_user_content_manager_remove_all_style_sheets(m);
    for (guint i = 0; all && i < all->len; i++) {
        Ext *x = all->pdata[i];
        connect_bridge(x, m, x->world);
        for (guint j = 0; j < x->scripts->len; j++) {
            Script *s = x->scripts->pdata[j];
            // An empty list would mean every page.
            if (!s->allow[0]) continue;
            if (!s->main) add_js(m, x->shim, s->all_frames, true, x->world, s->allow, s->block);
            for (char **f = s->js; *f; f++) {
                char *source = s->main ? read_text(x, *f) : read_script_text(x, *f);
                if (source) add_js(m, source, s->all_frames, s->start, s->main ? NULL : x->world, s->allow, s->block);
                g_free(source);
            }
            for (char **f = s->css; *f; f++) {
                char *source = read_text(x, *f);
                if (!source) continue;
                // WebKitGTK drops sheets of the author level that come from outside the page.
                WebKitUserStyleSheet *c = webkit_user_style_sheet_new(source, s->all_frames ? WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES : WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                    WEBKIT_USER_STYLE_LEVEL_USER, (const char *const *)s->allow, (const char *const *)s->block);
                webkit_user_content_manager_add_style_sheet(m, c);
                webkit_user_style_sheet_unref(c);
                g_free(source);
            }
        }
    }
}

// ---- Messages

static Ext *find_ext(const char *id) {
    for (guint i = 0; all && i < all->len; i++) if (!strcmp(((Ext *)all->pdata[i])->id, id)) return all->pdata[i];
    return NULL;
}

static ExtTab *tab_of(int id, WebKitWebView *web) {
    static ExtTab tabs[64];
    int n = host.tabs(tabs, 64);
    for (int i = 0; i < n; i++) if (web ? tabs[i].web == web : id ? tabs[i].id == id : tabs[i].active) return &tabs[i];
    return NULL;
}

static const char *url_of(const ExtTab *t) {
    const char *now = t->web ? webkit_web_view_get_uri(t->web) : NULL;
    return now ? now : t->url;
}

// Whether the extension may work on pages at `url`.
static bool may_touch(Ext *x, const char *url) {
    GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
    const char *name = u ? g_uri_get_host(u) : NULL;
    bool ok = false;
    for (guint i = 0; name && !ok && i < x->hosts->len; i++) {
        const char *p = x->hosts->pdata[i], *h = strstr(p, "://");
        if (!h || strncmp(p, url, (size_t)(h - p) + 3)) continue;
        char *want = g_strndup(h + 3, strcspn(h + 3, "/"));
        if (!strcmp(want, "*")) ok = true;
        else if (g_str_has_prefix(want, "*.")) ok = !strcmp(name, want + 2) || g_str_has_suffix(name, want + 1);
        else ok = !strcmp(name, want);
        g_free(want);
    }
    if (u) g_uri_unref(u);
    return ok;
}

static bool has_permission(Ext *x, const char *name) {
    GPtrArray *p = get_list(x->manifest, "permissions");
    bool ok = false;
    for (guint i = 0; i < p->len; i++) ok |= !strcmp(p->pdata[i], name);
    g_ptr_array_unref(p);
    for (guint i = 0; i < x->more->len; i++) ok |= !strcmp(x->more->pdata[i], name);
    return ok;
}

static bool may_ever(Ext *x, const char *name) {
    GPtrArray *p = get_list(x->manifest, "optional_permissions");
    bool ok = has_permission(x, name);
    for (guint i = 0; i < p->len; i++) ok |= !strcmp(p->pdata[i], name);
    g_ptr_array_unref(p);
    return ok;
}

static char *origin_of(const char *url) {
    GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
    char *s = u && g_uri_get_host(u) ? g_strdup_printf("%s://%s:%d", g_uri_get_scheme(u), g_uri_get_host(u), g_uri_get_port(u)) : NULL;
    if (u) g_uri_unref(u);
    return s;
}

// Whether the extension may work in this tab: by its own hosts, or because the reader called it there.
// Such a loan ends when the tab goes to another site.
static bool may_use(Ext *x, const ExtTab *t) {
    const char *url = url_of(t);
    if (may_touch(x, url)) return true;
    if (!x->lent || x->lent != t->id) return false;
    char *here = origin_of(url);
    bool ok = here && !g_strcmp0(here, x->lent_to);
    g_free(here);
    return ok;
}

static JSCValue *describe(Ext *x, const ExtTab *t) {
    const char *url = url_of(t), *title = t->web ? webkit_web_view_get_title(t->web) : t->title;
    JSCValue *o = jsc_value_new_object(json, NULL, NULL);
#define PUT(name, value) do { JSCValue *v_ = value; jsc_value_object_set_property(o, name, v_); g_object_unref(v_); } while (0)
    PUT("id", jsc_value_new_number(json, t->id));
    PUT("index", jsc_value_new_number(json, t->index));
    PUT("windowId", jsc_value_new_number(json, 1));
    PUT("active", jsc_value_new_boolean(json, t->active));
    PUT("highlighted", jsc_value_new_boolean(json, t->active));
    PUT("incognito", jsc_value_new_boolean(json, FALSE));
    // In no group. Without this, extensions go looking for one.
    PUT("groupId", jsc_value_new_number(json, -1));
    PUT("pinned", jsc_value_new_boolean(json, FALSE));
    PUT("hidden", jsc_value_new_boolean(json, FALSE));
    PUT("status", jsc_value_new_string(json, t->web && webkit_web_view_is_loading(t->web) ? "loading" : "complete"));
    PUT("discarded", jsc_value_new_boolean(json, !t->web));
    if (url && (may_use(x, t) || has_permission(x, "tabs"))) {
        PUT("url", jsc_value_new_string(json, url));
        PUT("title", jsc_value_new_string(json, title ? title : ""));
    }
    return o;
}

static void answer(WebKitScriptMessageReply *reply, JSCContext *js, const char *text) {
    JSCValue *v = jsc_value_new_string(js, text ? text : "");
    webkit_script_message_reply_return_value(reply, v);
    g_object_unref(v);
}

static void settle(Ask *a, const char *text) {
    a->left--;
    // `{}` is a page that listened but had nothing to say. Another may still have the answer.
    bool passed = text && !strcmp(text, "{}");
    bool real = text && *text && !passed && strcmp(text, "{\"no\":1}");
    a->passed |= passed;
    if (!a->done && (real || a->left == 0)) { a->done = true; answer(a->reply, a->js, real ? text : a->passed ? "{}" : "{\"no\":1}"); }
    if (a->left == 0) { webkit_script_message_reply_unref(a->reply); g_object_unref(a->js); g_free(a); }
}

static void on_answer(GObject *o, GAsyncResult *r, gpointer u) {
    GError *e = NULL;
    JSCValue *v = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(o), r, &e);
    char *s = v && jsc_value_is_string(v) ? jsc_value_to_string(v) : NULL;
    if (u) settle(u, s);
    g_free(s);
    g_clear_object(&v);
    g_clear_error(&e);
}

// Calls the shim in `web`: in the extension's world on a web page, or in the page on its own.
static void call(Ext *x, WebKitWebView *web, const char *kind, const char *text, GAsyncReadyCallback done, gpointer u) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&b, "{sv}", "k", g_variant_new_string(kind));
    g_variant_builder_add(&b, "{sv}", "d", g_variant_new_string(text));
    const char *world = g_ptr_array_find(x->views, web, NULL) ? NULL : x->world;
    webkit_web_view_call_async_javascript_function(web, "return globalThis.__platelet ? await globalThis.__platelet(k, d) : '{\"no\":1}'", -1,
        g_variant_builder_end(&b), world, NULL, NULL, done, u);
}

static void tell(Ext *x, WebKitWebView *web, const char *kind, const char *text, Ask *ask) { call(x, web, kind, text, on_answer, ask); }

static void tell_all(Ext *x, const char *kind, const char *text, bool pages_too) {
    for (guint i = 0; i < x->views->len; i++) tell(x, x->views->pdata[i], kind, text, NULL);
    ExtTab tabs[64];
    int n = pages_too ? host.tabs(tabs, 64) : 0;
    for (int i = 0; i < n; i++) if (tabs[i].web && !g_ptr_array_find(x->views, tabs[i].web, NULL)) tell(x, tabs[i].web, kind, text, NULL);
}

// Sends a message to the extension's own pages, other than the one it came from.
static void send_in(Ext *x, WebKitWebView *from, const char *text, Ask *ask) {
    ask->left = 1;
    for (guint i = 0; i < x->views->len; i++) {
        if (x->views->pdata[i] == from) continue;
        ask->left++;
        tell(x, x->views->pdata[i], "message", text, ask);
    }
    settle(ask, NULL);
}

static void free_later(gpointer p) { Later *l = p; g_object_unref(l->from); g_free(l->json); g_free(l); }

static void flush(Ext *x) {
    GPtrArray *w = x->waiting;
    x->waiting = g_ptr_array_new_with_free_func(free_later);
    for (guint i = 0; i < w->len; i++) { Later *l = w->pdata[i]; if (l->fetch) { l->ask->left = 1; tell(x, x->background, "fetch", l->json, l->ask); } else send_in(x, l->from, l->json, l->ask); }
    g_ptr_array_unref(w);
}

// ---- Storage

static char *store_path(Ext *x, int area) { return g_strdup_printf("%s/%s.%s.json", data_dir, x->id, AREAS[area]); }

static JSCValue *store_of(Ext *x, int area) {
    if (!x->store[area]) {
        char *path = store_path(x, area), *text = NULL;
        if (area < 2 && g_file_get_contents(path, &text, NULL, NULL)) x->store[area] = parse(text);
        if (!x->store[area] || !jsc_value_is_object(x->store[area])) { g_clear_object(&x->store[area]); x->store[area] = jsc_value_new_object(json, NULL, NULL); }
        g_free(path); g_free(text);
    }
    return x->store[area];
}

static char *storage(Ext *x, JSCValue *q) {
    char *name = get_text(q, "area"), *act = get_text(q, "act"), *out = NULL;
    int area = -1;
    for (int i = 0; i < 3; i++) if (name && !strcmp(name, AREAS[i])) area = i;
    if (area >= 0 && act) {
        JSCValue *s = store_of(x, area);
        if (!strcmp(act, "get")) out = to_json(s);
        else {
            JSCValue *f = jsc_context_evaluate(json, "((s, q) => { const c = {}; const put = (k, v) => { const o = s[k]; if (JSON.stringify(o) === JSON.stringify(v)) return; c[k] = {};"
                " if (o !== undefined) c[k].oldValue = o; if (v !== undefined) { c[k].newValue = v; s[k] = v; } else delete s[k]; };"
                " if (q.act === 'set') for (const k of Object.keys(q.items || {})) put(k, q.items[k]); else for (const k of q.act === 'clear' ? Object.keys(s) : q.keys || []) put(k); return c; })", -1);
            JSCValue *changes = jsc_value_function_call(f, JSC_TYPE_VALUE, s, JSC_TYPE_VALUE, q, G_TYPE_NONE);
            char *c = to_json(changes);
            if (strcmp(c, "{}")) {
                if (area < 2) {
                    char *path = store_path(x, area), *text = to_json(s);
                    g_file_set_contents_full(path, text, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
                    g_free(path); g_free(text);
                }
                char *news = g_strdup_printf("{\"area\":\"%s\",\"changes\":%s}", AREAS[area], c);
                tell_all(x, "storage", news, true);
                g_free(news);
            }
            g_free(c);
            g_object_unref(changes); g_object_unref(f);
        }
    }
    g_free(name); g_free(act);
    return out;
}

static char *shown_name(Ext *x);
static bool from_chrome(Ext *x);

// ---- Steering the connection

// Who steers: `id` names one extension, which may be one that is not back yet since Platelet started, or
// since its page crashed. Then `waits` is true, and connections wait for it and fail after a while.
static struct { char *id; bool waits, barred; } wheel;

typedef struct { SteerAsk *a; guint timer; bool sent; } Asked;
static GHashTable *asked; // by number
enum { PATIENCE = 20 };

static void free_asked(gpointer p) { Asked *k = p; if (k->timer) g_source_remove(k->timer); steer_unref(k->a); g_free(k); }

static void settle_way(guint id, int way, GPtrArray *hops) {
    Asked *k = g_hash_table_lookup(asked, GUINT_TO_POINTER(id));
    if (!k) { if (hops) g_ptr_array_unref(hops); return; }
    if (k->a->proxy) steer_login(k->a, NULL, NULL); else steer_answer(k->a, way, hops);
    g_hash_table_remove(asked, GUINT_TO_POINTER(id));
}

static gboolean on_too_late(gpointer id) {
    Asked *k = g_hash_table_lookup(asked, id);
    if (k) k->timer = 0;
    settle_way(GPOINTER_TO_UINT(id), WAY_FAIL, NULL);
    return G_SOURCE_REMOVE;
}

static JSCValue *page_said(GObject *o, GAsyncResult *r) {
    JSCValue *v = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    char *s = v && jsc_value_is_string(v) ? jsc_value_to_string(v) : NULL;
    JSCValue *out = s ? parse(s) : NULL;
    if (s) { explicit_bzero(s, strlen(s)); g_free(s); }
    g_clear_object(&v);
    return out;
}

static void on_way(GObject *o, GAsyncResult *r, gpointer id) {
    JSCValue *said = page_said(o, r), *list = get(said, "way");
    Ext *x = wheel.id && !wheel.waits ? find_ext(wheel.id) : NULL;
    int n = list && jsc_value_is_array(list) ? get_int(list, "length") : -1;
    // No opinion leaves it to its settings. Anything that cannot be read is no permission to go directly.
    if (!x || n < 0) settle_way(GPOINTER_TO_UINT(id), WAY_FAIL, NULL);
    else if (n == 0) settle_way(GPOINTER_TO_UINT(id), x->script ? WAY_SCRIPT : WAY_DIRECT, NULL);
    else {
        GPtrArray *hops = g_ptr_array_new_with_free_func(steer_hop_free);
        for (int i = 0; i < n && i < 8; i++) {
            JSCValue *e = jsc_value_object_get_property_at_index(list, (guint)i);
            char *kind = get_text(e, "type"), *to = get_text(e, "host");
            SteerHop *h = steer_hop(kind, to, get_int(e, "port"));
            if (h) { h->user = get_text(e, "username"); h->pass = get_text(e, "password"); h->header = get_text(e, "header"); g_ptr_array_add(hops, h); }
            g_free(kind); g_free(to);
            g_object_unref(e);
        }
        settle_way(GPOINTER_TO_UINT(id), hops->len ? WAY_HOPS : WAY_FAIL, hops);
    }
    g_clear_object(&list); g_clear_object(&said);
}

static void on_login_said(GObject *o, GAsyncResult *r, gpointer id) {
    JSCValue *said = page_said(o, r);
    char *user = get_text(said, "username"), *pass = get_text(said, "password");
    Asked *k = g_hash_table_lookup(asked, id);
    if (k) { steer_login(k->a, user, pass); g_hash_table_remove(asked, id); }
    if (user) { explicit_bzero(user, strlen(user)); g_free(user); }
    if (pass) { explicit_bzero(pass, strlen(pass)); g_free(pass); }
    g_clear_object(&said);
}

// Browsers tell these extensions the whole address. Only the host is known here, which is what they go by.
static char *about_line(guint id, const char *to, guint16 port, int who) {
    JSCValue *o = jsc_value_new_object(json, NULL, NULL);
    char *at = g_strdup_printf(strchr(to, ':') ? "[%s]" : "%s", to), *url = port == 80 || port == 443 ? g_strdup_printf("%s://%s/", port == 80 ? "http" : "https", at) : g_strdup_printf("https://%s:%u/", at, port);
    PUT("id", jsc_value_new_number(json, id));
    PUT("url", jsc_value_new_string(json, url));
    PUT("alone", jsc_value_new_boolean(json, who == STEER_ALONE));
    char *s = to_json(o);
    g_object_unref(o);
    g_free(at); g_free(url);
    return s;
}

static void consider(guint id) {
    Asked *k = g_hash_table_lookup(asked, GUINT_TO_POINTER(id));
    if (!k || k->sent) return;
    SteerAsk *a = k->a;
    Ext *x = wheel.id ? find_ext(wheel.id) : NULL;
    if (a->proxy) {
        if (wheel.barred || !wheel.id) { settle_way(id, WAY_FAIL, NULL); return; }
        if (!x || !x->ready) return;
        JSCValue *o = jsc_value_new_object(json, NULL, NULL);
        PUT("host", jsc_value_new_string(json, a->proxy));
        PUT("port", jsc_value_new_number(json, a->proxy_port));
        PUT("realm", jsc_value_new_string(json, a->realm ? a->realm : ""));
        PUT("tries", jsc_value_new_number(json, a->tries));
        char *about = about_line(a->id, a->host, a->port, a->who), *more = to_json(o), *text = g_strdup_printf("{\"about\":%s,\"proxy\":%s}", about, more);
        k->sent = true;
        call(x, x->background, "proxy-login", text, on_login_said, GUINT_TO_POINTER(id));
        g_free(about); g_free(more); g_free(text);
        g_object_unref(o);
    } else if (wheel.barred) settle_way(id, WAY_FAIL, NULL);
    else if (!wheel.id) settle_way(id, WAY_DIRECT, NULL);
    else if (wheel.waits) { if (a->who == STEER_OWN) settle_way(id, WAY_DIRECT, NULL); }
    else if (!x) settle_way(id, WAY_FAIL, NULL);
    else if (x->listens) {
        char *about = about_line(a->id, a->host, a->port, a->who);
        k->sent = true;
        call(x, x->background, "proxy-way", about, on_way, GUINT_TO_POINTER(id));
        g_free(about);
    } else settle_way(id, x->script ? WAY_SCRIPT : WAY_DIRECT, NULL);
}

void ext_steer_ask(SteerAsk *a) {
    if (!asked) asked = g_hash_table_new_full(NULL, NULL, NULL, free_asked);
    Asked *k = g_new0(Asked, 1);
    k->a = steer_ref(a);
    k->timer = g_timeout_add_seconds(PATIENCE, on_too_late, GUINT_TO_POINTER(a->id));
    g_hash_table_replace(asked, GUINT_TO_POINTER(a->id), k);
    consider(a->id);
}

void ext_steer_told(guint id, const char *to, guint16 port, const char *error) {
    Ext *x = wheel.id ? find_ext(wheel.id) : NULL;
    if (!x || !x->ready) return;
    char *about = about_line(id, to, port, STEER_WEB), *text = g_strdup_printf("{\"about\":%s,\"error\":\"%s\"}", about, error ? error : "");
    tell(x, x->background, "proxy-told", text, NULL);
    g_free(about); g_free(text);
}

bool ext_steers(void) {
    bool any = wheel.id != NULL;
    for (guint i = 0; all && i < all->len; i++) any |= ((Ext *)all->pdata[i])->steers;
    return any && !wheel.barred;
}

static char *steer_state(Ext *x);

// Brings everything in line with `wheel`. The browser hears of it before the extension gets its answer.
static void steer_update(void) {
    static bool relayed;
    static char *told;
    Ext *x = wheel.id && !wheel.waits ? find_ext(wheel.id) : NULL;
    steer_script(x ? x->script : NULL);
    bool relay = ext_steers();
    if (!host.note) return; // not started yet, and then nothing is connected either
    if (relay != relayed) { relayed = relay; host.rewire(); }
    char *now = wheel.id && !wheel.barred ? g_strdup_printf("%s %s", wheel.id, wheel.waits ? "waits" : "on") : g_strdup("-");
    if (g_strcmp0(now, told ? told : "-")) {
        // What is open went the old way.
        if (relay) steer_cut();
        if (*now == '-') steer_forget();
        char *line = *now == '-' ? g_strdup("steering -") : g_strdup_printf("steering %s %s %s", now, steer_app_way(), steer_door());
        host.note(line);
        g_free(line);
        g_free(told);
        told = g_strdup(now);
        for (guint i = 0; all && i < all->len; i++) {
            Ext *e = all->pdata[i];
            if (!e->steers || !e->ready) continue;
            char *state = steer_state(e);
            tell_all(e, "steer", state, false);
            g_free(state);
        }
    }
    g_free(now);
    if (!asked) return;
    GList *ids = g_hash_table_get_keys(asked);
    for (GList *l = ids; l; l = l->next) consider(GPOINTER_TO_UINT(l->data));
    g_list_free(ids);
}

static bool wants_wheel(Ext *x) { return x->steers && (x->listens || x->script); }

static void hold_wheel(const char *id) { g_free(wheel.id); wheel.id = g_strdup(id); wheel.waits = false; }

// Lets go of the wheel. Another extension that has been waiting for it is next.
static void release_wheel(void) {
    g_clear_pointer(&wheel.id, g_free);
    wheel.waits = false;
    for (guint i = 0; all && i < all->len && !wheel.id; i++) if (wants_wheel(all->pdata[i])) hold_wheel(((Ext *)all->pdata[i])->id);
}

static bool holds_wheel(Ext *x) { return wheel.id && !strcmp(wheel.id, x->id); }

// What it had set survives the end of Platelet, as in other browsers, so that nothing goes out without the
// proxy before the extension runs again. Proxies' logins are no part of this.
static char *steer_path(const char *id) { return g_strdup_printf("%s/%s.steer", data_dir, id); }

static void write_steer(Ext *x) {
    char *path = steer_path(x->id);
    if (!x->listens && !x->wish) g_unlink(path);
    else {
        JSCValue *o = jsc_value_new_object(json, NULL, NULL);
        PUT("listens", jsc_value_new_boolean(json, x->listens));
        if (x->script) PUT("script", jsc_value_new_string(json, x->script));
        if (x->wish) PUT("wish", jsc_value_new_string(json, x->wish));
        char *text = to_json(o);
        g_file_set_contents_full(path, text, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
        g_free(text);
        g_object_unref(o);
    }
    g_free(path);
}

static void read_steer(Ext *x) {
    char *path = steer_path(x->id), *text = NULL;
    if (holds_wheel(x) && g_file_get_contents(path, &text, NULL, NULL)) {
        JSCValue *o = parse(text);
        x->wish = get_text(o, "wish");
        x->script = get_text(o, "script");
        // One that listened has to be heard first.
        if (x->script && !get_bool(o, "listens")) wheel.waits = false;
        g_clear_object(&o);
    } else if (!holds_wheel(x)) g_unlink(path);
    g_free(path); g_free(text);
    steer_update();
}

static void lost_page(Ext *x) {
    if (!x->steers) return;
    x->ready = false;
    if (!x->listens) return;
    x->listens = false;
    if (holds_wheel(x)) wheel.waits = true;
    steer_update();
}

static void forget_steer(const char *id) {
    char *path = steer_path(id);
    g_unlink(path);
    g_free(path);
    if (wheel.id && !strcmp(wheel.id, id)) release_wheel();
    steer_update();
}

void ext_steer(const char *id) { g_free(wheel.id); wheel.id = *id && *id != '-' ? g_strdup(id) : NULL; wheel.waits = wheel.id != NULL; steer_update(); }

void ext_steer_not(void) {
    Ext *x = wheel.id ? find_ext(wheel.id) : NULL;
    if (x) { g_clear_pointer(&x->wish, g_free); g_clear_pointer(&x->script, g_free); x->listens = false; write_steer(x); }
    release_wheel();
    steer_update();
}

char *ext_steer_why(void) {
    if (!wheel.id || wheel.barred) return NULL;
    if (wheel.waits) return g_strdup("The extension that handles your connection is not ready yet. Nothing was sent past it.");
    Ext *x = find_ext(wheel.id);
    char *name = x ? shown_name(x) : NULL, *out = g_strdup_printf("The proxy of %s did not answer. Nothing was sent past it.", name ? name : "the extension");
    g_free(name);
    return out;
}

void ext_steer_barred(bool barred) { wheel.barred = barred; steer_update(); }

static char *steer_state(Ext *x) {
    const char *level = wheel.barred ? "not_controllable" : wheel.id && !holds_wheel(x) ? "controlled_by_other_extensions" : x->wish || x->listens ? "controlled_by_this_extension" : "controllable_by_this_extension";
    return g_strdup_printf("{\"value\":%s,\"levelOfControl\":\"%s\"}", x->wish ? x->wish : "null", level);
}

static char *steer(Ext *x, JSCValue *q, WebKitWebView *from, const char **no) {
    if (!x->steers || !has_permission(x, "proxy")) { *no = "Missing the proxy permission."; return NULL; }
    char *act = get_text(q, "act");
    bool listen = !g_strcmp0(act, "listen"), set = !g_strcmp0(act, "set");
    if (listen) {
        // Only the page that stays can be asked later.
        if (from == x->background) x->listens = get_bool(q, "on");
    } else if (set || !g_strcmp0(act, "clear")) {
        g_free(x->wish); g_free(x->script);
        JSCValue *value = set ? get(q, "value") : NULL;
        x->wish = value ? to_json(value) : NULL;
        x->script = set ? get_text(q, "script") : NULL;
        g_clear_object(&value);
    } else { g_free(act); return steer_state(x); }
    g_free(act);
    if (!wheel.id && wants_wheel(x)) hold_wheel(x->id);
    else if (holds_wheel(x) && wants_wheel(x)) wheel.waits = false;
    // While it is awaited, a tidy extension may first clear what it left. That is no word to go directly.
    else if (holds_wheel(x) && !wheel.waits) release_wheel();
    if (!wheel.waits || !holds_wheel(x)) write_steer(x);
    steer_update();
    if (!listen) { char *now = steer_state(x); tell_all(x, "steer", now, false); g_free(now); }
    return NULL;
}

static Ext *ext_of_url(const char *url);

static void answer_offscreen(Ext *x) {
    if (!x->offscreen_reply) return;
    JSCValue *none = jsc_value_new_string(json, "");
    webkit_script_message_reply_return_value(x->offscreen_reply, none);
    g_object_unref(none);
    g_clear_pointer(&x->offscreen_reply, webkit_script_message_reply_unref);
}

static void close_offscreen(Ext *x) {
    answer_offscreen(x);
    if (x->offscreen) { gtk_widget_destroy(GTK_WIDGET(x->offscreen)); g_clear_object(&x->offscreen); }
}

static void on_offscreen(WebKitWebView *web, WebKitLoadEvent event, gpointer id) {
    Ext *x = find_ext(id);
    if (x && x->offscreen == web && event == WEBKIT_LOAD_FINISHED) answer_offscreen(x);
}

static void open_offscreen(Ext *x, const char *url, WebKitScriptMessageReply *reply) {
    x->offscreen_reply = webkit_script_message_reply_ref(reply);
    x->offscreen = g_object_ref_sink(ext_view(url));
    g_signal_connect_data(x->offscreen, "load-changed", G_CALLBACK(on_offscreen), g_strdup(x->id), on_message_free, 0);
    webkit_web_view_load_uri(x->offscreen, url);
}

// ---- What extensions ask for

static void on_ran(GObject *o, GAsyncResult *r, gpointer u) {
    JSCValue *v = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    char *s = v ? jsc_value_to_json(v, 0) : NULL;
    settle(u, s ? s : "null");
    g_free(s);
    g_clear_object(&v);
}

// The text of the files and code a request names.
static char *gather(Ext *x, JSCValue *q) {
    GString *s = g_string_new(NULL);
    GPtrArray *files = get_list(q, "files");
    for (guint i = 0; i < files->len; i++) {
        char *t = read_script_text(x, files->pdata[i]);
        if (t) g_string_append_printf(s, "%s\n", t);
        g_free(t);
    }
    g_ptr_array_unref(files);
    char *code = get_text(q, "code");
    if (code) g_string_append(s, code);
    g_free(code);
    return g_string_free(s, FALSE);
}

static bool may_open(Ext *x, const char *url) {
    char *own = g_strdup_printf(SCHEME "://%s/", x->id);
    bool ok = url && (g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://") || g_str_has_prefix(url, own));
    g_free(own);
    return ok;
}

// A tab that an extension asked for and the browser has yet to make.
typedef struct { WebKitScriptMessageReply *reply; JSCContext *js; char *url, *id; guint timer; } Opening;
static GPtrArray *openings;

static void finish_opening(Opening *o, const char *text) {
    g_ptr_array_remove(openings, o);
    if (o->timer) g_source_remove(o->timer);
    answer(o->reply, o->js, text);
    webkit_script_message_reply_unref(o->reply);
    g_object_unref(o->js);
    g_free(o->url); g_free(o->id); g_free(o);
}

static gboolean on_not_opened(gpointer o) { ((Opening *)o)->timer = 0; finish_opening(o, NULL); return G_SOURCE_REMOVE; }

static void say_tab(const char *what, int id, const char *more) {
    char *s = g_strdup_printf("%s %d%s", what, id, more);
    host.note(s);
    g_free(s);
}

// A request that is answered later. The extension may be gone by then.
typedef struct { WebKitScriptMessageReply *reply; JSCContext *js; JSCValue *q; char *id; } Wait;

static Wait *wait_for(Ext *x, JSCValue *q, WebKitScriptMessageReply *reply, JSCContext *js) {
    Wait *w = g_new(Wait, 1);
    *w = (Wait){ webkit_script_message_reply_ref(reply), g_object_ref(js), g_object_ref(q), g_strdup(x->id) };
    return w;
}

static void reply_to(Wait *w, const char *text, const char *error) {
    if (error) webkit_script_message_reply_return_error_message(w->reply, error); else answer(w->reply, w->js, text);
    webkit_script_message_reply_unref(w->reply);
    g_object_unref(w->js); g_object_unref(w->q);
    g_free(w->id); g_free(w);
}

static cairo_status_t keep_bytes(void *to, const unsigned char *data, unsigned n) { g_byte_array_append(to, data, n); return CAIRO_STATUS_SUCCESS; }

static void on_shot(GObject *o, GAsyncResult *r, gpointer u) {
    cairo_surface_t *s = webkit_web_view_get_snapshot_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    if (!s) { reply_to(u, NULL, "The page could not be pictured."); return; }
    GByteArray *png = g_byte_array_new();
    cairo_surface_write_to_png_stream(s, keep_bytes, png);
    cairo_surface_destroy(s);
    char *text = g_base64_encode(png->data, png->len), *full = g_strdup_printf("\"data:image/png;base64,%s\"", text);
    reply_to(u, full, NULL);
    g_free(text); g_free(full);
    g_byte_array_unref(png);
}

// ---- Cookies

static char *place_of(SoupCookie *c) {
    const char *host_name = soup_cookie_get_domain(c), *path = soup_cookie_get_path(c);
    return g_strdup_printf("%s://%s%s", soup_cookie_get_secure(c) ? "https" : "http", host_name + (*host_name == '.'), path ? path : "/");
}

static void on_cookie_done(GObject *o, GAsyncResult *r, gpointer u) {
    Wait *w = u;
    char *act = get_text(w->q, "act");
    GError *e = NULL;
    if (!g_strcmp0(act, "set")) webkit_cookie_manager_add_cookie_finish(WEBKIT_COOKIE_MANAGER(o), r, &e);
    else webkit_cookie_manager_delete_cookie_finish(WEBKIT_COOKIE_MANAGER(o), r, &e);
    reply_to(w, "true", e ? e->message : NULL);
    g_clear_error(&e);
    g_free(act);
}

static void on_cookies(GObject *o, GAsyncResult *r, gpointer u) {
    Wait *w = u;
    WebKitCookieManager *m = WEBKIT_COOKIE_MANAGER(o);
    GList *list = webkit_cookie_manager_get_all_cookies_finish(m, r, NULL);
    Ext *x = find_ext(w->id);
    char *act = get_text(w->q, "act"), *name = get_text(w->q, "name"), *domain = get_text(w->q, "domain"), *path = get_text(w->q, "path");
    if (!x || !act) reply_to(w, NULL, "Extension context invalidated.");
    else if (!strcmp(act, "set")) {
        char *value = get_text(w->q, "value"), *site = get_text(w->q, "sameSite");
        SoupCookie *c = name && domain && *domain ? soup_cookie_new(name, value ? value : "", domain, path ? path : "/", -1) : NULL;
        if (c) {
            soup_cookie_set_secure(c, get_bool(w->q, "secure"));
            soup_cookie_set_http_only(c, get_bool(w->q, "httpOnly"));
            soup_cookie_set_same_site_policy(c, !g_strcmp0(site, "strict") ? SOUP_SAME_SITE_POLICY_STRICT : !g_strcmp0(site, "no_restriction") ? SOUP_SAME_SITE_POLICY_NONE : SOUP_SAME_SITE_POLICY_LAX);
            JSCValue *until = get(w->q, "until");
            if (until && jsc_value_is_number(until)) { GDateTime *t = g_date_time_new_from_unix_utc((gint64)jsc_value_to_double(until)); if (t) { soup_cookie_set_expires(c, t); g_date_time_unref(t); } }
            g_clear_object(&until);
        }
        char *place = c ? place_of(c) : NULL;
        if (place && may_touch(x, place)) webkit_cookie_manager_add_cookie(m, c, NULL, on_cookie_done, w);
        else reply_to(w, NULL, "Missing host permission for the cookie.");
        if (c) soup_cookie_free(c);
        g_free(place); g_free(value); g_free(site);
    } else if (!strcmp(act, "remove")) {
        SoupCookie *hit = NULL;
        for (GList *l = list; l && !hit; l = l->next) {
            char *place = place_of(l->data);
            if (!g_strcmp0(soup_cookie_get_name(l->data), name) && !g_strcmp0(soup_cookie_get_domain(l->data), domain) && !g_strcmp0(soup_cookie_get_path(l->data), path) && may_touch(x, place)) hit = l->data;
            g_free(place);
        }
        if (hit) webkit_cookie_manager_delete_cookie(m, hit, NULL, on_cookie_done, w); else reply_to(w, "false", NULL);
    } else {
        GString *s = g_string_new("[");
        for (GList *l = list; l; l = l->next) {
            SoupCookie *c = l->data;
            char *place = place_of(c);
            bool ok = may_touch(x, place);
            g_free(place);
            if (!ok) continue;
            JSCValue *o = jsc_value_new_object(json, NULL, NULL);
            const char *d = soup_cookie_get_domain(c);
            GDateTime *t = soup_cookie_get_expires(c);
            SoupSameSitePolicy site = soup_cookie_get_same_site_policy(c);
            PUT("name", jsc_value_new_string(json, soup_cookie_get_name(c)));
            PUT("value", jsc_value_new_string(json, soup_cookie_get_value(c)));
            PUT("domain", jsc_value_new_string(json, d));
            PUT("hostOnly", jsc_value_new_boolean(json, *d != '.'));
            PUT("path", jsc_value_new_string(json, soup_cookie_get_path(c)));
            PUT("secure", jsc_value_new_boolean(json, soup_cookie_get_secure(c)));
            PUT("httpOnly", jsc_value_new_boolean(json, soup_cookie_get_http_only(c)));
            PUT("session", jsc_value_new_boolean(json, t == NULL));
            if (t) PUT("expirationDate", jsc_value_new_number(json, (double)g_date_time_to_unix(t)));
            PUT("sameSite", jsc_value_new_string(json, site == SOUP_SAME_SITE_POLICY_STRICT ? "strict" : site == SOUP_SAME_SITE_POLICY_LAX ? "lax" : "no_restriction"));
            PUT("storeId", jsc_value_new_string(json, "firefox-default"));
            char *text = to_json(o);
            g_string_append_printf(s, "%s%s", s->len > 1 ? "," : "", text);
            g_free(text);
            g_object_unref(o);
        }
        g_string_append(s, "]");
        reply_to(w, s->str, NULL);
        g_string_free(s, TRUE);
    }
    g_free(act); g_free(name); g_free(domain); g_free(path);
    g_list_free_full(list, (GDestroyNotify)soup_cookie_free);
}

static gboolean tell_cookies(gpointer u) {
    guint *timer = u;
    *timer = 0;
    for (guint i = 0; all && i < all->len; i++) { Ext *x = all->pdata[i]; if (has_permission(x, "cookies")) tell_all(x, "cookies", "{}", false); }
    return G_SOURCE_REMOVE;
}

void ext_cookies_differ(void) {
    static guint timer;
    // Pages set cookies in bursts.
    if (!timer) timer = g_timeout_add(500, tell_cookies, &timer);
}

// ---- Downloads

typedef struct { char *ext; int id; char *url; } Fetching;
static GHashTable *fetching; // number to WebKitDownload

static void tell_download(const Fetching *f, WebKitDownload *d, const char *state, const char *error) {
    Ext *x = find_ext(f->ext);
    if (!x) return;
    JSCValue *o = jsc_value_new_object(json, NULL, NULL);
    const char *to = webkit_download_get_destination(d);
    PUT("id", jsc_value_new_number(json, f->id));
    PUT("url", jsc_value_new_string(json, f->url));
    PUT("filename", jsc_value_new_string(json, to ? to : ""));
    PUT("state", jsc_value_new_string(json, state));
    PUT("bytesReceived", jsc_value_new_number(json, (double)webkit_download_get_received_data_length(d)));
    if (error) PUT("error", jsc_value_new_string(json, error));
    char *s = to_json(o);
    tell_all(x, "download", s, false);
    g_free(s);
    g_object_unref(o);
}

static void free_fetching(gpointer p, GClosure *c) { (void)c; Fetching *f = p; g_free(f->ext); g_free(f->url); g_free(f); }
static void on_fetch_failed(WebKitDownload *d, GError *e, gpointer u) {
    (void)u;
    g_object_set_data(G_OBJECT(d), "failed", g_error_matches(e, WEBKIT_DOWNLOAD_ERROR, WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER) ? "USER_CANCELED" : "NETWORK_FAILED");
}
static void on_fetched(WebKitDownload *d, gpointer u) {
    Fetching *f = u;
    const char *error = g_object_get_data(G_OBJECT(d), "failed");
    tell_download(f, d, error ? "interrupted" : "complete", error);
    g_hash_table_remove(fetching, GINT_TO_POINTER(f->id));
}

static char *download(Ext *x, JSCValue *q, const char *op) {
    static int count;
    if (!fetching) fetching = g_hash_table_new_full(NULL, NULL, NULL, g_object_unref);
    char *url = get_text(q, "url"), *name = get_text(q, "filename"), *out = NULL;
    if (!strcmp(op, "stop-download")) {
        WebKitDownload *d = g_hash_table_lookup(fetching, GINT_TO_POINTER(get_int(q, "id")));
        if (d) webkit_download_cancel(d);
    } else if (!strcmp(op, "save")) {
        char *data = get_text(q, "data"), *path = host.place(name);
        gsize n = 0;
        guchar *bytes = g_base64_decode(data ? data : "", &n);
        if (g_file_set_contents(path, (char *)bytes, (gssize)n, NULL)) {
            char *s = g_strdup_printf("download %s", path);
            host.note(s);
            g_free(s);
            JSCValue *v = jsc_value_new_string(json, path);
            char *quoted = to_json(v);
            out = g_strdup_printf("{\"id\":%d,\"filename\":%s}", ++count, quoted);
            g_free(quoted);
            g_object_unref(v);
        }
        g_free(bytes); g_free(path); g_free(data);
    } else if (url && (g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://"))) {
        WebKitDownload *d = webkit_web_context_download_uri(context, url);
        if (name && *name) g_object_set_data_full(G_OBJECT(d), "name", g_strdup(name), g_free);
        Fetching *f = g_new(Fetching, 1);
        *f = (Fetching){ g_strdup(x->id), ++count, g_strdup(url) };
        g_hash_table_insert(fetching, GINT_TO_POINTER(f->id), d);
        g_signal_connect(d, "failed", G_CALLBACK(on_fetch_failed), NULL);
        g_signal_connect_data(d, "finished", G_CALLBACK(on_fetched), f, free_fetching, 0);
        tell_download(f, d, "in_progress", NULL);
        out = g_strdup_printf("{\"id\":%d}", f->id);
    }
    g_free(url); g_free(name);
    return out;
}

static WebKitWebView *view_with(WebKitUserContentManager *m, Ext *x) {
    for (guint i = 0; i < x->views->len; i++) if (webkit_web_view_get_user_content_manager(x->views->pdata[i]) == m) return x->views->pdata[i];
    ExtTab tabs[64];
    int n = host.tabs(tabs, 64);
    for (int i = 0; i < n; i++) if (tabs[i].web && webkit_web_view_get_user_content_manager(tabs[i].web) == m) return tabs[i].web;
    return NULL;
}

static gboolean on_message(WebKitUserContentManager *m, JSCValue *value, WebKitScriptMessageReply *reply, gpointer id) {
    Ext *x = find_ext(id);
    JSCContext *js = jsc_value_get_context(value);
    char *raw = jsc_value_to_string(value);
    JSCValue *q = parse(raw);
    char *op = get_text(q, "op"), *out = NULL;
    g_free(raw);
    WebKitWebView *from = x ? view_with(m, x) : NULL;
    if (!x || !op || !from) { webkit_script_message_reply_return_error_message(reply, "Extension context invalidated."); goto done; }
    bool own = g_ptr_array_find(x->views, from, NULL);
    ExtTab *tab = NULL;
    WebKitWebView *to = NULL;
    // Page scripts may only talk, store, and act on their own page.
    if (own) {
        tab = tab_of(get_int(q, "tab"), NULL);
        if (tab && tab->web && (g_ptr_array_find(x->views, tab->web, NULL) || may_use(x, tab))) to = tab->web;
    }
    if (!strcmp(op, "send") || (!strcmp(op, "tabsend") && own)) {
        Ask *a = g_new0(Ask, 1);
        a->reply = webkit_script_message_reply_ref(reply);
        a->js = g_object_ref(js);
        JSCValue *msg = get(q, "msg");
        char *text = to_json(msg), *where = NULL;
        g_clear_object(&msg);
        ExtTab *at = tab_of(0, from);
        if (at) { JSCValue *d = describe(x, at); where = to_json(d); g_object_unref(d); }
        JSCValue *uri = jsc_value_new_string(json, webkit_web_view_get_uri(from) ? webkit_web_view_get_uri(from) : "");
        char *u = to_json(uri);
        g_object_unref(uri);
        char *full = where ? g_strdup_printf("{\"msg\":%s,\"sender\":{\"id\":\"%s\",\"url\":%s,\"frameId\":0,\"tab\":%s}}", text, x->id, u, where)
                           : g_strdup_printf("{\"msg\":%s,\"sender\":{\"id\":\"%s\",\"url\":%s}}", text, x->id, u);
        if (!strcmp(op, "tabsend")) {
            a->left = 1;
            // An open tab without this extension's scripts answers that nobody is there.
            if (tab && tab->web) tell(x, tab->web, "message", full, a); else settle(a, NULL);
        } else if (x->background && !x->ready) {
            Later *l = g_new(Later, 1);
            *l = (Later){ x, g_object_ref(from), g_strdup(full), a, false };
            g_ptr_array_add(x->waiting, l);
        } else send_in(x, from, full, a);
        g_free(text); g_free(where); g_free(u); g_free(full);
        goto done;
    }
    if (!strcmp(op, "fetch") && !own) {
        Ask *a = g_new0(Ask, 1);
        *a = (Ask){ webkit_script_message_reply_ref(reply), g_object_ref(js), 1, false, false };
        char *text = to_json(q);
        if (!x->background) start_background(x);
        if (x->ready) tell(x, x->background, "fetch", text, a);
        else {
            Later *l = g_new(Later, 1);
            *l = (Later){ x, g_object_ref(from), g_strdup(text), a, true };
            g_ptr_array_add(x->waiting, l);
        }
        g_free(text);
        goto done;
    }
    if (!strcmp(op, "storage")) out = storage(x, q);
    else if (!strcmp(op, "inject") && !own) {
        char *path = get_text(q, "path"), *source = path ? read_text(x, path) : NULL;
        if (source && may_touch(x, webkit_web_view_get_uri(from))) webkit_web_view_evaluate_javascript(from, source, -1, NULL, NULL, NULL, NULL, NULL);
        g_free(path); g_free(source);
    } else if (!strcmp(op, "hand") && !own) {
        JSCValue *n = get(q, "name"), *v = get(q, "value");
        if (n && v && may_touch(x, webkit_web_view_get_uri(from))) {
            char *name = to_json(n), *value = to_json(v), *source = g_strdup_printf("window[%s]=%s;", name, value);
            webkit_web_view_evaluate_javascript(from, source, -1, NULL, NULL, NULL, NULL, NULL);
            g_free(name); g_free(value); g_free(source);
        }
        g_clear_object(&n); g_clear_object(&v);
    } else if (!strcmp(op, "open")) {
        char *url = get_text(q, "url");
        if (may_open(x, url)) {
            if (get_bool(q, "behind")) { char *s = g_strdup_printf("ext-behind %s", url); host.note(s); g_free(s); }
            else {
                // Answered once the browser has made the tab, or after a while without one.
                Opening *o = g_new0(Opening, 1);
                *o = (Opening){ webkit_script_message_reply_ref(reply), g_object_ref(js), url, g_strdup(x->id), 0 };
                o->timer = g_timeout_add(4000, on_not_opened, o);
                g_ptr_array_add(openings, o);
                host.open(url);
                goto done;
            }
        }
        g_free(url);
    } else if (!strcmp(op, "self")) {
        ExtTab *at = tab_of(0, from);
        if (at) { JSCValue *d = describe(x, at); out = to_json(d); g_object_unref(d); }
    } else if (!own) {
        webkit_script_message_reply_return_error_message(reply, "Not available to page scripts.");
        goto done;
    } else if (!strcmp(op, "tabs")) {
        ExtTab tabs[64];
        int n = host.tabs(tabs, 64);
        GString *s = g_string_new("[");
        for (int i = 0; i < n; i++) {
            JSCValue *d = describe(x, &tabs[i]);
            char *t = to_json(d);
            g_string_append_printf(s, "%s%s", i ? "," : "", t);
            g_free(t);
            g_object_unref(d);
        }
        g_string_append(s, "]");
        out = g_string_free(s, FALSE);
    } else if (!strcmp(op, "go")) {
        char *url = get_text(q, "url");
        bool web = url && (g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://"));
        if (to && web && !g_ptr_array_find(x->views, to, NULL)) webkit_web_view_load_uri(to, url);
        // The extension's own pages get a tab of their own, and so does the web from one of those.
        else if (may_open(x, url)) host.open(url);
        if (tab && get_bool(q, "front")) say_tab("ext-front", tab->id, "");
        g_free(url);
    } else if (!strcmp(op, "close")) {
        GPtrArray *ids = get_list(q, "tabs");
        for (guint i = 0; i < ids->len; i++) say_tab("ext-close", atoi(ids->pdata[i]), "");
        g_ptr_array_unref(ids);
    } else if (!strcmp(op, "ask")) {
        // Only what its manifest said it might ask for, and one question at a time.
        static const char *MAYBE[] = { "optional_permissions", "optional_host_permissions" };
        GPtrArray *wants = get_list(q, "wants"), *may = g_ptr_array_new_with_free_func(g_free);
        for (int i = 0; i < 2; i++) { GPtrArray *p = get_list(x->manifest, MAYBE[i]); for (guint j = 0; j < p->len; j++) g_ptr_array_add(may, g_strdup(p->pdata[j])); g_ptr_array_unref(p); }
        bool ok = wants->len > 0 && wants->len <= 32 && !x->question;
        GString *line = g_string_new(NULL);
        g_string_append_printf(line, "ext-ask %s", x->id);
        for (guint i = 0; i < wants->len; i++) {
            const char *w = wants->pdata[i];
            bool wide = strstr(w, "://") && (g_ptr_array_find_with_equal_func(may, "<all_urls>", g_str_equal, NULL) || g_ptr_array_find_with_equal_func(may, "*://*/*", g_str_equal, NULL)
                || (g_str_has_prefix(w, "https://") && g_ptr_array_find_with_equal_func(may, "https://*/*", g_str_equal, NULL)));
            ok &= (wide || g_ptr_array_find_with_equal_func(may, w, g_str_equal, NULL)) && !strpbrk(w, " \t\r\n") && strcmp(w, "nativeMessaging") && strcmp(w, "webRequestBlocking");
            g_string_append_printf(line, " %s", w);
        }
        g_ptr_array_unref(may);
        if (ok) {
            x->question = g_new(Question, 1);
            *x->question = (Question){ webkit_script_message_reply_ref(reply), g_object_ref(js), wants };
            host.note(line->str);
            g_string_free(line, TRUE);
            goto done;
        }
        g_string_free(line, TRUE);
        g_ptr_array_unref(wants);
        out = g_strdup("false");
    } else if (!strcmp(op, "move")) {
        char at[16];
        snprintf(at, sizeof at, " %d", MAX(get_int(q, "index"), -1));
        if (tab) say_tab("ext-move", tab->id, at);
    } else if (!strcmp(op, "menus")) {
        g_clear_object(&x->menus);
        x->menus = get(q, "items");
    } else if (!strcmp(op, "shot")) {
        if (!to || g_ptr_array_find(x->views, to, NULL)) { webkit_script_message_reply_return_error_message(reply, "Missing permission for the tab."); goto done; }
        webkit_web_view_get_snapshot(to, WEBKIT_SNAPSHOT_REGION_VISIBLE, WEBKIT_SNAPSHOT_OPTIONS_NONE, NULL, on_shot, wait_for(x, q, reply, js));
        goto done;
    } else if (!strcmp(op, "cookies")) {
        if (!has_permission(x, "cookies")) { webkit_script_message_reply_return_error_message(reply, "Missing the cookies permission."); goto done; }
        webkit_cookie_manager_get_all_cookies(webkit_web_context_get_cookie_manager(context), NULL, on_cookies, wait_for(x, q, reply, js));
        goto done;
    } else if (!strcmp(op, "download") || !strcmp(op, "save") || !strcmp(op, "stop-download")) {
        if (!has_permission(x, "downloads")) { webkit_script_message_reply_return_error_message(reply, "Missing the downloads permission."); goto done; }
        out = download(x, q, op);
    } else if (own && !strcmp(op, "offscreen") && has_permission(x, "offscreen")) {
        char *url = get_text(q, "url");
        close_offscreen(x);
        bool opens = url && ext_of_url(url) == x;
        if (opens) open_offscreen(x, url, reply);
        g_free(url);
        // The answer comes once the page is there.
        if (opens) goto done;
    } else if (own && !strcmp(op, "steer")) {
        const char *no = NULL;
        out = steer(x, q, from, &no);
        if (no) { webkit_script_message_reply_return_error_message(reply, no); goto done; }
    } else if (!strcmp(op, "reload")) { if (to) webkit_web_view_reload(to); }
    else if (!strcmp(op, "run") || !strcmp(op, "css")) {
        if (!to) { webkit_script_message_reply_return_error_message(reply, "Missing host permission for the tab."); goto done; }
        char *source = gather(x, q);
        if (!strcmp(op, "css")) {
            JSCValue *v = jsc_value_new_string(json, source);
            char *quoted = to_json(v), *code = g_strdup_printf("{ const s = document.createElement('style'); s.textContent = %s; (document.head || document.documentElement).append(s); }", quoted);
            webkit_web_view_evaluate_javascript(to, code, -1, x->world, NULL, NULL, NULL, NULL);
            g_free(quoted); g_free(code);
            g_object_unref(v);
        } else {
            Ask *a = g_new0(Ask, 1);
            *a = (Ask){ webkit_script_message_reply_ref(reply), g_object_ref(js), 1, false, false };
            bool main = get_bool(q, "main");
            if (!main) webkit_web_view_evaluate_javascript(to, x->shim, -1, x->world, NULL, NULL, NULL, NULL);
            webkit_web_view_evaluate_javascript(to, source, -1, main ? NULL : x->world, NULL, NULL, on_ran, a);
            g_free(source);
            goto done;
        }
        g_free(source);
    } else if (!strcmp(op, "register") || !strcmp(op, "unregister")) {
        JSCValue *list = get(q, "scripts");
        GPtrArray *ids = get_list(q, "ids");
        int n = list ? get_int(list, "length") : 0;
        for (int i = 0; i < n; i++) {
            JSCValue *o = jsc_value_object_get_property_at_index(list, (guint)i);
            char *name = get_text(o, "id");
            if (name) g_ptr_array_add(ids, g_strdup(name));
            g_free(name);
            g_object_unref(o);
        }
        for (guint i = x->scripts->len; i-- > 0;) {
            Script *s = x->scripts->pdata[i];
            if (s->id && (ids->len == 0 || g_ptr_array_find_with_equal_func(ids, s->id, g_str_equal, NULL))) g_ptr_array_remove_index(x->scripts, i);
        }
        for (int i = 0; i < n; i++) {
            JSCValue *o = jsc_value_object_get_property_at_index(list, (guint)i);
            char *name = get_text(o, "id");
            Script *s = read_script(o, name ? name : "");
            // Only where the extension was let in.
            bool ok = s->allow[0];
            for (char **p = s->allow; *p; p++) { char *probe = g_strdup(*p), *star; while ((star = strstr(probe, "*."))) memmove(star, star + 2, strlen(star + 2) + 1); ok &= may_touch(x, probe); g_free(probe); }
            if (ok) g_ptr_array_add(x->scripts, s); else free_script(s);
            g_free(name);
            g_object_unref(o);
        }
        g_ptr_array_unref(ids);
        g_clear_object(&list);
        host.redress();
    } else if (!strcmp(op, "registered")) {
        GString *s = g_string_new("[");
        for (guint i = 0; i < x->scripts->len; i++) {
            Script *c = x->scripts->pdata[i];
            if (!c->id) continue;
            JSCValue *v = jsc_value_new_string(json, c->id);
            char *t = to_json(v);
            g_string_append_printf(s, "%s{\"id\":%s}", s->len > 1 ? "," : "", t);
            g_free(t);
            g_object_unref(v);
        }
        g_string_append(s, "]");
        out = g_string_free(s, FALSE);
    }
    answer(reply, js, out);
done:
    g_free(out); g_free(op);
    g_clear_object(&q);
    return TRUE;
}

// ---- Opening tabs

void ext_opened(int id, const char *url) {
    for (guint i = 0; openings && i < openings->len; i++) {
        Opening *o = openings->pdata[i];
        if (strcmp(o->url, url)) continue;
        Ext *x = find_ext(o->id);
        ExtTab *t = tab_of(id, NULL);
        JSCValue *d = x && t ? describe(x, t) : NULL;
        char *s = d ? to_json(d) : NULL;
        g_clear_object(&d);
        finish_opening(o, s);
        g_free(s);
        return;
    }
}

void ext_tabs_differ(const int *made, int n_made, const int *gone, int n_gone, int front) {
    for (guint i = 0; all && i < all->len; i++) {
        Ext *x = all->pdata[i];
        GString *s = g_string_new("{\"made\":[");
        for (int j = 0; j < n_made; j++) {
            ExtTab *t = tab_of(made[j], NULL);
            JSCValue *d = t ? describe(x, t) : NULL;
            char *text = d ? to_json(d) : NULL;
            if (text) g_string_append_printf(s, "%s%s", s->str[s->len - 1] == '[' ? "" : ",", text);
            g_free(text);
            g_clear_object(&d);
        }
        g_string_append(s, "],\"gone\":[");
        for (int j = 0; j < n_gone; j++) g_string_append_printf(s, "%s%d", j ? "," : "", gone[j]);
        g_string_append_printf(s, "],\"front\":%d}", front);
        tell_all(x, "tabs", s->str, false);
        g_string_free(s, TRUE);
    }
}

void ext_lend(const char *id) {
    Ext *x = find_ext(id);
    ExtTab *t = tab_of(0, NULL);
    if (!x || !t || !has_permission(x, "activeTab")) return;
    x->lent = t->id;
    g_free(x->lent_to);
    x->lent_to = origin_of(url_of(t));
}

bool ext_click(const char *id) {
    Ext *x = find_ext(id);
    JSCValue *o = x ? get(x->manifest, "browser_action") : NULL;
    if (x && !o) o = get(x->manifest, "action");
    bool ok = o && x->background;
    g_clear_object(&o);
    ExtTab *t = ok ? tab_of(0, NULL) : NULL;
    if (!ok) return false;
    JSCValue *d = t ? describe(x, t) : NULL;
    char *text = d ? to_json(d) : NULL, *full = g_strdup_printf("{\"tab\":%s}", text ? text : "null");
    tell(x, x->background, "click", full, NULL);
    g_free(text); g_free(full);
    g_clear_object(&d);
    return true;
}

// ---- User scripts

typedef struct { WebKitWebView *web; WebKitPolicyDecision *d; char *url; int tries; } Offer;

static void free_offer(Offer *o) { g_object_unref(o->web); g_object_unref(o->d); g_free(o->url); g_free(o); }

static gboolean close_empty(gpointer id) {
    ExtTab *t = tab_of(GPOINTER_TO_INT(id), NULL);
    if (t && t->web && !webkit_back_forward_list_get_current_item(webkit_web_view_get_back_forward_list(t->web))) say_tab("ext-close", t->id, "");
    return G_SOURCE_REMOVE;
}

static void on_offered(GObject *from, GAsyncResult *r, gpointer u) {
    Offer *o = u;
    JSCValue *v = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(from), r, NULL);
    char *s = v && jsc_value_is_string(v) ? jsc_value_to_string(v) : NULL;
    if (!g_strcmp0(s, "taken")) {
        webkit_policy_decision_ignore(o->d);
        // A tab that was only made for the script has nothing to show. By then the manager's own is open.
        ExtTab *t = tab_of(0, o->web);
        if (t && !webkit_back_forward_list_get_current_item(webkit_web_view_get_back_forward_list(o->web))) g_timeout_add(2500, close_empty, GINT_TO_POINTER(t->id));
    } else webkit_policy_decision_use(o->d);
    g_free(s);
    g_clear_object(&v);
    free_offer(o);
}

static bool takes_scripts(Ext *x) { return x->background && has_permission(x, "webRequestBlocking"); }

static gboolean offer(gpointer u) {
    Offer *o = u;
    for (guint i = 0; i < all->len; i++) {
        Ext *x = all->pdata[i];
        if (!takes_scripts(x)) continue;
        // The browser may have been started by this very link.
        if (!x->ready && o->tries++ < 50) return G_SOURCE_CONTINUE;
        if (!x->ready) continue;
        ExtTab *t = tab_of(0, o->web);
        JSCValue *v = jsc_value_new_string(json, o->url);
        char *url = to_json(v), *text = g_strdup_printf("{\"url\":%s,\"tab\":%d}", url, t ? t->id : -1);
        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&b, "{sv}", "k", g_variant_new_string("request"));
        g_variant_builder_add(&b, "{sv}", "d", g_variant_new_string(text));
        webkit_web_view_call_async_javascript_function(x->background, "return await globalThis.__platelet(k, d)", -1, g_variant_builder_end(&b), NULL, NULL, NULL, on_offered, o);
        g_free(url); g_free(text);
        g_object_unref(v);
        return G_SOURCE_REMOVE;
    }
    webkit_policy_decision_use(o->d);
    free_offer(o);
    return G_SOURCE_REMOVE;
}

bool ext_offer_script(WebKitWebView *web, WebKitPolicyDecision *d, const char *url) {
    size_t n = strcspn(url, "?#");
    if (n < 8 || strncmp(url + n - 8, ".user.js", 8)) return false;
    bool any = false;
    for (guint i = 0; all && i < all->len; i++) any |= takes_scripts(all->pdata[i]);
    if (!any) return false;
    Offer *o = g_new0(Offer, 1);
    *o = (Offer){ g_object_ref(web), g_object_ref(d), g_strdup(url), 0 };
    if (offer(o)) g_timeout_add(100, offer, o);
    return true;
}

// ---- Entries in the page's menu

static bool wanted(JSCValue *item, const ExtSpot *s) {
    JSCValue *v = get(item, "visible"), *e = get(item, "enabled");
    bool on = !(v && jsc_value_is_boolean(v) && !jsc_value_to_boolean(v)) && !(e && jsc_value_is_boolean(e) && !jsc_value_to_boolean(e));
    g_clear_object(&v); g_clear_object(&e);
    if (!on) return false;
    GPtrArray *c = get_list(item, "contexts");
    bool plain = !s->link && !s->image && !*s->selection && !s->editable, ok = c->len == 0 && plain;
    for (guint i = 0; i < c->len; i++) {
        const char *n = c->pdata[i];
        ok |= !strcmp(n, "all") || (!strcmp(n, "page") && plain) || (!strcmp(n, "link") && s->link) || (!strcmp(n, "image") && s->image)
            || (!strcmp(n, "selection") && *s->selection) || (!strcmp(n, "editable") && s->editable);
    }
    g_ptr_array_unref(c);
    return ok;
}

void ext_menu(const ExtSpot *spot, void (*add)(const char *, const char *, const char *)) {
    for (guint i = 0; all && i < all->len; i++) {
        Ext *x = all->pdata[i];
        int n = x->menus ? get_int(x->menus, "length") : 0, shown = 0;
        for (int j = 0; j < n && shown < 12; j++) {
            JSCValue *item = jsc_value_object_get_property_at_index(x->menus, (guint)j);
            char *id = get_text(item, "id"), *title = get_text(item, "title"), *under = get_text(item, "under");
            if (id && title && *title && !get_bool(item, "parent") && wanted(item, spot)) {
                char *label = under && *under ? g_strdup_printf("%s: %s", under, title) : g_strdup(title), *at = strstr(label, "%s");
                if (at) {
                    char *some = g_utf8_substring(spot->selection, 0, MIN(g_utf8_strlen(spot->selection, -1), 24)), *full = g_strdup_printf("%.*s%s%s", (int)(at - label), label, some, at + 2);
                    g_free(some); g_free(label);
                    label = full;
                }
                add(x->id, id, label);
                g_free(label);
                shown++;
            }
            g_free(id); g_free(title); g_free(under);
            g_object_unref(item);
        }
    }
}

void ext_menu_pick(const char *ext, const char *entry, const ExtSpot *spot) {
    ext_lend(ext);
    Ext *x = find_ext(ext);
    ExtTab *t = tab_of(0, NULL);
    if (!x || !x->background) return;
    JSCValue *o = jsc_value_new_object(json, NULL, NULL);
    PUT("menuItemId", jsc_value_new_string(json, entry));
    if (spot->link) PUT("linkUrl", jsc_value_new_string(json, spot->link));
    if (spot->image) { PUT("srcUrl", jsc_value_new_string(json, spot->image)); PUT("mediaType", jsc_value_new_string(json, "image")); }
    if (*spot->selection) PUT("selectionText", jsc_value_new_string(json, spot->selection));
    PUT("pageUrl", jsc_value_new_string(json, spot->page));
    PUT("editable", jsc_value_new_boolean(json, spot->editable));
    PUT("frameId", jsc_value_new_number(json, 0));
    JSCValue *d = t ? describe(x, t) : NULL;
    char *info = to_json(o), *tab = d ? to_json(d) : NULL, *full = g_strdup_printf("{\"info\":%s,\"tab\":%s}", info, tab ? tab : "null");
    tell(x, x->background, "menu", full, NULL);
    g_free(info); g_free(tab); g_free(full);
    g_clear_object(&d);
    g_object_unref(o);
}

// ---- The extension's own pages

bool ext_is_url(const char *url) { return g_str_has_prefix(url, SCHEME "://"); }

static Ext *ext_of_url(const char *url) {
    if (!url || !ext_is_url(url)) return NULL;
    const char *h = url + strlen(SCHEME "://");
    char *id = g_strndup(h, strcspn(h, "/?#"));
    Ext *x = find_ext(id);
    g_free(id);
    return x;
}

static void prepare(WebKitWebContext *c);

// Extensions that steer the connection have a context of their own, so that the relay can tell their requests
// from those of web pages: to get back to their proxy, they have to reach their service without it.
static WebKitWebContext *own_context(void) {
    static WebKitWebContext *own;
    if (!own) { own = host.apart(); prepare(own); }
    return own;
}

static gboolean on_own_policy(WebKitWebView *web, WebKitPolicyDecision *d, WebKitPolicyDecisionType type, gpointer u) {
    (void)u;
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) return FALSE;
    const char *to = webkit_uri_request_get_uri(webkit_navigation_action_get_request(webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d))));
    Ext *x = ext_of_url(to);
    // Web pages stay out of these views, even in frames: the bridge is open to all code in them.
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && x && g_ptr_array_find(x->views, web, NULL)) return FALSE;
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && !strcmp(to, "about:blank")) return FALSE;
    if (g_str_has_prefix(to, "https://") && webkit_navigation_action_is_user_gesture(webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d)))) host.open(to);
    webkit_policy_decision_ignore(d);
    return TRUE;
}

static void on_view_gone(gpointer id, GObject *view) {
    Ext *x = find_ext(id);
    if (x) g_ptr_array_remove(x->views, view);
    g_free(id);
}

WebKitWebView *ext_view(const char *url) {
    Ext *x = ext_of_url(url);
    if (!x) return NULL;
    WebKitUserContentManager *m = webkit_user_content_manager_new();
    connect_bridge(x, m, NULL);
    add_js(m, x->shim_page, false, true, NULL, NULL, NULL);
    g_ptr_array_add(x->hosts, NULL);
    WebKitWebView *web = g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", x->steers ? own_context() : context, "user-content-manager", m, NULL);
    webkit_web_view_set_cors_allowlist(web, (const char *const *)x->hosts->pdata);
    g_ptr_array_remove_index(x->hosts, x->hosts->len - 1);
    g_object_unref(m);
    if (g_getenv("PLATELET_MUTE")) webkit_web_view_set_is_muted(web, TRUE);
    webkit_settings_set_enable_write_console_messages_to_stdout(webkit_web_view_get_settings(web), g_getenv("PLATELET_DEBUG") != NULL);
    // Those that steer have a version for each browser in one package, and pick by this name alone. Under
    // WebKit's they take neither way. Only their own pages say it, web pages do not.
    if (x->steers) webkit_settings_set_user_agent(webkit_web_view_get_settings(web), from_chrome(x)
        ? "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36" : "Mozilla/5.0 (X11; Linux x86_64; rv:140.0) Gecko/20100101 Firefox/140.0");
    g_ptr_array_add(x->views, web);
    g_object_weak_ref(G_OBJECT(web), on_view_gone, g_strdup(x->id));
    g_signal_connect(web, "decide-policy", G_CALLBACK(on_own_policy), NULL);
    return web;
}

static bool glob(const char *p, const char *s) { return g_pattern_match_simple(p, s); }

static void on_scheme(WebKitURISchemeRequest *r, gpointer u) {
    (void)u;
    const char *uri = webkit_uri_scheme_request_get_uri(r);
    Ext *x = ext_of_url(uri);
    char *path = g_uri_unescape_string(webkit_uri_scheme_request_get_path(r), NULL);
    const char *p = path ? path : "";
    while (*p == '/') p++;
    WebKitWebView *web = webkit_uri_scheme_request_get_web_view(r);
    bool ok = x && web && g_ptr_array_find(x->views, web, NULL);
    for (guint i = 0; x && !ok && i < x->open->len; i++) ok = glob(x->open->pdata[i], p);
    GBytes *b = NULL;
    if (ok && !strcmp(p, "_background.html")) {
        JSCValue *bg = get(x->manifest, "background");
        GPtrArray *files = get_list(bg, "scripts");
        char *worker = get_text(bg, "service_worker"), *type = get_text(bg, "type");
        if (worker && files->len == 0) g_ptr_array_add(files, g_strdup(worker));
        GString *s = g_string_new("<!doctype html><meta charset=utf-8>");
        for (guint i = 0; i < files->len; i++) {
            char *f = g_markup_escape_text(files->pdata[i], -1);
            g_string_append_printf(s, "<script%s src=\"/%s\"></script>", type && !strcmp(type, "module") ? " type=module" : "", f + (*f == '/'));
            g_free(f);
        }
        g_ptr_array_unref(files);
        g_free(worker); g_free(type);
        g_clear_object(&bg);
        b = g_string_free_to_bytes(s);
    } else if (ok) b = read_file(x, p);
    if (!b) {
        GError *e = g_error_new(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Not in this extension");
        webkit_uri_scheme_request_finish_error(r, e);
        g_error_free(e);
    } else {
        gsize n = g_bytes_get_size(b);
        GInputStream *in = g_memory_input_stream_new_from_bytes(b);
        WebKitURISchemeResponse *a = webkit_uri_scheme_response_new(in, (gint64)n);
        const char *dot = strrchr(p, '.');
        static const char *TYPES[][2] = { { ".html", "text/html" }, { ".js", "text/javascript" }, { ".mjs", "text/javascript" }, { ".css", "text/css" }, { ".json", "application/json" }, { ".svg", "image/svg+xml" },
            { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".gif", "image/gif" }, { ".webp", "image/webp" }, { ".woff2", "font/woff2" }, { ".woff", "font/woff" }, { ".ttf", "font/ttf" }, { ".wasm", "application/wasm" }, { ".oga", "audio/ogg" }, { ".mp3", "audio/mpeg" } };
        const char *kind = "application/octet-stream";
        for (guint i = 0; dot && i < G_N_ELEMENTS(TYPES); i++) if (!g_ascii_strcasecmp(dot, TYPES[i][0])) kind = TYPES[i][1];
        webkit_uri_scheme_response_set_content_type(a, kind);
        SoupMessageHeaders *h = soup_message_headers_new(SOUP_MESSAGE_HEADERS_RESPONSE);
        soup_message_headers_append(h, "Access-Control-Allow-Origin", "*");
        webkit_uri_scheme_response_set_http_headers(a, h);
        webkit_uri_scheme_request_finish_with_response(r, a);
        g_object_unref(a); g_object_unref(in);
        g_bytes_unref(b);
    }
    g_free(path);
}

static gboolean revive(gpointer id) {
    Ext *x = find_ext(id);
    if (x && x->background) webkit_web_view_reload(x->background);
    return G_SOURCE_REMOVE;
}

// Everybody's connection hangs on this page, so it is started again when it crashes.
static void on_background_crash(WebKitWebView *web, WebKitWebProcessTerminationReason why, gpointer id) {
    (void)why;
    Ext *x = find_ext(id);
    if (!x || x->background != web) return;
    lost_page(x);
    g_timeout_add_full(G_PRIORITY_DEFAULT, 1500, revive, g_strdup(id), g_free);
}

static void on_background(WebKitWebView *web, WebKitLoadEvent event, gpointer id) {
    Ext *x = find_ext(id);
    if (x && x->background == web && event == WEBKIT_LOAD_STARTED) lost_page(x);
    if (!x || x->background != web || event != WEBKIT_LOAD_FINISHED) return;
    x->ready = true;
    tell(x, web, "start", x->first ? "{\"first\":true}" : "{}", NULL);
    x->first = false;
    flush(x);
}

static void start_background(Ext *x) {
    JSCValue *bg = get(x->manifest, "background");
    char *page = get_text(bg, "page");
    char *url = page ? g_strdup_printf(SCHEME "://%s/%s", x->id, page + (*page == '/')) : g_strdup_printf(SCHEME "://%s/_background.html", x->id);
    x->background = g_object_ref_sink(ext_view(url));
    g_signal_connect_data(x->background, "load-changed", G_CALLBACK(on_background), g_strdup(x->id), on_message_free, 0);
    if (x->steers) g_signal_connect_data(x->background, "web-process-terminated", G_CALLBACK(on_background_crash), g_strdup(x->id), on_message_free, 0);
    webkit_web_view_load_uri(x->background, url);
    g_free(page); g_free(url);
    g_clear_object(&bg);
}

void ext_tab_changed(WebKitWebView *web, const char *status) {
    if (!all || !all->len) return;
    ExtTab *t = tab_of(0, web);
    if (!t) return;
    ExtTab at = *t;
    for (guint i = 0; all && i < all->len; i++) {
        Ext *x = all->pdata[i];
        JSCValue *d = describe(x, &at);
        char *s = to_json(d), *url = get_text(d, "url"), *change = NULL;
        JSCValue *u = jsc_value_new_string(json, url ? url : "");
        char *quoted = to_json(u);
        change = url ? g_strdup_printf("{\"status\":\"%s\",\"url\":%s}", status, quoted) : g_strdup_printf("{\"status\":\"%s\"}", status);
        char *all_of_it = g_strdup_printf("{\"tab\":%s,\"change\":%s}", s, change);
        tell_all(x, "tab", all_of_it, false);
        g_free(s); g_free(url); g_free(change); g_free(quoted); g_free(all_of_it);
        g_object_unref(u); g_object_unref(d);
    }
}

// ---- Coming and going

static void free_ext(gpointer p) {
    Ext *x = p;
    if (x->joined) g_hash_table_unref(x->joined);
    if (x->question) {
        webkit_script_message_reply_return_error_message(x->question->reply, "Extension context invalidated.");
        webkit_script_message_reply_unref(x->question->reply);
        g_object_unref(x->question->js);
        g_ptr_array_unref(x->question->wants);
        g_free(x->question);
    }
    if (x->more) g_ptr_array_unref(x->more);
    g_free(x->words); g_free(x->wish); g_free(x->script);
    close_offscreen(x);
    if (x->background) { gtk_widget_destroy(GTK_WIDGET(x->background)); g_object_unref(x->background); }
    for (guint i = 0; i < x->waiting->len; i++) { Later *l = x->waiting->pdata[i]; l->ask->left = 1; settle(l->ask, NULL); }
    g_ptr_array_unref(x->waiting); g_ptr_array_unref(x->views); g_ptr_array_unref(x->scripts); g_ptr_array_unref(x->hosts); g_ptr_array_unref(x->open);
    for (int i = 0; i < 3; i++) g_clear_object(&x->store[i]);
    g_clear_object(&x->manifest);
    g_clear_object(&x->menus);
    g_free(x->lent_to);
    if (x->files) g_hash_table_unref(x->files);
    if (x->zip) g_bytes_unref(x->zip);
    g_free(x->id); g_free(x->world); g_free(x->handler); g_free(x->shim); g_free(x->shim_page);
    g_free(x);
}

// The extension's words, in the reader's language where it has them.
static char *read_words(Ext *x) {
    char *fallback = get_text(x->manifest, "default_locale");
    JSCValue *merge = jsc_context_evaluate(json, "((a, b) => { for (const k of Object.keys(b || {})) a[k.toLowerCase()] = b[k]; return a; })", -1);
    JSCValue *words = jsc_value_new_object(json, NULL, NULL);
    const char *const *langs = g_get_language_names();
    GPtrArray *order = g_ptr_array_new();
    for (int i = 0; langs[i]; i++) if (!strchr(langs[i], '.')) g_ptr_array_insert(order, 0, (gpointer)langs[i]);
    if (fallback) g_ptr_array_insert(order, 0, fallback);
    for (guint i = 0; i < order->len; i++) {
        char *path = g_strdup_printf("_locales/%s/messages.json", (char *)order->pdata[i]), *t = read_text(x, path);
        JSCValue *more = t ? parse(t) : NULL;
        if (more) { JSCValue *r = jsc_value_function_call(merge, JSC_TYPE_VALUE, words, JSC_TYPE_VALUE, more, G_TYPE_NONE); g_object_unref(r); g_object_unref(more); }
        g_free(path); g_free(t);
    }
    g_ptr_array_unref(order);
    char *s = to_json(words);
    g_object_unref(words); g_object_unref(merge);
    g_free(fallback);
    return s;
}

// The whole manifest and its words travel as JSON, which is also JavaScript.
static void make_shims(Ext *x) {
    char *about = to_json(x->manifest);
    GString *more = g_string_new("[");
    for (guint i = 0; i < x->more->len; i++) {
        JSCValue *v = jsc_value_new_string(json, x->more->pdata[i]);
        char *t = to_json(v);
        g_string_append_printf(more, "%s%s", i ? "," : "", t);
        g_free(t);
        g_object_unref(v);
    }
    g_string_append(more, "]");
    char **to[] = { &x->shim, &x->shim_page };
    for (int i = 0; i < 2; i++) {
        g_free(*to[i]);
        *to[i] = g_strdup_printf("%s({\"id\":\"%s\",\"handler\":\"%s\",\"page\":%s,\"manifest\":%s,\"messages\":%s,\"more\":%s});", shim_source, x->id, x->handler, i ? "true" : "false", about, x->words, more->str);
    }
    g_free(about);
    g_string_free(more, TRUE);
}

static char *more_path(const char *id) { return g_strdup_printf("%s/%s.allowed", data_dir, id); }

void ext_answer(const char *id, bool yes) {
    Ext *x = find_ext(id);
    Question *q = x ? x->question : NULL;
    if (!q) return;
    x->question = NULL;
    if (yes) {
        GString *text = g_string_new(NULL), *news = g_string_new("[");
        for (guint i = 0; i < q->wants->len; i++) {
            char *w = q->wants->pdata[i];
            if (!g_ptr_array_find_with_equal_func(x->more, w, g_str_equal, NULL)) { g_ptr_array_add(x->more, g_strdup(w)); add_pattern(x->hosts, w); }
        }
        for (guint i = 0; i < x->more->len; i++) {
            g_string_append_printf(text, "%s\n", (char *)x->more->pdata[i]);
            JSCValue *v = jsc_value_new_string(json, x->more->pdata[i]);
            char *t = to_json(v);
            g_string_append_printf(news, "%s%s", i ? "," : "", t);
            g_free(t);
            g_object_unref(v);
        }
        g_string_append(news, "]");
        char *path = more_path(id);
        g_file_set_contents_full(path, text->str, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
        make_shims(x);
        host.redress();
        tell_all(x, "allowed", news->str, true);
        g_free(path);
        g_string_free(text, TRUE); g_string_free(news, TRUE);
    }
    answer(q->reply, q->js, yes ? "true" : "false");
    webkit_script_message_reply_unref(q->reply);
    g_object_unref(q->js);
    g_ptr_array_unref(q->wants);
    g_free(q);
}

// Whether the package was made for Chrome. There, an extension of the third kind may name the right
// to stop requests but never gets it, so its makers have found another way.
static bool from_chrome(Ext *x) {
    JSCValue *v = get(x->manifest, "manifest_version");
    char *from = get_text(x->manifest, "update_url");
    bool chrome = v && jsc_value_is_number(v) && jsc_value_to_int32(v) >= 3 && from && strstr(from, "clients2.google.com");
    g_clear_object(&v);
    g_free(from);
    return chrome;
}

static void refuse(const char *id, const char *why) {
    char *s = g_strdup_printf("ext-bad %s %s", id, why);
    host.note(s);
    g_free(s);
}

// These ask to stop requests too, but only for a side feature: their main work was tested and runs.
// app/chores.blood holds the same list.
static const char *const MOSTLY_FINE[] = { "violentmonkey", "styl-us", NULL };

static char *shown_name(Ext *x) {
    JSCValue *w = x->words ? parse(x->words) : NULL;
    char *name = get_text(x->manifest, "name");
    if (name && g_str_has_prefix(name, "__MSG_") && strlen(name) > 8) {
        char *k = g_ascii_strdown(name + 6, (gssize)strlen(name) - 8);
        JSCValue *m = w ? get(w, k) : NULL;
        char *real = m ? get_text(m, "message") : NULL;
        if (real) { g_free(name); name = real; }
        g_clear_object(&m);
        g_free(k);
    }
    g_clear_object(&w);
    return name;
}

static void take_out(const char *id) {
    Ext *x = find_ext(id);
    if (x) { g_ptr_array_remove(all, x); host.redress(); }
}

void ext_add(const char *id, const char *path) {
    if (!all) return;
    bool held = wheel.id && !strcmp(wheel.id, id) && find_ext(id);
    for (const char *c = id; *c; c++) if (!g_ascii_islower(*c) && !g_ascii_isdigit(*c) && *c != '-') { refuse("?", "bad name"); return; }
    // A new version of the one that steers: nothing is connected until it is back.
    if (held) wheel.waits = true;
    if (find_ext(id)) take_out(id);
    if (held) steer_update();
    char *data = NULL;
    gsize n = 0;
    if (!g_file_get_contents(path, &data, &n, NULL)) { refuse(id, "The package could not be read."); return; }
    static int count;
    Ext *x = g_new0(Ext, 1);
    x->id = g_strdup(id);
    x->world = g_strdup_printf("ext-%s", id);
    x->handler = g_strdup_printf("ext%d", ++count);
    x->zip = g_bytes_new_take(data, n);
    x->files = read_index(x->zip);
    x->scripts = g_ptr_array_new_with_free_func(free_script);
    x->hosts = g_ptr_array_new_with_free_func(g_free);
    x->open = g_ptr_array_new_with_free_func(g_free);
    x->views = g_ptr_array_new();
    x->waiting = g_ptr_array_new_with_free_func(free_later);
    x->more = g_ptr_array_new_with_free_func(g_free);
    char *text = x->files ? read_text(x, "manifest.json") : NULL;
    // Some manifests have // comments.
    GRegex *notes = g_regex_new("^\\s*//.*$", G_REGEX_MULTILINE, 0, NULL);
    char *clean = text ? g_regex_replace_literal(notes, text, -1, 0, "", 0, NULL) : NULL;
    g_regex_unref(notes);
    x->manifest = clean ? parse(clean) : NULL;
    g_free(text);
    if (!x->manifest || !jsc_value_is_object(x->manifest)) { refuse(id, "This is not an extension."); g_free(clean); free_ext(x); return; }
    x->steers = may_ever(x, "proxy") && !has_permission(x, "contextualIdentities");
    // Firefox wants the same right for handing logins to a proxy, and that works here.
    if (has_permission(x, "webRequestBlocking") && !x->steers && !from_chrome(x) && !g_strv_contains(MOSTLY_FINE, id)) { refuse(id, "It has to stop requests as they happen, which this engine cannot do."); g_free(clean); free_ext(x); return; }
    if (has_permission(x, "nativeMessaging")) { refuse(id, "It needs a program outside the browser."); g_free(clean); free_ext(x); return; }

    static const char *HOSTS[] = { "permissions", "host_permissions" };
    for (int i = 0; i < 2; i++) {
        GPtrArray *p = get_list(x->manifest, HOSTS[i]);
        for (guint j = 0; j < p->len; j++) add_pattern(x->hosts, p->pdata[j]);
        g_ptr_array_unref(p);
    }
    char *path_more = more_path(id), *allowed = NULL;
    if (g_file_get_contents(path_more, &allowed, NULL, NULL)) {
        char **line = g_strsplit(allowed, "\n", -1);
        for (char **l = line; *l; l++) if (**l) { g_ptr_array_add(x->more, g_strdup(*l)); add_pattern(x->hosts, *l); }
        g_strfreev(line);
    }
    g_free(path_more); g_free(allowed);
    JSCValue *list = get(x->manifest, "content_scripts");
    int scripts = list ? get_int(list, "length") : 0;
    for (int i = 0; i < scripts; i++) {
        JSCValue *o = jsc_value_object_get_property_at_index(list, (guint)i);
        Script *s = read_script(o, NULL);
        g_ptr_array_add(x->scripts, s);
        for (char **p = s->allow; *p; p++) g_ptr_array_add(x->hosts, g_strdup(*p));
        g_object_unref(o);
    }
    g_clear_object(&list);
    list = get(x->manifest, "web_accessible_resources");
    int open = list ? get_int(list, "length") : 0;
    for (int i = 0; i < open; i++) {
        JSCValue *o = jsc_value_object_get_property_at_index(list, (guint)i);
        if (jsc_value_is_string(o)) g_ptr_array_add(x->open, jsc_value_to_string(o));
        else { GPtrArray *r = get_list(o, "resources"); for (guint j = 0; j < r->len; j++) g_ptr_array_add(x->open, g_strdup(r->pdata[j])); g_ptr_array_unref(r); }
        g_object_unref(o);
    }
    g_clear_object(&list);
    for (guint i = 0; i < x->open->len; i++) { char *p = x->open->pdata[i]; if (*p == '/') memmove(p, p + 1, strlen(p)); }

    char *words = read_words(x);
    x->words = g_strdup(words);
    make_shims(x);
    char *name = shown_name(x);
    g_free(words); g_free(clean);

    char *mark = g_strdup_printf("%s/%s.seen", data_dir, id);
    x->first = !g_file_test(mark, G_FILE_TEST_EXISTS);
    if (x->first) g_file_set_contents(mark, "", 0, NULL);
    g_free(mark);
    g_ptr_array_add(all, x);
    if (x->steers) read_steer(x);
    JSCValue *bg = get(x->manifest, "background");
    if (bg) { start_background(x); g_object_unref(bg); }
    host.redress();
    char *said = g_strdup_printf("ext-on %s %s", id, name ? name : id);
    g_strdelimit(said, "\r\n\t", ' ');
    host.note(said);
    g_free(said); g_free(name);
}

void ext_remove(const char *id, bool forget) {
    if (!all) return;
    take_out(id);
    forget_steer(id);
    if (!forget) return;
    static const char *ENDS[] = { "local.json", "sync.json", "seen", "allowed" };
    for (int i = 0; i < 4; i++) { char *p = g_strdup_printf("%s/%s.%s", data_dir, id, ENDS[i]); g_unlink(p); g_free(p); }
}

char *ext_page(const char *id, bool options) {
    Ext *x = find_ext(id);
    if (!x) return NULL;
    JSCValue *o = get(x->manifest, options ? "options_ui" : "browser_action");
    if (!o && !options) o = get(x->manifest, "action");
    char *page = o ? get_text(o, options ? "page" : "default_popup") : NULL;
    if (!page && options) page = get_text(x->manifest, "options_page");
    g_clear_object(&o);
    char *url = page && *page ? g_strdup_printf(SCHEME "://%s/%s", id, page + (*page == '/')) : NULL;
    g_free(page);
    return url;
}

static void prepare(WebKitWebContext *c) {
    WebKitSecurityManager *s = webkit_web_context_get_security_manager(c);
    webkit_security_manager_register_uri_scheme_as_secure(s, SCHEME);
    webkit_security_manager_register_uri_scheme_as_cors_enabled(s, SCHEME);
    webkit_web_context_register_uri_scheme(c, SCHEME, on_scheme, NULL, NULL);
}

void ext_prepare(WebKitWebContext *c) { prepare(c); }

void ext_start(WebKitWebContext *c, const char *shim, const ExtHost *h) {
    context = c;
    host = *h;
    shim_source = g_strdup(shim);
    all = g_ptr_array_new_with_free_func(free_ext);
    openings = g_ptr_array_new();
    json = jsc_context_new();
    data_dir = g_build_filename(g_get_user_data_dir(), place_name(), "extensions", NULL);
    g_mkdir_with_parents(data_dir, 0700);
    prepare(c);
    steer_update();
}
