// The part of CBOR that security keys and phones speak: numbers, byte strings, texts, lists, maps and
// booleans, all of stated length. What is read comes from a device that may mean harm, so a message is
// walked through once from end to end (`cbor_whole`) before anything is taken out of it, and every step
// after that still checks its bounds.
#pragma once
#include <glib.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct { const uint8_t *at; size_t n; } Cbor; // n is 0 for "not there"

static inline bool cbor_head(Cbor *c, int *kind, uint64_t *value) {
    if (!c->n) return false;
    int info = c->at[0] & 31;
    *kind = c->at[0] >> 5;
    size_t more = info < 24 ? 0 : info == 24 ? 1 : info == 25 ? 2 : info == 26 ? 4 : info == 27 ? 8 : SIZE_MAX;
    if (more > c->n - 1) return false;
    uint64_t v = more ? 0 : (uint64_t)info;
    for (size_t i = 0; i < more; i++) v = v << 8 | c->at[1 + i];
    c->at += 1 + more; c->n -= 1 + more;
    *value = v;
    return true;
}

// Steps over one item, whatever is inside it.
static inline bool cbor_skip(Cbor *c, int depth) {
    int kind;
    uint64_t v;
    if (depth > 8 || !cbor_head(c, &kind, &v)) return false;
    if (kind == 2 || kind == 3) {
        if (v > c->n) return false;
        c->at += v; c->n -= v;
        return true;
    }
    if (kind == 4 || kind == 5) {
        // Each item takes at least one byte, which keeps the count honest.
        if (v > c->n) return false;
        for (uint64_t i = 0; i < (kind == 5 ? 2 * v : v); i++) if (!cbor_skip(c, depth + 1)) return false;
        return true;
    }
    return kind != 6;
}

// The first item of `c` alone; what follows it stays in `rest`.
static inline Cbor cbor_item(Cbor c, Cbor *rest) {
    Cbor r = c;
    if (!cbor_skip(&r, 0)) { if (rest) *rest = (Cbor){ 0 }; return (Cbor){ 0 }; }
    if (rest) *rest = r;
    return (Cbor){ c.at, c.n - r.n };
}

static inline bool cbor_whole(const uint8_t *at, size_t n, Cbor *out) {
    Cbor rest;
    *out = cbor_item((Cbor){ at, n }, &rest);
    return out->n && !rest.n;
}

static inline bool cbor_int(Cbor c, int64_t *out) {
    int kind;
    uint64_t v;
    if (!cbor_head(&c, &kind, &v) || kind > 1 || v > INT64_MAX) return false;
    *out = kind ? -1 - (int64_t)v : (int64_t)v;
    return true;
}

static inline bool cbor_true(Cbor c) { return c.n && c.at[0] == 0xf5; }
static inline bool cbor_false(Cbor c) { return c.n && c.at[0] == 0xf4; }

// A byte string (`kind` 2) or a text (3).
static inline Cbor cbor_string(Cbor c, int want) {
    int kind;
    uint64_t v;
    if (!cbor_head(&c, &kind, &v) || kind != want || v > c.n) return (Cbor){ 0 };
    return (Cbor){ c.at, (size_t)v };
}

static inline Cbor cbor_bytes(Cbor c) { return cbor_string(c, 2); }

// Up to 256 bytes of text, or NULL when there is none or it is not UTF-8.
static inline char *cbor_text(Cbor c) {
    Cbor t = cbor_string(c, 3);
    if (!t.at || t.n > 4096 || !g_utf8_validate((const char *)t.at, (gssize)t.n, NULL)) return NULL;
    char *s = g_strndup((const char *)t.at, t.n), *cut = g_utf8_substring(s, 0, MIN(g_utf8_strlen(s, -1), 256));
    g_free(s);
    return cut;
}

// Opens a list or a map: how many items (or pairs) it has, and where they start.
static inline bool cbor_open(Cbor c, int want, uint64_t *count, Cbor *inside) {
    int kind;
    if (!cbor_head(&c, &kind, count) || kind != want) return false;
    *inside = c;
    return true;
}

// The value under a number, or under a text, in a map.
static inline Cbor cbor_get(Cbor map, int64_t key) {
    uint64_t count;
    Cbor c;
    if (!cbor_open(map, 5, &count, &c)) return (Cbor){ 0 };
    while (count--) {
        Cbor k = cbor_item(c, &c), v = cbor_item(c, &c);
        int64_t n;
        if (!k.n || !v.n) break;
        if (cbor_int(k, &n) && n == key) return v;
    }
    return (Cbor){ 0 };
}

static inline bool cbor_is(Cbor c, const char *text) {
    Cbor t = cbor_string(c, 3);
    return t.at && t.n == strlen(text) && !memcmp(t.at, text, t.n);
}

static inline Cbor cbor_named(Cbor map, const char *key) {
    uint64_t count;
    Cbor c;
    if (!cbor_open(map, 5, &count, &c)) return (Cbor){ 0 };
    while (count--) {
        Cbor k = cbor_item(c, &c), v = cbor_item(c, &c);
        if (!k.n || !v.n) break;
        if (cbor_is(k, key)) return v;
    }
    return (Cbor){ 0 };
}

// Writing. The order of a map's keys is up to the caller: short ones first, then by their bytes.
static inline void put_head(GByteArray *o, int kind, uint64_t v) {
    uint8_t b[9];
    int n = v < 24 ? 0 : v < 256 ? 1 : v < 65536 ? 2 : v <= UINT32_MAX ? 4 : 8;
    b[0] = (uint8_t)(kind << 5 | (n == 0 ? (int)v : n == 1 ? 24 : n == 2 ? 25 : n == 4 ? 26 : 27));
    for (int i = 0; i < n; i++) b[1 + i] = (uint8_t)(v >> 8 * (n - 1 - i));
    g_byte_array_append(o, b, (guint)n + 1);
}
static inline void put_int(GByteArray *o, int64_t v) { if (v < 0) put_head(o, 1, (uint64_t)(-1 - v)); else put_head(o, 0, (uint64_t)v); }
static inline void put_bytes(GByteArray *o, const void *data, size_t n) { put_head(o, 2, n); g_byte_array_append(o, data, (guint)n); }
static inline void put_text(GByteArray *o, const char *s) { put_head(o, 3, strlen(s)); g_byte_array_append(o, (const guint8 *)s, (guint)strlen(s)); }
static inline void put_map(GByteArray *o, uint64_t pairs) { put_head(o, 5, pairs); }
static inline void put_list(GByteArray *o, uint64_t items) { put_head(o, 4, items); }
static inline void put_bool(GByteArray *o, bool on) { uint8_t b = on ? 0xf5 : 0xf4; g_byte_array_append(o, &b, 1); }
static inline void put_raw(GByteArray *o, const void *data, size_t n) { if (n) g_byte_array_append(o, data, (guint)n); }
