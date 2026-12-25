"""Containers in both engines: what one of them keeps, no other sees, and what holds for all reaches each.

    WEBKIT_ROOT=... PLATELET_MEDIA=... jars_test.py ENGINE [full|calls]

ENGINE is the built `engine` folder. Everything else is made up: a home, a site and a proxy on this computer.
"""
import http.server, os, shutil, signal, socket, subprocess, sys, tempfile, threading, time

engine, which = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "full"
seen = []  # (way, host, path, cookie)


def server(way):
    class Site(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            path = self.path.split("//", 1)[-1].partition("/")[2] if self.path.startswith("http") else self.path[1:]
            seen.append((way, self.headers.get("Host", "").split(":")[0], path, self.headers.get("Cookie", "")))
            if path == "file":
                self.send_response(200); self.send_header("Content-Type", "application/zip"); self.end_headers(); self.wfile.write(b"zip"); return
            if path == "go":
                self.send_response(302); self.send_header("Location", "http://localhost:%d/there" % site.server_port); self.end_headers(); return
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.end_headers()
            self.wfile.write(b"<title>t</title><body>page")

        def log_message(self, *a): pass
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s


site, proxy = server("direct"), server("proxy")
at = "http://127.0.0.1:%d" % site.server_port
home = tempfile.mkdtemp(prefix="platelet-jars-", dir=os.environ.get("TMPDIR"))


class Engine:
    def __init__(self):
        self.dir = tempfile.mkdtemp(dir=home)
        door = socket.socket(socket.AF_UNIX); door.bind(self.dir + "/s"); door.listen(1); door.settimeout(60)
        env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config",
                   PLATELET_MUTE="1", PLATELET_DEBUG="1", DBUS_SESSION_BUS_ADDRESS="unix:path=/nonexistent")
        run = engine + ("/run.sh" if which == "full" else "/media/run.sh")
        self.p = subprocess.Popen(["sh", run, self.dir], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "a"), start_new_session=True)
        self.s, _ = door.accept()
        self.s.settimeout(0.2)
        self.rest, self.lines = b"", []
        self.wait("ready", 60)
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


KEEP = "document.cookie='id=%s; max-age=99999'; localStorage.id='%s'; document.cookie"
LOOK = "document.cookie + '/' + localStorage.id"
EMPTY = "/undefined"


def check(what, ok):
    print(("ok   " if ok else "BAD  ") + what, flush=True)
    if not ok: check.bad += 1
check.bad = 0

try:
    e = Engine()
    for n, verb in enumerate(["load", "load-c1", "load-c2", "load-private"], 1):
        e.load(verb, n, at + "/a")
        check("%s starts empty" % verb, e.js(n, LOOK) == EMPTY)
        e.js(n, KEEP % (verb, verb))
    for n, verb in enumerate(["load", "load-c1", "load-c2", "load-private"], 11):
        e.load(verb, n, at + "/b")
        check("%s finds its own" % verb, e.js(n, LOOK) == "id=%s/%s" % (verb, verb))
        check("%s sends its own" % verb, ("direct", "127.0.0.1", "b", "id=" + verb) in seen)

    # The sign-ins of a site on their way to the engine for calls.
    if which == "full":
        e.say("move-cookies 2 %s/" % at)
        check("cookies move from their container", "\tid\tload-c2" in e.wait("cookies 2 "))
    else:
        e.say("cookies 2 localhost\t/\tcarried\tyes\t0\t0\t0\t1"); e.wait("cookies-in")
        there = "http://localhost:%d/" % site.server_port
        e.load("load-c2", 21, there); e.load("load", 22, there); e.load("load-c1", 23, there)
        check("cookies arrive in their container only", ["carried" in e.js(n, "document.cookie") for n in (21, 22, 23)] == [True, False, False])

    # Sites that always open in one container.
    e.say("jar-sites localhost=2")
    before = len(seen)
    e.say("js 1 location.href = '%s/go'" % at)
    check("a redirect to another container is stopped", e.wait("jar 1 ") == "jar 1 1 http://localhost:%d/there" % site.server_port)
    e.load("load-c2", 24, "http://localhost:%d/there" % site.server_port)
    check("and loads in the right one", e.quiet("jar "))
    e.say("js 1 document.body.innerHTML = '<iframe src=http://localhost:%d/inside></iframe>'" % site.server_port)
    check("a frame is no reason to move", e.quiet("jar ") and any(s[2] == "inside" for s in seen))
    e.say("jar-sites ")

    # Questions, and what was decided.
    if which == "calls":
        e.say("js 2 navigator.geolocation.getCurrentPosition(() => 0, () => 0)")
        check("a container asks for permission", " location 127.0.0.1" in e.wait("ask 2 "))

    e.say("show 2")
    e.say("js 2 location.href = '%s/file'" % at)
    check("downloads from a container are told", " start " in e.wait("dl "))

    # The proxy holds for containers that are open and for those opened later.
    e.say("guard 1 0")
    e.say("proxy http://127.0.0.1:%d" % proxy.server_port)
    before = len(seen)
    for n, verb in ((31, "load"), (32, "load-c1"), (33, "load-c7"), (34, "load-private")): e.load(verb, n, "http://leak.example/%s" % verb)
    got = {(s[0], s[2]) for s in seen[before:] if s[1] == "leak.example"}
    check("all go through the proxy", {("proxy", v) for v in ("load", "load-c1", "load-c7", "load-private")} <= got)
    e.say("proxy ")

    # Forgetting one site, then everything, and at the start of a run.
    e.say("forget-site 127.0.0.1"); e.wait("cleared 1")
    e.load("load", 41, at + "/c"); e.load("load-c1", 42, at + "/c")
    check("a forgotten site is forgotten in containers too", e.js(41, "document.cookie") == "" and e.js(42, "document.cookie") == "")
    for n in (41, 42): e.js(n, KEEP % (n, n))
    e.say("clear-data"); check("clearing is told once", e.wait("cleared ") == "cleared 1" and e.quiet("cleared ", 1))
    e.load("load", 43, at + "/d"); e.load("load-c1", 44, at + "/d")
    check("clear data reaches containers", e.js(43, "document.cookie") == "" and e.js(44, "document.cookie") == "")
    # A site forgotten in this run is forgotten once more at its end, so another one shows what stays.
    there = "http://localhost:%d" % site.server_port
    e.load("load", 43, there + "/d"); e.load("load-c1", 44, there + "/d")
    for n in (43, 44): e.js(n, KEEP % (n, n))
    time.sleep(3)
    e.end()

    e = Engine()
    e.load("load-c1", 1, there + "/e")
    check("a container outlives the run", e.js(1, LOOK) == "id=44/44")
    e.end()

    e = Engine()
    e.say("sweep ")
    e.load("load", 1, at + "/f"); e.load("load-c1", 2, at + "/f")
    check("the sweep at the start reaches containers", e.js(1, LOOK) == EMPTY and e.js(2, LOOK) == EMPTY)
    e.js(2, KEEP % ("last", "last"))
    e.say("drop-jar 1"); time.sleep(3)
    if which == "full": check("a deleted container leaves no folder", not any("jar-1" in d for d, _, _ in os.walk(home)))
    e.load("load-c1", 3, at + "/g")
    check("nor anything to find", e.js(3, LOOK) == EMPTY)
    e.end()
finally:
    try: os.killpg(e.p.pid, signal.SIGKILL)
    except Exception: pass
    if check.bad == 0: shutil.rmtree(home, ignore_errors=True)
print("all well" if check.bad == 0 else "%d bad, see %s" % (check.bad, home))
sys.exit(check.bad > 0)
