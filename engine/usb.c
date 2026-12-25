// See usb.h, and part 11.2 of the CTAP standard.
#include "usb.h"
#include "devices.h"
#include <errno.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

enum { MSG = 0x03, START = 0x06, CBOR = 0x10, CANCEL = 0x11, ALIVE = 0x3b, ERROR = 0x3f, BUSY = 0x06, MOST = 7609, WIDEST = 1024 };

typedef struct { Link link; int fd, stop; size_t in, out; uint8_t channel[4]; } Usb;

// Waits until the key can be read (or written). Gives 1, 0 when the time is up, or why there is no point.
static int ready(Usb *u, bool write, int ms, bool heed) {
    struct pollfd p[2] = { { u->fd, write ? POLLOUT : POLLIN, 0 }, { u->stop, POLLIN, 0 } };
    int n = poll(p, heed ? 2 : 1, ms);
    if (n < 0) return errno == EINTR ? 0 : LINK_GONE;
    if (heed && p[1].revents) return LINK_STOPPED;
    if (p[0].revents & (write ? POLLOUT : POLLIN)) return 1;
    return p[0].revents ? LINK_GONE : 0;
}

static int put(Usb *u, const uint8_t *head, size_t hn, const uint8_t *data, size_t n) {
    uint8_t report[WIDEST + 1] = { 0 };
    memcpy(report + 1, u->channel, 4);
    memcpy(report + 5, head, hn);
    if (n) memcpy(report + 5 + hn, data, n);
    int got = ready(u, true, 2000, false);
    if (got == 1) got = write(u->fd, report, u->out + 1) == (ssize_t)u->out + 1 ? 1 : LINK_GONE;
    OPENSSL_cleanse(report, sizeof report);
    return got == 1 ? 0 : LINK_GONE;
}

static int send_all(Usb *u, uint8_t what, const uint8_t *data, size_t n) {
    uint8_t head[3] = { what | 0x80, (uint8_t)(n >> 8), (uint8_t)n };
    size_t now = MIN(n, u->out - 7);
    if (n > MOST || n > u->out - 7 + 128 * (u->out - 5)) return LINK_GONE;
    int got = put(u, head, 3, data, now);
    for (uint8_t seq = 0; !got && now < n; seq++) {
        size_t some = MIN(n - now, u->out - 5);
        got = put(u, &seq, 1, data + now, some);
        now += some;
    }
    return got;
}

// Reads one report that is meant for us. Others share the key: theirs are passed over.
static int next(Usb *u, uint8_t *report, int ms, bool heed) {
    gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (true) {
        gint64 left = (end - g_get_monotonic_time()) / 1000;
        if (left < 0) return 0;
        int got = ready(u, false, (int)left, heed);
        if (got <= 0) { if (got) return got; continue; }
        ssize_t n = read(u->fd, report, u->in);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0) return LINK_GONE;
        if ((size_t)n == u->in && !memcmp(report, u->channel, 4)) return 1;
    }
}

// Sends a message and waits for the whole answer. `what` becomes what the key answered with.
static int talk(Usb *u, uint8_t *what, const uint8_t *data, size_t n, GByteArray *out, bool heed) {
    uint8_t sent = *what, report[WIDEST];
    int got = send_all(u, sent, data, n);
    if (got) return got;
    size_t want = 0;
    bool begun = false, off = false;
    uint8_t seq = 0;
    g_byte_array_set_size(out, 0);
    while (true) {
        // A key that is busy says so ten times a second. After the last word to it, it gets one second.
        got = next(u, report, off ? 1000 : begun ? 2000 : 10000, heed && !off);
        if (got == LINK_STOPPED) {
            uint8_t head[3] = { CANCEL | 0x80, 0, 0 };
            if (sent != CBOR || put(u, head, 3, NULL, 0)) return LINK_STOPPED;
            off = true;
            continue;
        }
        if (got <= 0) return off ? LINK_STOPPED : LINK_GONE;
        if (report[4] & 0x80) {
            uint8_t kind = report[4] & 0x7f;
            size_t size = (size_t)report[5] << 8 | report[6];
            if (kind == ALIVE) { if (size && report[7] == 2 && !off) u->link.touch(u->link.u); continue; }
            if (begun || size > MOST || (kind != sent && kind != ERROR)) { *what = ERROR; g_byte_array_set_size(out, 0); return off ? LINK_STOPPED : 0; }
            begun = true;
            want = size;
            *what = kind;
            g_byte_array_append(out, report + 7, (guint)MIN(want, u->in - 7));
        } else {
            if (!begun) continue; // the rest of something older
            if (report[4] != seq++) { *what = ERROR; g_byte_array_set_size(out, 0); return off ? LINK_STOPPED : 0; }
            g_byte_array_append(out, report + 5, (guint)MIN(want - out->len, u->in - 5));
        }
        OPENSSL_cleanse(report, sizeof report);
        if (out->len >= want) return off ? LINK_STOPPED : 0;
    }
}

static int usb_send(Link *l, bool cbor, const GByteArray *in, GByteArray *out) {
    Usb *u = (Usb *)l;
    for (int i = 0; i < 25; i++) {
        uint8_t what = cbor ? CBOR : MSG;
        int got = talk(u, &what, in->data, in->len, out, true);
        if (got) return got;
        if (what != ERROR) return 0;
        // Another program is using the key. It gets five seconds to finish.
        if (out->len < 1 || out->data[0] != BUSY) break;
        got = ready(u, false, 200, true);
        if (got < 0) return got;
        if (got) g_usleep(200000);
    }
    g_byte_array_set_size(out, 0);
    return 0;
}

int usb_start(Link *l) {
    Usb *u = (Usb *)l;
    GByteArray *out = g_byte_array_new();
    uint8_t ours[8];
    int got = 0;
    bool found = false;
    memset(u->channel, 0xff, 4);
    if (RAND_bytes(ours, 8) != 1) got = LINK_GONE;
    // All programs start on the same channel, so an answer may be to somebody else.
    if (!got) got = send_all(u, START, ours, 8);
    gint64 end = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    uint8_t report[WIDEST];
    while (!got && !found && g_get_monotonic_time() < end) {
        got = next(u, report, 3000, true);
        if (got <= 0) { if (!got) break; g_byte_array_unref(out); return got; }
        got = 0;
        if (report[4] == (START | 0x80) && report[5] == 0 && report[6] >= 17 && !memcmp(report + 7, ours, 8)) {
            memcpy(u->channel, report + 15, 4);
            l->cbor = report[23] & 4;
            l->u2f = !(report[23] & 8);
            found = true;
        }
    }
    g_byte_array_unref(out);
    return got ? got : found && (l->cbor || l->u2f) ? LINK_OK : LINK_GONE;
}

Link *usb_link(int fd, size_t in, size_t out, int stop) {
    Usb *u = g_new0(Usb, 1);
    u->fd = fd; u->stop = stop;
    u->in = CLAMP(in, 32, WIDEST); u->out = CLAMP(out, 32, WIDEST);
    u->link.send = usb_send;
    return &u->link;
}

void usb_free(Link *l) { close(((Usb *)l)->fd); g_free(l); }

bool device_is_key(const uint8_t *d, size_t n, size_t *in, size_t *out) {
    uint32_t page = 0, usage = 0, size = 0, count = 0;
    bool ours = false;
    *in = *out = 64;
    for (size_t i = 0; i < n;) {
        uint8_t head = d[i++];
        if (head == 0xfe) { if (n - i < 2) break; size_t skip = 2 + (size_t)d[i]; if (skip > n - i) break; i += skip; continue; }
        size_t len = (head & 3) == 3 ? 4 : head & 3;
        if (len > n - i) break;
        uint32_t v = 0;
        for (size_t j = 0; j < len; j++) v |= (uint32_t)d[i + j] << 8 * j;
        i += len;
        switch (head & 0xfc) {
            case 0x04: page = v; break;
            case 0x08: usage = v; break;
            case 0x74: size = v; break;
            case 0x94: count = v; break;
            case 0xa0: if (page == 0xf1d0 && usage == 1) ours = true; break;
            case 0x80: case 0x90:
                if (ours && size == 8 && count >= 32 && count <= WIDEST) *((head & 0xfc) == 0x80 ? in : out) = count;
                break;
        }
    }
    return ours;
}
