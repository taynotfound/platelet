#!/usr/bin/env python3
"""Reader view finds the article: also one cut into sections, above a list of sources longer than any of them.
article_test.py RUN_SH [PAGE.html]  A page given is only looked at, for trying one from the web."""
import http.server, os, shutil, socket, subprocess, sys, tempfile, threading, time

engine = os.path.abspath(sys.argv[1])
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config")
bad = 0

words = "The heart pumps blood through the vessels of the body, and its four chambers keep that blood moving one way. "
sections = "".join(f"<section><h2>Part {k}</h2>" + f"<p>{words * 3}</p>" * 3 + "</section>" for k in range(12))
sources = "".join(f'<li id="cite_note-{k}">Author, A. ({2000 + k % 20}). "A long title of a study about the heart, number {k}". Journal of Hearts. pp. 1-20. <a href="https://doi.example/{k}">doi:10.1/{k}</a></li>' for k in range(300))
PAGE = f"""<!doctype html><title>Heart</title><body><nav><a href="/">Home</a></nav><main><div class="content"><h1>Heart</h1>{sections}
<h2>References</h2><div class="reflist"><div class="mw-references-wrap"><ol class="mw-references references">{sources}</ol></div></div></div></main>"""
if len(sys.argv) > 2:
    PAGE = open(sys.argv[2], encoding="utf-8").read()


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
    send(f"load 1 http://127.0.0.1:{web.server_port}/\nshow 1")
    end = time.time() + 15
    while time.time() < end:
        send("js 1 location.protocol + document.readyState")
        if hear("js 1 ").endswith("http:complete"):
            break
        time.sleep(.2)
    send("article 1")
    html = hear("article 1 ").replace("\\n", "\n").replace("\\t", "\t").replace("\\\\", "\\")
    if len(sys.argv) > 2:
        print(html[:3000])
    else:
        check("the article is found, not its sources", "Part 0" in html and "Part 11" in html, html[:300])
        check("whose list stays below it", html.find("Part 11") < html.find("cite") or "doi:10.1/0" not in html[:html.find("Part 11")], html[:300])
        check("and what is around it is left out", ">Home<" not in html, html[:300])
finally:
    proc.kill()
    shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
