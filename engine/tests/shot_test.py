#!/usr/bin/env python3
"""Pictures of a page: what is to be seen, all of it, and one too long for a picture. shot_test.py RUN_SH"""
import http.server, os, shutil, socket, struct, subprocess, sys, tempfile, threading, time, zlib

engine = os.path.abspath(sys.argv[1])
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config")
bad = 0


def check(what, ok, got=""):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", what, "" if ok else f"got {got!r}", flush=True)


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        tall = int(self.path[1:]) if self.path[1:].isdigit() else 100
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.end_headers()
        self.wfile.write(f"<!doctype html><title>A/b page</title><body style='margin:0;background:#fff'><div style='height:{tall - 50}px;background:#00f'></div><div style='height:50px;background:#f00'></div>".encode())

    def log_message(self, *a):
        pass


def look(path):
    """Width, height, and the first dot of the first and of the last row, as red, green, blue."""
    data = open(path, "rb").read()
    w, h, depth, kind = struct.unpack(">IIBB", data[16:26])
    at, packed = 8, b""
    while at < len(data):
        n = struct.unpack(">I", data[at:at + 4])[0]
        if data[at + 4:at + 8] == b"IDAT":
            packed += data[at + 8:at + 8 + n]
        at += n + 12
    k = {2: 3, 6: 4}[kind]
    raw, row, first = zlib.decompress(packed), bytearray(w * k), None
    for y in range(h):
        f, line = raw[y * (w * k + 1)], bytearray(raw[y * (w * k + 1) + 1:(y + 1) * (w * k + 1)])
        # Only the first dot counts, for which the left neighbours are nothing.
        for i in range(k):
            up = row[i]
            line[i] = (line[i] + (up if f in (2, 4) else up // 2 if f == 3 else 0)) & 255
        row = line
        first = first or tuple(row[:3])
    return w, h, first, tuple(row[:3])


web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
threading.Thread(target=web.serve_forever, daemon=True).start()
folder = tempfile.mkdtemp(dir=home)
door = socket.socket(socket.AF_UNIX)
door.bind(folder + "/s")
door.listen(1)
door.settimeout(20)
proc = subprocess.Popen([engine, folder], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "w"))
rest = b""


def hear(start):
    global rest
    while True:
        while b"\n" in rest:
            one, rest = rest.split(b"\n", 1)
            if one.startswith(start.encode()):
                return one.decode()[len(start):]
        more = line.recv(65536)
        if not more:
            sys.exit("the engine left: " + open(home + "/log").read()[-800:])
        rest += more


def send(text):
    line.sendall((text + "\n").encode())


def come(tall):
    send(f"load 1 http://127.0.0.1:{web.server_port}/{tall}\nshow 1")
    end = time.time() + 12
    while time.time() < end:
        send("js 1 document.readyState + document.documentElement.scrollHeight")
        if hear("js 1 ").endswith(f"complete{tall}"):
            return
        time.sleep(.2)
    sys.exit("the page did not come")


try:
    line, _ = door.accept()
    line.settimeout(30)
    send("size 800 600")
    come(3000)
    send("shot 1 seen")
    path = hear("shot 1 ")
    w, h, top, end = look(path)
    check("a picture of what is to be seen", h == 600 and top == (0, 0, 255) and end == (0, 0, 255), (w, h, top, end))
    check("is named after the page", os.path.basename(path) == "A b page.png", path)
    check("in the downloads folder", os.path.dirname(path) == home + "/Downloads", path)
    send("shot 1 whole")
    path = hear("shot 1 ")
    w, h, top, end = look(path)
    check("one of the whole page", h == 3000 and top == (0, 0, 255) and end == (255, 0, 0), (w, h, top, end))
    check("takes no other's name", os.path.basename(path) == "A b page (1).png", path)
    come(60000)
    send("shot 1 whole")
    path = hear("shot 1 ")
    check("a page too long for one says so, or is whole", not path or look(path)[1] == 60000, path)
    send("js 1 1 + 1")
    check("and the engine goes on", hear("js 1 ").endswith("2"))
finally:
    proc.kill()
    shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
