#!/usr/bin/env python3
"""Lets real pages in the full engine use a security key in software. Needs a display, DISPLAY or a virtual
one, and an engine whose platelet-key was built with KEY_DEVICES=tests/keys/devices_fake.c.

usage: page_test.py ENGINE_FOLDER [WORD]
With PLATELET_MEDIA, the folder of the engine for calls, the pages run in that one, and the full engine asks the key.
"""
import base64, hashlib, html, json, os, socket, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cbor import load
from engine import Engine, Site
from softkey import SoftKey, sha
from softphone import SoftPhone, scan

u64 = lambda b: base64.urlsafe_b64encode(b).decode().rstrip("=")
un64 = lambda s: base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))

# A page that does what it is told in its address, on a click or at once, and posts what became of it.
SCRIPT = """<!doctype html><title>t</title><style>html{height:100%}</style><body>page<script>
const o = JSON.parse(decodeURIComponent(location.hash.slice(1) || "%7B%7D"));
const say = x => fetch("/said", { method: "POST", body: JSON.stringify(x) });
const bytes = s => Uint8Array.from(s, c => c.charCodeAt(0));
const run = async () => {
    try {
        const P = PublicKeyCredential;
        const a = o.make ? { publicKey: { challenge: bytes("make me"), rp: { name: "Shop", id: o.site }, user: { id: bytes(o.user || "id-1"), name: o.user || "anna", displayName: "Anna" }, pubKeyCredParams: (o.algs || [-7]).map(alg => ({ alg, type: "public-key" })), ...o.more } }
            : { publicKey: { challenge: bytes("let me in"), rpId: o.site, ...o.more } };
        for (const l of ["allowCredentials", "excludeCredentials"]) if (a.publicKey[l]) a.publicKey[l] = P.parseRequestOptionsFromJSON({ challenge: "AA", allowCredentials: a.publicKey[l] }).allowCredentials;
        if (o.abort) a.signal = AbortSignal.timeout(o.abort);
        const c = await navigator.credentials[o.make ? "create" : "get"](a);
        say({ ...c.toJSON(), rk: c.getClientExtensionResults().credProps?.rk, algorithm: c.response.getPublicKeyAlgorithm?.() });
    } catch (e) { say({ error: e.name, why: e.message }); }
};
if (o.now) run(); else addEventListener("pointerup", run);
</script>"""


GET, CREATE = "publickey-credentials-get", "publickey-credentials-create"


def address(server, host="localhost", path="/", **o):
    import urllib.parse
    return f"http://{host}:{server.server_port}{path}#{urllib.parse.quote(json.dumps(o))}"


def make_one(d):
    d.ask(make=1)
    d.say("way", "usb")
    d.key("made")
    return check_made(d.site.next(), d.origin)


def client(got, kind, challenge, origin, **more):
    c = json.loads(un64(got["response"]["clientDataJSON"]))
    assert c == {"type": "webauthn." + kind, "challenge": u64(challenge), "origin": origin, "crossOrigin": False, **more}, c
    return sha(un64(got["response"]["clientDataJSON"]))


def check_made(got, origin, rp="localhost", direct=False, challenge=b"make me", **more):
    assert "error" not in got, got
    h, r = client(got, "create", challenge, origin, **more), got["response"]
    whole, data = load(un64(r["attestationObject"])), un64(r["authenticatorData"])
    assert whole["authData"] == data and data[:32] == sha(rp.encode()) and got["authenticatorAttachment"] == "cross-platform"
    assert whole["fmt"] == ("packed" if direct else "none")
    if direct:
        x509.load_der_x509_certificate(whole["attStmt"]["x5c"][0]).public_key().verify(whole["attStmt"]["sig"], data + h, ec.ECDSA(hashes.SHA256()))
    return un64(got["rawId"]), serialization.load_der_public_key(un64(r["publicKey"])), data[32]


def check_signed(got, public, origin, rp="localhost", challenge=b"let me in", **more):
    assert "error" not in got, got
    h, data = client(got, "get", challenge, origin, **more), un64(got["response"]["authenticatorData"])
    assert data[:32] == sha(rp.encode())
    public.verify(un64(got["response"]["signature"]), data + h, ec.ECDSA(hashes.SHA256()))
    return un64(got["rawId"]), data[32]


class Desk:
    """What a test has at hand: the engine, a site, and a folder where keys are plugged in."""

    def __init__(self, place):
        self.place, self.keys = place, place + "/keys"
        os.mkdir(self.keys)
        self.site = Site({"/": SCRIPT})
        self.origin = f"http://localhost:{self.site.server_port}"
        self.tunnel = socket.create_server(("127.0.0.1", 0))
        os.environ["PLATELET_TEST_TUNNEL"] = f"ws://127.0.0.1:{self.tunnel.getsockname()[1]}"
        self.full = Engine(sys.argv[1] + "/run.sh", place, self.keys)
        self.e = Engine(sys.argv[1] + "/media/run.sh", place, self.keys) if CALLS else self.full

    def ask(self, **o):
        """Has the page ask, and gives the fields of the request as the browser gets it."""
        self.e.load("about:blank")
        self.e.load(address(self.site, **o))
        # A page that is not drawn yet does not take the click.
        self.e.pause(0.7 if CALLS else 0.3)
        self.e.click()
        return self.card()

    def card(self):
        p = ["", ""]
        while p[1] not in ("new", "get", "quiet"):
            p = self.e.until("passkey 1 ").split("\t")
        self.seq = p[0].split()[2]
        return p[1:]

    def say(self, verb, text):
        # The browser goes between the engines like this.
        if CALLS and verb == "way" and text:
            self.e.say(f"passkey-way {self.seq}\t{text}")
            self.full.say(self.e.until(f"passkey 1 {self.seq}\tlend\t").replace("passkey 1 ", "passkey-lend ", 1).replace("\tlend\t", "\t", 1))
        (self.full if verb in ("way", "key") else self.e).say(f"passkey-{verb} {self.seq}\t{text}")

    def gone(self):
        self.e.until(f"passkey 1 {self.seq}\tgone")
        if CALLS:
            self.full.say(f"passkey-way {self.seq}\t")

    def key(self, word):
        """The next word of the key, however many others come before it."""
        line = self.full.until(f"passkey {0 if CALLS else 1} {self.seq}\tkey\t{word}")
        said = line.split("\t", 2)[2]
        if CALLS and said.startswith(("made ", "signed ", "held")):
            self.e.say(f"passkey-key {self.seq}\t{said}")
        return said


CALLS = "PLATELET_MEDIA" in os.environ
tests = []
test = lambda f: tests.append(f) or f


@test
def a_phone(d):
    k = SoftKey(uv=True, pin_able=False, tokens=False)
    k.now, k.ways = None, ["internal", "hybrid"]
    p = SoftPhone(k, server=d.tunnel)

    def through():
        d.say("way", "phone")
        _, width, cells = d.key("qr ").split(" ")
        p.read_code(scan(cells, int(width)))
        p.send_air(d.keys, p.advert())
        d.key("near cable.ua5v.com")
    d.ask(make=1, more={"authenticatorSelection": {"residentKey": "preferred"}})
    # Asked for twice, the second code counts.
    d.say("way", "phone")
    d.key("qr ")
    through()
    d.key("made")
    got = d.site.next()
    ident, public, flags = check_made(got, d.origin)
    assert set(got["response"]["transports"]) == {"internal", "hybrid"} and flags == 0x45 and not p.error, (got, p.error)
    d.ask()
    through()
    d.key("signed")
    assert check_signed(d.site.next(), public, d.origin) == (ident, 5)
    # From a phone to a security key without the vault in between.
    d.ask()
    d.say("way", "phone")
    d.key("qr ")
    d.say("way", "usb")
    d.key("none")


@test
def make_and_sign_in(d):
    k = SoftKey().serve(d.keys + "/a.key")
    card = d.ask(make=1, algs=[-257, -7], more={"attestation": "direct", "extensions": {"credProps": True}, "authenticatorSelection": {"residentKey": "required", "authenticatorAttachment": "cross-platform"}})
    assert card[0] == "new" and card[2:4] == ["localhost", "localhost"] and card[6] == "2" and card[7:] == [u64(b"id-1"), "anna", "Anna", "Shop", "1", "1", ""], card
    d.say("way", "usb")
    d.key("made")
    got = d.site.next()
    ident, public, flags = check_made(got, d.origin, direct=True)
    assert got["rk"] is True and got["algorithm"] == -7 and got["response"]["transports"] == ["nfc", "usb"] and flags == 0x41
    assert d.ask(more={"allowCredentials": [{"id": u64(ident), "type": "public-key"}]})[0] == "get"
    d.say("way", "usb")
    d.key("signed")
    assert check_signed(d.site.next(), public, d.origin) == (ident, 1)
    d.ask(make=1, more={"excludeCredentials": [{"id": u64(ident), "type": "public-key"}]})
    d.say("way", "usb")
    d.key("held")
    assert d.site.next()["error"] == "InvalidStateError"
    k.unplug()


@test
def pin_and_giving_up(d):
    k = SoftKey(pin="1\\34").serve(d.keys + "/a.key")
    assert d.ask(make=1, more={"authenticatorSelection": {"userVerification": "required"}})[1] == "1"
    d.say("way", "usb")
    assert d.key("pin") == "pin 8"
    d.say("key", "pin 9999")
    assert d.key("pin") == "pin 7 wrong"
    # Words that the card never says are not passed on.
    d.say("key", "usb")
    d.say("key", "pin 1\\\\34")
    d.key("made")
    assert check_made(d.site.next(), d.origin)[2] == 0x45
    d.ask(make=1, more={"authenticatorSelection": {"userVerification": "required"}})
    d.say("way", "usb")
    d.key("pin")
    d.say("done", "no")
    assert d.site.next()["error"] == "NotAllowedError"
    k.touch = lambda: k.cancelled.wait(9) and False
    k.pin = None
    d.ask(make=1, abort=2500)
    d.say("way", "usb")
    d.key("touch")
    assert d.site.next()["error"] == "TimeoutError"
    d.gone()
    assert k.cancelled.wait(3)
    # Back from the key to the vault, which answers in the old way.
    d.ask()
    d.say("way", "usb")
    d.key("touch")
    d.say("way", "")
    d.say("done", "signed\tQUJD\tREVG\tR0hJ\tSktM")
    got = d.site.next()
    assert got["authenticatorAttachment"] == "platform" and got["response"]["userHandle"] == "SktM"
    k.unplug()


@test
def refusals(d):
    for o, name in (({"site": "example.com"}, "SecurityError"), ({"make": 1, "algs": [-36]}, "NotSupportedError"), ({"make": 1, "algs": [-8], "more": {"authenticatorSelection": {"authenticatorAttachment": "platform"}}}, "NotSupportedError")):
        d.e.load("about:blank")
        d.e.load(address(d.site, now=1, **o))
        assert d.site.next()["error"] == name
    d.e.quiet("passkey 1 ")
    d.e.load("about:blank")
    d.e.load(address(d.site, "shop.localhost", now=1, site="localhost"))
    assert d.site.next()["error"] == "SecurityError"
    if not CALLS:
        return
    # A frame so new that no script of ours is in it. Chromium has passkeys of its own there, which must be off.
    d.site.pages["/bare"] = """<title>t</title><script>
        const say = x => fetch("/said", { method: "POST", body: JSON.stringify(x) }), f = document.createElement("iframe");
        document.documentElement.append(f);
        const c = f.contentWindow.navigator.credentials;
        const p = c?.get({ publicKey: { challenge: new Uint8Array(9), timeout: 1000 } });
        if (p) p.then(() => say("got one"), e => say(e.name)); else say("NotAllowedError");
    </script>"""
    d.e.load(f"{d.origin}/bare")
    assert d.site.next(40) in ("NotAllowedError", "SecurityError")
    d.e.pause(0.5)


@test
def beside_a_name_field(d):
    """A page that asks without a click, and only wants passkeys offered beside its field."""
    page = SCRIPT.replace("<body>page", "<body><input id=pw style='position:absolute;top:200px;left:0;width:300px;height:40px'><input id=who autocomplete='username webauthn' style='position:absolute;top:100px;left:0;width:300px;height:40px'>")
    page = page.replace("const c = await", "a.mediation = 'conditional'; say({ can: await P.isConditionalMediationAvailable() }); const c = await")
    d.site.pages["/field"] = page
    d.e.load(address(d.site, "localhost", "/field", now=1), wait=False)
    assert d.site.next() == {"can": True}
    assert d.card()[0] == "quiet"
    d.e.pause(1)
    d.e.click(50, 120)
    d.e.until(f"passkey 1 {d.seq}\tfield\t1\t1")
    d.e.click(50, 220)
    d.e.until(f"passkey 1 {d.seq}\tfield\t0\t1")
    d.e.click(50, 120)
    d.e.until(f"passkey 1 {d.seq}\tfield\t1\t1")
    # A real question in between has its own number, and leaves the quiet one alone.
    quiet = d.seq
    d.e.say("js 1 navigator.credentials.get({ publicKey: { challenge: new Uint8Array(4) } }).catch(e => say({ second: e.name })); 0")
    assert d.card()[0] == "get"
    d.say("done", "no")
    assert d.site.next() == {"second": "NotAllowedError"}
    d.seq = quiet
    d.say("done", "signed\tQUJD\tREVG\tR0hJ\tSktM")
    client(d.site.next(), "get", b"let me in", d.origin)
    # In a frame that has the cursor from the start; and a page that goes away.
    d.site.pages["/outer"] = around(address(d.site, "localhost", "/field", now=1))
    d.site.pages["/field"] = page.replace("<script>", "<script>who.focus();", 1)
    d.e.load(f"{d.origin}/outer", wait=False)
    d.site.next()
    assert d.card()[-1] == ""
    d.e.until(f"passkey 1 {d.seq}\tfield\t1\t")
    d.e.say("load 1 about:blank")
    d.gone()


def around(inner, allow=None, more=""):
    """A page that holds `inner` in a frame that fills it."""
    a = "" if allow is None else f'allow="{allow}"'
    return f'<!doctype html><title>t</title><style>*{{margin:0;border:0}}iframe{{width:100%;height:560px}}</style><iframe {a} {more} src="{html.escape(inner)}"></iframe>'


@test
def frames(d):
    """Whom the pages around a frame let use passkeys, and what is signed about that."""
    k = SoftKey().serve(d.keys + "/a.key")
    ident, public, _ = make_one(d)
    port, listed = d.site.server_port, {"allowCredentials": [{"id": u64(ident), "type": "public-key"}]}
    top, other = f"http://localhost:{port}", f"http://shop.localhost:{port}"
    n = 0

    def show(page, headers={}):
        nonlocal n
        n += 1
        d.site.pages[f"/outer{n}"] = (page, headers)
        d.e.load("about:blank")
        d.e.load(f"{top}/outer{n}")
        d.e.pause(1.5 if CALLS else 0.7)
        d.e.click()

    def fine(page, headers={}, cross=False, origin=top, rp="localhost"):
        show(page, headers)
        card = d.card()
        assert card[-1] == ("localhost" if cross else ""), card
        assert card[2:4] == [rp, origin.split("/")[2].split(":")[0]]
        d.say("done", "signed\tQUJD\tREVG\tR0hJ\tSktM")
        got = d.site.next()
        client(got, "get", b"let me in", origin, **({"crossOrigin": True, "topOrigin": top} if cross else {}))

    def refused(page, headers={}):
        show(page, headers)
        got = d.site.next()
        assert got["error"] == "NotAllowedError", got
        d.e.quiet("passkey 1 ", 0.3)
    same, away = address(d.site, more=listed), address(d.site, "shop.localhost")
    # Of the same site: at once, unless the page forbids it.
    fine(around(same))
    refused(around(same, f"{GET} 'none'"))
    refused(around(same), {"Permissions-Policy": f"{GET}=()"})
    # Of another site: only when handed on, by the attribute and past the header.
    refused(around(away))
    refused(around(away, CREATE))
    refused(around(away, f"{GET} https://other.example"))
    fine(around(away, GET), cross=True, origin=other, rp="shop.localhost")
    refused(around(away, GET), {"Permissions-Policy": f"{GET}=(self)"})
    fine(around(away, GET), {"Permissions-Policy": f'camera=(), {GET}=(self "{other}")'}, cross=True, origin=other, rp="shop.localhost")
    refused(around(away + "", GET, 'sandbox="allow-scripts"'))
    # A frame may refuse for itself, and one that was sent elsewhere is no longer the one that was named.
    d.site.pages["/no"] = (SCRIPT, {"Permissions-Policy": f"{GET}=()"})
    refused(around(address(d.site, "shop.localhost", "/no"), GET))
    d.site.pages["/move"] = f'<script>location.replace({json.dumps(address(d.site, "third.localhost"))})</script>'
    refused(around(f"{other}/move", GET))
    # Two frames deep: every page has to hand it on, also back to the first site.
    d.site.pages["/mid"] = around(address(d.site, "third.localhost"), GET)
    fine(around(f"{other}/mid", GET), cross=True, origin=f"http://third.localhost:{port}", rp="third.localhost")
    refused(around(f"{other}/mid"))
    d.site.pages["/mid2"] = around(address(d.site), GET)
    fine(around(f"{other}/mid2", GET), cross=True)
    refused(around(f"{other}/mid2"))
    # Written by the page itself, with no address of its own.
    d.site.pages["/doc"] = f"<!doctype html><title>t</title><iframe style='width:100%;height:560px' srcdoc=\"{html.escape(SCRIPT.replace('location.hash.slice(1)', chr(39) * 2))}\"></iframe>"
    d.e.load("about:blank")
    d.e.load(f"{top}/doc")
    d.e.pause(0.7)
    d.e.click(60, 60)
    d.card()
    d.say("done", "no")
    d.site.next()
    # A page cannot vouch for itself with messages of its own, and a frame that goes away takes its request along.
    forged = SCRIPT.replace("<script>", "<script>const c = new MessageChannel(); setInterval(() => { for (let up = 0; up < 3; up++) parent.postMessage({ plateletChain: 'x', up }, '*', [new MessageChannel().port1]); }, 50);", 1)
    d.site.pages["/forged"] = forged
    refused(around(address(d.site, "shop.localhost", "/forged")))
    show(around(away, GET) + "<script>setTimeout(() => document.querySelector('iframe').remove(), 4000)</script>")
    d.card()
    d.gone()
    # The key signs what the frame's own site can check.
    show(around(address(d.site, "shop.localhost", make=1), f"{GET}; {CREATE}"))
    assert d.card()[0] == "new"
    d.say("way", "usb")
    d.key("made")
    check_made(d.site.next(), other, rp="shop.localhost", crossOrigin=True, topOrigin=top)
    k.unplug()


@test
def frames_without_a_click(d):
    """A frame of another site may not have a passkey made before somebody has clicked in it."""
    d.site.pages["/auto"] = around(address(d.site, "shop.localhost", now=1, make=1), CREATE)
    d.e.load("about:blank")
    d.e.load(f"{d.origin}/auto")
    assert "clicked" in d.site.next()["why"]
    d.e.quiet("passkey 1 ", 0.3)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as place:
        d = Desk(place)
        try:
            for t in tests:
                if len(sys.argv) > 2 and sys.argv[2] not in t.__name__:
                    continue
                t(d)
                print("ok", t.__name__.replace("_", " "), flush=True)
        finally:
            d.e.stop()
            d.full.stop()
