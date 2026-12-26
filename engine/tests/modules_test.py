"""An extension whose page script loads modules, in the full engine: a page with strict rules, and storage in reach.

    PLATELET_ENGINE=OUT WEBKIT_ROOT=... python3 engine/tests/modules_test.py

OUT is what engine/build.sh made. Needs a display."""
import http.server, json, os, shutil, signal, socket, subprocess, sys, tempfile, threading, time, zipfile

which = "full"
engine = os.environ["PLATELET_ENGINE"]
here = os.path.dirname(os.path.abspath(__file__))


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        page = b"<!doctype html><title>Plain</title><p>words"
        self.send_response(200); self.send_header("Content-Type", "text/html"); self.send_header("Content-Length", str(len(page)))
        if self.path == "/strict": self.send_header("Content-Security-Policy", "default-src 'none'")
        self.end_headers(); self.wfile.write(page)

    def log_message(self, *a): pass


site = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
threading.Thread(target=site.serve_forever, daemon=True).start()
home = tempfile.mkdtemp(prefix="platelet-modules-", dir=os.environ.get("TMPDIR"))
bad = 0


def check(name, ok, seen=""):
    global bad
    bad += not ok
    print("ok  " if ok else "BAD ", name, "" if ok else repr(seen), flush=True)


class Engine:
    def __init__(self):
        self.dir = tempfile.mkdtemp(dir=home)
        door = socket.socket(socket.AF_UNIX); door.bind(self.dir + "/s"); door.listen(1); door.settimeout(15)
        env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config",
                   PLATELET_MUTE="1", PLATELET_DEBUG="1", DBUS_SESSION_BUS_ADDRESS="unix:path=/nonexistent")
        run = engine + ("/run.sh" if which == "full" else "/media/run.sh")
        self.p = subprocess.Popen(["sh", run, self.dir], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "a"), start_new_session=True)
        self.s, _ = door.accept()
        self.s.settimeout(0.2)
        self.rest, self.lines = b"", []
        self.wait("ready", 20)
        self.say("size 600 400")

    def say(self, line): self.s.sendall(line.encode() + b"\n")

    def wait(self, start, most=15):
        end = time.time() + most
        while time.time() < end:
            for i, l in enumerate(self.lines):
                if l.startswith(start): del self.lines[:i + 1]; return l
            try: got = self.s.recv(65536)
            except TimeoutError: continue
            if not got: break
            self.rest += got
            *whole, self.rest = self.rest.split(b"\n")
            for l in whole:
                l = l.decode(errors="replace")
                self.lines.append(l)
                if l.startswith("frame "): self.say("ack")
        raise SystemExit("no %r. Last lines: %r" % (start, self.lines[-8:]))

    def quiet(self, start, secs=2):
        try: self.wait(start, secs)
        except SystemExit: return True
        return False

    def load(self, verb, n, url): self.say("%s %d %s" % (verb, n, url)); self.wait("done %d" % n)

    def js(self, n, code): self.say("js %d %s" % (n, code)); return self.wait("js %d " % n).split(" ", 3)[3]

    def end(self):
        self.say("quit")
        try: self.p.wait(10)
        except subprocess.TimeoutExpired: os.killpg(self.p.pid, signal.SIGKILL)


LOADER = """(async () => { try {
    const name = "main.js", m = await import(chrome.runtime.getURL(name));
    await chrome.storage.local.set({ a: m.seen.length });
    const got = await chrome.storage.local.get("a");
    document.title = "Joined " + m.seen[1] + " " + m.waits + " " + got.a + " " + (await m.again.lazy);
} catch (e) { document.title = "Failed " + e; } })();"""
pack = home + "/m.xpi"
with zipfile.ZipFile(pack, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("manifest.json", json.dumps({"manifest_version": 3, "name": "Modules", "version": "1", "permissions": ["storage"],
        "content_scripts": [{"matches": ["http://127.0.0.1/*"], "js": ["loader.js"]}],
        "web_accessible_resources": [{"resources": ["*.js", "parts/*"], "matches": ["<all_urls>"]}]}))
    z.writestr("loader.js", LOADER)
    z.write(here + "/modules/main.js", "main.js")
    for f in os.listdir(here + "/modules/parts"): z.write(here + "/modules/parts/" + f, "parts/" + f)

try: e = Engine()
except (SystemExit, TimeoutError) as x: print(x, open(home + "/log", errors="replace").read()[-900:]); sys.exit(1)
try:
    e.say("ext-shim " + engine + "/ext.js")
    e.say("ext-add modules " + pack)
    print(e.wait("ext-"))
    for n, path in enumerate(("/", "/strict"), 1):
        e.load("load", n, "http://127.0.0.1:%d%s" % (site.server_port, path))
        title = ""
        for _ in range(40):
            title = e.js(n, "document.title")
            if title.strip('"') != "Plain": break
            time.sleep(0.1)
        check("modules on " + path, "Joined def w h waited 12 lazy 2" in title, title)
        check("the page sees nothing of them on " + path, e.js(n, "typeof $plateletModules + typeof $plateletImport").strip('"') == "undefinedundefined")
finally:
    e.end()
    if bad: print(open(home + "/log", errors="replace").read()[-1500:])
    shutil.rmtree(home, ignore_errors=True)
sys.exit(bad > 0)
