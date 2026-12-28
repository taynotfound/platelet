#!/usr/bin/env python3
"""Runs platelet-vault against a pretend Bitwarden server whose vault is sealed with Python's
`cryptography` package, so both sides must agree on the real format.

usage: vault_test.py PLATELET_VAULT [ARGON2_KEY_HEX]
ARGON2_KEY_HEX is Argon2id(password, sha256(email), t=3, m=64 MiB, p=4, 32 bytes) from another tool.
"""
import base64, hashlib, hmac, http.server, json, os, subprocess, sys, tempfile, threading, time, urllib.parse
from cryptography.hazmat.primitives import hashes, padding, serialization
from cryptography.hazmat.primitives.asymmetric import padding as rsa_padding, rsa
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.kdf.hkdf import HKDFExpand

EMAIL, PASSWORD = "me@example.com", "corr\\ect hörse"
OTP = "otpauth://totp/Shop:me?secret=JBSWY3DPEHPK3PXP&issuer=Shop&algorithm=SHA256&digits=8&period=60"
b64 = lambda b: base64.b64encode(b).decode()


def one_time(how, digits, period, steam=False):
    """What RFC 6238 gives for the secret above, now."""
    d = hmac.new(base64.b32decode("JBSWY3DPEHPK3PXP"), int(time.time() // period).to_bytes(8, "big"), how).digest()
    v = int.from_bytes(d[d[-1] & 15:][:4], "big") & 0x7fffffff
    if steam: return "".join("23456789BCDFGHJKMNPQRTVWXY"[v // 26 ** i % 26] for i in range(5))
    return str(v % 10 ** digits).zfill(digits)


def seal(data, key):
    if isinstance(data, str):
        data = data.encode()
    iv = os.urandom(16)
    pad = padding.PKCS7(128).padder()
    enc = Cipher(algorithms.AES(key[:32]), modes.CBC(iv)).encryptor()
    ct = enc.update(pad.update(data) + pad.finalize()) + enc.finalize()
    return f"2.{b64(iv)}|{b64(ct)}|{b64(hmac.new(key[32:], iv + ct, hashlib.sha256).digest())}"


def unseal(text, key):
    iv, ct, mac = map(base64.b64decode, text[2:].split("|"))
    assert hmac.new(key[32:], iv + ct, hashlib.sha256).digest() == mac
    dec = Cipher(algorithms.AES(key[:32]), modes.CBC(iv)).decryptor()
    un = padding.PKCS7(128).unpadder()
    return (un.update(dec.update(ct) + dec.finalize()) + un.finalize()).decode()


def account(argon, coded=False):
    if argon:
        master, pre = argon, {"kdf": 1, "kdfIterations": 3, "kdfMemory": 64, "kdfParallelism": 4}
    else:
        master, pre = hashlib.pbkdf2_hmac("sha256", PASSWORD.encode(), EMAIL.encode(), 6000), {"kdf": 0, "kdfIterations": 6000}
    expand = lambda info: HKDFExpand(hashes.SHA256(), 32, info).derive(master)
    user, org, item = os.urandom(64), os.urandom(64), os.urandom(64)
    pair = rsa.generate_private_key(65537, 2048)
    der = pair.private_bytes(serialization.Encoding.DER, serialization.PrivateFormat.PKCS8, serialization.NoEncryption())
    oaep = rsa_padding.OAEP(rsa_padding.MGF1(hashes.SHA1()), hashes.SHA1(), None)

    def login(name, user_name, password, uri, with_key, match=None, totp=None, **more):
        return {"type": 1, "name": seal(name, with_key), "login": {"username": seal(user_name, with_key), "password": seal(password, with_key),
                "totp": totp and seal(totp, with_key), "uris": [{"uri": seal(uri, with_key), "match": match}]}, **more}

    broken = login("Tampered", "x", "x", "https://example.com", user)
    broken["login"]["password"] = seal("evil", os.urandom(64))
    sync = {"profile": {"privateKey": seal(der, user), "organizations": [{"id": "o1", "key": "4." + b64(pair.public_key().encrypt(org, oaep))}]},
            "ciphers": [
                login("Mail", "me", "tab\there", "https://mail.example.com/login", user),
                login("Team", "team", "org-pass", "example.com", org, organizationId="o1"),
                login("Own key", "k", "item-pass", "https://www.example.com", item, key=seal(item, user)),
                login("Host only", "h", "h", "https://other.example.com", user, match=1),
                login("Trashed", "t", "t", "https://example.com", user, deletedDate="2026-01-01"),
                login("Never", "n", "n", "https://example.com", user, match=5),
                login("Elsewhere", "e", "e", "https://example.org", user),
                {"type": 2, "name": seal("Note", user)}, broken]}
    if coded:
        sync["ciphers"] += [
            login("Coded", "c", "c", "https://coded.example", user, totp=OTP),
            login("Bare", "b", "b", "https://coded.example", user, totp="jbsw y3dp-ehpk 3pxp"),
            login("Steam", "s", "s", "https://coded.example", user, totp="steam://JBSWY3DPEHPK3PXP"),
            login("Counts", "n", "n", "https://coded.example", user, totp="otpauth://hotp/x?secret=JBSWY3DPEHPK3PXP&counter=1"),
            login("Broken", "x", "x", "https://coded.example", user, totp="not a secret!")]
    return {"hash": b64(hashlib.pbkdf2_hmac("sha256", master, PASSWORD.encode(), 1)), "pre": pre, "sync": sync,
            "key": seal(user, expand(b"enc") + expand(b"mac")), "two": False, "seen": [], "user": user}


class Server(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def answer(self, code, body):
        data = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        a = self.server.account
        ok = self.path.startswith("/api/sync") and self.headers["Authorization"] == "Bearer T"
        self.answer(200 if ok else 401, a["sync"] if ok else {})

    def do_POST(self):
        a = self.server.account
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        a["seen"].append(body)
        if self.path == "/api/ciphers":
            ok = self.headers["Authorization"] == "Bearer T"
            a["kept"] = json.loads(body)
            return self.answer(200 if ok else 401, {"id": "new"})
        if self.path == "/identity/accounts/prelogin":
            return self.answer(200, a["pre"])
        form = dict(urllib.parse.parse_qsl(body))
        if form.get("username") != EMAIL or form.get("password") != a["hash"]:
            return self.answer(400, {"error": "invalid_grant", "ErrorModel": {"Message": "Username or password is incorrect."}})
        if a["two"] and form.get("twoFactorToken") not in ("123456", "REMEMBER"):
            return self.answer(400, {"error": "invalid_grant", "TwoFactorProviders2": {"0": None, "1": {"Email": "m***"}}, "TwoFactorProviders": [0, 1]})
        self.answer(200, {"access_token": "T", "Key": a["key"], **({"TwoFactorToken": "REMEMBER"} if a["two"] else {})})


class Vault:
    def __init__(self, home):
        self.p = subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=dict(os.environ, XDG_DATA_HOME=home))

    def say(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().rstrip("\n")

    def login(self, port, password=PASSWORD, code="", kind=0):
        password = password.replace("\\", "\\\\")
        return self.say(f"login http://127.0.0.1:{port}\t {EMAIL.upper()}\t{password}\t{code}\t{kind}")

    def find(self, host):
        line, got = self.say("find " + host), []
        while line != "end":
            got.append(line)
            line = self.p.stdout.readline().rstrip("\n")
        return got


def check(what, got, want):
    if got != want:
        sys.exit(f"FAILED {what}\n  got  {got!r}\n  want {want!r}")
    print("ok", what)


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Server)
threading.Thread(target=server.serve_forever, daemon=True).start()
port = server.server_port
with tempfile.TemporaryDirectory() as home:
    server.account = a = account(None, True)
    v = Vault(home)
    check("wrong password", v.login(port, "nope"), "error Username or password is incorrect.")
    check("sign in", v.login(port), "open 12")
    check("the password never leaves", any("rse" in urllib.parse.unquote(s) for s in a["seen"]), False)
    check("logins for a page", v.find("login.example.com"), ["login Mail\tme\ttab\\there", "login Team\tteam\torg-pass", "login Own key\tk\titem-pass", "login Tampered\tx\t"])
    check("host rule", "login Host only\th\th" in v.find("other.example.com"), True)
    check("logins with a code say so", v.find("coded.example")[0], "login Coded\tc\tc\t1")
    for name, args in ("Coded\tc", ("sha256", 8, 60)), ("Bare\tb", ("sha1", 6, 30)), ("Steam\ts", ("sha1", 5, 30, True)):
        # The time may step on between the two.
        before = one_time(*args)
        got = v.say(f"code coded.example\t{name}")
        check("one-time code, " + name.split("\t")[0], got in ("code " + before, "code " + one_time(*args)), True)
    for name in "Counts\tn", "Broken\tx", "Nobody\tc":
        check("no code, " + name.split("\t")[0], v.say(f"code coded.example\t{name}"), "code ")
    v.p.stdin.write("search coded\n"); v.p.stdin.flush()
    coded = []
    while (l := v.p.stdout.readline().rstrip("\n")) != "end": coded.append(l.split("\t"))
    first = [i for i in coded if i[1] == "Coded"][0]
    before = one_time("sha256", 8, 60)
    got = v.say("secret-code " + first[0].split(" ")[1])
    check("a login with a code says so, and gives it", (first[-1], got in ("secret " + before, "secret " + one_time("sha256", 8, 60))), ("1", True))
    check("no code for another host", v.say("code coded.example.net\tCoded\tc"), "code ")
    check("no login for a lookalike", v.find("example.com.evil.net"), [])
    v.p.stdin.write("search \n"); v.p.stdin.flush()
    items = []
    while (l := v.p.stdout.readline().rstrip("\n")) != "end": items.append(l.split("\t"))
    check("the whole vault can be searched, without passwords", (len(items), any("tab" in "\t".join(i) for i in items)), (12, False))
    v.p.stdin.write("search MAIL\n"); v.p.stdin.flush()
    mail = []
    while (l := v.p.stdout.readline().rstrip("\n")) != "end": mail.append(l.split("\t"))
    check("search by name, whatever the case", [i[1:4] for i in mail], [["Mail", "me", "https://mail.example.com/login"]])
    v.p.stdin.write("search example.org\n"); v.p.stdin.flush()
    org = []
    while (l := v.p.stdout.readline().rstrip("\n")) != "end": org.append(l.split("\t"))
    check("search by address", [i[1] for i in org], ["Elsewhere"])
    check("the password of one found", v.say("secret " + mail[0][0].split(" ")[1]), "secret tab\\there")
    check("nothing for a place that is not there", v.say("secret 999"), "secret ")
    check("no code for a login without one", v.say("secret-code " + mail[0][0].split(" ")[1]), "secret ")
    check("a login that is there", v.say("offer mail.example.com\tme\ttab\\there"), "known")
    check("another password", v.say("offer mail.example.com\tme\tother"), "changed")
    check("a new login", v.say("offer new.example.net\tme\tpä\\\\ss"), "new")
    check("it is kept", v.say("keep new.example.net\tme\tpä\\\\ss"), "kept")
    c = a["kept"]
    check("sealed for its owner", [unseal(x, a["user"]) for x in (c["name"], c["login"]["username"], c["login"]["password"], c["login"]["uris"][0]["uri"])], ["new.example.net", "me", "pä\\ss", "https://new.example.net"])
    check("nothing in the clear", "example.net" in json.dumps(c), False)
    check("found from then on", v.find("new.example.net"), ["login new.example.net\tme\tpä\\\\ss"])
    a["two"] = True
    check("second step", v.login(port), "code 0 your authenticator app")
    check("wrong code", v.login(port, code="1"), "code 0 your authenticator app")
    check("right code", v.login(port, code="123456"), "open 12")
    check("remembered device", Vault(home).login(port), "open 12")
    check("private state file", oct(os.stat(home + "/platelet/vault").st_mode & 0o777), "0o600")
    a["pre"] = {"kdf": 0, "kdfIterations": 1}
    check("weak key setting refused", v.login(port), "error The server asked for an unsafe key setting.")
    check("plain http refused", v.say("login http://example.com\ta\tb\t\t0"), "error The server address must start with https://")
    if len(sys.argv) > 2:
        server.account = account(bytes.fromhex(sys.argv[2]))
        check("Argon2id account", v.login(port), "open 7")
