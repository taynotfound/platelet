#!/usr/bin/env python3
"""Page storage of other browsers: shelf_test.py ENGINE/run.sh [ELECTRON], on a desktop.

Makes a Firefox profile by hand, lets a real Chromium write another if ELECTRON is given, has the engine take both
over, and reads what WebKit then keeps. Every address in here is made up, and nothing is asked of the network."""
import glob
import os
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

engine, electron = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home + "/.config", XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache")
bad = []


def check(what, ok):
    print(("ok   " if ok else "BAD  ") + what)
    if not ok:
        bad.append(what)


def literal(b):
    """Snappy without any packing: the length, then runs of plain bytes."""
    out, n = b"", len(b)
    while True:
        out += bytes([n & 127 | (128 if n > 127 else 0)])
        n >>= 7
        if not n:
            break
    for i in range(0, len(b), 60):
        out += bytes([(len(b[i:i + 60]) - 1) << 2]) + b[i:i + 60]
    return out


def fox():
    at = home + "/.mozilla/firefox/a.default"
    os.makedirs(at)
    with open(home + "/.mozilla/firefox/profiles.ini", "w") as f:
        f.write("[Profile0]\nName=default\nIsRelative=1\nPath=a.default\nDefault=1\n")
    c = sqlite3.connect(at + "/places.sqlite")
    c.execute("CREATE TABLE moz_places (id INTEGER PRIMARY KEY, url TEXT, title TEXT, visit_count INTEGER, last_visit_date INTEGER)")
    c.commit()
    c = sqlite3.connect(at + "/cookies.sqlite")
    c.execute("CREATE TABLE moz_cookies (host TEXT, name TEXT, value TEXT, path TEXT, expiry INTEGER, isSecure INTEGER, isHttpOnly INTEGER, sameSite INTEGER, originAttributes TEXT)")
    c.execute("INSERT INTO moz_cookies VALUES ('.example.com','id','1','/',?,1,1,1,'')", (int(time.time()) + 90000,))
    c.commit()
    for name, rows in {
        "https+++app.example.com": [("token", "f\u00fcchsin \u2603".encode(), 1, 0), ("wide", "\u2603 wide".encode("utf-16-le"), 0, 0), ("long", literal(b"x" * 5000), 1, 1), ("broken", b"\xff\xff\xff", 1, 1)],
        "https+++app.example.com^userContextId=2": [("token", b"container", 1, 0)],
        "https+++other.example.net": [("token", b"not asked for", 1, 0)],
    }.items():
        os.makedirs(f"{at}/storage/default/{name}/ls")
        c = sqlite3.connect(f"{at}/storage/default/{name}/ls/data.sqlite")
        c.execute("CREATE TABLE data (key TEXT PRIMARY KEY, utf16_length INTEGER, conversion_type INTEGER, compression_type INTEGER, last_access_time INTEGER, value BLOB)")
        c.executemany("INSERT INTO data VALUES (?, 1, ?, ?, 0, ?)", [(k, a, b, v) for k, v, a, b in rows])
        c.commit()
    return at


def chrome():
    made, app = home + "/made", home + "/app"
    os.makedirs(app)
    with open(app + "/package.json", "w") as f:
        f.write('{"name":"x","main":"m.js"}')
    with open(app + "/m.js", "w") as f:
        f.write("""const { app, BrowserWindow, protocol, session } = require('electron');
app.setPath('userData', process.env.MADE);
app.whenReady().then(async () => {
    protocol.handle('https', () => new Response('<!doctype html>', { headers: { 'content-type': 'text/html' } }));
    const w = new BrowserWindow({ show: false });
    for (const [url, js] of [['https://app.example.org/', `if (!localStorage.token) for (let i = 0; i < 3000; i++) localStorage.setItem('n' + i, 'filler '.repeat(20) + i);
        localStorage.setItem('token', 'old'); localStorage.setItem('token', 'neu\\u2603'); localStorage.setItem('plain', 'gr\\u00fcn'); localStorage.setItem('gone', '1'); localStorage.removeItem('gone')`],
        ['https://second.example.net/', "localStorage.setItem('token', 'not asked for')"]]) { await w.loadURL(url); await w.webContents.executeJavaScript(js + ';0'); }
    await session.defaultSession.cookies.set({ url: 'https://app.example.org/', domain: 'example.org', name: 'id', value: '1', expirationDate: Date.now() / 1000 + 90000 });
    await session.defaultSession.cookies.flushStore(); session.defaultSession.flushStorageData();
    setTimeout(() => app.quit(), 1500);
});""")
    # The second start sorts what the first one logged into a table, and logs anew.
    for _ in range(2):
        subprocess.run([electron, "--no-sandbox", app], env=dict(env, MADE=made), timeout=40, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    at = home + "/.config/chromium/Default"
    shutil.copytree(made, at, ignore=shutil.ignore_patterns("Singleton*"))
    open(home + "/.config/chromium/Local State", "w").write('{"profile":{"info_cache":{"Default":{"name":"One"}}}}')
    if not os.path.exists(at + "/Preferences"):
        open(at + "/Preferences", "w").write("{}")
    print("files", sorted(os.path.basename(f) for f in glob.glob(at + "/Local Storage/leveldb/*")))
    return at


def kept():
    out = {}
    for f in glob.glob(home + "/data/**/localstorage/*.localstorage", recursive=True):
        name = os.path.basename(f).split("_")[1]
        for k, v in sqlite3.connect(f).execute("SELECT key, value FROM ItemTable"):
            out[name, k] = v.decode("utf-16-le") if isinstance(v, bytes) else v
    return out


places = [(fox(), "example.com")] + ([(chrome(), "example.org")] if electron else [])
folder = tempfile.mkdtemp(dir=home)
door = socket.socket(socket.AF_UNIX)
door.bind(folder + "/s")
door.listen(1)
proc = subprocess.Popen([engine, folder], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "w"))
try:
    door.settimeout(20)
    try:
        line, _ = door.accept()
    except TimeoutError:
        sys.exit("the engine did not come: " + open(home + "/log").read()[-800:])
    line.settimeout(20)
    for at, site in places:
        line.sendall(f"signins-take {at}\t{site}\n".encode())
        said = b""
        while b"signins-in" not in said and b"signins-bad" not in said:
            said += line.recv(65536)
        print([l for l in said.decode().split("\n") if l.startswith("signins")])
    time.sleep(3)
    got = kept()
finally:
    proc.terminate()
    proc.wait(10)
fox_ = {k: v for (o, k), v in got.items() if o == "app.example.com"}
check("Firefox: text, 16-bit text and packed text", fox_ == {"token": "f\u00fcchsin \u2603", "wide": "\u2603 wide", "long": "x" * 5000})
if electron:
    c = {k: v for (o, k), v in got.items() if o == "app.example.org"}
    check("Chromium: the newest value counts, and umlauts survive", c.get("token") == "neu\u2603" and c.get("plain") == "gr\u00fcn")
    check("Chromium: what was removed stays away", "gone" not in c)
    check(f"Chromium: all {len(c)} of 3002 are there", len(c) == 3002 and c.get("n2999") == "filler " * 20 + "2999")
check("sites that were not picked are left alone", not {o for o, _ in got} - {"app.example.com", "app.example.org"})
shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
