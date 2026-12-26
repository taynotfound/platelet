// Feeds the readers of shelf.c damaged copies of a LevelDB: shelf_fuzz FOLDER SECONDS, under AddressSanitizer.
#include "../shelf.c"

static const char *same(const char *host) { return host; }

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    char *sites[] = { "app.example.org", NULL };
    GPtrArray *files = g_ptr_array_new();
    GDir *d = g_dir_open(argv[1], 0, NULL);
    for (const char *name; d && (name = g_dir_read_name(d));) {
        gsize n = 0;
        char *b = g_str_has_suffix(name, ".ldb") || g_str_has_suffix(name, ".log") ? file_read(g_build_filename(argv[1], name, NULL), 64 << 20, &n) : NULL;
        if (b) g_ptr_array_add(files, g_bytes_new_take(b, n));
    }
    if (!files->len) return 2;
    gint64 end = g_get_monotonic_time() + atoi(argv[2]) * G_USEC_PER_SEC;
    long rounds = 0, found = 0;
    for (GRand *r = g_rand_new_with_seed(1); g_get_monotonic_time() < end; rounds++) {
        gsize n;
        const uint8_t *from = g_bytes_get_data(files->pdata[rounds % files->len], &n);
        // A copy of its exact size, so that one byte too far is noticed. The first ones stay as they are.
        gsize keep = rounds > 8 && g_rand_int_range(r, 0, 4) == 0 ? (gsize)g_rand_int_range(r, 0, (int)n) : n;
        uint8_t *b = g_memdup2(from + (n - keep), keep);
        for (int k = rounds > 8 ? g_rand_int_range(r, 1, 12) : 0; k && keep; k--) b[g_rand_boolean(r) && keep > 400 ? keep - 1 - (gsize)g_rand_int_range(r, 0, 400) : (gsize)g_rand_int_range(r, 0, (int)keep)] = (uint8_t)g_rand_int(r);
        Table t = { g_hash_table_new_full(g_bytes_hash, g_bytes_equal, (GDestroyNotify)g_bytes_unref, free_entry), sites, same };
        read_table(&t, b, keep);
        read_log(&t, b, keep);
        found += g_hash_table_size(t.found);
        g_hash_table_unref(t.found);
        g_free(b);
    }
    printf("%ld rounds, %ld entries read, no fault\n", rounds, found);
    return found ? 0 : 1;
}
