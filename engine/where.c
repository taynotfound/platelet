// Where this computer is, for pages of the engine for calls: `platelet-push where`.
//
// Asks the system's own service, GeoClue, or the desktop's portal where the system's bus is out of reach, as in the
// cage. Writes `LATITUDE LONGITUDE METRES` for each new place and `none` if there is no answer. Ends when its input does.
#include "where.h"
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>

#define GEO "org.freedesktop.GeoClue2"
#define DESK "org.freedesktop.portal.Desktop"
#define PLACE "org.freedesktop.portal.Location"

static void none(void) { puts("none"); fflush(stdout); }

static void place(double lat, double lon, double metres) {
    char a[G_ASCII_DTOSTR_BUF_SIZE], b[G_ASCII_DTOSTR_BUF_SIZE], c[G_ASCII_DTOSTR_BUF_SIZE];
    if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)) return;
    if (!(metres >= 0 && metres < 1e8)) metres = 1e5;
    printf("%s %s %s\n", g_ascii_dtostr(a, sizeof a, lat), g_ascii_dtostr(b, sizeof b, lon), g_ascii_dtostr(c, sizeof c, metres));
    fflush(stdout);
}

static double number(GVariant *all, const char *name, double otherwise) {
    double n = otherwise;
    g_variant_lookup(all, name, "d", &n);
    return n;
}

static GVariant *call(GDBusConnection *bus, const char *to, const char *path, const char *face, const char *name, GVariant *args, const char *type) {
    return g_dbus_connection_call_sync(bus, to, path, face, name, args, type ? G_VARIANT_TYPE(type) : NULL, G_DBUS_CALL_FLAGS_NONE, 20000, NULL, NULL);
}

static void on_moved(GDBusConnection *bus, const char *from, const char *path, const char *face, const char *name, GVariant *v, gpointer u) {
    (void)from; (void)path; (void)face; (void)name; (void)u;
    const char *now;
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE("(oo)"))) return;
    g_variant_get(v, "(&o&o)", NULL, &now);
    GVariant *r = call(bus, GEO, now, "org.freedesktop.DBus.Properties", "GetAll", g_variant_new("(s)", GEO ".Location"), "(a{sv})");
    if (!r) return;
    GVariant *all = g_variant_get_child_value(r, 0);
    place(number(all, "Latitude", 999), number(all, "Longitude", 999), number(all, "Accuracy", 1e5));
    g_variant_unref(all);
    g_variant_unref(r);
}

static bool by_geoclue(void) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!bus) return false;
    g_dbus_connection_set_exit_on_close(bus, FALSE);
    GVariant *r = call(bus, GEO, "/org/freedesktop/GeoClue2/Manager", GEO ".Manager", "GetClient", NULL, "(o)");
    if (!r) return false;
    char *client;
    g_variant_get(r, "(o)", &client);
    g_variant_unref(r);
    const struct { const char *name; GVariant *value; } props[] = { { "DesktopId", g_variant_new_string("platelet") }, { "RequestedAccuracyLevel", g_variant_new_uint32(8) } };
    for (int i = 0; i < 2; i++) if ((r = call(bus, GEO, client, "org.freedesktop.DBus.Properties", "Set", g_variant_new("(ssv)", GEO ".Client", props[i].name, props[i].value), NULL))) g_variant_unref(r);
    g_dbus_connection_signal_subscribe(bus, GEO, GEO ".Client", "LocationUpdated", client, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_moved, NULL, NULL);
    r = call(bus, GEO, client, GEO ".Client", "Start", NULL, NULL);
    g_free(client);
    if (!r) none(); else g_variant_unref(r); // Refused by the owner's settings: the portal would only ask the same service.
    return true;
}

static void on_place(GDBusConnection *bus, const char *from, const char *path, const char *face, const char *name, GVariant *v, gpointer u) {
    (void)bus; (void)from; (void)path; (void)face; (void)name; (void)u;
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE("(oa{sv})"))) return;
    GVariant *all = g_variant_get_child_value(v, 1);
    place(number(all, "Latitude", 999), number(all, "Longitude", 999), number(all, "Accuracy", 1e5));
    g_variant_unref(all);
}
static void on_reply(GDBusConnection *bus, const char *from, const char *path, const char *face, const char *name, GVariant *v, gpointer u) {
    (void)bus; (void)from; (void)path; (void)face; (void)name; (void)u;
    guint32 answer = 1;
    if (g_variant_is_of_type(v, G_VARIANT_TYPE("(ua{sv})"))) g_variant_get_child(v, 0, "u", &answer);
    if (answer) none();
}

static bool by_portal(void) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return false;
    g_dbus_connection_set_exit_on_close(bus, FALSE);
    GVariantBuilder o;
    g_variant_builder_init(&o, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&o, "{sv}", "session_handle_token", g_variant_new_string("platelet"));
    g_variant_builder_add(&o, "{sv}", "accuracy", g_variant_new_uint32(5));
    GVariant *r = call(bus, DESK, "/org/freedesktop/portal/desktop", PLACE, "CreateSession", g_variant_new("(a{sv})", &o), "(o)");
    if (!r) return false;
    char *session;
    g_variant_get(r, "(o)", &session);
    g_variant_unref(r);
    g_dbus_connection_signal_subscribe(bus, DESK, PLACE, "LocationUpdated", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_place, NULL, NULL);
    g_dbus_connection_signal_subscribe(bus, DESK, "org.freedesktop.portal.Request", "Response", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_reply, NULL, NULL);
    g_variant_builder_init(&o, G_VARIANT_TYPE("a{sv}"));
    r = call(bus, DESK, "/org/freedesktop/portal/desktop", PLACE, "Start", g_variant_new("(osa{sv})", session, "", &o), "(o)");
    g_free(session);
    if (r) g_variant_unref(r);
    return r != NULL;
}

static gboolean on_end(GIOChannel *c, GIOCondition why, gpointer u) { (void)c; (void)why; g_main_loop_quit(u); return G_SOURCE_REMOVE; }

int where_main(void) {
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    if (!by_geoclue() && !by_portal()) none();
    g_io_add_watch(g_io_channel_unix_new(0), G_IO_IN | G_IO_HUP | G_IO_ERR, on_end, loop);
    g_main_loop_run(loop);
    return 0;
}
