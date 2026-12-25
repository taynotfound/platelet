// The engine's side of passkeys (WebAuthn). It decides who is asking and what gets signed:
//  - The page's address is the one WebKit reported when the page came. The relay, which pages cannot
//    touch, says which origin its page really has; if the two differ, the request came from a page that
//    is on its way out, or from one its server put in a sandbox, and is refused.
//  - A frame is heard only when the relays of all pages around it have said whose frame it is, when that
//    chain ends at the page in the tab, and when each of them hands passkeys on to the next, by its
//    headers and by the frame's `allow` attribute (`policy.c`). The headers are those WebKit has reported.
//  - A page may speak for its own host or a domain above it, but never for a public suffix such as co.uk.
//  - The client data, which names the origin in what is signed, is written here.
// Requests go out as `passkey VIEW SEQ\tnew|get\tNEED\tSITE\tHOST\tHASH\tLIST\tWHERE`, for `new` followed by
// `\tUSERID\tUSER\tDISPLAY\tSITENAME\tFINDABLE\tDIRECT`, and always by
// `\tAROUND`, the host of the tab's page when the asking one is a frame of another site; and as `passkey VIEW SEQ\tgone` when the page has given
// up. WHERE is 1 if only the vault will do, 2 if only a security key or a phone will, and else 0. The
// vault's answers come as `passkey-done SEQ\tWORD...`, with `no`, `held`, `made\tID\tAUTHDATA\tPUBLICKEY` or
// `signed\tID\tAUTHDATA\tSIGNATURE\tUSERID`.
// `quiet` instead of `get` is a page that only wants passkeys offered beside its name field; then
// `passkey VIEW SEQ\tfield\tIN\tTOUCHED` follows whenever the reader goes into that field or out of it.
// When the reader wants another way, `passkey-way SEQ\tusb` starts `platelet-key`. What it says goes out as
// `passkey VIEW SEQ\tkey\tLINE`, what the reader says to it comes as `passkey-key SEQ\tLINE`, and its result
// goes straight to the page; of that the browser hears the first word. An empty way ends it.
// The engine for calls may not touch security keys. For a request of its own, `passkey-lend SEQ\tLINE` comes before
// the way, LINE being what `platelet-key` wants to hear; then the browser hears the whole result.
#include "keys.h"
#include "keyway.h"
#include "policy.h"
#include <libsoup/soup.h>
#include <string.h>

#define B64 "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"

static void (*tell)(const char *line);
static bool allowed, vault;
static char *page_script, *relay_script;
static JSCContext *json;

// `ask` is the same request as `platelet-key` wants to hear it.
typedef struct { int seq, view, id; WebKitWebView *web; WebKitScriptMessageReply *reply; char *client, *ask, *frame; guint timer; bool make, quiet, phone, lent; KeyWay *way; } Request;

// At most one request that the reader is being asked about; a newer one takes its place. And for each view one
// that is `quiet`: the page only wants passkeys offered beside its name field, and waits for as long as it
// takes.
static GPtrArray *open_ones;

void keys_start(void (*say)(const char *line)) { tell = say; }

bool keys_allow(bool on, bool with_vault) {
    bool changed = allowed != on || vault != with_vault;
    allowed = on;
    vault = with_vault;
    return changed;
}

void keys_script(bool relay, const char *path) {
    char **script = relay ? &relay_script : &page_script;
    g_clear_pointer(script, g_free);
    if (!g_file_get_contents(path, script, NULL, NULL)) {
        char *line = g_strdup_printf("log cannot read %s", path);
        tell(line);
        g_free(line);
    }
}

void keys_dress(WebKitUserContentManager *mail, const char *world) {
    if (!allowed || !page_script || !relay_script) return;
    // The relay comes first, so that it hears whatever the other one sends.
    WebKitUserScript *s = webkit_user_script_new_for_world(relay_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, world, NULL, NULL);
    webkit_user_content_manager_add_script(mail, s);
    webkit_user_script_unref(s);
    char *text = g_strdup_printf("(vault => {\n%s\n})(%s);", page_script, vault ? "true" : "false");
    s = webkit_user_script_new(text, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL);
    g_free(text);
    webkit_user_content_manager_add_script(mail, s);
    webkit_user_script_unref(s);
}

static void answer(WebKitScriptMessageReply *reply, const char *text) {
    if (!json) json = jsc_context_new();
    JSCValue *v = jsc_value_new_string(json, text);
    webkit_script_message_reply_return_value(reply, v);
    g_object_unref(v);
}

// `why` is ours and needs no quoting.
static void refuse(WebKitScriptMessageReply *reply, int id, const char *error, const char *why) {
    char *text = g_strdup_printf("{\"id\":%d,\"error\":\"%s\",\"why\":\"%s\"}", id, error, why);
    answer(reply, text);
    g_free(text);
}

static void settle(Request *r, const char *text) {
    answer(r->reply, text);
    g_clear_pointer(&r->reply, webkit_script_message_reply_unref);
}

static void turn_down(Request *r, const char *error, const char *why) {
    refuse(r->reply, r->id, error, why);
    g_clear_pointer(&r->reply, webkit_script_message_reply_unref);
}

static void forget(Request *r) {
    g_ptr_array_remove(open_ones, r);
    if (r->timer) g_source_remove(r->timer);
    if (r->way) keyway_stop(r->way);
    // The page's script waits for some answer, even when it no longer cares which.
    if (r->reply) { answer(r->reply, "{}"); webkit_script_message_reply_unref(r->reply); }
    g_free(r->client); g_free(r->ask); g_free(r->frame);
    g_free(r);
}

static Request *by_seq(int seq) {
    for (guint i = 0; open_ones && i < open_ones->len; i++) if (((Request *)open_ones->pdata[i])->seq == seq) return open_ones->pdata[i];
    return NULL;
}

// Lets go of a request, and has the browser take its card away.
static void drop(Request *r) {
    char *line = g_strdup_printf("passkey %d %d\tgone", r->view, r->seq);
    forget(r);
    tell(line);
    g_free(line);
}

// Lets go of the requests of a view, or of one of its frames, or only of the one that frame calls `id`.
static void drop_all(int view, const char *frame, int id) {
    for (guint i = open_ones ? open_ones->len : 0; i-- > 0;) {
        Request *r = open_ones->pdata[i];
        if (r->view == view && (!frame || !strcmp(r->frame, frame)) && (!id || r->id == id)) drop(r);
    }
}

static gboolean on_late(gpointer u) {
    Request *r = u;
    r->timer = 0;
    turn_down(r, "NotAllowedError", "The request timed out.");
    drop(r);
    return G_SOURCE_REMOVE;
}

// A request from a frame, while the pages around it are heard.
enum { DEEPEST = 8, MOST_WAITING = 8 };
typedef struct { char *origin, *child, *page, *allow, *src; } Step;
typedef struct { char *chain, *frame; WebKitWebView *web; int view, deep, heard; JSCValue *said, *ask; WebKitScriptMessageReply *reply; Step step[DEEPEST]; guint timer; bool field, touched; } Climb;
static GPtrArray *climbs;

static void free_climb(gpointer p) {
    Climb *c = p;
    if (c->timer) g_source_remove(c->timer);
    for (int i = 0; i < c->deep; i++) { Step *s = &c->step[i]; g_free(s->origin); g_free(s->child); g_free(s->page); g_free(s->allow); g_free(s->src); }
    if (c->reply) { answer(c->reply, "{}"); webkit_script_message_reply_unref(c->reply); }
    g_object_unref(c->said); g_object_unref(c->ask);
    g_free(c->chain); g_free(c->frame);
    g_free(c);
}

// Forgets what waits for a view, or only for one of its frames.
static void forget_climbs(int view, const char *frame) {
    for (guint i = climbs ? climbs->len : 0; i-- > 0;) {
        Climb *c = climbs->pdata[i];
        if (c->view == view && (!frame || !strcmp(c->frame, frame))) g_ptr_array_remove_index(climbs, i);
    }
}

void keys_left(int view) {
    forget_climbs(view, NULL);
    drop_all(view, NULL, 0);
}

// The headers of the documents a view has shown, by address. Where one address came with different ones, all
// are kept, one to a line, and all have to agree. Of most only is known that they have none.
typedef struct { char *url, *said, *old; } Head;
enum { MOST_HEADS = 64 };

static void free_head(gpointer p) { Head *h = p; g_free(h->url); g_free(h->said); g_free(h->old); g_free(h); }

static Head *head_of(WebKitWebView *web, const char *url) {
    GPtrArray *all = g_object_get_data(G_OBJECT(web), "passkey-heads");
    size_t n = strcspn(url, "#");
    for (guint i = all ? all->len : 0; i-- > 0;) { Head *h = all->pdata[i]; if (strlen(h->url) == n && !strncmp(h->url, url, n)) return h; }
    return NULL;
}

static void note(char **kept, const char *said) {
    if (!said || !strstr(said, "publickey-credentials")) said = "";
    char **lines = g_strsplit(*kept ? *kept : "", "\n", -1);
    // No honest site has this many; the last one stays, and it is only ever another reason to refuse.
    if (!*kept || (!g_strv_contains((const char *const *)lines, said) && g_strv_length(lines) < 8)) {
        char *more = *kept ? g_strdup_printf("%s\n%s", *kept, said) : g_strdup(said);
        g_free(*kept);
        *kept = more;
    }
    g_strfreev(lines);
}

void keys_saw(WebKitWebView *web, WebKitURIResponse *r) {
    const char *url = webkit_uri_response_get_uri(r);
    SoupMessageHeaders *all = webkit_uri_response_get_http_headers(r);
    if (!allowed || !url || !g_str_has_prefix(url, "http") || strlen(url) > 8192) return;
    GPtrArray *heads = g_object_get_data(G_OBJECT(web), "passkey-heads");
    if (!heads) g_object_set_data_full(G_OBJECT(web), "passkey-heads", heads = g_ptr_array_new_with_free_func(free_head), (GDestroyNotify)g_ptr_array_unref);
    Head *h = head_of(web, url);
    if (!h) {
        if (heads->len >= MOST_HEADS) g_ptr_array_remove_index(heads, 0);
        h = g_new0(Head, 1);
        h->url = g_strndup(url, strcspn(url, "#"));
        g_ptr_array_add(heads, h);
    }
    note(&h->said, all ? soup_message_headers_get_list(all, "Permissions-Policy") : NULL);
    note(&h->old, all ? soup_message_headers_get_list(all, "Feature-Policy") : NULL);
}

void keys_came(WebKitWebView *web, int view) {
    keys_left(view);
    g_object_set_data_full(G_OBJECT(web), "passkey-page", g_strdup(webkit_web_view_get_uri(web)), g_free);
    g_object_set_data(G_OBJECT(web), "passkey-asked", NULL);
}

static char *text_of(JSCValue *o, const char *name) {
    JSCValue *v = jsc_value_object_get_property(o, name);
    char *s = jsc_value_is_string(v) ? jsc_value_to_string(v) : g_strdup("");
    g_object_unref(v);
    return s;
}

static double number_of(JSCValue *o, const char *name) {
    JSCValue *v = jsc_value_object_get_property(o, name);
    double n = jsc_value_is_number(v) ? jsc_value_to_double(v) : 0;
    g_object_unref(v);
    return n;
}

static bool flag_of(JSCValue *o, const char *name) {
    JSCValue *v = jsc_value_object_get_property(o, name);
    bool on = jsc_value_is_boolean(v) && jsc_value_to_boolean(v);
    g_object_unref(v);
    return on;
}

static JSCValue *object_of(const char *text) {
    if (!json) json = jsc_context_new();
    JSCValue *v = jsc_value_new_from_json(json, text);
    jsc_context_clear_exception(json);
    if (v && jsc_value_is_object(v)) return v;
    if (v) g_object_unref(v);
    return NULL;
}

static bool plain(const char *s, const char *of, size_t most) { return strlen(s) <= most && strspn(s, of) == strlen(s); }

// The page's origin as the web writes it, and its host, if pages like it may have passkeys.
static char *origin_of(const char *page, char **host) {
    GUri *g = page ? g_uri_parse(page, G_URI_FLAGS_ENCODED, NULL) : NULL;
    const char *h = g ? g_uri_get_host(g) : NULL, *scheme = g ? g_uri_get_scheme(g) : "";
    char *origin = NULL;
    bool near = h && (!strcmp(h, "localhost") || g_str_has_suffix(h, ".localhost"));
    if (h && *h && !g_hostname_is_ip_address(h) && plain(h, "abcdefghijklmnopqrstuvwxyz0123456789-._", 253) && (!strcmp(scheme, "https") || (near && !strcmp(scheme, "http")))) {
        int port = g_uri_get_port(g);
        origin = port > 0 && port != (*(scheme + 4) ? 443 : 80) ? g_strdup_printf("%s://%s:%d", scheme, h, port) : g_strdup_printf("%s://%s", scheme, h);
        *host = g_strdup(h);
    }
    if (g) g_uri_unref(g);
    return origin;
}

// Whether a page on `host` may speak for `site`.
static bool speaks_for(const char *host, const char *site) {
    if (!strcmp(host, site)) return true;
    size_t h = strlen(host), s = strlen(site);
    if (!s || h <= s + 1 || strcmp(host + h - s, site) || host[h - s - 1] != '.' || *site == '.') return false;
    // Only a domain somebody can register has a base domain.
    return soup_tld_get_base_domain(site, NULL) && !soup_tld_domain_is_public_suffix(site);
}

static char *url64(const guint8 *data, gsize n) {
    char *s = g_base64_encode(data, n);
    g_strdelimit(s, "+", '-');
    g_strdelimit(s, "/", '_');
    s[strcspn(s, "=")] = 0;
    return s;
}

// Adds a field. Characters that turn the direction of text around could make the card say something else.
static void add(GString *line, const char *text, int most) {
    g_string_append_c(line, '\t');
    for (const char *c = text; *c && most-- > 0; c = g_utf8_next_char(c)) {
        gunichar u = g_utf8_get_char(c);
        if (u == '\\') g_string_append(line, "\\\\");
        else if (u >= 0x20 && u != 0x7f && !(u >= 0x80 && u < 0xa0) && u != 0x200e && u != 0x200f && !(u >= 0x2028 && u <= 0x202e) && !(u >= 0x2066 && u <= 0x2069)) g_string_append_unichar(line, u);
    }
}

static void take(WebKitWebView *web, int view, bool shown, JSCValue *said, JSCValue *ask, WebKitScriptMessageReply *reply, const char *origin, const char *host, const char *around, const char *around_host) {
    int id = (int)number_of(ask, "id");
    char *kind = text_of(ask, "kind");
    char *site = text_of(ask, "site"), *challenge = text_of(ask, "challenge"), *list = text_of(ask, "list");
    char *user_id = text_of(ask, "userId"), *user = text_of(ask, "user"), *display = text_of(ask, "shown"), *name = text_of(ask, "name"), *algs = text_of(ask, "algs");
    bool make = !strcmp(kind, "create"), quiet = !make && flag_of(ask, "quiet"), touched = flag_of(said, "touched");
    GTlsCertificate *cert = NULL;
    GTlsCertificateFlags wrong = 0;
    if (!make && strcmp(kind, "get")) { answer(reply, "{}"); goto out; }
    if (!allowed || !origin || !flag_of(said, "secure")) { refuse(reply, id, "SecurityError", "Passkeys are not available to this page."); goto out; }
    if (g_str_has_prefix(origin, "https:") && (!webkit_web_view_get_tls_info(web, &cert, &wrong) || wrong)) { refuse(reply, id, "NotAllowedError", "The certificate of this page is not in order."); goto out; }
    char *want = flag_of(ask, "given") ? g_ascii_strdown(site, -1) : g_strdup(host);
    g_free(site);
    site = want;
    if (!plain(site, "abcdefghijklmnopqrstuvwxyz0123456789-._", 253) || !speaks_for(host, site)) { refuse(reply, id, "SecurityError", "This page may not use passkeys of that site."); goto out; }
    if (!*challenge || !plain(challenge, B64, 4096) || !plain(list, B64 " ", 40000) || !plain(algs, "-0123456789 ", 200) || !plain(user_id, B64, 86) || (make && !*user_id)) { refuse(reply, id, "NotAllowedError", "The request is too large."); goto out; }
    if (!shown && !quiet) { refuse(reply, id, "NotAllowedError", "The page is not in front."); goto out; }
    if (make && around && !touched) { refuse(reply, id, "NotAllowedError", "Nothing was clicked in this frame."); goto out; }
    // One question is free. After that the reader has to have done something on the page. A quiet request is
    // no question yet.
    if (!quiet && !touched && g_object_get_data(G_OBJECT(web), "passkey-asked")) { refuse(reply, id, "NotAllowedError", "Nothing was clicked."); goto out; }
    if (!quiet) g_object_set_data(G_OBJECT(web), "passkey-asked", GINT_TO_POINTER(1));
    if (!open_ones) open_ones = g_ptr_array_new();
    for (guint i = open_ones->len; i-- > 0;) {
        Request *old = open_ones->pdata[i];
        if (old->lent || old->quiet != quiet || (quiet && old->view != view)) continue;
        turn_down(old, "NotAllowedError", "Another request took its place.");
        drop(old);
    }
    static int last;
    Request *now = g_new0(Request, 1);
    g_ptr_array_add(open_ones, now);
    now->quiet = quiet;
    now->seq = ++last; now->view = view; now->id = id; now->web = web; now->make = make;
    now->reply = webkit_script_message_reply_ref(reply);
    now->frame = text_of(said, "frame");
    now->client = around ? g_strdup_printf("{\"type\":\"webauthn.%s\",\"challenge\":\"%s\",\"origin\":\"%s\",\"crossOrigin\":true,\"topOrigin\":\"%s\"}", make ? "create" : "get", challenge, origin, around)
        : g_strdup_printf("{\"type\":\"webauthn.%s\",\"challenge\":\"%s\",\"origin\":\"%s\",\"crossOrigin\":false}", make ? "create" : "get", challenge, origin);
    // Long enough to unlock the vault, which may take a code from elsewhere.
    double wait = number_of(ask, "wait");
    if (!quiet) now->timer = g_timeout_add((guint)(wait > 0 ? CLAMP(wait, 120000, 600000) : 300000), on_late, now);
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
    guint8 hash[32];
    gsize n = sizeof hash;
    g_checksum_update(sum, (const guchar *)now->client, (gssize)strlen(now->client));
    g_checksum_get_digest(sum, hash, &n);
    g_checksum_free(sum);
    char *h = url64(hash, n);
    // A list that names only kinds of keys we do not know fits none of ours, which is not the same as no list.
    const char *ids = flag_of(ask, "strangers") ? "-" : list;
    int proof = (int)CLAMP(number_of(ask, "proof"), 0, 2), where = (int)CLAMP(number_of(ask, "where"), 0, 2), stay = (int)CLAMP(number_of(ask, "stay"), 0, 2);
    bool direct = flag_of(ask, "direct");
    GString *line = g_string_new(NULL), *out = g_string_new(NULL);
    g_string_printf(line, "passkey %d %d\t%s\t%d\t%s\t%s\t%s\t%s\t%d", view, now->seq, make ? "new" : quiet ? "quiet" : "get", proof == 2, site, host, h, ids, where);
    g_string_printf(out, "%s %s\t%s\t%s\t%d", make ? "make" : "get", site, h, ids, proof);
    if (make) {
        GString *who = g_string_new(NULL);
        add(who, user_id, 100); add(who, user, 120); add(who, display, 120); add(who, name, 120);
        g_string_append_printf(line, "%s\t%d\t%d", who->str, stay > 0, direct);
        g_string_append_printf(out, "%s\t%s\t%d\t%d", who->str, algs, stay, direct);
        g_string_free(who, TRUE);
    }
    g_string_append_printf(line, "\t%s", around ? around_host : "");
    now->ask = g_string_free(out, FALSE);
    tell(line->str);
    g_string_free(line, TRUE);
    g_free(h);
out:
    g_free(kind); g_free(site); g_free(challenge); g_free(list); g_free(user_id); g_free(user); g_free(display); g_free(name); g_free(algs);
}

static bool about(const char *page) { return g_str_has_prefix(page, "about:"); }

// Whether the chain is whole, and passkeys are handed on over all of it. `top` is the origin of the tab's page.
static bool handed_on(const Climb *c, const char *asker, const char *top, bool make) {
    PolicyDoc docs[DEEPEST + 1];
    char *own = text_of(c->said, "page");
    bool good = true;
    for (int i = 0; good && i <= c->deep; i++) {
        // Document 0 is the one in the tab; `step[k]` came from the one k + 1 above the asker.
        const Step *s = i < c->deep ? &c->step[c->deep - 1 - i] : NULL, *over = i ? &c->step[c->deep - i] : NULL;
        const char *origin = s ? s->origin : asker, *page = s ? s->page : own;
        docs[i] = (PolicyDoc){ .origin = origin };
        if (i) { docs[i].allow = over->allow; docs[i].src = over->src; good = !strcmp(over->child, origin); }
        else good = !strcmp(origin, top);
        if (about(page)) { good = good && i && !strcmp(over->origin, origin); continue; } // has no headers, and is of whoever wrote it
        char *host = NULL, *from = origin_of(page, &host);
        const Head *h = head_of(c->web, page);
        good = good && from && !strcmp(from, origin) && h;
        if (good) { docs[i].declared = h->said; docs[i].old = h->old; }
        g_free(from); g_free(host);
    }
    good = good && policy_allows(docs, (size_t)c->deep + 1, make ? "publickey-credentials-create" : "publickey-credentials-get");
    g_free(own);
    return good;
}

static gboolean on_silence(gpointer u) {
    Climb *c = u;
    c->timer = 0;
    refuse(c->reply, (int)number_of(c->ask, "id"), "NotAllowedError", "Not all pages around this frame could be checked.");
    g_clear_pointer(&c->reply, webkit_script_message_reply_unref);
    g_ptr_array_remove(climbs, c);
    return G_SOURCE_REMOVE;
}

static void in_field(int view, const char *frame, bool in, bool touched) {
    for (guint i = 0; open_ones && i < open_ones->len; i++) {
        Request *q = open_ones->pdata[i];
        if (!q->quiet || q->view != view || strcmp(q->frame, frame)) continue;
        char *line = g_strdup_printf("passkey %d %d\tfield\t%d\t%d", view, q->seq, in, touched);
        tell(line);
        g_free(line);
    }
}

static void arrive(Climb *c, bool shown) {
    char *claimed = text_of(c->said, "origin"), *kind = text_of(c->ask, "kind"), *host = NULL, *top_host = NULL;
    char *origin = origin_of(claimed, &host), *top = origin_of(g_object_get_data(G_OBJECT(c->web), "passkey-page"), &top_host);
    bool cross = false;
    for (int i = 0; i < c->deep; i++) cross |= strcmp(c->step[i].origin, claimed) != 0;
    if (!origin || !top || strcmp(origin, claimed) || !handed_on(c, origin, top, !strcmp(kind, "create")))
        refuse(c->reply, (int)number_of(c->ask, "id"), "NotAllowedError", "The page around this frame does not let it use passkeys.");
    else take(c->web, c->view, shown, c->said, c->ask, c->reply, origin, host, cross ? top : NULL, top_host);
    if (c->field && shown) in_field(c->view, c->frame, true, c->touched);
    g_clear_pointer(&c->reply, webkit_script_message_reply_unref);
    g_ptr_array_remove(climbs, c);
    g_free(claimed); g_free(kind); g_free(origin); g_free(host); g_free(top); g_free(top_host);
}

// A page tells about a frame it holds.
static void vouch(WebKitWebView *web, bool shown, JSCValue *said, const char *chain) {
    int up = (int)number_of(said, "up");
    for (guint i = 0; climbs && i < climbs->len; i++) {
        Climb *c = climbs->pdata[i];
        if (c->web != web || strcmp(c->chain, chain) || up < 0 || up >= c->deep) continue;
        Step *s = &c->step[up];
        // A second word on the same step means that somebody plays with it.
        if (s->origin) { g_source_remove(c->timer); on_silence(c); return; }
        JSCValue *allow = jsc_value_object_get_property(said, "allow");
        s->origin = text_of(said, "origin"); s->child = text_of(said, "child"); s->page = text_of(said, "page"); s->src = text_of(said, "src");
        if (jsc_value_is_string(allow)) s->allow = jsc_value_to_string(allow);
        g_object_unref(allow);
        if (++c->heard == c->deep) arrive(c, shown);
        return;
    }
}

void keys_ask(WebKitWebView *web, int view, bool shown, const char *text, WebKitScriptMessageReply *reply) {
    JSCValue *said = object_of(text);
    char *inner = said ? text_of(said, "ask") : NULL, *chain = said ? text_of(said, "chain") : NULL, *frame = said ? text_of(said, "frame") : NULL;
    JSCValue *ask = inner && *inner ? object_of(inner) : NULL;
    char *kind = ask ? text_of(ask, "kind") : g_strdup("");
    int deep = said ? (int)CLAMP(number_of(said, "deep"), 0, 100) : 0;
    bool answered = false;
    if (said && !ask && *frame && flag_of(said, "left")) {
        forget_climbs(view, frame);
        drop_all(view, frame, 0);
    } else if (said && !ask && *frame && !*chain) {
        // The reader went into the name field, or out of it.
        bool in = flag_of(said, "field"), touched = flag_of(said, "touched");
        if (shown) in_field(view, frame, in, touched);
        for (guint i = 0; climbs && i < climbs->len; i++) { Climb *c = climbs->pdata[i]; if (c->web == web && !strcmp(c->frame, frame)) { c->field = in; c->touched = touched; } }
    } else if (said && !ask && *chain) vouch(web, shown, said, chain);
    else if (!strcmp(kind, "abort")) {
        int id = (int)number_of(ask, "id");
        if (id > 0) drop_all(view, frame, id);
        for (guint i = climbs ? climbs->len : 0; i-- > 0;) {
            Climb *c = climbs->pdata[i];
            if (c->web == web && !strcmp(c->frame, frame) && (int)number_of(c->ask, "id") == id) g_ptr_array_remove_index(climbs, i);
        }
    } else if (ask && deep) {
        answered = true;
        if (!climbs) climbs = g_ptr_array_new_with_free_func(free_climb);
        if (deep > DEEPEST || climbs->len >= MOST_WAITING || !*chain) refuse(reply, (int)number_of(ask, "id"), "NotAllowedError", "There are too many frames.");
        else {
            Climb *c = g_new0(Climb, 1);
            c->chain = g_strdup(chain); c->frame = g_strdup(frame); c->web = web; c->view = view; c->deep = deep;
            c->said = g_object_ref(said); c->ask = g_object_ref(ask);
            c->reply = webkit_script_message_reply_ref(reply);
            c->timer = g_timeout_add(2000, on_silence, c);
            g_ptr_array_add(climbs, c);
        }
    } else if (ask) {
        answered = true;
        char *host = NULL, *origin = origin_of(g_object_get_data(G_OBJECT(web), "passkey-page"), &host), *claimed = text_of(said, "origin"), *page = text_of(said, "page");
        const Head *h = head_of(web, page);
        PolicyDoc doc = { .origin = origin, .declared = h ? h->said : NULL, .old = h ? h->old : NULL };
        if (!origin || strcmp(origin, claimed)) refuse(reply, (int)number_of(ask, "id"), "SecurityError", "Passkeys are not available to this page.");
        else if (!policy_allows(&doc, 1, !strcmp(kind, "create") ? "publickey-credentials-create" : "publickey-credentials-get")) refuse(reply, (int)number_of(ask, "id"), "NotAllowedError", "This page has switched passkeys off for itself.");
        else take(web, view, shown, said, ask, reply, origin, host, NULL, NULL);
        g_free(host); g_free(origin); g_free(claimed); g_free(page);
    }
    if (!answered) answer(reply, "{}");
    g_free(inner); g_free(chain); g_free(frame); g_free(kind);
    if (ask) g_object_unref(ask);
    if (said) g_object_unref(said);
}

// The CBOR map { "fmt": "none", "attStmt": {}, "authData": data } around what the vault made.
static char *attestation(const char *data) {
    GString *t = g_string_new(data);
    g_strdelimit(t->str, "-", '+');
    g_strdelimit(t->str, "_", '/');
    while (t->len % 4) g_string_append_c(t, '=');
    gsize n;
    guint8 *raw = g_base64_decode(t->str, &n);
    g_string_free(t, TRUE);
    GByteArray *all = g_byte_array_new();
    static const guint8 head[] = "\xa3\x63" "fmt" "\x64" "none" "\x67" "attStmt" "\xa0\x68" "authData";
    guint8 size[3] = { 0x59, (guint8)(n >> 8), (guint8)n };
    g_byte_array_append(all, head, sizeof head - 1);
    g_byte_array_append(all, size, 3);
    g_byte_array_append(all, raw, (guint)n);
    char *s = url64(all->data, all->len);
    g_byte_array_unref(all);
    g_free(raw);
    return s;
}

// Gives the page its passkey. `ways` are the ways the key can be reached, parted by commas.
static void made(Request *now, const char *id, const char *data, const char *whole, const char *key, int alg, const char *ways, bool stays, bool outside) {
    char *client = url64((const guint8 *)now->client, strlen(now->client));
    char *text = g_strdup_printf("{\"id\":%d,\"credential\":\"%s\",\"data\":\"%s\",\"key\":\"%s\",\"attestation\":\"%s\",\"client\":\"%s\",\"alg\":%d,\"ways\":\"%s\",\"stays\":%s,\"outside\":%s}",
        now->id, id, data, key, whole, client, alg, ways, stays ? "true" : "false", outside ? "true" : "false");
    settle(now, text);
    g_free(text); g_free(client);
}

static void signed_in(Request *now, const char *id, const char *data, const char *sig, const char *user, bool outside) {
    char *client = url64((const guint8 *)now->client, strlen(now->client));
    char *text = g_strdup_printf("{\"id\":%d,\"credential\":\"%s\",\"data\":\"%s\",\"signature\":\"%s\",\"handle\":\"%s\",\"client\":\"%s\",\"outside\":%s}", now->id, id, data, sig, user, client, outside ? "true" : "false");
    settle(now, text);
    g_free(text); g_free(client);
}

static void held(Request *now) { turn_down(now, "InvalidStateError", "There is a passkey for this account already."); }

static bool all_plain(char **part, guint from, guint to) {
    for (guint i = from; i < to; i++) if (!plain(part[i], B64, 16000)) return false;
    return true;
}

void keys_done(const char *rest) {
    char **part = g_strsplit(rest, "\t", 6);
    guint n = g_strv_length(part);
    // An answer to a request that is gone goes nowhere.
    Request *now = n > 1 ? by_seq(atoi(part[0])) : NULL;
    if (!now) { g_strfreev(part); return; }
    bool fine = all_plain(part, 2, n);
    if (fine && now->make && n == 5 && !strcmp(part[1], "made")) {
        char *whole = attestation(part[3]);
        made(now, part[2], part[3], whole, part[4], -7, "hybrid,internal", true, false);
        g_free(whole);
    } else if (fine && !now->make && n == 6 && !strcmp(part[1], "signed")) signed_in(now, part[2], part[3], part[4], part[5], false);
    else if (!strcmp(part[1], "held")) held(now);
    else turn_down(now, "NotAllowedError", "The request was not allowed.");
    forget(now);
    g_strfreev(part);
}

static void on_way(void *u, const char *line) {
    Request *now = u;
    if (now->lent) {
        char *out = g_strdup_printf("passkey %d %d\tkey\t%s", now->view, now->seq, line ? line : "fail It stopped working. Try again.");
        if (!line || g_str_has_prefix(line, "made ") || g_str_has_prefix(line, "signed ") || !strcmp(line, "held")) forget(now);
        tell(out);
        g_free(out);
        return;
    }
    char **part = g_strsplit(line ? line : "", "\t", 8);
    guint n = g_strv_length(part);
    const char *word = NULL;
    if (now->make && n == 7 && g_str_has_prefix(part[0], "made ") && plain(part[0] + 5, B64, 16000) && all_plain(part, 1, 4) && plain(part[4], "-0123456789", 6) && plain(part[5], "abcdefghijklmnopqrstuvwxyz-,", 80)) {
        made(now, part[0] + 5, part[1], part[2], part[3], atoi(part[4]), part[5], *part[6] == '1', true);
        word = "made";
    } else if (!now->make && n == 4 && g_str_has_prefix(part[0], "signed ") && plain(part[0] + 7, B64, 16000) && all_plain(part, 1, 4)) {
        signed_in(now, part[0] + 7, part[1], part[2], part[3], true);
        word = "signed";
    } else if (now->make && !g_strcmp0(line, "held")) { held(now); word = "held"; }
    else if (!line) word = "fail It stopped working. Try again.";
    else if (!g_str_has_prefix(line, "made ") && !g_str_has_prefix(line, "signed ")) word = line;
    if (word) {
        char *out = g_strdup_printf("passkey %d %d\tkey\t%s", now->view, now->seq, word);
        if (!now->reply) forget(now);
        else if (!line) { keyway_stop(now->way); now->way = NULL; }
        tell(out);
        g_free(out);
    }
    g_strfreev(part);
}

void keys_lend(const char *rest) {
    const char *line = strchr(rest, '\t');
    int seq = atoi(rest);
    if (!line || seq <= 0 || by_seq(seq)) return;
    if (!open_ones) open_ones = g_ptr_array_new();
    Request *r = g_new0(Request, 1);
    r->seq = seq;
    r->lent = true;
    r->ask = g_strdup(line + 1);
    g_ptr_array_add(open_ones, r);
}

void keys_way(const char *rest) {
    const char *way = strchr(rest, '\t');
    Request *now = by_seq(atoi(rest));
    if (!way || !now) return;
    way++;
    bool phone = !strcmp(way, "phone");
    // Keys are looked for once more where they are. A phone needs a new code.
    if (now->way && !strcmp(way, "usb") && !now->phone) { keyway_say(now->way, "again"); return; }
    if (now->way) { keyway_stop(now->way); now->way = NULL; }
    if (!phone && strcmp(way, "usb")) { if (now->lent) forget(now); return; }
    now->phone = phone;
    now->way = keyway_start(now->ask, on_way, now);
    if (now->way) keyway_say(now->way, way);
    else on_way(now, "fail Part of Platelet is missing, so it cannot talk to security keys or phones.");
}

void keys_say(const char *rest) {
    const char *line = strchr(rest, '\t');
    Request *now = by_seq(atoi(rest));
    if (!line || !now || !now->way) return;
    line++;
    if (g_str_has_prefix(line, "pin ") || g_str_has_prefix(line, "newpin ") || g_str_has_prefix(line, "pick ")) keyway_say(now->way, line);
}
