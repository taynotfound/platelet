#!/usr/bin/env python3
"""Whoever signed in with one engine has to be signed in with the others: cookies go in and out of the full engine.
cookies_test.py RUN_SH"""
import os, shutil, socket, subprocess, sys, tempfile, time

engine = os.path.abspath(sys.argv[1])
home = tempfile.mkdtemp()
env = dict(os.environ, HOME=home, XDG_DATA_HOME=home + "/data", XDG_CACHE_HOME=home + "/cache", XDG_CONFIG_HOME=home + "/config")
bad = 0


def check(what, ok):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", what)


def crumb(domain, name, value, end=None):
    return "\t".join([domain, "/", name, value, str(end or int(time.time()) + 90000), "1", "1", "1"])


def flat(lines):
    return "\n".join(lines).replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")


folder = tempfile.mkdtemp(dir=home)
door = socket.socket(socket.AF_UNIX)
door.bind(folder + "/s")
door.listen(1)
proc = subprocess.Popen([engine, folder], env=env, stdout=subprocess.DEVNULL, stderr=open(home + "/log", "w"))
rest = b""


def until(line, word):
    """The next line that starts with this word."""
    global rest
    while True:
        while b"\n" in rest:
            one, rest = rest.split(b"\n", 1)
            if one.decode().startswith(word + " "):
                return one.decode()
        more = line.recv(65536)
        if not more:
            sys.exit("the engine left: " + open(home + "/log").read()[-800:])
        rest += more


def jar(line, site):
    line.sendall(f"move-cookies 0 https://{site}/\n".encode())
    text = until(line, "cookies")[len("cookies 0 "):].replace("\\n", "\n").replace("\\t", "\t")
    return {p[2]: p for p in (l.split("\t") for l in text.split("\n")) if len(p) == 8}


try:
    door.settimeout(20)
    line, _ = door.accept()
    line.settimeout(20)
    line.sendall(f"cookies 0 {flat([crumb('.example.com', 'who', 'me'), crumb('shop.example.org', 'cart', '3')])}\n".encode())
    until(line, "cookies-in")
    got = jar(line, "www.example.com")
    check("a cookie arrives as it was", got.get("who", [""] * 8)[:4] == [".example.com", "/", "who", "me"] and got["who"][5:7] == ["1", "1"])
    check("one of another site does not come along", "cart" not in got)
    line.sendall(f"cookies 0 {flat([crumb('.example.com', 'who', 'somebody'), crumb('.example.com', 'more', 'x'), crumb('example.net', 'new', 'y')])}\n".encode())
    until(line, "cookies-in")
    got = jar(line, "example.com")
    check("a cookie that is here and lasts as long stays", got["who"][3] == "me")
    check("one the site lacks comes in beside its own", got.get("more", [""] * 4)[3] == "x")
    check("another gets its first", "new" in jar(line, "example.net"))
    line.sendall(f"cookies 0 {flat([crumb('.example.com', 'who', 'later', int(time.time()) + 900000)])}\n".encode())
    until(line, "cookies-in")
    check("one that lasts longer was set later, and takes the place of the one here", jar(line, "example.com")["who"][3] == "later")
    line.sendall(f"cookies-over 0 {flat([crumb('.example.com', 'fresh', 'z')])}\n".encode())
    until(line, "cookies-in")
    check("newer ones replace all of the site", list(jar(line, "example.com")) == ["fresh"])
    check("and none of others", "cart" in jar(line, "shop.example.org"))
    line.sendall(("shelf 0 https://example.com\tkey\t" + flat(["a\tb\\n", "c"]) + "\tother\t1\n").encode())
    until(line, "shelf-in")
    line.sendall(b"move-all 0 https://example.com/page?x=1\n")
    said = until(line, "shelf")
    check("page storage goes in and comes out", said.split("\t")[0] == "shelf 0 https://example.com" and flat(["a\tb\\n", "c"]) in said and "other\t1" in said)
    until(line, "cookies")
    time.sleep(1)
    out = home + "/out"
    subprocess.run([engine, "move", "jar", home + "/data/platelet/webkit/cookies.sqlite", "-", out], env=env, timeout=20)
    lines = open(out).read().split("\n")
    check("its file is read without the engine", crumb(".example.com", "fresh", "z").split("\t")[:4] in [l.split("\t")[:4] for l in lines])
finally:
    proc.terminate()
    proc.wait(10)
    shutil.rmtree(home, ignore_errors=True)
sys.exit(1 if bad else 0)
