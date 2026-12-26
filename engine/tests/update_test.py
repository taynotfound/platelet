#!/usr/bin/env python3
"""Updating the AppImage: update_test.py PROGRAM, where PROGRAM is platelet-webkit or a script that starts it.

A whole and right file takes the old one's place. Whatever else comes leaves the old one as it was."""
import hashlib, http.server, os, subprocess, sys, tempfile, threading

program = os.path.abspath(sys.argv[1])
good = b"\177ELF\2\1\1\0AI\2" + os.urandom(300_000)
odd = b"#!/bin/sh\necho no\n" + b" " * 100
served = {"/v2/app": good, "/odd/app": odd, "/cut/app": good}


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = served.get(self.path)
        self.send_response(200 if body else 404)
        self.send_header("Content-Length", str(len(body or b"")))
        self.end_headers()
        # One file breaks off half way.
        self.wfile.write(good[:1000] if self.path == "/cut/app" else body or b"")

    def log_message(self, *a):
        pass


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
base = f"http://127.0.0.1:{server.server_address[1]}/"
failed = 0


def check(name, url, data, code, changed, base=base, link=False, locked=False):
    global failed
    with tempfile.TemporaryDirectory() as folder:
        app = os.path.join(folder, "Platelet.AppImage")
        with open(app, "wb") as f:
            f.write(b"old")
        os.chmod(app, 0o755)
        given = app
        if link:
            given = os.path.join(folder, "link")
            os.symlink(app, given)
        if locked:
            os.chmod(folder, 0o500)
        env = dict(os.environ, PLATELET_RELEASES=base) if base else {k: v for k, v in os.environ.items() if k != "PLATELET_RELEASES"}
        got = subprocess.run([program, "update", url, hashlib.sha256(data).hexdigest(), given], env=env, timeout=30, capture_output=True).returncode
        os.chmod(folder, 0o700)
        with open(app, "rb") as f:
            now = f.read()
        ok = got == code and now == (good if changed else b"old") and os.access(app, os.X_OK)
        ok = ok and not os.path.exists(app + ".new") and (not link or os.path.islink(given))
        failed += not ok
        print("ok  " if ok else "FAIL", name, "" if ok else f"(code {got}, {len(now)} bytes)")


check("a newer version takes the old one's place", base + "v2/app", good, 0, True)
check("a link to it stays a link", base + "v2/app", good, 0, True, link=True)
check("a wrong sum changes nothing", base + "v2/app", b"other", 2, False)
check("a missing file changes nothing", base + "v3/app", good, 2, False)
check("a file that breaks off changes nothing", base + "cut/app", good, 2, False)
check("a file that is no AppImage changes nothing", base + "odd/app", odd, 3, False)
check("only Platelet's own releases are taken", base + "v2/app", good, 5, False, base=None)
check("no way out of the releases' folder", base + "../v2/app", good, 5, False)
if os.geteuid():
    check("a folder that may not be written changes nothing", base + "v2/app", good, 4, False, locked=True)
sys.exit(1 if failed else 0)
