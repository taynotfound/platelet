// See hybrid.h. The handshake is Noise_KNpsk0_P256_AESGCM_SHA256: we are known by the key in the code, the phone
// by knowing the secret in the code and the number it has sent over Bluetooth, which only reaches those near by.
#include "hybrid.h"
#include "cbor.h"
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/params.h>
#include <openssl/rand.h>
#include <string.h>

struct Hybrid {
    EVP_PKEY *own, *once;             // the key in the code, and the one of this handshake
    uint8_t secret[16], heard[16];
    uint8_t chain[32], hash[32], key[32], to[32], from[32];
    uint32_t sealed, opened;
};

static void die(void) { g_error("OpenSSL cannot do what every OpenSSL can"); }

// HKDF with SHA-256 (RFC 5869). OpenSSL's own turns down an empty key, which this handshake has at its end.
static void hkdf(const uint8_t *ikm, size_t in, const uint8_t *salt, size_t sn, const uint8_t *info, size_t fn, uint8_t *out, size_t n) {
    static const uint8_t zeros[32];
    uint8_t prk[32], block[32 + 16 + 1];
    unsigned len = 32;
    if (!HMAC(EVP_sha256(), sn ? salt : zeros, sn ? (int)sn : 32, ikm, in, prk, &len) || fn > 16) die();
    for (size_t at = 0, had = 0; at < n; at += 32, had = 32) {
        uint8_t t[32];
        if (fn) memcpy(block + had, info, fn);
        block[had + fn] = (uint8_t)(at / 32 + 1);
        if (!HMAC(EVP_sha256(), prk, 32, block, had + fn + 1, t, &len)) die();
        memcpy(out + at, t, MIN(n - at, 32));
        memcpy(block, t, 32);
        OPENSSL_cleanse(t, 32);
    }
    OPENSSL_cleanse(prk, sizeof prk);
    OPENSSL_cleanse(block, sizeof block);
}

enum { FOR_ADVERT = 1, FOR_TUNNEL = 2, FOR_HANDSHAKE = 3 };
static void derive(const Hybrid *h, const uint8_t *salt, size_t sn, uint8_t what, uint8_t *out, size_t n) {
    uint8_t info[4] = { what, 0, 0, 0 };
    hkdf(h->secret, 16, salt, sn, info, 4, out, n);
}

static void point_of(EVP_PKEY *k, uint8_t out[65]) {
    size_t n = 0;
    EVP_PKEY_set_utf8_string_param(k, OSSL_PKEY_PARAM_EC_POINT_CONVERSION_FORMAT, "uncompressed");
    if (!EVP_PKEY_get_octet_string_param(k, OSSL_PKEY_PARAM_ENCODED_PUBLIC_KEY, out, 65, &n) || n != 65) die();
}

Hybrid *hybrid_new(void) {
    Hybrid *h = g_new0(Hybrid, 1);
    h->own = EVP_EC_gen("P-256");
    if (!h->own || RAND_bytes(h->secret, 16) != 1) die();
    return h;
}

void hybrid_free(Hybrid *h) {
    EVP_PKEY_free(h->own);
    EVP_PKEY_free(h->once);
    OPENSSL_cleanse(h, sizeof *h);
    g_free(h);
}

char *hybrid_digits(const Hybrid *h, bool make, gint64 now) {
    uint8_t p[65];
    point_of(h->own, p);
    p[0] = 2 | (p[64] & 1);
    GByteArray *b = g_byte_array_new();
    put_map(b, 6);
    put_int(b, 0); put_bytes(b, p, 33);
    put_int(b, 1); put_bytes(b, h->secret, 16);
    put_int(b, 2); put_int(b, 2);          // how many servers we know by number
    put_int(b, 3); put_int(b, now);
    put_int(b, 4); put_bool(b, false);     // we do not keep phones for the next time
    put_int(b, 5); put_text(b, make ? "mc" : "ga");
    // Seven bytes at a time become 17 digits, which a QR code takes less room for than for the bytes.
    static const int WIDTH[8] = { 0, 3, 5, 8, 10, 13, 15, 17 };
    GString *s = g_string_new(NULL);
    for (guint at = 0; at < b->len; at += 7) {
        guint n = MIN(7, b->len - at);
        guint64 v = 0;
        for (guint i = n; i--;) v = v << 8 | b->data[at + i];
        g_string_append_printf(s, "%0*" G_GUINT64_FORMAT, WIDTH[n], v);
    }
    g_byte_array_unref(b);
    return g_string_free(s, FALSE);
}

bool hybrid_heard(Hybrid *h, const uint8_t advert[20]) {
    uint8_t keys[64], mac[32], plain[32];
    unsigned mn = 32;
    int n = 0;
    derive(h, NULL, 0, FOR_ADVERT, keys, 64);
    HMAC(EVP_sha256(), keys + 32, 32, advert, 16, mac, &mn);
    bool ok = !CRYPTO_memcmp(mac, advert + 16, 4);
    if (ok) {
        EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
        ok = EVP_DecryptInit_ex(c, EVP_aes_256_ecb(), NULL, keys, NULL) > 0 && EVP_CIPHER_CTX_set_padding(c, 0) > 0 && EVP_DecryptUpdate(c, plain, &n, advert, 16) > 0 && n == 16 && !plain[0];
        EVP_CIPHER_CTX_free(c);
    }
    // A server of the first kind is known by name, or not at all.
    char *host = ok ? hybrid_domain((unsigned)plain[14] | (unsigned)plain[15] << 8) : NULL;
    ok = host != NULL;
    g_free(host);
    if (ok) memcpy(h->heard, plain, 16);
    OPENSSL_cleanse(keys, sizeof keys);
    return ok;
}

char *hybrid_domain(unsigned number) {
    static const char *const KNOWN[] = { "cable.ua5v.com", "cable.auth.com" };
    if (number < 256) return number < G_N_ELEMENTS(KNOWN) ? g_strdup(KNOWN[number]) : NULL;
    if (number > 0xffff) return NULL;
    uint8_t text[31] = "caBLEv2 tunnel server domain", sum[32];
    unsigned n = 32;
    text[28] = (uint8_t)number; text[29] = (uint8_t)(number >> 8); text[30] = 0;
    EVP_Digest(text, 31, sum, &n, EVP_sha256(), NULL);
    guint64 v = 0;
    for (int i = 7; i >= 0; i--) v = v << 8 | sum[i];
    static const char *const ENDS[] = { "com", "org", "net", "info" };
    const char *end = ENDS[v & 3];
    GString *s = g_string_new("cable.");
    for (v >>= 2; v; v >>= 5) g_string_append_c(s, "abcdefghijklmnopqrstuvwxyz234567"[v & 31]);
    g_string_append_printf(s, ".%s", end);
    return g_string_free(s, FALSE);
}

char *hybrid_host(const Hybrid *h) { return hybrid_domain((unsigned)h->heard[14] | (unsigned)h->heard[15] << 8); }

char *hybrid_path(const Hybrid *h) {
    uint8_t id[16];
    derive(h, NULL, 0, FOR_TUNNEL, id, 16);
    GString *s = g_string_new("/cable/connect/");
    for (int i = 11; i < 14; i++) g_string_append_printf(s, "%02x", h->heard[i]);
    g_string_append_c(s, '/');
    for (int i = 0; i < 16; i++) g_string_append_printf(s, "%02x", id[i]);
    return g_string_free(s, FALSE);
}

static void mix_hash(Hybrid *h, const uint8_t *d, size_t n) {
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    unsigned out = 32;
    if (EVP_DigestInit_ex(c, EVP_sha256(), NULL) <= 0 || EVP_DigestUpdate(c, h->hash, 32) <= 0 || EVP_DigestUpdate(c, d, n) <= 0 || EVP_DigestFinal_ex(c, h->hash, &out) <= 0) die();
    EVP_MD_CTX_free(c);
}

static void mix_key(Hybrid *h, const uint8_t *d, size_t n) {
    uint8_t out[64];
    hkdf(d, n, h->chain, 32, NULL, 0, out, 64);
    memcpy(h->chain, out, 32);
    memcpy(h->key, out + 32, 32);
    OPENSSL_cleanse(out, sizeof out);
}

static bool shared(EVP_PKEY *ours, const uint8_t point[65], uint8_t out[32]) {
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    OSSL_PARAM p[] = { OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, "P-256", 0), OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, (void *)point, 65), OSSL_PARAM_construct_end() };
    EVP_PKEY *theirs = NULL;
    size_t n = 32;
    // That the point is on the curve is checked on the way in.
    bool ok = point[0] == 4 && EVP_PKEY_fromdata_init(c) > 0 && EVP_PKEY_fromdata(c, &theirs, EVP_PKEY_PUBLIC_KEY, p) > 0;
    EVP_PKEY_CTX_free(c);
    c = ok ? EVP_PKEY_CTX_new(ours, NULL) : NULL;
    ok = ok && EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_derive_set_peer(c, theirs) > 0 && EVP_PKEY_derive(c, out, &n) > 0 && n == 32;
    EVP_PKEY_CTX_free(c);
    EVP_PKEY_free(theirs);
    return ok;
}

// AES-256-GCM. The tag stands behind the text. For opening, `n` includes it.
static GByteArray *gcm(bool seal, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *more, int mn, const uint8_t *d, gsize n) {
    if (!seal && n < 16) return NULL;
    gsize text = seal ? n : n - 16;
    GByteArray *out = g_byte_array_sized_new((guint)text + 16);
    g_byte_array_set_size(out, (guint)text + 16);
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int k = 0, tail = 0;
    bool ok = EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, key, nonce, seal) > 0 && (!mn || EVP_CipherUpdate(c, NULL, &k, more, mn) > 0);
    k = 0;
    if (ok && text) ok = EVP_CipherUpdate(c, out->data, &k, d, (int)text) > 0;
    if (ok && !seal) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, (void *)(d + text)) > 0;
    ok = ok && EVP_CipherFinal_ex(c, out->data + k, &tail) > 0;
    if (ok && seal) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, 16, out->data + text) > 0;
    EVP_CIPHER_CTX_free(c);
    if (!ok) { g_byte_array_unref(out); return NULL; }
    if (!seal) g_byte_array_set_size(out, (guint)text);
    return out;
}

GByteArray *hybrid_hello(Hybrid *h) {
    static const uint8_t NONE[12];
    uint8_t p[65], psk[32], out[96];
    memset(h->chain, 0, 32);
    memcpy(h->chain, "Noise_KNpsk0_P256_AESGCM_SHA256", 31);
    memcpy(h->hash, h->chain, 32);
    mix_hash(h, (const uint8_t *)"\1", 1);
    point_of(h->own, p);
    mix_hash(h, p, 65);
    derive(h, h->heard, 16, FOR_HANDSHAKE, psk, 32);
    hkdf(psk, 32, h->chain, 32, NULL, 0, out, 96);
    memcpy(h->chain, out, 32);
    mix_hash(h, out + 32, 32);
    memcpy(h->key, out + 64, 32);
    EVP_PKEY_free(h->once);
    h->once = EVP_EC_gen("P-256");
    if (!h->once) die();
    point_of(h->once, p);
    mix_hash(h, p, 65);
    mix_key(h, p, 65);
    GByteArray *empty = gcm(true, h->key, NONE, h->hash, 32, NULL, 0), *b = g_byte_array_new();
    if (!empty) die();
    mix_hash(h, empty->data, empty->len);
    g_byte_array_append(b, p, 65);
    g_byte_array_append(b, empty->data, empty->len);
    g_byte_array_unref(empty);
    OPENSSL_cleanse(psk, sizeof psk);
    OPENSSL_cleanse(out, sizeof out);
    return b;
}

bool hybrid_answer(Hybrid *h, const uint8_t *d, gsize n) {
    static const uint8_t NONE[12];
    uint8_t ee[32], se[32];
    if (n != 65 + 16 || !h->once || !shared(h->once, d, ee) || !shared(h->own, d, se)) return false;
    mix_hash(h, d, 65);
    mix_key(h, d, 65);
    mix_key(h, ee, 32);
    mix_key(h, se, 32);
    OPENSSL_cleanse(ee, 32); OPENSSL_cleanse(se, 32);
    GByteArray *empty = gcm(false, h->key, NONE, h->hash, 32, d + 65, 16);
    if (!empty) return false;
    g_byte_array_unref(empty);
    uint8_t out[64];
    hkdf((const uint8_t *)"", 0, h->chain, 32, NULL, 0, out, 64);
    memcpy(h->to, out, 32);
    memcpy(h->from, out + 32, 32);
    OPENSSL_cleanse(out, sizeof out);
    h->sealed = h->opened = 0;
    return true;
}

static void nonce_of(uint32_t count, uint8_t out[12]) {
    memset(out, 0, 12);
    for (int i = 0; i < 4; i++) out[8 + i] = (uint8_t)(count >> (24 - 8 * i));
}

GByteArray *hybrid_seal(Hybrid *h, const uint8_t *d, gsize n) {
    // Filled up to a multiple of 32, and the last byte says how much was filled in.
    gsize whole = (n + 32) / 32 * 32;
    uint8_t *text = g_malloc0(whole), nonce[12];
    if (n) memcpy(text, d, n);
    text[whole - 1] = (uint8_t)(whole - n - 1);
    nonce_of(h->sealed++, nonce);
    GByteArray *b = gcm(true, h->to, nonce, NULL, 0, text, whole);
    OPENSSL_cleanse(text, whole);
    g_free(text);
    return b;
}

GByteArray *hybrid_open(Hybrid *h, const uint8_t *d, gsize n) {
    uint8_t nonce[12];
    if (n > 1 << 20 || h->opened >= 1 << 24) return NULL;
    nonce_of(h->opened, nonce);
    GByteArray *b = gcm(false, h->from, nonce, NULL, 0, d, n);
    if (!b) return NULL;
    h->opened++;
    if (!b->len || b->data[b->len - 1] + 1u > b->len) { g_byte_array_unref(b); return NULL; }
    g_byte_array_set_size(b, b->len - b->data[b->len - 1] - 1);
    return b;
}

GByteArray *hybrid_info(const uint8_t *d, gsize n) {
    // The standard has a plain map here. Phones in use put filling behind it, and its length in two bytes or one.
    gsize ends[3] = { n, 0, 0 };
    if (n >= 2 && n - 2 >= (gsize)(d[n - 2] | d[n - 1] << 8)) ends[1] = n - 2 - (gsize)(d[n - 2] | d[n - 1] << 8);
    if (n >= 1 && n - 1 >= d[n - 1]) ends[2] = n - 1 - d[n - 1];
    for (int i = 0; i < 3; i++) {
        Cbor m = { 0 };
        if (!ends[i] || !cbor_whole(d, ends[i], &m)) continue;
        Cbor info = cbor_bytes(cbor_get(m, 1));
        if (!info.n) continue;
        GByteArray *b = g_byte_array_new();
        g_byte_array_append(b, info.at, (guint)info.n);
        return b;
    }
    return NULL;
}
