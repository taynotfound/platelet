"""A phone with passkeys and the server between it and a computer, in software, after part 11.5 of CTAP 2.2 (hybrid
transports) and the Noise specification. Written apart from hybrid.c on purpose: a mistake there does not cancel out."""
import base64, ctypes, ctypes.util, hashlib, hmac, os, socket, struct, threading, time
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cbor import dump, load

P256 = ec.SECP256R1()
raw = lambda k: k.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)


def scan(cells, width):
    """Reads a drawn code the way a camera does."""
    # Four cells of white around it, and four dots a cell.
    side = (width + 8) * 4
    dots = bytearray(b"\xff" * side * side)
    for i, c in enumerate(cells):
        if c == "1":
            for y in range(4):
                at = ((i // width + 4) * 4 + y) * side + (i % width + 4) * 4
                dots[at:at + 4] = b"\0" * 4
    return look(dots, side, side)


def look(dots, width, height):
    """Finds a code in a grey picture, with the zbar library. None without it."""
    try:
        z = ctypes.CDLL(ctypes.util.find_library("zbar") or "libzbar.so.0")
    except OSError:
        return None
    for f in ("zbar_image_scanner_create", "zbar_image_create", "zbar_image_first_symbol", "zbar_symbol_get_data"):
        getattr(z, f).restype = ctypes.c_void_p
    reader, image, data = ctypes.c_void_p(z.zbar_image_scanner_create()), ctypes.c_void_p(z.zbar_image_create()), ctypes.create_string_buffer(bytes(dots), len(dots))
    z.zbar_image_set_format(image, ctypes.c_ulong(int.from_bytes(b"Y800", "little")))
    z.zbar_image_set_size(image, width, height)
    z.zbar_image_set_data(image, data, ctypes.c_ulong(len(dots)), None)
    if z.zbar_scan_image(reader, image) < 1:
        return ""
    return ctypes.string_at(z.zbar_symbol_get_data(ctypes.c_void_p(z.zbar_image_first_symbol(image)))).decode()


def bytes_of(digits):
    out, width = b"", {17: 7, 15: 6, 13: 5, 10: 4, 8: 3, 5: 2, 3: 1}
    while digits:
        part, digits = digits[:17], digits[17:]
        out += int(part).to_bytes(width[len(part)], "little")
    return out


def hkdf(secret, salt, info, n):
    prk, out, t = hmac.digest(salt or b"\0" * 32, secret, "sha256"), b"", b""
    while len(out) < n:
        t = hmac.digest(prk, t + info + bytes([len(out) // 32 + 1]), "sha256")
        out += t
    return out[:n]


class Noise:
    """The side of the phone in Noise_KNpsk0_P256_AESGCM_SHA256."""

    def __init__(self, theirs, psk):
        self.h = self.ck = b"Noise_KNpsk0_P256_AESGCM_SHA256".ljust(32, b"\0")
        self.theirs = ec.EllipticCurvePublicKey.from_encoded_point(P256, theirs)
        self.mix_hash(b"\1")
        self.mix_hash(self.theirs.public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint))
        self.ck, t, self.k = self.three(psk)
        self.mix_hash(t)

    def three(self, x):
        t = hkdf(x, self.ck, b"", 96)
        return t[:32], t[32:64], t[64:]

    def mix_hash(self, d):
        self.h = hashlib.sha256(self.h + d).digest()

    def mix_key(self, d):
        t = hkdf(d, self.ck, b"", 64)
        self.ck, self.k = t[:32], t[32:]

    def answer(self, hello):
        e, sealed = hello[:65], hello[65:]
        self.mix_hash(e)
        self.mix_key(e)
        assert AESGCM(self.k).decrypt(b"\0" * 12, sealed, self.h) == b""
        self.mix_hash(sealed)
        own, point = ec.generate_private_key(P256), ec.EllipticCurvePublicKey.from_encoded_point(P256, e)
        self.mix_hash(raw(own))
        self.mix_key(raw(own))
        self.mix_key(own.exchange(ec.ECDH(), point))
        self.mix_key(own.exchange(ec.ECDH(), self.theirs))
        back = AESGCM(self.k).encrypt(b"\0" * 12, b"", self.h)
        t = hkdf(b"", self.ck, b"", 64)
        # The first is what the computer writes with, the second what it reads with.
        return raw(own) + back, t[:32], t[32:]


class Socket:
    """A WebSocket (RFC 6455) from the side of the server."""

    def __init__(self, s, protocol="fido.cable"):
        self.s, self.buffer, head = s, b"", b""
        while b"\r\n\r\n" not in head:
            head += s.recv(1)
        lines = head.decode().split("\r\n")
        self.path, self.head = lines[0].split(" ")[1], {k.lower(): v for k, v in (l.split(": ", 1) for l in lines[1:] if l)}
        key = base64.b64encode(hashlib.sha1(self.head["sec-websocket-key"].encode() + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest()).decode()
        name = f"Sec-WebSocket-Protocol: {protocol}\r\n" if protocol else ""
        s.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {key}\r\n{name}X-caBLE-Routing-ID: 000000\r\n\r\n".encode())

    def exactly(self, n):
        out = b""
        while len(out) < n:
            got = self.s.recv(n - len(out))
            if not got:
                raise EOFError
            out += got
        return out

    def read(self):
        whole = b""
        while True:
            a, b = self.exactly(2)
            n = b & 127
            if n > 125:
                n = int.from_bytes(self.exactly(2 if n == 126 else 8), "big")
            mask, data = self.exactly(4), self.exactly(n)
            whole += bytes(c ^ mask[i % 4] for i, c in enumerate(data))
            if a & 15 == 8:
                raise EOFError
            if a & 128:
                return whole

    def write(self, d, kind=2):
        n = len(d)
        self.s.sendall(bytes([128 | kind]) + (bytes([n]) if n < 126 else b"\x7e" + n.to_bytes(2, "big") if n < 65536 else b"\x7f" + n.to_bytes(8, "big")) + d)


class SoftPhone:
    """`key` is a SoftKey: what a phone does with a CTAP message is what a key does. `domain` is the number of its server."""

    def __init__(self, key, domain=0, filled=0, twist=None, protocol="fido.cable", server=None):
        self.key, self.domain, self.filled, self.twist, self.protocol = key, domain, filled, twist or {}, protocol
        self.seen, self.error, self.ended = [], None, threading.Event()
        self.server = server or socket.create_server(("127.0.0.1", 0))
        self.port = self.server.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def read_code(self, text):
        assert text.startswith("FIDO:/")
        self.code = load(bytes_of(text[6:]))
        self.secret = self.code[1]

    def advert(self):
        """What it sends out by Bluetooth."""
        self.eid = b"\0" + os.urandom(10) + b"\xab\xcd\xef" + struct.pack("<H", self.domain)
        self.eid = self.twist.get("eid", self.eid)
        keys = hkdf(self.secret, b"", b"\1\0\0\0", 64)
        c = Cipher(algorithms.AES(keys[:32]), modes.ECB()).encryptor()
        sealed = c.update(self.eid) + c.finalize()
        return sealed + hmac.digest(keys[32:], sealed, "sha256")[:4]

    def send_air(self, place, d):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        s.sendto(d, os.path.join(place, "air"))
        s.close()

    def seal(self, d):
        n = -(len(d) + 1) % 32
        d += b"\0" * n + bytes([n])
        self.wrote += 1
        return AESGCM(self.to).encrypt(b"\0" * 8 + (self.wrote - 1).to_bytes(4, "big"), d, None)

    def open(self, d):
        d = AESGCM(self.of).decrypt(b"\0" * 8 + self.had.to_bytes(4, "big"), d, None)
        assert len(d) % 32 == 0
        self.had += 1
        return d[:-1 - d[-1]]

    def info(self):
        i = dump({1: self.key.cbor(b"\4")[1:]})
        if self.filled == 2:
            n = -(len(i) + 2) % 512
            return i + b"\0" * n + n.to_bytes(2, "little")
        if self.filled == 1:
            n = -(len(i) + 1) % 256
            return i + b"\0" * n + bytes([n])
        return i

    def serve(self):
        while True:
            try:
                c, _ = self.server.accept()
            except OSError:
                return
            try:
                self.one(c)
            except EOFError:
                self.seen.append("closed")
            except Exception as e:
                self.error = e
            finally:
                c.close()
                self.ended.set()

    def one(self, c):
        w = Socket(c, self.protocol)
        self.path, self.head = w.path, w.head
        hello = w.read()
        noise = Noise(self.code[0], hkdf(self.secret, self.eid, b"\3\0\0\0", 32))
        back, self.of, self.to = noise.answer(hello)
        self.wrote = self.had = 0
        t = self.twist
        w.write(t["answer"](back) if "answer" in t else back)
        w.write(t["info"](self) if "info" in t else self.seal(self.info()))
        while True:
            m = self.open(w.read())
            self.seen.append(m[0])
            if m[0] == 0:
                return
            assert m[0] == 1, m
            if "news" in t:
                # A phone may offer to be remembered, at any time.
                w.write(self.seal(b"\2" + dump({1: {1: b"x" * 200}})))
            if t.get("leaves"):
                return
            if "wait" in t:
                time.sleep(t["wait"])
            out = b"\1" + self.key.cbor(m[1:])
            w.write(t["out"](self, out) if "out" in t else self.seal(out))

    def stop(self):
        # Closing alone does not end an `accept` that waits.
        self.server.shutdown(socket.SHUT_RDWR)
        self.server.close()
