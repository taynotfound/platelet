// Stands in for `devices.c` in tests, so that no real key, Bluetooth adapter or server is ever touched.
// Keys are Unix sockets that end in `.key` in the folder PLATELET_TEST_KEYS; one that ends in
// `.locked` may not be opened. What would come by Bluetooth comes to the socket `air` there, unless there is a
// file `no-bluetooth`; and every server is the one at PLATELET_TEST_TUNNEL.
#include "../../devices.h"
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

GPtrArray *devices_usb(void) {
    GPtrArray *all = g_ptr_array_new();
    const char *place = g_getenv("PLATELET_TEST_KEYS");
    GDir *dir = place ? g_dir_open(place, 0, NULL) : NULL;
    for (const char *name; dir && (name = g_dir_read_name(dir));) {
        bool locked = g_str_has_suffix(name, ".locked");
        if (!locked && !g_str_has_suffix(name, ".key")) continue;
        Device *d = g_new0(Device, 1);
        d->path = g_build_filename(place, name, NULL);
        d->in = d->out = strstr(name, "wide") ? 512 : 64;
        d->locked = locked;
        g_strlcpy(d->model, "0003:1050:0407", sizeof d->model);
        g_ptr_array_add(all, d);
    }
    if (dir) g_dir_close(dir);
    return all;
}

int devices_open(const char *path) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    g_strlcpy(a.sun_path, path, sizeof a.sun_path);
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

static void (*tell)(const uint8_t advert[20], void *u);
static void *tell_u;

static gboolean on_air(GIOChannel *c, GIOCondition on, gpointer u) {
    (void)on; (void)u;
    uint8_t d[64];
    if (read(g_io_channel_unix_get_fd(c), d, sizeof d) == 20 && tell) tell(d, tell_u);
    return tell != NULL;
}

const char *devices_listen(void (*heard)(const uint8_t advert[20], void *u), void *u) {
    const char *place = g_getenv("PLATELET_TEST_KEYS");
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    char *off = g_build_filename(place ? place : "/nowhere", "no-bluetooth", NULL);
    bool none = !place || g_file_test(off, G_FILE_TEST_EXISTS);
    g_free(off);
    if (none) return "Bluetooth is switched off, and it is what finds the phone. Switch it on and try again.";
    g_snprintf(a.sun_path, sizeof a.sun_path, "%s/air", place);
    unlink(a.sun_path);
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (bind(fd, (struct sockaddr *)&a, sizeof a)) return "no socket for the test";
    tell = heard;
    tell_u = u;
    g_io_add_watch(g_io_channel_unix_new(fd), G_IO_IN, on_air, NULL);
    return NULL;
}

void devices_deaf(void) { tell = NULL; }

char *devices_server(const char *host) {
    const char *to = g_getenv("PLATELET_TEST_TUNNEL");
    return g_strdup_printf("%s/%s", to ? to : "ws://127.0.0.1:9", host);
}
