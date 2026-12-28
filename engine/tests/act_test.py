#!/usr/bin/env python3
"""What AI tools may do on a page through tools.js: list its fields, fill in plain and rich ones and lists of choices,
give an upload field files, and take a picture of the page. act_test.py RUN_SH"""
import http.server, os, shutil, socket, struct, subprocess, sys, tempfile, threading, time

engine = os.path.abspath(sys.argv[1])
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config")
bad = 0

PAGE = """<!doctype html><title>Profile</title><body style="background:#fff">
<div><b>Display name</b></div><input id="dn" value="Ann">
<div><b>Pronouns</b></div><select id="pr"><option value="">Not shown</option><option>she/her</option><option>they/them</option></select>
<div><b>About you</b></div><div id="about" contenteditable="true" data-placeholder="Say something"></div>
<div><b>Notes</b></div><iframe title="Notes editor" srcdoc="<body></body><script>document.designMode='on'</script>"></iframe>
<div><b>Background image</b></div><input type="file" id="bg" style="display:none"><button type="button" onclick="bg.click()">Choose background</button>
<input type="password" aria-label="Password">
<script>
// An editor of its own making, as many are: what typing would do is refused, and only a paste goes in.
let model = '';
about.addEventListener('beforeinput', e => e.preventDefault());
about.addEventListener('paste', e => { e.preventDefault(); model = e.clipboardData.getData('text/plain'); about.textContent = model; });
</script>"""


def check(what, ok, got=""):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", what, "" if ok else f"got {got!r}", flush=True)


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.end_headers()
        self.wfile.write(PAGE.encode())

    def log_message(self, *a):
        pass


def flat(text):
    return text.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")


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


def act(*words):
    send("act 1 " + flat("\t".join(words)))
    return hear("text 1 ").replace("\\n", "\n").replace("\\t", "\t").replace("\\\\", "\\")


def js(expr):
    send("js 1 " + expr)
    said = hear("js 1 ")
    return said[3:] if said.startswith("ok ") else None


try:
    line, _ = door.accept()
    line.settimeout(30)
    send("tools " + os.path.join(os.path.dirname(engine), "tools.js"))
    send("size 800 600")
    send(f"load 1 http://127.0.0.1:{web.server_port}/\nshow 1")
    end = time.time() + 12
    while time.time() < end and js("document.readyState + !!frames[0]?.document.body") != "completetrue":
        time.sleep(.2)
    fields = act("fields", "", "")
    check("the fields are called by the words before them", all(f"{n} [" in fields for n in ["Display name", "Pronouns", "About you", "Notes", "Background image"]), fields)
    check("with what they hold, and the choices of a list", "Display name [text]: Ann" in fields and "(one of: Not shown; she/her; they/them): Not shown" in fields, fields)
    check("a password is not shown", "[password]: (empty)" in fields, fields)
    check("the buttons are named", "Buttons: Choose background" in fields, fields)
    check("a plain field is filled in", act("type", "Display name", "Ann B").startswith("Filled in") and js("dn.value") == "Ann B")
    check("a choice is picked by its words", act("type", "pronouns", "they/them").startswith("Chose") and js("pr.value") == "they/them")
    check("one the list lacks is not", act("type", "Pronouns", "xe/xem").startswith("!") and js("pr.value") == "they/them")
    said = act("type", "About you", "One\nTwo")
    check("an editor that takes only a paste gets the text", said.startswith("Filled in") and js("JSON.stringify(model)") == '"One\\nTwo"', (said, js("JSON.stringify(model)")))
    check("an editor in a frame of its own is filled in", act("type", "Notes", "A note").startswith("Filled in") and js("frames[0].document.body.innerText.trim()") == "A note")
    check("a password is never filled in", act("type", "Password", "x").startswith("!"))
    check("what is not there is said, with what is", act("type", "Nickname", "x").startswith('!Nothing here is called "Nickname". There is: Display name'))
    check("files do not go without files", act("upload", "Background image", "").startswith("!No files"))
    picture = os.path.join(home, "sky.png")
    open(picture, "wb").write(b"\x89PNG not really")
    send(f"drop-file 1 {picture}")
    said = act("upload", "Background image", "")
    end = time.time() + 5
    while time.time() < end and js("bg.files[0]?.name") != "sky.png":
        time.sleep(.2)
    check("an upload field behind a button of the page's gets the file", said.startswith("Gave") and js("bg.files[0]?.name") == "sky.png", said)
    send(f"drop-file 1 {picture}")
    check("files for a place that is not there are let go", act("upload", "Résumé", "").startswith("!") and act("upload", "Background image", "").startswith("!No files"))
    send("look 1")
    path = hear("pictured 1 ").replace("\\\\", "\\")
    data = open(path, "rb").read() if path else b""
    check("a picture of the page is taken", data[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II", data[16:24]) == (800, 600), path)
    check("into a file only the reader may read", path and os.stat(path).st_mode & 0o077 == 0, path)
    if path:
        os.remove(path)
finally:
    proc.kill()
    shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
