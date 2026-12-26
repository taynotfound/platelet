#!/usr/bin/env python3
"""Opens a page in both engines with a packed Platelet, on a machine that has nothing of its build.

usage: check.py Platelet-x86_64.AppImage     (needs an X screen in DISPLAY, and xwininfo)
"""
import http.server, os, re, shutil, signal, socket, subprocess, sys, tempfile, threading, time

APP = os.path.abspath(sys.argv[1])
PAGE = b"<!doctype html><title>Packed well</title><h1>Packed well</h1><p>A page.</p>"


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(PAGE)))
        self.end_headers()
        self.wfile.write(PAGE)

    def log_message(self, *a):
        pass


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
root = tempfile.mkdtemp(prefix="packed-")


def home(name, settings=""):
    env = {k: v for k, v in os.environ.items() if k not in ("WAYLAND_DISPLAY", "LD_LIBRARY_PATH", "WEBKIT_ROOT", "PLATELET_ENGINE")}
    for key, sub in (("HOME", ""), ("XDG_CONFIG_HOME", "config"), ("XDG_CACHE_HOME", "cache"), ("XDG_DATA_HOME", "data"), ("XDG_RUNTIME_DIR", "run")):
        env[key] = os.path.join(root, name, sub)
        os.makedirs(env[key], 0o700, exist_ok=True)
    env.update(DBUS_SESSION_BUS_ADDRESS="unix:path=/nonexistent", PLATELET_MUTE="1")
    os.makedirs(env["XDG_CONFIG_HOME"] + "/platelet")
    with open(env["XDG_CONFIG_HOME"] + "/platelet/settings", "w") as f:
        f.write("setup 1\ntint platelet\n" + settings)
    return env


def opens(name, env, engine):
    # The browser drops what its engine says. This passes it on through a helper of our own.
    said = os.path.join(root, "said-" + str(len(os.listdir(root))))
    helper = said + ".sh"
    with open(helper, "w") as f:
        f.write(f'#!/bin/sh\nexec "$WEBKIT_ROOT/../platelet-webkit" "$@" 2>>"{said}"\n')
    os.chmod(helper, 0o755)
    env = dict(env, PLATELET_HELPER=helper)
    p = subprocess.Popen([APP, f"http://127.0.0.1:{server.server_address[1]}/"], env=env, start_new_session=True,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    began, shown = time.time(), False
    while time.time() - began < 30 and p.poll() is None and not shown:
        out = subprocess.run(["xwininfo", "-root", "-tree"], capture_output=True, text=True, env=env).stdout
        shown = '"Packed well - Platelet"' in out
        time.sleep(0.2)
    took = time.time() - began
    names = subprocess.run(["ps", "-s", str(p.pid), "-o", "comm="], capture_output=True, text=True).stdout
    right = shown and ("platelet-webkit" in names) == (engine == "full")
    print("ok  " if right else "BAD ", name, f"{took:.1f} s", "" if right else f"title shown: {shown}, processes: {names.split()}")
    os.killpg(p.pid, signal.SIGTERM)
    text = p.communicate(timeout=10)[0].decode(errors="replace")
    if not right:
        print("    " + "\n    ".join(text.splitlines()[-15:]))
        if os.path.exists(said):
            with open(said, errors="replace") as f:
                print("    the engine said:\n    " + "\n    ".join(f.read().splitlines()[-15:]))
    return right


def why():
    """The browser keeps what its engine says to itself. Here it is started by hand."""
    env = home("why")
    subprocess.run([APP, "--appimage-extract"], cwd=root, stdout=subprocess.DEVNULL)
    engine = os.path.join(root, "squashfs-root", "engine")
    folder = os.path.join(root, "door")
    os.mkdir(folder, 0o700)
    door = socket.socket(socket.AF_UNIX)
    door.bind(folder + "/s")
    door.listen(1)
    door.settimeout(15)
    p = subprocess.Popen([engine + "/run.sh", folder], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
    try:
        door.accept()
        print("    By hand the full engine connects.")
    except TimeoutError:
        print("    By hand the full engine does not connect either.")
    print("    its exit code:", p.poll())
    try:
        os.killpg(p.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    print("    " + "\n    ".join(p.communicate(timeout=10)[0].decode(errors="replace").splitlines()[-25:]))
    libs = dict(env, LD_LIBRARY_PATH=engine + "/usr/lib/x86_64-linux-gnu")
    tree = engine + "/usr/lib/x86_64-linux-gnu"
    for f in (engine + "/platelet-webkit", tree + "/webkit2gtk-4.1/WebKitWebProcess", tree + "/webkit2gtk-4.1/WebKitNetworkProcess"):
        for line in subprocess.run(["ldd", f], env=libs, capture_output=True, text=True).stdout.splitlines():
            if "not found" in line:
                print("    missing for", os.path.basename(f) + ":", line.strip())


try:
    full = "full 127.0.0.1\n"
    good = [opens("the light engine", home("light"), "light"), opens("the full engine", home("full", full), "full")]
    nowhere = home("nowhere", full)
    nowhere["XDG_RUNTIME_DIR"] = "/run/user/none"
    good.append(opens("the full engine without a runtime folder", nowhere, "full"))
    if not all(good[1:]):
        why()
finally:
    shutil.rmtree(root, ignore_errors=True)
sys.exit(not all(good))
