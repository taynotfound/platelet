// See ctap.h. Standard: "Client to Authenticator Protocol" 2.2, FIDO Alliance, July 2025.
#include "ctap.h"
#include "cbor.h"
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

enum { MAKE = 1, GET = 2, INFO = 4, PIN = 6, NEXT = 8, CHOOSE = 11 };
enum {
    BAD_ALG = 0x26, DENIED = 0x27, FULL = 0x28, EXCLUDED = 0x19, CALLED_OFF = 0x2d, NONE = 0x2e, LATE = 0x2f, PIN_WRONG = 0x31, PIN_BLOCKED = 0x32,
    PIN_BAD_TOKEN = 0x33, PIN_PAUSE = 0x34, PIN_MISSING = 0x35, PIN_WANTED = 0x36, PIN_RULES = 0x37, LATE_TOUCH = 0x3a, UV_BLOCKED = 0x3c, UV_WRONG = 0x3f,
    MANGLED = 0x100,
};

typedef struct {
    Link *link;
    Talk *talk;
    const Ask *ask;
    GString *out;
    GByteArray *raw;          // the last answer
    bool two_one, uv, pin, pin_able, tokens, always_uv, loose_make, stays, no_pin_token, choose;
    int proto;
    int64_t most_ids, most_id, most_msg, least_pin;
    char *ways;               // usb, nfc and so on, as the key has them
    uint8_t token[32];
    size_t token_n;
    bool ask_uv;              // the key checks the finger within the command itself
} Run;

typedef struct { uint8_t mac[32], aes[32], x[32], y[32]; int proto; } Shared;
typedef struct { GBytes *id, *data, *sig, *user; char *name, *shown; } Found;

char *b64url(const uint8_t *data, gsize n) {
    char *s = g_base64_encode(data, n);
    g_strdelimit(s, "+", '-');
    g_strdelimit(s, "/", '_');
    s[strcspn(s, "=")] = 0;
    return s;
}

uint8_t *b64url_open(const char *s, gsize *n) {
    GString *t = g_string_new(s);
    g_strdelimit(t->str, "-", '+');
    g_strdelimit(t->str, "_", '/');
    while (t->len % 4) g_string_append_c(t, '=');
    uint8_t *out = g_base64_decode(t->str, n);
    g_string_free(t, TRUE);
    return out;
}

static End failed(Run *r, const char *text) {
    g_string_assign(r->out, text);
    return END_FAILED;
}

// Sends one command. Gives the device's status (0 is fine), or a negative number when it is gone or all
// is called off. An answer that is not whole is no answer.
static int call(Run *r, uint8_t what, const GByteArray *body, Cbor *reply) {
    GByteArray *in = g_byte_array_new();
    g_byte_array_append(in, &what, 1);
    if (body) put_raw(in, body->data, body->len);
    g_byte_array_set_size(r->raw, 0);
    int got = r->link->send(r->link, true, in, r->raw);
    OPENSSL_cleanse(in->data, in->len);
    g_byte_array_unref(in);
    if (reply) *reply = (Cbor){ 0 };
    if (got < 0) return got;
    if (!r->raw->len) return MANGLED;
    if (r->raw->data[0]) return r->raw->data[0];
    Cbor all;
    if (r->raw->len > 1 && !cbor_whole(r->raw->data + 1, r->raw->len - 1, &all)) return MANGLED;
    if (reply && r->raw->len > 1) *reply = all;
    return 0;
}

static int64_t number(Cbor map, int64_t key, int64_t otherwise) {
    int64_t v;
    return cbor_int(cbor_get(map, key), &v) && v > 0 ? v : otherwise;
}

static int read_info(Run *r) {
    Cbor m, list, c;
    uint64_t n;
    if (r->link->info) { if (!cbor_whole(r->link->info->data, r->link->info->len, &m)) return MANGLED; }
    else { int got = call(r, INFO, NULL, &m); if (got) return got; }
    if (cbor_open(cbor_get(m, 1), 4, &n, &list)) while (n--) {
        c = cbor_item(list, &list);
        if (cbor_is(c, "FIDO_2_1") || cbor_is(c, "FIDO_2_2") || cbor_is(c, "FIDO_2_3")) r->two_one = true;
        if (!c.n) break;
    }
    Cbor o = cbor_get(m, 4);
    r->uv = cbor_true(cbor_named(o, "uv"));
    r->pin = cbor_true(cbor_named(o, "clientPin"));
    r->pin_able = r->pin || cbor_false(cbor_named(o, "clientPin"));
    r->tokens = cbor_true(cbor_named(o, "pinUvAuthToken"));
    r->always_uv = cbor_true(cbor_named(o, "alwaysUv"));
    r->loose_make = cbor_true(cbor_named(o, "makeCredUvNotRqd"));
    r->no_pin_token = cbor_true(cbor_named(o, "noMcGaPermissionsWithClientPin"));
    r->stays = cbor_true(cbor_named(o, "rk"));
    r->choose = r->two_one;
    r->most_msg = number(m, 5, 1024);
    r->most_ids = number(m, 7, 1);
    r->most_id = number(m, 8, 1023);
    r->least_pin = MIN(number(m, 13, 4), 63);
    // The key's own order says which way of hiding the PIN it likes best; we know the first two.
    if (cbor_open(cbor_get(m, 6), 4, &n, &list)) while (n-- && !r->proto) {
        int64_t v;
        c = cbor_item(list, &list);
        if (!c.n) break;
        if (cbor_int(c, &v) && (v == 1 || v == 2)) r->proto = (int)v;
    }
    if (!r->proto) r->proto = 1;
    GString *ways = g_string_new(NULL);
    if (cbor_open(cbor_get(m, 9), 4, &n, &list)) while (n--) {
        static const char *known[] = { "ble", "hybrid", "internal", "nfc", "smart-card", "usb" };
        c = cbor_item(list, &list);
        if (!c.n) break;
        for (guint i = 0; i < G_N_ELEMENTS(known); i++) if (cbor_is(c, known[i]) && ways->len < 60) g_string_append_printf(ways, "%s%s", ways->len ? "," : "", known[i]);
    }
    if (!ways->len) g_string_assign(ways, r->link->phone ? "hybrid,internal" : "usb");
    r->ways = g_string_free(ways, FALSE);
    return 0;
}

// --- The secret shared with a key, under which a PIN travels.

static void mac(const uint8_t key[32], const uint8_t *data, size_t n, uint8_t out[32]) {
    unsigned size = 32;
    HMAC(EVP_sha256(), key, 32, data, n, out, &size);
}

static bool aes(const Shared *s, bool seal, const uint8_t *in, size_t n, uint8_t *out, size_t *got) {
    uint8_t iv[16] = { 0 };
    size_t skip = 0;
    if (s->proto == 2) {
        if (seal) { if (RAND_bytes(iv, 16) != 1) return false; memcpy(out, iv, 16); out += 16; }
        else { if (n < 16) return false; memcpy(iv, in, 16); in += 16; n -= 16; }
        skip = seal ? 16 : 0;
    }
    if (!n || n % 16) return false;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int a = 0, b = 0;
    bool ok = c && EVP_CipherInit_ex(c, EVP_aes_256_cbc(), NULL, s->aes, iv, seal) && EVP_CIPHER_CTX_set_padding(c, 0)
        && EVP_CipherUpdate(c, out, &a, in, (int)n) && EVP_CipherFinal_ex(c, out + a, &b) && (size_t)(a + b) == n;
    EVP_CIPHER_CTX_free(c);
    *got = n + skip;
    return ok;
}

static EVP_PKEY *point_key(const uint8_t *x, const uint8_t *y) {
    uint8_t point[65] = { 4 };
    memcpy(point + 1, x, 32);
    memcpy(point + 33, y, 32);
    OSSL_PARAM p[] = { OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, (char *)"P-256", 0),
        OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, point, sizeof point), OSSL_PARAM_construct_end() };
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    EVP_PKEY *k = NULL;
    if (!c || EVP_PKEY_fromdata_init(c) <= 0 || EVP_PKEY_fromdata(c, &k, EVP_PKEY_PUBLIC_KEY, p) <= 0) k = NULL;
    EVP_PKEY_CTX_free(c);
    // A point off the curve would leak our side of the secret.
    c = k ? EVP_PKEY_CTX_new(k, NULL) : NULL;
    if (k && (!c || EVP_PKEY_public_check(c) != 1)) { EVP_PKEY_free(k); k = NULL; }
    EVP_PKEY_CTX_free(c);
    return k;
}

static bool hkdf(const uint8_t *z, const char *info, uint8_t out[32]) {
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    uint8_t salt[32] = { 0 };
    size_t n = 32;
    bool ok = c && EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_CTX_set_hkdf_md(c, EVP_sha256()) > 0 && EVP_PKEY_CTX_set1_hkdf_salt(c, salt, 32) > 0
        && EVP_PKEY_CTX_set1_hkdf_key(c, z, 32) > 0 && EVP_PKEY_CTX_add1_hkdf_info(c, (const uint8_t *)info, (int)strlen(info)) > 0 && EVP_PKEY_derive(c, out, &n) > 0;
    EVP_PKEY_CTX_free(c);
    return ok;
}

static void pin_body(GByteArray *b, const Run *r, int pairs, int what) {
    put_map(b, (uint64_t)pairs);
    put_int(b, 1); put_int(b, r->proto);
    put_int(b, 2); put_int(b, what);
}

static void put_cose(GByteArray *b, const uint8_t *x, const uint8_t *y) {
    put_raw(b, "\xa5\x01\x02\x03\x38\x18\x20\x01\x21\x58\x20", 11); put_raw(b, x, 32);
    put_raw(b, "\x22\x58\x20", 3); put_raw(b, y, 32);
}

static int share(Run *r, Shared *s) {
    GByteArray *b = g_byte_array_new();
    Cbor m;
    pin_body(b, r, 2, 2);
    int got = call(r, PIN, b, &m);
    g_byte_array_unref(b);
    if (got) return got;
    Cbor key = cbor_get(m, 1), x = cbor_bytes(cbor_get(key, -2)), y = cbor_bytes(cbor_get(key, -3));
    if (x.n != 32 || y.n != 32 || number(key, 1, 0) != 2 || number(key, -1, 0) != 1) return MANGLED;
    EVP_PKEY *theirs = point_key(x.at, y.at), *ours = EVP_EC_gen("P-256");
    EVP_PKEY_CTX *c = ours ? EVP_PKEY_CTX_new(ours, NULL) : NULL;
    uint8_t z[32], point[65];
    size_t n = 32, pn = 0;
    s->proto = r->proto;
    bool ok = theirs && c && EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_derive_set_peer(c, theirs) > 0 && EVP_PKEY_derive(c, z, &n) > 0 && n == 32
        && EVP_PKEY_get_octet_string_param(ours, OSSL_PKEY_PARAM_PUB_KEY, point, sizeof point, &pn) && pn == 65;
    if (ok && s->proto == 1) { EVP_Digest(z, 32, s->mac, NULL, EVP_sha256(), NULL); memcpy(s->aes, s->mac, 32); }
    else if (ok) ok = hkdf(z, "CTAP2 HMAC key", s->mac) && hkdf(z, "CTAP2 AES key", s->aes);
    if (ok) { memcpy(s->x, point + 1, 32); memcpy(s->y, point + 33, 32); }
    OPENSSL_cleanse(z, sizeof z);
    EVP_PKEY_CTX_free(c);
    EVP_PKEY_free(ours);
    EVP_PKEY_free(theirs);
    return ok ? 0 : MANGLED;
}

static size_t mac_size(const Run *r) { return r->proto == 1 ? 16 : 32; }

// Gets the token that stands for a proven reader: by PIN, or by finger when `pin` is NULL.
static int get_token(Run *r, const char *pin) {
    Shared s;
    int got = share(r, &s), what = pin ? (r->tokens ? 9 : 5) : 6;
    if (got) return got;
    GByteArray *b = g_byte_array_new();
    pin_body(b, r, 3 + (pin ? 1 : 0) + (what == 5 ? 0 : 2), what);
    put_int(b, 3); put_cose(b, s.x, s.y);
    if (pin) {
        uint8_t hash[32], sealed[48];
        size_t n = 0;
        EVP_Digest(pin, strlen(pin), hash, NULL, EVP_sha256(), NULL);
        if (!aes(&s, true, hash, 16, sealed, &n)) got = MANGLED;
        put_int(b, 6); put_bytes(b, sealed, n);
        OPENSSL_cleanse(hash, sizeof hash);
    }
    if (what != 5) {
        put_int(b, 9); put_int(b, r->ask->make ? 3 : 2);
        put_int(b, 10); put_text(b, r->ask->site);
    }
    Cbor m;
    if (!got) got = call(r, PIN, b, &m);
    g_byte_array_unref(b);
    if (!got) {
        Cbor t = cbor_bytes(cbor_get(m, 2));
        uint8_t open[64];
        size_t n = 0, head = s.proto == 2 ? 16 : 0;
        if (t.n < head + 16 || t.n > head + 32 || !aes(&s, false, t.at, t.n, open, &n) || (n != 16 && n != 32)) got = MANGLED;
        else { memcpy(r->token, open, n); r->token_n = n; }
        OPENSSL_cleanse(open, sizeof open);
    }
    OPENSSL_cleanse(&s, sizeof s);
    OPENSSL_cleanse(r->raw->data, r->raw->len);
    return got;
}

static int set_pin(Run *r, const char *pin) {
    Shared s;
    int got = share(r, &s);
    if (got) return got;
    uint8_t plain[64] = { 0 }, sealed[80], proof[32];
    size_t n = 0;
    memcpy(plain, pin, strlen(pin));
    if (!aes(&s, true, plain, sizeof plain, sealed, &n)) got = MANGLED;
    OPENSSL_cleanse(plain, sizeof plain);
    mac(s.mac, sealed, n, proof);
    GByteArray *b = g_byte_array_new();
    pin_body(b, r, 5, 3);
    put_int(b, 3); put_cose(b, s.x, s.y);
    put_int(b, 4); put_bytes(b, proof, mac_size(r));
    put_int(b, 5); put_bytes(b, sealed, n);
    if (!got) got = call(r, PIN, b, NULL);
    g_byte_array_unref(b);
    OPENSSL_cleanse(&s, sizeof s);
    return got;
}

// How many tries are left, by PIN (3) or finger (5).
static int64_t tries(Run *r, int what, int key) {
    GByteArray *b = g_byte_array_new();
    Cbor m;
    int64_t left = -1;
    pin_body(b, r, 2, what);
    int got = call(r, PIN, b, &m);
    g_byte_array_unref(b);
    if (got < 0) return got == LINK_GONE ? -10 : -20;
    if (got || !cbor_int(cbor_get(m, key), &left)) left = -1;
    return left;
}

static End stopped(int got) { return got == LINK_GONE ? END_GONE : END_STOPPED; }

static const char *status_text(int got) {
    switch (got) {
        case BAD_ALG: return "This key cannot make the kind of passkey the site wants.";
        case DENIED: return "The request was declined on the device.";
        case FULL: return "There is no room left on this key. Remove a passkey from it first.";
        case PIN_BLOCKED: return "The PIN of this key is blocked after too many wrong tries. Only a reset helps, and it erases the key.";
        case PIN_PAUSE: return "Too many wrong tries. Unplug the key, plug it in again, and start over.";
        case PIN_RULES: return "This key does not accept that PIN.";
        case MANGLED: return "This key sent something that makes no sense.";
    }
    return NULL;
}

static End status_end(Run *r, int got) {
    if (got < 0) return stopped(got);
    const char *t = status_text(got);
    if (r->link->phone && got == MANGLED) t = "The phone sent something that makes no sense.";
    // Said no there, waited too long, or did not get past the lock of the phone.
    else if (r->link->phone && (got == 0x27 || got == 0x2d || got == 0x2f || (got >= 0x31 && got <= 0x3f))) t = "It was not confirmed on the phone.";
    if (t) return failed(r, t);
    char *s = g_strdup_printf("%s refused, with code %02x.", r->link->phone ? "The phone" : "This key", got);
    End e = failed(r, s);
    g_free(s);
    return e;
}

// Normal form, and the length the standard allows. The caller wipes it.
static char *good_pin(const char *typed, int64_t least) {
    char *p = g_utf8_normalize(typed, -1, G_NORMALIZE_NFC);
    if (p && g_utf8_strlen(p, -1) >= least && strlen(p) <= 63) return p;
    if (p) OPENSSL_cleanse(p, strlen(p));
    g_free(p);
    return NULL;
}

static void wipe(char *s) { if (s) { OPENSSL_cleanse(s, strlen(s)); g_free(s); } }

static void tell(Run *r, const char *line) { r->talk->tell(r->talk->u, line); }

// Has the reader prove who they are, if the site or the key wants that and in the way the key can.
// `must` is set when the key has just refused to go on without.
static End prove(Run *r, bool must) {
    const Ask *a = r->ask;
    r->token_n = 0;
    r->ask_uv = false;
    // A phone always checks its owner by itself.
    if (r->link->phone) { r->ask_uv = a->proof > 0 && r->uv; return END_DONE; }
    bool able = r->uv || r->pin;
    bool want = must || a->proof == 2 || r->always_uv || (a->proof == 1 && able) || (a->make && able && (!r->loose_make || (a->stay && r->stays)));
    if (!want) return END_DONE;
    if (!able) {
        if (!r->pin_able) return failed(r, "This key cannot check who you are, and the site wants that.");
        const char *why = "";
        while (true) {
            char *line = g_strdup_printf("newpin %d%s", (int)r->least_pin, why);
            tell(r, line);
            g_free(line);
            char *typed = r->talk->wait(r->talk->u);
            if (!typed) return END_STOPPED;
            char *pin = good_pin(typed, r->least_pin);
            wipe(typed);
            if (!pin) { why = " length"; continue; }
            tell(r, "work");
            int got = set_pin(r, pin);
            if (!got) { r->pin = true; got = get_token(r, pin); wipe(pin); return got ? status_end(r, got) : END_DONE; }
            wipe(pin);
            if (got != PIN_RULES) return status_end(r, got);
            why = " rules";
        }
    }
    if (r->uv && !r->tokens) { r->ask_uv = true; return END_DONE; }
    if (r->uv) {
        const char *line = "finger";
        while (true) {
            tell(r, line);
            int got = get_token(r, NULL);
            if (!got) return END_DONE;
            if (got < 0) return stopped(got);
            if (got == LATE || got == LATE_TOUCH) continue;
            if (got == UV_WRONG && tries(r, 7, 5) != 0) { line = "finger again"; continue; }
            if (r->pin && !r->no_pin_token) break; // the PIN is the way out when the finger is not known
            return failed(r, got == UV_WRONG || got == UV_BLOCKED ? "This key did not recognise the finger, and now it is blocked." : "This key could not check the finger.");
        }
    }
    if (!r->pin) return failed(r, "This key cannot check who you are, and the site wants that.");
    const char *why = "";
    while (true) {
        int64_t left = tries(r, 1, 3);
        if (left <= -10) return left == -10 ? END_GONE : END_STOPPED;
        if (!left) return status_end(r, PIN_BLOCKED);
        char *line = g_strdup_printf("pin %d%s", (int)MIN(left, 99), why);
        tell(r, line);
        g_free(line);
        char *typed = r->talk->wait(r->talk->u);
        if (!typed) return END_STOPPED;
        // A PIN too short to be right would only cost a try.
        char *pin = good_pin(typed, 4);
        wipe(typed);
        if (!pin) { why = " length"; continue; }
        tell(r, "work");
        int got = get_token(r, pin);
        wipe(pin);
        if (!got) return END_DONE;
        if (got != PIN_WRONG) return status_end(r, got);
        why = " wrong";
    }
}

// Adds what proves the token over `hash`: fields `at` and the one after it.
static void put_proof(Run *r, GByteArray *b, int at, const uint8_t hash[32]) {
    uint8_t full[32];
    unsigned n = 32;
    HMAC(EVP_sha256(), r->token, (int)r->token_n, hash, 32, full, &n);
    put_int(b, at); put_bytes(b, full, mac_size(r));
    put_int(b, at + 1); put_int(b, r->proto);
}

static void put_id(GByteArray *b, GBytes *id) {
    gsize n;
    const void *d = g_bytes_get_data(id, &n);
    put_map(b, 2);
    put_text(b, "id"); put_bytes(b, d, n);
    put_text(b, "type"); put_text(b, "public-key");
}

// Looks, without a touch, for one id of the list that the key has made. Keys take only so many at once.
static int look(Run *r, GBytes **found) {
    static const uint8_t blank[32];
    guint at = 0, count = r->ask->list->len;
    *found = NULL;
    while (at < count) {
        GPtrArray *some = g_ptr_array_new();
        size_t size = 400 + strlen(r->ask->site);
        for (; at < count && some->len < r->most_ids; at++) {
            GBytes *id = r->ask->list->pdata[at];
            size_t n = g_bytes_get_size(id);
            if ((int64_t)n > r->most_id) continue;
            if (some->len && (int64_t)(size + n + 30) > r->most_msg) break;
            size += n + 30;
            g_ptr_array_add(some, id);
        }
        if (!some->len) { g_ptr_array_unref(some); break; }
        GByteArray *b = g_byte_array_new();
        put_map(b, r->token_n ? 6 : 4);
        put_int(b, 1); put_text(b, r->ask->site);
        // Not the page's hash: nobody has touched the key yet, and this must not be of use to anyone.
        put_int(b, 2); put_bytes(b, blank, 32);
        put_int(b, 3); put_list(b, some->len);
        for (guint i = 0; i < some->len; i++) put_id(b, some->pdata[i]);
        put_int(b, 5); put_map(b, 1); put_text(b, "up"); put_bool(b, false);
        if (r->token_n) put_proof(r, b, 6, blank);
        Cbor m;
        int got = call(r, GET, b, &m);
        g_byte_array_unref(b);
        if (!got) {
            Cbor id = cbor_bytes(cbor_named(cbor_get(m, 1), "id"));
            for (guint i = 0; i < some->len && !*found; i++) {
                gsize n;
                const void *d = g_bytes_get_data(some->pdata[i], &n);
                if (some->len == 1 || (id.n == n && !memcmp(d, id.at, n))) *found = some->pdata[i];
            }
        }
        g_ptr_array_unref(some);
        if (got < 0 || got == MANGLED) return got;
        if (*found) return 0;
    }
    return 0;
}

// --- What a site gets.

static GBytes *spki_of(Cbor cose, int64_t alg) {
    EVP_PKEY *k = NULL;
    if (alg == -7) {
        Cbor x = cbor_bytes(cbor_get(cose, -2)), y = cbor_bytes(cbor_get(cose, -3));
        if (x.n == 32 && y.n == 32) k = point_key(x.at, y.at);
    } else if (alg == -8) {
        Cbor x = cbor_bytes(cbor_get(cose, -2));
        if (x.n == 32) k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, x.at, 32);
    } else if (alg == -257) {
        Cbor n = cbor_bytes(cbor_get(cose, -1)), e = cbor_bytes(cbor_get(cose, -2));
        if (n.n >= 256 && n.n <= 1024 && e.n && e.n <= 8) {
            BIGNUM *bn = BN_bin2bn(n.at, (int)n.n, NULL), *be = BN_bin2bn(e.at, (int)e.n, NULL);
            OSSL_PARAM_BLD *build = OSSL_PARAM_BLD_new();
            EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_from_name(NULL, "RSA", NULL);
            OSSL_PARAM *p = build && OSSL_PARAM_BLD_push_BN(build, OSSL_PKEY_PARAM_RSA_N, bn) && OSSL_PARAM_BLD_push_BN(build, OSSL_PKEY_PARAM_RSA_E, be) ? OSSL_PARAM_BLD_to_param(build) : NULL;
            if (!p || !c || EVP_PKEY_fromdata_init(c) <= 0 || EVP_PKEY_fromdata(c, &k, EVP_PKEY_PUBLIC_KEY, p) <= 0) k = NULL;
            OSSL_PARAM_free(p); OSSL_PARAM_BLD_free(build); EVP_PKEY_CTX_free(c); BN_free(bn); BN_free(be);
        }
    }
    uint8_t *der = NULL;
    int n = k ? i2d_PUBKEY(k, &der) : 0;
    EVP_PKEY_free(k);
    if (n <= 0) return NULL;
    GBytes *out = g_bytes_new(der, (gsize)n);
    OPENSSL_free(der);
    return out;
}

static bool for_site(const Ask *a, const uint8_t *data, size_t n, bool proven) {
    uint8_t want[32];
    EVP_Digest(a->site, strlen(a->site), want, NULL, EVP_sha256(), NULL);
    // Touched, and proven where the site insists on it.
    return n >= 37 && !memcmp(data, want, 32) && data[32] & 1 && (!proven || data[32] & 4);
}

// Writes the `made` line from the signed data, and from the key's statement about itself if the site gets that.
static End write_made(Run *r, const char *fmt, const uint8_t *data, size_t n, Cbor statement, bool stay) {
    const Ask *a = r->ask;
    if (!for_site(a, data, n, a->proof == 2) || !(data[32] & 0x40) || n < 55) return status_end(r, MANGLED);
    size_t id = (size_t)data[53] << 8 | data[54];
    if (!id || id > 1023 || id > n - 55) return status_end(r, MANGLED);
    Cbor cose = cbor_item((Cbor){ data + 55 + id, n - 55 - id }, NULL);
    int64_t alg = 0;
    bool wanted = false;
    if (!cbor_int(cbor_get(cose, 3), &alg)) return status_end(r, MANGLED);
    for (int i = 0; i < a->alg_count; i++) wanted |= a->algs[i] == alg;
    GBytes *spki = wanted ? spki_of(cose, alg) : NULL;
    if (!spki) return status_end(r, MANGLED);
    uint8_t *own = g_memdup2(data, n);
    // A site that does not ask for the make of the key does not learn it.
    bool show = a->direct && fmt && statement.n;
    if (!show) memset(own + 37, 0, 16);
    GByteArray *all = g_byte_array_new();
    put_map(all, 3);
    put_text(all, "fmt"); put_text(all, show ? fmt : "none");
    put_text(all, "attStmt"); if (show) put_raw(all, statement.at, statement.n); else put_map(all, 0);
    put_text(all, "authData"); put_bytes(all, own, n);
    gsize sn;
    const uint8_t *sd = g_bytes_get_data(spki, &sn);
    char *i = b64url(own + 55, id), *d = b64url(own, n), *w = b64url(all->data, all->len), *k = b64url(sd, sn);
    g_string_printf(r->out, "made %s\t%s\t%s\t%s\t%d\t%s\t%d", i, d, w, k, (int)alg, r->ways ? r->ways : "usb", stay);
    g_free(i); g_free(d); g_free(w); g_free(k); g_free(own);
    g_byte_array_unref(all);
    g_bytes_unref(spki);
    return END_DONE;
}

static End make(Run *r) {
    const Ask *a = r->ask;
    bool stay = a->stay && r->stays;
    if (a->stay == 2 && !r->stays && !r->link->phone) return failed(r, "This key cannot keep passkeys, and the site needs that.");
    for (int round = 0;; round++) {
        End e = prove(r, round > 0);
        if (e != END_DONE) return e;
        // Short lists go along as they are. From longer ones, only an id this key knows matters.
        GPtrArray *left = g_ptr_array_new();
        size_t size = 0;
        for (guint i = 0; i < a->list->len; i++) size += g_bytes_get_size(a->list->pdata[i]) + 30;
        if (r->link->phone || (a->list->len <= r->most_ids && (int64_t)size + 700 <= r->most_msg)) {
            for (guint i = 0; i < a->list->len; i++) if (r->link->phone || (int64_t)g_bytes_get_size(a->list->pdata[i]) <= r->most_id) g_ptr_array_add(left, a->list->pdata[i]);
        } else {
            GBytes *found;
            int got = look(r, &found);
            if (got) { g_ptr_array_unref(left); return status_end(r, got); }
            if (found) g_ptr_array_add(left, found);
        }
        GByteArray *b = g_byte_array_new();
        put_map(b, 4 + (left->len > 0) + (stay || r->ask_uv) + (r->token_n ? 2 : 0));
        put_int(b, 1); put_bytes(b, a->hash, 32);
        put_int(b, 2); put_map(b, 2); put_text(b, "id"); put_text(b, a->site); put_text(b, "name"); put_text(b, a->site_name);
        put_int(b, 3); put_map(b, 3); put_text(b, "id"); put_bytes(b, a->user, a->user_n); put_text(b, "name"); put_text(b, a->user_name); put_text(b, "displayName"); put_text(b, a->shown);
        put_int(b, 4); put_list(b, (uint64_t)a->alg_count);
        for (int i = 0; i < a->alg_count; i++) { put_map(b, 2); put_text(b, "alg"); put_int(b, a->algs[i]); put_text(b, "type"); put_text(b, "public-key"); }
        if (left->len) { put_int(b, 5); put_list(b, left->len); for (guint i = 0; i < left->len; i++) put_id(b, left->pdata[i]); }
        if (stay || r->ask_uv) {
            put_int(b, 7); put_map(b, (uint64_t)stay + r->ask_uv);
            if (stay) { put_text(b, "rk"); put_bool(b, true); }
            if (r->ask_uv) { put_text(b, "uv"); put_bool(b, true); }
        }
        if (r->token_n) put_proof(r, b, 8, a->hash);
        g_ptr_array_unref(left);
        Cbor m;
        int got;
        do {
            tell(r, r->ask_uv ? "finger" : "touch");
            got = call(r, MAKE, b, &m);
        } while (got == LATE || got == LATE_TOUCH);
        g_byte_array_unref(b);
        if (got == EXCLUDED) { g_string_assign(r->out, "held"); return END_DONE; }
        if ((got == PIN_WANTED || got == PIN_MISSING || got == PIN_BAD_TOKEN || (r->ask_uv && (got == UV_BLOCKED || got == UV_WRONG))) && !round && !r->link->phone) { if (r->ask_uv) r->uv = false; continue; }
        if (got) return status_end(r, got);
        Cbor data = cbor_bytes(cbor_get(m, 2));
        char *fmt = cbor_text(cbor_get(m, 1));
        e = data.n ? write_made(r, fmt, data.at, data.n, cbor_get(m, 3), stay || (r->link->phone && a->stay)) : status_end(r, MANGLED);
        g_free(fmt);
        return e;
    }
}

static void free_found(gpointer p) {
    Found *f = p;
    if (f->id) g_bytes_unref(f->id);
    if (f->data) g_bytes_unref(f->data);
    if (f->sig) g_bytes_unref(f->sig);
    if (f->user) g_bytes_unref(f->user);
    g_free(f->name); g_free(f->shown); g_free(f);
}

static GBytes *bytes_of(Cbor c) { return c.n ? g_bytes_new(c.at, c.n) : NULL; }

// One signature out of an answer, or NULL if it is not what was asked for.
static Found *read_found(Run *r, Cbor m, GBytes *only) {
    Cbor id = cbor_bytes(cbor_named(cbor_get(m, 1), "id")), data = cbor_bytes(cbor_get(m, 2)), sig = cbor_bytes(cbor_get(m, 3)), user = cbor_get(m, 4);
    if (!data.n || !sig.n || sig.n > 2048 || id.n > 1023 || !for_site(r->ask, data.at, data.n, r->ask->proof == 2)) return NULL;
    if (!id.n && !only) return NULL;
    // Of a list, only an id that is on it will do.
    if (id.n && r->ask->list->len) {
        bool on = false;
        for (guint i = 0; i < r->ask->list->len; i++) {
            gsize n;
            const void *d = g_bytes_get_data(r->ask->list->pdata[i], &n);
            on |= n == id.n && !memcmp(d, id.at, n);
        }
        if (!on) return NULL;
    }
    Found *f = g_new0(Found, 1);
    f->id = id.n ? bytes_of(id) : g_bytes_ref(only);
    f->data = bytes_of(data);
    f->sig = bytes_of(sig);
    f->user = bytes_of(cbor_bytes(cbor_named(user, "id")));
    f->name = cbor_text(cbor_named(user, "name"));
    f->shown = cbor_text(cbor_named(user, "displayName"));
    return f;
}

static void write_signed(Run *r, const Found *f) {
    gsize a, b, c, d = 0;
    const uint8_t *id = g_bytes_get_data(f->id, &a), *data = g_bytes_get_data(f->data, &b), *sig = g_bytes_get_data(f->sig, &c), *user = f->user ? g_bytes_get_data(f->user, &d) : NULL;
    char *i = b64url(id, a), *w = b64url(data, b), *s = b64url(sig, c), *u = user && d <= 64 ? b64url(user, d) : g_strdup("");
    g_string_printf(r->out, "signed %s\t%s\t%s\t%s", i, w, s, u);
    g_free(i); g_free(w); g_free(s); g_free(u);
}

// A name from the key, on its way into one line for the card.
static void add_name(GString *line, const char *s) {
    g_string_append_c(line, '\t');
    for (const char *c = s; *c; c = g_utf8_next_char(c)) {
        gunichar u = g_utf8_get_char(c);
        if (u == '\\') g_string_append(line, "\\\\");
        else if (g_unichar_isprint(u) && u != 0x200e && u != 0x200f && !(u >= 0x2028 && u <= 0x202e) && !(u >= 0x2066 && u <= 0x2069)) g_string_append_unichar(line, u);
    }
}

static End get(Run *r) {
    const Ask *a = r->ask;
    for (int round = 0;; round++) {
        End e = prove(r, round > 0);
        if (e != END_DONE) return e;
        GBytes *only = NULL;
        if (a->list->len && !r->link->phone) {
            int got = look(r, &only);
            if (got) return status_end(r, got);
            if (!only) return END_EMPTY;
        }
        GByteArray *b = g_byte_array_new();
        uint64_t ids = only ? 1 : a->list->len;
        put_map(b, 2 + (ids > 0) + r->ask_uv + (r->token_n ? 2 : 0));
        put_int(b, 1); put_text(b, a->site);
        put_int(b, 2); put_bytes(b, a->hash, 32);
        if (ids) { put_int(b, 3); put_list(b, ids); if (only) put_id(b, only); else for (guint i = 0; i < a->list->len; i++) put_id(b, a->list->pdata[i]); }
        if (r->ask_uv) { put_int(b, 5); put_map(b, 1); put_text(b, "uv"); put_bool(b, true); }
        if (r->token_n) put_proof(r, b, 6, a->hash);
        Cbor m;
        int got;
        do {
            tell(r, r->ask_uv ? "finger" : "touch");
            got = call(r, GET, b, &m);
        } while (got == LATE || got == LATE_TOUCH);
        g_byte_array_unref(b);
        if (got == NONE) return END_EMPTY;
        if ((got == PIN_WANTED || got == PIN_MISSING || got == PIN_BAD_TOKEN || (r->ask_uv && (got == UV_BLOCKED || got == UV_WRONG))) && !round && !r->link->phone) { if (r->ask_uv) r->uv = false; continue; }
        if (got) return status_end(r, got);
        // Only an open question can have several answers.
        int64_t count = a->list->len ? 1 : number(m, 5, 1);
        if (!only && a->list->len == 1) only = a->list->pdata[0];
        GPtrArray *all = g_ptr_array_new_with_free_func(free_found);
        Found *f = read_found(r, m, only);
        if (f) g_ptr_array_add(all, f);
        for (int64_t i = 1; f && i < MIN(count, 64); i++) {
            got = call(r, NEXT, NULL, &m);
            f = got ? NULL : read_found(r, m, NULL);
            if (got < 0) { g_ptr_array_unref(all); return stopped(got); }
            if (f) g_ptr_array_add(all, f);
        }
        guint pick = 0;
        e = all->len ? END_DONE : status_end(r, MANGLED);
        if (all->len > 1) {
            GString *line = g_string_new("accounts");
            for (guint i = 0; i < all->len; i++) {
                const Found *one = all->pdata[i];
                char *blank = g_strdup_printf("Account %u", i + 1);
                add_name(line, one->name && *one->name ? one->name : one->shown && *one->shown ? one->shown : blank);
                g_free(blank);
            }
            tell(r, line->str);
            g_string_free(line, TRUE);
            char *said = r->talk->wait(r->talk->u);
            if (!said) e = END_STOPPED;
            else pick = (guint)MIN(g_ascii_strtoull(said, NULL, 10), all->len - 1);
            g_free(said);
        }
        if (e == END_DONE) write_signed(r, all->pdata[pick]);
        g_ptr_array_unref(all);
        return e;
    }
}

// --- U2F, for keys from before 2018.

static int apdu(Run *r, uint8_t ins, uint8_t p1, const GByteArray *data) {
    GByteArray *in = g_byte_array_new();
    uint8_t head[7] = { 0, ins, p1, 0, 0, (uint8_t)(data->len >> 8), (uint8_t)data->len }, tail[2] = { 0, 0 };
    g_byte_array_append(in, head, 7);
    g_byte_array_append(in, data->data, data->len);
    g_byte_array_append(in, tail, 2);
    g_byte_array_set_size(r->raw, 0);
    int got = r->link->send(r->link, false, in, r->raw);
    g_byte_array_unref(in);
    if (got < 0) return got;
    guint n = r->raw->len;
    if (n < 2) return 0;
    int sw = r->raw->data[n - 2] << 8 | r->raw->data[n - 1];
    g_byte_array_set_size(r->raw, n - 2);
    return sw;
}

enum { SW_OK = 0x9000, SW_TOUCH = 0x6985 };

// These keys answer at once whether they are touched or not, so they are asked again and again.
static int apdu_touch(Run *r, uint8_t ins, uint8_t p1, const GByteArray *data) {
    r->link->touch(r->link->u);
    while (true) {
        int got = apdu(r, ins, p1, data);
        if (got != SW_TOUCH) return got;
        g_usleep(150000);
    }
}

static int u2f_knows(Run *r, const uint8_t site[32], GBytes *id) {
    static const uint8_t blank[32];
    gsize n;
    const uint8_t *d = g_bytes_get_data(id, &n);
    if (!n || n > 255) return 0;
    GByteArray *b = g_byte_array_new();
    uint8_t size = (uint8_t)n;
    g_byte_array_append(b, blank, 32); g_byte_array_append(b, site, 32); g_byte_array_append(b, &size, 1); g_byte_array_append(b, d, size);
    int got = apdu(r, 2, 7, b);
    g_byte_array_unref(b);
    return got < 0 ? got : got == SW_TOUCH;
}

static End u2f(Run *r) {
    const Ask *a = r->ask;
    uint8_t site[32];
    EVP_Digest(a->site, strlen(a->site), site, NULL, EVP_sha256(), NULL);
    if (a->proof == 2) return failed(r, "This key cannot check who you are, and the site wants that.");
    if (a->make && a->stay == 2) return failed(r, "This key cannot keep passkeys, and the site needs that.");
    GBytes *known = NULL;
    for (guint i = 0; i < a->list->len && !known; i++) {
        int got = u2f_knows(r, site, a->list->pdata[i]);
        if (got < 0) return stopped(got);
        if (got) known = a->list->pdata[i];
    }
    tell(r, "touch");
    GByteArray *b = g_byte_array_new();
    End e = END_DONE;
    g_byte_array_append(b, a->hash, 32);
    g_byte_array_append(b, site, 32);
    if (a->make) {
        bool wanted = false;
        for (int i = 0; i < a->alg_count; i++) wanted |= a->algs[i] == -7;
        int got = wanted ? apdu_touch(r, 1, 0, b) : BAD_ALG;
        const uint8_t *d = r->raw->data;
        size_t n = r->raw->len;
        // Only a key that is touched may tell the site that it was there before.
        if (got < 0) e = stopped(got);
        else if (got == SW_OK && known) g_string_assign(r->out, "held");
        else if (got != SW_OK || n < 67 || d[0] != 5 || d[1] != 4) e = status_end(r, got == BAD_ALG ? BAD_ALG : MANGLED);
        else {
            size_t id = d[66], rest = n - 67;
            const uint8_t *cert = d + 67 + id;
            // The certificate says how long it is: 30 82 and two bytes.
            size_t cn = id && rest > id + 4 && cert[0] == 0x30 && cert[1] == 0x82 ? 4 + ((size_t)cert[2] << 8 | cert[3]) : 0;
            if (!cn || cn >= rest - id) e = status_end(r, MANGLED);
            else {
                GByteArray *data = g_byte_array_new(), *st = g_byte_array_new();
                uint8_t mid[23] = { 0x41 };
                mid[22] = (uint8_t)id;
                g_byte_array_append(data, site, 32); g_byte_array_append(data, mid, 23); g_byte_array_append(data, d + 67, (guint)id);
                put_raw(data, "\xa5\x01\x02\x03\x26\x20\x01\x21\x58\x20", 10); put_raw(data, d + 2, 32);
                put_raw(data, "\x22\x58\x20", 3); put_raw(data, d + 34, 32);
                put_map(st, 2);
                put_text(st, "sig"); put_bytes(st, cert + cn, rest - id - cn);
                put_text(st, "x5c"); put_list(st, 1); put_bytes(st, cert, cn);
                e = write_made(r, "fido-u2f", data->data, data->len, (Cbor){ st->data, st->len }, false);
                g_byte_array_unref(data);
                g_byte_array_unref(st);
            }
        }
    } else if (!known) e = END_EMPTY;
    else {
        gsize n;
        const uint8_t *id = g_bytes_get_data(known, &n);
        uint8_t size = (uint8_t)n;
        g_byte_array_append(b, &size, 1);
        g_byte_array_append(b, id, size);
        int got = apdu_touch(r, 2, 3, b);
        if (got < 0) e = stopped(got);
        else if (got != SW_OK || r->raw->len < 6 || !(r->raw->data[0] & 1)) e = status_end(r, MANGLED);
        else {
            uint8_t data[37];
            memcpy(data, site, 32);
            data[32] = 1;
            memcpy(data + 33, r->raw->data + 1, 4);
            Found f = { g_bytes_ref(known), g_bytes_new(data, 37), g_bytes_new(r->raw->data + 5, r->raw->len - 5), NULL, NULL, NULL };
            write_signed(r, &f);
            g_bytes_unref(f.id); g_bytes_unref(f.data); g_bytes_unref(f.sig);
        }
    }
    g_byte_array_unref(b);
    return e;
}

static void clear(Run *r) {
    OPENSSL_cleanse(r->token, sizeof r->token);
    g_byte_array_unref(r->raw);
    g_free(r->ways);
}

End ctap_chosen(Link *l, Talk *t) {
    Run r = { .link = l, .talk = t, .raw = g_byte_array_new() };
    int got = 0;
    if (l->cbor) {
        got = read_info(&r);
        if (!got) do {
            // Before 2.1, a request with an empty proof is how one asks for a touch alone.
            GByteArray *b = g_byte_array_new();
            uint8_t none[32] = { 0 };
            put_map(b, 6);
            put_int(b, 1); put_bytes(b, none, 32);
            put_int(b, 2); put_map(b, 2); put_text(b, "id"); put_text(b, "touch.invalid"); put_text(b, "name"); put_text(b, "touch");
            put_int(b, 3); put_map(b, 3); put_text(b, "id"); put_bytes(b, none, 1); put_text(b, "name"); put_text(b, "touch"); put_text(b, "displayName"); put_text(b, "touch");
            put_int(b, 4); put_list(b, 1); put_map(b, 2); put_text(b, "alg"); put_int(b, -7); put_text(b, "type"); put_text(b, "public-key");
            put_int(b, 8); put_bytes(b, none, 0);
            put_int(b, 9); put_int(b, 1);
            got = call(&r, r.choose ? CHOOSE : MAKE, r.choose ? NULL : b, NULL);
            g_byte_array_unref(b);
        } while (got == LATE || got == LATE_TOUCH);
        // Whatever else it says, it was touched; only a refusal of the question itself is not a touch.
        if (got > 0 && got != PIN_WRONG && got != PIN_MISSING && got != PIN_BAD_TOKEN) got = LINK_GONE;
    } else {
        GByteArray *b = g_byte_array_new();
        g_byte_array_set_size(b, 64);
        memset(b->data, 0x42, 64);
        got = apdu_touch(&r, 1, 0, b);
        g_byte_array_unref(b);
    }
    clear(&r);
    return got < 0 ? stopped(got) : END_DONE;
}

End ctap_run(Link *l, const Ask *ask, Talk *t, GString *out) {
    Run r = { .link = l, .talk = t, .ask = ask, .out = out, .raw = g_byte_array_new() };
    End e;
    int got = l->cbor || l->info ? read_info(&r) : 0;
    if (got) e = status_end(&r, got);
    else if (!l->cbor) e = u2f(&r);
    else e = ask->make ? make(&r) : get(&r);
    clear(&r);
    return e;
}
