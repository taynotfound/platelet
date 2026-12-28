#!/usr/bin/env python3
"""Hiding a part of a page hides that part: of a list whose rows look all the same, the row clicked and no other.
zap_test.py RUN_SH"""
import http.server, os, shutil, socket, subprocess, sys, tempfile, threading, time

engine = os.path.abspath(sys.argv[1])
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config")
bad = 0

rows = "".join(f'<tr class="athing submission" id="5109{k:04}"><td class="title"><span class="rank">{k}.</span></td><td class="title"><span class="titleline"><a href="/x{k}">Story {k}</a></span></td></tr>' for k in range(1, 21))
PAGE = f"""<!doctype html><title>List</title><body><table id="hnmain"><tr><td><table class="itemlist">{rows}</table></td></tr></table>"""

def check(what, ok, got=""):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", what, "" if ok else f"got {got!r}", flush=True)


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.end_headers()
        self.wfile.write(PAGE.encode())

    def log_message(self, *a):
        pass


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
        more = line.recv(1 << 20)
        if not more:
            sys.exit("the engine left: " + open(home + "/log").read()[-800:])
        rest += more


def send(text):
    line.sendall((text + "\n").encode())


try:
    line, _ = door.accept()
    line.settimeout(30)
    send("tools " + os.path.join(os.path.dirname(engine), "tools.js"))
    send("size 1000 700")
    send("styles " + home + "/styles")
    send(f"load 1 http://127.0.0.1:{web.server_port}/\nshow 1")
    end = time.time() + 15
    while time.time() < end:
        send("js 1 location.protocol + document.readyState")
        if hear("js 1 ").endswith("http:complete"):
            break
        time.sleep(.2)
    send("js 1 (r => Math.round(r.left + r.width / 2) + ' ' + Math.round(r.top + r.height / 2))(document.querySelectorAll('.titleline a')[2].getBoundingClientRect())")
    spot = hear("js 1 ").removeprefix("ok ")
    send(f"zap 1 {spot}")
    check("the part is hidden", hear("zapped 1 ") == "1")
    time.sleep(.5)
    send("js 1 [...document.querySelectorAll('.titleline a')].map((a, i) => getComputedStyle(a).display == 'none' ? i + 1 : 0).filter(Boolean).join(',')")
    gone = hear("js 1 ").removeprefix("ok ")
    check("the story clicked and no other", gone == "3", gone)
finally:
    proc.kill()
    shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
