// Checks policy.c against the rules of https://www.w3.org/TR/permissions-policy/, and then with nonsense for as
// many seconds as the first word says. Built by engine/tests/run.sh, with AddressSanitizer.
#include "../policy.c"
#include <stdio.h>
#include <stdlib.h>

#define F "publickey-credentials-get"
#define A "https://a.example"
#define B "https://b.example"
#define C "https://c.example"
static int bad, all;

static void two(const char *top, const char *allow, const char *src, const char *inner_origin, const char *inner, bool want) {
    PolicyDoc d[] = { { .origin = A, .declared = top }, { .origin = inner_origin, .declared = inner, .allow = allow, .src = src } };
    all++;
    if (policy_allows(d, 2, F) != want) { printf("FAILED %s | %s | %s: not %d\n", top ? top : "-", allow ? allow : "-", inner_origin, want); bad++; }
}

static void one(const char *head, bool want) {
    PolicyDoc d = { .origin = A, .declared = head };
    all++;
    if (policy_allows(&d, 1, F) != want) { printf("FAILED %s: not %d\n", head, want); bad++; }
}

static void old(const char *head, bool want) {
    PolicyDoc d = { .origin = A, .old = head };
    all++;
    if (policy_allows(&d, 1, F) != want) { printf("FAILED old %s: not %d\n", head, want); bad++; }
}

int main(int argc, char **argv) {
    one(NULL, true);
    one("", true);
    one(F "=()", false);
    one(F "=(self)", true);
    one(F "=self", true);
    one(F "=*", true);
    one(F "=(\"" B "\")", false);
    one(F "=(\"" B "\" self)", true);
    one("camera=(), " F "=(), x=1", false);
    one("camera=(), x=1", true);
    one(F "=(), " F "=(self)", true);
    one(F "=(self), " F "=()", false);
    one(F "=(self);report-to=a", true);
    one(F "=();report-to=a", false);
    one(F, false);
    one(F "=?1", false);
    one(F "='none'", false);
    one("camera 'none'; " F " 'self'", false);
    one("camera 'none'", true);
    one("camera=(),", true);
    one(F "=(self),", false);
    one(F "=(self", false);
    old(F " 'none'", false);
    old(F " 'self'", true);
    old(F, true);
    old("camera 'none'; " F " https://b.example", false);
    old("camera 'none'", true);
    one(F "=(self)\n" F "=()", false);
    one("\n" F "=(self)", true);
    old("\n" F " 'none'", false);
    two(NULL, NULL, A, A, NULL, true);
    two(NULL, NULL, B, B, NULL, false);
    two(NULL, F, B, B, NULL, true);
    two(NULL, F, B, C, NULL, false); // the frame went elsewhere
    two(NULL, F " *", B, C, NULL, true);
    two(NULL, F " 'src'", B, B, NULL, true);
    two(NULL, F " 'none'", A, A, NULL, false);
    two(NULL, F " 'self'", B, B, NULL, false);
    two(NULL, F " " B, B, B, NULL, true);
    two(NULL, F " " C, B, B, NULL, false);
    two(NULL, "camera; " F "; geolocation *", B, B, NULL, true);
    two(NULL, "camera *; geolocation *", B, B, NULL, false);
    two(NULL, F "; " F " 'none'", B, B, NULL, false);
    two(NULL, "  PublicKey-Credentials-Get  ", B, B, NULL, true);
    two(NULL, "publickey-credentials-create", B, B, NULL, false);
    two(F "=(self)", F, B, B, NULL, false);
    two(F "=(self \"" B "\")", F, B, B, NULL, true);
    two(F "=(self \"" B "\")", NULL, B, B, NULL, false);
    two(F "=(\"" B "\")", F, B, B, NULL, false); // the page around it may not itself, so it cannot hand it on
    two(F "=*", F, B, B, NULL, true);
    two(F "=(self \"https://*.example\")", F, B, B, NULL, true);
    two(F "=(self \"https://*.b.example\")", F, B, B, NULL, false);
    two(F "=()", F, A, A, NULL, false);
    two(NULL, F, B, B, F "=()", false);
    two(NULL, F, B, B, F "=(self)", true);
    PolicyDoc three[] = { { .origin = A }, { .origin = B, .allow = F, .src = B }, { .origin = C, .allow = F, .src = C } };
    all += 3;
    if (!policy_allows(three, 3, F)) { puts("FAILED three"); bad++; }
    three[1].allow = NULL;
    if (policy_allows(three, 3, F)) { puts("FAILED three, a gap"); bad++; }
    // Back in a frame of the topmost origin the way is still barred.
    three[2].origin = three[2].src = A;
    if (policy_allows(three, 3, F)) { puts("FAILED three, around the corner"); bad++; }
    printf("policy: %d of %d ok\n", all - bad, all);

    static const char *bits[] = { F, "=", "(", ")", "*", "self", "'self'", "\"", "\"" B "\"", ",", ";", " ", "\\", "?1", ":aa=:", "-1.5", "'none'", A, "https://*.example", "\x80", "a", "\t" };
    gint64 end = g_get_monotonic_time() + (argc > 1 ? atoi(argv[1]) : 0) * G_USEC_PER_SEC;
    long runs = 0;
    while (g_get_monotonic_time() < end) {
        char *text[4];
        for (int t = 0; t < 4; t++) {
            GString *g = g_string_new(NULL);
            for (guint32 i = g_random_int() % 12; i--;) g_string_append(g, bits[g_random_int() % G_N_ELEMENTS(bits)]);
            // Of exactly its size, so that one byte too many is noticed.
            text[t] = g_strdup(g->str);
            g_string_free(g, TRUE);
        }
        PolicyDoc d[] = { { .origin = A, .declared = text[0], .old = text[1] }, { .origin = B, .declared = text[2], .allow = text[3], .src = B } };
        bool yes = policy_allows(d, 2, F);
        // Nothing may come out allowed that was not handed on by name.
        if (yes && !strstr(text[3], F)) { printf("FAILED %s | %s\n", text[0], text[3]); return 1; }
        for (int t = 0; t < 4; t++) g_free(text[t]);
        runs++;
    }
    if (runs) printf("ok %ld made up\n", runs);
    return bad != 0;
}
