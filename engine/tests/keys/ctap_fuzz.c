// Two checks of `ctap.c` and `usb.c`: answers that real keys have given are read right, and answers that no
// key should give do no harm. Built by engine/tests/run.sh, with AddressSanitizer.
//   ctap_fuzz VECTORS NOTES SECONDS      NOTES: a folder softkey.py wrote answers to
#include "../../ctap.c"
#include "../../usb.c"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>

static GPtrArray *notes[256];
static uint32_t dice(uint32_t n) { return g_random_int() % (n ? n : 1); }

static GByteArray *vector(const char *text, const char *name) {
    char *at = strstr(text, name);
    GByteArray *b = g_byte_array_new();
    if (!at || at[strlen(name)] != ' ') { printf("no vector %s\n", name); exit(1); }
    for (at += strlen(name) + 1; g_ascii_isxdigit(at[0]) && g_ascii_isxdigit(at[1]); at += 2) {
        uint8_t v = (uint8_t)(g_ascii_xdigit_value(at[0]) << 4 | g_ascii_xdigit_value(at[1]));
        g_byte_array_append(b, &v, 1);
    }
    return b;
}

typedef struct { Link link; GByteArray *info, *answer; int calls; } Known;
static int known_send(Link *l, bool cbor, const GByteArray *in, GByteArray *out) {
    Known *k = (Known *)l;
    const GByteArray *from = cbor && in->data[0] == INFO ? k->info : k->answer;
    g_byte_array_append(out, from->data, from->len);
    if (!cbor) { static const uint8_t fine[2] = { 0x90, 0 }; g_byte_array_append(out, fine, 2); }
    return ++k->calls > 50 ? LINK_GONE : 0;
}
static void no_touch(void *u) { (void)u; }
static void no_tell(void *u, const char *line) { (void)u; (void)line; }
static char *no_wait(void *u) { (void)u; return NULL; }

static void expect(const char *what, bool ok) { printf("%s %s\n", ok ? "ok" : "FAILED", what); if (!ok) exit(1); }

static void vectors(const char *text) {
    GString *out = g_string_new(NULL);
    Talk t = { NULL, no_tell, no_wait };
    Ask a = { .make = true, .direct = true, .site = "acme.com", .proof = 0, .user = (uint8_t *)"u", .user_n = 1, .user_name = "u", .shown = "u", .site_name = "u", .algs = { -7 }, .alg_count = 1, .list = g_ptr_array_new() };
    Known k = { .link = { .send = known_send, .touch = no_touch, .cbor = true }, .info = vector(text, "kTestGetInfoResponseWithoutUvSupport") };
#define TRY(name) (k.answer = vector(text, name), k.calls = 0, ctap_run(&k.link, &a, &t, out))
    expect("a new key", TRY("kTestMakeCredentialResponse") == END_DONE && g_str_has_prefix(out->str, "made ") && strstr(out->str, "\t-7\t"));
    expect("its attestation is passed on", strstr(out->str, "o2NmbXRmcGFja2VkZ2F0dFN0bXS") != NULL);
    expect("for another site", TRY("kTestMakeCredentialResponseWithIncorrectRpIdHash") == END_FAILED);
    a.make = false;
    // The ids the vectors speak of have to be on the list.
    const char *signed_by[] = { "kTestGetAssertionResponse", "kDeviceGetAssertionResponse", "kTestGetAssertionResponseWithUserEntity" };
    for (int i = 0; i < 3; i++) {
        GByteArray *v = vector(text, signed_by[i]);
        Cbor m = { 0 };
        expect("whole", v->data[0] == 0 && cbor_whole(v->data + 1, v->len - 1, &m));
        Cbor id = cbor_bytes(cbor_named(cbor_get(m, 1), "id")), data = cbor_bytes(cbor_get(m, 2));
        expect("has an id and data", id.n && data.n >= 37);
        g_ptr_array_set_size(a.list, 0);
        g_ptr_array_add(a.list, g_bytes_new(id.at, id.n));
        End e = TRY(signed_by[i]);
        uint8_t site[32];
        EVP_Digest("acme.com", 8, site, NULL, EVP_sha256(), NULL);
        // One of them was made without a touch. Chromium's tests take it; a page must not get it.
        bool ours = !memcmp(data.at, site, 32), touched = data.at[32] & 1;
        expect(!ours ? "a signature for another site" : touched ? "a signature" : "a signature without a touch",
               ours && touched ? e == END_DONE && g_str_has_prefix(out->str, "signed ") : e == END_FAILED);
    }
    expect("a signature with the wrong site", TRY("kTestGetAssertionResponseWithIncorrectRpIdHash") == END_FAILED);
    a.make = true;
    k.link.cbor = false;
    g_ptr_array_set_size(a.list, 0);
    expect("U2F, a new key", TRY("kTestU2fRegisterResponse") == END_DONE && g_str_has_prefix(out->str, "made "));
    Cbor o;
    gsize n;
    char **p = g_strsplit(out->str, "\t", -1);
    uint8_t *whole = b64url_open(p[2], &n);
    expect("U2F, its attestation", cbor_whole(whole, n, &o) && cbor_is(cbor_named(o, "fmt"), "fido-u2f") && cbor_bytes(cbor_named(cbor_named(o, "attStmt"), "sig")).n > 60);
    a.make = false;
    GByteArray *reg = vector(text, "kTestU2fRegisterResponse");
    g_ptr_array_add(a.list, g_bytes_new(reg->data + 67, reg->data[66]));
    // This one says 9000 to the question whether it knows the id, which no key does; so it is not known.
    expect("U2F, an answer that makes no sense", TRY("kTestU2fSignResponse") == END_EMPTY);
}

static void spoil(GByteArray *b) {
    for (uint32_t i = dice(2) ? 0 : 1 + dice(4); i--;) switch (b->len ? dice(7) : 6) {
        case 0: b->data[dice(b->len)] ^= (uint8_t)(1 << dice(8)); break;
        case 1: b->data[dice(b->len)] = (uint8_t)g_random_int(); break;
        case 2: g_byte_array_set_size(b, dice(b->len)); break;
        case 3: { uint32_t at = dice(b->len), n = dice(40); g_byte_array_remove_range(b, at, MIN(n, b->len - at)); break; }
        case 4: { static const uint8_t odd[] = { 0x1b, 0x3b, 0x5b, 0x7b, 0x9b, 0xbb, 0x5a, 0xba, 0x9f, 0xbf, 0xff, 0xc0, 0x18, 0x81, 0xa1 }; b->data[dice(b->len)] = odd[dice(sizeof odd)]; break; }
        case 5: { uint32_t at = dice(b->len), n = dice(200); n = MIN(n, b->len - at); uint8_t *c = g_memdup2(b->data + at, n); g_byte_array_append(b, c, n); g_free(c); break; }
        case 6: { uint8_t c[32]; for (int j = 0; j < 32; j++) c[j] = (uint8_t)g_random_int(); g_byte_array_append(b, c, dice(33)); break; }
    }
}

static GByteArray *some_answer(int what) {
    GPtrArray *from = notes[what] && notes[what]->len ? notes[what] : NULL;
    GByteArray *b = g_byte_array_new();
    if (from && dice(50)) { GBytes *g = from->pdata[dice(from->len)]; gsize n; const uint8_t *d = g_bytes_get_data(g, &n); g_byte_array_append(b, d, (guint)n); }
    else { static const uint8_t status[] = { 0x19, 0x27, 0x2d, 0x2e, 0x2f, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x3a, 0x3c, 0x3f, 0 }; g_byte_array_append(b, &status[dice(sizeof status)], 1); }
    spoil(b);
    return b;
}

static int wild_calls;
static int wild_send(Link *l, bool cbor, const GByteArray *in, GByteArray *out) {
    (void)l;
    if (++wild_calls > 40) return LINK_GONE;
    int what = cbor ? in->data[0] : 0x40 + in->data[1];
    if (cbor && what == PIN) what = 0x80 + in->data[5]; // {1: protocol, 2: what}
    GByteArray *b = some_answer(what);
    g_byte_array_append(out, b->data, b->len);
    g_byte_array_unref(b);
    return dice(200) ? 0 : LINK_STOPPED;
}
static char *wild_wait(void *u) { (void)u; static const char *said[] = { "1234", "12", "0", "3", "99999999999999999999", "", "\xc3\xa4\xc3\xb6\xc3\xbc\xc3\x9f" }; return dice(9) ? g_strdup(said[dice(7)]) : NULL; }

static long ends[5], runs;
static void wild_run(void) {
    static const char *sites[] = { "example.com", "acme.com" };
    Ask a = { .make = dice(2), .direct = dice(2), .site = (char *)sites[dice(2)], .proof = (int)dice(3), .stay = (int)dice(3), .user = (uint8_t *)"u", .user_n = 1, .user_name = "u", .shown = "u", .site_name = "u",
        .algs = { -7, -8, -257 }, .alg_count = 3, .list = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref) };
    for (uint32_t i = dice(2) ? 0 : dice(6); i--;) { uint8_t id[80] = { 0 }; g_ptr_array_add(a.list, g_bytes_new(id, 1 + dice(80))); }
    Link l = { .send = wild_send, .touch = no_touch, .cbor = dice(5), .phone = !dice(5) };
    GByteArray *info = l.phone ? some_answer(INFO) : NULL;
    if (info) { if (info->len) g_byte_array_remove_index(info, 0); l.info = info; l.cbor = true; }
    Talk t = { NULL, no_tell, wild_wait };
    GString *out = g_string_new(NULL);
    wild_calls = 0;
    if (!dice(4)) ctap_chosen(&l, &t);
    wild_calls = 0;
    ends[ctap_run(&l, &a, &t, out)]++;
    runs++;
    g_string_free(out, TRUE);
    if (info) g_byte_array_unref(info);
    g_ptr_array_unref(a.list);
}

// Reports straight from the wire, cut and mixed up.
static void wild_usb(void) {
    int s[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, s)) return;
    fcntl(s[0], F_SETFL, O_NONBLOCK);
    fcntl(s[1], F_SETFL, O_NONBLOCK);
    Link *l = usb_link(s[0], 64, 64, -1);
    l->touch = no_touch;
    Usb *u = (Usb *)l;
    bool first = !dice(6);
    if (first) memset(u->channel, 0xff, 4);
    for (uint32_t m = 1 + dice(3); m--;) {
        GByteArray *b = some_answer(dice(2) ? MAKE : INFO);
        uint8_t p[64] = { 0 }, kinds[] = { CBOR, CBOR, CBOR, MSG, ALIVE, ERROR, START };
        size_t size = dice(10) ? b->len : g_random_int() & 0xffff, now = MIN(b->len, 57);
        memcpy(p, u->channel, 4);
        p[4] = 0x80 | kinds[dice(sizeof kinds)]; p[5] = (uint8_t)(size >> 8); p[6] = (uint8_t)size;
        memcpy(p + 7, b->data, now);
        if (send(s[1], p, dice(20) ? 64 : dice(64) + 1, 0) < 0) break;
        for (uint8_t seq = 0; now < b->len; seq++) {
            size_t n = MIN(b->len - now, 59);
            memset(p + 4, 0, 60);
            p[4] = dice(40) ? seq : (uint8_t)g_random_int();
            memcpy(p + 5, b->data + now, n);
            now += n;
            if (dice(60) && send(s[1], p, 64, 0) < 0) break;
        }
        g_byte_array_unref(b);
    }
    shutdown(s[1], SHUT_WR);
    GByteArray *in = g_byte_array_new(), *out = g_byte_array_new();
    g_byte_array_set_size(in, dice(300) + 1);
    memset(in->data, 1, in->len);
    if (first) usb_start(l); else usb_send(l, dice(4), in, out);
    if (out->len > MOST) abort();
    g_byte_array_unref(in); g_byte_array_unref(out);
    usb_free(l);
    close(s[1]);
}

static void wild_descriptor(void) {
    static const uint8_t good[] = { 0x06, 0xd0, 0xf1, 0x09, 0x01, 0xa1, 0x01, 0x09, 0x20, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x40, 0x81, 0x02, 0x09, 0x21, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x40, 0x91, 0x02, 0xc0 };
    GByteArray *b = g_byte_array_new();
    g_byte_array_append(b, good, sizeof good);
    size_t in, out;
    if (!device_is_key(good, sizeof good, &in, &out) || in != 64 || out != 64) abort();
    spoil(b);
    uint8_t *exact = g_memdup2(b->data, b->len);
    device_is_key(exact, b->len, &in, &out);
    if (in > WIDEST || out > WIDEST || in < 32 || out < 32) abort();
    g_free(exact);
    g_byte_array_unref(b);
}

int main(int argc, char **argv) {
    char *text;
    if (argc < 4 || !g_file_get_contents(argv[1], &text, NULL, NULL)) return 2;
    vectors(text);
    GDir *d = g_dir_open(argv[2], 0, NULL);
    for (const char *name; d && (name = g_dir_read_name(d));) {
        char *at = g_build_filename(argv[2], name, NULL), *data;
        gsize n;
        int what = (int)strtol(name, NULL, 16);
        if (g_file_get_contents(at, &data, &n, NULL)) {
            if (what == PIN) {
                // Sorted by what the answer holds: 1 the key's public half, 2 a token, 3 and 5 tries.
                Cbor m;
                if (n < 2 || !cbor_whole((uint8_t *)data + 1, n - 1, &m)) continue;
                what = cbor_get(m, 1).n ? 0x82 : cbor_get(m, 3).n ? 0x81 : cbor_get(m, 5).n ? 0x87 : 0x89;
            }
            for (int also = what; also;) {
                if (!notes[also]) notes[also] = g_ptr_array_new();
                g_ptr_array_add(notes[also], g_bytes_new(data, n));
                also = also == 0x89 ? 0x85 : also == 0x85 ? 0x86 : 0;
            }
        }
        g_free(at);
    }
    uint32_t seed = argc > 4 ? (uint32_t)atoi(argv[4]) : (uint32_t)g_get_real_time();
    printf("seed %u\n", seed);
    fflush(stdout);
    g_random_set_seed(seed);
    gint64 end = g_get_monotonic_time() + atoi(argv[3]) * G_USEC_PER_SEC;
    long usb = 0;
    while (g_get_monotonic_time() < end) { for (int i = 0; i < 20; i++) wild_run(); wild_usb(); wild_descriptor(); usb++; }
    printf("ok %ld runs, ends %ld done %ld gone %ld stopped %ld empty %ld failed; %ld on the wire\n", runs, ends[0], ends[1], ends[2], ends[3], ends[4], usb);
    return 0;
}
