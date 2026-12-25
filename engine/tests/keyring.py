"""A pretend keyring on a private D-Bus, never the desktop's own: Secret Service for Chrome and Vivaldi
(whose ring is locked and has to be asked for), KDE's wallet for Brave.
`bus = start(folder)` gives the address and the processes to stop."""
import os, subprocess, sys, time

SERVE = r'''
import sys, gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib
XML = """<node><interface name="org.freedesktop.Secret.Service"><method name="OpenSession"><arg type="s" direction="in"/><arg type="v" direction="in"/><arg type="v" direction="out"/><arg type="o" direction="out"/></method>
<method name="SearchItems"><arg type="a{ss}" direction="in"/><arg type="ao" direction="out"/><arg type="ao" direction="out"/></method><method name="Unlock"><arg type="ao" direction="in"/><arg type="ao" direction="out"/><arg type="o" direction="out"/></method></interface>
<interface name="org.freedesktop.Secret.Item"><method name="GetSecret"><arg type="o" direction="in"/><arg type="(oayays)" direction="out"/></method></interface>
<interface name="org.freedesktop.Secret.Prompt"><method name="Prompt"><arg type="s" direction="in"/></method><signal name="Completed"><arg type="b"/><arg type="v"/></signal></interface>
<interface name="org.kde.KWallet"><method name="networkWallet"><arg type="s" direction="out"/></method><method name="open"><arg type="s" direction="in"/><arg type="x" direction="in"/><arg type="s" direction="in"/><arg type="i" direction="out"/></method>
<method name="readPassword"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="out"/></method><method name="close"><arg type="i" direction="in"/><arg type="b" direction="in"/><arg type="s" direction="in"/><arg type="i" direction="out"/></method></interface></node>"""
node = Gio.DBusNodeInfo.new_for_xml(XML)
bus = Gio.bus_get_sync(Gio.BusType.SESSION)
R = "/org/freedesktop/secrets"
ITEMS = {R + "/c/1": ("chrome", b"chrome secret"), R + "/c/2": ("vivaldi", b"vivaldi secret")}
locked = {R + "/c/2"}
def call(c, who, path, iface, name, args, inv):
    a, V = args.unpack(), GLib.Variant
    if name == "OpenSession": inv.return_value(V("(vo)", (V("s", ""), R + "/s/1")))
    elif name == "SearchItems":
        hit = [p for p, (app, _) in ITEMS.items() if a[0].get("application") == app]
        inv.return_value(V("(aoao)", ([p for p in hit if p not in locked], [p for p in hit if p in locked])))
    elif name == "Unlock": inv.return_value(V("(aoo)", ([], R + "/p/1")))
    elif name == "Prompt":
        inv.return_value(None)
        def later():
            locked.clear()
            c.emit_signal(None, path, "org.freedesktop.Secret.Prompt", "Completed", V("(bv)", (False, V("ao", [R + "/c/2"]))))
        GLib.timeout_add(300, later)
    elif name == "GetSecret":
        if path in locked: inv.return_dbus_error("org.freedesktop.Secret.Error.IsLocked", "locked")
        else: inv.return_value(V("((oayays))", ((a[0], b"", ITEMS[path][1], "text/plain"),)))
    elif name == "networkWallet": inv.return_value(V("(s)", ("kdewallet",)))
    elif name == "open": inv.return_value(V("(i)", (7,)))
    elif name == "readPassword": inv.return_value(V("(s)", ("brave secret" if a[:3] == (7, "Brave Keys", "Brave Safe Storage") else "",)))
    elif name == "close": inv.return_value(V("(i)", (0,)))
for path, i in [(R, 0), (R + "/c/1", 1), (R + "/c/2", 1), (R + "/p/1", 2), ("/modules/kwalletd6", 3)]: bus.register_object(path, node.interfaces[i], call, None, None)
for n in ("org.freedesktop.secrets", "org.kde.kwalletd6"): Gio.bus_own_name_on_connection(bus, n, 0, None, None)
print("ready", flush=True)
GLib.MainLoop().run()
'''


def start(folder):
    address = f"unix:path={folder}/bus"
    d = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--address=" + address], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env={"PATH": os.environ["PATH"], "HOME": folder, "XDG_DATA_DIRS": folder, "XDG_DATA_HOME": folder})
    for _ in range(50):
        if os.path.exists(folder + "/bus"): break
        time.sleep(0.1)
    s = subprocess.Popen([sys.executable, "-c", SERVE], stdout=subprocess.PIPE, env={"PATH": os.environ["PATH"], "HOME": folder, "DBUS_SESSION_BUS_ADDRESS": address})
    assert s.stdout.readline() == b"ready\n"
    return address, [s, d]


if __name__ == "__main__":
    # keyring.py FOLDER: until it is stopped
    address, running = start(sys.argv[1])
    print(address, flush=True)
    running[0].wait()
