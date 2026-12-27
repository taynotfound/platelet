#!/usr/bin/env python3
"""Opens a page in the full engine with a packed Platelet for Windows, and looks whether the window shows it, and
whether a second start still has the cookie the first one was given.

usage: check-windows.py FOLDER PICTURE.png [STARTER ...]

FOLDER is what windows.sh made. A STARTER goes before the program, such as Wine's on Linux; the folders are then
those Wine has for them, so only FOLDER and PICTURE need to exist here.
"""
import http.server, os, shutil, struct, subprocess, sys, tempfile, threading, time, zlib

folder, picture, starter = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3:]
COLOUR = (18, 196, 106)
PAGE = b"""<!doctype html><title>Opened well</title><style>body{background:rgb(18,196,106);font:40px sans-serif}</style>
<h1>Opened well</h1><p id=p></p><script>p.textContent = navigator.userAgent;
onload = () => requestAnimationFrame(() => fetch('/shown?' + innerWidth + 'x' + innerHeight));</script>"""
asked, cookies = [], []


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        asked.append((self.path, self.headers.get("User-Agent", "")))
        if self.path == "/":
            cookies.append(self.headers.get("Cookie", ""))
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Set-Cookie", "signed=in; Max-Age=86400; Path=/")
        self.send_header("Content-Length", str(len(PAGE)))
        self.end_headers()
        self.wfile.write(PAGE)

    def log_message(self, *a):
        pass


def there(path):
    """The name the program has for `path`."""
    return "Z:" + path.replace("/", "\\") if starter else path


def share(path):
    """How much of a picture has the colour of the page."""
    with open(path, "rb") as f:
        data = f.read()
    at, packed, w, h, kind = 8, b"", 0, 0, 0
    while at < len(data):
        n, name = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + n]
        if name == b"IHDR":
            w, h, _, kind = struct.unpack(">IIBB", body[:10])
        elif name == b"IDAT":
            packed += body
        at += 12 + n
    size = 4 if kind == 6 else 3
    raw, line, hits, last = zlib.decompress(packed), w * size, 0, bytearray(w * size)
    for y in range(h):
        how, row = raw[y * (line + 1)], bytearray(raw[y * (line + 1) + 1:(y + 1) * (line + 1)])
        for i in range(line) if how else ():
            a, b, c = row[i - size] if i >= size else 0, last[i], last[i - size] if i >= size else 0
            if how == 1: row[i] = (row[i] + a) & 255
            elif how == 2: row[i] = (row[i] + b) & 255
            elif how == 3: row[i] = (row[i] + (a + b) // 2) & 255
            else:
                p = a + b - c
                row[i] = (row[i] + min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]) & 255
        for x in range(0, line, size * 4):
            hits += all(abs(row[x + k] - COLOUR[k]) < 6 for k in range(3))
        last = row
    return hits / (h * ((w + 3) // 4))


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
root = tempfile.mkdtemp(prefix="pw-", dir=os.environ.get("CHECK_ROOT"))
env = dict(os.environ, PLATELET_MUTE="1")
for key, sub in (("APPDATA", "config"), ("LOCALAPPDATA", "data"), ("TEMP", "t"), ("TMP", "t")):
    os.makedirs(os.path.join(root, sub), exist_ok=True)
    env[key] = there(os.path.join(root, sub))
os.makedirs(os.path.join(root, "config", "platelet"))
with open(os.path.join(root, "config", "platelet", "settings"), "w", newline="\n") as f:
    f.write("setup 1\ntint platelet\ndark 0\nfull 127.0.0.1\n")
steps = os.path.join(root, "steps")
LAST = int(os.environ.get("CHECK_SECONDS", "40"))
with open(steps, "w", newline="\n") as f:
    f.write("".join(f"{s * 1000} shot {there(picture)}\n" for s in range(5, LAST, 5)) + f"{LAST * 1000} quit\n")
if os.path.exists(picture):
    os.remove(picture)
start = starter + [os.path.join(folder, "platelet.exe"), "--script", there(steps), f"http://127.0.0.1:{server.server_address[1]}/"]
p = subprocess.Popen(start, env=env)
began, part = time.time(), 0.0
while time.time() - began < LAST + 20 and p.poll() is None:
    time.sleep(1)
    try:
        part = share(picture)
    except (OSError, ValueError, zlib.error, struct.error, IndexError):
        continue
    if part > 0.5:
        break
print("asked for:", *asked, sep="\n    ")
print(f"{part:.0%} of the window has the colour of the page, after {time.time() - began:.0f} s")
good = part > 0.5 and any(a[0].startswith("/shown") and "Chrome/" in a[1] for a in asked)
try:
    p.wait(LAST + 20)
except subprocess.TimeoutExpired:
    p.kill()
time.sleep(2)
seen = len(cookies)
p = subprocess.Popen(start, env=env)
began = time.time()
while time.time() - began < LAST + 20 and p.poll() is None and len(cookies) == seen:
    time.sleep(1)
kept = "signed=in" in "".join(cookies[seen:])
print("the second start", "still has" if kept else "has lost", "the cookie of the first")
good = good and kept
try:
    p.wait(LAST + 20)
except subprocess.TimeoutExpired:
    p.kill()
time.sleep(2)
left = [n for n in os.listdir(os.path.join(root, "t")) if n.startswith("platelet-")]
print("left behind:", left or "nothing")
shutil.rmtree(root, ignore_errors=True)
print("ok" if good else "BAD")
sys.exit(not good)
