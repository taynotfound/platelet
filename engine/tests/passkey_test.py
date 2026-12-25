#!/usr/bin/env python3
"""Runs the passkeys of platelet-vault against the pretend Bitwarden server of vault_test.py. Everything
a site would check is checked with Python's `cryptography` package, which shares no code with Platelet.

usage: passkey_test.py PLATELET_VAULT
"""
import base64, copy, hashlib, json, os, sys, tempfile, threading, time, urllib.parse, uuid
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

# The other test's server, seals and account; what follows them there are its own checks.
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "vault_test.py")).read().split("\nserver = ")[0])

SITE, HOST, SECRET = "example.com", "login.example.com", PASSWORD.replace("\\", "\\\\")
u64 = lambda b: base64.urlsafe_b64encode(b).decode().rstrip("=")
un64 = lambda s: base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))


class Keeper(Server):
    """Keeps what it is given, as the real server does, and lets sign-ins run out."""

    def do_POST(self):
        a = self.server.account
        if self.path == "/identity/connect/token" and a.get("short"):
            body = dict(urllib.parse.parse_qsl(self.rfile.read(int(self.headers["Content-Length"])).decode()))
            if body["grant_type"] == "refresh_token":
                a["renewed"] = body
                return self.answer(200, {"access_token": "T", "refresh_token": "R2", "expires_in": 3600})
            return self.answer(200, {"access_token": "OLD", "refresh_token": "R1", "expires_in": 0, "Key": a["key"]})
        super().do_POST()

    def do_GET(self):
        a = self.server.account
        a.setdefault("asked", []).append(self.path)
        if self.path == "/api/accounts/revision-date":
            return self.answer(200, a.get("revision", 1000))
        if self.path.startswith("/api/ciphers/"):
            return self.answer(200, self.shown(a["items"][self.path[13:]]))
        if a.get("short"):
            return self.answer(200, a["sync"])
        super().do_GET()

    def shown(self, kept):
        """An item as the server's CipherResponseModel gives it: what it keeps in `Data` is there as text, and once
        more as fields. An older server gives those fields twice instead."""
        a, data = self.server.account, json.loads(kept["Data"])
        small = lambda x: {k[0].lower() + k[1:]: small(v) for k, v in x.items()} if isinstance(x, dict) else [small(v) for v in x] if isinstance(x, list) else x
        login = {k: v for k, v in small(data).items() if k not in ("name", "notes", "fields", "passwordHistory")}
        same = {"name": data["Name"], "notes": data.get("Notes"), "fields": small(data.get("Fields")), "login": login}
        out = {"object": "cipher", "type": 1, "organizationId": None, "organizationUseTotp": False, "edit": True, "viewPassword": True, "permissions": {"delete": True}, "deletedDate": None,
               "creationDate": "2024-01-01T00:00:00Z", **{k: kept[k] for k in ("id", "folderId", "favorite", "reprompt", "key", "revisionDate", "archivedDate")}, **same,
               "attachments": [{"id": "att", "fileName": "2.sealed"}] if kept["Attachments"] else None, "comesNext": {"unheard": ["of", 1.5]}}
        return {**out, "data": {**login, **same}} if a.get("older") else {**out, "data": kept["Data"]}

    def do_PUT(self):
        """Takes an item as CipherRequestModel and SaveDetailsAsync do."""
        a, body = self.server.account, json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        kept = a["items"][self.path[13:]]
        a["puts"] = a.get("puts", 0) + 1
        if a.pop("race", False):
            kept["revisionDate"] = "2026-06-06T06:06:06.123Z"
        # A list where the model has a dictionary, an object where it has text.
        if a.get("closed") or isinstance(body.get("attachments"), list) or not isinstance(body.get("data", ""), str):
            return self.answer(400, {"message": "The model state is invalid."})
        if body["lastKnownRevisionDate"] != kept["revisionDate"]:
            return self.answer(400, {"message": "The cipher you are updating is out of date."})
        big = lambda x: {k[0].upper() + k[1:]: big(v) for k, v in x.items()} if isinstance(x, dict) else [big(v) for v in x] if isinstance(x, list) else x
        data = body.get("data") or json.dumps({"Name": body["name"], "Notes": body["notes"], "Fields": big(body["fields"]), **big(body["login"])})
        kept.update({k: body[k] for k in ("folderId", "favorite", "reprompt", "key", "archivedDate")}, Data=data, revisionDate=f"2026-07-07T07:07:{a['puts']:02}Z")
        self.answer(200, self.shown(kept))


def passkey(key, with_key, ident, site=SITE, user="anna", counter="0", findable="true", curve="P-256"):
    der = key.private_bytes(serialization.Encoding.DER, serialization.PrivateFormat.PKCS8, serialization.NoEncryption())
    plain = {"credentialId": ident, "keyType": "public-key", "keyAlgorithm": "ECDSA", "keyCurve": curve, "keyValue": u64(der), "rpId": site,
             "rpName": "Shop", "counter": counter, "userHandle": u64(b"handle-" + user.encode()), "userName": user, "userDisplayName": user.title(), "discoverable": findable}
    return {**{k: seal(x, with_key) for k, x in plain.items()}, "creationDate": "2026-01-02T03:04:05.000Z"}


def item(name, with_key, *keys, **more):
    return {"type": 1, "name": seal(name, with_key), "login": {"username": seal("anna", with_key), "password": None, "uris": [], "fido2Credentials": list(keys)}, **more}


class Keys(Vault):
    def ask(self, verb, *parts):
        line, got = self.say(verb + " " + "\t".join(parts)), []
        while line != "end":
            got.append(line)
            line = self.p.stdout.readline().rstrip("\n")
        return got

    def make(self, listed="", need="0", password="", user="anna", site=SITE):
        return self.ask("passkey-new", site, HOST, u64(b"\0" * 32), listed, u64(b"id-1"), user, "Anna \\\\ B", "The shop", "1", need, password)


def read_auth(data, site, flags):
    """Takes authenticator data apart by hand, as the standard draws it."""
    assert data[:32] == hashlib.sha256(site.encode()).digest() and data[32] == flags and data[33:37] == b"\0" * 4, data.hex()
    return data[37:]


def verify(public, got, client_hash, site, flags):
    ident, data, sig, handle = got[len("signed "):].split("\t")
    assert read_auth(un64(data), site, flags) == b""
    public.verify(un64(sig), un64(data) + client_hash, ec.ECDSA(hashes.SHA256()))
    return un64(ident), un64(handle)


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Keeper)
threading.Thread(target=server.serve_forever, daemon=True).start()
port = server.server_port
with tempfile.TemporaryDirectory() as home:
    server.account = a = account(None)
    user, own = a["user"], os.urandom(64)
    pair = [ec.generate_private_key(ec.SECP256R1()) for _ in range(3)]
    first = uuid.uuid4()
    a["sync"]["ciphers"] += [
        item("Shop", user, passkey(pair[0], user, str(first))),
        item("Own key", own, passkey(pair[1], own, "b64." + u64(b"\xff" * 40), user="b\tb", findable="false"), key=seal(own, user), reprompt=1),
        item("Other curve", user, passkey(pair[2], user, str(uuid.uuid4()), curve="P-384")),
        item("Other site", user, passkey(pair[2], user, str(uuid.uuid4()), site="example.org")),
        item("Trashed", user, passkey(pair[2], user, str(uuid.uuid4())), deletedDate="2026-01-01")]
    v = Keys(home)
    check("nothing before the vault is open", v.ask("passkeys", SITE, ""), [])
    check("nothing is made before the vault is open", v.make(), ["error The vault is locked."])
    check("sign in", v.login(port), "open 11")
    check("keys of a site", v.ask("passkeys", SITE, ""), [f"passkey {u64(first.bytes)}\tanna\tAnna\tShop\t0"])
    check("keys a site names", v.ask("passkeys", SITE, "AAAA " + u64(b"\xff" * 40)), [f"passkey {u64(b'%c' % 255 * 40)}\tb\\tb\tB\\tB\tOwn key\t1"])
    check("no keys for another site", v.ask("passkeys", "login.example.com", ""), [])

    digest = hashlib.sha256(b"client data").digest()
    got = v.ask("passkey-use", SITE, u64(digest), u64(first.bytes), "0", "")
    check("a key made by Bitwarden signs", verify(pair[0].public_key(), got[0], digest, SITE, 0x19), (first.bytes, b"handle-anna"))
    check("a proof is not made up", v.ask("passkey-use", SITE, u64(digest), u64(first.bytes), "1", ""), ["wrong"])
    check("nor taken for a wrong password", v.ask("passkey-use", SITE, u64(digest), u64(first.bytes), "0", "guess"), ["wrong"])
    got = v.ask("passkey-use", SITE, u64(digest), u64(first.bytes), "1", SECRET)
    check("the master password is proof", verify(pair[0].public_key(), got[0], digest, SITE, 0x1D)[0], first.bytes)
    check("an item that asks for the password", v.ask("passkey-use", SITE, u64(digest), u64(b"\xff" * 40), "0", ""), ["wrong"])
    got = v.ask("passkey-use", SITE, u64(digest), u64(b"\xff" * 40), "0", SECRET)
    check("and gets it", verify(pair[1].public_key(), got[0], digest, SITE, 0x1D), (b"\xff" * 40, b"handle-b\tb"))
    check("a key is held to its site", v.ask("passkey-use", "example.org", u64(digest), u64(first.bytes), "0", ""), ["error This passkey is no longer in the vault."])
    check("only a hash is signed", v.ask("passkey-use", SITE, u64(b"short"), u64(first.bytes), "0", ""), ["error This passkey is damaged and cannot sign."])

    check("a key that is here already", v.make(listed="AAAA " + u64(first.bytes)), ["held"])
    check("nothing was sent for it", "kept" in a, False)
    check("wrong password for a new one", v.make(need="1", password="no"), ["wrong"])
    ident, data, spki = v.make(user="änna\\tx")[0][len("made "):].split("\t")
    rest = read_auth(un64(data), SITE, 0x59)
    public = serialization.load_der_public_key(un64(spki))
    n = public.public_numbers()
    cose = bytes.fromhex("a5010203262001215820") + n.x.to_bytes(32, "big") + bytes.fromhex("225820") + n.y.to_bytes(32, "big")
    check("what a site is told", rest, b"\0" * 16 + b"\0\x10" + un64(ident) + cose)
    c = a["kept"]
    key = c["login"]["fido2Credentials"][0]
    born = key.pop("creationDate")
    plain = {k: unseal(x, user) for k, x in key.items()}
    kept = serialization.load_der_private_key(un64(plain.pop("keyValue")), None)
    check("the kept key is the one", kept.public_key().public_numbers(), n)
    check("Bitwarden's fields", plain, {"credentialId": str(uuid.UUID(bytes=un64(ident))), "keyType": "public-key", "keyAlgorithm": "ECDSA", "keyCurve": "P-256", "rpId": SITE,
          "rpName": "The shop", "counter": "0", "userHandle": u64(b"id-1"), "userName": "änna\tx", "userDisplayName": "Anna \\ B", "discoverable": "true"})
    check("the login around it", (c["type"], unseal(c["name"], user), unseal(c["login"]["username"], user), unseal(c["login"]["uris"][0]["uri"], user), "id" in c),
          (1, SITE, "änna\tx", "https://" + HOST, False))
    check("its date", (len(born), born[-1]), (24, "Z"))
    check("nothing in the clear", any(w in json.dumps(c) for w in ("example", "nna", "shop")), False)
    got = v.ask("passkey-use", SITE, u64(digest), ident, "0", "")
    check("it signs at once", verify(public, got[0], digest, SITE, 0x19)[1], b"id-1")
    # The next sign-in reads back what was sent.
    a["sync"]["ciphers"].append({**c, "login": {**c["login"], "fido2Credentials": [{**key, "creationDate": born}]}})
    w = Keys(home)
    check("another sign-in", w.login(port), "open 12")
    got = w.ask("passkey-use", SITE, u64(digest), ident, "0", "")
    check("reads it back", verify(public, got[0], digest, SITE, 0x19)[1], b"id-1")

    # A key made elsewhere that counts its uses. Everything around the count has to stay as it is.
    counted, own = uuid.uuid4(), os.urandom(64)
    big = lambda x: {k[0].upper() + k[1:]: big(v) for k, v in x.items()} if isinstance(x, dict) else [big(v) for v in x] if isinstance(x, list) else x
    two = [passkey(pair[1], own, str(uuid.uuid4()), site="other.example", counter="9"), passkey(pair[2], own, str(counted), site="count.example", counter="4")]
    data = {"Name": seal("Counts", own), "Notes": seal("n\u00f6tes", own), "Fields": [{"Type": 1, "Name": seal("f", own), "Value": seal("v", own), "LinkedId": None}],
            "PasswordHistory": [{"Password": seal("old", own), "LastUsedDate": "2020-01-01T00:00:00Z"}], "Uris": [{"Uri": seal("https://count.example", own), "UriChecksum": seal("c", own), "Match": 3}],
            "Username": seal("anna", own), "Password": seal("p", own), "PasswordRevisionDate": "2021-01-01T00:00:00Z", "Totp": seal("t", own), "AutofillOnPageLoad": True,
            "Fido2Credentials": big(two), "FromTheFuture": {"kept": [1, 2.5, None, "\u2028"]}}
    where = str(uuid.uuid4())
    a["items"] = {where: {"id": where, "Data": json.dumps(data), "folderId": str(uuid.uuid4()), "favorite": True, "reprompt": 0, "key": seal(own, user), "revisionDate": "2026-02-02T02:02:02.123Z", "archivedDate": "2026-01-01T00:00:00Z", "Attachments": True}}
    kept = a["items"][where]
    a["sync"]["ciphers"].append(item("Counts", own, two[1], id=where, key=seal(own, user)))
    before = copy.deepcopy(kept)

    def without_counts(k):
        k = copy.deepcopy(k)
        d = json.loads(k.pop("Data"))
        counts = [int(unseal(c.pop("Counter"), own)) for c in d["Fido2Credentials"]]
        k.pop("revisionDate")
        return counts, d, k

    def use(v):
        got = v.ask("passkey-use", "count.example", u64(digest), u64(counted.bytes), "0", "")[0]
        if not got.startswith("signed "):
            return got
        ident, data, sig, _ = got[7:].split("\t")
        pair[2].public_key().verify(un64(sig), un64(data) + digest, ec.ECDSA(hashes.SHA256()))
        return int.from_bytes(un64(data)[33:37], "big")
    y = Keys(home)
    check("sign in", y.login(port), "open 13")
    check("a key that counts is offered", len(y.ask("passkeys", "count.example", "")), 1)
    check("and counts on", (use(y), use(y)), (5, 6))
    check("only its count has changed", without_counts(kept), ([9, 6], *without_counts(before)[1:]))
    a["race"] = True
    check("somebody else was faster", (use(y), without_counts(kept)[0], a["puts"]), (7, [9, 7], 4))
    a["closed"] = True
    check("no new count, no signature", (use(y)[:5], without_counts(kept)[0]), ("error", [9, 7]))
    a["closed"] = False
    d = json.loads(kept["Data"])
    d["Fido2Credentials"][1]["Counter"] = seal("20", own)
    kept["Data"] = json.dumps(d)
    check("used on another device in between", use(y), 21)
    kept["Data"] = json.dumps({k: x for k, x in json.loads(kept["Data"]).items() if k not in ("FromTheFuture", "PasswordHistory")})
    before, a["older"] = copy.deepcopy(kept), True
    check("a server that gives no text", (use(y), without_counts(kept)), (22, ([9, 22], *without_counts(before)[1:])))

    # A passkey made on another device shows up without locking the vault, once the last look is half a minute old.
    new = uuid.uuid4()
    a["sync"]["ciphers"].append(item("Phone", user, passkey(pair[0], user, str(new), site="new.example")))
    a["revision"], a["sync"]["profile"]["key"] = 2000, a["key"]
    a["asked"].clear()
    check("not asked at once again", (y.ask("passkeys", "new.example", ""), a["asked"]), ([], []))
    time.sleep(31)
    check("made on a phone", y.ask("passkeys", "new.example", ""), [f"passkey {u64(new.bytes)}\tanna\tAnna\tPhone\t0"])
    check("by one question and one fetch", a["asked"], ["/api/accounts/revision-date", "/api/sync?excludeDomains=true"])
    check("logins are still there", len(y.find("login.example.com")) > 0, True)
    a["short"] = True
    x = Keys(home)
    check("a sign-in that runs out", x.login(port), "open 14")
    check("is renewed to save", x.make()[0][:5], "made ")
    check("in Bitwarden's way", a["renewed"], {"grant_type": "refresh_token", "client_id": "cli", "refresh_token": "R1"})
    check("bad request", v.ask("passkeys", "one"), ["error bad request"])
