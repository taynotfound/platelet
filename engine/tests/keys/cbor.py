"""CBOR as the CTAP standard wants it (part 8, "message encoding"): reading refuses whatever is not canonical."""


def dump(x):
    def head(kind, n):
        for size, mark in ((0, None), (1, 24), (2, 25), (4, 26), (8, 27)):
            if size == 0 and n < 24:
                return bytes([kind << 5 | n])
            if size and n < 1 << 8 * size:
                return bytes([kind << 5 | mark]) + n.to_bytes(size, "big")
    if x is True or x is False:
        return b"\xf5" if x else b"\xf4"
    if isinstance(x, int):
        return head(0, x) if x >= 0 else head(1, -1 - x)
    if isinstance(x, (bytes, bytearray)):
        return head(2, len(x)) + bytes(x)
    if isinstance(x, str):
        return head(3, len(x.encode())) + x.encode()
    if isinstance(x, (list, tuple)):
        return head(4, len(x)) + b"".join(map(dump, x))
    if isinstance(x, dict):
        return head(5, len(x)) + b"".join(k + v for k, v in sorted(((dump(k), dump(v)) for k, v in x.items()), key=lambda p: (p[0][0] >> 5, len(p[0]), p[0])))
    raise TypeError(x)


def load_some(b, at=0, depth=0):
    assert depth <= 4, "nested too deep"
    kind, info = b[at] >> 5, b[at] & 31
    at += 1
    if kind == 7:
        return {20: False, 21: True}[info], at
    if info < 24:
        n = info
    else:
        size = {24: 1, 25: 2, 26: 4, 27: 8}[info]
        n = int.from_bytes(b[at:at + size], "big")
        assert n >= (24 if size == 1 else 1 << 4 * size), "number not in its shortest form"
        at += size
    if kind == 0:
        return n, at
    if kind == 1:
        return -1 - n, at
    if kind in (2, 3):
        assert at + n <= len(b), "cut short"
        s = b[at:at + n]
        return (s if kind == 2 else s.decode()), at + n
    if kind == 4:
        out = []
        for _ in range(n):
            x, at = load_some(b, at, depth + 1)
            out.append(x)
        return out, at
    assert kind == 5, "tags are not allowed"
    out, before = {}, None
    for _ in range(n):
        start = at
        k, at = load_some(b, at, depth + 1)
        key = (b[start] >> 5, at - start, b[start:at])
        assert before is None or before < key, "keys out of order"
        before = key
        out[k], at = load_some(b, at, depth + 1)
    return out, at


def load(b):
    x, end = load_some(b)
    assert end == len(b), "something follows"
    return x
