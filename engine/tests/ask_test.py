#!/usr/bin/env python3
"""`prompt()`, the place of the computer and spelling in the engine for calls: ask_test.py FOLDER_WITH_ELECTRON PATH/TO/platelet-cage, on any screen.
Drives the real engine by its lines. Places and words come from a stand-in for ../run.sh."""
import http.server, os, shutil, socket, subprocess, sys, tempfile, threading, time

home = tempfile.mkdtemp(prefix="at")
here = os.path.dirname(os.path.abspath(__file__)) + "/.."
engine = home + "/engine"
shutil.copytree(here, engine, ignore=shutil.ignore_patterns("tests", "*.c"))
with open(engine + "/run.sh", "w") as f:
    f.write(f"#!/bin/sh\n[ $2 = spell ] && exec python3 {engine}/words.py\necho start >> {home}/where\n[ -e {home}/nowhere ] && echo none || echo '52.5 13.25 40'\ncat > /dev/null\necho end >> {home}/where\n")
os.chmod(engine + "/run.sh", 0o755)
with open(engine + "/words.py", "w") as f:
    f.write("""import sys
learnt = set()
for line in iter(sys.stdin.readline, ''):
    n, verb, *words = line.rstrip('\\n').split('\\t')
    if verb == 'learn': learnt.update(words)
    print(n, *(['house', 'hose'] if verb == 'guess' else [w for w in words if w in ('huose', 'platlet') and w not in learnt] if verb == 'check' else []), sep='\\t', flush=True)
""")
shutil.copy(sys.argv[2], engine)
bad = 0


def check(name, ok, *more):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", name, *(() if ok else more), flush=True)


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        other = f"http://localhost:{port}/inner"
        body = f"<!doctype html><title>x</title><iframe src='{other}'></iframe>" if self.path == "/outer" else "<!doctype html><title>x</title><script>if (parent !== window) { let r; try { r = String(prompt('inner')) } catch (e) { r = String(e) } parent.postMessage(r, '*') }</script>"
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.end_headers()
        self.wfile.write(body.encode())

    def log_message(self, *a):
        pass


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
port = server.server_port
threading.Thread(target=server.serve_forever, daemon=True).start()
ear = socket.socket(socket.AF_UNIX)
ear.bind(home + "/s")
ear.listen(1)
ear.settimeout(25)
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CONFIG_HOME=home + "/config", XDG_CACHE_HOME=home + "/cache", PLATELET_MEDIA=sys.argv[1], PLATELET_DEBUG="1")
proc = subprocess.Popen([engine + "/media/run.sh", home], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "w"), start_new_session=True)
rest, lines = b"", []


def until(start, seconds=12):
    """The next line that begins with `start`; what came before it is let go."""
    global rest
    end = time.time() + seconds
    while time.time() < end:
        while lines:
            line = lines.pop(0)
            if line.startswith(start):
                return line
        wire.settimeout(max(end - time.time(), 0.05))
        try:
            rest += wire.recv(65536)
        except TimeoutError:
            break
        *new, rest = rest.split(b"\n")
        lines.extend(l.decode(errors="replace") for l in new)
    return ""


def send(line):
    wire.sendall((line + "\n").encode())


def ran():
    return open(home + "/where").read().split() if os.path.exists(home + "/where") else []


PLACE = "js 1 new Promise(r=>navigator.geolocation.getCurrentPosition(p=>r([p.coords.latitude,p.coords.longitude,p.coords.accuracy].join()),e=>r('error '+e.code),{timeout:9000}))"
try:
    bad = 1 # until it has come
    wire, _ = ear.accept()
    bad = 0
    send("size 800 600")
    send(f"load 1 http://127.0.0.1:{port}/")
    send("show 1")
    until("title 1")
    time.sleep(1)
    for reply, want in [("yes\tgr\u00fcn", "gr\u00fcn!string"), ("no", "null!object")]:
        send("js 1 (()=>{const a=prompt('Name?','Anna');return a+'!'+typeof a})()")
        q = until("ask 1 ")
        check("prompt() asks with its text and what stands there already", " prompt 127.0.0.1\tName?\tAnna" in q, q)
        send(f"answer {q.split(' ')[2]}\t{reply}")
        check(f"and gives the page {want.split('!')[0]}", (r := until("js 1 ")) == "js 1 ok " + want, r)
    send(f"load 1 http://127.0.0.1:{port}/outer")
    send("js 1 0")
    time.sleep(1.5)
    send("js 1 new Promise(r=>{onmessage=e=>r('inner got '+e.data);document.querySelector('iframe').src+='?again'})")
    check("a page of another site inside may not ask", (r := until("js 1 ok inner")) == "js 1 ok inner got null", r)
    send("js 1 new Promise(r=>{onmessage=e=>r('inner got '+e.data);const f=document.createElement('iframe');f.src='/inner';document.body.append(f)})")
    q = until("ask 1 ")
    check("one of the same site may", " prompt 127.0.0.1\tinner" in q, q)
    send(f"answer {q.split(' ')[2]}\tyes\tsure")
    check("and gets the answer", (r := until("js 1 ok inner")) == "js 1 ok inner got sure", r)
    send("js 1 (()=>{const old=prompt;prompt=()=>7;const n=prompt();prompt=old;return n})()")
    check("a page can still put its own in place", (r := until("js 1 ")) == "js 1 ok 7", r)
    send(PLACE)
    q = until("ask 1 ")
    check("the place is asked for", " location 127.0.0.1" in q, q)
    check("and not looked up before the answer", ran() == [], ran())
    send(f"answer {q.split(' ')[2]}\tyes")
    check("then the page gets it", (r := until("js 1 ok ")) == "js 1 ok 52.5,13.25,40", r)
    send(f"load 1 http://127.0.0.1:{port}/")
    time.sleep(1.5)
    check("another page ends the lookup", ran() == ["start", "end"], ran())
    open(home + "/nowhere", "w").close()
    send(f"decided location 127.0.0.1 1")
    send(PLACE)
    check("a computer that does not know is an error to the page, with no other way tried", (r := until("js 1 ok ")) == "js 1 ok error 2", r)
    send("spell on")

    def menu(word):
        """Types a word into an empty field and right-clicks it: what the menu offers, by name."""
        send("js 1 (()=>{document.body.innerHTML='<textarea style=\"position:fixed;left:0;top:0;width:700px;height:300px;font:60px monospace\">';document.querySelector('textarea').focus();return 'ready'})()")
        until("js 1 ok ready")
        send("focus 1 1")
        for part in (word, " ", "x", " "):
            send("text 1 " + part)
        time.sleep(1.5)
        send("down 1 60 40 0 3 1")
        send("up 1 60 40 0 3")
        head = until("menu 1 ", 5).split(" ")
        return {until("item 1 ").split(" ", 5)[5]: i for i in range(int(head[-1]))} if len(head) > 1 else {}

    def text():
        send("js 1 'now '+document.querySelector('textarea').value")
        return until("js 1 ok now ")[12:]

    menu("x")
    send("js 1 document.querySelector('textarea').value='';setTimeout(()=>{const t=Date.now();while(Date.now()-t<400);},30);0")
    time.sleep(0.05)
    for letter in "f\u00fcr sch\u00f6ne Gr\u00fc\u00dfe":
        send("text 1 " + letter)
        time.sleep(0.02)
    time.sleep(1)
    check("letters stay in order in a busy page", (t := text()) == "f\u00fcr sch\u00f6ne Gr\u00fc\u00dfe", t)
    m = menu("huose")
    check("a wrong word offers better ones", list(m)[:3] == ["house", "hose", "Add to dictionary"], m)
    send(f"option 1 {m.get('house', 0)}")
    time.sleep(0.5)
    check("one of them takes its place", (t := text()) == "house x ", t)
    m = menu("house")
    check("a right word offers none", m and "Add to dictionary" not in m, m)
    m = menu("platlet")
    send(f"option 1 {m.get('Add to dictionary', 0)}")
    time.sleep(0.7)
    check("a learnt word stays as it is", (t := text()) == "platlet x ", t)
    m = menu("platlet")
    check("and is right from then on", m and "Add to dictionary" not in m, m)
    send("spell off")
    m = menu("huose")
    check("switched off, nothing is looked at", m and "Add to dictionary" not in m, m)
    check("the engine is alive", proc.poll() is None)
finally:
    os.killpg(proc.pid, 15)
    time.sleep(1)
    if bad:
        print(open(home + "/log").read()[-1500:])
    shutil.rmtree(home, ignore_errors=True)
sys.exit(bad > 0)
