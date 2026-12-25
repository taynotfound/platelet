// See devices.h.
#include "devices.h"
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <string.h>
#include <unistd.h>

GPtrArray *devices_usb(void) {
    GPtrArray *all = g_ptr_array_new();
    GDir *dir = g_dir_open("/sys/class/hidraw", 0, NULL);
    for (const char *name; dir && (name = g_dir_read_name(dir));) {
        if (!g_str_has_prefix(name, "hidraw") || strlen(name) > 16) continue;
        char *at = g_strdup_printf("/sys/class/hidraw/%s/device/report_descriptor", name), *d = NULL;
        gsize n = 0;
        Device one = { 0 };
        if (g_file_get_contents(at, &d, &n, NULL) && device_is_key((const uint8_t *)d, n, &one.in, &one.out)) {
            one.path = g_strdup_printf("/dev/%s", name);
            one.locked = access(one.path, R_OK | W_OK) != 0;
            // The device above it is called like 0003:1050:0407.0005: bus, maker, product and a count.
            char *up = g_strdup_printf("/sys/class/hidraw/%s/device", name), *to = g_file_read_link(up, NULL), *id = to ? g_path_get_basename(to) : g_strdup("");
            if (strlen(id) > 14 && id[14] == '.' && strspn(id, "0123456789ABCDEF:") == 14) g_strlcpy(one.model, id, 15);
            g_free(up); g_free(to); g_free(id);
            g_ptr_array_add(all, g_memdup2(&one, sizeof one));
        }
        g_free(at); g_free(d);
    }
    if (dir) g_dir_close(dir);
    return all;
}

int devices_open(const char *path) { return open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK); }

// --- Bluetooth, through BlueZ, the service that every Linux desktop has for it.

static GDBusConnection *bus;
static char *adapter;
static guint watches[2];
static void (*tell)(const uint8_t advert[20], void *u);
static void *tell_u;

static void read_device(GVariant *props) {
    GVariant *all = g_variant_lookup_value(props, "ServiceData", G_VARIANT_TYPE("a{sv}"));
    if (!all) return;
    // The number the FIDO Alliance has for this, and an older one of Google's.
    static const char *const OURS[] = { "0000fff9-0000-1000-8000-00805f9b34fb", "0000fde2-0000-1000-8000-00805f9b34fb" };
    for (int i = 0; i < 2 && tell; i++) {
        GVariant *v = g_variant_lookup_value(all, OURS[i], G_VARIANT_TYPE_BYTESTRING);
        gsize n = 0;
        const uint8_t *d = v ? g_variant_get_fixed_array(v, &n, 1) : NULL;
        if (n == 20) tell(d, tell_u);
        if (v) g_variant_unref(v);
    }
    g_variant_unref(all);
}

static void on_signal(GDBusConnection *c, const char *from, const char *path, const char *face, const char *name, GVariant *args, gpointer u) {
    (void)c; (void)from; (void)path; (void)face; (void)u;
    GVariant *props = NULL;
    if (!strcmp(name, "InterfacesAdded") && g_variant_is_of_type(args, G_VARIANT_TYPE("(oa{sa{sv}})"))) {
        GVariant *faces = g_variant_get_child_value(args, 1);
        props = g_variant_lookup_value(faces, "org.bluez.Device1", G_VARIANT_TYPE_VARDICT);
        g_variant_unref(faces);
    } else if (!strcmp(name, "PropertiesChanged") && g_variant_is_of_type(args, G_VARIANT_TYPE("(sa{sv}as)"))) props = g_variant_get_child_value(args, 1);
    if (props) { read_device(props); g_variant_unref(props); }
}

static GVariant *call(const char *path, const char *face, const char *method, GVariant *args, const char *reply) {
    return g_dbus_connection_call_sync(bus, "org.bluez", path, face, method, args, reply ? G_VARIANT_TYPE(reply) : NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
}

const char *devices_listen(void (*heard)(const uint8_t advert[20], void *u), void *u) {
    bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    GVariant *all = bus ? call("/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL, "(a{oa{sa{sv}}})") : NULL;
    if (!all) return "Bluetooth is not running on this computer.";
    GVariantIter *i;
    const char *path;
    GVariant *faces;
    bool any = false;
    g_variant_get(all, "(a{oa{sa{sv}}})", &i);
    while (g_variant_iter_next(i, "{&o@a{sa{sv}}}", &path, &faces)) {
        GVariant *a = g_variant_lookup_value(faces, "org.bluez.Adapter1", G_VARIANT_TYPE_VARDICT);
        gboolean on = FALSE;
        if (a) { any = true; g_variant_lookup(a, "Powered", "b", &on); g_variant_unref(a); }
        if (on && !adapter) adapter = g_strdup(path);
        g_variant_unref(faces);
    }
    g_variant_iter_free(i);
    g_variant_unref(all);
    if (!any) return "This computer has no Bluetooth, which finds the phone.";
    if (!adapter) return "Bluetooth is switched off, and it is what finds the phone. Switch it on and try again.";
    tell = heard;
    tell_u = u;
    watches[0] = g_dbus_connection_signal_subscribe(bus, "org.bluez", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_signal, NULL, NULL);
    watches[1] = g_dbus_connection_signal_subscribe(bus, "org.bluez", "org.freedesktop.DBus.Properties", "PropertiesChanged", NULL, "org.bluez.Device1", G_DBUS_SIGNAL_FLAGS_NONE, on_signal, NULL, NULL);
    GVariantBuilder want;
    g_variant_builder_init(&want, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&want, "{sv}", "Transport", g_variant_new_string("le"));
    g_variant_builder_add(&want, "{sv}", "DuplicateData", g_variant_new_boolean(TRUE));
    GVariant *set = call(adapter, "org.bluez.Adapter1", "SetDiscoveryFilter", g_variant_new("(a{sv})", &want), NULL);
    if (set) g_variant_unref(set);
    GVariant *go = call(adapter, "org.bluez.Adapter1", "StartDiscovery", NULL, NULL);
    if (!go) { devices_deaf(); return "Bluetooth could not start to listen. Something else may be using it."; }
    g_variant_unref(go);
    return NULL;
}

// BlueZ also stops by itself when this program ends.
void devices_deaf(void) {
    tell = NULL;
    for (int i = 0; i < 2; i++) if (watches[i]) { g_dbus_connection_signal_unsubscribe(bus, watches[i]); watches[i] = 0; }
    if (adapter) g_dbus_connection_call(bus, "org.bluez", adapter, "org.bluez.Adapter1", "StopDiscovery", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
    g_clear_pointer(&adapter, g_free);
}

char *devices_server(const char *host) { return g_strdup_printf("wss://%s", host); }
