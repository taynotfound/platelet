#!/usr/bin/env python3
"""The place of the computer, from a pretend GeoClue: where_test.py PATH/TO/platelet-push, with dbus-daemon and Python's `gi`."""
import os, subprocess, sys, tempfile, threading
from gi.repository import Gio, GLib

G = "org.freedesktop.GeoClue2"
MANAGER = f"<node><interface name='{G}.Manager'><method name='GetClient'><arg type='o' direction='out'/></method></interface></node>"
CLIENT = f"""<node><interface name='{G}.Client'><method name='Start'/><property name='DesktopId' type='s' access='readwrite'/>
<property name='RequestedAccuracyLevel' type='u' access='readwrite'/><signal name='LocationUpdated'><arg type='o'/><arg type='o'/></signal></interface></node>"""
SPOT = f"""<node><interface name='{G}.Location'><property name='Latitude' type='d' access='read'/><property name='Longitude' type='d' access='read'/>
<property name='Accuracy' type='d' access='read'/></interface></node>"""
bad = 0


def check(name, ok, *more):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", name, *(() if ok else more))


conf = tempfile.NamedTemporaryFile("w", suffix=".conf")
conf.write("""<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><policy context="default"><allow send_destination="*" eavesdrop="true"/>
<allow eavesdrop="true"/><allow own="*"/></policy></busconfig>""")
conf.flush()
daemon = subprocess.Popen(["dbus-daemon", "--config-file=" + conf.name, "--nofork", "--print-address"], env={k: v for k, v in os.environ.items() if k != "LD_LIBRARY_PATH"}, stdout=subprocess.PIPE, text=True)
address = daemon.stdout.readline().strip()
bus = Gio.DBusConnection.new_for_address_sync(address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
asked, spots, refuse = {}, {"/spot/1": (52.5, 13.25, 40.0), "/spot/2": (-33.9, 151.2, 900.0)}, False


def move(path):
    bus.emit_signal(None, "/client", G + ".Client", "LocationUpdated", GLib.Variant("(oo)", ("/", path)))


def on_call(c, sender, path, face, method, args, answer):
    if method == "GetClient":
        answer.return_value(GLib.Variant("(o)", ("/client",)))
    elif refuse:
        answer.return_dbus_error("org.freedesktop.DBus.Error.AccessDenied", "no")
    else:
        answer.return_value(None)
        move("/spot/1")


def on_get(c, sender, path, face, name):
    return GLib.Variant("d", spots[path][["Latitude", "Longitude", "Accuracy"].index(name)]) if path in spots else GLib.Variant("s" if name == "DesktopId" else "u", asked.get(name))


def on_set(c, sender, path, face, name, value):
    asked[name] = value.unpack()
    return True


for path, xml in [("/org/freedesktop/GeoClue2/Manager", MANAGER), ("/client", CLIENT), *((s, SPOT) for s in spots)]:
    bus.register_object(path, Gio.DBusNodeInfo.new_for_xml(xml).interfaces[0], on_call, on_get, on_set)
Gio.bus_own_name_on_connection(bus, G, Gio.BusNameOwnerFlags.NONE, None, None)
threading.Thread(target=GLib.MainLoop().run, daemon=True).start()
env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=address, DBUS_SESSION_BUS_ADDRESS="unix:path=/nowhere")
start = lambda **more: subprocess.Popen([sys.argv[1], "where"], env=dict(env, **more), stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
read = lambda p: [float(x) if x != "none" else x for x in p.stdout.readline().split()]
try:
    p = start()
    check("the place comes", (got := read(p)) == [52.5, 13.25, 40.0], got)
    check("asked in the browser's name and as exactly as possible", asked == {"DesktopId": "platelet", "RequestedAccuracyLevel": 8}, asked)
    move("/spot/2")
    check("a new place follows", (got := read(p)) == [-33.9, 151.2, 900.0], got)
    p.stdin.close()
    check("it ends with its input", p.wait(5) == 0)
    refuse = True
    p = start()
    check("a refusal is told", (got := read(p)) == ["none"], got)
    p.kill()
    p = start(DBUS_SYSTEM_BUS_ADDRESS="unix:path=/nowhere")
    check("and so is a computer without any such service", (got := read(p)) == ["none"], got)
    p.kill()
finally:
    daemon.kill()
sys.exit(bad > 0)
