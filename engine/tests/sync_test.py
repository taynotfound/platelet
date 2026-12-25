#!/usr/bin/env python3
"""`platelet-vault sync`: two pretend computers meeting in a folder and on a pretend WebDAV server.

usage: sync_test.py PLATELET_VAULT
"""
import base64, http.server, os, random, shutil, struct, subprocess, sys, tempfile, threading, urllib.parse

top = tempfile.mkdtemp(prefix="platelet-sync-")
PHRASE = "a long enough phrase ü"
env = {"PATH": os.environ["PATH"], "HOME": top, "XDG_DATA_HOME": top + "/data", "LD_LIBRARY_PATH": os.environ.get("LD_LIBRARY_PATH", ""), "ASAN_OPTIONS": "detect_leaks=0"}


def sync(what, who, lines="", door=None):
    r = subprocess.run([sys.argv[1], "sync", what, f"{top}/{who}", {"ann": "1001", "ben": "2002", "cid": "3003"}[who]] + ([door] if door else []), input=lines.encode(), env=env, capture_output=True, timeout=60)
    if r.returncode not in (0, 1): sys.exit(f"FAILED {what} {who}: ended with {r.returncode}\n{r.stderr.decode()[-2000:]}")
    said = open(f"{top}/{who}/said").read() if os.path.exists(f"{top}/{who}/said") else ""
    return r.returncode, said


def join(who, place, phrase=PHRASE, user="", password=""): return sync("join", who, f"{place}\n{user}\n{password}\n{phrase}\n")
def write(path, data):
    with open(path, "wb" if isinstance(data, bytes) else "w") as f: f.write(data)
def mine(who, text): write(f"{top}/{who}/mine", text)
def seen(who):
    d = f"{top}/{who}/in"
    return {f: open(f"{d}/{f}").read() for f in sorted(os.listdir(d))}


def check(what, got, want):
    if got != want: sys.exit(f"FAILED {what}\n  got  {got!r}\n  want {want!r}")
    print("ok", what)


class Dav(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def answer(self, status, body=b"", **head):
        self.send_response(status)
        for k, v in head.items(): self.send_header(k, v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def each(self):
        s = self.server
        s.log.append(self.command + " " + self.path.split("/")[-1])
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        if s.elsewhere: return self.answer(302, Location=f"http://127.0.0.1:{s.server_port}/stolen/")
        if self.path.startswith("/stolen"): s.stolen = True
        if self.headers.get("Authorization") != "Basic " + base64.b64encode(b"ann:p\xc3\xa4ss").decode(): return self.answer(401)
        name = urllib.parse.unquote(self.path.split("/")[-1])
        if self.command == "MKCOL": s.files = {}; return self.answer(201)
        if s.files is None: return self.answer(404)
        if self.command == "PROPFIND":
            rows = "".join(f"<d:response><d:href>{p}</d:href><d:propstat><d:prop><d:getetag>&quot;{e}&quot;</d:getetag></d:prop></d:propstat></d:response>" for p, e in
                           [("/dav/platelet/", "x"), ("/dav/platelet/../../etc/platelet-1.sealed", "y"), ("/dav/platelet/platelet-a%2f..%2fb.sealed", "z")] + [("/dav/platelet/" + n, hash(b)) for n, b in s.files.items()])
            return self.answer(207, f'<?xml version="1.0"?><d:multistatus xmlns:d="DAV:">{rows}</d:multistatus>'.encode())
        if self.command == "GET": return self.answer(200, s.files[name]) if name in s.files else self.answer(404)
        if self.command == "PUT": s.files[name] = body; return self.answer(201)
        if self.command == "DELETE": s.files.pop(name, None); return self.answer(204)
    do_PROPFIND = do_MKCOL = do_GET = do_PUT = do_DELETE = each


try:
    place = top + "/shared"
    os.mkdir(place)
    old = f"{place}/platelet-anns-box.1001.txt"
    write(old, "+\t5\thttps://old.example/\tOld\n")
    write(f"{place}/platelet-bens-box.2002.txt", "+\t6\thttps://ben.example/\tBen\n")
    check("a short passphrase is refused", join("ann", place, "short")[0], 1)
    check("nor is anything kept of it", os.path.exists(top + "/ann/key"), False)
    check("the first computer starts", join("ann", place), (0, ""))
    check("the key is the owner's alone", os.stat(top + "/ann/key").st_mode & 0o777, 0o600)
    check("the phrase is kept nowhere", [f for f in os.listdir(top + "/ann") if PHRASE.encode() in open(f"{top}/ann/{f}", "rb").read()], [])
    check("the first pull", sync("pull", "ann"), (0, ""))
    check("files from before the sealing are read, our own too", sorted(seen("ann").values()), ["+\t5\thttps://old.example/\tOld\n", "+\t6\thttps://ben.example/\tBen\n"])
    mine("ann", "note about secret.example\n")
    check("the first push", sync("push", "ann")[0], 0)
    check("our open file goes, the other's stays", sorted(os.listdir(place)), ["platelet-1001.sealed", "platelet-bens-box.2002.txt"])
    raw = open(place + "/platelet-1001.sealed", "rb").read()
    check("nothing of it can be read", (b"secret" in raw, raw[:8], struct.unpack("<III", raw[8:20])), (False, b"PLTSYNC1", (3, 65536, 4)))
    check("a wrong passphrase", join("ben", place, PHRASE + "x"), (1, "That is not the passphrase your other computers use."))
    check("the right one", join("ben", place), (0, ""))
    check("the second pull", sync("pull", "ben"), (0, ""))
    check("what the first one wrote arrives", "note about secret.example\n" in seen("ben").values(), True)
    mine("ben", "ben's")
    check("the second push", sync("push", "ben")[0], 0)
    sync("pull", "ann")
    check("open files are read only once", seen("ann"), {"platelet-2002.sealed": "ben's"})
    first = open(place + "/platelet-2002.sealed", "rb").read()
    sync("push", "ben")
    check("the same text never looks the same twice", open(place + "/platelet-2002.sealed", "rb").read()[36:] == first[36:], False)

    # Whoever keeps the files tries things.
    good = open(place + "/platelet-2002.sealed", "rb").read()
    write(place + "/platelet-3003.sealed", good)
    sync("pull", "ann")
    check("a file under another name is refused", list(seen("ann")), ["platelet-2002.sealed"])
    os.unlink(place + "/platelet-3003.sealed")
    rng = random.Random(5)
    for i in range(40):
        bad = bytearray(good)
        if i % 4 == 0: bad = bad[:rng.randrange(len(bad))]
        else: bad[rng.randrange(len(bad))] ^= 1 << rng.randrange(8)
        write(place + "/platelet-2002.sealed", bytes(bad))
        if sync("pull", "ann")[0] != 0 or seen("ann"): sys.exit(f"FAILED a changed file was taken, {i}")
    print("ok 40 changed files are refused")
    write(place + "/platelet-2002.sealed", b"PLTSYNC1" + struct.pack("<III", 1, 8, 1) + good[20:])
    write(place + "/platelet-1001.sealed", b"PLTSYNC1" + struct.pack("<III", 1000000, 1 << 30, 1) + good[20:])
    check("weak and endless key settings are not followed", join("cid", place)[0], 1)
    write(place + "/platelet-2002.sealed", good)
    os.unlink(place + "/platelet-1001.sealed")
    os.symlink("/etc/passwd", place + "/platelet-4004.sealed")
    check("a link is not followed", (sync("pull", "ann")[0], list(seen("ann"))), (0, ["platelet-2002.sealed"]))
    os.unlink(place + "/platelet-4004.sealed")

    # Two that started at the same moment, each with a salt of its own.
    two = top + "/two"
    for who in ("ann", "ben"): shutil.rmtree(f"{top}/{who}")
    join("ann", two); mine("ann", "A"); join("ben", top + "/apart"); write(f"{top}/ben/place", two + "\n\n\n"); mine("ben", "B")
    sync("push", "ann"); sync("push", "ben")
    check("another salt asks for the phrase once more", (sync("pull", "ann"), sync("pull", "ben")), ((0, "again"), (0, "again")))
    for who in ("ann", "ben", "ann", "ben"): join(who, two); sync("push", who)
    check("and then both understand each other", (sync("pull", "ann"), sync("pull", "ben"), seen("ann"), seen("ben")), ((0, ""), (0, ""), {"platelet-2002.sealed": "B"}, {"platelet-1001.sealed": "A"}))
    sync("leave", "ben")
    check("one that leaves takes its file and its key away", (os.listdir(two), os.listdir(top + "/ben")), (["platelet-1001.sealed"], []))

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Dav)
    server.files, server.log, server.elsewhere, server.stolen = None, [], False, False
    threading.Thread(target=server.serve_forever, daemon=True).start()
    dav = f"http://127.0.0.1:{server.server_port}/dav/platelet"
    shutil.rmtree(top + "/ann")
    for bad in ("http://cloud.example/dav", "https://ann:pw@cloud.example/dav", "ftp://127.0.0.1/", "https:///x"):
        if "https://" not in join("ann", bad, user="ann", password="x")[1]: sys.exit("FAILED taken: " + bad)
    print("ok a password goes only over a safe connection")
    check("a wrong password", join("ann", dav, user="ann", password="no"), (1, "The server refused the name or password."))
    server.elsewhere = True
    check("a server that sends elsewhere", (join("ann", dav, user="ann", password="päss")[0], server.stolen), (1, False))
    server.elsewhere = False
    check("the folder is made", (join("ann", dav, user="ann", password="päss"), server.files), ((0, ""), {}))
    mine("ann", "over the web")
    check("pushed", (sync("push", "ann")[0], list(server.files)), (0, ["platelet-1001.sealed"]))
    check("joined by another", (join("ben", dav, user="ann", password="päss"), sync("pull", "ben"), seen("ben")), ((0, ""), (0, ""), {"platelet-1001.sealed": "over the web"}))
    server.log.clear()
    check("what has not changed is not fetched again", (sync("pull", "ben"), server.log, seen("ben")), ((0, ""), ["PROPFIND ", "GET platelet-1.sealed"], {"platelet-1001.sealed": "over the web"}))
    server.files["platelet-1001.sealed"] = b"\0" * 300
    check("nor is a broken one taken", (sync("pull", "ben"), seen("ben")), ((0, ""), {}))
    # A VPN extension leads the way: everything goes to its relay, and nothing past it.
    class Relay(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def any(self): asked.append(self.path); self.send_error(502)
        do_PROPFIND = do_GET = do_PUT = do_MKCOL = do_DELETE = do_CONNECT = any
    asked = []
    relay = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Relay)
    threading.Thread(target=relay.serve_forever, daemon=True).start()
    door = f"{top}/door"; write(door, f"http://127.0.0.1:{relay.server_port}")
    server.log.clear()
    mine("ann", "through the relay")
    for what in ("pull", "push", "leave"):
        asked.clear(); sync(what, "ben" if what == "leave" else "ann", door=door)
        check(f"{what} goes through the relay", (bool(asked) and all(a.startswith(dav) for a in asked), server.log), (True, []))
    sync("push", "ann", door=f"{top}/no-such-door")
    check("without the relay's address nothing is sent", server.log, [])
    relay.shutdown(); relay.server_close()
    server.shutdown(); server.server_close()
    check("nobody there", sync("push", "ann"), (1, "The server did not answer."))
finally:
    shutil.rmtree(top)
print("all well")
