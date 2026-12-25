"""Starts the full engine without the browser around it, and a web server on this machine for its pages."""
import http.server, json, os, select, socket, subprocess, sys, tempfile, threading, time, urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.dirname(os.path.dirname(HERE))


class Engine:
    """`run` is a run.sh with the built programs beside it. Its display is the one of the environment."""

    def __init__(self, run, home, keys):
        place = tempfile.mkdtemp(dir=home)
        l = socket.socket(socket.AF_UNIX)
        l.bind(place + "/s")
        l.listen(1)
        env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS="unix:path=/nonexistent", PLATELET_MUTE="1", PLATELET_DEBUG="1", PLATELET_TEST_KEYS=keys,
                   XDG_CONFIG_HOME=home + "/config", XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache")
        env.pop("WAYLAND_DISPLAY", None)
        self.p = subprocess.Popen([run, place], stderr=subprocess.DEVNULL, env=env)
        l.settimeout(20)
        self.io, _ = l.accept()
        self.io.setblocking(True)
        self.rest, self.lines, self.at = b"", [], 0
        for c in ("size 900 600", f"passkey-relay {ENGINE}/keyrelay.js", f"passkey-script {ENGINE}/keys.js", "passkeys 2"):
            self.say(c)

    def say(self, line):
        self.io.sendall((line + "\n").encode())

    def read(self, secs):
        if not select.select([self.io], [], [], max(0, secs))[0]:
            return
        got = self.io.recv(65536)
        assert got, "the engine is gone"
        self.rest += got
        while b"\n" in self.rest:
            line, self.rest = self.rest.split(b"\n", 1)
            line = line.decode()
            if line.startswith("frame"):
                self.say("ack")
            else:
                self.lines.append(line)

    def until(self, start, secs=20):
        """The next line that begins with `start`, among those not yet seen."""
        end = time.time() + secs
        while True:
            for i in range(self.at, len(self.lines)):
                if self.lines[i].startswith(start):
                    self.at = i + 1
                    return self.lines[i]
            assert time.time() < end, f"waited for {start!r}, saw {[l[:150] for l in self.lines[self.at:]][-8:]}"
            self.read(end - time.time())

    def pause(self, secs):
        end = time.time() + secs
        while time.time() < end:
            self.read(end - time.time())

    def quiet(self, start, secs=1.5):
        """That nothing of the kind comes."""
        self.pause(secs)
        assert not [l for l in self.lines[self.at:] if l.startswith(start)], self.lines[self.at:]

    def load(self, url, wait=True):
        self.say("load 1 " + url)
        self.say("show 1")
        if wait:
            self.until("done 1")

    def click(self, x=40, y=40):
        for c in (f"move 1 {x} {y}", f"down 1 {x} {y} 0 1 1", f"up 1 {x} {y} 0 1"):
            self.say(c)

    def stop(self):
        self.io.close()
        try:
            self.p.wait(8)
        except subprocess.TimeoutExpired:
            self.p.kill()


class Site(http.server.ThreadingHTTPServer):
    """Serves `pages`, a dictionary from paths to text or to a pair of text and headers, and keeps what is posted."""
    daemon_threads = True

    def __init__(self, pages):
        site = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_GET(self):
                got = pages.get(self.path) or pages.get(self.path.split("?")[0])
                text, headers = got if isinstance(got, tuple) else (got, {})
                self.send_response(200 if got else 404)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                for k, v in headers.items():
                    self.send_header(k, v)
                self.end_headers()
                self.wfile.write((text or "").encode())

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                with site.changed:
                    site.posts.append(body)
                    site.changed.notify_all()
                self.send_response(204)
                self.send_header("Access-Control-Allow-Origin", "*")
                self.end_headers()

        super().__init__(("127.0.0.1", 0), Handler)
        self.pages = pages
        self.posts, self.changed = [], threading.Condition()
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def next(self, secs=20):
        with self.changed:
            assert self.changed.wait_for(lambda: self.posts, secs), "the page said nothing"
            return self.posts.pop(0)
