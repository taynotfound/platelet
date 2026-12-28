// platelet-vault: a small Bitwarden client. It signs in, fetches the encrypted vault, and hands
// out logins one site at a time. Keys and the decrypted vault stay in this process, which is
// locked into memory, leaves no core dumps, and ends when the vault is locked.
//
// All cryptography is OpenSSL's, except Argon2, which is libgcrypt's.
//
// Lines in, fields split by tabs, with `\n`, `\t` and `\\` written out:
//   login SERVER EMAIL PASSWORD CODE KIND    CODE and KIND answer an earlier `code`
//   find HOST
//   search TEXT, secret PLACE, secret-code PLACE
// and those of `passkeys.h` and `secrets.h`.
// Lines out: `open COUNT`, `code KIND WHERE`, `error TEXT`, `login NAME USER PASSWORD`, `item PLACE NAME USER ADDRESS`,
// `secret TEXT`, `end`
#include "way.h"
#include <gcrypt.h>
#include <glib/gstdio.h>
#include <jsc/jsc.h>
#include <libsoup/soup.h>
#include <openssl/rand.h>
#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>

typedef struct { uint8_t enc[32], mac[32]; } Key;
typedef struct { char *name, *user, *pass, *totp; GPtrArray *uris; } Login;
typedef struct { char *uri; int match; } Uri;

static SoupSession *http;
static JSCContext *json;
static GPtrArray *logins;
static char *state_file;
static GKeyFile *state;

static char *flat(const char *s) {
    GString *o = g_string_new(NULL);
    for (; s && *s; s++) {
        if (*s == '\n') g_string_append(o, "\\n");
        else if (*s == '\t') g_string_append(o, "\\t");
        else if (*s == '\\') g_string_append(o, "\\\\");
        else if (*s != '\r') g_string_append_c(o, *s);
    }
    return g_string_free(o, FALSE);
}

static void unflat(char *s) {
    char *o = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) { s++; *o++ = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s; } else *o++ = *s;
    }
    *o = 0;
}

static bool hushed; // a failure that has a way around it is not told

static void fail(const char *text) {
    if (hushed) return;
    char *f = flat(text);
    printf("error %s\n", f);
    g_free(f);
}

// Field `name` of a JSON object. Servers disagree on whether names start with a capital.
static JSCValue *field(JSCValue *o, const char *name) {
    if (!o || !jsc_value_is_object(o)) return NULL;
    JSCValue *v = jsc_value_object_get_property(o, name);
    if (jsc_value_is_undefined(v) || jsc_value_is_null(v)) {
        g_object_unref(v);
        char *big = g_strdup(name);
        big[0] = g_ascii_toupper(big[0]);
        v = jsc_value_object_get_property(o, big);
        g_free(big);
        if (jsc_value_is_undefined(v) || jsc_value_is_null(v)) { g_object_unref(v); return NULL; }
    }
    return v;
}

static char *text(JSCValue *o, const char *name) {
    JSCValue *v = field(o, name);
    char *s = v && jsc_value_is_string(v) ? jsc_value_to_string(v) : NULL;
    if (v) g_object_unref(v);
    return s;
}

static int number(JSCValue *o, const char *name, int otherwise) {
    JSCValue *v = field(o, name);
    int n = v && jsc_value_is_number(v) ? jsc_value_to_int32(v) : otherwise;
    if (v) g_object_unref(v);
    return n;
}

static bool hmac(const uint8_t *key, const uint8_t *a, size_t an, const uint8_t *b, size_t bn, uint8_t out[32]) {
    uint8_t *all = g_malloc(an + bn);
    memcpy(all, a, an);
    memcpy(all + an, b, bn);
    unsigned n = 32;
    bool ok = HMAC(EVP_sha256(), key, 32, all, an + bn, out, &n) && n == 32;
    g_free(all);
    return ok;
}

// Opens an "encrypted string" of type 2: AES-256-CBC with an HMAC-SHA256 that is checked first.
// Other symmetric types carry no proof of who wrote them and are refused. The result has a zero
// byte after it.
static uint8_t *open_string(const char *s, const Key *k, size_t *len) {
    if (!s || strncmp(s, "2.", 2)) return NULL;
    char **p = g_strsplit(s + 2, "|", 4);
    uint8_t *out = NULL;
    if (g_strv_length(p) == 3) {
        gsize ivn, ctn, macn;
        guchar *iv = g_base64_decode(p[0], &ivn), *ct = g_base64_decode(p[1], &ctn), *mac = g_base64_decode(p[2], &macn);
        uint8_t want[32];
        if (ivn == 16 && macn == 32 && ctn > 0 && ctn % 16 == 0 && ctn < 1 << 28 && hmac(k->mac, iv, ivn, ct, ctn, want)
            && !CRYPTO_memcmp(want, mac, 32)) {
            EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
            out = g_malloc0(ctn + 17);
            int n = 0, m = 0;
            if (EVP_DecryptInit_ex(c, EVP_aes_256_cbc(), NULL, k->enc, iv) && EVP_DecryptUpdate(c, out, &n, ct, (int)ctn)
                && EVP_DecryptFinal_ex(c, out + n, &m)) {
                *len = (size_t)(n + m);
                out[*len] = 0;
            } else { g_free(out); out = NULL; }
            EVP_CIPHER_CTX_free(c);
        }
        g_free(iv); g_free(ct); g_free(mac);
    }
    g_strfreev(p);
    return out;
}

// The other way round: seals `s` for whoever has the key.
static char *seal(const char *s, const Key *k) {
    uint8_t iv[16], mac[32];
    size_t n = strlen(s);
    uint8_t *ct = g_malloc(n + 32);
    int a = 0, b = 0;
    char *out = NULL;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    if (RAND_bytes(iv, sizeof iv) == 1 && EVP_EncryptInit_ex(c, EVP_aes_256_cbc(), NULL, k->enc, iv) && EVP_EncryptUpdate(c, ct, &a, (const uint8_t *)s, (int)n)
        && EVP_EncryptFinal_ex(c, ct + a, &b) && hmac(k->mac, iv, 16, ct, (size_t)(a + b), mac)) {
        char *i = g_base64_encode(iv, 16), *t = g_base64_encode(ct, (gsize)(a + b)), *m = g_base64_encode(mac, 32);
        out = g_strdup_printf("2.%s|%s|%s", i, t, m);
        g_free(i); g_free(t); g_free(m);
    }
    EVP_CIPHER_CTX_free(c);
    g_free(ct);
    return out;
}

static bool open_key(const char *s, const Key *with, Key *out) {
    size_t n = 0;
    uint8_t *raw = open_string(s, with, &n);
    bool ok = raw && n == 64;
    if (ok) { memcpy(out->enc, raw, 32); memcpy(out->mac, raw + 32, 32); }
    if (raw) { OPENSSL_cleanse(raw, n); g_free(raw); }
    return ok;
}

static char *open_text(JSCValue *o, const char *name, const Key *k) {
    char *s = text(o, name);
    size_t n = 0;
    char *t = (char *)open_string(s, k, &n);
    g_free(s);
    return t;
}

// An organisation's key is sealed to the user's RSA key (type 4: OAEP with SHA-1).
static bool open_org_key(const char *s, EVP_PKEY *rsa, Key *out) {
    if (!s || !rsa || strncmp(s, "4.", 2)) return false;
    char **p = g_strsplit(s + 2, "|", 2);
    gsize n;
    guchar *ct = g_base64_decode(p[0], &n);
    uint8_t raw[1024];
    size_t got = sizeof raw;
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(rsa, NULL);
    bool ok = c && EVP_PKEY_decrypt_init(c) > 0 && EVP_PKEY_CTX_set_rsa_padding(c, RSA_PKCS1_OAEP_PADDING) > 0
        && EVP_PKEY_CTX_set_rsa_oaep_md(c, EVP_sha1()) > 0 && EVP_PKEY_decrypt(c, raw, &got, ct, n) > 0 && got == 64;
    if (ok) { memcpy(out->enc, raw, 32); memcpy(out->mac, raw + 32, 32); }
    OPENSSL_cleanse(raw, sizeof raw);
    EVP_PKEY_CTX_free(c);
    g_free(ct);
    g_strfreev(p);
    return ok;
}

// What it takes to add to the vault while it is open, and to check the master password again: how the
// key is made from it, and the vault's key as the server has it, sealed.
static struct { char *api, *token, *identity, *refresh, *email, *sealed; gint64 until, looked, revision; JSCValue *pre; Key user; } hold;

// One HTTP exchange. Returns the parsed answer, or NULL with a line about why.
// Gives what the server said, or NULL when it could not be reached.
static char *fetch(const char *method, const char *url, const char *type, const char *body, const char *bearer, const char *email, guint *status) {
    SoupMessage *m = soup_message_new(method, url);
    if (!m) { fail("That is not a server address."); return NULL; }
    // Never follow a redirect: it could carry the login to another server.
    soup_message_add_flags(m, SOUP_MESSAGE_NO_REDIRECT);
    SoupMessageHeaders *h = soup_message_get_request_headers(m);
    soup_message_headers_append(h, "Accept", "application/json");
    soup_message_headers_append(h, "Bitwarden-Client-Name", "cli");
    soup_message_headers_append(h, "Bitwarden-Client-Version", "2025.9.0");
    soup_message_headers_append(h, "Device-Type", "8");
    if (email) {
        char *e = g_base64_encode((const guchar *)email, strlen(email));
        g_strdelimit(e, "+", '-');
        g_strdelimit(e, "/", '_');
        char *end = strchr(e, '=');
        if (end) *end = 0;
        soup_message_headers_append(h, "Auth-Email", e);
        g_free(e);
    }
    if (bearer) {
        char *b = g_strdup_printf("Bearer %s", bearer);
        soup_message_headers_append(h, "Authorization", b);
        g_free(b);
    }
    if (body) {
        GBytes *b = g_bytes_new(body, strlen(body));
        soup_message_set_request_body_from_bytes(m, type, b);
        g_bytes_unref(b);
    }
    GError *error = NULL;
    GBytes *reply = soup_session_send_and_read(http, m, NULL, &error);
    *status = soup_message_get_status(m);
    g_object_unref(m);
    if (!reply) { fail(error->message); g_error_free(error); return NULL; }
    gsize n;
    const char *data = g_bytes_get_data(reply, &n);
    char *whole = g_strndup(data ? data : "", n);
    g_bytes_unref(reply);
    return whole;
}

static JSCValue *ask_by(const char *method, const char *url, const char *type, const char *body, const char *bearer, const char *email, guint *status) {
    char *whole = fetch(method, url, type, body, bearer, email, status);
    if (!whole) return NULL;
    JSCValue *v = jsc_value_new_from_json(json, whole);
    g_free(whole);
    jsc_context_clear_exception(json);
    if (!v || !jsc_value_is_object(v)) {
        if (v) g_object_unref(v);
        char *t = g_strdup_printf("The Bitwarden server answered with status %u.", *status);
        fail(t);
        g_free(t);
        return NULL;
    }
    return v;
}

// Sends something whose answer does not matter: an import is answered with nothing at all.
static bool post(const char *url, const char *body, guint *status) {
    SoupMessage *m = soup_message_new("POST", url);
    if (!m) return false;
    soup_message_add_flags(m, SOUP_MESSAGE_NO_REDIRECT);
    SoupMessageHeaders *h = soup_message_get_request_headers(m);
    char *bearer = g_strdup_printf("Bearer %s", hold.token);
    soup_message_headers_append(h, "Authorization", bearer);
    soup_message_headers_append(h, "Bitwarden-Client-Name", "cli");
    soup_message_headers_append(h, "Bitwarden-Client-Version", "2025.9.0");
    soup_message_headers_append(h, "Device-Type", "8");
    GBytes *b = g_bytes_new(body, strlen(body)), *reply;
    soup_message_set_request_body_from_bytes(m, "application/json", b);
    reply = soup_session_send_and_read(http, m, NULL, NULL);
    *status = soup_message_get_status(m);
    if (reply) g_bytes_unref(reply);
    g_bytes_unref(b);
    g_object_unref(m);
    g_free(bearer);
    return reply && *status >= 200 && *status < 300;
}

static JSCValue *ask(const char *url, const char *type, char *body, const char *bearer, const char *email, guint *status) {
    return ask_by(body ? "POST" : "GET", url, type, body, bearer, email, status);
}

// The master key, by the method and cost the account uses.
static bool master_key(JSCValue *pre, const char *email, const char *pass, uint8_t out[32]) {
    int kdf = number(pre, "kdf", 0), rounds = number(pre, "kdfIterations", 0);
    if (kdf == 0) {
        // A server naming a low cost would be after an easily guessed password hash.
        if (rounds < 5000 || rounds > 10000000) { fail("The server asked for an unsafe key setting."); return false; }
        return PKCS5_PBKDF2_HMAC(pass, (int)strlen(pass), (const uint8_t *)email, (int)strlen(email), rounds, EVP_sha256(), 32, out) == 1;
    }
    int memory = number(pre, "kdfMemory", 0), lanes = number(pre, "kdfParallelism", 0);
    if (kdf != 1 || rounds < 2 || rounds > 100 || memory < 15 || memory > 1024 || lanes < 1 || lanes > 16) {
        fail("The server asked for an unsafe key setting.");
        return false;
    }
    uint8_t salt[32];
    unsigned sn = 32;
    EVP_Digest(email, strlen(email), salt, &sn, EVP_sha256(), NULL);
    unsigned long param[4] = { 32, (unsigned long)rounds, (unsigned long)memory * 1024, (unsigned long)lanes };
    gcry_kdf_hd_t hd;
    if (gcry_kdf_open(&hd, GCRY_KDF_ARGON2, GCRY_KDF_ARGON2ID, param, 4, pass, strlen(pass), salt, 32, NULL, 0, NULL, 0)) {
        fail("This account's key method is not available here.");
        return false;
    }
    bool ok = !gcry_kdf_compute(hd, NULL) && !gcry_kdf_final(hd, 32, out);
    gcry_kdf_close(hd);
    return ok;
}

static bool expand(const uint8_t master[32], const char *info, uint8_t out[32]) {
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
    size_t n = 32;
    bool ok = c && EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_CTX_set_hkdf_mode(c, EVP_PKEY_HKDEF_MODE_EXPAND_ONLY) > 0
        && EVP_PKEY_CTX_set_hkdf_md(c, EVP_sha256()) > 0 && EVP_PKEY_CTX_set1_hkdf_key(c, master, 32) > 0
        && EVP_PKEY_CTX_add1_hkdf_info(c, (const uint8_t *)info, (int)strlen(info)) > 0 && EVP_PKEY_derive(c, out, &n) > 0;
    EVP_PKEY_CTX_free(c);
    return ok;
}

// When anything in the account last changed, as the server counts it, or 0.
static gint64 revision(const char *api, const char *token) {
    char *url = g_strdup_printf("%s/accounts/revision-date", api);
    guint status = 0;
    hushed = true;
    char *said = fetch("GET", url, NULL, NULL, token, NULL, &status);
    hushed = false;
    gint64 at = said && status == 200 ? g_ascii_strtoll(said, NULL, 10) : 0;
    g_free(said); g_free(url);
    return at;
}

// The right to write to the vault lasts an hour. Gets a new one when it has run out.
static void renew(void) {
    if (!hold.refresh || g_get_real_time() < hold.until) return;
    char *url = g_strdup_printf("%s/connect/token", hold.identity);
    char *body = soup_form_encode("grant_type", "refresh_token", "client_id", "cli", "refresh_token", hold.refresh, NULL);
    guint status = 0;
    hushed = true;
    JSCValue *reply = ask(url, "application/x-www-form-urlencoded", body, NULL, NULL, &status);
    hushed = false;
    char *token = status == 200 ? text(reply, "access_token") : NULL, *next = token ? text(reply, "refresh_token") : NULL;
    if (token) {
        g_free(hold.token); hold.token = token;
        hold.until = g_get_real_time() + (number(reply, "expires_in", 3600) - 60) * G_USEC_PER_SEC;
    }
    if (next) { g_free(hold.refresh); hold.refresh = next; }
    if (reply) g_object_unref(reply);
    OPENSSL_cleanse(body, strlen(body));
    g_free(url); g_free(body);
}

static void put(JSCValue *o, const char *name, const char *plain) {
    char *sealed = seal(plain, &hold.user);
    JSCValue *v = jsc_value_new_string(json, sealed);
    jsc_value_object_set_property(o, name, v);
    g_object_unref(v);
    g_free(sealed);
}

#include "passkeys.h"

static void free_uri(gpointer p) { Uri *u = p; g_free(u->uri); g_free(u); }

static void free_login(gpointer p) {
    Login *l = p;
    if (l->pass) OPENSSL_cleanse(l->pass, strlen(l->pass));
    if (l->totp) OPENSSL_cleanse(l->totp, strlen(l->totp));
    g_free(l->name); g_free(l->user); g_free(l->pass); g_free(l->totp);
    g_ptr_array_unref(l->uris);
    g_free(l);
}

static void read_vault(JSCValue *sync, const Key *user) {
    JSCValue *profile = field(sync, "profile");
    EVP_PKEY *rsa = NULL;
    char *sealed = text(profile, "privateKey");
    size_t n = 0;
    uint8_t *der = open_string(sealed, user, &n);
    if (der) {
        const uint8_t *p = der;
        PKCS8_PRIV_KEY_INFO *info = d2i_PKCS8_PRIV_KEY_INFO(NULL, &p, (long)n);
        if (info) { rsa = EVP_PKCS82PKEY(info); PKCS8_PRIV_KEY_INFO_free(info); }
        OPENSSL_cleanse(der, n);
        g_free(der);
    }
    g_free(sealed);
    GHashTable *orgs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    JSCValue *list = field(profile, "organizations");
    int count = list ? number(list, "length", 0) : 0;
    for (int i = 0; i < count; i++) {
        JSCValue *o = jsc_value_object_get_property_at_index(list, (guint)i);
        char *id = text(o, "id"), *key = text(o, "key");
        Key k;
        if (id && open_org_key(key, rsa, &k)) { g_hash_table_insert(orgs, id, g_memdup2(&k, sizeof k)); id = NULL; }
        g_free(id); g_free(key);
        g_object_unref(o);
    }
    if (list) g_object_unref(list);
    if (profile) g_object_unref(profile);
    EVP_PKEY_free(rsa);

    JSCValue *ciphers = field(sync, "ciphers");
    count = ciphers ? number(ciphers, "length", 0) : 0;
    for (int i = 0; i < count; i++) {
        JSCValue *c = jsc_value_object_get_property_at_index(ciphers, (guint)i);
        JSCValue *login = field(c, "login");
        char *org = text(c, "organizationId"), *gone = text(c, "deletedDate"), *own = text(c, "key");
        const Key *with = org ? g_hash_table_lookup(orgs, org) : user;
        Key item;
        if (with && own) with = open_key(own, with, &item) ? &item : NULL;
        if (login && with && !gone && number(c, "type", 0) == 1) {
            Login *l = g_new0(Login, 1);
            l->name = open_text(c, "name", with);
            l->user = open_text(login, "username", with);
            l->pass = open_text(login, "password", with);
            l->totp = open_text(login, "totp", with);
            l->uris = g_ptr_array_new_with_free_func(free_uri);
            JSCValue *uris = field(login, "uris");
            int un = uris ? number(uris, "length", 0) : 0;
            for (int j = 0; j < un; j++) {
                JSCValue *u = jsc_value_object_get_property_at_index(uris, (guint)j);
                char *t = open_text(u, "uri", with);
                if (t) { Uri *x = g_new(Uri, 1); x->uri = t; x->match = number(u, "match", 0); g_ptr_array_add(l->uris, x); }
                g_object_unref(u);
            }
            if (uris) g_object_unref(uris);
            g_ptr_array_add(logins, l);
            read_passkeys(login, with, c, l->name, number(c, "reprompt", 0) != 0);
        }
        g_free(org); g_free(gone); g_free(own);
        if (login) g_object_unref(login);
        g_object_unref(c);
    }
    if (ciphers) g_object_unref(ciphers);
    g_hash_table_unref(orgs);
}

static void save_state(void) {
    gsize n;
    char *data = g_key_file_to_data(state, &n, NULL);
    g_file_set_contents_full(state_file, data, (gssize)n, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_free(data);
}

// Which second factor to ask for. Returns true when a code was asked for.
static bool second_factor(JSCValue *reply, const char *identity, const char *api, const char *email, const char *hash) {
    (void)identity;
    char *code = text(reply, "error");
    bool device = code && !strcmp(code, "device_error");
    g_free(code);
    if (device) { printf("code -1 your email\n"); return true; }
    JSCValue *kinds = field(reply, "twoFactorProviders2");
    if (!kinds) return false;
    // Presence is what counts: most of them come with null for a value.
    if (jsc_value_object_has_property(kinds, "0")) printf("code 0 your authenticator app\n");
    else if (jsc_value_object_has_property(kinds, "3")) printf("code 3 your YubiKey\n");
    else if (jsc_value_object_has_property(kinds, "1")) {
        char *url = g_strdup_printf("%s/two-factor/send-email-login", api);
        char *e = flat(email), *device_id = g_key_file_get_string(state, "device", "id", NULL);
        char *body = g_strdup_printf("{\"email\":\"%s\",\"masterPasswordHash\":\"%s\",\"deviceIdentifier\":\"%s\"}", e, hash, device_id);
        SoupMessage *m = soup_message_new("POST", url);
        soup_message_add_flags(m, SOUP_MESSAGE_NO_REDIRECT);
        GBytes *b = g_bytes_new(body, strlen(body));
        soup_message_set_request_body_from_bytes(m, "application/json", b);
        g_bytes_unref(b);
        GBytes *answer = soup_session_send_and_read(http, m, NULL, NULL);
        if (answer) g_bytes_unref(answer);
        g_object_unref(m);
        g_free(url); g_free(e); g_free(body); g_free(device_id);
        printf("code 1 your email\n");
    } else fail("This account's second step (Duo or a passkey) does not work here. Add an authenticator app to it.");
    g_object_unref(kinds);
    return true;
}

static void sign_in(char **a) {
    char *server = a[0], *pass = a[2], *code = a[3];
    int kind = atoi(a[4]);
    char *email = g_utf8_strdown(g_strstrip(a[1]), -1);
    char *identity, *api;
    g_strchomp(server);
    while (g_str_has_suffix(server, "/")) server[strlen(server) - 1] = 0;
    if (!g_str_has_prefix(server, "https://") && !g_str_has_prefix(server, "http://127.0.0.1:")) {
        fail("The server address must start with https://");
        g_free(email);
        return;
    }
    if (!strcmp(server, "https://bitwarden.com") || !strcmp(server, "https://bitwarden.eu")) {
        identity = g_strdup_printf("https://identity.%s", server + 8);
        api = g_strdup_printf("https://api.%s", server + 8);
    } else { identity = g_strdup_printf("%s/identity", server); api = g_strdup_printf("%s/api", server); }

    guint status = 0;
    uint8_t master[32], hash[32];
    Key stretched, user;
    char *token = NULL, *refresh = NULL, *sealed = NULL, *hashed = NULL;
    gint64 until = 0;
    JSCValue *reply = NULL, *pre = NULL;
    char *url = g_strdup_printf("%s/accounts/prelogin", identity);
    JSCValue *who = jsc_value_new_object(json, NULL, NULL), *mail = jsc_value_new_string(json, email);
    jsc_value_object_set_property(who, "email", mail);
    char *body = jsc_value_to_json(who, 0);
    g_object_unref(who); g_object_unref(mail);
    pre = ask(url, "application/json", body, NULL, NULL, &status);
    g_free(url); g_free(body);
    if (!pre) goto out;
    if (status != 200) { fail("The Bitwarden server refused the sign-in."); g_clear_object(&pre); goto out; }
    bool made = master_key(pre, email, pass, master);
    if (!made) goto out;
    // The server only ever sees this hash of the master key, never the key or the password.
    PKCS5_PBKDF2_HMAC((const char *)master, 32, (const uint8_t *)pass, (int)strlen(pass), 1, EVP_sha256(), 32, hash);
    hashed = g_base64_encode(hash, 32);
    if (!expand(master, "enc", stretched.enc) || !expand(master, "mac", stretched.mac)) { fail("The key could not be made."); goto out; }

    char *device = g_key_file_get_string(state, "device", "id", NULL);
    if (!device) {
        device = g_uuid_string_random();
        g_key_file_set_string(state, "device", "id", device);
        save_state();
    }
    char *group = g_strdup_printf("%s %s", server, email);
    char *remembered = g_key_file_get_string(state, group, "remember", NULL);
    GHashTable *form = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(form, "grant_type", "password");
    g_hash_table_insert(form, "username", email);
    g_hash_table_insert(form, "password", hashed);
    g_hash_table_insert(form, "scope", "api offline_access");
    g_hash_table_insert(form, "client_id", "cli");
    g_hash_table_insert(form, "deviceType", "8");
    g_hash_table_insert(form, "deviceIdentifier", device);
    g_hash_table_insert(form, "deviceName", "Platelet");
    char provider[12];
    snprintf(provider, sizeof provider, "%d", kind);
    if (*code && kind < 0) g_hash_table_insert(form, "newDeviceOtp", code);
    else if (*code) {
        g_hash_table_insert(form, "twoFactorToken", code);
        g_hash_table_insert(form, "twoFactorProvider", provider);
        g_hash_table_insert(form, "twoFactorRemember", "1");
    } else if (remembered) {
        g_hash_table_insert(form, "twoFactorToken", remembered);
        g_hash_table_insert(form, "twoFactorProvider", "5");
        g_hash_table_insert(form, "twoFactorRemember", "0");
    }
    body = soup_form_encode_hash(form);
    g_hash_table_unref(form);
    url = g_strdup_printf("%s/connect/token", identity);
    reply = ask(url, "application/x-www-form-urlencoded", body, NULL, email, &status);
    OPENSSL_cleanse(body, strlen(body));
    g_free(url); g_free(body); g_free(device);
    if (reply && status == 200) {
        char *remember = text(reply, "twoFactorToken");
        if (remember) { g_key_file_set_string(state, group, "remember", remember); save_state(); g_free(remember); }
        token = text(reply, "access_token");
        refresh = text(reply, "refresh_token");
        until = g_get_real_time() + (number(reply, "expires_in", 3600) - 60) * G_USEC_PER_SEC;
        sealed = text(reply, "key");
    } else if (reply) {
        if (remembered && !*code) { g_key_file_remove_group(state, group, NULL); save_state(); }
        if (!second_factor(reply, identity, api, email, hashed)) {
            JSCValue *model = field(reply, "errorModel");
            char *why = text(model, "message");
            fail(why ? why : "The Bitwarden server refused the sign-in.");
            g_free(why);
            if (model) g_object_unref(model);
        }
    }
    g_free(group); g_free(remembered);
    if (!token) goto out;
    gint64 changed = revision(api, token);
    url = g_strdup_printf("%s/sync?excludeDomains=true", api);
    JSCValue *sync = ask(url, NULL, NULL, token, NULL, &status);
    g_free(url);
    if (!sync) goto out;
    if (!sealed) {
        JSCValue *profile = field(sync, "profile");
        sealed = text(profile, "key");
        if (profile) g_object_unref(profile);
    }
    if (status != 200) fail("The vault could not be fetched.");
    else if (!open_key(sealed, &stretched, &user)) fail("This vault uses an encryption Platelet does not know.");
    else {
        g_ptr_array_set_size(logins, 0);
        g_ptr_array_set_size(passkeys, 0);
        read_vault(sync, &user);
        g_free(hold.api); g_free(hold.token); g_free(hold.identity); g_free(hold.refresh); g_free(hold.email); g_free(hold.sealed);
        g_clear_object(&hold.pre);
        hold.api = g_strdup(api); hold.token = g_strdup(token); hold.user = user;
        hold.revision = changed; hold.looked = g_get_monotonic_time();
        hold.identity = g_strdup(identity); hold.refresh = g_strdup(refresh); hold.until = until;
        hold.email = g_strdup(email); hold.sealed = g_strdup(sealed); hold.pre = g_object_ref(pre);
        printf("open %u\n", logins->len);
    }
    g_object_unref(sync);
out:
    if (reply) g_object_unref(reply);
    if (pre) g_object_unref(pre);
    OPENSSL_cleanse(master, sizeof master);
    OPENSSL_cleanse(&stretched, sizeof stretched);
    OPENSSL_cleanse(&user, sizeof user);
    if (token) OPENSSL_cleanse(token, strlen(token));
    if (hashed) OPENSSL_cleanse(hashed, strlen(hashed));
    g_free(token); g_free(refresh); g_free(sealed); g_free(hashed); g_free(identity); g_free(api); g_free(email);
}

// Bitwarden's rules for whether a saved address fits the page's host.
static bool fits(const Uri *u, const char *host) {
    char *full = strstr(u->uri, "://") ? g_strdup(u->uri) : g_strdup_printf("https://%s", u->uri);
    char *page = g_strdup_printf("https://%s/", host);
    GUri *g = g_uri_parse(full, G_URI_FLAGS_NONE, NULL);
    const char *there = g ? g_uri_get_host(g) : NULL;
    bool ok = false;
    if (u->match == 0 && there) {
        const char *a = soup_tld_get_base_domain(there, NULL), *b = soup_tld_get_base_domain(host, NULL);
        ok = a && b ? !g_ascii_strcasecmp(a, b) : !g_ascii_strcasecmp(there, host);
    } else if (u->match == 1 && there) ok = !g_ascii_strcasecmp(there, host);
    // The page's path is not known here, so only a rule on the host's part can match.
    else if (u->match == 2 || u->match == 3) ok = there && !g_ascii_strcasecmp(there, host);
    else if (u->match == 4) ok = g_regex_match_simple(u->uri, page, G_REGEX_CASELESS, 0);
    if (g) g_uri_unref(g);
    g_free(full); g_free(page);
    return ok;
}

#include "otp.h"

static void find(const char *host) {
    for (guint i = 0; i < logins->len; i++) {
        Login *l = logins->pdata[i];
        for (guint j = 0; j < l->uris->len; j++) if (fits(l->uris->pdata[j], host)) {
            char *n = flat(l->name), *u = flat(l->user), *p = flat(l->pass);
            // The last part says that there is a one-time code to be had as well.
            printf("login %s\t%s\t%s%s\n", n, u, p, l->totp && *l->totp ? "\t1" : "");
            OPENSSL_cleanse(p, strlen(p));
            g_free(n); g_free(u); g_free(p);
            break;
        }
    }
    printf("end\n");
}

// Whether `want`, folded already, is in `s`.
static bool holds(const char *s, const char *want) {
    if (!*want) return true;
    if (!s) return false;
    char *f = g_utf8_casefold(s, -1);
    bool in = strstr(f, want) != NULL;
    g_free(f);
    return in;
}

// Every login whose name, user name or an address has `want` in it, for the window with all passwords. Each is
// told by its place in the vault, with its first address, and without the password.
static void search(const char *want) {
    char *w = g_utf8_casefold(want, -1);
    guint n = 0;
    for (guint i = 0; i < logins->len && n < 500; i++) {
        Login *l = logins->pdata[i];
        bool hit = holds(l->name, w) || holds(l->user, w);
        for (guint j = 0; !hit && j < l->uris->len; j++) hit = holds(((Uri *)l->uris->pdata[j])->uri, w);
        if (!hit) continue;
        char *name = flat(l->name), *user = flat(l->user), *at = flat(l->uris->len ? ((Uri *)l->uris->pdata[0])->uri : "");
        printf("item %u\t%s\t%s\t%s%s\n", i, name, user, at, l->totp && *l->totp ? "\t1" : "");
        g_free(name); g_free(user); g_free(at);
        n++;
    }
    g_free(w);
    printf("end\n");
}

// The password or the one-time code of the login at that place, as `search` told it.
static void secret_at(const char *place, bool code) {
    char *end = NULL;
    guint64 i = g_ascii_strtoull(place, &end, 10);
    Login *l = end != place && i < logins->len ? logins->pdata[i] : NULL;
    char *out = !l ? NULL : code ? (l->totp && *l->totp ? one_time(l->totp, g_get_real_time() / G_USEC_PER_SEC) : NULL) : flat(l->pass);
    printf("secret %s\n", out ? out : "");
    if (out) { OPENSSL_cleanse(out, strlen(out)); g_free(out); }
}

// The one-time code of a sign-in that `find` gave for this host.
static void tell_code(const char *host, const char *name, const char *user) {
    for (guint i = 0; i < logins->len; i++) {
        Login *l = logins->pdata[i];
        if (!l->totp || g_strcmp0(l->name ? l->name : "", name) || g_strcmp0(l->user ? l->user : "", user)) continue;
        for (guint j = 0; j < l->uris->len; j++) if (fits(l->uris->pdata[j], host)) {
            char *code = one_time(l->totp, g_get_real_time() / G_USEC_PER_SEC);
            printf("code %s\n", code ? code : "");
            if (code) OPENSSL_cleanse(code, strlen(code));
            g_free(code);
            return;
        }
    }
    printf("code \n");
}

// Whether a sign-in is new, saved already, or saved with another password.
static void offer(const char *host, const char *user, const char *pass) {
    const char *what = "new";
    for (guint i = 0; i < logins->len; i++) {
        Login *l = logins->pdata[i];
        for (guint j = 0; j < l->uris->len; j++) if (fits(l->uris->pdata[j], host) && (!*user || !g_strcmp0(l->user, user))) {
            if (!g_strcmp0(l->pass, pass)) { printf("known\n"); return; }
            what = "changed";
        }
    }
    printf("%s\n", what);
}

// Adds a login. It is sealed here, so the server learns neither the site nor the name.
static void keep(const char *host, const char *user, const char *pass) {
    if (!hold.token) { fail("The vault is locked."); return; }
    JSCValue *c = jsc_value_new_from_json(json, "{\"type\":1,\"organizationId\":null,\"folderId\":null,\"notes\":null,\"favorite\":false,\"reprompt\":0,\"login\":{\"totp\":null,\"uris\":[{\"match\":null}]}}");
    JSCValue *l = jsc_value_object_get_property(c, "login"), *list = jsc_value_object_get_property(l, "uris"), *one = jsc_value_object_get_property_at_index(list, 0);
    char *uri = g_strdup_printf("https://%s", host), *url = g_strdup_printf("%s/ciphers", hold.api);
    put(c, "name", host); put(l, "username", user); put(l, "password", pass); put(one, "uri", uri);
    char *body = jsc_value_to_json(c, 0);
    guint status = 0;
    renew();
    JSCValue *reply = ask(url, "application/json", body, hold.token, NULL, &status);
    if (reply && status == 200) {
        Login *n = g_new0(Login, 1);
        Uri *u = g_new0(Uri, 1);
        u->uri = g_strdup(uri);
        n->name = g_strdup(host); n->user = g_strdup(user); n->pass = g_strdup(pass);
        n->uris = g_ptr_array_new_with_free_func(free_uri);
        g_ptr_array_add(n->uris, u);
        g_ptr_array_add(logins, n);
        printf("kept\n");
    } else if (reply) fail(status == 401 ? "The sign-in to Bitwarden has run out. Lock the vault and open it again." : "The Bitwarden server did not take it.");
    if (reply) g_object_unref(reply);
    g_free(body); g_free(uri); g_free(url);
    g_object_unref(one); g_object_unref(list); g_object_unref(l); g_object_unref(c);
}

#include "secrets.h"

int sync_main(int argc, char **argv);

int main(int argc, char **argv) {
    prctl(PR_SET_DUMPABLE, 0);
    // Only pages in use: the JavaScript engine sets aside over a gigabyte that it never touches.
    mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT);
    gcry_check_version(NULL);
    gcry_control(GCRYCTL_DISABLE_SECMEM, 0);
    gcry_control(GCRYCTL_INITIALIZATION_FINISHED, 0);
    if (argc > 1 && !strcmp(argv[1], "sync")) return sync_main(argc, argv);
    const char *profile = g_getenv("PLATELET_PROFILE");
    char *place = profile && *profile ? g_strdup_printf("platelet-%s", profile) : g_strdup("platelet");
    char *dir = g_build_filename(g_get_user_data_dir(), place, NULL);
    g_mkdir_with_parents(dir, 0700);
    state_file = g_build_filename(dir, "vault", NULL);
    state = g_key_file_new();
    g_key_file_load_from_file(state, state_file, G_KEY_FILE_NONE, NULL);
    http = new_session(30, "Platelet/0.1");
    json = jsc_context_new();
    logins = g_ptr_array_new_with_free_func(free_login);
    passkeys = g_ptr_array_new_with_free_func(free_passkey);
    static char line[65536];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "login ", 6)) {
            char **a = g_strsplit(line + 6, "\t", 5);
            if (g_strv_length(a) == 5) {
                for (int i = 0; i < 5; i++) unflat(a[i]);
                sign_in(a);
                OPENSSL_cleanse(a[2], strlen(a[2]));
            } else fail("bad request");
            g_strfreev(a);
        } else if (passkey_line(line) || carry_line(line)) {
        } else if (!strncmp(line, "way ", 4)) {
            // Which proxy to use: one by address, one that a file names, or none but that of the settings.
            static char *usual;
            if (!usual) usual = g_strdup(g_getenv("PLATELET_PROXY") ? g_getenv("PLATELET_PROXY") : "");
            const char *to = line + 4;
            if (*to == '@') use_door(to + 1); else g_setenv("PLATELET_PROXY", *to ? to : usual, TRUE);
            g_object_unref(http);
            http = new_session(30, "Platelet/0.1");
        } else if (!strncmp(line, "find ", 5)) find(line + 5);
        else if (!strncmp(line, "search ", 7)) { unflat(line + 7); search(line + 7); }
        else if (!strncmp(line, "secret ", 7)) secret_at(line + 7, false);
        else if (!strncmp(line, "secret-code ", 12)) secret_at(line + 12, true);
        else if (!strncmp(line, "code ", 5)) {
            char **a = g_strsplit(line + 5, "\t", 3);
            if (g_strv_length(a) == 3) {
                for (int i = 0; i < 3; i++) unflat(a[i]);
                tell_code(a[0], a[1], a[2]);
            } else fail("bad request");
            g_strfreev(a);
        }
        else if (!strncmp(line, "offer ", 6) || !strncmp(line, "keep ", 5)) {
            char **a = g_strsplit(strchr(line, ' ') + 1, "\t", 3);
            if (g_strv_length(a) == 3) {
                for (int i = 0; i < 3; i++) unflat(a[i]);
                if (*line == 'o') offer(a[0], a[1], a[2]); else keep(a[0], a[1], a[2]);
                OPENSSL_cleanse(a[2], strlen(a[2]));
            } else fail("bad request");
            g_strfreev(a);
        }
        OPENSSL_cleanse(line, sizeof line);
        fflush(stdout);
    }
    g_ptr_array_unref(logins);
    g_ptr_array_unref(passkeys);
    return 0;
}
