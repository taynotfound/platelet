"""Picking a part of a page and the reader's own styles, in the full engine.

    PLATELET_ENGINE=OUT WEBKIT_ROOT=... python3 engine/tests/style_test.py

OUT is what engine/build.sh made. Needs a display."""
import http.server, os, shutil, signal, socket, subprocess, sys, tempfile, threading, time

which = "full"
engine = os.environ["PLATELET_ENGINE"]
PAGE = b"""<!doctype html><title>Style</title><style>body{margin:0}.card{height:100px;font-size:20px;padding:8px;color:#000}</style>
<div id=top class=card>One</div><div class=card>Two</div><div class=card><b>Three</b></div>"""


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200); self.send_header("Content-Type", "text/html"); self.send_header("Content-Length", str(len(PAGE))); self.end_headers()
        self.wfile.write(PAGE)

    def log_message(self, *a): pass


site = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
threading.Thread(target=site.serve_forever, daemon=True).start()
home = tempfile.mkdtemp(prefix="platelet-style-", dir=os.environ.get("TMPDIR"))
bad = 0


def check(name, ok, seen=""):
    global bad
    bad += not ok
    print("ok  " if ok else "BAD ", name, "" if ok else repr(seen), flush=True)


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


e = Engine()
try:
    folder = home + "/sites"
    os.makedirs(folder)
    e.say("tools " + engine + "/tools.js")
    e.say("styles " + folder)
    e.load("load", 1, "http://127.0.0.1:%d/" % site.server_port)
    e.say("pick-over 1 50 50")
    e.say("pick 1 50 50")
    got = e.wait("part 1 ").split(" ", 2)[2].split("\\n")
    first = got[0].split("\t")
    check("a part has eight things to say", len(first) == 8, got)
    check("it is named by its id, and its kind by its class", first[:3] == ["#top", "div.card", "3"], first)
    check("its size and room are told", first[4:6] == ["20", "8"], first)
    check("the page around it comes along", len(got) == 2 and got[1].startswith("body\t"), got)
    e.say("pick 1 20 260")
    got = e.wait("part 1 ").split(" ", 2)[2].split("\\n")
    check("something inside something brings both", len(got) == 3 and got[1].split("\t")[1] == "div.card", got)
    e.say("pick-show 1 div.card")
    e.say("pick-off 1")
    colour = "getComputedStyle(document.querySelectorAll('.card')[1]).color"
    with open(folder + "/127.0.0.1.css", "w") as f:
        f.write("div.card {\n    color: #ff0000 !important;\n}\n")
    e.say("styles ")
    end = time.time() + 5
    while time.time() < end and "255, 0, 0" not in (seen := e.js(1, colour)): time.sleep(0.1)
    check("a new sheet shows without loading again", "255, 0, 0" in seen, seen)
    os.remove(folder + "/127.0.0.1.css")
    e.say("styles ")
    end = time.time() + 5
    while time.time() < end and "255, 0, 0" in (seen := e.js(1, colour)): time.sleep(0.1)
    check("and goes when the sheet does", "255, 0, 0" not in seen, seen)
finally:
    e.end()
    shutil.rmtree(home, ignore_errors=True)
sys.exit(bad > 0)
