#!/usr/bin/env python3
"""Buttons of notifications, from the line of the engine to the desktop and back: push_note_test.py PATH/TO/platelet-push,
with dbus-daemon and Python's `gi`. The desktop is one of our own, on a bus of its own."""
import os, shutil, socket, subprocess, sys, tempfile, threading
from gi.repository import Gio, GLib

FACE = """<node><interface name='org.freedesktop.Notifications'><method name='Notify'><arg type='s' direction='in'/><arg type='u' direction='in'/>
<arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='as' direction='in'/><arg type='a{sv}' direction='in'/>
<arg type='i' direction='in'/><arg type='u' direction='out'/></method></interface></node>"""
bad = 0


def check(name, ok, *more):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", name, *(() if ok else more))


room = tempfile.mkdtemp(prefix="pn")
daemon = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address"], env={k: v for k, v in os.environ.items() if k != "LD_LIBRARY_PATH"}, stdout=subprocess.PIPE, text=True)
address = daemon.stdout.readline().strip()
desk = Gio.DBusConnection.new_for_address_sync(address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
calls, came = [], threading.Event()


def on_call(c, sender, path, face, method, args, answer):
    calls.append(args.unpack())
    answer.return_value(GLib.Variant("(u)", (len(calls),)))
    came.set()


desk.register_object("/org/freedesktop/Notifications", Gio.DBusNodeInfo.new_for_xml(FACE).interfaces[0], on_call, None, None)
Gio.bus_own_name_on_connection(desk, "org.freedesktop.Notifications", Gio.BusNameOwnerFlags.NONE, None, None)
threading.Thread(target=GLib.MainLoop().run, daemon=True).start()
ear = socket.socket(socket.AF_UNIX)
ear.bind(room + "/s")
ear.listen(1)
ear.settimeout(10)
helper = subprocess.Popen([sys.argv[1], room], env=dict(os.environ, DBUS_SESSION_BUS_ADDRESS=address), stderr=subprocess.DEVNULL)
try:
    wire, _ = ear.accept()
    wire.settimeout(5)
    wire.sendall(f"home {room}/push\n".encode())

    def show(*parts):
        came.clear()
        wire.sendall(("push-note " + "\t".join(parts) + "\n").encode())
        came.wait(5)
        return calls[-1] if calls else None

    def press(number, key):
        # The number is only known to the helper once the answer to its call is in.
        GLib.usleep(300000)
        desk.emit_signal(None, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "ActionInvoked", GLib.Variant("(us)", (number, key)))
        said = b""
        try:
            while b"push-click" not in said or not said.endswith(b"\n"):
                said += wire.recv(4096)
        except TimeoutError:
            pass
        return [l for l in said.decode().split("\n") if l.startswith("push-click")]

    a = show("a.example", "Call", "Anna\\n<b>", "", "", "Take it", "Decline", "QUJD")
    check("both buttons reach the desktop", a and a[5] == ["default", "Open", "0", "Take it", "1", "Decline"], a)
    check("the second one comes back by its number", (p := press(1, "1")) == ["push-click QUJD 1"], p)
    a = show("a.example", "News", "", "", "", "", "", "REVG")
    check("without buttons there is only the notification itself", a and a[5] == ["default", "Open"], a)
    check("and a click on it names none", (p := press(2, "default")) == ["push-click REVG"], p)
    show("a.example", "News", "", "", "", "Read", "", "R0hJ")
    check("a key we never gave counts as a click on it", (p := press(3, "7 push-off")) == ["push-click R0hJ"], p)
finally:
    helper.kill()
    daemon.kill()
    shutil.rmtree(room)
sys.exit(bad > 0)
