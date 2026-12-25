// See keyway.h.
#include "keyway.h"
#include <gio/gio.h>
#include <string.h>
#include <unistd.h>

struct KeyWay { GSubprocess *process; GDataInputStream *from; GCancellable *off; void (*said)(void *u, const char *line); void *u; int refs; };

static void let_go(KeyWay *k) {
    if (--k->refs) return;
    g_clear_object(&k->from);
    g_clear_object(&k->process);
    g_object_unref(k->off);
    g_free(k);
}

static void read_on(KeyWay *k);
static void on_said(GObject *from, GAsyncResult *result, gpointer u) {
    KeyWay *k = u;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(from), result, NULL, NULL);
    // `said` may stop us, so whether to go on is asked afterwards.
    if (!g_cancellable_is_cancelled(k->off)) k->said(k->u, line);
    if (line && !g_cancellable_is_cancelled(k->off)) read_on(k);
    g_free(line);
    let_go(k);
}

static void read_on(KeyWay *k) {
    k->refs++;
    g_data_input_stream_read_line_async(k->from, G_PRIORITY_DEFAULT, k->off, on_said, k);
}

KeyWay *keyway_start(const char *ask, void (*said)(void *u, const char *line), void *u) {
    // It lies beside the engine's own program.
    char self[4096];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n <= 0) return NULL;
    self[n] = 0;
    char *dir = g_path_get_dirname(self), *path = g_build_filename(dir, "platelet-key", NULL);
    KeyWay *k = g_new0(KeyWay, 1);
    k->refs = 1; k->said = said; k->u = u;
    k->off = g_cancellable_new();
    k->process = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE, NULL, path, NULL);
    g_free(dir); g_free(path);
    if (!k->process) { let_go(k); return NULL; }
    k->from = g_data_input_stream_new(g_subprocess_get_stdout_pipe(k->process));
    keyway_say(k, ask);
    read_on(k);
    return k;
}

void keyway_say(KeyWay *k, const char *line) {
    // Short enough for the pipe to hold it at once.
    GOutputStream *to = g_subprocess_get_stdin_pipe(k->process);
    if (g_output_stream_write_all(to, line, strlen(line), NULL, NULL, NULL)) g_output_stream_write_all(to, "\n", 1, NULL, NULL, NULL);
}

void keyway_stop(KeyWay *k) {
    g_output_stream_close(g_subprocess_get_stdin_pipe(k->process), NULL, NULL);
    g_cancellable_cancel(k->off);
    let_go(k);
}
