"""A security key in software, written from the CTAP 2.2 and U2F 1.2 standards and not from Platelet's own
code. It listens on a Unix socket where one packet is one USB report, and it is strict: whatever a real key might
refuse, it refuses.
"""
import hashlib, hmac, os, socket, threading, time
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cbor import dump, load

sha = lambda b: hashlib.sha256(b).digest()


class Status(Exception):
    pass


class Unplugged(Exception):
    pass


def cose(public):
    if isinstance(public, ed25519.Ed25519PublicKey):
        return {1: 1, 3: -8, -1: 6, -2: public.public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)}
    n = public.public_numbers()
    return {1: 2, 3: -7, -1: 1, -2: n.x.to_bytes(32, "big"), -3: n.y.to_bytes(32, "big")}


class PinProtocol:
    def __init__(self, number):
        self.number = number
        self.regenerate()
        self.token = os.urandom(32)

    def regenerate(self):
        self.key = ec.generate_private_key(ec.SECP256R1())

    def public(self):
        return {**cose(self.key.public_key()), 3: -25}

    def shared(self, theirs):
        assert theirs[1] == 2 and theirs[3] == -25 and theirs[-1] == 1 and len(theirs) == 5
        p = ec.EllipticCurvePublicNumbers(int.from_bytes(theirs[-2], "big"), int.from_bytes(theirs[-3], "big"), ec.SECP256R1()).public_key()
        z = self.key.exchange(ec.ECDH(), p)
        if self.number == 1:
            return sha(z), sha(z)
        kdf = lambda info: HKDF(hashes.SHA256(), 32, b"\0" * 32, info).derive(z)
        return kdf(b"CTAP2 HMAC key"), kdf(b"CTAP2 AES key")

    def encrypt(self, shared, text):
        iv = os.urandom(16) if self.number == 2 else b"\0" * 16
        e = Cipher(algorithms.AES(shared[1]), modes.CBC(iv)).encryptor()
        return (iv if self.number == 2 else b"") + e.update(text) + e.finalize()

    def decrypt(self, shared, data):
        iv, data = (data[:16], data[16:]) if self.number == 2 else (b"\0" * 16, data)
        d = Cipher(algorithms.AES(shared[1]), modes.CBC(iv)).decryptor()
        return d.update(data) + d.finalize()

    def verify(self, key, message, proof):
        full = hmac.new(key, message, hashlib.sha256).digest()
        return proof == (full[:16] if self.number == 1 else full)


class SoftKey:
    """`touch` and `finger` are called when the reader is to act, and give True, False (wrong or declined) or None for too late."""

    def __init__(self, two=True, version="FIDO_2_1", protocols=(2, 1), pin=None, uv=None, tokens=True, stays=True, most_ids=8, most_id=128, least=4, report=64,
                 always=False, loose=False, touch=lambda: True, finger=lambda: True, u2f=False, pin_able=True, forget_ids=False):
        self.two, self.version, self.stays, self.most_ids, self.most_id, self.report = two, version, stays, most_ids, most_id, report
        self.pin, self.uv, self.tokens, self.least, self.always, self.loose, self.pin_able = None, uv, tokens, least, always, loose, pin_able
        self.touch, self.finger, self.speaks_u2f, self.forget_ids = touch, finger, u2f or not two, forget_ids
        self.protocols = {n: PinProtocol(n) for n in protocols}
        self.order = protocols
        self.secret, self.aaguid = os.urandom(32), b"Platelet softkey"[:16]
        self.residents, self.tries, self.finger_tries, self.count = [], 8, 3, 0
        self.log, self.permission, self.queue = [], None, []
        self.busy = 0
        self.garble = None
        self.ways = ["nfc", "usb"]
        self.cancelled = threading.Event()
        self.maker = ec.generate_private_key(ec.SECP256R1())
        if pin:
            self.pin = sha(pin.encode())[:16]

    # --- the keys it makes: the id is the private key, sealed for one site

    def wrap(self, site, alg):
        nonce = os.urandom(32)
        raw = hmac.new(self.secret, site + nonce + bytes([-alg]), hashlib.sha256).digest()
        ident = nonce + bytes([-alg]) + hmac.new(self.secret, b"id" + site + nonce + bytes([-alg]), hashlib.sha256).digest()[:31]
        return ident, self.private(raw, alg)

    def private(self, raw, alg):
        return ed25519.Ed25519PrivateKey.from_private_bytes(raw) if alg == -8 else ec.derive_private_key(int.from_bytes(raw, "big") % (2 ** 255) + 1, ec.SECP256R1())

    def unwrap(self, site, ident):
        if len(ident) != 64 or ident[33:] != hmac.new(self.secret, b"id" + site + ident[:33], hashlib.sha256).digest()[:31]:
            return None
        return self.private(hmac.new(self.secret, site + ident[:33], hashlib.sha256).digest(), -ident[32])

    def sign(self, key, data):
        return key.sign(data) if isinstance(key, ed25519.Ed25519PrivateKey) else key.sign(data, ec.ECDSA(hashes.SHA256()))

    def certificate(self):
        import datetime
        name = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, "Softkey " + "x" * 80)])
        day = datetime.datetime(2020, 1, 1)
        return x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(self.maker.public_key()).serial_number(1).not_valid_before(day).not_valid_after(
            day.replace(year=2099)).sign(self.maker, hashes.SHA256()).public_bytes(serialization.Encoding.DER)

    # --- CTAP2

    def wait_touch(self):
        self.alive(2)
        got = self.touch()
        if self.cancelled.is_set():
            raise Status(0x2D)
        if got is None:
            raise Status(0x2F)
        if not got:
            raise Status(0x27)

    def wait_finger(self):
        if self.finger_tries == 0:
            raise Status(0x3C)
        self.alive(2)
        got = self.finger()
        if self.cancelled.is_set():
            raise Status(0x2D)
        if got is None:
            raise Status(0x2F)
        if not got:
            self.finger_tries -= 1
            raise Status(0x3F if self.finger_tries else 0x3C)
        self.finger_tries = 3

    def info(self):
        options = {"rk": self.stays, "up": True}
        if self.uv is not None:
            options["uv"] = self.uv
        if self.pin_able:
            options["clientPin"] = self.pin is not None
        if self.tokens and self.version != "FIDO_2_0":
            options["pinUvAuthToken"] = True
        if self.always:
            options["alwaysUv"] = True
        if self.loose:
            options["makeCredUvNotRqd"] = True
        out = {1: (["U2F_V2"] if self.speaks_u2f else []) + ["FIDO_2_0"] + ([self.version] if self.version != "FIDO_2_0" else []), 2: ["credProtect"], 3: self.aaguid, 4: options, 5: 1200,
               6: list(self.order), 7: self.most_ids, 8: self.most_id, 9: self.ways, 10: [{"alg": -7, "type": "public-key"}, {"alg": -8, "type": "public-key"}]}
        if self.least != 4:
            out[13] = self.least
        return out

    def proven(self, m, at, message, site, permission):
        """Checks pinUvAuthParam; True when the reader is proven by it."""
        if at not in m:
            return False
        if m[at] == b"":
            self.wait_touch()
            raise Status(0x31 if self.pin else 0x35)
        if at + 1 not in m:
            raise Status(0x14)
        p = self.protocols.get(m[at + 1])
        if not p:
            raise Status(0x02)
        if not p.verify(p.token, message, m[at]) or not self.permission:
            raise Status(0x33)
        allowed, held = self.permission
        if not allowed & permission or (held and held != site):
            raise Status(0x33)
        return True

    def make(self, m):
        assert set(m) <= {1, 2, 3, 4, 5, 6, 7, 8, 9} and len(m[1]) == 32
        assert set(m[2]) == {"id", "name"} and set(m[3]) == {"id", "name", "displayName"} and 1 <= len(m[3]["id"]) <= 64
        site, options = m[2]["id"], m.get(7, {})
        uv = self.proven(m, 8, m[1], site, 1)
        alg = next((x["alg"] for x in m[4] if x["type"] == "public-key" and x["alg"] in (-7, -8)), None)
        if alg is None:
            raise Status(0x26)
        if options.get("rk") and not self.stays:
            raise Status(0x2B)
        assert "up" not in options
        if options.get("uv"):
            if not self.uv:
                raise Status(0x2C)
            self.wait_finger()
            uv = True
        if not uv and (self.pin or self.uv) and (options.get("rk") or not self.loose or self.always):
            raise Status(0x36)
        if len(m.get(5, [])) > self.most_ids or any(len(c["id"]) > self.most_id for c in m.get(5, [])):
            raise Status(0x15)
        for c in m.get(5, []):
            assert set(c) == {"id", "type"}
            if self.unwrap(sha(site.encode()), c["id"]):
                self.wait_touch()
                raise Status(0x19)
        self.wait_touch()
        self.permission = None if self.version != "FIDO_2_0" else self.permission
        ident, key = self.wrap(sha(site.encode()), alg)
        if options.get("rk"):
            self.residents = [r for r in self.residents if (r[0], r[2]["id"]) != (site, m[3]["id"])] + [(site, ident, m[3])]
        self.count += 1
        data = sha(site.encode()) + bytes([0x41 | (4 if uv else 0)]) + self.count.to_bytes(4, "big") + self.aaguid + len(ident).to_bytes(2, "big") + ident + dump(cose(key.public_key()))
        return {1: "packed", 2: data, 3: {"alg": -7, "sig": self.sign(self.maker, data + m[1]), "x5c": [self.certificate()]}}

    def get(self, m):
        assert set(m) <= {1, 2, 3, 4, 5, 6, 7} and len(m[2]) == 32
        site, options = m[1], m.get(5, {})
        uv = self.proven(m, 6, m[2], site, 2)
        assert "rk" not in options
        up = options.get("up", True)
        if options.get("uv"):
            if not self.uv:
                raise Status(0x2C)
            self.wait_finger()
            uv = True
        if self.always and up and not uv:
            raise Status(0x36)
        if 3 in m:
            assert m[3], "an empty list must be left out"
            if len(m[3]) > self.most_ids or any(len(c["id"]) > self.most_id for c in m[3]):
                raise Status(0x15)
            fit = [(c["id"], None) for c in m[3] if self.unwrap(sha(site.encode()), c["id"])][:1]
        else:
            fit = [(ident, user) for where, ident, user in reversed(self.residents) if where == site]
        if not fit:
            if up:
                self.wait_touch()
            raise Status(0x2E)
        if up:
            self.wait_touch()
            self.permission = None if self.version != "FIDO_2_0" else self.permission
        self.count += 1

        def one(ident, user):
            data = sha(site.encode()) + bytes([(1 if up else 0) | (4 if uv else 0)]) + self.count.to_bytes(4, "big")
            out = {2: data, 3: self.sign(self.unwrap(sha(site.encode()), ident), data + m[2])}
            if not (self.forget_ids and len(m.get(3, [])) == 1):
                out[1] = {"id": ident, "type": "public-key"}
            if user:
                out[4] = user if uv or len(fit) == 1 else {"id": user["id"]}
                if not uv:
                    out[4] = {"id": user["id"]}
            return out
        self.queue = [one(*f) for f in fit[1:]]
        first = one(*fit[0])
        if len(fit) > 1:
            first[5] = len(fit)
        return first

    def client_pin(self, m):
        p, what = self.protocols.get(m.get(1)), m[2]
        if what == 1:
            return {3: self.tries}
        if what == 7:
            return {5: self.finger_tries}
        if not p:
            raise Status(0x02)
        if what == 2:
            return {1: p.public()}
        shared = p.shared(m[3])
        if what == 3:
            if self.pin:
                raise Status(0x33)
            if not p.verify(shared[0], m[5], m[4]):
                raise Status(0x33)
            plain = p.decrypt(shared, m[5])
            assert len(plain) == 64
            pin = plain.rstrip(b"\0")
            if len(pin.decode()) < self.least or pin == b"0000":
                raise Status(0x37)
            self.pin = sha(pin)[:16]
            return None
        if what in (5, 9):
            assert (what == 9) == (9 in m) == (10 in m)
            if self.tries == 0:
                raise Status(0x32)
            if not self.pin:
                raise Status(0x35)
            self.tries -= 1
            if p.decrypt(shared, m[6]) != self.pin:
                p.regenerate()
                raise Status(0x32 if not self.tries else 0x34 if self.tries % 3 == 2 and self.tries < 6 else 0x31)
            self.tries = 8
            self.permission = (m[9], m[10]) if what == 9 else (3, None)
        elif what == 6:
            assert self.uv and 6 not in m
            self.wait_finger()
            self.permission = (m[9], m[10])
        else:
            raise Status(0x3E)
        p.token = os.urandom(32)
        return {2: p.encrypt(shared, p.token)}

    def cbor(self, message):
        what, body = message[0], load(message[1:]) if len(message) > 1 else None
        self.log.append((what, body))
        try:
            if what == 4:
                return b"\0" + dump(self.info())
            if what == 8:
                if not self.queue:
                    raise Status(0x30)
                return b"\0" + dump(self.queue.pop(0))
            if what == 11:
                if self.version == "FIDO_2_0":
                    raise Status(0x01)
                self.wait_touch()
                return b"\0"
            run = {1: self.make, 2: self.get, 6: self.client_pin}.get(what)
            if not run:
                raise Status(0x01)
            out = run(body)
            return b"\0" + (dump(out) if out is not None else b"")
        except Status as s:
            return bytes([s.args[0]])

    # --- U2F, with the long form of APDUs

    def u2f(self, a):
        assert a[0] == 0 and a[3] == 0 and a[4] == 0
        size = int.from_bytes(a[5:7], "big")
        data = a[7:7 + size]
        assert len(a) == 7 + size + 2 and a[-2:] == b"\0\0"
        self.log.append((a[1], a[2]))
        challenge, site = data[:32], data[32:64]
        if a[1] == 1:
            assert size == 64
            if not self.touch():
                return b"\x69\x85"
            ident, key = self.wrap(site, -7)
            point = key.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
            return b"\x05" + point + bytes([len(ident)]) + ident + self.certificate() + self.sign(self.maker, b"\0" + site + challenge + ident + point) + b"\x90\0"
        if a[1] == 2:
            assert size == 65 + data[64]
            key = self.unwrap(site, data[65:])
            if not key:
                return b"\x6a\x80"
            if a[2] == 7 or not self.touch():
                return b"\x69\x85"
            self.count += 1
            c = self.count.to_bytes(4, "big")
            return b"\x01" + c + self.sign(key, site + b"\x01" + c + challenge) + b"\x90\0"
        return b"\x6d\0"

    # --- CTAPHID

    def alive(self, status):
        if self.now:
            self.send(self.now, 0x3B, bytes([status]))

    def send(self, channel, what, data):
        first, size = self.report - 7, self.report - 5
        packets = [channel + bytes([what | 0x80]) + len(data).to_bytes(2, "big") + data[:first]]
        packets += [channel + bytes([i]) + data[at:at + size] for i, at in enumerate(range(first, len(data), size))]
        for p in packets:
            self.io.send(p.ljust(self.report, b"\0"))

    def handle(self, channel, what, data):
        if what == 0x10 and self.two or what == 0x03 and self.speaks_u2f:
            if self.busy:
                self.busy -= 1
                return self.send(channel, 0x3F, b"\x06")
            self.now = channel
            self.cancelled.clear()
            try:
                self.io.send((b"\x99\x99\x99\x99\x90\x00\x01\x00").ljust(self.report, b"\0"))  # meant for another program
                self.send(channel, 0x3B, b"\x01")
                out = self.cbor(data) if what == 0x10 else self.u2f(data)
                if os.environ.get("SOFTKEY_NOTES"):  # answers to start from, for ctap_fuzz.c
                    open(f"{os.environ['SOFTKEY_NOTES']}/{data[0] if what == 0x10 else 0x40 + data[1]:02x}-{sha(out).hex()[:12]}", "wb").write(out)
                self.send(channel, what, self.garble(out) if self.garble else out)
            except Unplugged:
                self.unplug()
            except AssertionError as e:
                self.log.append(("BROKEN", repr(e)))
                self.send(channel, 0x3F, b"\x7f")
            except OSError:
                pass
            finally:
                self.now = None
            return
        self.send(channel, 0x3F, b"\x01")

    def serve(self, path):
        self.path = path
        self.listener = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.listener.bind(path)
        self.listener.listen(4)
        threading.Thread(target=self.accept, daemon=True).start()
        return self

    def accept(self):
        while True:
            try:
                self.io, _ = self.listener.accept()
            except OSError:
                return
            threading.Thread(target=self.reports, args=(self.io,), daemon=True).start()

    def reports(self, io):
        self.now, parts, channel = None, {}, os.urandom(4)
        while True:
            try:
                p = io.recv(4096)
            except OSError:
                return
            if not p:
                return self.cancelled.set()
            assert len(p) == self.report + 1 and p[0] == 0, "a report is its number and then its bytes"
            p = p[1:]
            who = p[:4]
            if p[4] & 0x80:
                what, size = p[4] & 0x7F, int.from_bytes(p[5:7], "big")
                if what == 0x11:
                    self.cancelled.set()
                    self.log.append(("cancel", None))
                    continue
                if what == 0x06:
                    assert size == 8 and who == b"\xff" * 4
                    self.io = io
                    # An answer to somebody else comes first.
                    self.send(who, 0x06, os.urandom(8) + os.urandom(4) + bytes([2, 1, 0, 0, 5]))
                    self.send(who, 0x06, p[7:15] + channel + bytes([2, 5, 1, 0, (4 if self.two else 0) | (0 if self.speaks_u2f else 8)]))
                    continue
                parts[who] = [what, size, p[7:], 0]
            else:
                m = parts[who]
                assert p[4] == m[3], "packets in order"
                m[3] += 1
                m[2] += p[5:]
            m = parts[who]
            assert who == channel
            if len(m[2]) >= m[1]:
                del parts[who]
                threading.Thread(target=self.handle, args=(who, m[0], m[2][:m[1]]), daemon=True).start()

    def unplug(self):
        self.cancelled.set()
        for s in (self.listener, self.io):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            s.close()
        if os.path.exists(self.path):
            os.unlink(self.path)
