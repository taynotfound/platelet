// Shows the film or song played last to the desktop, as MPRIS has it: https://specifications.freedesktop.org/mpris-spec
// So the media keys work, and the panel and the lock screen have their buttons. WebKit has this built in, but in the
// page's process, which here cannot reach the desktop's bus and is not to. A private tab gives no title.
#include "song.h"
#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SECOND 1000000.0
static struct {
    int view;
    char *frame, *title, *artist, *album;
    bool playing, next, previous;
    double at, length;
    gint64 when; // `at` was right then
    unsigned count;
} now;
static WebKitScriptMessageReply *waiting; // the page of `now` waits for a word
static GDBusConnection *bus;
static guint name, parts[2];

static const char FACE[] =
    "<node><interface name='org.mpris.MediaPlayer2'><method name='Raise'/><method name='Quit'/>"
    "<property name='CanQuit' type='b' access='read'/><property name='CanRaise' type='b' access='read'/>"
    "<property name='HasTrackList' type='b' access='read'/><property name='Identity' type='s' access='read'/>"
    "<property name='DesktopEntry' type='s' access='read'/><property name='SupportedUriSchemes' type='as' access='read'/>"
    "<property name='SupportedMimeTypes' type='as' access='read'/></interface>"
    "<interface name='org.mpris.MediaPlayer2.Player'><method name='Next'/><method name='Previous'/><method name='Pause'/>"
    "<method name='PlayPause'/><method name='Stop'/><method name='Play'/><method name='Seek'><arg direction='in' name='Offset' type='x'/></method>"
    "<method name='SetPosition'><arg direction='in' name='TrackId' type='o'/><arg direction='in' name='Position' type='x'/></method>"
    "<method name='OpenUri'><arg direction='in' name='Uri' type='s'/></method><signal name='Seeked'><arg name='Position' type='x'/></signal>"
    "<property name='PlaybackStatus' type='s' access='read'/><property name='Rate' type='d' access='read'/>"
    "<property name='Metadata' type='a{sv}' access='read'/><property name='Volume' type='d' access='read'/>"
    "<property name='Position' type='x' access='read'/><property name='MinimumRate' type='d' access='read'/>"
    "<property name='MaximumRate' type='d' access='read'/><property name='CanGoNext' type='b' access='read'/>"
    "<property name='CanGoPrevious' type='b' access='read'/><property name='CanPlay' type='b' access='read'/>"
    "<property name='CanPause' type='b' access='read'/><property name='CanSeek' type='b' access='read'/>"
    "<property name='CanControl' type='b' access='read'/></interface></node>";
#define PLAYER "org.mpris.MediaPlayer2.Player"
#define PLACE "/org/mpris/MediaPlayer2"

static void answer(WebKitScriptMessageReply *to, const char *word) {
    JSCContext *c = jsc_context_new();
    JSCValue *text = jsc_value_new_string(c, word);
    webkit_script_message_reply_return_value(to, text);
    g_object_unref(text);
    g_object_unref(c);
    webkit_script_message_reply_unref(to);
}

static void tell(const char *word) {
    if (waiting) answer(g_steal_pointer(&waiting), word);
}

static gint64 position(void) {
    double at = now.at * SECOND + (now.playing ? (double)(g_get_monotonic_time() - now.when) : 0);
    if (now.length > 0) at = MIN(at, now.length * SECOND);
    return (gint64)MAX(at, 0);
}

static char *track(void) { return g_strdup_printf("/gg/platelet/song/%u", now.count); }

static GVariant *metadata(void) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    char *id = track();
    g_variant_builder_add(&b, "{sv}", "mpris:trackid", g_variant_new_object_path(id));
    g_free(id);
    if (now.length > 0) g_variant_builder_add(&b, "{sv}", "mpris:length", g_variant_new_int64((gint64)(now.length * SECOND)));
    g_variant_builder_add(&b, "{sv}", "xesam:title", g_variant_new_string(now.title ? now.title : ""));
    if (now.artist && *now.artist) g_variant_builder_add(&b, "{sv}", "xesam:artist", g_variant_new_strv((const char *const[]){ now.artist }, 1));
    if (now.album && *now.album) g_variant_builder_add(&b, "{sv}", "xesam:album", g_variant_new_string(now.album));
    return g_variant_builder_end(&b);
}

static GVariant *get(GDBusConnection *c, const char *who, const char *path, const char *face, const char *what, GError **e, gpointer u) {
    (void)c; (void)who; (void)path; (void)face; (void)u; (void)e;
    if (!strcmp(what, "Identity")) return g_variant_new_string("Platelet");
    if (!strcmp(what, "DesktopEntry")) return g_variant_new_string("platelet");
    if (g_str_has_prefix(what, "Supported")) return g_variant_new_strv(NULL, 0);
    if (!strcmp(what, "PlaybackStatus")) return g_variant_new_string(now.playing ? "Playing" : "Paused");
    if (!strcmp(what, "Metadata")) return metadata();
    if (!strcmp(what, "Position")) return g_variant_new_int64(position());
    if (g_str_has_suffix(what, "Rate") || !strcmp(what, "Volume")) return g_variant_new_double(1);
    if (!strcmp(what, "CanGoNext")) return g_variant_new_boolean(now.next);
    if (!strcmp(what, "CanGoPrevious")) return g_variant_new_boolean(now.previous);
    if (!strcmp(what, "CanSeek")) return g_variant_new_boolean(now.length > 0);
    return g_variant_new_boolean(!strcmp(what, "CanPlay") || !strcmp(what, "CanPause") || !strcmp(what, "CanControl"));
}

static void call(GDBusConnection *c, const char *who, const char *path, const char *face, const char *what, GVariant *with, GDBusMethodInvocation *i, gpointer u) {
    (void)c; (void)who; (void)path; (void)face; (void)u;
    static const char *const words[][2] = { { "Next", "next" }, { "Previous", "previous" }, { "Pause", "pause" }, { "PlayPause", "toggle" }, { "Stop", "stop" }, { "Play", "play" } };
    for (size_t k = 0; k < G_N_ELEMENTS(words); k++) if (!strcmp(what, words[k][0])) tell(words[k][1]);
    char number[G_ASCII_DTOSTR_BUF_SIZE], *word = NULL;
    gint64 x = 0;
    if (!strcmp(what, "Seek")) {
        g_variant_get(with, "(x)", &x);
        word = g_strdup_printf("by %s", g_ascii_formatd(number, sizeof number, "%.3f", (double)x / SECOND));
    }
    if (!strcmp(what, "SetPosition")) {
        const char *id;
        char *mine = track();
        g_variant_get(with, "(&ox)", &id, &x);
        if (!strcmp(id, mine) && x >= 0) word = g_strdup_printf("to %s", g_ascii_formatd(number, sizeof number, "%.3f", (double)x / SECOND));
        g_free(mine);
    }
    if (word) tell(word);
    g_free(word);
    g_dbus_method_invocation_return_value(i, NULL);
}

static void changed(void) {
    if (!bus || !parts[1]) return;
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    static const char *const all[] = { "PlaybackStatus", "Metadata", "CanGoNext", "CanGoPrevious", "CanSeek" };
    for (size_t k = 0; k < G_N_ELEMENTS(all); k++) g_variant_builder_add(&b, "{sv}", all[k], get(NULL, NULL, NULL, NULL, all[k], NULL, NULL));
    g_dbus_connection_emit_signal(bus, NULL, PLACE, "org.freedesktop.DBus.Properties", "PropertiesChanged", g_variant_new("(sa{sv}as)", PLAYER, &b, NULL), NULL);
    g_dbus_connection_emit_signal(bus, NULL, PLACE, PLAYER, "Seeked", g_variant_new("(x)", position()), NULL);
}

static void on_bus(GDBusConnection *c, const char *mine, gpointer u) {
    (void)mine; (void)u;
    static GDBusNodeInfo *faces;
    static const GDBusInterfaceVTable does = { .method_call = call, .get_property = get };
    if (!faces) faces = g_dbus_node_info_new_for_xml(FACE, NULL);
    bus = c;
    for (int i = 0; i < 2 && faces; i++) parts[i] = g_dbus_connection_register_object(c, PLACE, faces->interfaces[i], &does, NULL, NULL, NULL);
}

static void show(void) {
    if (name) { changed(); return; }
    char *mine = g_strdup_printf("org.mpris.MediaPlayer2.platelet.instance%d", (int)getpid());
    name = g_bus_own_name(G_BUS_TYPE_SESSION, mine, G_BUS_NAME_OWNER_FLAGS_NONE, on_bus, NULL, NULL, NULL, NULL);
    g_free(mine);
}

static void end(void) {
    tell("over");
    for (int i = 0; i < 2; i++) if (parts[i]) { g_dbus_connection_unregister_object(bus, parts[i]); parts[i] = 0; }
    if (name) { g_bus_unown_name(name); name = 0; }
    bus = NULL;
    now.view = 0;
    now.playing = false;
    g_clear_pointer(&now.frame, g_free);
}

static void put(char **at, const char *text) {
    g_free(*at);
    char *good = g_utf8_make_valid(text, -1);
    *at = good;
}

bool song_say(int view, bool alone, const char *text, WebKitScriptMessageReply *reply) {
    char **w = g_strsplit(text, "\t", 11);
    guint n = g_strv_length(w);
    bool kept = false, mine = n > 1 && now.view == view && now.frame && !strcmp(now.frame, w[0]);
    if (n == 2 && !strcmp(w[1], "wait")) {
        if (mine) {
            tell("over");
            waiting = webkit_script_message_reply_ref(reply);
            kept = true;
        }
    } else if (n == 2 && !strcmp(w[1], "gone")) {
        if (mine) end();
    } else if (n == 10 && !strcmp(w[1], "now")) {
        bool playing = *w[3] == '1';
        // One that plays takes over from another; one that has stopped only speaks for itself.
        if (mine || playing) {
            if (!mine) { tell("over"); put(&now.frame, w[0]); now.view = view; }
            const char *title = alone ? "Private tab" : w[7];
            if (!mine || !now.title || strcmp(now.title, title)) now.count++;
            put(&now.title, title);
            put(&now.artist, alone ? "" : w[8]);
            put(&now.album, alone ? "" : w[9]);
            now.at = g_ascii_strtod(w[2], NULL);
            now.when = g_get_monotonic_time();
            now.playing = playing;
            now.length = g_ascii_strtod(w[4], NULL);
            now.next = *w[5] == '1';
            now.previous = *w[6] == '1';
            show();
        }
    }
    g_strfreev(w);
    return kept;
}

void song_gone(int view) { if (view && view == now.view) end(); }
