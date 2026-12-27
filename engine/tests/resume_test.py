#!/usr/bin/env python3
"""Films and songs go on where they were stopped: on a later visit, after a reload, after a new start of the engine.
resume_test.py RUN_SH"""
import http.server, os, re, shutil, socket, struct, subprocess, sys, tempfile, threading, time

engine = os.path.abspath(sys.argv[1])
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config", PLATELET_MUTE="1", PLATELET_REST="4000")
bad = 0


def check(what, got, want):
    global bad
    ok = want(got) if callable(want) else got == want
    bad += not ok
    print("ok  " if ok else "FAIL", what, "" if ok else f"got {got!r}", flush=True)


def silence(seconds):
    n = seconds * 8000
    return b"RIFF" + struct.pack("<I", 36 + n) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 8000, 8000, 1, 8) + b"data" + struct.pack("<I", n) + b"\x80" * n


SONGS = {"/long.wav": silence(700), "/short.wav": silence(100)}


class Site(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        path = self.path.split("?")[0]
        body, kind, code, extra = b"<title>none</title>", "text/html", 200, None
        if path in SONGS:
            body, kind = SONGS[path], "audio/wav"
            m = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range") or "")
            if m:
                a, b = int(m[1]), int(m[2] or len(body) - 1)
                extra, body, code = f"bytes {a}-{b}/{len(body)}", body[a:b + 1], 206
        elif path in ("/long", "/short"):
            body = f"<title>song</title><audio id=a muted controls src={path}.wav></audio><script>a.play()</script>".encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(len(body)))
        if extra:
            self.send_header("Content-Range", extra)
        self.end_headers()
        try:
            self.wfile.write(body)
        except OSError:
            pass

    def log_message(self, *a):
        pass


web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
threading.Thread(target=web.serve_forever, daemon=True).start()
base = f"http://127.0.0.1:{web.server_port}"


class Engine:
    def __init__(self):
        folder = tempfile.mkdtemp(dir=home)
        door = socket.socket(socket.AF_UNIX)
        door.bind(folder + "/s")
        door.listen(1)
        door.settimeout(20)
        self.proc = subprocess.Popen([engine, folder], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "w"))
        self.line, _ = door.accept()
        self.line.settimeout(20)
        self.rest = b""
        for name in ("resume",):
            self.send(f"{name}-script {os.path.dirname(os.path.abspath(__file__))}/../{name}.js")

    def send(self, text):
        self.line.sendall((text + "\n").encode())

    def until(self, word):
        while True:
            while b"\n" in self.rest:
                one, self.rest = self.rest.split(b"\n", 1)
                if one.decode().startswith(word + " "):
                    return one.decode()[len(word) + 1:]
            more = self.line.recv(65536)
            if not more:
                sys.exit("the engine left: " + open(home + "/log").read()[-800:])
            self.rest += more

    def js(self, tab, code):
        self.send(f"js {tab} {code}")
        return self.until(f"js {tab}")

    def settle(self, tab, seconds=6):
        """Where the song is once it plays, a moment after."""
        end = time.time() + seconds
        while time.time() < end and self.js(tab, "a.readyState > 2 && a.currentTime > 0") != "ok true":
            time.sleep(.1)
        time.sleep(.8)
        said = self.js(tab, "a.currentTime")
        return float(said[3:]) if said.startswith("ok ") else said

    def stop_at(self, tab, place):
        self.js(tab, f"a.currentTime = {place}")
        time.sleep(.6)
        self.js(tab, "a.pause()")
        time.sleep(.4)

    def end(self):
        self.send("quit")
        self.proc.wait(10)


def near(place):
    return lambda got: isinstance(got, float) and place - 1 <= got <= place + 8


try:
    e = Engine()
    e.send(f"load 1 {base}/long")
    e.send("show 1")
    if not near(1)(e.settle(1)):
        print("skip: this WebKit plays nothing here")
        sys.exit(0)
    e.stop_at(1, 300)
    e.send(f"load 2 {base}/none")
    e.send("show 2")
    e.send("nap 1")
    check("a song stopped just now keeps its tab in memory", e.until("napped 1"), "0")
    time.sleep(4)
    e.send("nap 1")
    check("after a while it may go", e.until("napped 1"), "1")
    e.send(f"load 1 {base}/long")
    e.send("show 1")
    check("and comes back to its place", e.settle(1), near(300))
    check("stopped, as it was", e.js(1, "a.paused"), "ok true")
    e.send("close 1")
    e.send(f"load 3 {base}/long?utm_source=x")
    e.send("show 3")
    check("a long one goes on at the next visit", e.settle(3), near(300))
    e.send(f"load 4 {base}/long?t=5")
    e.send("show 4")
    check("not when the address asks for a place", e.settle(4), near(1))
    e.send("close 4")
    e.send(f"load-private 5 {base}/long")
    e.send("show 5")
    check("private tabs know nothing of it", e.settle(5), near(1))
    e.send("close 5")

    e.send(f"load 6 {base}/short")
    e.send("show 6")
    e.settle(6)
    e.stop_at(6, 40)
    e.send("reload 6")
    time.sleep(.5)
    check("a short one goes on after a reload", e.settle(6), near(40))
    e.send("close 6")
    e.send(f"load 7 {base}/short")
    e.send("show 7")
    check("and starts anew at the next visit", e.settle(7), near(1))
    e.send("close 7")

    e.send("show 3")
    e.stop_at(3, 400)
    e.end()
    films = home + "/data/platelet/films"
    check("places are written down for the owner alone", os.path.exists(films) and oct(os.stat(films).st_mode & 0o777), "0o600")
    e = Engine()
    e.send(f"load 1 {base}/long")
    e.send("show 1")
    check("they outlast the browser", e.settle(1), near(400))
    e.stop_at(1, 420)
    e.send(f"films-forget {base}/lon")
    e.send(f"load 8 {base}/long")
    e.send("show 8")
    check("forgetting another page leaves it", e.settle(8), near(420))
    e.js(8, "a.pause()")
    time.sleep(.4)
    e.send(f"films-forget {base}/long?x=1")
    e.send(f"load 9 {base}/long")
    e.send("show 9")
    check("forgetting this one does not", e.settle(9), near(1))
    e.send("close 8")
    e.send("close 9")
    e.send("show 1")
    e.js(1, "a.currentTime = 695")
    time.sleep(.6)
    e.js(1, "a.pause()")
    time.sleep(.4)
    e.send("close 1")
    e.send(f"load 2 {base}/long")
    e.send("show 2")
    check("what was heard to the end starts anew", e.settle(2), near(1))
    e.stop_at(2, 200)
    e.send("films-stay 0")
    e.js(2, "1")
    check("without history nothing stays on the disk", os.path.exists(films), False)
    e.end()
    check("nor comes back at the end", os.path.exists(films), False)
finally:
    try:
        e.proc.kill()
    except (NameError, OSError):
        pass
    shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
