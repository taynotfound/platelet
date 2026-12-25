#!/usr/bin/env python3
"""Runs platelet-key, built with devices_fake.c, against security keys in software (softkey.py). No real key is touched.

usage: key_test.py PLATELET_KEY [WORD]     only the tests with WORD in their name
"""
import base64, os, queue, subprocess, sys, tempfile, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519
from cbor import dump, load, load_some
from softkey import SoftKey, sha

SITE, HASH = "example.com", sha(b"client data")
u64 = lambda b: base64.urlsafe_b64encode(b).decode().rstrip("=")
un64 = lambda s: base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))


class Reader:
    """The program, and what a reader does with it."""

    def __init__(self, place, line, way="usb", **more):
        self.p = subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=dict(os.environ, PLATELET_TEST_KEYS=place, **more))
        self.lines, self.seen = queue.Queue(), []
        threading.Thread(target=lambda: [self.lines.put(l.rstrip("\n")) for l in self.p.stdout] + [self.lines.put(None)], daemon=True).start()
        self.say(line)
        self.say(way)

    def say(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()

    def until(self, *starts, wait=8):
        end = time.time() + wait
        while True:
            try:
                l = self.lines.get(timeout=max(0.01, end - time.time()))
            except queue.Empty:
                raise AssertionError(f"waited for {starts}, saw {[(s or str(s))[:80] for s in self.seen]}")
            self.seen.append(l)
            if l is None or l.startswith(starts):
                return l
            if l.startswith(("fail", "made", "signed", "held", "empty")):
                raise AssertionError(f"waited for {starts}, saw {[(s or str(s))[:80] for s in self.seen]}")

    def stop(self):
        self.p.stdin.close()
        assert self.p.wait(4) == 0


def make(ids=(), proof=1, stay=1, direct=0, user=b"id-1", name="anna", algs="-7 -8 -257", site=SITE):
    return "\t".join(["make " + site, u64(HASH), " ".join(map(u64, ids)), str(proof), u64(user), name, "Anna", "Shop", algs, str(stay), str(direct)])


def get(ids=(), proof=1, site=SITE):
    return "\t".join(["get " + site, u64(HASH), " ".join(map(u64, ids)), str(proof)])


def check_made(line, uv, direct=False, u2f=False):
    ident, data, whole, spki, alg, ways, stays = line[5:].split("\t")
    data, o = un64(data), load(un64(whole))
    assert list(o) == ["fmt", "attStmt", "authData"] and o["authData"] == data
    assert data[:32] == sha(SITE.encode()) and data[32] == (0x45 if uv else 0x41), data[32]
    n = int.from_bytes(data[53:55], "big")
    assert data[55:55 + n] == un64(ident)
    key, end = load_some(data[55 + n:])
    public = serialization.load_der_public_key(un64(spki))
    assert key[3] == int(alg)
    if direct:
        assert o["fmt"] == ("fido-u2f" if u2f else "packed")
        cert = x509.load_der_x509_certificate(o["attStmt"]["x5c"][0]).public_key()
        signed = b"\0" + data[:32] + HASH + un64(ident) + b"\x04" + key[-2] + key[-3] if u2f else data + HASH
        cert.verify(o["attStmt"]["sig"], signed, ec.ECDSA(hashes.SHA256()))
    else:
        assert o["fmt"] == "none" and o["attStmt"] == {} and data[37:53] == b"\0" * 16
    return un64(ident), public, ways, stays


def check_signed(line, public, uv):
    ident, data, sig, user = line[7:].split("\t")
    data = un64(data)
    assert len(data) == 37 and data[:32] == sha(SITE.encode()) and data[32] == (5 if uv else 1), data[32]
    if isinstance(public, ed25519.Ed25519PublicKey):
        public.verify(un64(sig), data + HASH)
    else:
        public.verify(un64(sig), data + HASH, ec.ECDSA(hashes.SHA256()))
    return un64(ident), un64(user)


tests = []
test = lambda f: tests.append(f) or f


def enroll(place, key, file="a.key", **more):
    """Puts one passkey on a key, by the program itself."""
    if not hasattr(key, "path"):
        key.serve(os.path.join(place, file))
    r = Reader(place, make(proof=0 if not key.pin else 1, **more))
    if key.pin and not key.uv:
        r.until("pin ")
        r.say("pin 1234")
    line = r.until("made")
    r.p.stdin.close()
    r.p.wait(4)
    return check_made(line, bool(key.pin or key.uv))


@test
def plain_key(place):
    for number, version in ((1, "FIDO_2_0"), (2, "FIDO_2_1")):
        k = SoftKey(version=version, protocols=(number,))
        ident, public, ways, stays = enroll(place, k)
        assert ways == "nfc,usb" and stays == "1"
        r = Reader(place, get([os.urandom(64), ident]))
        assert r.until("signed") and check_signed(r.seen[-1], public, False)[0] == ident and "touch" in r.seen
        r = Reader(place, get())
        assert check_signed(r.until("signed"), public, False) == (ident, b"id-1")
        r = Reader(place, get(site="other.example"))
        assert r.until("empty")
        r.stop()
        assert not [x for x in k.log if x[0] == "BROKEN"], k.log[-1]
        k.unplug()


@test
def attestation_and_kinds(place):
    k = SoftKey()
    k.serve(place + "/a.key")
    check_made(Reader(place, make(direct=1)).until("made"), False, direct=True)
    ident, public, _, stays = check_made(Reader(place, make(algs="-8 -7", stay=0)).until("made"), False)
    assert isinstance(public, ed25519.Ed25519PublicKey) and stays == "0"
    assert check_signed(Reader(place, get([ident])).until("signed"), public, False) == (ident, b"")
    r = Reader(place, make(algs="-257"))
    assert "cannot make the kind" in r.until("fail")


@test
def excluded(place):
    k = SoftKey(most_ids=3)
    ident, _, _, _ = enroll(place, k)
    assert Reader(place, make([ident])).until("held") == "held"
    # Behind more than the key takes at once, and beside ids that are too long for it.
    others = [os.urandom(64) for _ in range(10)] + [os.urandom(300)]
    n = len(k.log)
    assert Reader(place, make(others + [ident])).until("held") == "held"
    looks = [b for w, b in k.log[n:] if w == 2]
    assert len(looks) == 4 and all(b[5] == {"up": False} and b[2] == b"\0" * 32 for b in looks), len(looks)
    assert Reader(place, make(others)).until("made")
    r = Reader(place, get(others + [ident]))
    assert un64(r.until("signed")[7:].split("\t")[0]) == ident
    k.forget_ids = True
    r = Reader(place, get([ident]))
    assert un64(r.until("signed")[7:].split("\t")[0]) == ident


@test
def pins(place):
    for number, version, tokens in ((1, "FIDO_2_0", False), (1, "FIDO_2_1", True), (2, "FIDO_2_1", True), (2, "FIDO_2_1", False)):
        k = SoftKey(version=version, protocols=(number,), pin="1234", tokens=tokens)
        k.serve(place + "/a.key")
        r = Reader(place, make(proof=2))
        assert r.until("pin") == "pin 8"
        r.say("pin 12")
        assert r.until("pin") == "pin 8 length"
        r.say("pin 9999")
        assert r.until("pin") == "pin 7 wrong"
        r.say("pin 1234")
        ident, public, _, _ = check_made(r.until("made"), True)
        r = Reader(place, get([ident], proof=2))
        assert r.until("pin") == "pin 8"
        r.say("pin 1234")
        check_signed(r.until("signed"), public, True)
        # Not wanted, not asked. Making one asks all the same, because the key insists.
        check_signed(Reader(place, get([ident], proof=0)).until("signed"), public, False)
        r = Reader(place, make(proof=0))
        r.until("pin 8")
        r.stop()
        assert not [x for x in k.log if x[0] == "BROKEN"], k.log
        k.unplug()


@test
def pin_letters(place):
    k = SoftKey(pin="p\u00e4ss w\u00f6rd\\")
    k.serve(place + "/a.key")
    r = Reader(place, make(proof=2))
    r.until("pin")
    r.say("pin pa\u0308ss wo\u0308rd\\\\")
    r.until("made")


@test
def pin_trouble(place):
    k = SoftKey(pin="1234")
    k.serve(place + "/a.key")
    r = Reader(place, make(proof=2))
    for left in (8, 7, 6):
        assert r.until("pin", "fail").startswith(f"pin {left}")
        r.say("pin 0000")
    assert "Unplug" in r.until("fail")
    r.stop()
    k.tries = 0
    assert "blocked" in Reader(place, make(proof=2)).until("fail")


@test
def new_pin(place):
    k = SoftKey(least=6)
    k.serve(place + "/a.key")
    r = Reader(place, make(proof=2))
    assert r.until("newpin") == "newpin 6"
    r.say("newpin 12345")
    assert r.until("newpin") == "newpin 6 length"
    r.say("newpin 123456")
    check_made(r.until("made"), True)
    assert k.pin == sha(b"123456")[:16]
    k.unplug()
    k = SoftKey(pin_able=False)
    k.serve(place + "/a.key")
    assert "cannot check" in Reader(place, make(proof=2)).until("fail")


@test
def fingers(place):
    said = iter([False, True])
    k = SoftKey(uv=True, finger=lambda: next(said, True))
    ident, public, _, _ = enroll(place, k)
    assert k.finger_tries == 3
    r = Reader(place, get([ident], proof=2))
    r.until("finger")
    check_signed(r.until("signed"), public, True)
    # The finger is not known; the PIN is the way out.
    k.finger, k.pin = (lambda: False), sha(b"1234")[:16]
    r = Reader(place, get([ident], proof=2))
    assert r.until("pin") == "pin 8" and "finger again" in r.seen
    r.say("pin 1234")
    check_signed(r.until("signed"), public, True)
    k.unplug()
    k = SoftKey(uv=True, version="FIDO_2_0")
    ident, public, _, _ = enroll(place, k)
    check_signed(Reader(place, get(proof=2)).until("signed"), public, True)


@test
def accounts(place):
    k = SoftKey(pin="1234")
    ids = {}
    for name in ("anna", "b\u202eob", "carl"):
        ident, public, _, _ = enroll(place, k, user=name.encode(), name=name)
        ids[name] = ident, public
    r = Reader(place, get(proof=2))
    r.until("pin")
    r.say("pin 1234")
    names = r.until("accounts").split("\t")[1:]
    assert names == ["carl", "bob", "anna"], names
    r.say("pick 1")
    assert check_signed(r.until("signed"), ids["b\u202eob"][1], True) == (ids["b\u202eob"][0], "b\u202eob".encode())


@test
def several(place):
    here = {}
    hold = threading.Event()

    def touch(name):
        def wait():
            while here.get("who") != name and not hold.is_set():
                if keys[name].cancelled.wait(0.02):
                    return False
            return True
        return wait
    keys = {n: SoftKey(version=v, touch=touch(n), u2f=u, two=t) for n, v, u, t in (("a", "FIDO_2_1", False, True), ("b", "FIDO_2_0", False, True), ("c", "", True, False))}
    for n, k in keys.items():
        k.serve(f"{place}/{n}.key")
    for n in keys:
        here["who"] = None
        for k in keys.values():
            k.log.clear()
        r = Reader(place, make(stay=0))
        assert r.until("choose")
        time.sleep(0.6)
        here["who"] = n
        r.until("made")
        assert r.p.wait(4) == 0
        time.sleep(0.2)
        for m, k in keys.items():
            assert not [x for x in k.log if x[0] == "BROKEN"], (m, k.log)
            if m != n and k.two:
                assert ("cancel", None) in k.log, (n, m, k.log)
    hold.set()


@test
def plugging(place):
    r = Reader(place, make())
    assert r.until("none")
    open(place + "/x.locked", "w").close()
    assert r.until("locked") == "locked 0003:1050:0407"
    os.unlink(place + "/x.locked")
    assert r.until("none")
    k = SoftKey(pin="1234")
    k.serve(place + "/a.key")
    assert r.until("pin 8")
    k.unplug()
    time.sleep(0.9)
    # Nothing is read from a key while a PIN is typed, so its absence shows with the next word to it.
    r.say("pin 1234")
    assert r.until("none")
    k = SoftKey(touch=lambda: k.cancelled.wait(3) and False)
    k.serve(place + "/a.key")
    assert r.until("touch")
    k.unplug()
    assert r.until("none")
    k = SoftKey()
    k.serve(place + "/a.key")
    assert r.until("made")


@test
def calling_off(place):
    k = SoftKey(touch=lambda: k.cancelled.wait(5) and False)
    k.serve(place + "/a.key")
    r = Reader(place, make())
    r.until("touch")
    time.sleep(0.3)
    r.stop()
    time.sleep(0.2)
    assert ("cancel", None) in k.log


@test
def patience(place):
    late = iter([None, None, True])
    k = SoftKey(touch=lambda: next(late))
    k.busy = 2
    k.serve(place + "/a.key")
    assert Reader(place, make()).until("made")
    k.touch = lambda: False
    assert "declined" in Reader(place, make()).until("fail")


@test
def again(place):
    k = SoftKey(touch=lambda: False)
    k.serve(place + "/a.key")
    r = Reader(place, make())
    r.until("fail")
    k.touch = lambda: True
    r.say("again")
    assert r.until("made")


@test
def old_keys(place):
    said = iter([False, False, True])
    k = SoftKey(two=False, touch=lambda: next(said, True))
    k.serve(place + "/a.key")
    ident, public, ways, stays = check_made(Reader(place, make(direct=1)).until("made"), False, direct=True, u2f=True)
    assert (ways, stays) == ("usb", "0")
    assert check_signed(Reader(place, get([os.urandom(20), ident])).until("signed"), public, False) == (ident, b"")
    assert Reader(place, make([ident])).until("held")
    assert Reader(place, get([os.urandom(20)])).until("empty")
    assert Reader(place, get()).until("empty")
    assert "cannot keep" in Reader(place, make(stay=2)).until("fail")
    assert "cannot check" in Reader(place, make(proof=2)).until("fail")


@test
def wide_reports(place):
    k = SoftKey(report=512)
    ident, public, _, _ = enroll(place, k, file="wide.key")
    check_signed(Reader(place, get([ident])).until("signed"), public, False)


@test
def lies(place):
    """A key that answers for another site, without a touch, or with other data than it signed for."""
    k = SoftKey()
    ident, _, _, _ = enroll(place, k)

    def other_site(b):
        return b.replace(sha(SITE.encode()), sha(b"evil.example"))

    def no_touch(b):
        return b.replace(sha(SITE.encode()) + b"\x41", sha(SITE.encode()) + b"\x40").replace(sha(SITE.encode()) + b"\x01", sha(SITE.encode()) + b"\x00")
    for lie in (other_site, no_touch, lambda b: b[:len(b) // 2], lambda b: b"", lambda b: b + b"\0", lambda b: b"\0" + b"\x9b" + b"\xff" * 8, lambda b: b"\0" + b"\x81" * 3000 + b"\0"):
        k.garble = lambda b, lie=lie: lie(b) if len(b) > 200 or lie(b"x") != b"x" else b
        for line in (make(), get([ident]), get()):
            r = Reader(place, line)
            assert "makes no sense" in r.until("fail"), r.seen
            r.p.stdin.close()
            r.p.wait(4)


if __name__ == "__main__":
    for t in tests:
        if len(sys.argv) > 2 and sys.argv[2] not in t.__name__:
            continue
        with tempfile.TemporaryDirectory() as place:
            t(place)
            print("ok", t.__name__.replace("_", " "), flush=True)
