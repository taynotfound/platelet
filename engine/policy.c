// See policy.h.
#include "policy.h"
#include <glib.h>
#include <string.h>

typedef enum { SILENT, YES, NO } Verdict;

// Whether `list` item `one` covers `origin`. The standard also lets https://*.example.com stand for all hosts below.
static bool covers(const char *one, const char *origin) {
    if (!g_ascii_strcasecmp(one, origin)) return true;
    const char *star = strstr(one, "://*.");
    if (!star) return false;
    size_t head = (size_t)(star - one) + 3;
    const char *tail = one + head + 1;
    size_t n = strlen(origin), t = strlen(tail);
    return !g_ascii_strncasecmp(one, origin, head) && n > head + t && !g_ascii_strcasecmp(origin + n - t, tail);
}

// Reads the older way of writing, which the `allow` attribute still has: feature 'self' https://a.example; other *
// Where a feature stands twice, both have to agree.
static Verdict loose(const char *text, const char *feature, const char *origin, const char *self, const char *src, bool attribute) {
    Verdict all = SILENT;
    char **parts = g_strsplit_set(text, ";,", -1);
    for (char **p = parts; *p; p++) {
        char **words = g_strsplit_set(g_strstrip(*p), " \t\n\f\r", -1);
        bool ours = false, any = false, yes = false;
        for (char **w = words; *w; w++) {
            if (!**w) continue;
            if (!ours) { if (g_ascii_strcasecmp(*w, feature)) break; ours = true; continue; }
            any = true;
            if (!strcmp(*w, "*")) yes = true;
            else if (!g_ascii_strcasecmp(*w, "'self'")) yes |= !strcmp(self, origin);
            else if (!g_ascii_strcasecmp(*w, "'src'")) yes |= attribute && src && !strcmp(src, origin);
            else if (**w != '\'') yes |= covers(*w, origin);
        }
        // A bare name in the attribute means the address the frame was given.
        if (ours && !any) yes = attribute ? src && !strcmp(src, origin) : !strcmp(self, origin);
        if (ours) all = yes && all != NO ? YES : NO;
        g_strfreev(words);
    }
    g_strfreev(parts);
    return all;
}

static const char *blanks(const char *s) { while (*s == ' ' || *s == '\t') s++; return s; }

static const char *key(const char *s, GString *out) {
    g_string_truncate(out, 0);
    if (!g_ascii_islower(*s) && *s != '*') return NULL;
    while (*s && (g_ascii_islower(*s) || g_ascii_isdigit(*s) || strchr("_-.*", *s))) g_string_append_c(out, *s++);
    return s;
}

// A bare item. `kind` becomes " for a string, t for a token, and 0 for what a policy has no use for.
static const char *item(const char *s, GString *out, char *kind) {
    g_string_truncate(out, 0);
    *kind = 0;
    if (*s == '"') {
        for (s++; *s != '"'; s++) {
            if (*s == '\\') { s++; if (*s != '"' && *s != '\\') return NULL; }
            if (*s < 0x20 || *s > 0x7e) return NULL;
            g_string_append_c(out, *s);
        }
        *kind = '"';
        return s + 1;
    }
    if (g_ascii_isalpha(*s) || *s == '*') {
        while (*s && (g_ascii_isalnum(*s) || strchr("!#$%&'*+-.^_`|~:/", *s))) g_string_append_c(out, *s++);
        *kind = 't';
        return s;
    }
    if (*s == '?' && (s[1] == '0' || s[1] == '1')) return s + 2;
    if (*s == ':') { const char *e = strchr(s + 1, ':'); return e && strspn(s + 1, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") == (size_t)(e - s - 1) ? e + 1 : NULL; }
    if (*s == '-' || g_ascii_isdigit(*s)) {
        if (*s == '-') s++;
        if (!g_ascii_isdigit(*s)) return NULL;
        while (g_ascii_isdigit(*s) || *s == '.') s++;
        return s;
    }
    return NULL;
}

static const char *parameters(const char *s, GString *t) {
    while (s && *s == ';') {
        char kind;
        s = key(blanks(s + 1), t);
        if (s && *s == '=') s = item(s + 1, t, &kind);
    }
    return s;
}

// Reads a structured dictionary (RFC 9651) such as: feature=(self "https://a.example"), other=*
// Sets `bad` when it is none. The last mention of a feature counts, as the RFC says.
static Verdict strict(const char *s, const char *feature, const char *origin, const char *self, bool *bad) {
    Verdict said = SILENT;
    GString *name = g_string_new(NULL), *word = g_string_new(NULL);
    s = blanks(s);
    while (s && *s) {
        bool yes = false;
        char kind;
        if (!(s = key(s, name))) break;
        if (*s == '=') {
            s++;
            bool many = *s == '(';
            if (many) s++;
            while (s) {
                if (many) { while (*s == ' ') s++; if (*s == ')') { s++; break; } }
                if (!(s = item(s, word, &kind))) break;
                if (kind == 't') yes |= !strcmp(word->str, "*") || (!strcmp(word->str, "self") && !strcmp(self, origin));
                if (kind == '"') yes |= covers(word->str, origin);
                if (!many) break;
                if ((s = parameters(s, word)) && *s != ' ' && *s != ')') s = NULL;
            }
        }
        if (!s || !(s = parameters(s, word))) break;
        if (!strcmp(name->str, feature)) said = yes ? YES : NO;
        s = blanks(s);
        if (!*s) break;
        if (*s != ',') { s = NULL; break; }
        s = blanks(s + 1);
        if (!*s) s = NULL; // nothing may follow the last comma but another entry
    }
    *bad = !s;
    g_string_free(name, TRUE);
    g_string_free(word, TRUE);
    return said;
}

// What a document's own headers say about the feature for `origin`.
static bool declared(const PolicyDoc *d, const char *feature, const char *origin) {
    bool yes = true, spoke = false;
    char **lines = g_strsplit(d->declared ? d->declared : "", "\n", -1);
    for (char **l = lines; *l; l++) {
        bool bad;
        Verdict v = strict(*l, feature, origin, d->origin, &bad);
        // Browsers pass over a header they cannot read. If it meant this feature, we would rather not.
        if (bad) v = strstr(*l, feature) ? NO : SILENT;
        yes = yes && v != NO;
        spoke |= v != SILENT;
    }
    g_strfreev(lines);
    // The older header counts only where the newer one says nothing.
    lines = g_strsplit(!spoke && d->old ? d->old : "", "\n", -1);
    for (char **l = lines; *l; l++) yes = yes && loose(*l, feature, origin, d->origin, NULL, false) != NO;
    g_strfreev(lines);
    return yes;
}

bool policy_allows(const PolicyDoc *docs, size_t n, const char *feature) {
    if (!n) return false;
    for (size_t i = 1; i < n; i++) {
        const PolicyDoc *up = &docs[i - 1], *in = &docs[i];
        if (!declared(up, feature, up->origin) || !declared(up, feature, in->origin)) return false;
        Verdict v = in->allow ? loose(in->allow, feature, in->origin, up->origin, in->src, true) : SILENT;
        if (v == NO || (v == SILENT && strcmp(in->origin, up->origin))) return false;
    }
    return declared(&docs[n - 1], feature, docs[n - 1].origin);
}
