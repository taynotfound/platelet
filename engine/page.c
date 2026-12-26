// Loaded into every page's process. Counts what the filters keep away, for the browser's own list, and tells
// sites with each request that their visitor's data is not for sale (https://globalprivacycontrol.org). Nothing
// outside that process can do either.
#include <time.h>
#include <dlfcn.h>
#include <webkit2/webkit-web-extension.h>
#include <libsoup/soup.h>
#include <string.h>

static const char *site_in(GUri *u) {
    const char *host = u ? g_uri_get_host(u) : NULL, *base = host ? soup_tld_get_base_domain(host, NULL) : NULL;
    return base ? base : host;
}

// A page may ask for its whole address to be told to other sites. They get the site and no more.
static void cut_referrer(SoupMessageHeaders *h, const char *url) {
    const char *said = soup_message_headers_get_one(h, "Referer");
    if (!said) return;
    GUri *from = g_uri_parse(said, G_URI_FLAGS_NONE, NULL), *to = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
    if (from && to && g_uri_get_host(from) && g_strcmp0(site_in(from), site_in(to))) {
        char *port = g_uri_get_port(from) > 0 ? g_strdup_printf(":%d", g_uri_get_port(from)) : g_strdup("");
        char *cut = g_strdup_printf("%s://%s%s/", g_uri_get_scheme(from), g_uri_get_host(from), port);
        soup_message_headers_replace(h, "Referer", cut);
        g_free(cut); g_free(port);
    }
    if (from) g_uri_unref(from);
    if (to) g_uri_unref(to);
}

static gboolean on_request(WebKitWebPage *page, WebKitURIRequest *request, WebKitURIResponse *from, gpointer u) {
    (void)page; (void)from;
    SoupMessageHeaders *h = webkit_uri_request_get_http_headers(request);
    // The report of a click that a link's `ping` asks for. Nobody misses it.
    if (h && soup_message_headers_get_one(h, "Ping-To")) return TRUE;
    if (h) cut_referrer(h, webkit_uri_request_get_uri(request));
    if (h && u) soup_message_headers_replace(h, "Sec-GPC", "1");
    return FALSE;
}

typedef struct { WebKitWebPage *page; GHashTable *hosts; guint soon; } Count;

// Many are blocked at once, so they are told together.
static gboolean tell(gpointer u) {
    Count *c = u;
    GString *s = g_string_new(NULL);
    GHashTableIter i;
    gpointer k, n;
    c->soon = 0;
    g_hash_table_iter_init(&i, c->hosts);
    while (g_hash_table_iter_next(&i, &k, &n)) g_string_append_printf(s, "%s%s %d", s->len ? " " : "", (char *)k, GPOINTER_TO_INT(n));
    g_hash_table_remove_all(c->hosts);
    webkit_web_page_send_message_to_view(c->page, webkit_user_message_new("blocked", g_variant_new_string(s->str)), NULL, NULL, NULL);
    g_string_free(s, TRUE);
    return G_SOURCE_REMOVE;
}

static void on_console(WebKitWebPage *page, WebKitConsoleMessage *m, gpointer u) {
    (void)page;
    Count *c = u;
    // What a page writes itself comes from another source, so it cannot count for us.
    if (webkit_console_message_get_source(m) == WEBKIT_CONSOLE_MESSAGE_SOURCE_JAVASCRIPT) return;
    const char *text = webkit_console_message_get_text(m), *at = text ? strstr(text, " from loading a resource from ") : NULL;
    if (!at || !g_str_has_prefix(text, "Content blocker prevented frame displaying ")) return;
    GUri *where = g_uri_parse(at + 30, G_URI_FLAGS_NONE, NULL);
    const char *host = where ? g_uri_get_host(where) : NULL;
    if (host && *host && !strchr(host, ' ') && (g_hash_table_size(c->hosts) < 60 || g_hash_table_contains(c->hosts, host))) {
        g_hash_table_replace(c->hosts, g_strdup(host), GINT_TO_POINTER(1 + GPOINTER_TO_INT(g_hash_table_lookup(c->hosts, host))));
        if (!c->soon) c->soon = g_timeout_add(300, tell, c);
    }
    if (where) g_uri_unref(where);
}

static void drop(gpointer u) {
    Count *c = u;
    if (c->soon) g_source_remove(c->soon);
    g_hash_table_unref(c->hosts);
    g_free(c);
}

// The browser asks how much processor time this process has used, to tell a page that draws too slowly.
static gboolean on_question(WebKitWebPage *page, WebKitUserMessage *m, gpointer u) {
    (void)page; (void)u;
    struct timespec t;
    if (g_strcmp0(webkit_user_message_get_name(m), "effort") || clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t)) return FALSE;
    webkit_user_message_send_reply(m, webkit_user_message_new("effort", g_variant_new_int64((gint64)t.tv_sec * G_USEC_PER_SEC + t.tv_nsec / 1000)));
    return TRUE;
}

// WebKit takes it for granted that a page asking for WebGL gets a drawing context that works. Some drivers give one
// that does not even say its version, and libepoxy then ends the whole process over the first call. It asks here
// before it does. The driver's own function may do all the same; if the context is dead, the page goes on without
// its picture, and the engine hears of it and tries another way.
static WebKitWebExtension *self;
static gboolean tell_bare(gpointer u) {
    (void)u;
    const char *vendor = g_getenv("__EGL_VENDOR_LIBRARY_FILENAMES");
    for (guint64 i = 1; i < 64; i++) {
        WebKitWebPage *page = webkit_web_extension_get_page(self, i);
        if (page) webkit_web_page_send_message_to_view(page, webkit_user_message_new("bare", g_variant_new_string(vendor ? vendor : "")), NULL, NULL, NULL);
    }
    return G_SOURCE_REMOVE;
}

static long nothing(void) { return 0; }
typedef void *(*Found)(const char *);
static void *on_missing(const char *name) {
    static gint told;
    Found *find = dlsym(RTLD_DEFAULT, "epoxy_eglGetProcAddress");
    if (!find || !g_str_has_prefix(name, "gl")) return (void *)nothing;
    const char *(*text)(unsigned) = (const char *(*)(unsigned))(*find)("glGetString");
    if (!(text && text(0x1F02)) && g_atomic_int_compare_and_exchange(&told, 0, 1)) g_idle_add(tell_bare, NULL); // GL_VERSION
    void *f = (*find)(name);
    return f ? f : (void *)nothing;
}

static void on_page(WebKitWebExtension *e, WebKitWebPage *page, gpointer signal) {
    (void)e;
    g_signal_connect(page, "send-request", G_CALLBACK(on_request), signal);
    g_signal_connect(page, "user-message-received", G_CALLBACK(on_question), NULL);
    Count *c = g_new0(Count, 1);
    c->page = page;
    c->hosts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_object_set_data_full(G_OBJECT(page), "platelet-count", c, drop);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    g_signal_connect(page, "console-message-sent", G_CALLBACK(on_console), c);
    G_GNUC_END_IGNORE_DEPRECATIONS
}

G_MODULE_EXPORT void webkit_web_extension_initialize_with_user_data(WebKitWebExtension *e, const GVariant *data) {
    gboolean signal = data && g_variant_is_of_type((GVariant *)data, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean((GVariant *)data);
    g_signal_connect(e, "page-created", G_CALLBACK(on_page), GINT_TO_POINTER(signal));
    self = e;
    void (*hook)(void *(*)(const char *)) = dlsym(RTLD_DEFAULT, "epoxy_set_resolver_failure_handler");
    if (hook) hook(on_missing);
}
