#!/usr/bin/env python3
"""Cookies that come to the light engine: the same rules as in the full one, see cookies_test.py.
light_cookies_test.py HEMO"""
import os, socket, subprocess, sys, tempfile, time
hemo = sys.argv[1]
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config")
bad = 0
def check(what, ok):
    global bad; bad += not ok; print("ok  " if ok else "FAIL", what)
def crumb(d, n, v, end=None): return "\t".join([d, "/", n, v, str(end or int(time.time()) + 90000), "1", "1", "1"])
def flat(lines): return "\n".join(lines).replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")
folder = tempfile.mkdtemp(dir=home)
door = socket.socket(socket.AF_UNIX); door.bind(folder + "/s"); door.listen(1)
proc = subprocess.Popen([hemo, "--embed", folder], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "w"))
rest = b""
def until(line, word):
    global rest
    while True:
        while b"\n" in rest:
            one, rest = rest.split(b"\n", 1)
            if one.decode(errors="replace").startswith(word + " "): return one.decode()
        more = line.recv(65536)
        if not more: sys.exit("left: " + open(home + "/log").read()[-800:])
        rest += more
def jar(line, site):
    line.sendall(f"move-cookies 0 https://{site}/\n".encode())
    text = until(line, "cookies")[len("cookies 0 "):].replace("\\n", "\n").replace("\\t", "\t")
    return {p[2]: p for p in (l.split("\t") for l in text.split("\n")) if len(p) == 8}
try:
    door.settimeout(30); line, _ = door.accept(); line.settimeout(30)
    line.sendall(f"cookies 0 {flat([crumb('.example.com', 'who', 'me'), crumb('shop.example.org', 'cart', '3')])}\n".encode())
    got = jar(line, "www.example.com")
    check("a cookie arrives", got.get("who", [""]*4)[3] == "me" and "cart" not in got)
    line.sendall(f"cookies 0 {flat([crumb('.example.com', 'who', 'somebody'), crumb('.example.com', 'more', 'x')])}\n".encode())
    got = jar(line, "example.com")
    check("one here that lasts as long stays", got["who"][3] == "me")
    check("one the site lacks comes in beside", got.get("more", [""]*4)[3] == "x")
    line.sendall(f"cookies 0 {flat([crumb('.example.com', 'who', 'later', int(time.time()) + 900000)])}\n".encode())
    check("one that lasts longer takes the place", jar(line, "example.com")["who"][3] == "later")
    line.sendall(f"cookies-over 0 {flat([crumb('.example.com', 'fresh', 'z')])}\n".encode())
    check("newer ones replace all of the site", list(jar(line, "example.com")) == ["fresh"])
    check("and none of others", "cart" in jar(line, "shop.example.org"))
finally:
    proc.terminate(); proc.wait(10)
sys.exit(1 if bad else 0)
