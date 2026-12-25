// Runs the Bluetooth part of devices.c by itself and prints what it hears, for bluez_test.py.
#include "../../devices.c"
#include <stdio.h>

static void heard(const uint8_t d[20], void *u) {
    (void)u;
    for (int i = 0; i < 20; i++) printf("%02x", d[i]);
    printf("\n");
    fflush(stdout);
}

static gboolean over(gpointer loop) { g_main_loop_quit(loop); return G_SOURCE_REMOVE; }
static gboolean on_input(GIOChannel *c, GIOCondition on, gpointer loop) { (void)c; (void)on; devices_deaf(); g_timeout_add(300, over, loop); return G_SOURCE_REMOVE; }

int main(void) {
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    const char *why = devices_listen(heard, NULL);
    printf("%s\n", why ? why : "listening");
    fflush(stdout);
    if (why) return 0;
    g_io_add_watch(g_io_channel_unix_new(0), G_IO_IN | G_IO_HUP, on_input, loop);
    g_main_loop_run(loop);
}
