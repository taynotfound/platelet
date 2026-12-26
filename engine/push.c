// Waits for web push messages, so that the engine for calls does not have to. Runs only while a site is
// subscribed or asks to be, and holds one connection, to the push service the reader chose:
//  - an address with wss:// is a server that speaks Mozilla's autopush protocol, one WebSocket with JSON
//    (https://mozilla-push-service.readthedocs.io/en/latest/design/);
//  - an address with https:// is an ntfy server, where each subscription is a topic with a secret name.
// Messages pass through closed: the keys are with the engine for calls, in media/push.js. It also shows the
// notifications, as a click on one may come long after that engine has ended.
//
// It speaks lines with the browser over a socket. In: home, service, push-ask, push-drop, push-drop-host,
// push-drop-all, push-took, push-note, quit. Out: push-live, push-made, push-fail, push-msg, push-click.
#include "spell.h"
#include "where.h"
#include "way.h"
#include <gio/gunixsocketaddress.h>
#include <openssl/rand.h>
#include <string.h>

typedef struct { char *id, *origin, *endpoint; } Channel;
typedef struct { int seq; char *id, *origin, *key; bool sent; } Wish;

static GMainLoop *loop;
static GOutputStream *out;
static GDataInputStream *in;
static SoupSession *net;
static char *home, *service, *uaid, *last;
static GPtrArray *channels, *wishes;
static SoupWebsocketConnection *wire;
static GCancellable *stream; // the ntfy connection
static bool ready, connecting;
static guint again, leaving;
static int waits = 5;

static void say(const char *format, ...) {
    va_list args;
    va_start(args, format);
    char *line = g_strdup_vprintf(format, args);
    va_end(args);
    g_strdelimit(line, "\r\n", ' ');
    g_output_stream_write_all(out, line, strlen(line), NULL, NULL, NULL);
    g_output_stream_write_all(out, "\n", 1, NULL, NULL, NULL);
    g_free(line);
}

static void free_channel(gpointer p) { Channel *c = p; g_free(c->id); g_free(c->origin); g_free(c->endpoint); g_free(c); }
static void free_wish(gpointer p) { Wish *w = p; g_free(w->id); g_free(w->origin); g_free(w->key); g_free(w); }

/* ---- the little JSON that is needed ---- */

static const char *blank(const char *s) { while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++; return s; }

static const char *skip(const char *s) {
    int deep = 0;
    do {
        if (*s == '"') { for (s++; *s && *s != '"'; s++) if (*s == '\\' && s[1]) s++; if (!*s) return s; }
        else if (*s == '{' || *s == '[') deep++;
        else if (*s == '}' || *s == ']') { if (deep-- == 0) return s; }
        else if (*s == ',' && deep == 0) return s;
        s++;
    } while (*s && (deep > 0 || (*s != ',' && *s != '}' && *s != ']')));
    return s;
}

static char *text_of(const char *s) {
    GString *t = g_string_new(NULL);
    for (s++; *s && *s != '"'; s++) {
        if (*s != '\\') { g_string_append_c(t, *s); continue; }
        if (!*++s) break;
        if (*s == 'u' && strlen(s) > 4) {
            char hex[5] = { s[1], s[2], s[3], s[4], 0 };
            gunichar c = (gunichar)strtoul(hex, NULL, 16);
            s += 4;
            if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
            if (c) g_string_append_unichar(t, c);
        } else g_string_append_c(t, *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'r' ? '\r' : *s);
    }
    return g_string_free(t, FALSE);
}

// The value of NAME in an object: a string's text, anything else as it is written. NULL if it is not there.
static char *pick(const char *s, const char *name) {
    s = blank(s);
    if (*s++ != '{') return NULL;
    for (;;) {
        s = blank(s);
        if (*s != '"') return NULL;
        char *key = text_of(s);
        bool found = !strcmp(key, name);
        g_free(key);
        for (s++; *s && *s != '"'; s++) if (*s == '\\' && s[1]) s++;
        if (!*s) return NULL;
        s = blank(s + 1);
        if (*s++ != ':') return NULL;
        s = blank(s);
        const char *end = skip(s);
        if (found) return *s == '"' ? text_of(s) : g_strchomp(g_strndup(s, (gsize)(end - s)));
        if (*end != ',') return NULL;
        s = end + 1;
    }
}

// Words from outside go into lines, where a space would end them.
static bool word(const char *s) { if (!s || !*s) return false; for (; *s; s++) if ((guchar)*s <= ' ' || *s == '"' || *s == '\\') return false; return true; }

/* ---- what is kept ---- */

static void save(void) {
    if (!home) return;
    if (!channels->len) { remove(home); return; }
    GString *t = g_string_new(NULL);
    g_string_append_printf(t, "service %s\n", service ? service : "");
    if (uaid) g_string_append_printf(t, "uaid %s\n", uaid);
    if (last) g_string_append_printf(t, "last %s\n", last);
    for (guint i = 0; i < channels->len; i++) { Channel *c = channels->pdata[i]; g_string_append_printf(t, "chan %s %s %s\n", c->id, c->origin, c->endpoint); }
    g_file_set_contents_full(home, t->str, (gssize)t->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_string_free(t, TRUE);
}

static void load(void) {
    char *text = NULL;
    if (!g_file_get_contents(home, &text, NULL, NULL)) return;
    char **lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char **p = g_strsplit(lines[i], " ", 4);
        guint n = g_strv_length(p);
        if (n == 2 && !strcmp(p[0], "service") && *p[1]) { g_free(service); service = g_strdup(p[1]); }
        if (n == 2 && !strcmp(p[0], "uaid")) { g_free(uaid); uaid = g_strdup(p[1]); }
        if (n == 2 && !strcmp(p[0], "last")) { g_free(last); last = g_strdup(p[1]); }
        if (n == 4 && !strcmp(p[0], "chan")) { Channel *c = g_new(Channel, 1); *c = (Channel){ g_strdup(p[1]), g_strdup(p[2]), g_strdup(p[3]) }; g_ptr_array_add(channels, c); }
        g_strfreev(p);
    }
    g_strfreev(lines);
    g_free(text);
}

static void tell_live(void) {
    GString *t = g_string_new("push-live");
    for (guint i = 0; i < channels->len; i++) { Channel *c = channels->pdata[i]; g_string_append_printf(t, " %s %s", c->id, c->origin); }
    say("%s", t->str);
    g_string_free(t, TRUE);
}

static Channel *channel(const char *id) {
    for (guint i = 0; i < channels->len; i++) if (!g_strcmp0(((Channel *)channels->pdata[i])->id, id)) return channels->pdata[i];
    return NULL;
}

/* ---- the connection ---- */

// Both kinds of service send a message again after a new connection, until it was taken. One the engine for calls
// is still busy with must not be shown twice.
static char *handed[32];
static bool fresh(const char *id) {
    static int next;
    for (int i = 0; i < 32; i++) if (!g_strcmp0(handed[i], id)) return false;
    g_free(handed[next]);
    handed[next] = g_strdup(id);
    next = (next + 1) % 32;
    return true;
}

static void go(void);
static bool is_ntfy(void) { return service && g_str_has_prefix(service, "http"); }

static gboolean leave(gpointer u) { (void)u; leaving = 0; if (!channels->len && !wishes->len) g_main_loop_quit(loop); return G_SOURCE_REMOVE; }
// Without a site there is nothing to wait for. A moment is left for what was just sent.
static void maybe_leave(void) { if (!channels->len && !wishes->len && !leaving) leaving = g_timeout_add_seconds(3, leave, NULL); }

static gboolean on_again(gpointer u) { (void)u; again = 0; go(); return G_SOURCE_REMOVE; }

static void grant(Wish *w, char *endpoint) {
    Channel *c = g_new(Channel, 1);
    *c = (Channel){ g_strdup(w->id), g_strdup(w->origin), endpoint };
    g_ptr_array_add(channels, c);
    save();
    // The list first: the engine throws away what is not on it.
    tell_live();
    say("push-made %d %s %s", w->seq, c->id, endpoint);
    g_ptr_array_remove(wishes, w);
}

static void refuse(Wish *w, const char *why) { say("push-fail %d %s", w->seq, why); g_ptr_array_remove(wishes, w); maybe_leave(); }

static void lost(void) {
    ready = connecting = false;
    while (wishes->len) refuse(wishes->pdata[0], "The push service cannot be reached.");
    if (!channels->len || again) return;
    again = g_timeout_add_seconds((guint)waits, on_again, NULL);
    waits = MIN(waits * 2, 600);
}

static void send_text(const char *format, ...) {
    if (!wire || soup_websocket_connection_get_state(wire) != SOUP_WEBSOCKET_STATE_OPEN) return;
    va_list args;
    va_start(args, format);
    char *t = g_strdup_vprintf(format, args);
    va_end(args);
    soup_websocket_connection_send_text(wire, t);
    g_free(t);
}

static void send_wishes(void) {
    for (guint i = 0; ready && i < wishes->len; i++) {
        Wish *w = wishes->pdata[i];
        if (w->sent) continue;
        w->sent = true;
        if (*w->key == '-') send_text("{\"messageType\":\"register\",\"channelID\":\"%s\"}", w->id);
        else send_text("{\"messageType\":\"register\",\"channelID\":\"%s\",\"key\":\"%s\"}", w->id, w->key);
    }
}

static void on_text(SoupWebsocketConnection *c, int type, GBytes *bytes, gpointer u) {
    (void)c; (void)u;
    if (type != SOUP_WEBSOCKET_DATA_TEXT) return;
    gsize n;
    const char *raw = g_bytes_get_data(bytes, &n);
    char *s = g_strndup(raw, n), *kind = pick(s, "messageType"), *id = pick(s, "channelID"), *status = pick(s, "status");
    if (!g_strcmp0(kind, "hello")) {
        char *mine = pick(s, "uaid");
        if (g_strcmp0(status, "200") || !word(mine)) soup_websocket_connection_close(wire, 1000, NULL);
        else {
            // Under a new name the service knows none of the old channels any more.
            if (g_strcmp0(uaid, mine) && channels->len) { g_ptr_array_set_size(channels, 0); tell_live(); }
            g_free(uaid);
            uaid = g_strdup(mine);
            save();
            ready = true;
            waits = 5;
            send_wishes();
            maybe_leave();
        }
        g_free(mine);
    } else if (!g_strcmp0(kind, "register")) {
        for (guint i = 0; i < wishes->len; i++) {
            Wish *w = wishes->pdata[i];
            if (g_strcmp0(w->id, id)) continue;
            char *endpoint = pick(s, "pushEndpoint");
            bool fine = !g_strcmp0(status, "200") && word(endpoint) && (g_str_has_prefix(endpoint, "https://") || g_str_has_prefix(endpoint, "http://127.0.0.1:"));
            if (fine) grant(w, endpoint); else { g_free(endpoint); refuse(w, "The push service refused."); }
            break;
        }
    } else if (!g_strcmp0(kind, "notification")) {
        char *version = pick(s, "version"), *data = pick(s, "data"), *headers = pick(s, "headers"), *encoding = headers ? pick(headers, "encoding") : NULL;
        if (word(version) && word(id)) {
            if (channel(id)) { if (fresh(version)) say("push-msg %s %s %s %s", id, version, word(encoding) ? encoding : "-", word(data) ? data : ""); }
            else {
                send_text("{\"messageType\":\"ack\",\"updates\":[{\"channelID\":\"%s\",\"version\":\"%s\",\"code\":100}]}", id, version);
                send_text("{\"messageType\":\"unregister\",\"channelID\":\"%s\"}", id);
            }
        }
        g_free(version); g_free(data); g_free(headers); g_free(encoding);
    }
    g_free(kind); g_free(id); g_free(status); g_free(s);
}

static void on_closed(SoupWebsocketConnection *c, gpointer u) { (void)u; if (c != wire) return; g_clear_object(&wire); lost(); }

static void on_wire(GObject *o, GAsyncResult *r, gpointer u) {
    (void)u;
    wire = soup_session_websocket_connect_finish(SOUP_SESSION(o), r, NULL);
    connecting = false;
    if (!wire) { lost(); return; }
    soup_websocket_connection_set_max_incoming_payload_size(wire, 1 << 20);
    // Finds out when the other end is gone, as after the computer slept.
    soup_websocket_connection_set_keepalive_interval(wire, 240);
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(wire), "keepalive-pong-timeout")) g_object_set(wire, "keepalive-pong-timeout", 30u, NULL);
    g_signal_connect(wire, "message", G_CALLBACK(on_text), NULL);
    g_signal_connect(wire, "closed", G_CALLBACK(on_closed), NULL);
    if (uaid) send_text("{\"messageType\":\"hello\",\"use_webpush\":true,\"uaid\":\"%s\"}", uaid);
    else send_text("{\"messageType\":\"hello\",\"use_webpush\":true}");
}

static void on_line(GObject *o, GAsyncResult *r, gpointer u) {
    GError *error = NULL;
    char *s = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(o), r, NULL, &error);
    // Taken away on purpose, to ask for other topics.
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) || u != stream) { g_clear_error(&error); g_free(s); g_object_unref(u); return; }
    if (!s) { g_clear_error(&error); g_clear_object(&stream); g_object_unref(u); lost(); return; }
    char *kind = pick(s, "event"), *id = pick(s, "id"), *topic = pick(s, "topic"), *text = pick(s, "message"), *encoding = pick(s, "encoding");
    if (!g_strcmp0(kind, "message") && word(id) && channel(topic)) {
        if (!g_strcmp0(encoding, "base64") && word(text) && fresh(id)) say("push-msg %s %s aes128gcm %s", topic, id, text);
    }
    g_free(kind); g_free(id); g_free(topic); g_free(text); g_free(encoding); g_free(s);
    g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(o), G_PRIORITY_DEFAULT, u, on_line, u);
}

static void on_stream(GObject *o, GAsyncResult *r, gpointer u) {
    GInputStream *body = soup_session_send_finish(SOUP_SESSION(o), r, NULL);
    SoupMessage *m = soup_session_get_async_result_message(SOUP_SESSION(o), r);
    if (u != stream) { g_clear_object(&body); g_object_unref(u); return; }
    connecting = false;
    if (!body || soup_message_get_status(m) != 200) { g_clear_object(&body); g_clear_object(&stream); g_object_unref(u); lost(); return; }
    ready = true;
    waits = 5;
    for (guint i = wishes->len; i-- > 0;) {
        Wish *w = wishes->pdata[i];
        if (w->sent) grant(w, g_strdup_printf("%s%s?up=1", service, w->id));
    }
    GDataInputStream *lines = g_data_input_stream_new(body);
    g_object_unref(body);
    g_data_input_stream_read_line_async(lines, G_PRIORITY_DEFAULT, u, on_line, u);
    g_object_unref(lines);
}

// Connects, or for ntfy connects anew when the topics have changed.
static void go(void) {
    if (!service || (!channels->len && !wishes->len)) { maybe_leave(); return; }
    if (is_ntfy()) {
        if (stream) { g_cancellable_cancel(stream); g_clear_object(&stream); }
        GString *t = g_string_new(service);
        for (guint i = 0; i < channels->len; i++) g_string_append_printf(t, "%s%s", i ? "," : "", ((Channel *)channels->pdata[i])->id);
        for (guint i = 0; i < wishes->len; i++) { Wish *w = wishes->pdata[i]; w->sent = true; g_string_append_printf(t, "%s%s", i || channels->len ? "," : "", w->id); }
        g_string_append_printf(t, "/json?since=%s", last ? last : "all");
        SoupMessage *m = soup_message_new("GET", t->str);
        g_string_free(t, TRUE);
        if (!m) { lost(); return; }
        stream = g_cancellable_new();
        connecting = true;
        soup_session_send_async(net, m, G_PRIORITY_DEFAULT, stream, on_stream, g_object_ref(stream));
        g_object_unref(m);
        return;
    }
    if (wire || connecting) { send_wishes(); return; }
    SoupMessage *m = soup_message_new("GET", service);
    if (!m) { lost(); return; }
    connecting = true;
    char *speaks[] = { "push-notification", NULL };
    soup_session_websocket_connect_async(net, m, NULL, speaks, G_PRIORITY_DEFAULT, NULL, on_wire, NULL);
    g_object_unref(m);
}

static void drop(Channel *c) {
    if (!is_ntfy()) send_text("{\"messageType\":\"unregister\",\"channelID\":\"%s\",\"code\":200}", c->id);
    g_ptr_array_remove(channels, c);
}

// Which channels to end: one, those of a host, or all.
static void drop_some(const char *id, const char *host) {
    guint before = channels->len;
    for (guint i = channels->len; i-- > 0;) {
        Channel *c = channels->pdata[i];
        GUri *u = host ? g_uri_parse(c->origin, G_URI_FLAGS_NONE, NULL) : NULL;
        if (id ? !strcmp(c->id, id) : host ? u && !g_strcmp0(g_uri_get_host(u), host) : true) drop(c);
        if (u) g_uri_unref(u);
    }
    if (channels->len == before) { maybe_leave(); return; }
    save();
    tell_live();
    if (is_ntfy() && channels->len) go();
    maybe_leave();
}

/* ---- notifications ---- */

static GDBusConnection *bus;
static GHashTable *shown; // number on the desktop -> what the engine wants back
static GHashTable *tags;  // "HOST TAG" -> number

static void on_action(GDBusConnection *c, const char *from, const char *path, const char *face, const char *name, GVariant *v, gpointer u) {
    (void)c; (void)from; (void)path; (void)face; (void)u;
    guint32 id;
    g_variant_get_child(v, 0, "u", &id);
    const char *back = g_hash_table_lookup(shown, GUINT_TO_POINTER(id));
    if (!back) return;
    if (!strcmp(name, "ActionInvoked") && g_variant_is_of_type(v, G_VARIANT_TYPE("(us)"))) {
        const char *key;
        g_variant_get_child(v, 1, "&s", &key);
        bool button = !strcmp(key, "0") || !strcmp(key, "1");
        say("push-click %s%s%s", back, button ? " " : "", button ? key : "");
    }
    g_hash_table_remove(shown, GUINT_TO_POINTER(id));
}

typedef struct { char *back, *tag; } Note;
static void on_noted(GObject *o, GAsyncResult *r, gpointer u) {
    Note *n = u;
    GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, NULL);
    if (v) {
        guint32 id;
        g_variant_get(v, "(u)", &id);
        if (g_hash_table_size(shown) > 200) g_hash_table_remove_all(shown);
        if (g_hash_table_size(tags) > 200) g_hash_table_remove_all(tags);
        g_hash_table_insert(shown, GUINT_TO_POINTER(id), g_strdup(n->back));
        if (n->tag) g_hash_table_insert(tags, g_strdup(n->tag), GUINT_TO_POINTER(id));
        g_variant_unref(v);
    }
    g_free(n->back); g_free(n->tag); g_free(n);
}

static char *unescape(const char *s) {
    GString *t = g_string_new(NULL);
    for (; *s; s++) { if (*s == '\\' && s[1]) { s++; g_string_append_c(t, *s == 'n' ? '\n' : *s); } else g_string_append_c(t, *s); }
    return g_string_free(t, FALSE);
}

// `push-note HOST TITLE TEXT TAG PICTURE BUTTON BUTTON BACK`, parted by tabs. A button without a name is none.
static void note(const char *rest) {
    char **p = g_strsplit(rest, "\t", 8);
    if (g_strv_length(p) == 8 && !bus && (bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL))) {
        g_dbus_connection_set_exit_on_close(bus, FALSE);
        g_dbus_connection_signal_subscribe(bus, NULL, "org.freedesktop.Notifications", NULL, "/org/freedesktop/Notifications", NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_action, NULL, NULL);
    }
    if (g_strv_length(p) == 8 && bus) {
        char *title = unescape(p[1]), *body = unescape(p[2]), *safe = g_markup_escape_text(body, -1), *text = g_strdup_printf("%s%s%s", p[0], *safe ? "\n" : "", safe);
        char *tag = *p[3] ? g_strdup_printf("%s %s", p[0], p[3]) : NULL;
        GVariantBuilder hints, acts;
        g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&hints, "{sv}", "desktop-entry", g_variant_new_string("platelet"));
        gsize n = 0;
        guchar *image = *p[4] ? g_base64_decode(p[4], &n) : NULL;
        if (n == 64 * 64 * 4) g_variant_builder_add(&hints, "{sv}", "image-data", g_variant_new("(iiibii@ay)", 64, 64, 256, TRUE, 8, 4, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, image, n, 1)));
        g_free(image);
        g_variant_builder_init(&acts, G_VARIANT_TYPE("as"));
        g_variant_builder_add(&acts, "s", "default");
        g_variant_builder_add(&acts, "s", "Open");
        for (int i = 0; i < 2; i++) if (*p[5 + i]) {
            char *name = unescape(p[5 + i]);
            g_variant_builder_add(&acts, "s", i ? "1" : "0");
            g_variant_builder_add(&acts, "s", name);
            g_free(name);
        }
        Note *k = g_new(Note, 1);
        *k = (Note){ g_strdup(p[7]), tag };
        g_dbus_connection_call(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
            g_variant_new("(susssasa{sv}i)", "Platelet", tag ? GPOINTER_TO_UINT(g_hash_table_lookup(tags, tag)) : 0u, "", *title ? title : p[0], text, &acts, &hints, -1),
            G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_noted, k);
        g_free(title); g_free(body); g_free(safe); g_free(text);
    }
    g_strfreev(p);
}

/* ---- lines from the browser ---- */

static char *new_id(void) {
    if (!is_ntfy()) return g_uuid_string_random();
    // An ntfy topic is known to whoever knows its name, so that has to be out of reach of guessing.
    static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    guchar raw[24];
    char name[27] = "up";
    if (RAND_bytes(raw, sizeof raw) != 1) g_error("no random numbers");
    for (int i = 0; i < 24; i++) name[i + 2] = set[raw[i] & 63];
    return g_strdup(name);
}

static void run(char *line) {
    char *rest = strchr(line, ' ');
    if (rest) *rest++ = 0; else rest = line + strlen(line);
    // Comes before all else: an extension handles the connection, and this file has its relay.
    if (!strcmp(line, "door")) { use_door(rest); return; }
    if (!strcmp(line, "home")) { g_free(home); home = g_strdup(rest); load(); return; }
    if (!strcmp(line, "service")) {
        char *to = g_str_has_prefix(rest, "http") && !g_str_has_suffix(rest, "/") ? g_strconcat(rest, "/", NULL) : g_strdup(rest);
        if (g_strcmp0(to, service)) {
            // What stood with the old one is worth nothing with the new.
            if (channels->len) { g_ptr_array_set_size(channels, 0); tell_live(); }
            g_clear_pointer(&uaid, g_free);
            g_clear_pointer(&last, g_free);
            g_free(service);
            service = to;
            save();
        } else g_free(to);
        // The socket's own time limit would end a quiet WebSocket. ntfy says something every 45 seconds.
        g_clear_object(&net);
        net = new_session(is_ntfy() ? 150 : 0, "Platelet");
        go();
        return;
    }
    if (!strcmp(line, "push-ask")) {
        char **p = g_strsplit(rest, " ", 3);
        if (g_strv_length(p) == 3 && word(p[2])) {
            if (!service) say("push-fail %s No push service is chosen.", p[0]);
            else {
                Wish *w = g_new(Wish, 1);
                *w = (Wish){ atoi(p[0]), new_id(), g_strdup(p[1]), g_strdup(p[2]), false };
                g_ptr_array_add(wishes, w);
                if (again) { g_source_remove(again); again = 0; }
                go();
            }
        }
        g_strfreev(p);
        return;
    }
    if (!strcmp(line, "push-drop")) { drop_some(rest, NULL); return; }
    if (!strcmp(line, "push-drop-host")) { drop_some(NULL, rest); return; }
    if (!strcmp(line, "push-drop-all")) { drop_some(NULL, NULL); return; }
    if (!strcmp(line, "push-took")) {
        char *id = strchr(rest, ' ');
        if (!id || *rest == '-') return;
        *id++ = 0;
        if (is_ntfy()) { g_free(last); last = g_strdup(id); save(); }
        else send_text("{\"messageType\":\"ack\",\"updates\":[{\"channelID\":\"%s\",\"version\":\"%s\",\"code\":100}]}", rest, id);
        return;
    }
    if (!strcmp(line, "push-note")) { note(rest); return; }
    if (!strcmp(line, "quit")) g_main_loop_quit(loop);
}

static void on_command(GObject *o, GAsyncResult *r, gpointer u) {
    (void)o; (void)u;
    char *line = g_data_input_stream_read_line_finish(in, r, NULL, NULL);
    // The browser is gone.
    if (!line) { g_main_loop_quit(loop); return; }
    run(line);
    g_free(line);
    g_data_input_stream_read_line_async(in, G_PRIORITY_DEFAULT, NULL, on_command, NULL);
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    if (!strcmp(argv[1], "spell")) return spell_main();
    if (!strcmp(argv[1], "where")) return where_main();
    char *path = g_build_filename(argv[1], "s", NULL);
    GSocketAddress *at = g_unix_socket_address_new(path);
    GSocketClient *c = g_socket_client_new();
    GSocketConnection *link = g_socket_client_connect(c, G_SOCKET_CONNECTABLE(at), NULL, NULL);
    if (!link) return 1;
    out = g_io_stream_get_output_stream(G_IO_STREAM(link));
    in = g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(link)));
    g_data_input_stream_set_newline_type(in, G_DATA_STREAM_NEWLINE_TYPE_LF);
    channels = g_ptr_array_new_with_free_func(free_channel);
    wishes = g_ptr_array_new_with_free_func(free_wish);
    shown = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    tags = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    loop = g_main_loop_new(NULL, FALSE);
    g_data_input_stream_read_line_async(in, G_PRIORITY_DEFAULT, NULL, on_command, NULL);
    g_main_loop_run(loop);
    if (wire && soup_websocket_connection_get_state(wire) == SOUP_WEBSOCKET_STATE_OPEN) soup_websocket_connection_close(wire, 1000, NULL);
    return 0;
}
