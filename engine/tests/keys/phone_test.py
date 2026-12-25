#!/usr/bin/env python3
"""Runs platelet-key, built with devices_fake.c, against a phone and its server in software (softphone.py), both on
this machine. No Bluetooth and no real server is touched.

usage: phone_test.py PLATELET_KEY [WORD]     only the tests with WORD in their name
"""
import os, re, sys, tempfile, time
from key_test import HASH, Reader, check_made, check_signed, get, make
from softkey import SoftKey
from softphone import SoftPhone, scan

tests = []
test = lambda f: tests.append(f) or f


def phone(**more):
    k = SoftKey(uv=True, pin_able=False, tokens=False)
    k.now, k.ways = None, ["internal", "hybrid"]
    return SoftPhone(k, **more)


def begin(place, line, p, near=True):
    """The way until the phone has read the code and says so by Bluetooth."""
    r = Reader(place, line, "phone", PLATELET_TEST_TUNNEL=f"ws://127.0.0.1:{p.port}")
    _, width, cells = r.until("qr ").split(" ")
    assert len(cells) == int(width) ** 2
    text = scan(cells, int(width))
    assert text is not None, "this test needs the zbar library (libzbar0)"
    p.read_code(text)
    if near:
        p.send_air(place, p.advert())
    return r


def end(p):
    assert p.ended.wait(5) and not p.error, p.error


@test
def make_and_sign_in(place):
    for domain, filled in ((0, 0), (1, 1), (266, 2)):
        p = phone(domain=domain, filled=filled)
        r = begin(place, make(), p)
        host = {0: "cable.ua5v.com", 1: "cable.auth.com", 266: "cable.wufkweyy3uaxb.com"}[domain]
        assert r.until("near") == "near " + host
        ident, public, ways, stays = check_made(r.until("made"), True)
        assert set(ways.split(",")) == {"hybrid", "internal"} and stays == "1", ways
        end(p)
        assert re.fullmatch(f"/{re.escape(host)}/cable/connect/abcdef/[0-9a-f]{{32}}", p.path) and p.seen[-1] == 0, (p.path, p.seen)
        # Nothing about the reader or their computer goes to the server.
        assert set(p.head) <= {"host", "upgrade", "connection", "sec-websocket-key", "sec-websocket-version", "sec-websocket-protocol", "sec-websocket-extensions", "accept-encoding", "user-agent"}, p.head
        assert p.code[2] == 2 and abs(p.code[3] - time.time()) < 60 and p.code[4] is False and p.code[5] == "mc"
        for ids in ([ident], []):
            q = phone(domain=domain, filled=filled, twist={"news": 1})
            q.key = p.key
            r = begin(place, get(ids), q)
            assert check_signed(r.until("signed"), public, True)[0] == ident and q.code[5] == "ga"
            end(q)
            assert q.code[0] != p.code[0] and q.secret != p.secret
    r = begin(place, make([ident]), q)
    assert r.until("held")


@test
def only_the_one_that_read_it(place):
    p = phone()
    r = begin(place, make(), p, near=False)
    good = p.advert()
    for d in (os.urandom(20), good[:19], good + b"\0", good[:19] + bytes([good[19] ^ 1]), bytes([good[0] ^ 1]) + good[1:]):
        p.send_air(place, d)
    for eid in (b"\1" + bytes(15), bytes(14) + b"\2\0", bytes(14) + b"\xff\0"):
        p.twist = {"eid": eid}
        p.send_air(place, p.advert())
    time.sleep(0.5)
    assert not p.ended.is_set() and r.lines.empty()
    p.twist = {}
    p.send_air(place, p.advert())
    assert r.until("near") and r.until("made")


@test
def lies(place):
    flip = lambda b, i: b[:i] + bytes([b[i] ^ 1]) + b[i + 1:]
    wrong = "not the phone"
    senseless = "makes no sense"
    lost = "was lost"
    for twist, why in (
        ({"answer": lambda b: flip(b, 70)}, wrong), ({"answer": lambda b: flip(b, 20)}, wrong), ({"answer": lambda b: b[:-1]}, wrong), ({"answer": lambda b: b"\4" + bytes(80)}, wrong),
        ({"info": lambda p: b"\0" * 48}, senseless), ({"info": lambda p: p.seal(b"")}, senseless), ({"info": lambda p: p.seal(b"\xa1\1\x5b" + b"\xff" * 8)}, senseless),
        ({"out": lambda p, o: flip(p.seal(o), 5)}, lost), ({"out": lambda p, o: p.seal(b"\0")}, lost), ({"out": lambda p, o: p.seal(b"")}, lost), ({"leaves": True}, lost),
        ({"out": lambda p, o: p.seal(b"\1")}, senseless), ({"out": lambda p, o: p.seal(o[:len(o) // 2])}, senseless)):
        p = phone(twist=twist)
        r = begin(place, make(), p)
        assert r.until("near") and why in r.until("fail"), (why, r.seen)
        r.stop()
    p = phone(protocol=None)
    r = begin(place, make(), p)
    assert r.until("near") and "did not open" in r.until("fail"), r.seen
    p = phone()
    p.stop()
    r = begin(place, make(), p)
    assert r.until("near") and "did not open" in r.until("fail"), r.seen


@test
def calling_off(place):
    p = phone(twist={"wait": 1.5})
    r = begin(place, make(), p)
    assert r.until("near") and r.until("finger")
    time.sleep(0.4)
    r.stop()
    end(p)
    assert p.seen[-1] in (0, "closed"), p.seen
    # Nothing was read, nothing was asked.
    p = phone()
    r = begin(place, make(), p, near=False)
    r.stop()
    assert not p.ended.is_set()


@test
def a_no_on_the_phone(place):
    p = phone()
    p.key.finger = lambda: False
    r = begin(place, make(), p)
    assert r.until("near") and "not confirmed" in r.until("fail"), r.seen
    p = phone()
    r = begin(place, get(), p)
    assert r.until("empty")


@test
def no_bluetooth(place):
    open(place + "/no-bluetooth", "w").close()
    r = Reader(place, make(), "phone")
    assert "Bluetooth" in r.until("fail")
    r.stop()


if __name__ == "__main__":
    for t in tests:
        if len(sys.argv) > 2 and sys.argv[2] not in t.__name__:
            continue
        with tempfile.TemporaryDirectory() as place:
            t(place)
            print("ok", t.__name__.replace("_", " "), flush=True)
