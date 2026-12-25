// platelet-vault sync: what the reader's computers share, sealed, in a folder or on a WebDAV server.
//
//   sync join DIR ME    reads four lines, PLACE USER PASSWORD PHRASE, and keeps what it takes to go on
//   sync pull DIR ME    opens the others' files into DIR/in
//   sync push DIR ME    seals DIR/mine and puts it there as platelet-ME.sealed
//   sync leave DIR ME   takes our file away again and forgets the key
// DIR/said tells what went wrong, or "again" if a file there needs the passphrase typed once more.
//
// A sealed file: "PLTSYNC1", then for Argon2id the passes, KiB and lanes as three little-endian numbers
// and 16 bytes of salt, then 32 random bytes, then AES-256-GCM's output with its tag. The passphrase
// gives one key for each salt, and that with the random bytes one for each file, which is why the nonce
// can be zero. Everything before the ciphertext, and the file's name, is authenticated too.
//
// Whoever keeps the files can see how many computers there are, how large their files are and when they
// change. They can hold files back or serve old ones, but not read or alter one.
#include "way.h"
#include <errno.h>
#include <fcntl.h>
#include <gcrypt.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAGIC "PLTSYNC1"
#define HEAD 68
#define LARGEST (32 * 1024 * 1024)
#define PASSES 3
#define KIB 65536
#define LANES 4

typedef struct { uint32_t t, m, p; uint8_t salt[16], key[32]; } Main;
typedef struct { char *name, *tag; } Entry;
typedef struct { char *folder, *url, *auth; SoupSession *http; const char *why; } Spot;

static char *dir, *me;

static char *in_dir(const char *name) { return g_build_filename(dir, name, NULL); }

static bool put_file(const char *path, const void *data, gsize n) { return g_file_set_contents_full(path, data, (gssize)n, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL); }
static void tell(const char *text) { char *p = in_dir("said"); put_file(p, text, strlen(text)); g_free(p); }

// Reads a plain file of at most `most` bytes, and never through a link.
static char *read_file(const char *path, gsize most, gsize *n) {
    int f = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    struct stat st;
    if (f < 0) return NULL;
    if (fstat(f, &st) || !S_ISREG(st.st_mode) || (gsize)st.st_size > most) { close(f); return NULL; }
    char *b = g_malloc((gsize)st.st_size + 1);
    gsize got = 0;
    while (got < (gsize)st.st_size) { gssize k = read(f, b + got, (gsize)st.st_size - got); if (k <= 0) break; got += (gsize)k; }
    close(f);
    b[got] = 0;
    *n = got;
    return b;
}

// Sealing

static bool derive(const char *phrase, Main *k) {
    // A file may ask for more work than ours, never for less, nor for so much that it halts the computer.
    if (k->t < PASSES || k->t > 10 || k->m < KIB || k->m > 4 * KIB || k->p < 1 || k->p > 16) return false;
    unsigned long param[4] = { 32, k->t, k->m, k->p };
    gcry_kdf_hd_t h;
    if (gcry_kdf_open(&h, GCRY_KDF_ARGON2, GCRY_KDF_ARGON2ID, param, 4, phrase, strlen(phrase), k->salt, sizeof k->salt, NULL, 0, NULL, 0)) return false;
    bool ok = !gcry_kdf_compute(h, NULL) && !gcry_kdf_final(h, 32, k->key);
    gcry_kdf_close(h);
    return ok;
}

static void le(uint8_t *to, uint32_t v) { for (int i = 0; i < 4; i++) to[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t el(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

static bool file_key(const Main *k, const uint8_t *own, uint8_t out[32]) {
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    size_t n = 32;
    const char *info = "platelet sync file";
    bool ok = c && EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_CTX_set_hkdf_md(c, EVP_sha256()) > 0 && EVP_PKEY_CTX_set1_hkdf_salt(c, own, 32) > 0
        && EVP_PKEY_CTX_set1_hkdf_key(c, k->key, 32) > 0 && EVP_PKEY_CTX_add1_hkdf_info(c, (const uint8_t *)info, (int)strlen(info)) > 0 && EVP_PKEY_derive(c, out, &n) > 0;
    EVP_PKEY_CTX_free(c);
    return ok;
}

static uint8_t *seal(const Main *k, const char *name, const char *text, gsize n, gsize *len) {
    uint8_t *b = g_malloc(HEAD + n + 16), key[32], nonce[12] = {0};
    memcpy(b, MAGIC, 8);
    le(b + 8, k->t); le(b + 12, k->m); le(b + 16, k->p);
    memcpy(b + 20, k->salt, 16);
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int m = 0, end = 0;
    bool ok = RAND_bytes(b + 36, 32) == 1 && file_key(k, b + 36, key) && EVP_EncryptInit_ex(c, EVP_aes_256_gcm(), NULL, key, nonce) && EVP_EncryptUpdate(c, NULL, &m, b, HEAD)
        && EVP_EncryptUpdate(c, NULL, &m, (const uint8_t *)name, (int)strlen(name)) && EVP_EncryptUpdate(c, b + HEAD, &m, (const uint8_t *)text, (int)n) && EVP_EncryptFinal_ex(c, b + HEAD + m, &end)
        && EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, 16, b + HEAD + n);
    EVP_CIPHER_CTX_free(c);
    OPENSSL_cleanse(key, 32);
    if (!ok) { g_free(b); return NULL; }
    *len = HEAD + n + 16;
    return b;
}

static bool sealed_well(const uint8_t *b, gsize n) { return n >= HEAD + 16 && n <= LARGEST && !memcmp(b, MAGIC, 8); }
static bool fits(const Main *k, const uint8_t *b) { return el(b + 8) == k->t && el(b + 12) == k->m && el(b + 16) == k->p && !memcmp(b + 20, k->salt, 16); }

static char *unseal(const Main *k, const char *name, const uint8_t *b, gsize n, gsize *len) {
    uint8_t key[32], nonce[12] = {0};
    if (!sealed_well(b, n) || !fits(k, b) || !file_key(k, b + 36, key)) return NULL;
    gsize body = n - HEAD - 16;
    char *out = g_malloc(body + 1);
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int m = 0, end = 0;
    bool ok = EVP_DecryptInit_ex(c, EVP_aes_256_gcm(), NULL, key, nonce) && EVP_DecryptUpdate(c, NULL, &m, b, HEAD) && EVP_DecryptUpdate(c, NULL, &m, (const uint8_t *)name, (int)strlen(name))
        && EVP_DecryptUpdate(c, (uint8_t *)out, &m, b + HEAD, (int)body) && EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, (void *)(uintptr_t)(b + n - 16)) && EVP_DecryptFinal_ex(c, (uint8_t *)out + m, &end) > 0;
    EVP_CIPHER_CTX_free(c);
    OPENSSL_cleanse(key, 32);
    if (!ok) { OPENSSL_cleanse(out, body); g_free(out); return NULL; }
    out[body] = 0;
    *len = body;
    return out;
}

static bool load_key(Main *k) {
    char *p = in_dir("key");
    gsize n = 0;
    char *b = read_file(p, 60, &n);
    g_free(p);
    bool ok = b && n == 60;
    if (ok) { const uint8_t *u = (const uint8_t *)b; k->t = el(u); k->m = el(u + 4); k->p = el(u + 8); memcpy(k->salt, u + 12, 16); memcpy(k->key, u + 28, 32); }
    if (b) { OPENSSL_cleanse(b, n); g_free(b); }
    return ok;
}
static bool keep_key(const Main *k) {
    uint8_t b[60];
    le(b, k->t); le(b + 4, k->m); le(b + 8, k->p);
    memcpy(b + 12, k->salt, 16); memcpy(b + 28, k->key, 32);
    char *p = in_dir("key");
    bool ok = put_file(p, b, sizeof b);
    OPENSSL_cleanse(b, sizeof b);
    g_free(p);
    return ok;
}

// The place

// Names of ours: nothing a server lists can lead anywhere else.
static bool good_name(const char *s) {
    if (!g_str_has_prefix(s, "platelet-") || !g_str_has_suffix(s, ".sealed") || strlen(s) > 80) return false;
    for (const char *c = s + 9; *c && strcmp(c, ".sealed"); c++) if (!g_ascii_isalnum(*c) && *c != '-') return false;
    return true;
}

static bool spot_open(Spot *s, const char *place, const char *user, const char *pass) {
    memset(s, 0, sizeof *s);
    if (*place == '/') { s->folder = g_strdup(place); return true; }
    GUri *u = g_uri_parse(place, G_URI_FLAGS_NONE, NULL);
    const char *host = u ? g_uri_get_host(u) : NULL, *way = u ? g_uri_get_scheme(u) : "";
    bool near = host && (!strcmp(host, "localhost") || !strcmp(host, "127.0.0.1") || !strcmp(host, "::1"));
    if (!host || !*host || g_uri_get_userinfo(u) || g_uri_get_query(u) || !(!strcmp(way, "https") || (near && !strcmp(way, "http")))) s->why = "The address has to start with https:// and hold no name or password.";
    if (u) g_uri_unref(u);
    if (s->why) return false;
    s->url = g_strdup_printf("%s%s", place, g_str_has_suffix(place, "/") ? "" : "/");
    char *both = g_strdup_printf("%s:%s", user, pass), *b64 = g_base64_encode((const guchar *)both, strlen(both));
    s->auth = g_strdup_printf("Basic %s", b64);
    OPENSSL_cleanse(both, strlen(both)); OPENSSL_cleanse(b64, strlen(b64));
    g_free(both); g_free(b64);
    s->http = new_session(30, "Platelet/0.1");
    return true;
}

static void spot_close(Spot *s) {
    if (s->auth) OPENSSL_cleanse(s->auth, strlen(s->auth));
    g_free(s->auth); g_free(s->folder); g_free(s->url);
    if (s->http) g_object_unref(s->http);
}

// One request. A redirect is not followed: it would take the password elsewhere.
static guint ask(Spot *s, const char *method, const char *name, const char *depth, const void *body, gsize n, const char *kind, char **answer, gsize *len) {
    char *url = g_strconcat(s->url, name, NULL);
    SoupMessage *m = soup_message_new(method, url);
    g_free(url);
    if (!m) return 0;
    soup_message_add_flags(m, SOUP_MESSAGE_NO_REDIRECT);
    SoupMessageHeaders *h = soup_message_get_request_headers(m);
    soup_message_headers_replace(h, "Authorization", s->auth);
    if (depth) soup_message_headers_replace(h, "Depth", depth);
    if (body) { GBytes *b = g_bytes_new(body, n); soup_message_set_request_body_from_bytes(m, kind, b); g_bytes_unref(b); }
    GInputStream *in = soup_session_send(s->http, m, NULL, NULL);
    guint status = in ? soup_message_get_status(m) : 0;
    GByteArray *all = g_byte_array_new();
    char part[16384];
    gssize k = 0;
    while (in && (k = g_input_stream_read(in, part, sizeof part, NULL, NULL)) > 0) { g_byte_array_append(all, (guint8 *)part, (guint)k); if (all->len > LARGEST) { k = -1; break; } }
    if (k < 0) status = 0;
    if (in) g_object_unref(in);
    g_object_unref(m);
    if (len) *len = all->len;
    g_byte_array_append(all, (const guint8 *)"", 1);
    if (answer && status) *answer = (char *)g_byte_array_free(all, FALSE); else g_byte_array_free(all, TRUE);
    return status;
}

static const char *trouble(guint status) {
    return status == 0 ? "The server did not answer." : status == 401 || status == 403 ? "The server refused the name or password." : status >= 300 && status < 400 ? "The server sends elsewhere. Use the address it really has."
        : status == 507 ? "The server has no room left." : "The server did not take it. Check that the address is one for WebDAV.";
}

typedef struct { GPtrArray *found; GString *text; char *name, *tag; } Listing;
static const char *bare(const char *e) { const char *c = strrchr(e, ':'); return c ? c + 1 : e; }
static void on_open(GMarkupParseContext *c, const char *e, const char **n, const char **v, gpointer u, GError **x) { (void)c; (void)n; (void)v; (void)x; (void)e; g_string_truncate(((Listing *)u)->text, 0); }
static void on_text(GMarkupParseContext *c, const char *t, gsize n, gpointer u, GError **x) { (void)c; (void)x; Listing *l = u; if (l->text->len + n < 4096) g_string_append_len(l->text, t, (gssize)n); }
static void free_entry(gpointer p) { Entry *e = p; g_free(e->name); g_free(e->tag); g_free(e); }
static void on_close(GMarkupParseContext *c, const char *e, gpointer u, GError **x) {
    (void)c; (void)x;
    Listing *l = u;
    if (!strcmp(bare(e), "href")) { g_free(l->name); l->name = g_path_get_basename(g_strstrip(l->text->str)); g_string_truncate(l->text, 0); }
    else if (!strcmp(bare(e), "getetag")) { g_free(l->tag); l->tag = g_strdup(l->text->str); }
    else if (!strcmp(bare(e), "response")) {
        if (l->name && good_name(l->name) && l->found->len < 50) { Entry *f = g_new0(Entry, 1); f->name = g_steal_pointer(&l->name); f->tag = g_steal_pointer(&l->tag); g_ptr_array_add(l->found, f); }
        g_clear_pointer(&l->name, g_free); g_clear_pointer(&l->tag, g_free);
    }
}

// The sealed files there, or NULL with a reason. The place itself is made if it is missing.
static GPtrArray *list(Spot *s) {
    GPtrArray *out = g_ptr_array_new_with_free_func(free_entry);
    if (s->folder) {
        g_mkdir_with_parents(s->folder, 0700);
        GDir *d = g_dir_open(s->folder, 0, NULL);
        if (!d) { s->why = "The folder cannot be used."; g_ptr_array_unref(out); return NULL; }
        for (const char *n; (n = g_dir_read_name(d));) if (good_name(n) && out->len < 50) { Entry *e = g_new0(Entry, 1); e->name = g_strdup(n); g_ptr_array_add(out, e); }
        g_dir_close(d);
        return out;
    }
    const char *want = "<?xml version=\"1.0\" encoding=\"utf-8\"?><propfind xmlns=\"DAV:\"><prop><getetag/></prop></propfind>";
    char *xml = NULL;
    gsize n = 0;
    guint status = ask(s, "PROPFIND", "", "1", want, strlen(want), "application/xml", &xml, &n);
    if (status == 404 || status == 409) {
        g_clear_pointer(&xml, g_free);
        guint made = ask(s, "MKCOL", "", NULL, NULL, 0, NULL, NULL, NULL);
        if (made == 201) return out;
        status = made == 405 ? 400 : made;
    }
    if (status != 207) { s->why = trouble(status); g_free(xml); g_ptr_array_unref(out); return NULL; }
    Listing l = { out, g_string_new(NULL), NULL, NULL };
    GMarkupParser p = { on_open, on_close, on_text, NULL, NULL };
    GMarkupParseContext *c = g_markup_parse_context_new(&p, 0, &l, NULL);
    bool ok = g_markup_parse_context_parse(c, xml, (gssize)n, NULL) && g_markup_parse_context_end_parse(c, NULL);
    g_markup_parse_context_free(c);
    g_string_free(l.text, TRUE); g_free(l.name); g_free(l.tag); g_free(xml);
    if (!ok) { s->why = trouble(400); g_ptr_array_unref(out); return NULL; }
    return out;
}

static uint8_t *take(Spot *s, const char *name, gsize *n) {
    char *b = NULL;
    if (s->folder) { char *p = g_build_filename(s->folder, name, NULL); b = read_file(p, LARGEST, n); g_free(p); }
    else if (ask(s, "GET", name, NULL, NULL, 0, NULL, &b, n) != 200) g_clear_pointer(&b, g_free);
    return (uint8_t *)b;
}

static bool give(Spot *s, const char *name, const uint8_t *b, gsize n) {
    if (s->folder) {
        char *p = g_build_filename(s->folder, name, NULL);
        bool ok = put_file(p, b, n);
        g_free(p);
        if (!ok) s->why = "The folder cannot be written to.";
        return ok;
    }
    guint status = ask(s, "PUT", name, NULL, b, n, "application/octet-stream", NULL, NULL);
    if (status < 200 || status > 299) { s->why = trouble(status); return false; }
    return true;
}

// What is kept of the place: its address, name and password, one a line.
static bool load_spot(Spot *s) {
    char *p = in_dir("place");
    gsize n = 0;
    char *b = read_file(p, 65536, &n);
    g_free(p);
    if (!b) return false;
    char **a = g_strsplit(b, "\n", 4);
    bool ok = g_strv_length(a) >= 3 && spot_open(s, a[0], a[1], a[2]);
    OPENSSL_cleanse(b, n);
    if (g_strv_length(a) >= 3) OPENSSL_cleanse(a[2], strlen(a[2]));
    g_strfreev(a); g_free(b);
    return ok;
}

static bool line_in(char *to, int n) { if (!fgets(to, n, stdin)) return false; to[strcspn(to, "\n")] = 0; return true; }

static int join(void) {
    static char place[4096], user[1024], pass[1024], phrase[1024];
    if (!line_in(place, sizeof place) || !line_in(user, sizeof user) || !line_in(pass, sizeof pass) || !line_in(phrase, sizeof phrase)) return 2;
    Main best = { PASSES, KIB, LANES, {0}, {0} };
    bool any = false, open = false;
    const char *why = NULL;
    Spot s;
    if (g_utf8_strlen(phrase, -1) < 12) { tell("Take a passphrase of at least 12 characters. It is all that protects the files."); return 1; }
    if (!spot_open(&s, place, user, pass)) { tell(s.why); return 1; }
    GPtrArray *files = list(&s);
    if (!files) why = s.why;
    Main tried = { 0, 0, 0, {0}, {0} };
    int kinds = 0;
    for (guint i = 0; files && i < files->len; i++) {
        const char *name = ((Entry *)files->pdata[i])->name;
        gsize n = 0, m = 0;
        uint8_t *b = take(&s, name, &n);
        if (b && sealed_well(b, n)) {
            Main k = { el(b + 8), el(b + 12), el(b + 16), {0}, {0} };
            memcpy(k.salt, b + 20, 16);
            any = true;
            // Each salt costs a second of work, so a folder full of odd ones is not walked to its end.
            bool same = tried.t && fits(&tried, b);
            if (same || (kinds++ < 4 && derive(phrase, &k))) {
                if (same) k = tried; else tried = k;
                char *text = unseal(&k, name, b, n, &m);
                // Computers that started at the same moment took salts of their own; all end up with the smallest.
                if (text && (!open || memcmp(k.salt, best.salt, 16) < 0)) { best = k; open = true; }
                if (text) { OPENSSL_cleanse(text, m); g_free(text); }
            }
        }
        g_free(b);
    }
    if (!why && any && !open) why = "That is not the passphrase your other computers use.";
    if (!why && !open && !(RAND_bytes(best.salt, 16) == 1 && derive(phrase, &best))) why = "The key could not be made.";
    if (!why) {
        char *p = in_dir("place"), *kept = g_strdup_printf("%s\n%s\n%s\n", place, user, pass);
        if (!put_file(p, kept, strlen(kept)) || !keep_key(&best)) why = "The key could not be kept.";
        OPENSSL_cleanse(kept, strlen(kept));
        g_free(p); g_free(kept);
    }
    tell(why ? why : "");
    OPENSSL_cleanse(phrase, sizeof phrase); OPENSSL_cleanse(pass, sizeof pass); OPENSSL_cleanse(&best, sizeof best); OPENSSL_cleanse(&tried, sizeof tried);
    if (files) g_ptr_array_unref(files);
    spot_close(&s);
    return why ? 1 : 0;
}

static void clear_dir(const char *path, GHashTable *but) {
    GDir *d = g_dir_open(path, 0, NULL);
    if (!d) return;
    for (const char *n; (n = g_dir_read_name(d));) if (!but || !g_hash_table_contains(but, n)) { char *p = g_build_filename(path, n, NULL); g_unlink(p); g_free(p); }
    g_dir_close(d);
}

static bool is_mine(const char *old) { char *end = g_strdup_printf(".%s.txt", me); bool yes = g_str_has_suffix(old, end); g_free(end); return yes; }

static int pull(void) {
    Spot s;
    Main k;
    if (!load_key(&k) || !load_spot(&s)) { tell("again"); return 1; }
    GPtrArray *files = list(&s);
    if (!files) { tell(s.why); spot_close(&s); return 1; }
    char *in = in_dir("in"), *own = g_strdup_printf("platelet-%s.sealed", me), *tags_at = in_dir("tags"), *took = in_dir("took");
    bool again = false;
    g_mkdir_with_parents(in, 0700);
    GKeyFile *tags = g_key_file_new(), *fresh = g_key_file_new();
    g_key_file_load_from_file(tags, tags_at, G_KEY_FILE_NONE, NULL);
    GHashTable *keep = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint i = 0; i < files->len; i++) {
        Entry *e = files->pdata[i];
        if (!strcmp(e->name, own)) continue;
        char *to = g_build_filename(in, e->name, NULL), *known = g_key_file_get_string(tags, "tags", e->name, NULL);
        gsize n = 0, m = 0;
        // What has not changed on a server is not fetched again.
        if (e->tag && known && !strcmp(e->tag, known) && g_file_test(to, G_FILE_TEST_IS_REGULAR)) { g_hash_table_add(keep, g_strdup(e->name)); g_key_file_set_string(fresh, "tags", e->name, e->tag); }
        else {
            uint8_t *b = take(&s, e->name, &n);
            char *text = b ? unseal(&k, e->name, b, n, &m) : NULL;
            if (text && put_file(to, text, m)) { g_hash_table_add(keep, g_strdup(e->name)); if (e->tag) g_key_file_set_string(fresh, "tags", e->name, e->tag); }
            else if (b && sealed_well(b, n) && !fits(&k, b)) again = true;
            if (text) { OPENSSL_cleanse(text, m); g_free(text); }
            g_free(b);
        }
        g_free(to); g_free(known);
    }
    // Files from before they were sealed are read once, our own among them.
    if (s.folder && !g_file_test(took, G_FILE_TEST_EXISTS)) {
        GDir *d = g_dir_open(s.folder, 0, NULL);
        int count = 0;
        for (const char *n; d && (n = g_dir_read_name(d));) {
            if (!g_str_has_prefix(n, "platelet-") || !g_str_has_suffix(n, ".txt") || count >= 20) continue;
            char *from = g_build_filename(s.folder, n, NULL), *name = g_strdup_printf("plain-%d", count++), *to = g_build_filename(in, name, NULL);
            gsize m = 0;
            char *text = read_file(from, 8 * 1024 * 1024, &m);
            if (text && put_file(to, text, m)) g_hash_table_add(keep, g_strdup(name));
            g_free(text); g_free(from); g_free(name); g_free(to);
        }
        if (d) g_dir_close(d);
    }
    clear_dir(in, keep);
    g_key_file_save_to_file(fresh, tags_at, NULL);
    tell(again ? "again" : "");
    g_hash_table_unref(keep); g_key_file_unref(tags); g_key_file_unref(fresh); g_ptr_array_unref(files);
    g_free(in); g_free(own); g_free(tags_at); g_free(took);
    OPENSSL_cleanse(&k, sizeof k);
    spot_close(&s);
    return 0;
}

static int push(void) {
    Spot s;
    Main k;
    if (!load_key(&k) || !load_spot(&s)) { tell("again"); return 1; }
    char *from = in_dir("mine"), *name = g_strdup_printf("platelet-%s.sealed", me), *took = in_dir("took");
    gsize n = 0, len = 0, back = 0, m = 0;
    char *text = read_file(from, LARGEST - 1024, &n);
    uint8_t *b = text ? seal(&k, name, text, n, &len) : NULL;
    bool ok = b && list(&s) && give(&s, name, b, len);
    if (ok && !g_file_test(took, G_FILE_TEST_EXISTS)) {
        // Our old file goes only once the sealed one can be read back whole.
        uint8_t *seen = take(&s, name, &back);
        char *same = seen ? unseal(&k, name, seen, back, &m) : NULL;
        if (same && m == n && !memcmp(same, text, n)) {
            GDir *d = s.folder ? g_dir_open(s.folder, 0, NULL) : NULL;
            for (const char *f; d && (f = g_dir_read_name(d));) if (g_str_has_prefix(f, "platelet-") && is_mine(f)) { char *p = g_build_filename(s.folder, f, NULL); g_unlink(p); g_free(p); }
            if (d) g_dir_close(d);
            put_file(took, "", 0);
        }
        g_free(seen); g_free(same);
    }
    if (!ok) tell(s.why ? s.why : "What is to be shared could not be sealed.");
    OPENSSL_cleanse(&k, sizeof k);
    g_free(text); g_free(b); g_free(from); g_free(name); g_free(took);
    spot_close(&s);
    return ok ? 0 : 1;
}

static int leave(void) {
    Spot s;
    if (load_spot(&s)) {
        char *name = g_strdup_printf("platelet-%s.sealed", me);
        if (s.folder) { char *p = g_build_filename(s.folder, name, NULL); g_unlink(p); g_free(p); } else ask(&s, "DELETE", name, NULL, NULL, 0, NULL, NULL, NULL);
        g_free(name);
        spot_close(&s);
    }
    char *in = in_dir("in");
    clear_dir(in, NULL);
    g_rmdir(in);
    clear_dir(dir, NULL);
    g_free(in);
    return 0;
}

int sync_main(int argc, char **argv) {
    // argv[5] names the file that says which proxy to use.
    if (argc == 6) use_door(argv[5]);
    if (argc < 5 || argc > 6 || !*argv[4] || strspn(argv[4], "0123456789") != strlen(argv[4]) || strlen(argv[4]) > 40) return 2;
    dir = argv[3]; me = argv[4];
    umask(077);
    if (g_mkdir_with_parents(dir, 0700)) return 2;
    const char *what = argv[2];
    return !strcmp(what, "join") ? join() : !strcmp(what, "pull") ? pull() : !strcmp(what, "push") ? push() : !strcmp(what, "leave") ? leave() : 2;
}
