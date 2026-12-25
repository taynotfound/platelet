// Checks hybrid.c and qr.c against published values, and feeds them nonsense for the seconds given. Built with
// AddressSanitizer, see run.sh.
#include "../../hybrid.c"
#include "../../qr.c"
#include <stdio.h>
#include <time.h>

static int bad;
static void check(const char *what, bool ok) { if (!ok) { printf("FAILED %s\n", what); bad = 1; } }

// The other side of the sealing, so that nonsense gets past the seal.
static GByteArray *from_phone(Hybrid *h, const uint8_t *d, gsize n) {
    uint8_t nonce[12];
    nonce_of(h->opened, nonce);
    return gcm(true, h->from, nonce, NULL, 0, d, n);
}

static bool finders(const bool *c, int n) {
    for (int i = 0; i < 7; i++) if (!c[i] || !c[n - 1 - i] || !c[(n - 1) * n + i] || !c[i * n] || !c[i * n + n - 1]) return false;
    return true;
}

int main(int argc, char **argv) {
    double secs = argc > 1 ? atof(argv[1]) : 2;
    // From Chromium's v2_handshake_unittest.cc: the server number 266, and three bytes as digits.
    char *s = hybrid_domain(266);
    check("a server's name", !strcmp(s, "cable.wufkweyy3uaxb.com"));
    g_free(s);
    check("numbers without a server", !hybrid_domain(2) && !hybrid_domain(255) && !hybrid_domain(65536));
    // RFC 5869, the first and the third example.
    uint8_t ikm[22], salt[13], info[10], out[42];
    memset(ikm, 0x0b, 22);
    for (int i = 0; i < 13; i++) salt[i] = (uint8_t)i;
    for (int i = 0; i < 10; i++) info[i] = (uint8_t)(0xf0 + i);
    hkdf(ikm, 22, salt, 13, info, 10, out, 42);
    check("HKDF", !memcmp(out, "\x3c\xb2\x5f\x25\xfa\xac\xd5\x7a\x90\x43\x4f\x64\xd0\x36\x2f\x2a\x2d\x2d\x0a\x90\xcf\x1a\x5a\x4c\x5d\xb0\x2d\x56\xec\xc4\xc5\xbf\x34\x00\x72\x08\xd5\xb8\x87\x18\x58\x65", 42));
    hkdf(ikm, 22, NULL, 0, NULL, 0, out, 42);
    check("HKDF without salt", !memcmp(out, "\x8d\xa4\xe7\x75\xa5\x63\xc1\x8f\x71\x5f\x80\x2a\x06\x3c\x5a\x31\xb8\xa1\x1f\x5c\x5e\xe1\x87\x9e\xc3\x45\x4e\x5f\x3c\x73\x8d\x2d\x9d\x20\x13\x95\xfa\xa4\xb6\x1a\x96\xc8", 42));

    unsigned seed = (unsigned)time(NULL);
    GRand *r = g_rand_new_with_seed(seed);
    Hybrid *h = hybrid_new();
    memset(h->from, 7, 32);
    memset(h->to, 7, 32);
    long runs = 0;
    for (gint64 end = g_get_monotonic_time() + (gint64)(secs * 1e6); g_get_monotonic_time() < end; runs++) {
        static uint8_t d[700];
        gsize n = (gsize)g_rand_int_range(r, 0, runs % 4 ? 120 : 700);
        for (gsize i = 0; i < n; i++) d[i] = (uint8_t)(g_rand_int(r) >> 9);
        // Often something that begins like the real thing.
        if (runs % 2 && n > 6) { d[0] = 0xa1; d[1] = 1; d[2] = 0x58; d[3] = (uint8_t)g_rand_int_range(r, 0, (int)MIN(n, 255)); }
        uint8_t *exact = g_memdup2(d, n);
        GByteArray *i = hybrid_info(exact, n);
        if (i) { check("no more than was there", i->len < n); g_byte_array_unref(i); }
        check("nonsense is not a phone", !hybrid_answer(h, exact, n));
        i = hybrid_open(h, exact, n);
        check("nonsense is not sealed", !i);
        GByteArray *sealed = from_phone(h, exact, n);
        i = hybrid_open(h, sealed->data, sealed->len);
        check("what is filled in", i ? n && i->len == n - 1 - d[n - 1] : !n || d[n - 1] + 1u > n);
        if (i) g_byte_array_unref(i);
        g_byte_array_unref(sealed);
        // To and back: both directions have the same key here, and the counts are made the same.
        sealed = hybrid_seal(h, exact, n);
        h->opened = h->sealed - 1;
        i = hybrid_open(h, sealed->data, sealed->len);
        check("there and back", i && i->len == n && !memcmp(i->data, d, n) && sealed->len % 32 == 16);
        if (i) g_byte_array_unref(i);
        g_byte_array_unref(sealed);
        if (h->sealed > 1 << 20) h->sealed = h->opened = 0;
        g_free(exact);
        if (runs % 50) continue;
        uint8_t *advert = g_malloc(20);
        for (int j = 0; j < 20; j++) advert[j] = (uint8_t)(g_rand_int(r) >> 9);
        check("nonsense in the air", !hybrid_heard(h, advert));
        g_free(advert);
        char digits[330];
        int dn = g_rand_int_range(r, 0, 329);
        for (int j = 0; j < dn; j++) digits[j] = (char)('0' + g_rand_int_range(r, 0, 10));
        digits[dn] = 0;
        bool *cells = g_new0(bool, QR_WIDEST * QR_WIDEST);
        int w = qr_draw(runs % 100 ? "FIDO:/" : "A", digits, cells);
        check("a code of the right size", dn > 241 ? !w || dn <= 249 : w >= 21 && w <= QR_WIDEST && finders(cells, w));
        g_free(cells);
        check("letters it does not have", !qr_draw("fido", digits, NULL));
        if (bad) break;
    }
    hybrid_free(h);
    g_rand_free(r);
    if (bad) printf("the seed was %u\n", seed);
    else printf("ok the way to a phone, %ld made-up messages\n", runs);
    return bad;
}
