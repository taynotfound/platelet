// See phone.h, and part 11.5 of the CTAP standard, "hybrid transports".
#include "phone.h"
#include "devices.h"
#include "hybrid.h"
#include "qr.h"
#include "way.h"
#include <string.h>

enum { MOST = 1 << 20 };
enum { SHUTDOWN = 0, CTAP = 1 };

typedef struct { Link link; GAsyncQueue *in; bool gone; } Phone;

static PhoneTalk talk;
static Hybrid *hybrid;
static SoupWebsocketConnection *tunnel;
static enum { LOOKING, CONNECTING, GREETING, INFO, OPEN, OVER } stage;
static char *host;
static Phone phone;
static guint timer;

static void fail(const char *why) {
    if (stage == OVER) return;
    bool open = stage == OPEN;
    stage = OVER;
    devices_deaf();
    if (timer) { g_source_remove(timer); timer = 0; }
    // While the phone is asked something, whoever asks hears it first.
    if (open) { g_async_queue_push(phone.in, g_bytes_new(NULL, 0)); return; }
    char *line = g_strdup_printf("fail %s", why);
    talk.say(line);
    g_free(line);
}

static gboolean on_out(gpointer u) {
    GByteArray *b = u;
    if (tunnel && soup_websocket_connection_get_state(tunnel) == SOUP_WEBSOCKET_STATE_OPEN) soup_websocket_connection_send_binary(tunnel, b->data, b->len);
    g_byte_array_unref(b);
    return G_SOURCE_REMOVE;
}

static GByteArray *framed(uint8_t type, const uint8_t *d, gsize n) {
    GByteArray *b = g_byte_array_new();
    g_byte_array_append(b, &type, 1);
    if (n) g_byte_array_append(b, d, (guint)n);
    GByteArray *sealed = hybrid_seal(hybrid, b->data, b->len);
    g_byte_array_unref(b);
    return sealed;
}

// Runs in the thread that asks; from OPEN on nobody else touches `hybrid`.
static int phone_send(Link *l, bool cbor, const GByteArray *in, GByteArray *out) {
    Phone *p = (Phone *)l;
    g_byte_array_set_size(out, 0);
    if (!cbor || p->gone || in->len > MOST) return LINK_GONE;
    GByteArray *sealed = framed(CTAP, in->data, in->len);
    if (!sealed) return LINK_GONE;
    g_idle_add(on_out, sealed);
    while (true) {
        // How long somebody takes with a phone is up to them; the request itself ends some time.
        GBytes *got = g_async_queue_pop(p->in);
        gsize n;
        const uint8_t *d = g_bytes_get_data(got, &n);
        GByteArray *plain = n ? hybrid_open(hybrid, d, n) : NULL;
        g_bytes_unref(got);
        if (!plain || !plain->len) { if (plain) g_byte_array_unref(plain); p->gone = true; return LINK_GONE; }
        uint8_t type = plain->data[0];
        if (type == CTAP) g_byte_array_append(out, plain->data + 1, plain->len - 1);
        g_byte_array_unref(plain);
        // The rest is news about the phone that we have no use for, such as how to reach it without a code.
        if (type == CTAP) return LINK_OK;
        if (type == SHUTDOWN) { p->gone = true; return LINK_GONE; }
    }
}

static void on_message(SoupWebsocketConnection *c, SoupWebsocketDataType type, GBytes *message, gpointer u) {
    (void)c; (void)u;
    gsize n;
    const uint8_t *d = g_bytes_get_data(message, &n);
    if (type != SOUP_WEBSOCKET_DATA_BINARY || !n) { fail("The phone said something that makes no sense."); return; }
    if (stage == GREETING) {
        if (hybrid_answer(hybrid, d, n)) stage = INFO;
        else fail("What answered is not the phone that has read the code.");
    } else if (stage == INFO) {
        GByteArray *plain = hybrid_open(hybrid, d, n), *info = plain ? hybrid_info(plain->data, plain->len) : NULL;
        if (plain) g_byte_array_unref(plain);
        if (!info) { fail("The phone said something that makes no sense."); return; }
        if (timer) { g_source_remove(timer); timer = 0; }
        stage = OPEN;
        phone.link = (Link){ .send = phone_send, .cbor = true, .phone = true, .info = info };
        phone.in = g_async_queue_new();
        talk.open(&phone.link);
    } else if (stage == OPEN) g_async_queue_push(phone.in, g_bytes_ref(message));
}

static void on_closed(SoupWebsocketConnection *c, gpointer u) { (void)c; (void)u; fail("The connection to the phone was lost."); }

static gboolean on_late(gpointer u) { (void)u; timer = 0; fail("The phone did not answer."); return G_SOURCE_REMOVE; }

static void on_connected(GObject *from, GAsyncResult *result, gpointer u) {
    (void)u;
    tunnel = soup_session_websocket_connect_finish(SOUP_SESSION(from), result, NULL);
    const char *way = tunnel ? soup_websocket_connection_get_protocol(tunnel) : NULL;
    if (stage != CONNECTING) return;
    if (g_strcmp0(way, "fido.cable")) {
        char *why = g_strdup_printf("The way to the phone through %s did not open.", host);
        fail(why);
        g_free(why);
        return;
    }
    soup_websocket_connection_set_max_incoming_payload_size(tunnel, MOST);
    g_signal_connect(tunnel, "message", G_CALLBACK(on_message), NULL);
    g_signal_connect(tunnel, "closed", G_CALLBACK(on_closed), NULL);
    stage = GREETING;
    on_out(hybrid_hello(hybrid));
}

static void on_heard(const uint8_t advert[20], void *u) {
    (void)u;
    // The air is full of messages. Only one made with the secret in our code counts.
    if (stage != LOOKING || !hybrid_heard(hybrid, advert)) return;
    stage = CONNECTING;
    devices_deaf();
    host = hybrid_host(hybrid);
    char *line = g_strdup_printf("near %s", host), *path = hybrid_path(hybrid), *server = devices_server(host), *url = g_strconcat(server, path, NULL);
    talk.say(line);
    static char *ways[] = { "fido.cable", NULL };
    // The same way out as everything else: through the reader's proxy, or with encrypted DNS.
    SoupSession *http = new_session(20, "Platelet/0.1");
    SoupMessage *m = soup_message_new("GET", url);
    if (m) {
        soup_session_websocket_connect_async(http, m, NULL, ways, G_PRIORITY_DEFAULT, NULL, on_connected, NULL);
        g_object_unref(m);
        timer = g_timeout_add_seconds(40, on_late, NULL);
    } else fail("The phone named a server that cannot be.");
    g_free(line); g_free(path); g_free(server); g_free(url);
}

void phone_start(bool make, const PhoneTalk *t) {
    talk = *t;
    hybrid = hybrid_new();
    const char *why = devices_listen(on_heard, NULL);
    if (why) { fail(why); return; }
    char *digits = hybrid_digits(hybrid, make, g_get_real_time() / G_USEC_PER_SEC);
    bool cells[QR_WIDEST * QR_WIDEST];
    int n = qr_draw("FIDO:/", digits, cells);
    g_free(digits);
    if (!n) { fail("The code could not be drawn."); return; }
    GString *line = g_string_new(NULL);
    g_string_printf(line, "qr %d ", n);
    for (int i = 0; i < n * n; i++) g_string_append_c(line, cells[i] ? '1' : '0');
    talk.say(line->str);
    g_string_free(line, TRUE);
}

void phone_drop(void) { g_async_queue_push(phone.in, g_bytes_new(NULL, 0)); }

bool phone_end(void) {
    if (stage != OPEN || !tunnel) return false;
    stage = OVER;
    GByteArray *b = framed(SHUTDOWN, NULL, 0);
    if (b) on_out(b);
    soup_websocket_connection_close(tunnel, SOUP_WEBSOCKET_CLOSE_NORMAL, NULL);
    return true;
}
