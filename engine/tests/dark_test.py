#!/usr/bin/env python3
"""Light pages turn dark, and nothing else about them changes. dark_test.py RUN_SH DARK_JS"""
import http.server, os, shutil, socket, subprocess, sys, tempfile, threading, time

engine, script = map(os.path.abspath, sys.argv[1:3])
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config")
bad = 0
PAGE = b"""<!doctype html><title>light</title><style>
@import url('https://fonts.googleapis.com/css?family=Noto+Sans');
:root { --line: #ccc; --blue: #edf5fd; }
html, body, p { margin: 0; border: 0; }
body { background: #fff; color: #111; }
.names, .names * { --theme-content-border: 3px solid var(--line); --other-outline: 2px solid var(--line); }
#strong { background: var(--blue, #f0f4ff) !important; }
#plain { background: var(--blue); }
#framed { border: 1px solid var(--line) !important; }
</style><div class=names><p id=bare>a</p></div><p id=strong>b</p><p id=plain>c</p><p id=framed>d</p>
<iframe id=seen src=/inner width=300 height=100></iframe><iframe id=unseen src=/inner width=0 height=0 style="border:0"></iframe>"""
# Its rules keep Dark Reader from hearing of changes at once, so it has to look for them.
INNER = b"<!doctype html><style>body { background: #fff; color: #111 }</style><p id=late>late</p>"


def check(what, ok, got=""):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", what, "" if ok else got, flush=True)


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        if self.path == "/inner":
            self.send_header("Content-Security-Policy", "script-src 'none'")
        self.end_headers()
        self.wfile.write(INNER if self.path == "/inner" else PAGE)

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


def js(line, code):
    global rest
    line.sendall(f"js 1 {code}\n".encode())
    while True:
        while b"\n" in rest:
            one, rest = rest.split(b"\n", 1)
            if one.startswith(b"js 1 "):
                return one.decode()[5:].removeprefix("ok ")
        more = line.recv(65536)
        if not more:
            sys.exit("the engine left: " + open(home + "/log").read()[-800:])
        rest += more


def is_dark(color):
    return sum(int(x) for x in color[color.index("(") + 1:-1].split(",")[:3]) < 200


try:
    line, _ = door.accept()
    line.settimeout(20)
    line.sendall(f"dark-script {script}\ndark 1\nload 1 http://127.0.0.1:{web.server_port}/\nshow 1\n".encode())
    end = time.time() + 12
    look = "document.body && document.querySelector('.darkreader--sync') ? getComputedStyle(document.body).backgroundColor : 'none'"
    while time.time() < end and not (js(line, look).startswith("rgb") and is_dark(js(line, look))):
        time.sleep(.1)
    of = lambda name, what: js(line, f"getComputedStyle(document.getElementById('{name}')).{what}")
    check("a light page turns dark", is_dark(js(line, "getComputedStyle(document.body).backgroundColor")))
    check("a variable called border draws none", of("bare", "borderTopStyle") == "none", of("bare", "border"))
    check("nor does one called outline", of("bare", "outlineStyle") == "none", of("bare", "outline"))
    check("a background from a variable turns dark", is_dark(of("plain", "backgroundColor")), of("plain", "backgroundColor"))
    check("also one marked as important", is_dark(of("strong", "backgroundColor")), of("strong", "backgroundColor"))
    check("a real border stays, in dark", of("framed", "borderTopStyle") == "solid" and is_dark(of("framed", "borderTopColor")), of("framed", "border"))
    back = lambda frame, what="body": js(line, f"(d => getComputedStyle(d.querySelector('{what}')).backgroundColor)(document.getElementById('{frame}').contentDocument)")

    def turns(frame, what="body", secs=6):
        end = time.time() + secs
        while time.time() < end and not is_dark(back(frame, what)):
            time.sleep(.1)
        return is_dark(back(frame, what))

    check("a frame in the page is dark", turns("seen"), back("seen"))
    check("a frame without a size is left alone", not is_dark(back("unseen")), back("unseen"))
    js(line, "document.getElementById('unseen').style.cssText = 'width:300px;height:100px'")
    check("and dark once it has one", turns("unseen"), back("unseen"))
    js(line, "document.getElementById('seen').contentDocument.querySelector('style:not(.darkreader)').sheet.insertRule('#late { background: rgb(250, 250, 250) }', 0)")
    check("a rule that comes late is made dark", turns("seen", "#late", 3), back("seen", "#late"))
finally:
    proc.kill()
    shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
