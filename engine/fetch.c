// `platelet-webkit fetch URL SHA256 FOLDER` fetches a zip, checks its sum and unpacks it. Both are
// done piece by piece, so that a package of any size takes little memory.
#include <errno.h>
#include <fcntl.h>
#include <libsoup/soup.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "way.h"

int fetch_main(const char *url, const char *sum, const char *folder);
int get_main(const char *url, const char *to);

static bool pull(const char *url, const char *sum, const char *to) {
    SoupSession *s = new_session(60, "Platelet/0.1");
    SoupMessage *m = soup_message_new("GET", url);
    GInputStream *in = m ? soup_session_send(s, m, NULL, NULL) : NULL;
    FILE *out = in && soup_message_get_status(m) == 200 ? fopen(to, "wb") : NULL;
    GChecksum *k = g_checksum_new(G_CHECKSUM_SHA256);
    static guchar part[1 << 16];
    gssize n = -1;
    bool ok = out != NULL;
    while (ok && (n = g_input_stream_read(in, part, sizeof part, NULL, NULL)) > 0) {
        g_checksum_update(k, part, n);
        ok = fwrite(part, 1, (size_t)n, out) == (size_t)n;
    }
    if (out && fclose(out)) ok = false;
    ok = ok && n == 0 && (!*sum || !strcmp(g_checksum_get_string(k), sum));
    g_checksum_free(k);
    if (in) g_object_unref(in);
    if (m) g_object_unref(m);
    g_object_unref(s);
    return ok;
}

static guint32 n16(const guchar *b) { return b[0] | (guint32)b[1] << 8; }
static guint32 n32(const guchar *b) { return n16(b) | n16(b + 2) << 16; }

static bool write_file(const char *path, const guchar *data, gsize small, gsize big, int how, mode_t mode) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) return false;
    GConverter *c = how == 8 ? G_CONVERTER(g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW)) : NULL;
    static guchar part[1 << 16];
    gsize used = 0, made = 0;
    bool ok = true;
    while (ok && made < big) {
        gsize r = 0, w = 0;
        if (c) {
            GConverterResult got = g_converter_convert(c, data + used, small - used, part, sizeof part, G_CONVERTER_INPUT_AT_END, &r, &w, NULL);
            ok = got != G_CONVERTER_ERROR && (w || r);
        } else { r = w = MIN(sizeof part, small - used); memcpy(part, data + used, w); ok = w > 0; }
        used += r;
        made += w;
        for (gsize at = 0; ok && at < w;) { ssize_t n = write(fd, part + at, w - at); if (n < 0) ok = errno == EINTR; else at += (gsize)n; }
    }
    if (c) g_object_unref(c);
    return !close(fd) && ok && made == big;
}

static bool unpack(const char *zip, const char *folder) {
    GMappedFile *map = g_mapped_file_new(zip, FALSE, NULL);
    if (!map) return false;
    const guchar *b = (const guchar *)g_mapped_file_get_contents(map);
    gsize n = g_mapped_file_get_length(map), end = n;
    bool ok = false;
    for (gsize i = n < 22 ? 0 : n - 22; i > 0 && i + 66000 > n; i--) if (n32(b + i) == 0x06054b50) { end = i; break; }
    if (end < n) {
        guint32 files = n16(b + end + 10);
        gsize at = n32(b + end + 16);
        ok = files > 0;
        for (guint32 f = 0; ok && f < files; f++) {
            if (at + 46 > n || n32(b + at) != 0x02014b50) { ok = false; break; }
            guint32 how = n16(b + at + 10), small = n32(b + at + 20), big = n32(b + at + 24), len = n16(b + at + 28), local = n32(b + at + 42);
            mode_t mode = n32(b + at + 38) >> 16;
            if (at + 46 + len > n || (gsize)local + 30 > n) { ok = false; break; }
            char *name = g_strndup((const char *)b + at + 46, len), *path = g_build_filename(folder, name, NULL);
            gsize data = (gsize)local + 30 + n16(b + local + 26) + n16(b + local + 28);
            // Nothing may land outside the folder, and links have no place in such a package.
            if (!len || *name == '/' || strstr(name, "..") || S_ISLNK(mode) || data + small > n || (how != 0 && how != 8)) ok = false;
            else if (g_str_has_suffix(name, "/")) ok = !g_mkdir_with_parents(path, 0755);
            else {
                char *above = g_path_get_dirname(path);
                ok = !g_mkdir_with_parents(above, 0755) && write_file(path, b + data, small, big, (int)how, mode & 0111 ? 0755 : 0644);
                g_free(above);
            }
            g_free(name);
            g_free(path);
            at += 46 + len + n16(b + at + 30) + n16(b + at + 32);
        }
    }
    g_mapped_file_unref(map);
    return ok;
}

int fetch_main(const char *url, const char *sum, const char *folder) {
    char *zip = g_strconcat(folder, ".zip", NULL);
    int end = !pull(url, sum, zip) ? 2 : g_mkdir_with_parents(folder, 0755) || !unpack(zip, folder) ? 3 : 0;
    unlink(zip);
    g_free(zip);
    return end;
}

// One file as it is, for the browser when it may not ask by itself.
int get_main(const char *url, const char *to) { return pull(url, "", to) ? 0 : 2; }

// `platelet-webkit update URL SHA256 APPIMAGE` puts a newer AppImage in the place of the one there. It is fetched
// beside the old one and takes its name only once its sum is right, so there is a whole one at any time. The old
// one goes on running until Platelet is closed, as its file lives on without a name.
#define RELEASES "https://github.com/taynotfound/platelet/releases/download/"
int update_main(const char *url, const char *sum, const char *file) {
    const char *from = g_getenv("PLATELET_RELEASES");  // for the tests
    if (!g_str_has_prefix(url, from && *from ? from : RELEASES) || strstr(url, "..") || strlen(sum) != 64) return 5;
    char *real = realpath(file, NULL);
    struct stat old;
    if (!real || stat(real, &old) || !S_ISREG(old.st_mode)) { free(real); return 4; }
    char *fresh = g_strconcat(real, ".new", NULL);
    unlink(fresh);
    int fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    int end = fd < 0 ? 4 : 0;
    if (fd >= 0) close(fd);
    if (!end && !pull(url, sum, fresh)) end = 2;
    if (!end) {
        // An AppImage is an ELF program with `AI` and a 2 at byte 8.
        unsigned char head[11] = {0};
        fd = open(fresh, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0 || read(fd, head, sizeof head) != sizeof head || memcmp(head, "\177ELF", 4) || memcmp(head + 8, "AI\2", 3)) end = 3;
        else if (fchmod(fd, (old.st_mode & 0777) | S_IXUSR) || fsync(fd) || rename(fresh, real)) end = 4;
        if (fd >= 0) close(fd);
    }
    if (end) unlink(fresh);
    g_free(fresh);
    free(real);
    return end;
}
