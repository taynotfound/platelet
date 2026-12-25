#!/usr/bin/env python3
"""Checks how devices.c listens for phones, with a stand-in for BlueZ on a D-Bus of its own. The names and types are
those of BlueZ's doc/org.bluez.Adapter.rst and org.bluez.Device.rst. The computer's own Bluetooth is not touched.

usage: bluez_test.py PROGRAM     built from bluez_test.c
"""
import os, select, subprocess, sys, tempfile
import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

XML = """<node><interface name="org.freedesktop.DBus.ObjectManager"><method name="GetManagedObjects"><arg type="a{oa{sa{sv}}}" direction="out"/></method>
<signal name="InterfacesAdded"><arg type="o"/><arg type="a{sa{sv}}"/></signal></interface>
<interface name="org.bluez.Adapter1"><method name="SetDiscoveryFilter"><arg type="a{sv}" direction="in"/></method><method name="StartDiscovery"/><method name="StopDiscovery"/></interface></node>"""
FIDO, OLD, OTHER = ("0000%s-0000-1000-8000-00805f9b34fb" % x for x in ("fff9", "fde2", "180f"))
v = GLib.Variant


class Bluez:
    def __init__(self, address):
        self.calls, self.adapters, self.refuse = [], {}, False
        self.bus = Gio.DBusConnection.new_for_address_sync(address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
        self.bus.call_sync("org.freedesktop.DBus", "/", "org.freedesktop.DBus", "RequestName", v("(su)", ("org.bluez", 0)), None, 0, 2000, None)
        node = Gio.DBusNodeInfo.new_for_xml(XML)
        self.bus.register_object("/", node.interfaces[0], self.on_call, None, None)
        self.bus.register_object("/org/bluez/hci1", node.interfaces[1], self.on_call, None, None)

    def on_call(self, bus, sender, path, face, method, args, back):
        self.calls.append((path, method, args.unpack()))
        if method == "GetManagedObjects":
            back.return_value(v("(a{oa{sa{sv}}})", ({"/org/bluez": {"org.bluez.AgentManager1": {}}, **{p: {"org.bluez.Adapter1": {"Powered": v("b", on), "Address": v("s", "00:00:00:00:00:00")}} for p, on in self.adapters.items()}},)))
        elif method == "StartDiscovery" and self.refuse:
            back.return_dbus_error("org.bluez.Error.NotReady", "no")
        else:
            back.return_value(None)

    def added(self, data, face="org.bluez.Device1"):
        self.bus.emit_signal(None, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", v("(oa{sa{sv}})", ("/org/bluez/hci1/dev_1", {face: {"RSSI": v("n", -50), "ServiceData": data}})))

    def changed(self, data, face="org.bluez.Device1"):
        self.bus.emit_signal(None, "/org/bluez/hci1/dev_1", "org.freedesktop.DBus.Properties", "PropertiesChanged", v("(sa{sv}as)", (face, {"ServiceData": data}, [])))


def lines(p, secs=0.7):
    """What the program prints, while the stand-in answers."""
    out, end = b"", GLib.get_monotonic_time() + secs * 1e6
    while GLib.get_monotonic_time() < end:
        while GLib.MainContext.default().iteration(False):
            pass
        if select.select([p.stdout], [], [], 0.01)[0]:
            got = os.read(p.stdout.fileno(), 4096)
            if not got:
                break
            out += got
    return out.decode().split("\n")[:-1]


with tempfile.TemporaryDirectory() as place:
    conf = place + "/bus.conf"
    open(conf, "w").write(f'<busconfig><type>session</type><listen>unix:path={place}/bus</listen><policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>')
    daemon = subprocess.Popen(["dbus-daemon", "--config-file=" + conf, "--nofork", "--print-address"], stdout=subprocess.PIPE, text=True)
    try:
        address = daemon.stdout.readline().strip()
        run = lambda: subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=address))
        assert "not running" in lines(run())[0]
        b = Bluez(address)
        assert "no Bluetooth" in lines(run())[0]
        b.adapters = {"/org/bluez/hci0": False}
        assert "switched off" in lines(run())[0]
        b.adapters["/org/bluez/hci1"] = True
        b.refuse = True
        assert "could not start" in lines(run())[0]
        b.refuse = False
        b.calls.clear()
        p = run()
        assert lines(p) == ["listening"]
        assert b.calls[-2:] == [("/org/bluez/hci1", "SetDiscoveryFilter", ({"Transport": "le", "DuplicateData": True},)), ("/org/bluez/hci1", "StartDiscovery", ())], b.calls
        one, two = bytes(range(20)), bytes(range(20, 40))
        d = lambda uuid, data: v("a{sv}", {OTHER: v("ay", b"zzz"), uuid: v("ay", data)})
        for say in (b.added, b.changed):
            say(d(FIDO, one))
            say(d(OLD, two))
            # Of the wrong length or type, of another service, or of something that is no device.
            for wrong in (d(FIDO, one[:19]), d(FIDO, one + b"x"), d(FIDO, b""), d(OTHER, one), v("s", "x"), v("a{sv}", {FIDO: v("s", "x" * 20)}), v("a{sv}", {FIDO: v("au", [1] * 20)})):
                say(wrong)
            say(d(FIDO, one), face="org.bluez.Adapter1")
        assert lines(p) == [one.hex(), two.hex()] * 2
        p.stdin.close()
        lines(p)
        assert b.calls[-1][1] == "StopDiscovery" and p.wait(3) == 0
        print("ok listening for a phone")
    finally:
        daemon.terminate()
        daemon.wait()
