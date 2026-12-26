// One-time codes (RFC 6238) from what Bitwarden keeps for them: an otpauth:// address, a steam:// one, or
// the bare secret. The secret never leaves this program; only the code of the moment does.

// Base32 as people copy it, with spaces, dashes and small letters. Gives the number of bytes, 0 if it is none.
static size_t base32(const char *s, uint8_t *out, size_t room) {
    uint32_t bits = 0;
    int have = 0;
    size_t n = 0;
    for (; *s; s++) {
        char c = g_ascii_toupper(*s);
        if (c == ' ' || c == '-' || c == '=') continue;
        int x = c >= 'A' && c <= 'Z' ? c - 'A' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
        if (x < 0 || n >= room) { OPENSSL_cleanse(out, room); return 0; }
        bits = (bits << 5 | (uint32_t)x) & 0xfff;
        if ((have += 5) >= 8) out[n++] = (uint8_t)(bits >> (have -= 8));
    }
    return n;
}

// The code at `now`, in seconds since 1970, or NULL if there is no making one from `kept`.
static char *one_time(const char *kept, gint64 now) {
    char *secret = NULL;
    const EVP_MD *how = EVP_sha1();
    gint64 digits = 6, period = 30;
    bool steam = !g_ascii_strncasecmp(kept, "steam://", 8);
    if (steam) secret = g_strdup(kept + 8);
    else if (!g_ascii_strncasecmp(kept, "otpauth://", 10)) {
        // Only codes that go by the time. Those that count would need the count written back.
        const char *ask = strchr(kept, '?');
        if (g_ascii_strncasecmp(kept + 10, "totp/", 5) || !ask) return NULL;
        GHashTable *q = g_uri_parse_params(ask + 1, -1, "&", G_URI_PARAMS_CASE_INSENSITIVE | G_URI_PARAMS_WWW_FORM, NULL);
        if (!q) return NULL;
        const char *a = g_hash_table_lookup(q, "algorithm"), *d = g_hash_table_lookup(q, "digits"), *p = g_hash_table_lookup(q, "period");
        secret = g_strdup(g_hash_table_lookup(q, "secret"));
        if (a && !g_ascii_strcasecmp(a, "SHA256")) how = EVP_sha256();
        else if (a && !g_ascii_strcasecmp(a, "SHA512")) how = EVP_sha512();
        else if (a && g_ascii_strcasecmp(a, "SHA1")) how = NULL;
        if (d) digits = g_ascii_strtoll(d, NULL, 10);
        if (p) period = g_ascii_strtoll(p, NULL, 10);
        char *held = g_hash_table_lookup(q, "secret");
        if (held) OPENSSL_cleanse(held, strlen(held));
        g_hash_table_unref(q);
    } else secret = g_strdup(kept);

    char *code = NULL;
    uint8_t key[256], sum[EVP_MAX_MD_SIZE], step[8];
    unsigned len = 0;
    size_t n = secret ? base32(secret, key, sizeof key) : 0;
    if (n && how && digits >= 1 && digits <= 9 && period >= 1) {
        guint64 at = GUINT64_TO_BE((guint64)(now / period));
        memcpy(step, &at, 8);
        if (HMAC(how, key, (int)n, step, 8, sum, &len)) {
            const uint8_t *b = sum + (sum[len - 1] & 15);
            uint32_t v = (uint32_t)(b[0] & 127) << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
            if (steam) {
                const char *letters = "23456789BCDFGHJKMNPQRTVWXY";
                code = g_malloc0(6);
                for (int i = 0; i < 5; i++, v /= 26) code[i] = letters[v % 26];
            } else {
                uint32_t top = 1;
                for (int i = 0; i < digits; i++) top *= 10;
                code = g_strdup_printf("%0*u", (int)digits, v % top);
            }
        }
        OPENSSL_cleanse(sum, sizeof sum);
    }
    OPENSSL_cleanse(key, sizeof key);
    if (secret) OPENSSL_cleanse(secret, strlen(secret));
    g_free(secret);
    return code;
}
