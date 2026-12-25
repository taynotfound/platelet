#!/usr/bin/env python3
"""What `platelet-webkit move` finds and brings, from the pretend profiles of homes.py, whole and broken.

usage: move_test.py PLATELET_WEBKIT [ROUNDS]
"""
import os, random, resource, shutil, subprocess, sys, tempfile
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
import homes

top = tempfile.mkdtemp(prefix="platelet-move-", dir=os.environ.get("ROOM"))
home, out = top + "/home", top + "/out"
env = {"PATH": os.environ["PATH"], "HOME": home, "XDG_CONFIG_HOME": home + "/.config", "XDG_CACHE_HOME": home + "/.cache", "XDG_RUNTIME_DIR": top + "/run", "DBUS_SESSION_BUS_ADDRESS": "unix:path=/nonexistent",
       "ASAN_OPTIONS": "detect_leaks=0", "LD_LIBRARY_PATH": os.environ.get("LD_LIBRARY_PATH", "")}


def move(*a):
    r = subprocess.run([sys.argv[1], "move", *a, out], env=env, capture_output=True, text=True, timeout=30)
    if r.returncode: sys.exit(f"FAILED {a}: ended with {r.returncode}\n{r.stderr[-3000:]}")
    return open(out, encoding="utf-8").read().split("\n")[:-1]


def bring(place, what): return move("bring", home, home + "/.config", place, what)


def check(what, got, want):
    if got != want: sys.exit(f"FAILED {what}\n  got  {got!r}\n  want {want!r}")
    print("ok", what)


try:
    homes.make(home)
    os.mkdir(top + "/run", 0o700)
    fox, zen, c = home + "/.mozilla/firefox/ab12.default", home + "/.zen/zz.Default (release)", home + "/.config/"
    found = [l.split("\t") for l in move("find", home, home + "/.config")]
    check("every browser and profile", sorted((f[3], f[4], f[5]) for f in found if f[0] == "place"), [("Brave", "Löwe", "bhtexzpc"), ("Chrome", "Person 1", "bhtexzpc"), ("Firefox", "Everyday", "bhtdexzpc"),
          ("Firefox", "Locked", "bhdexzp"), ("Firefox", "ef56.old", "bhdexzp"), ("Vivaldi", "Viv", "bhtexzpc"), ("Zen", "zz.Default (release)", "bhtdexz")])
    check("files among the downloads", sorted((f[1], os.path.basename(f[2])) for f in found if f[0] == "file"), [("groups", "STG-backup 2026-12-01.json"), ("marks", "bookmarks.html"), ("passwords", "passwords.csv")])
    check("the list is the owner's alone", os.stat(out).st_mode & 0o777, 0o600)
    check("Firefox's bookmarks and their folders", bring(fox, "b"), ["mark\t\thttps://blood-lang.org/\tBlood", "mark\tWork / Deep\thttps://example.com/a?b=1&c=2\tExample ä", "mark\tLoop\thttps://search.example.org/find?q=%s\tIn a loop"])
    check("its search engines", bring(fox, "e"), ["engine\tCodes\thttps://codes.example/s?q=%s&l=a%20b\tco", "engine\tExample search\thttps://search.example.org/find?q=%s\tex"])
    check("tabs of the reader's other devices", bring(fox, "d"), ["group\tPhone", "tab\t1\t0\thttps://phone.example/\tOn the phone", "group\tTablet", "tab\t2\t0\thttps://tablet.example/\thttps://tablet.example/"])
    check("its extensions and zoom", bring(fox, "xz"), ["addon\tfirefox\taddon@darkreader.org\tDark Reader", "addon\tfirefox\tuBlock0@raymondhill.net\tuBlock Origin", "zoom\tbig.example\t150"])
    check("its history", [l.split("\t")[2:] for l in bring(fox, "h")], [["3", "https://blood-lang.org/", "Blood"], ["1", "https://example.com/a?b=1&c=2", "Tab here"]])
    check("its tabs, pins, groups, windows and Simple Tab Groups", bring(fox, "t"), [
        "group\tArchive", "tab\t1\t0\thttps://put.away/\tPut away", "tab\t0\t1\thttps://pinned.example/\tPinned", "tab\t0\t0\thttps://plain.example/\tPlain", "group\tNative", "tab\t2\t0\thttps://native.example/\tIn a group",
        "group\tReisen ✈", "tab\t3\t0\thttps://travel.example/\tTravel", "tab\t0\t0\thttps://read.example/a\tRead", "group\tWindow 2", "tab\t4\t0\thttps://second.example/\tSecond window", "group\tSaved", "tab\t5\t0\thttps://saved.example/\tSaved"])
    check("Zen's spaces", bring(zen, "t"), ["group\tHome", "tab\t0\t1\thttps://essential.example/\tEssential", "group\tStudy", "tab\t2\t0\thttps://zenpin.example/\tPin of a space", "tab\t1\t0\thttps://zen.example/\tZen"])
    check("Chrome's bookmarks", bring(c + "google-chrome/Default", "b"), ["mark\t\thttps://bar.example/\tBar", "mark\tRecipes\thttps://soup.example/\tSoup & bread"])
    tabs = ["tab\t0\t1\thttps://now.example/\tNow ü", "group\tLesen", "tab\t1\t0\thttps://grouped.example/\tGrouped", "group\tWindow 2", "tab\t2\t0\thttps://slept.example/x\tSlept"]
    check("its tabs", bring(c + "google-chrome/Default", "t"), tabs)
    check("Vivaldi's, with a workspace", bring(c + "vivaldi/Default", "t"), [t.replace("Window 2", "Projects") for t in tabs])
    check("sealed ones stay shut without a keyring", bring(c + "BraveSoftware/Brave-Browser/Default", "t"), [])
    check("its engines, extensions and zoom", sorted(bring(c + "google-chrome/Default", "exz")), ["addon\tchrome\tcjpalhdlnbpafiamejdnhcphjbkeiagm\tuBlock Origin", "addon\tchrome\teimadpbcbfnmbkopoojfekhnkhdbieeh\tDark Reader",
          "engine\tDocs\thttps://docs.example/?q=%s\tdocs", "zoom\twide.example\t150"])
    down = home + "/Downloads/"
    check("a file of bookmarks", move("file", home, down + "bookmarks.html"), ["mark\tA & B\thttps://file.example/?a=1&b=2\tTom 'n J&euml;rry", "mark\tA & B / Inner\thttps://inner.example/\tInner page", "mark\t\thttps://outer.example/\tOuter"])
    stg = down + "STG-backups-FF-160/STG-backup 2026-12-01.json"
    check("a backup of Simple Tab Groups", move("file", home, stg), ["tab\t0\t1\thttps://stgpin.example/\tPin", "group\tBackup group", "tab\t1\t0\thttps://b1.example/\tB1", "tab\t1\t0\thttps://b2.example/\thttps://b2.example/"])
    check("passwords are not its business", move("file", home, down + "passwords.csv"), [])
    check("a folder that is no browser", bring(home, "bhtexz"), [])
    homes.write(down + "deep.json", '{"roots":' + "[" * 100000)
    homes.write(down + "bomb.jsonlz4", b"mozLz40\0" + b"\xff\xff\xff\xff" + b"\x1fA\x01\x00" + b"\xff" * 5000)
    check("nested without end, and larger than it says", [move("file", home, down + "deep.json"), move("file", home, down + "bomb.jsonlz4")], [[], []])
    os.unlink(out); os.symlink(top + "/elsewhere", out)
    move("find", home, home + "/.config")
    check("a link laid in the way is not followed", os.path.exists(top + "/elsewhere"), False)
    rng, rounds, n = random.Random(3), int(sys.argv[2]) if len(sys.argv) > 2 else 12, 0
    idb = fox + f"/storage/default/moz-extension+++{homes.STG}^userContextId=4294967295/idb/3647222921wleabcEoxlt-eengsairo.sqlite"
    for path, run in [(fox + "/sessionstore-backups/recovery.jsonlz4", lambda: bring(fox, "t")), (idb, lambda: bring(fox, "t")), (fox + "/places.sqlite", lambda: bring(fox, "bhe")), (zen + "/zen-sessions.jsonlz4", lambda: bring(zen, "t")),
                      (fox + "/search.json.mozlz4", lambda: bring(fox, "e")), (c + "google-chrome/Default/Sessions/Session_13300000000000001", lambda: bring(c + "google-chrome/Default", "t")),
                      (c + "vivaldi/Default/Preferences", lambda: bring(c + "vivaldi/Default", "tz")), (c + "google-chrome/Default/Bookmarks", lambda: bring(c + "google-chrome/Default", "b")),
                      (down + "bookmarks.html", lambda: move("file", home, down + "bookmarks.html")), (stg, lambda: move("file", home, stg))]:
        good = open(path, "rb").read()
        for i in range(rounds):
            bad = bytearray(good[:rng.randrange(len(good))] if i % 4 == 0 else good)
            for _ in range(rng.choice([1, 3, 20])):
                if bad: bad[rng.randrange(len(bad))] = rng.randrange(256)
            homes.write(path, bytes(bad))
            run()
            n += 1
        homes.write(path, good)
    print("ok", n, "broken files")
    check("no copies left behind", [f for f in os.listdir(top + "/run") + os.listdir(home + "/.cache" if os.path.exists(home + "/.cache") else top + "/run") if "platelet-" in f], [])
finally:
    shutil.rmtree(top)
print("all well")
