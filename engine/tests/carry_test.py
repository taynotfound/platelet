#!/usr/bin/env python3
"""Passwords on their way into the vault and out of it: pretend profiles from homes.py, a pretend keyring,
and the pretend Bitwarden server of vault_test.py.

usage: carry_test.py PLATELET_VAULT
"""
import csv, os, random, shutil, stat, sys, tempfile, threading
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
import homes, keyring
exec(open(os.path.join(here, "vault_test.py")).read().split("\nserver = ")[0])


class Taker(Server):
    def do_POST(self):
        a = self.server.account
        if self.path != "/api/ciphers/import":
            return super().do_POST()
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if a.get("refuse"):
            return self.answer(500, {})
        a.setdefault("brought", []).extend(body["ciphers"])
        a["batches"] = a.get("batches", 0) + 1
        self.send_response(200)
        self.end_headers()


def carry(v, *parts):
    # One field to a tab, with the backslashes written out as the browser does.
    got, line = [], v.say("carry " + "\t".join(p.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n") for p in parts))
    while line != "end":
        got.append(line)
        line = v.p.stdout.readline().rstrip("\n")
        assert v.p.poll() is None, "it ended"
    return got


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Taker)
threading.Thread(target=server.serve_forever, daemon=True).start()
port, running = server.server_port, []
top = tempfile.mkdtemp(prefix="platelet-carry-")
try:
    home = top + "/home"
    homes.make(home)
    os.mkdir(top + "/run", 0o700)
    address, running = keyring.start(top)
    for k in [k for k in os.environ if k.startswith("XDG_") or k == "WAYLAND_DISPLAY"]: del os.environ[k]
    os.environ.update(HOME=home, XDG_CONFIG_HOME=home + "/.config", XDG_RUNTIME_DIR=top + "/run", TMPDIR=top + "/run", DBUS_SESSION_BUS_ADDRESS=address)
    server.account = a = account(None)
    v = Vault(home + "/.local/share")
    fox, locked = home + "/.mozilla/firefox/ab12.default", home + "/.mozilla/firefox/cd34.locked"
    check("nothing while the vault is locked", carry(v, "look", "place", fox, ""), ["error Open your vault first."])
    check("sign in", v.login(port), "open 7")

    check("Firefox, both ciphers", carry(v, "look", "place", fox, ""), ["row 0\tnew\tone.example\tann", "row 1\tnew\ttwo.example\tben", "row 2\tknown\tmail.example.com\tme"])
    check("only what is chosen, and never what is there", carry(v, "bring", "1,2"), ["kept 1"])
    plain = lambda c: [unseal(x, a["user"]) for x in (c["name"], c["login"]["username"], c["login"]["password"], c["login"]["uris"][0]["uri"])]
    check("sealed for its owner", [plain(c) for c in a["brought"]], [["two.example", "ben", "zwei, \"quoted\" ß", "https://two.example"]])
    check("found from then on", v.find("two.example"), ["login two.example\tben\tzwei, \"quoted\" ß"])
    check("not twice", carry(v, "look", "place", fox, "")[1], "row 1\tknown\ttwo.example\tben")
    check("the primary password is asked for", carry(v, "look", "place", locked, ""), ["primary"])
    check("a wrong one", carry(v, "look", "place", locked, "sesame"), ["error That is not the primary password."])
    check("the right one", carry(v, "look", "place", locked, homes.PRIMARY), ["row 0\tnew\tthree.example\tcid"])
    check("a profile from before 2020", [carry(v, "look", "place", home + "/.mozilla/firefox/ef56.old", ""), carry(v, "bring", "all"), v.find("aged.example")], [["row 0\tnew\taged.example\tdan"], ["kept 1"], ["login aged.example\tdan\tsince 2015"]])
    check("dropped", [carry(v, "drop"), carry(v, "bring", "all")], [[], ["kept 0"]])

    config = home + "/.config/"
    check("Chrome, by the keyring", carry(v, "look", "place", config + "google-chrome/Default", ""), ["lost 1", "row 0\tnew\tshop.example\tdora", "row 1\tnew\told.example\temil"])
    check("taken", carry(v, "bring", "all"), ["kept 2"])
    check("as they were", [plain(c)[1:3] for c in a["brought"][-2:]], [["dora", "geheim"], ["emil", "altbacken"]])
    check("Vivaldi, whose ring was locked", len(carry(v, "look", "place", config + "vivaldi/Default", "")), 3)
    check("Brave, by KDE's wallet", len(carry(v, "look", "place", config + "BraveSoftware/Brave-Browser/Default", "")), 3)
    check("no other folder", carry(v, "look", "place", home + "/Downloads", ""), ["error That browser is gone."])

    down = home + "/Downloads/passwords.csv"
    check("a file", carry(v, "look", "file", down, ""), ["row 0\tnew\tcsv.example\tfritz", "row 1\tnew\tone.example\tann"])
    a["refuse"] = True
    check("a server that says no", carry(v, "bring", "0"), ["error The Bitwarden server did not take them.", "kept 0"])
    a["refuse"] = False
    carry(v, "look", "file", down, "")
    check("taken from the file", carry(v, "bring", "0"), ["kept 1"])
    check("commas, quotes and lines", plain(a["brought"][-1])[2], 'a,b "c"\nd')
    shapes = {"bitwarden": "folder,favorite,type,name,notes,fields,reprompt,login_uri,login_username,login_password,login_totp\n,,login,N,line,,0,https://x.example,u,p,SEED\n",
              "keepassxc": '"Group","Title","Username","Password","URL","Notes"\n"Root","N","u","p","https://x.example",""\n', "protonpass": "type,name,url,email,username,password,note\nlogin,N,https://x.example,u,,p,\n",
              "dashlane": "username,username2,username3,title,password,note,url\nu,,,N,p,,https://x.example\n", "1password": "Title,Url,Username,Password,OTPAuth\nN,https://x.example,u,p,\n", "lastpass": "url,username,password,totp,extra,name,grouping,fav\nhttps://x.example,u,p,,,N,,0\n"}
    for name, text in shapes.items():
        homes.write(top + "/s.csv", "\ufeff" + text)
        check("a file of " + name, carry(v, "look", "file", top + "/s.csv", ""), ["row 0\tnew\tx.example\tu"])
    homes.write(top + "/many.csv", "url,username,password\n" + "".join(f"https://n{i}.example,u,p{i}\n" for i in range(900)))
    carry(v, "look", "file", top + "/many.csv", "")
    before = a["batches"]
    check("many at once", [carry(v, "bring", "all"), a["batches"] - before], [["kept 900"], 3])
    check("a file without passwords", carry(v, "look", "file", home + "/Downloads/numbers.csv", ""), ["error The first line of that file does not name a password."])

    # Files that are cut short or have bytes changed must be answered, not crashed on.
    rng = random.Random(7)
    for name, folder in [("key4.db", fox), ("logins.json", fox), ("Login Data", config + "google-chrome/Default")]:
        good = open(f"{folder}/{name}", "rb").read()
        for i in range(60):
            bad = bytearray(good[:rng.randrange(len(good))] if i % 3 == 0 else good)
            for _ in range(rng.randrange(1, 30)):
                if bad: bad[rng.randrange(len(bad))] = rng.randrange(256)
            homes.write(f"{folder}/{name}", bytes(bad))
            carry(v, "look", "place", folder, "")
        homes.write(f"{folder}/{name}", good)
    for bad in [b"", b"password", b"password\n\"", b"password,url\n\"\",\n,,,,,\n\"a", b"\xff\xfepassword,x\n", b"a,password\n\0\0"]:
        homes.write(top + "/bad.csv", bad)
        carry(v, "look", "file", top + "/bad.csv", "")
    check("broken files are answered", carry(v, "look", "place", fox, "")[0].split("\t")[0], "row 0")

    out = top + "/out.csv"
    check("not without the master password", [carry(v, "out", out, "nope"), os.path.exists(out)], [["error That is not your master password."], False])
    check("written down", carry(v, "out", out, PASSWORD), [f"kept {7 + 1 + 1 + 2 + 1 + 900}"])
    check("for the owner only", stat.S_IMODE(os.stat(out).st_mode), 0o600)
    back = list(csv.DictReader(open(out, newline="")))
    check("whole", [(r["url"], r["username"], r["password"]) for r in back if r["username"] in ("fritz", "ben", "me")], [("https://mail.example.com/login", "me", "tab\there"), ("https://two.example", "ben", 'zwei, "quoted" ß'), ("https://csv.example", "fritz", 'a,b "c"\nd')])
    check("nothing is written over", carry(v, "out", out, PASSWORD), ["error There is a file by that name already. Move it away first."])
    check("no copies left behind", [[f for f in os.listdir(top + "/run") if "platelet-" in f], [f for f in os.listdir(home + "/.cache") if "platelet-" in f] if os.path.exists(home + "/.cache") else []], [[], []])
    v.p.stdin.close()
    check("a clean end", v.p.wait(10), 0)
finally:
    for p in running: p.kill()
    shutil.rmtree(top)
print("all well")
