// Passwords of other browsers and of files, on their way into the open vault, and the vault's own on
// their way into a file. Part of vault.c. What is read stays in this process: the browser window
// only ever learns the site and the name of the person.
//
// Lines in, with tabs between:
//   carry look HOW PATH PRIMARY   HOW is `place` or `file`; PRIMARY is Firefox's primary password
//   carry bring N,N,N             the rows to keep, or `all` for those not there yet
//   carry drop
//   carry out PATH MASTER         writes the vault's passwords down, readable by anyone who has the file
// Lines out: `row N WORD SITE USER`, WORD being new, known or changed; `primary` when a primary password
// is wanted; `lost COUNT` for those no key opened; `kept COUNT`; `error TEXT`; and `end` after each answer.
#include "borrow.h"
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

typedef struct { char *name, *url, *user, *pass, *totp, *note; const char *word; } Row;
static GPtrArray *rows;
static int lost;

static void wipe(char *s) { if (s) { OPENSSL_cleanse(s, strlen(s)); g_free(s); } }
static void free_row(gpointer p) { Row *r = p; wipe(r->name); wipe(r->url); wipe(r->user); wipe(r->pass); wipe(r->totp); wipe(r->note); g_free(r); }

static char *host_of(const char *url) {
    char *full = strstr(url, "://") ? g_strdup(url) : g_strdup_printf("https://%s", url);
    GUri *u = g_uri_parse(full, G_URI_FLAGS_PARSE_RELAXED, NULL);
    char *h = u && g_uri_get_host(u) && *g_uri_get_host(u) ? g_ascii_strdown(g_uri_get_host(u), -1) : NULL;
    if (u) g_uri_unref(u);
    g_free(full);
    return h;
}

// Takes the texts over. What has no password, or stands there twice, is left out.
static void add_row(char *name, char *url, char *user, char *pass, char *totp, char *note) {
    Row *r = g_new0(Row, 1);
    r->name = name; r->url = url ? url : g_strdup(""); r->user = user ? user : g_strdup(""); r->pass = pass; r->totp = totp; r->note = note;
    bool good = pass && *pass && rows->len < 20000 && g_utf8_validate(pass, -1, NULL) && g_utf8_validate(r->user, -1, NULL) && g_utf8_validate(r->url, -1, NULL);
    for (guint i = 0; good && i < rows->len; i++) {
        Row *o = rows->pdata[i];
        if (!strcmp(o->url, r->url) && !strcmp(o->user, r->user) && !strcmp(o->pass, r->pass)) good = false;
    }
    if (!good) { free_row(r); return; }
    char *host = host_of(r->url);
    if (!r->name || !*r->name || !g_utf8_validate(r->name, -1, NULL)) { wipe(r->name); r->name = g_strdup(host ? host : *r->url ? r->url : "Unnamed"); }
    r->word = "new";
    for (guint i = 0; i < logins->len && strcmp(r->word, "known"); i++) {
        Login *l = logins->pdata[i];
        bool same = !host && !g_strcmp0(l->name, r->name);
        for (guint j = 0; j < l->uris->len && host && !same; j++) same = fits(l->uris->pdata[j], host);
        if (same && !g_strcmp0(l->user ? l->user : "", r->user)) r->word = g_strcmp0(l->pass, r->pass) ? "changed" : "known";
    }
    g_free(host);
    g_ptr_array_add(rows, r);
}

// Firefox. Its keys lie in key4.db, sealed with the primary password, which is empty for most.

typedef struct { const uint8_t *b; size_t n; } Part;

// The part inside the next thing of kind `tag`, or an empty one.
static Part der_take(Part *p, uint8_t tag) {
    Part none = { NULL, 0 };
    if (p->n < 2 || p->b[0] != tag) return none;
    size_t head = 2, n = p->b[1];
    if (n >= 0x80) {
        size_t more = n & 0x7f;
        if (more < 1 || more > 3 || p->n < 2 + more) return none;
        n = 0;
        for (size_t i = 0; i < more; i++) n = n << 8 | p->b[2 + i];
        head += more;
    }
    if (n > p->n - head) return none;
    Part in = { p->b + head, n };
    p->b += head + n; p->n -= head + n;
    return in;
}
static bool is_oid(Part p, const char *hex) {
    char s[64] = "";
    for (size_t i = 0; i < p.n && i < 31; i++) snprintf(s + 2 * i, 3, "%02x", p.b[i]);
    return p.b && !strcmp(s, hex);
}
#define OID_PBES2 "2a864886f70d01050d"
#define OID_PBKDF2 "2a864886f70d01050c"
#define OID_OLD "2a864886f70d010c050103"
#define OID_AES "60864801650304012a"
#define OID_DES3 "2a864886f70d0307"

// The result has a zero byte after it.
static uint8_t *decrypt(const EVP_CIPHER *how, const uint8_t *key, const uint8_t *iv, Part ct, size_t *n) {
    if (!ct.b || !ct.n || ct.n > 1 << 20) return NULL;
    uint8_t *to = g_malloc(ct.n + 33);
    int a = 0, z = 0;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    bool ok = EVP_DecryptInit_ex(c, how, NULL, key, iv) && EVP_DecryptUpdate(c, to, &a, ct.b, (int)ct.n) && EVP_DecryptFinal_ex(c, to + a, &z);
    EVP_CIPHER_CTX_free(c);
    if (!ok) { OPENSSL_cleanse(to, ct.n + 33); g_free(to); return NULL; }
    *n = (size_t)(a + z);
    to[*n] = 0;
    return to;
}

static uint8_t *fox_unseal(const uint8_t *b, size_t bn, const uint8_t *salt, size_t sn, const char *pass, size_t *n) {
    Part all = { b, bn }, seq = der_take(&all, 0x30), how = der_take(&seq, 0x30), ct = der_take(&seq, 4), kind = der_take(&how, 6), with = der_take(&how, 0x30);
    if (!ct.b || !with.b || sn > 64) return NULL;
    // NSS hashes the password with whatever hash gives as many bytes as its salt has.
    const EVP_MD *hash = sn == 32 ? EVP_sha256() : sn == 48 ? EVP_sha384() : sn == 64 ? EVP_sha512() : EVP_sha1();
    int fn = EVP_MD_get_size(hash);
    uint8_t first[64], *joined = g_malloc(sn + strlen(pass) + 1), *out = NULL;
    memcpy(joined, salt, sn);
    memcpy(joined + sn, pass, strlen(pass));
    EVP_Digest(joined, sn + strlen(pass), first, NULL, hash, NULL);
    OPENSSL_cleanse(joined, sn + strlen(pass));
    g_free(joined);
    if (is_oid(kind, OID_PBES2)) {
        Part kdf = der_take(&with, 0x30), enc = der_take(&with, 0x30), kdf_kind = der_take(&kdf, 6), set = der_take(&kdf, 0x30);
        Part entry = der_take(&set, 4), rounds = der_take(&set, 2), enc_kind = der_take(&enc, 6);
        // The first two bytes of the IV are those that say how long it is, a slip that stayed.
        const uint8_t *iv = enc.b;
        size_t ivn = enc.n;
        long turns = 0;
        for (size_t i = 0; i < rounds.n && i < 4; i++) turns = turns << 8 | rounds.b[i];
        uint8_t key[32];
        if (is_oid(kdf_kind, OID_PBKDF2) && is_oid(enc_kind, OID_AES) && ivn == 16 && entry.b && turns > 0 && turns <= 10000000
            && PKCS5_PBKDF2_HMAC((const char *)first, fn, entry.b, (int)entry.n, (int)turns, EVP_sha256(), 32, key) == 1) out = decrypt(EVP_aes_256_cbc(), key, iv, ct, n);
        OPENSSL_cleanse(key, sizeof key);
    } else if (is_oid(kind, OID_OLD) && fn == 20) {
        // Profiles made before 2020 keep this older way until their password is changed.
        Part entry = der_take(&with, 4);
        if (entry.b && entry.n <= 64) {
            uint8_t mix[84], chp[20], pes[84] = { 0 }, tk[20], k[40];
            unsigned len = 20;
            memcpy(mix, first, 20); memcpy(mix + 20, entry.b, entry.n);
            EVP_Digest(mix, 20 + entry.n, chp, NULL, EVP_sha1(), NULL);
            memcpy(pes, entry.b, MIN(entry.n, 20)); memcpy(pes + 20, entry.b, entry.n);
            HMAC(EVP_sha1(), chp, 20, pes, 20 + entry.n, k, &len);
            HMAC(EVP_sha1(), chp, 20, pes, 20, tk, &len);
            memcpy(mix, tk, 20);
            HMAC(EVP_sha1(), chp, 20, mix, 20 + entry.n, k + 20, &len);
            out = decrypt(EVP_des_ede3_cbc(), k, k + 32, ct, n);
            OPENSSL_cleanse(k, sizeof k); OPENSSL_cleanse(chp, sizeof chp); OPENSSL_cleanse(mix, sizeof mix);
        }
    }
    OPENSSL_cleanse(first, sizeof first);
    return out;
}

typedef struct { uint8_t id[32], key[64]; size_t idn, n; } FoxKey;

static char *fox_text(const char *b64, const FoxKey *keys, int count) {
    gsize bn;
    guchar *b = g_base64_decode(b64, &bn);
    Part all = { b, bn }, seq = der_take(&all, 0x30), id = der_take(&seq, 4), how = der_take(&seq, 0x30), ct = der_take(&seq, 4), kind = der_take(&how, 6), iv = der_take(&how, 4);
    char *out = NULL;
    for (int i = 0; id.b && i < count && !out; i++) {
        size_t n = 0;
        if (keys[i].idn != id.n || memcmp(keys[i].id, id.b, id.n)) continue;
        if (is_oid(kind, OID_AES) && iv.n == 16 && keys[i].n >= 32) out = (char *)decrypt(EVP_aes_256_cbc(), keys[i].key, iv.b, ct, &n);
        else if (is_oid(kind, OID_DES3) && iv.n == 8 && keys[i].n >= 24) out = (char *)decrypt(EVP_des_ede3_cbc(), keys[i].key, iv.b, ct, &n);
    }
    g_free(b);
    return out;
}

static bool look_fox(const char *folder, const char *primary) {
    char *file = g_build_filename(folder, "key4.db", NULL), *list = g_build_filename(folder, "logins.json", NULL), *text = NULL;
    sqlite3 *d = db_borrow(file);
    sqlite3_stmt *s = NULL;
    uint8_t salt[64];
    size_t sn = 0, n = 0;
    bool right = false, any = false;
    // Its reader may have typed no password where one is wanted, and that is asked for then.
    if (d && sqlite3_prepare_v2(d, "SELECT item1, item2 FROM metaData WHERE id = 'password'", -1, &s, NULL) == SQLITE_OK && sqlite3_step(s) == SQLITE_ROW) {
        sn = (size_t)sqlite3_column_bytes(s, 0);
        any = sn > 0 && sn <= sizeof salt;
        if (any) {
            memcpy(salt, sqlite3_column_blob(s, 0), sn);
            uint8_t *check = fox_unseal(sqlite3_column_blob(s, 1), (size_t)sqlite3_column_bytes(s, 1), salt, sn, primary, &n);
            right = check && n >= 14 && !memcmp(check, "password-check", 14);
            g_free(check);
        }
    }
    sqlite3_finalize(s);
    FoxKey keys[16];
    int count = 0;
    if (right && sqlite3_prepare_v2(d, "SELECT a11, a102 FROM nssPrivate WHERE a11 IS NOT NULL AND a102 IS NOT NULL", -1, &s, NULL) == SQLITE_OK) {
        while (count < 16 && sqlite3_step(s) == SQLITE_ROW) {
            size_t idn = (size_t)sqlite3_column_bytes(s, 1);
            uint8_t *key = idn && idn <= 32 ? fox_unseal(sqlite3_column_blob(s, 0), (size_t)sqlite3_column_bytes(s, 0), salt, sn, primary, &n) : NULL;
            if (key && n <= 64) { memset(&keys[count], 0, sizeof keys[count]); memcpy(keys[count].id, sqlite3_column_blob(s, 1), idn); keys[count].idn = idn; memcpy(keys[count].key, key, n); keys[count].n = n; count++; }
            if (key) { OPENSSL_cleanse(key, n); g_free(key); }
        }
        sqlite3_finalize(s);
    }
    sqlite3_close(d);
    if (any && !right) printf(*primary ? "error That is not the primary password.\n" : "primary\n");
    else if (!any) fail("The passwords of this profile could not be read.");
    if (right) {
        Pool *pool = pool_new();
        J *all = json_get(json_file(pool, list, &text), "logins");
        for (const J *l = all ? all->first : NULL; l; l = l->next) {
            const char *where = json_str(l, "hostname");
            if (!g_str_has_prefix(where, "https://") && !g_str_has_prefix(where, "http://")) continue;
            char *u = fox_text(json_str(l, "encryptedUsername"), keys, count), *p = fox_text(json_str(l, "encryptedPassword"), keys, count);
            if (!p) { wipe(u); lost++; continue; }
            add_row(NULL, g_strdup(where), u, p, NULL, NULL);
        }
        pool_free(pool);
        g_free(text);
    }
    OPENSSL_cleanse(keys, sizeof keys);
    g_free(file); g_free(list);
    return right;
}

static bool look_chrome(const Place *place) {
    static const char *files[] = { "Login Data", "Login Data For Account" };
    Keys keys;
    keys_get(place, &keys);
    int seen = 0, opened = 0;
    for (int i = 0; i < 2; i++) {
        char *file = g_build_filename(place->path, files[i], NULL);
        sqlite3 *d = db_borrow(file);
        sqlite3_stmt *s = NULL;
        if (d && sqlite3_prepare_v2(d, "SELECT origin_url, username_value, password_value FROM logins WHERE blacklisted_by_user = 0 LIMIT 20000", -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
            const char *url = (const char *)sqlite3_column_text(s, 0), *user = (const char *)sqlite3_column_text(s, 1);
            // Those of a phone's apps have no page to go with.
            if (!url || !g_str_has_prefix(url, "http") || !sqlite3_column_bytes(s, 2)) continue;
            gsize n = 0;
            seen++;
            char *p = keys_open(&keys, sqlite3_column_blob(s, 2), (gsize)sqlite3_column_bytes(s, 2), &n);
            if (!p || strlen(p) != n || !g_utf8_validate(p, -1, NULL)) { if (p) { OPENSSL_cleanse(p, n); g_free(p); } lost++; continue; }
            opened++;
            add_row(NULL, g_strdup(url), g_strdup(user ? user : ""), p, NULL, NULL);
        }
        sqlite3_finalize(s);
        sqlite3_close(d);
        g_free(file);
    }
    const char *why = keys.why;
    OPENSSL_cleanse(&keys, sizeof keys);
    if (seen && !opened) { fail(why ? why : "None of these passwords could be opened."); return false; }
    return true;
}

// Files with commas, as browsers and password managers write them. The first line names the columns.
static char *csv_field(char **at, bool *last_in_row) {
    char *s = *at, *start = s, *o = s;
    if (*s == '"') {
        for (s++, start = o = s; *s; s++) { if (*s == '"') { if (s[1] == '"') s++; else { s++; break; } } *o++ = *s; }
        while (*s && *s != ',' && *s != '\n' && *s != '\r') s++;
    } else while (*s && *s != ',' && *s != '\n' && *s != '\r') s++, o++;
    char end = *s;
    char *next = s;
    if (*next == '\r') next++;
    if (*next == '\n' || *next == ',') next++;
    *last_in_row = end != ',';
    *o = 0;
    *at = next;
    return start;
}

static int column(const char *name) {
    static const char *names[6][8] = {
        { "name", "title", "account", "item name", NULL }, { "url", "login_uri", "website", "web site", "origin", "login_url", "uri", NULL },
        { "username", "login_username", "user name", "login", "user", "email", NULL }, { "password", "login_password", "pass", NULL },
        { "totp", "login_totp", "otpauth", "otpsecret", "otp", "otpurl", NULL }, { "note", "notes", "extra", "comments", NULL } };
    for (int c = 0; c < 6; c++) for (int i = 0; names[c][i]; i++) if (!strcmp(names[c][i], name)) return c;
    return -1;
}

static bool look_csv(const char *path) {
    gsize n = 0;
    char *text = file_read(path, 32 << 20, &n);
    if (!text) { fail("That file could not be read."); return false; }
    if (strlen(text) != n || !g_utf8_validate(text, -1, NULL)) { fail("That is not a list of passwords with commas."); OPENSSL_cleanse(text, n); g_free(text); return false; }
    int what[64], columns = 0, mail = -1, user = -1;
    char *at = text;
    if (g_str_has_prefix(at, "\xef\xbb\xbf")) at += 3;
    for (bool last = false; !last && columns < 64; columns++) {
        char *head = g_ascii_strdown(g_strstrip(csv_field(&at, &last)), -1);
        what[columns] = column(head);
        if (!strcmp(head, "email")) mail = columns; else if (what[columns] == 2 && user < 0) user = columns;
        // Dashlane has up to three names for a person; the first one counts.
        g_free(head);
    }
    bool has = false;
    for (int i = 0; i < columns; i++) if (what[i] == 3) has = true;
    // A mail address is the name of the person when there is no other column for it.
    if (!has) fail("The first line of that file does not name a password.");
    else while (*at) {
        char *f[6] = { 0 }, *address = NULL;
        bool last = false;
        for (int i = 0; !last; i++) {
            char *v = csv_field(&at, &last);
            if (i >= columns || what[i] < 0) continue;
            if (i == mail && user >= 0) address = v; else if (!f[what[i]] || !*f[what[i]]) f[what[i]] = v;
        }
        if (address && (!f[2] || !*f[2])) f[2] = address;
        // LastPass writes this where there is none.
        if (f[1] && !strcmp(f[1], "http://sn")) continue;
        // Some put several addresses in one field.
        if (f[1]) f[1][strcspn(f[1], ",\n")] = 0;
        add_row(g_strdup(f[0]), g_strdup(f[1]), g_strdup(f[2]), g_strdup(f[3] ? f[3] : ""), f[4] && *f[4] ? g_strdup(f[4]) : NULL, f[5] && *f[5] ? g_strdup(f[5]) : NULL);
    }
    OPENSSL_cleanse(text, n);
    g_free(text);
    return has;
}

static void look(const char *how, const char *path, const char *primary) {
    g_ptr_array_set_size(rows, 0);
    lost = 0;
    bool ok = false;
    if (!strcmp(how, "file")) ok = look_csv(path);
    else {
        // Only what is a browser's profile is looked into, whatever was asked for.
        GPtrArray *all = places_find(g_get_home_dir(), g_get_user_config_dir());
        Place *p = place_named(all, path);
        if (!p) fail("That browser is gone."); else ok = p->kind == 'f' ? look_fox(p->path, primary) : look_chrome(p);
        g_ptr_array_unref(all);
    }
    if (!ok) return;
    if (lost) printf("lost %d\n", lost);
    for (guint i = 0; i < rows->len; i++) {
        Row *r = rows->pdata[i];
        char *host = host_of(r->url), *h = flat(host ? host : r->name), *u = flat(r->user);
        printf("row %u\t%s\t%s\t%s\n", i, r->word, h, u);
        g_free(host); g_free(h); g_free(u);
    }
}

static void put_value(JSCValue *o, const char *name, JSCValue *v) { jsc_value_object_set_property(o, name, v); g_object_unref(v); }
static void put_or_null(JSCValue *o, const char *name, const char *plain) { if (plain && *plain) put(o, name, plain); else put_value(o, name, jsc_value_new_null(json)); }

static bool chosen(const char *list, guint i, const Row *r) {
    if (!strcmp(list, "all")) return !strcmp(r->word, "new");
    char want[16];
    g_snprintf(want, sizeof want, "%u", i);
    size_t n = strlen(want);
    for (const char *at = list; *at; at = strchr(at, ',') ? strchr(at, ',') + 1 : "") if (!strncmp(at, want, n) && (at[n] == ',' || !at[n])) return strcmp(r->word, "known") != 0;
    return false;
}

// Seals the chosen rows and hands them to the server, a few hundred at a time.
static void bring(const char *list) {
    int kept = 0;
    if (!hold.token) { fail("The vault is locked."); return; }
    char *url = g_strdup_printf("%s/ciphers/import", hold.api);
    for (guint from = 0; from < rows->len;) {
        JSCValue *body = jsc_value_new_from_json(json, "{\"ciphers\":[],\"folders\":[],\"folderRelationships\":[]}"), *all = jsc_value_object_get_property(body, "ciphers");
        GPtrArray *sent = g_ptr_array_new();
        for (; from < rows->len && sent->len < 400; from++) {
            Row *r = rows->pdata[from];
            if (!chosen(list, from, r)) continue;
            JSCValue *c = jsc_value_new_from_json(json, "{\"type\":1,\"organizationId\":null,\"folderId\":null,\"notes\":null,\"favorite\":false,\"reprompt\":0,\"login\":{\"totp\":null,\"uris\":null}}");
            JSCValue *l = jsc_value_object_get_property(c, "login");
            put(c, "name", r->name); put_or_null(c, "notes", r->note);
            put(l, "username", r->user); put(l, "password", r->pass); put_or_null(l, "totp", r->totp);
            if (*r->url) {
                JSCValue *uris = jsc_value_new_from_json(json, "[{\"match\":null}]"), *one = jsc_value_object_get_property_at_index(uris, 0);
                put(one, "uri", r->url);
                g_object_unref(one);
                put_value(l, "uris", uris);
            }
            jsc_value_object_set_property_at_index(all, sent->len, c);
            g_object_unref(l); g_object_unref(c);
            g_ptr_array_add(sent, r);
        }
        guint status = 0;
        bool ok = true;
        if (sent->len) {
            char *text = jsc_value_to_json(body, 0);
            renew();
            ok = post(url, text, &status);
            g_free(text);
        }
        for (guint i = 0; ok && i < sent->len; i++) {
            Row *r = sent->pdata[i];
            Login *n = g_new0(Login, 1);
            n->name = g_strdup(r->name); n->user = g_strdup(r->user); n->pass = g_strdup(r->pass); n->totp = g_strdup(r->totp);
            n->uris = g_ptr_array_new_with_free_func(free_uri);
            if (*r->url) { Uri *u = g_new0(Uri, 1); u->uri = g_strdup(r->url); g_ptr_array_add(n->uris, u); }
            g_ptr_array_add(logins, n);
            r->word = "known";
            kept++;
        }
        g_ptr_array_unref(sent);
        g_object_unref(all); g_object_unref(body);
        if (!ok) { fail(status == 401 ? "The sign-in to Bitwarden has run out. Lock the vault and open it again." : "The Bitwarden server did not take them."); break; }
    }
    g_free(url);
    printf("kept %d\n", kept);
    g_ptr_array_set_size(rows, 0);
}

static void csv_put(FILE *f, const char *s, char end) {
    fputc('"', f);
    for (; s && *s; s++) { if (*s == '"') fputc('"', f); fputc(*s, f); }
    fputc('"', f);
    fputc(end, f);
}

static void carry_out(const char *path, const char *master) {
    if (!is_password(master)) { fail("That is not your master password."); return; }
    // A file that is there already belongs to something else, and is left alone.
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) { fail(errno == EEXIST ? "There is a file by that name already. Move it away first." : "The file could not be written."); return; }
    FILE *f = fdopen(fd, "w");
    static char room[4096];
    setvbuf(f, room, _IOFBF, sizeof room);
    fputs("name,url,username,password,totp\n", f);
    for (guint i = 0; i < logins->len; i++) {
        Login *l = logins->pdata[i];
        csv_put(f, l->name, ','); csv_put(f, l->uris->len ? ((Uri *)l->uris->pdata[0])->uri : "", ','); csv_put(f, l->user, ','); csv_put(f, l->pass, ','); csv_put(f, l->totp, '\n');
    }
    bool bad = fflush(f) != 0;
    bad |= fclose(f) != 0;
    OPENSSL_cleanse(room, sizeof room);
    if (bad) { g_unlink(path); fail("The file could not be written whole."); return; }
    printf("kept %u\n", logins->len);
}

static bool carry_line(char *line) {
    if (strncmp(line, "carry ", 6)) return false;
    if (!rows) rows = g_ptr_array_new_with_free_func(free_row);
    char **a = g_strsplit(line + 6, "\t", 4);
    guint n = g_strv_length(a);
    for (guint i = 0; i < n; i++) unflat(a[i]);
    if (!hold.token) fail("Open your vault first.");
    else if (n == 4 && !strcmp(a[0], "look")) look(a[1], a[2], a[3]);
    else if (n == 2 && !strcmp(a[0], "bring")) bring(a[1]);
    else if (n == 3 && !strcmp(a[0], "out")) carry_out(a[1], a[2]);
    else if (n >= 1 && !strcmp(a[0], "drop")) g_ptr_array_set_size(rows, 0);
    else fail("bad request");
    for (guint i = 0; i < n; i++) OPENSSL_cleanse(a[i], strlen(a[i]));
    g_strfreev(a);
    printf("end\n");
    return true;
}
