"""Makes a home folder with pretend profiles of other browsers, in the formats those browsers use.
Nothing in here is from a real one. `python3 homes.py FOLDER [TABS]` makes one to look at."""
import base64, hashlib, hmac, json, os, sqlite3, struct, sys, time
from cryptography.hazmat.primitives import padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

NOW = int(time.time())
PRIMARY = "open sesame"  # the primary password of the second Firefox profile
STG = "9c8f7f3e-1111-4222-8333-444455556666"


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())


def lz4(data):
    """Mozilla's LZ4 with one run of literals, which is valid if not small."""
    n, head = len(data), b""
    if n >= 15:
        k = n - 15
        head = b"\xff" * (k // 255) + bytes([k % 255])
    return b"mozLz40\0" + struct.pack("<I", n) + bytes([min(n, 15) << 4]) + head + data


def snappy(data):
    size, n = b"", len(data)
    while n > 127:
        size, n = size + bytes([n & 127 | 128]), n >> 7
    out = size + bytes([n])
    for i in range(0, len(data), 60):
        part = data[i:i + 60]
        out += bytes([len(part) - 1 << 2]) + part
    return out


def clone(v):
    """Firefox's structured clone of a JSON value."""
    word = lambda tag, x: struct.pack("<II", x & 0xffffffff, tag)

    def text(s):
        wide = any(ord(c) > 255 for c in s)
        b = s.encode("utf-16-le") if wide else s.encode("latin-1")
        n = len(b) // 2 if wide else len(b) | 1 << 31
        return word(0xFFFF0004, n) + b + b"\0" * (-len(b) % 8)

    def one(x):
        if x is None: return word(0xFFFF0000, 0)
        if isinstance(x, bool): return word(0xFFFF0002, x)
        if isinstance(x, int): return word(0xFFFF0003, x)
        if isinstance(x, float): return struct.pack("<d", x)
        if isinstance(x, str): return text(x)
        if isinstance(x, list): return word(0xFFFF0007, len(x)) + b"".join(word(0xFFFF0003, i) + one(y) for i, y in enumerate(x)) + word(0xFFFF0013, 0)
        return word(0xFFFF0008, 0) + b"".join(text(k) + one(y) for k, y in x.items()) + word(0xFFFF0013, 0)
    return word(0xFFF10000, 1) + one(v)


def db(path, *steps):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    c = sqlite3.connect(path)
    for s in steps:
        c.executemany(*s) if isinstance(s, tuple) else c.execute(s)
    c.commit()
    c.close()


# Firefox

def der(tag, *parts):
    b = b"".join(parts)
    n = bytes([len(b)]) if len(b) < 128 else bytes([0x81, len(b)]) if len(b) < 256 else b"\x82" + struct.pack(">H", len(b))
    return bytes([tag]) + n + b


def oid(text):
    p = [int(x) for x in text.split(".")]
    out = bytes([p[0] * 40 + p[1]])
    for x in p[2:]:
        b = bytes([x & 127])
        while x > 127:
            x >>= 7
            b = bytes([x & 127 | 128]) + b
        out += b
    return der(6, out)


def cipher(algorithm, iv, data, size):
    pad = padding.PKCS7(size * 8).padder()
    e = Cipher(algorithm, modes.CBC(iv)).encryptor()
    return e.update(pad.update(data) + pad.finalize()) + e.finalize()


def pbe(password, salt, data):
    """What NSS seals its keys with: PBES2 with PBKDF2 and AES-256."""
    entry, iv = os.urandom(32), os.urandom(14)
    key = hashlib.pbkdf2_hmac("sha256", hashlib.new({20: "sha1", 48: "sha384"}[len(salt)], salt + password.encode()).digest(), entry, 1000, 32)
    ct = cipher(algorithms.AES(key), b"\x04\x0e" + iv, data, 16)
    kdf = der(0x30, oid("1.2.840.113549.1.5.12"), der(0x30, der(4, entry), der(2, b"\x03\xe8"), der(2, b"\x20"), der(0x30, oid("1.2.840.113549.2.9"))))
    return der(0x30, der(0x30, oid("1.2.840.113549.1.5.13"), der(0x30, kdf, der(0x30, oid("2.16.840.1.101.3.4.1.42"), der(4, iv)))), der(4, ct))


def old_pbe(password, salt, data):
    """The way of before 2020: SHA-1 and triple DES."""
    entry, mac = os.urandom(20), lambda k, m: hmac.new(k, m, hashlib.sha1).digest()
    k = hashlib.sha1(hashlib.sha1(salt + password.encode()).digest() + entry).digest()
    whole = mac(k, entry + entry) + mac(k, mac(k, entry) + entry)
    ct = cipher(algorithms.TripleDES(whole[:24]), whole[32:40], data, 8)
    return der(0x30, der(0x30, oid("1.2.840.113549.1.12.5.1.3"), der(0x30, der(4, entry), der(2, b"\x01"))), der(4, ct))


def fox_logins(folder, password, list, pbe=pbe):
    TripleDES = algorithms.TripleDES
    # A password set in a newer version comes with a longer salt.
    salt, old, new = os.urandom(48 if password else 20), os.urandom(24), os.urandom(32)
    old_id, new_id = b"\xf8" + b"\0" * 14 + b"\x01", os.urandom(16)
    db(folder + "/key4.db", "CREATE TABLE metadata (id PRIMARY KEY UNIQUE ON CONFLICT REPLACE, item1, item2)",
       "CREATE TABLE nssPrivate (id PRIMARY KEY UNIQUE ON CONFLICT ABORT, a11, a102)",
       ("INSERT INTO metadata VALUES (?,?,?)", [("password", salt, pbe(password, salt, b"password-check"))]),
       ("INSERT INTO nssPrivate VALUES (?,?,?)", [(1, pbe(password, salt, old), old_id), (2, pbe(password, salt, new), new_id)]))

    def seal(text, i):
        # Newer versions use AES, and both kinds can be in one file.
        if i % 2:
            iv = os.urandom(16)
            return base64.b64encode(der(0x30, der(4, new_id), der(0x30, oid("2.16.840.1.101.3.4.1.42"), der(4, iv)), der(4, cipher(algorithms.AES(new), iv, text.encode(), 16)))).decode()
        iv = os.urandom(8)
        return base64.b64encode(der(0x30, der(4, old_id), der(0x30, oid("1.2.840.113549.3.7"), der(4, iv)), der(4, cipher(TripleDES(old), iv, text.encode(), 8)))).decode()
    write(folder + "/logins.json", json.dumps({"nextId": 9, "logins": [
        {"id": i, "hostname": h, "formSubmitURL": h, "encryptedUsername": seal(u, i), "encryptedPassword": seal(p, i)} for i, (h, u, p) in enumerate(list)]}))


def fox_places(folder, extra=()):
    rows = [(1, "https://blood-lang.org/", "Blood", 3, 0, (NOW - 60) * 1000000), (2, "https://example.com/a?b=1&c=2", "Tab\there", 1, 0, (NOW - 86400) * 1000000),
            (3, "https://search.example.org/find?q=%s", "Example search", 0, 0, None), (4, "javascript:alert(1)", "Nasty", 0, 0, None), (5, "https://hidden.example/", "Hidden", 1, 1, NOW * 1000000)]
    marks = [(1, 2, None, 0, 0, "", "root________"), (2, 2, None, 1, 0, "menu", "menu________"), (3, 2, None, 1, 1, "toolbar", "toolbar_____"), (4, 2, None, 1, 2, "tags", "tags________"),
             (5, 2, None, 3, 0, "Work", "aaaaaaaaaaaa"), (6, 2, None, 5, 0, "Deep", "bbbbbbbbbbbb"), (7, 1, 1, 3, 1, "Blood", "cccccccccccc"), (8, 1, 2, 6, 0, "Example ä", "dddddddddddd"),
             (9, 1, 4, 3, 2, "Nasty", "eeeeeeeeeeee"), (10, 2, None, 4, 0, "tag", "ffffffffffff"), (11, 1, 1, 10, 0, None, "gggggggggggg"),
             # A folder that lies in itself must not hang the reader.
             (12, 2, None, 12, 0, "Loop", "hhhhhhhhhhhh"), (13, 1, 3, 12, 0, "In a loop", "iiiiiiiiiiii")]
    # As in components/tabs/src/schema.rs of mozilla/application-services.
    db(folder + "/synced-tabs.db", "CREATE TABLE tabs (guid TEXT NOT NULL PRIMARY KEY, record TEXT NOT NULL, last_modified INTEGER NOT NULL)", "PRAGMA user_version=5",
       ("INSERT INTO tabs VALUES (?, ?, ?)", [
           ("p1", json.dumps({"id": "p1", "clientName": "Phone", "tabs": [{"title": "On the phone", "urlHistory": ["https://phone.example/", "https://before.example/"], "lastUsed": 5}, {"title": "Bad", "urlHistory": ["javascript:1"]}, {"urlHistory": []}, 7]}), 9),
           ("p2", json.dumps({"id": "p2", "tabs": {"a": 1}}), 8), ("p3", "{broken", 7), ("p4", json.dumps({"clientName": "Tablet", "tabs": [{"title": "", "urlHistory": ["https://tablet.example/"]}]}), 6)]))
    db(folder + "/places.sqlite", "CREATE TABLE moz_places (id INTEGER PRIMARY KEY, url, title, visit_count, hidden, last_visit_date)",
       "CREATE TABLE moz_bookmarks (id INTEGER PRIMARY KEY, type, fk, parent, position, title, guid)", "CREATE TABLE moz_keywords (id INTEGER PRIMARY KEY, keyword, place_id)",
       ("INSERT INTO moz_places VALUES (?,?,?,?,?,?)", rows), ("INSERT INTO moz_bookmarks VALUES (?,?,?,?,?,?,?)", marks), "INSERT INTO moz_keywords VALUES (1,'ex',3)", *extra)


def fox_cookies(folder):
    row = lambda i, host, name, value, attrs="", end=NOW + 9999: (i, attrs, name, value, host, "/", end, 0, 0, 1, 1, 1, 0)
    db(folder + "/cookies.sqlite", "CREATE TABLE moz_cookies (id INTEGER PRIMARY KEY, originAttributes TEXT NOT NULL DEFAULT '', name TEXT, value TEXT, host TEXT, path TEXT, expiry INTEGER, lastAccessed INTEGER, creationTime INTEGER, isSecure INTEGER, isHttpOnly INTEGER, sameSite INTEGER, schemeMap INTEGER)",
       ("INSERT INTO moz_cookies VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)", [
           row(1, ".example.com", "sid", "fox-one"), row(2, "www.example.com", "lang", "de"), row(3, "news.example.org", "sid", "fox-two", end=(NOW + 9999) * 1000),
           row(4, ".example.com", "boxed", "x", "^userContextId=2"), row(5, ".example.com", "old", "gone", end=NOW - 5)]))


def fox_tab(url, title, **more):
    return {"entries": [{"url": "https://before.example/", "title": "Before"}, {"url": url, "title": title}, {"url": "https://after.example/", "title": "After"}], "index": 2, **more}


def fox_storage(folder, groups):
    write(folder + "/prefs.js", 'user_pref("extensions.webextensions.uuids", "{\\"other@x\\":\\"1\\",\\"simple-tab-groups@drive4ik\\":\\"%s\\"}");\n' % STG)
    data = snappy(clone(groups))
    db(f"{folder}/storage/default/moz-extension+++{STG}^userContextId=4294967295/idb/3647222921wleabcEoxlt-eengsairo.sqlite",
       "CREATE TABLE object_data(object_store_id INTEGER NOT NULL, key BLOB NOT NULL, index_data_values BLOB, file_ids TEXT, data BLOB NOT NULL)",
       ("INSERT INTO object_data VALUES (1,?,NULL,NULL,?)", [(b"\x30" + bytes(c + 1 for c in b"groups"), data)]))


def firefox(home, tabs=None):
    root = home + "/.mozilla/firefox"
    write(root + "/profiles.ini", "[Profile0]\nName=Everyday\nIsRelative=1\nPath=ab12.default\n\n[Profile1]\nName=Locked\nIsRelative=1\nPath=cd34.locked\n")
    a = root + "/ab12.default"
    fox_places(a)
    fox_cookies(a)
    fox_logins(a, "", [("https://one.example", "ann", "first p\\ass"), ("https://two.example", "ben", "zwei, \"quoted\" ß"), ("https://mail.example.com", "me", "tab\there"), ("moz-proxy://x", "p", "p")])
    write(a + "/search.json.mozlz4", lz4(json.dumps({"version": 9, "engines": [
        {"_name": "Google", "_isAppProvided": True, "_urls": [{"template": "https://google.example/?q={searchTerms}"}]},
        {"_name": "Codes", "_metaData": {"alias": "@co"}, "_urls": [{"type": "application/x-suggestions+json", "template": "https://no.example/{searchTerms}"}, {"template": "https://codes.example/s", "params": [{"name": "q", "value": "{searchTerms}"}, {"name": "l", "value": "a%20b"}]}]}]}).encode()))
    write(a + "/extensions.json", json.dumps({"addons": [
        {"id": "addon@darkreader.org", "type": "extension", "location": "app-profile", "active": True, "defaultLocale": {"name": "Dark Reader"}},
        {"id": "uBlock0@raymondhill.net", "type": "extension", "location": "app-profile", "active": True, "defaultLocale": {"name": "uBlock Origin"}},
        {"id": "formautofill@mozilla.org", "type": "extension", "location": "app-builtin", "active": True, "defaultLocale": {"name": "Form Autofill"}}]}))
    db(a + "/content-prefs.sqlite", "CREATE TABLE groups (id INTEGER PRIMARY KEY, name TEXT)", "CREATE TABLE settings (id INTEGER PRIMARY KEY, name TEXT)", "CREATE TABLE prefs (id INTEGER PRIMARY KEY, groupID INTEGER, settingID INTEGER, value BLOB)",
       "INSERT INTO groups VALUES (1,'big.example')", "INSERT INTO settings VALUES (1,'browser.content.full-zoom')", "INSERT INTO prefs VALUES (1,1,1,1.5)")
    if tabs:
        groups = [{"id": f"g{i}", "title": f"Group {i + 1}", "isArchive": False, "tabs": []} for i in range(35)]
        list = [fox_tab(f"https://site{i % 200}.example/page/{i}", f"Page {i} of many, with a title as long as titles are", hidden=i % 35 != 0,
                        extData={"extension:simple-tab-groups@drive4ik:groupId": f'"g{i % 35}"'}, image="data:image/png;base64," + "A" * 1500) for i in range(tabs)]
        windows = [{"selected": 1, "tabs": list}]
    else:
        groups = [{"id": 7, "title": "Reisen ✈", "isArchive": False, "tabs": []}, {"id": "x-1", "title": "Archive", "isArchive": True, "tabs": [{"url": "https://put.away/", "title": "Put away"}]}]
        windows = [{"selected": 2, "groups": [{"id": "1-1", "name": "Native", "color": "blue"}], "tabs": [
            fox_tab("https://pinned.example/", "Pinned", pinned=True), fox_tab("https://plain.example/", "Plain"), fox_tab("https://native.example/", "In a group", groupId="1-1"),
            fox_tab("https://travel.example/", "Travel", hidden=True, extData={"extension:simple-tab-groups@drive4ik:groupId": "7"}),
            fox_tab("about:reader?url=https%3A%2F%2Fread.example%2Fa", "Read"), fox_tab("about:config", "Config")]},
            {"isPrivate": True, "tabs": [fox_tab("https://secret.example/", "Secret")]},
            {"tabs": [fox_tab("https://second.example/", "Second window")]}]
    fox_storage(a, groups)
    write(a + "/sessionstore-backups/recovery.jsonlz4", lz4(json.dumps({"version": ["sessionrestore", 1], "windows": windows, "selectedWindow": 1,
          "savedGroups": [] if tabs else [{"id": "s1", "name": "Saved", "tabs": [{"state": fox_tab("https://saved.example/", "Saved")}]}]}).encode()))
    b = root + "/cd34.locked"
    fox_places(b)
    fox_logins(root + "/ef56.old", "", [("https://aged.example", "dan", "since 2015")], old_pbe)
    fox_places(root + "/ef56.old")
    fox_logins(b, PRIMARY, [("https://three.example", "cid", "behind a lock")])
    # Zen, with spaces
    z = home + "/.zen/zz.Default (release)"
    fox_places(z)
    write(z + "/zen-sessions.jsonlz4", lz4(json.dumps({"spaces": [{"uuid": "{s-1}", "name": "Home"}, {"uuid": "{s-2}", "name": "Study"}], "groups": [], "tabs": [
        fox_tab("https://essential.example/", "Essential", pinned=True, zenEssential=True, zenWorkspace="{s-1}"), fox_tab("https://zenpin.example/", "Pin of a space", pinned=True, zenWorkspace="{s-2}"),
        fox_tab("https://zen.example/", "Zen", zenWorkspace="{s-1}"), {"zenIsEmpty": True, "entries": [{"url": "https://empty.example/"}], "zenWorkspace": "{s-1}"}]}).encode()))


# Chromium

def pickle(*parts):
    b = b""
    for p in parts:
        if isinstance(p, bool): b += struct.pack("<i", p)
        elif isinstance(p, int): b += struct.pack("<i", p)
        elif isinstance(p, bytes): b += p
        elif isinstance(p, tuple): x = p[0].encode("utf-16-le"); b += struct.pack("<i", len(x) // 2) + x + b"\0" * (-len(x) % 4)
        else: x = p.encode(); b += struct.pack("<i", len(x)) + x + b"\0" * (-len(x) % 4)
    return struct.pack("<I", len(b)) + b


def chrome_key(secret):
    return hashlib.pbkdf2_hmac("sha1", secret.encode(), b"saltysalt", 1, 16)


def chrome_seal(secret, data, tag=b"v11"):
    return tag + cipher(algorithms.AES(chrome_key(secret)), b" " * 16, data if isinstance(data, bytes) else data.encode(), 16)


def snss(records, version=3, secret=""):
    out = b"SNSS" + struct.pack("<i", version)
    for id, body in records:
        if version == 5:
            sealed = chrome_seal(secret, bytes([id]) + body)
            out += struct.pack("<I", len(sealed)) + sealed
        else:
            out += struct.pack("<HB", len(body) + 1, id) + body
    return out


def two(a, b): return struct.pack("<ii", a, b)


def session(vivaldi=False):
    shift = 2 if vivaldi else 0
    token = lambda n: struct.pack("<QQ", 0x1122334455667788, n)
    nav = lambda tab, i, url, title: (6, pickle(tab, i, url, (title,), "state", 0, 0))
    r = [(9, two(1, 0)), (0, two(1, 10)), (2, two(10, 0)), nav(10, 0, "https://first.example/", "First"), nav(10, 1, "https://now.example/", "Now ü"), (7, two(10, 1)), (12, struct.pack("<ii", 10, 1)),
         (0, two(1, 11)), (2, two(11, 1)), nav(11, 0, "https://grouped.example/", "Grouped"), (7, two(11, 0)), (25 + shift, struct.pack("<ii", 11, 0) + token(5) + struct.pack("<q", 1)),
         (27 + shift, pickle(token(5), ("Lesen",), 3, False, False)), (0, two(1, 12)), nav(12, 0, "https://closed.example/", "Closed"), (16, struct.pack("<iiq", 12, 0, 1)),
         (9, two(2, 1)), (0, two(2, 13)), nav(13, 0, "https://popup.example/", "Popup"), (9, two(3, 0)), (0, two(3, 14)), nav(14, 0, "chrome-extension://x/suspended.html#ttl=S&uri=https://slept.example/x", "Slept"), (7, two(14, 0)), (255, b"")]
    if vivaldi:
        r += [(21, pickle(14, json.dumps({"workspaceId": 1700000000001})))]
    return r


def chrome(root, name, secret, vivaldi=False, version=3):
    a = root + "/Default"
    write(root + "/Local State", json.dumps({"profile": {"info_cache": {"Default": {"name": name}}}}))
    prefs = {"partition": {"per_host_zoom_levels": {"x": {"wide.example": {"zoom_level": 2.2239010857415}, "same.example": 0}}}}
    if vivaldi: prefs["vivaldi"] = {"workspaces": {"list": [{"id": 1700000000001, "name": "Projects", "emoji": ""}]}}
    write(a + "/Preferences", json.dumps(prefs))
    write(a + "/Bookmarks", json.dumps({"checksum": "0", "roots": {"bookmark_bar": {"type": "folder", "name": "Bookmarks bar", "children": [
        {"type": "url", "url": "https://bar.example/", "name": "Bar"}, {"type": "folder", "name": "Recipes", "children": [{"type": "url", "url": "https://soup.example/", "name": "Soup & bread"}]}]},
        "other": {"type": "folder", "children": []}, "trash": {"type": "folder", "children": [{"type": "url", "url": "https://trash.example/", "name": "T"}]}}}))
    db(a + "/History", "CREATE TABLE urls(id INTEGER PRIMARY KEY, url, title, visit_count INTEGER, typed_count INTEGER, last_visit_time INTEGER, hidden INTEGER)",
       ("INSERT INTO urls VALUES (?,?,?,?,0,?,0)", [(1, "https://visited.example/", "Visited", 4, (NOW - 100 + 11644473600) * 1000000)]))
    db(a + "/Web Data", "CREATE TABLE keywords (id INTEGER PRIMARY KEY, short_name, keyword, url, prepopulate_id INTEGER, is_active INTEGER, safe_for_autoreplace INTEGER)",
       ("INSERT INTO keywords VALUES (?,?,?,?,?,?,0)", [(1, "Google", "google.com", "{google:baseURL}search?q={searchTerms}", 1, 1), (2, "Docs", "docs", "https://docs.example/?q={searchTerms}", 0, 1), (3, "Seen once", "seen.example", "https://seen.example/?q={searchTerms}", 0, 0)]))
    write(a + "/Extensions/eimadpbcbfnmbkopoojfekhnkhdbieeh/4.9_0/manifest.json", json.dumps({"name": "__MSG_appName__", "default_locale": "en"}))
    write(a + "/Extensions/eimadpbcbfnmbkopoojfekhnkhdbieeh/4.9_0/_locales/en/messages.json", json.dumps({"appname": {"message": "Dark Reader"}}))
    write(a + "/Extensions/cjpalhdlnbpafiamejdnhcphjbkeiagm/1_0/manifest.json", json.dumps({"name": "uBlock Origin"}))
    write(a + "/Sessions/Session_13300000000000001", snss(session(vivaldi), version, secret))
    write(a + "/Sessions/Session_13200000000000001", snss([]))
    host = lambda h, v: chrome_seal(secret, hashlib.sha256(h.encode()).digest() + v.encode())
    db(a + "/Cookies", "CREATE TABLE meta(key PRIMARY KEY, value)", "INSERT INTO meta VALUES('version','24')",
       "CREATE TABLE cookies(creation_utc INTEGER, host_key TEXT, top_frame_site_key TEXT, name TEXT, value TEXT, encrypted_value BLOB, path TEXT, expires_utc INTEGER, is_secure INTEGER, is_httponly INTEGER, last_access_utc INTEGER, has_expires INTEGER, is_persistent INTEGER, priority INTEGER, samesite INTEGER, source_scheme INTEGER, source_port INTEGER, last_update_utc INTEGER, source_type INTEGER, has_cross_site_ancestor INTEGER)",
       ("INSERT INTO cookies VALUES (1,?,?,?,'',?,'/',?,1,1,1,1,1,1,?,2,443,1,0,0)", [
           (".shop.example", "", "sid", host(".shop.example", "chrome-one"), (NOW + 9999 + 11644473600) * 1000000, 0), ("forum.example", "", "sid", host("forum.example", "chrome-two"), (NOW + 9999 + 11644473600) * 1000000, 1),
           ("moved.example", "", "sid", host("other.example", "stolen"), (NOW + 9999 + 11644473600) * 1000000, 1), (".shop.example", "https://ads.example", "part", host(".shop.example", "p"), (NOW + 9999 + 11644473600) * 1000000, -1)]))
    db(a + "/Login Data", "CREATE TABLE logins (origin_url TEXT, action_url TEXT, username_value TEXT, password_value BLOB, signon_realm TEXT, blacklisted_by_user INTEGER)",
       ("INSERT INTO logins VALUES (?,'',?,?,?,?)", [("https://shop.example/login", "dora", chrome_seal(secret, "geheim"), "https://shop.example/", 0), ("https://old.example/", "emil", chrome_seal("peanuts", "altbacken", b"v10"), "https://old.example/", 0),
                                                     ("https://never.example/", "", b"", "https://never.example/", 1), ("https://lost.example/", "x", chrome_seal("another key", "y"), "https://lost.example/", 0)]))


NETSCAPE = """<!DOCTYPE NETSCAPE-Bookmark-file-1>
<META HTTP-EQUIV="Content-Type" CONTENT="text/html; charset=UTF-8">
<TITLE>Bookmarks</TITLE>
<H1>Bookmarks</H1>
<DL><p>
    <DT><H3 ADD_DATE="1" LAST_MODIFIED="2">A &amp; B</H3>
    <DL><p>
        <DT><A HREF="https://file.example/?a=1&amp;b=2" ADD_DATE="1" ICON="data:image/png;base64,AAAA">Tom &#39;n&#x20;J&euml;rry</A>
        <DT><H3>Inner</H3>
        <DL><p><DT><A HREF="https://inner.example/">Inner page</A></DL><p>
    </DL><p>
    <DT><A HREF="javascript:alert(1)">Nasty</A>
    <DT><A HREF="https://outer.example/">Outer</A>
</DL><p>
"""


def make(home, tabs=None):
    firefox(home, tabs)
    c = home + "/.config"
    chrome(c + "/google-chrome", "Person 1", "chrome secret")
    chrome(c + "/vivaldi", "Viv", "vivaldi secret", vivaldi=True)
    chrome(c + "/BraveSoftware/Brave-Browser", "Löwe", "brave secret", version=5)
    down = home + "/Downloads"
    write(c + "/user-dirs.dirs", 'XDG_DOWNLOAD_DIR="$HOME/Downloads"\n')
    write(down + "/bookmarks.html", NETSCAPE)
    write(down + "/STG-backups-FF-160/STG-backup 2026-12-01.json", json.dumps({"version": "6.0", "pinnedTabs": [{"url": "https://stgpin.example/", "title": "Pin"}],
          "groups": [{"id": 1, "title": "Backup group", "tabs": [{"url": "https://b1.example/", "title": "B1"}, {"url": "https://b2.example/"}]}]}))
    write(down + "/passwords.csv", 'url,username,password,httpRealm\r\n"https://csv.example","fritz","a,b ""c""\nd",\r\nhttps://one.example,ann,first p\\ass,\r\n')
    write(down + "/numbers.csv", "a,b\n1,2\n")
    write(down + "/page.html", "<html>hello</html>")


if __name__ == "__main__":
    make(os.path.abspath(sys.argv[1]), int(sys.argv[2]) if len(sys.argv) > 2 else None)
