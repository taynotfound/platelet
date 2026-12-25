// The passkeys of `vault.c`: keys that sign a reader in to one site, kept the way Bitwarden keeps
// them (`login.fido2Credentials`, every field sealed), so that its own apps can use them too.
// Private keys are opened only to sign, here, and never leave this process.
//
// The engine has already checked that the page may speak for SITE; HASH is the SHA-256 of the client
// data it wrote. Byte strings are base64url. NEED is 1 when the reader must prove who they are, which
// takes the master password: PASSWORD is checked here against the vault, and only then do the signed
// flags say "user verified". Lines in, each answered by lines that finish with `end`:
//   passkeys SITE LIST                    LIST names allowed keys, parted by spaces; empty means any
//   passkey-new SITE HOST HASH LIST USERID USER DISPLAY SITENAME FINDABLE NEED PASSWORD
//   passkey-use SITE HASH ID NEED PASSWORD
// Lines out: `passkey ID USER DISPLAY ITEM ASKS`, `made ID AUTHDATA PUBLICKEY`, `signed ID AUTHDATA
// SIGNATURE USERID`, `held` (one of LIST is here already), `wrong` (the password), `error TEXT`
#include <openssl/core_names.h>
#include <openssl/ec.h>

// `cipher` is the item it lies in, and `count` how often it was used, if it counts that.
typedef struct { char *id, *site, *user, *shown, *item, *handle, *sealed, *cipher; Key key; guint32 count; bool asks, findable; } Passkey;
static GPtrArray *passkeys;

static void free_passkey(gpointer p) {
    Passkey *k = p;
    OPENSSL_cleanse(&k->key, sizeof k->key);
    g_free(k->id); g_free(k->site); g_free(k->user); g_free(k->shown); g_free(k->item); g_free(k->handle); g_free(k->sealed); g_free(k->cipher);
    g_free(k);
}

static char *to_url64(const uint8_t *data, size_t n) {
    char *s = g_base64_encode(data, n);
    g_strdelimit(s, "+", '-');
    g_strdelimit(s, "/", '_');
    s[strcspn(s, "=")] = 0;
    return s;
}

static uint8_t *from_url64(const char *s, gsize *n) {
    size_t len = strcspn(s, "=");
    GString *t = g_string_new_len(s, (gssize)len);
    for (size_t i = 0; i < len; i++) if (t->str[i] == '-') t->str[i] = '+'; else if (t->str[i] == '_') t->str[i] = '/';
    while (t->len % 4) g_string_append_c(t, '=');
    uint8_t *out = g_base64_decode(t->str, n);
    g_string_free(t, TRUE);
    return out;
}

// Bitwarden writes the id of a key it made as a UUID, and that of any other key as `b64.` and base64url.
static char *id_of(const char *kept) {
    if (g_str_has_prefix(kept, "b64.")) {
        gsize n;
        uint8_t *raw = from_url64(kept + 4, &n);
        char *s = n ? to_url64(raw, n) : NULL;
        g_free(raw);
        return s;
    }
    if (!g_uuid_string_is_valid(kept)) return NULL;
    uint8_t raw[16];
    int at = 0;
    for (const char *c = kept; *c && at < 16; c++) if (*c != '-') { raw[at++] = (uint8_t)(g_ascii_xdigit_value(c[0]) << 4 | g_ascii_xdigit_value(c[1])); c++; }
    return to_url64(raw, 16);
}

// Takes note of the passkeys of one login. Like Bitwarden's apps, this keeps the private key sealed.
static void read_passkeys(JSCValue *login, const Key *with, JSCValue *cipher, const char *item, bool asks) {
    JSCValue *list = field(login, "fido2Credentials");
    int count = list && jsc_value_is_array(list) ? number(list, "length", 0) : 0;
    for (int i = 0; i < count; i++) {
        JSCValue *c = jsc_value_object_get_property_at_index(list, (guint)i);
        char *id = open_text(c, "credentialId", with), *curve = open_text(c, "keyCurve", with), *times = open_text(c, "counter", with);
        char *findable = open_text(c, "discoverable", with);
        Passkey *k = g_new0(Passkey, 1);
        k->id = id ? id_of(id) : NULL;
        k->site = open_text(c, "rpId", with);
        k->user = open_text(c, "userName", with);
        k->shown = open_text(c, "userDisplayName", with);
        char *handle = open_text(c, "userHandle", with);
        if (handle) { gsize n; uint8_t *raw = from_url64(handle, &n); k->handle = to_url64(raw, n); g_free(raw); g_free(handle); }
        k->sealed = text(c, "keyValue");
        k->item = g_strdup(item);
        k->key = *with;
        k->asks = asks;
        k->cipher = text(cipher, "id");
        k->count = times ? (guint32)g_ascii_strtoull(times, NULL, 10) : 0;
        k->findable = !g_strcmp0(findable, "true");
        if (k->id && k->site && k->sealed && !g_strcmp0(curve, "P-256")) g_ptr_array_add(passkeys, k);
        else free_passkey(k);
        g_free(id); g_free(curve); g_free(times); g_free(findable);
        g_object_unref(c);
    }
    if (list) g_object_unref(list);
}

static bool listed(const char *list, const char *id) {
    char **ids = g_strsplit(list, " ", -1);
    bool found = g_strv_contains((const char *const *)ids, id);
    g_strfreev(ids);
    return found;
}

static void read_vault(JSCValue *sync, const Key *user);

// Fetches the vault again when something in it has changed elsewhere, such as a passkey made on a phone.
// Asked before each sign-in, but not more than twice a minute. What goes wrong here is not told:
// the vault as it was a while ago is still good.
static void freshen(void) {
    if (!hold.token || g_get_monotonic_time() - hold.looked < 30 * G_USEC_PER_SEC) return;
    // Nobody wants to look at an empty card for long because a server does not answer.
    soup_session_set_timeout(http, 5);
    renew();
    gint64 at = revision(hold.api, hold.token);
    if (at > hold.revision) {
        char *url = g_strdup_printf("%s/sync?excludeDomains=true", hold.api);
        guint status = 0;
        soup_session_set_timeout(http, 30);
        hushed = true;
        JSCValue *sync = ask(url, NULL, NULL, hold.token, NULL, &status), *profile = status == 200 ? field(sync, "profile") : NULL;
        char *sealed = profile ? text(profile, "key") : NULL;
        // Another master password may mean another key, which only a new sign-in can open.
        if (sealed && !strcmp(sealed, hold.sealed)) {
            g_ptr_array_set_size(logins, 0);
            g_ptr_array_set_size(passkeys, 0);
            read_vault(sync, &hold.user);
            hold.revision = at;
        }
        hushed = false;
        g_free(sealed); g_free(url);
        if (profile) g_object_unref(profile);
        if (sync) g_object_unref(sync);
    }
    soup_session_set_timeout(http, 30);
    hold.looked = g_get_monotonic_time();
}

static void set_text(JSCValue *o, const char *name, const char *s) {
    JSCValue *v = jsc_value_new_string(json, s);
    jsc_value_object_set_property(o, name, v);
    g_object_unref(v);
}

// Puts `sealed` in the place of the count of the key `id` in `login`, which has the names of its fields in small
// or, in what the server keeps, in large letters. The count that is there must be `count`.
static bool set_count(JSCValue *login, const Passkey *k, const char *sealed) {
    JSCValue *list = login ? field(login, "fido2Credentials") : NULL;
    int all = list && jsc_value_is_array(list) ? number(list, "length", 0) : 0, done = 0;
    for (int i = 0; i < all; i++) {
        JSCValue *c = jsc_value_object_get_property_at_index(list, (guint)i);
        char *kept = open_text(c, "credentialId", &k->key), *id = kept ? id_of(kept) : NULL, *times = open_text(c, "counter", &k->key);
        if (id && !strcmp(id, k->id) && times && g_ascii_strtoull(times, NULL, 10) == k->count) {
            set_text(c, jsc_value_object_has_property(c, "Counter") ? "Counter" : "counter", sealed);
            done++;
        }
        g_free(kept); g_free(id); g_free(times);
        g_object_unref(c);
    }
    if (list) g_object_unref(list);
    return done == 1;
}

// Counts a use of `k` in the vault. The whole item has to go back for that, so it is fetched anew, and what comes
// is sent as it came, with fields this program has never heard of, but for that one number. The server is told
// which version this was made from and turns it down when there is a newer one.
static bool count_use(Passkey *k) {
    if (!hold.token || !k->cipher || !g_uuid_string_is_valid(k->cipher) || k->count == G_MAXUINT32) { fail("This passkey counts its uses, and its item in the vault cannot be changed."); return false; }
    char *url = g_strdup_printf("%s/ciphers/%s", hold.api, k->cipher);
    bool ok = false;
    renew();
    for (int go = 0; go < 2 && !ok; go++) {
        guint status = 0;
        JSCValue *c = ask(url, NULL, NULL, hold.token, NULL, &status);
        if (!c) break;
        JSCValue *login = field(c, "login"), *data = field(c, "data");
        char *when = text(c, "revisionDate"), *next = NULL, *sealed = NULL, *body = NULL;
        // Another device may have used the key since. Its count is the one to go on from.
        JSCValue *list = login ? field(login, "fido2Credentials") : NULL;
        int all = list && jsc_value_is_array(list) ? number(list, "length", 0) : 0;
        for (int i = 0; i < all; i++) {
            JSCValue *one = jsc_value_object_get_property_at_index(list, (guint)i);
            char *kept = open_text(one, "credentialId", &k->key), *id = kept ? id_of(kept) : NULL, *times = open_text(one, "counter", &k->key);
            if (id && times && !strcmp(id, k->id)) k->count = MAX(k->count, (guint32)MIN(g_ascii_strtoull(times, NULL, 10), G_MAXUINT32 - 1));
            g_free(kept); g_free(id); g_free(times);
            g_object_unref(one);
        }
        if (list) g_object_unref(list);
        next = g_strdup_printf("%u", k->count + 1);
        sealed = seal(next, &k->key);
        bool good = status == 200 && when && login && set_count(login, k, sealed);
        // Newer servers also give the item as they keep it, as text. If they get that back it is all they look at.
        if (good && data && jsc_value_is_string(data)) {
            char *inner = jsc_value_to_string(data);
            JSCValue *kept = jsc_value_new_from_json(json, inner);
            jsc_context_clear_exception(json);
            good = kept && jsc_value_is_object(kept) && set_count(kept, k, sealed);
            if (good) { char *t = jsc_value_to_json(kept, 0); set_text(c, "data", t); g_free(t); }
            if (kept) g_object_unref(kept);
            g_free(inner);
        } else if (good && data) jsc_value_object_delete_property(c, "data"); // the same fields once more, in a form they do not take
        if (good) {
            // Attachments are listed one way in answers and wanted another way in requests. Left out, they stay as they are.
            jsc_value_object_delete_property(c, "attachments");
            set_text(c, "lastKnownRevisionDate", when);
            body = jsc_value_to_json(c, 0);
            hushed = true;
            JSCValue *reply = ask_by("PUT", url, "application/json", body, hold.token, NULL, &status);
            hushed = false;
            ok = reply && status == 200;
            if (reply) g_object_unref(reply);
        } else go = 2;
        g_free(when); g_free(next); g_free(sealed); g_free(body);
        if (login) g_object_unref(login);
        if (data) g_object_unref(data);
        g_object_unref(c);
    }
    g_free(url);
    if (ok) k->count++;
    else fail("This passkey counts its uses, and Bitwarden did not take the new count. Nothing was signed.");
    return ok;
}

static void list_passkeys(char **a) {
    freshen();
    for (guint i = 0; i < passkeys->len; i++) {
        Passkey *k = passkeys->pdata[i];
        if (strcmp(k->site, a[0]) || (*a[1] ? !listed(a[1], k->id) : !k->findable)) continue;
        char *u = flat(k->user), *d = flat(k->shown), *n = flat(k->item);
        printf("passkey %s\t%s\t%s\t%s\t%d\n", k->id, u, d, n, k->asks);
        g_free(u); g_free(d); g_free(n);
    }
}

// Whether this is the master password: only it opens the vault's key.
static bool is_password(const char *pass) {
    uint8_t master[32];
    Key stretched, user;
    bool ok = *pass && hold.pre && master_key(hold.pre, hold.email, pass, master) && expand(master, "enc", stretched.enc)
        && expand(master, "mac", stretched.mac) && open_key(hold.sealed, &stretched, &user) && !CRYPTO_memcmp(&user, &hold.user, sizeof user);
    OPENSSL_cleanse(master, sizeof master);
    OPENSSL_cleanse(&stretched, sizeof stretched);
    OPENSSL_cleanse(&user, sizeof user);
    return ok;
}

// What is signed first: the site, then flags for "the reader was here", "the reader proved who they are"
// and "this key is kept in more than one place", then a count of uses, which stays at zero for keys made here, as in Bitwarden.
static GByteArray *auth_data(const char *site, bool proven, bool with_key, guint32 count) {
    uint8_t head[37] = { 0 };
    unsigned n = 32;
    EVP_Digest(site, strlen(site), head, &n, EVP_sha256(), NULL);
    head[32] = 0x01 | 0x08 | 0x10 | (proven ? 0x04 : 0) | (with_key ? 0x40 : 0);
    for (int i = 0; i < 4; i++) head[33 + i] = (uint8_t)(count >> (24 - 8 * i));
    GByteArray *out = g_byte_array_new();
    g_byte_array_append(out, head, sizeof head);
    return out;
}

static void use_passkey(char **a) {
    Passkey *k = NULL;
    for (guint i = 0; i < passkeys->len && !k; i++) {
        Passkey *one = passkeys->pdata[i];
        if (!strcmp(one->id, a[2]) && !strcmp(one->site, a[0])) k = one;
    }
    if (!k) { fail("This passkey is no longer in the vault."); return; }
    bool proven = is_password(a[4]);
    if (!proven && (*a[4] || *a[3] == '1' || k->asks)) { printf("wrong\n"); return; }
    gsize hn;
    uint8_t *hash = from_url64(a[1], &hn);
    size_t n = 0, dn = 0;
    uint8_t *kept = open_string(k->sealed, &k->key, &n), *der = NULL;
    EVP_PKEY *key = NULL;
    if (kept) {
        der = from_url64((char *)kept, &dn);
        const uint8_t *p = der;
        PKCS8_PRIV_KEY_INFO *info = d2i_PKCS8_PRIV_KEY_INFO(NULL, &p, (long)dn);
        if (info) { key = EVP_PKCS82PKEY(info); PKCS8_PRIV_KEY_INFO_free(info); }
        OPENSSL_cleanse(der, dn); OPENSSL_cleanse(kept, n);
        g_free(der); g_free(kept);
    }
    char group[32] = "";
    if (key) EVP_PKEY_get_utf8_string_param(key, OSSL_PKEY_PARAM_GROUP_NAME, group, sizeof group, NULL);
    bool sound = key && hn == 32 && !strcmp(group, "prime256v1");
    // The new count is saved before anything is signed with it: a site that sees one twice may lock the account.
    if (sound && k->count && !count_use(k)) { EVP_PKEY_free(key); g_free(hash); return; }
    GByteArray *data = auth_data(k->site, proven, false, k->count);
    uint8_t sig[128];
    size_t sn = sizeof sig, whole = data->len;
    g_byte_array_append(data, hash, (guint)hn);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    if (sound && EVP_DigestSignInit(c, NULL, EVP_sha256(), NULL, key) > 0 && EVP_DigestSign(c, sig, &sn, data->data, data->len) > 0) {
        char *d = to_url64(data->data, whole), *s = to_url64(sig, sn);
        printf("signed %s\t%s\t%s\t%s\n", k->id, d, s, k->handle ? k->handle : "");
        g_free(d); g_free(s);
    } else fail("This passkey is damaged and cannot sign.");
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(key);
    g_byte_array_unref(data);
    g_free(hash);
}

// Makes a passkey and puts it into the vault as an item of its own. Adding it to a login that is there would
// mean sending that whole login back, and whatever this program left out of it would be gone.
static void make_passkey(char **a) {
    char *site = a[0], *host = a[1], *list = a[3], *handle = a[4], *user = a[5], *shown = a[6], *name = a[7];
    if (!hold.token) { fail("The vault is locked."); return; }
    bool proven = is_password(a[10]);
    if (!proven && (*a[10] || *a[9] == '1')) { printf("wrong\n"); return; }
    freshen();
    for (guint i = 0; i < passkeys->len; i++) {
        Passkey *k = passkeys->pdata[i];
        if (!strcmp(k->site, site) && listed(list, k->id)) { printf("held\n"); return; }
    }
    EVP_PKEY *key = EVP_EC_gen("P-256");
    PKCS8_PRIV_KEY_INFO *info = key ? EVP_PKEY2PKCS8(key) : NULL;
    uint8_t *der = NULL, *spki = NULL, point[65];
    size_t pn = 0;
    int dn = info ? i2d_PKCS8_PRIV_KEY_INFO(info, &der) : 0, kn = key ? i2d_PUBKEY(key, &spki) : 0;
    PKCS8_PRIV_KEY_INFO_free(info);
    if (dn <= 0 || kn <= 0 || !EVP_PKEY_get_octet_string_param(key, OSSL_PKEY_PARAM_PUB_KEY, point, sizeof point, &pn) || pn != 65 || point[0] != 4) {
        fail("The passkey could not be made.");
        if (der) OPENSSL_clear_free(der, (size_t)dn);
        OPENSSL_free(spki);
        EVP_PKEY_free(key);
        return;
    }
    EVP_PKEY_free(key);
    char *uuid = g_uuid_string_random(), *id = id_of(uuid), *value = to_url64(der, (size_t)dn);
    OPENSSL_clear_free(der, (size_t)dn);

    JSCValue *c = jsc_value_new_from_json(json, "{\"type\":1,\"organizationId\":null,\"folderId\":null,\"notes\":null,\"favorite\":false,\"reprompt\":0,"
        "\"login\":{\"password\":null,\"totp\":null,\"uris\":[{\"match\":null}],\"fido2Credentials\":[{}]}}");
    JSCValue *l = jsc_value_object_get_property(c, "login"), *uris = jsc_value_object_get_property(l, "uris"), *uri = jsc_value_object_get_property_at_index(uris, 0);
    JSCValue *all = jsc_value_object_get_property(l, "fido2Credentials"), *f = jsc_value_object_get_property_at_index(all, 0);
    char *at = g_strdup_printf("https://%s", host), *url = g_strdup_printf("%s/ciphers", hold.api);
    put(c, "name", site); put(l, "username", user); put(uri, "uri", at);
    put(f, "credentialId", uuid); put(f, "keyType", "public-key"); put(f, "keyAlgorithm", "ECDSA"); put(f, "keyCurve", "P-256");
    put(f, "keyValue", value); put(f, "rpId", site); put(f, "rpName", name); put(f, "counter", "0"); put(f, "userHandle", handle);
    put(f, "userName", user); put(f, "userDisplayName", shown); put(f, "discoverable", *a[8] == '1' ? "true" : "false");
    GDateTime *now = g_date_time_new_now_utc();
    char *day = g_date_time_format(now, "%Y-%m-%dT%H:%M:%S.000Z");
    JSCValue *born = jsc_value_new_string(json, day);
    jsc_value_object_set_property(f, "creationDate", born);
    char *body = jsc_value_to_json(c, 0), *sealed = text(f, "keyValue");
    guint status = 0;
    renew();
    JSCValue *reply = ask(url, "application/json", body, hold.token, NULL, &status);
    if (reply && status == 200) {
        Passkey *k = g_new0(Passkey, 1);
        k->id = g_strdup(id); k->site = g_strdup(site); k->user = g_strdup(user); k->shown = g_strdup(shown); k->item = g_strdup(site);
        k->handle = g_strdup(handle); k->sealed = g_steal_pointer(&sealed); k->key = hold.user; k->findable = *a[8] == '1';
        g_ptr_array_add(passkeys, k);
        // The key's own part of the signed data: no maker is named (16 zero bytes), then the id, then the
        // public key as the COSE map { 1: 2, 3: -7, -1: 1, -2: x, -3: y }.
        gsize rn;
        uint8_t *raw = from_url64(id, &rn), none[16] = { 0 }, len[2] = { 0, (uint8_t)rn };
        GByteArray *data = auth_data(site, proven, true, 0);
        g_byte_array_append(data, none, 16); g_byte_array_append(data, len, 2); g_byte_array_append(data, raw, (guint)rn);
        g_byte_array_append(data, (const uint8_t *)"\xa5\x01\x02\x03\x26\x20\x01\x21\x58\x20", 10); g_byte_array_append(data, point + 1, 32);
        g_byte_array_append(data, (const uint8_t *)"\x22\x58\x20", 3); g_byte_array_append(data, point + 33, 32);
        char *d = to_url64(data->data, data->len), *p = to_url64(spki, (size_t)kn);
        printf("made %s\t%s\t%s\n", id, d, p);
        g_free(d); g_free(p); g_free(raw);
        g_byte_array_unref(data);
    } else if (reply) fail(status == 401 ? "The sign-in to Bitwarden has run out. Lock the vault and open it again." : "The Bitwarden server did not take it.");
    if (reply) g_object_unref(reply);
    OPENSSL_cleanse(value, strlen(value));
    OPENSSL_free(spki);
    g_date_time_unref(now);
    g_free(uuid); g_free(id); g_free(value); g_free(at); g_free(url); g_free(day); g_free(body); g_free(sealed);
    g_object_unref(born); g_object_unref(f); g_object_unref(all); g_object_unref(uri); g_object_unref(uris); g_object_unref(l); g_object_unref(c);
}

// One line about passkeys. Whatever happens, the answer finishes with `end`.
static bool passkey_line(char *line) {
    static const struct { const char *verb; guint parts; void (*run)(char **); } verbs[] = {
        { "passkeys ", 2, list_passkeys }, { "passkey-new ", 11, make_passkey }, { "passkey-use ", 5, use_passkey },
    };
    for (guint i = 0; i < G_N_ELEMENTS(verbs); i++) if (g_str_has_prefix(line, verbs[i].verb)) {
        char **a = g_strsplit(line + strlen(verbs[i].verb), "\t", -1);
        if (g_strv_length(a) == verbs[i].parts) {
            for (guint j = 0; j < verbs[i].parts; j++) unflat(a[j]);
            verbs[i].run(a);
            OPENSSL_cleanse(a[verbs[i].parts - 1], strlen(a[verbs[i].parts - 1]));
        } else fail("bad request");
        g_strfreev(a);
        printf("end\n");
        return true;
    }
    return false;
}
