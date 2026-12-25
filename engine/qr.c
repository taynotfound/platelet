// See qr.h. After ISO/IEC 18004: versions 1 to 6, error correction level M.
#include "qr.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// For each version: codewords of data in a block, of error correction in a block, and blocks.
static const struct { int data, fix, blocks; } SIZES[7] = { { 0, 0, 0 }, { 16, 10, 1 }, { 28, 16, 1 }, { 44, 26, 1 }, { 32, 18, 2 }, { 43, 24, 2 }, { 27, 16, 4 } };

typedef struct { uint8_t bytes[128]; int bits, most; bool full; } Bits;

static void add(Bits *b, unsigned v, int n) {
    while (n--) {
        if (b->bits >= b->most) { b->full = true; return; }
        if (v >> n & 1) b->bytes[b->bits / 8] |= (uint8_t)(0x80 >> b->bits % 8);
        b->bits++;
    }
}

static uint8_t times(uint8_t a, uint8_t b) {
    unsigned r = 0;
    for (int i = 7; i >= 0; i--) { r = r << 1 ^ (r >> 7) * 0x11d; r ^= (b >> i & 1) * a; }
    return (uint8_t)r;
}

// The remainder of `data` by the generator polynomial with `n` roots.
static void fixes(const uint8_t *data, int len, uint8_t *out, int n) {
    uint8_t g[32] = { 0 }, root = 1;
    g[n - 1] = 1;
    for (int i = 0; i < n; i++, root = times(root, 2)) for (int j = 0; j < n; j++) g[j] = times(g[j], root) ^ (j + 1 < n ? g[j + 1] : 0);
    memset(out, 0, (size_t)n);
    for (int i = 0; i < len; i++) {
        uint8_t f = data[i] ^ out[0];
        memmove(out, out + 1, (size_t)n - 1);
        out[n - 1] = 0;
        for (int j = 0; j < n; j++) out[j] ^= times(g[j], f);
    }
}

typedef struct { int n; bool on[QR_WIDEST][QR_WIDEST], set[QR_WIDEST][QR_WIDEST]; } Grid;
static void dot(Grid *g, int y, int x, bool on) { if (y >= 0 && x >= 0 && y < g->n && x < g->n) { g->on[y][x] = on; g->set[y][x] = true; } }

static void format(Grid *g, int mask) {
    // Level M is 00.
    unsigned v = (unsigned)mask, rest = v;
    for (int i = 0; i < 10; i++) rest = rest << 1 ^ (rest >> 9) * 0x537;
    v = (v << 10 | rest) ^ 0x5412;
    for (int i = 0; i < 15; i++) {
        bool on = v >> i & 1;
        // Around the finder at the top left, over the timing patterns, and once more at the other two.
        if (i < 6) dot(g, i, 8, on); else if (i < 8) dot(g, i + 1, 8, on); else if (i == 8) dot(g, 8, 7, on); else dot(g, 8, 14 - i, on);
        if (i < 8) dot(g, 8, g->n - 1 - i, on); else dot(g, g->n - 15 + i, 8, on);
    }
    dot(g, g->n - 8, 8, true);
}

static bool masked(int mask, int y, int x) {
    switch (mask) {
        case 0: return (y + x) % 2 == 0;
        case 1: return y % 2 == 0;
        case 2: return x % 3 == 0;
        case 3: return (y + x) % 3 == 0;
        case 4: return (y / 2 + x / 3) % 2 == 0;
        case 5: return y * x % 2 + y * x % 3 == 0;
        case 6: return (y * x % 2 + y * x % 3) % 2 == 0;
        default: return ((y + x) % 2 + y * x % 3) % 2 == 0;
    }
}

// How hard a drawing is to read, by the four rules of the standard.
static int trouble(const Grid *g) {
    int sum = 0, black = 0;
    for (int turn = 0; turn < 2; turn++) for (int a = 0; a < g->n; a++) {
        int run = 0;
        unsigned last = 0;
        for (int b = 0; b < g->n; b++) {
            bool on = turn ? g->on[b][a] : g->on[a][b];
            run = b && on == (turn ? g->on[b - 1][a] : g->on[a][b - 1]) ? run + 1 : 1;
            if (run == 5) sum += 3; else if (run > 5) sum++;
            last = (last << 1 | on) & 0x7ff;
            if (b >= 10 && (last == 0x5d0 || last == 0x05d)) sum += 40;
            if (!turn) black += on;
        }
    }
    for (int y = 0; y + 1 < g->n; y++) for (int x = 0; x + 1 < g->n; x++) if (g->on[y][x] == g->on[y][x + 1] && g->on[y][x] == g->on[y + 1][x] && g->on[y][x] == g->on[y + 1][x + 1]) sum += 3;
    return sum + abs(black * 20 - g->n * g->n * 10) / (g->n * g->n) * 10;
}

int qr_draw(const char *letters, const char *digits, bool cells[QR_WIDEST * QR_WIDEST]) {
    static const char SET[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    int ln = (int)strlen(letters), dn = (int)strlen(digits);
    if (ln > 200 || dn > 400 || strspn(letters, SET) != (size_t)ln || strspn(digits, "0123456789") != (size_t)dn) return 0;
    for (int v = 1; v <= 6; v++) {
        int data = SIZES[v].data * SIZES[v].blocks, fix = SIZES[v].fix, total = data + fix * SIZES[v].blocks;
        Bits b = { .most = data * 8 };
        if (ln) { add(&b, 2, 4); add(&b, (unsigned)ln, 9); }
        for (int i = 0; i < ln; i += 2) {
            unsigned one = (unsigned)(strchr(SET, letters[i]) - SET);
            if (i + 1 < ln) add(&b, one * 45 + (unsigned)(strchr(SET, letters[i + 1]) - SET), 11); else add(&b, one, 6);
        }
        if (dn) { add(&b, 1, 4); add(&b, (unsigned)dn, 10); }
        for (int i = 0; i < dn; i += 3) {
            unsigned part = 0;
            int n = dn - i < 3 ? dn - i : 3;
            for (int j = 0; j < n; j++) part = part * 10 + (unsigned)(digits[i + j] - '0');
            add(&b, part, n * 3 + 1);
        }
        if (b.full) continue;
        // An end mark as far as there is room, and then filling.
        b.bits = b.bits + 4 < b.most ? b.bits + 4 : b.most;
        for (int at = (b.bits + 7) / 8, odd = 1; at < data; at++, odd = !odd) b.bytes[at] = odd ? 0xec : 0x11;

        // The blocks go in side by side, a codeword of each in turn.
        uint8_t all[200];
        int k = 0, blocks = SIZES[v].blocks, each = SIZES[v].data;
        for (int i = 0; i < each; i++) for (int j = 0; j < blocks; j++) all[k++] = b.bytes[j * each + i];
        uint8_t more[4][32];
        for (int j = 0; j < blocks; j++) fixes(b.bytes + j * each, each, more[j], fix);
        for (int i = 0; i < fix; i++) for (int j = 0; j < blocks; j++) all[k++] = more[j][i];

        Grid g = { .n = 17 + 4 * v };
        for (int i = 0; i < g.n; i++) { dot(&g, 6, i, i % 2 == 0); dot(&g, i, 6, i % 2 == 0); }
        const int corner[3][2] = { { 3, 3 }, { 3, g.n - 4 }, { g.n - 4, 3 } };
        for (int c = 0; c < 3; c++) for (int y = -4; y <= 4; y++) for (int x = -4; x <= 4; x++) {
            int far = abs(y) > abs(x) ? abs(y) : abs(x);
            dot(&g, corner[c][0] + y, corner[c][1] + x, far != 2 && far != 4);
        }
        if (v > 1) for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) dot(&g, g.n - 7 + y, g.n - 7 + x, abs(y) == 2 || abs(x) == 2 || (!y && !x));
        format(&g, 0);
        // Upwards and downwards in turn, two columns at a time, from the right; the timing column is left out.
        bool ours[QR_WIDEST][QR_WIDEST] = { { false } };
        int bit = 0;
        for (int x = g.n - 1, up = 1; x > 0; x -= 2, up = !up) {
            if (x == 6) x--;
            for (int i = 0; i < g.n; i++) for (int j = 0; j < 2; j++) {
                int y = up ? g.n - 1 - i : i;
                if (g.set[y][x - j]) continue;
                ours[y][x - j] = true;
                g.on[y][x - j] = bit < total * 8 && all[bit / 8] >> (7 - bit % 8) & 1;
                bit++;
            }
        }
        Grid best = g;
        int least = -1;
        for (int m = 0; m < 8; m++) {
            Grid t = g;
            for (int y = 0; y < g.n; y++) for (int x = 0; x < g.n; x++) if (ours[y][x] && masked(m, y, x)) t.on[y][x] = !t.on[y][x];
            format(&t, m);
            int now = trouble(&t);
            if (least < 0 || now < least) { least = now; best = t; }
        }
        for (int y = 0; y < g.n; y++) for (int x = 0; x < g.n; x++) cells[y * g.n + x] = best.on[y][x];
        return g.n;
    }
    return 0;
}
