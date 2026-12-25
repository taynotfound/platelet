// Checks how answers about names are read, without any network. Build and run from the repository:
// cc -std=gnu11 engine/tests/names_test.c engine/lists.c -o names_test $(pkg-config --cflags --libs libsoup-3.0 gio-unix-2.0) && ./names_test
#include "../names.c"
#include <assert.h>
#include <stdio.h>

static gsize put(guint8 *b, gsize n, const char *name) {
    for (const char *p = name; *p;) {
        const char *dot = strchrnul(p, '.');
        b[n++] = (guint8)(dot - p);
        memcpy(b + n, p, (size_t)(dot - p));
        n += (gsize)(dot - p);
        p = *dot ? dot + 1 : dot;
    }
    b[n++] = 0;
    return n;
}

// An answer that sends ASKED on to REAL, which has the address 1.2.3.4.
static gsize packet(guint8 *b, const char *asked, const char *real) {
    guint8 head[12] = {0, 0, 0x81, 0x80, 0, 1, 0, 2, 0, 0, 0, 0};
    memcpy(b, head, 12);
    gsize n = put(b, 12, asked);
    b[n++] = 0; b[n++] = 1; b[n++] = 0; b[n++] = 1;
    guint8 on[] = {0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 60, 0, 0};
    memcpy(b + n, on, 12);
    gsize at = n + 12, end = put(b, at, real);
    b[at - 1] = (guint8)(end - at);
    n = end;
    guint8 is[] = {0xc0, (guint8)at, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 1, 2, 3, 4};
    memcpy(b + n, is, 16);
    return n + 16;
}

static bool found(const char *asked, const char *real) {
    guint8 b[600];
    guint32 keep = 100;
    bool hidden = false;
    gsize n = packet(b, asked, real);
    GList *got = addresses(asked, b, n, 1, &keep, &hidden);
    bool any = got != NULL;
    assert(any != hidden);
    g_list_free_full(got, g_object_unref);
    // No cut off answer may be read past its end.
    for (gsize cut = 0; cut < n; cut++) {
        guint8 *part = g_memdup2(b, cut);
        g_list_free_full(addresses(asked, part, cut, 1, &keep, &hidden), g_object_unref);
        g_free(part);
    }
    return any;
}

int main(void) {
    char *list = g_build_filename(g_get_tmp_dir(), "names-test-list", NULL);
    assert(g_file_set_contents(list, "tracker-example.com\n", -1, NULL));
    assert(found("metrics.shop-example.com", "x.tracker-example.com"));
    names_block(list);
    assert(!found("metrics.shop-example.com", "x.tracker-example.com"));  // hidden behind a name of the shop
    assert(found("cdn.shop-example.com", "x.delivery-example.com"));      // another company, but no tracker
    assert(found("www.shop-example.com", "x.tracker-example.com"));       // a whole site kept by such a company
    assert(found("shop-example.com", "x.tracker-example.com"));
    assert(found("a.tracker-example.com", "b.tracker-example.com"));   // asked for by its own name: the blocker's business
    guint8 loop[32] = {0, 0, 0x81, 0x80, 0, 0, 0, 1, 0, 0, 0, 0, 0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 60, 0, 2, 0xc0, 24};
    guint32 keep = 100; bool hidden = false;
    assert(!addresses("a.shop-example.com", loop, 26, 1, &keep, &hidden));
    remove(list);
    puts("ok");
}
