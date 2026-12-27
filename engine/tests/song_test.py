#!/usr/bin/env python3
"""The desktop's player and the media keys steer what plays in a page. song_test.py RUN_SH, inside a session bus."""
import http.server, os, shutil, socket, struct, subprocess, sys, tempfile, threading, time

engine = os.path.abspath(sys.argv[1])
here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config", PLATELET_MUTE="1")
bad = 0
WAV = b"RIFF" + struct.pack("<I", 36 + 8000 * 90) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 8000, 8000, 1, 8) + b"data" + struct.pack("<I", 8000 * 90) + b"\x80" * 8000 * 90
PAGE = b"""<!doctype html><title>Radio</title><audio id=a src=/s.wav></audio><script>
navigator.mediaSession.metadata = new MediaMetadata({ title: 'First song', artist: 'Somebody' });
window.nexts = 0;
navigator.mediaSession.setActionHandler('nexttrack', () => { nexts++; navigator.mediaSession.metadata = new MediaMetadata({ title: 'Second song', artist: 'Somebody' }); });
// Sound needs somebody to press something.
onkeydown = () => { if (a.paused) a.play(); };
</script>"""


def check(what, ok, got=""):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", what, "" if ok else f"got {got!r}", flush=True)


class Site(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        body, kind = (WAV, "audio/wav") if self.path == "/s.wav" else (PAGE, "text/html")
        a, part = 0, self.headers.get("Range")
        if part:
            a, _, b = part[6:].partition("-")
            a, b = int(a), min(int(b or len(body)), len(body) - 1)
            whole, body = len(body), body[a:b + 1]
        self.send_response(206 if part else 200)
        self.send_header("Content-Type", kind)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(len(body)))
        if part:
            self.send_header("Content-Range", f"bytes {a}-{b}/{whole}")
        self.end_headers()
        try:
            self.wfile.write(body)
        except OSError:
            pass

    def log_message(self, *a):
        pass


def bus(*words):
    plain = {k: v for k, v in os.environ.items() if k != "LD_LIBRARY_PATH"}
    return subprocess.run(["gdbus", *words], capture_output=True, text=True, timeout=10, env=plain).stdout


def player():
    names = bus("call", "--session", "--dest", "org.freedesktop.DBus", "--object-path", "/", "--method", "org.freedesktop.DBus.ListNames")
    ours = [n for n in names.replace("'", " ").replace(",", " ").split() if n.startswith("org.mpris.MediaPlayer2.platelet.")]
    return ours[0] if ours else ""


def state():
    to = player()
    return bus("call", "--session", "--dest", to, "--object-path", "/org/mpris/MediaPlayer2", "--method", "org.freedesktop.DBus.Properties.GetAll", "org.mpris.MediaPlayer2.Player") if to else ""


def press(what, *more):
    bus("call", "--session", "--dest", player(), "--object-path", "/org/mpris/MediaPlayer2", "--method", "org.mpris.MediaPlayer2.Player." + what, *more)


def until(what, is_so, seconds=8):
    end, got = time.time() + seconds, ""
    while time.time() < end:
        got = state()
        if is_so(got):
            return check(what, True)
        time.sleep(.2)
    check(what, False, got)


web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
threading.Thread(target=web.serve_forever, daemon=True).start()
folder = tempfile.mkdtemp(dir=home)
door = socket.socket(socket.AF_UNIX)
door.bind(folder + "/s")
door.listen(1)
door.settimeout(20)
proc = subprocess.Popen([engine, folder], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "w"))
rest = b""


def send(text):
    line.sendall((text + "\n").encode())


def js(tab, code):
    global rest
    send(f"js {tab} {code}")
    while True:
        while b"\n" in rest:
            one, rest = rest.split(b"\n", 1)
            if one.startswith(f"js {tab} ".encode()):
                return one.decode().split(" ", 3)[-1]
        more = line.recv(65536)
        if not more:
            sys.exit("the engine left: " + open(home + "/log").read()[-800:])
        rest += more


def begin(tab):
    """A person comes, and presses a key."""
    end = time.time() + 12
    while time.time() < end and js(tab, "document.readyState + typeof nexts") != "completenumber":
        time.sleep(.2)
    send(f"focus {tab} 1\ntap {tab} 97")


try:
    line, _ = door.accept()
    line.settimeout(20)
    at = f"http://127.0.0.1:{web.server_port}/"
    send(f"song-page-script {here}/song-page.js\nsong-script {here}/song.js\nload 1 {at}\nshow 1")
    begin(1)
    until("a song that plays is shown to the desktop", lambda s: "'Playing'" in s and "First song" in s and "Somebody" in s, 15)
    check("with its length", "int64 90000000" in state(), state())
    press("Pause")
    until("it can be paused", lambda s: "'Paused'" in s)
    check("and really is", js(1, "a.paused") == "true")
    press("PlayPause")
    until("and goes on", lambda s: "'Playing'" in s)
    press("Seek", "30000000")
    time.sleep(1)
    check("it can be wound", float(js(1, "a.currentTime")) > 30, js(1, "a.currentTime"))
    check("only next is offered", "'CanGoNext': <true>" in state() and "'CanGoPrevious': <false>" in state(), state())
    press("Next")
    until("next is the page's own", lambda s: "Second song" in s)
    check("and comes once", js(1, "nexts") == "1", js(1, "nexts"))
    send(f"load-private 2 {at}\nshow 2")
    begin(2)
    until("a private tab gives no title", lambda s: "Private tab" in s and "song" not in s.replace("/song/", "") and "Somebody" not in s, 12)
    send("close 2")
    time.sleep(1.5)
    check("a closed tab is gone from the desktop", player() == "", state())
finally:
    proc.kill()
    shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
