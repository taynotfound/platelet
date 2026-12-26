#!/usr/bin/env python3
"""Measures Platelet, Firefox, Zen and Chromium side by side on an X display, and writes results.json.

    python3 bench/run.py --platelet Platelet.AppImage --firefox /path/firefox --chromium /path/chrome \
        --rounds 5 --out bench/out/results.json

Needs Linux, `xwininfo` and a running X server (Xvfb is enough). Every run gets a profile of its own
in a temporary folder, which is removed afterwards, so no profile of the reader is ever touched.
Nothing is estimated: what could not be measured is left out and listed under "failures".
"""
import argparse
import atexit
import datetime
import functools
import http.server
import json
import os
import platform
import random
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PAGES = [("article", "Bench article"), ("table", "Bench table"), ("form", "Bench form"),
         ("app", "Bench app"), ("gallery", "Bench gallery")]
# Live sites change from day to day. They are a group of their own and are never mixed with the rest.
LIVE = ["https://en.wikipedia.org/wiki/Platelet", "https://blood-lang.org/", "https://github.com/",
        "https://www.reddit.com/", "https://www.youtube.com/"]

# name -> (kind, engine forced for the test pages, whether background tabs sleep)
VARIANTS = {
    "platelet": ("platelet", None, True),
    "platelet-awake": ("platelet", None, False),
    "platelet-full": ("platelet", "full", True),
    "platelet-full-awake": ("platelet", "full", False),
    # Light pages stay light, as in the other browsers. Only for Speedometer.
    "platelet-light": ("platelet", None, True),
    "firefox": ("firefox", None, None),
    "zen": ("zen", None, None),
    "chromium": ("chromium", None, None),
}


# ---------------------------------------------------------------- the test server

class Quiet(http.server.SimpleHTTPRequestHandler):
    score = None

    def log_message(self, *a):
        pass

    def do_POST(self):
        size = int(self.headers.get("Content-Length", "0"))
        Quiet.score = self.rfile.read(min(size, 64)).decode(errors="replace")
        self.send_response(204)
        self.end_headers()


def serve(folder):
    """Serves `folder` on every loopback address, so that 127.0.0.1 to 127.0.0.5 are five sites."""
    handler = functools.partial(Quiet, directory=folder)
    server = http.server.ThreadingHTTPServer(("0.0.0.0", 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def local_urls(port):
    return [(f"http://127.0.0.{i + 1}:{port}/{name}.html", title) for i, (name, title) in enumerate(PAGES)]


# ---------------------------------------------------------------- processes and memory

def process_table():
    table = {}
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            with open(f"/proc/{name}/stat") as f:
                rest = f.read().rsplit(")", 1)[1].split()
        except OSError:
            continue
        table[int(name)] = (int(rest[1]), int(rest[3]))  # parent, session
    return table


def tree(leader):
    """The program, its children, and whatever stayed in its session after losing its parent."""
    table = process_table()
    found = {p for p, (_, session) in table.items() if session == leader}
    if leader in table:
        found.add(leader)
    grown = True
    while grown:
        more = {p for p, (parent, _) in table.items() if parent in found} - found
        grown = bool(more)
        found |= more
    return found


def pss_mb(leader):
    total, unreadable = 0, 0
    for pid in tree(leader):
        try:
            with open(f"/proc/{pid}/smaps_rollup") as f:
                for line in f:
                    if line.startswith("Pss:"):
                        total += int(line.split()[1])
                        break
        except FileNotFoundError:
            pass
        except OSError:
            # Hemoglobin seals its pages, so that nobody may look at how their memory is shared. All of it counts then,
            # which is a little more than their part.
            try:
                with open(f"/proc/{pid}/status") as f:
                    total += next(int(line.split()[1]) for line in f if line.startswith("VmRSS:"))
            except (OSError, StopIteration):
                unreadable += 1
    return round(total / 1024, 1), unreadable


def stop(proc):
    pids = tree(proc.pid)
    for sig in (signal.SIGTERM, signal.SIGKILL):
        for pid in pids:
            try:
                os.kill(pid, sig)
            except OSError:
                pass
        deadline = time.time() + 5
        while time.time() < deadline:
            proc.poll()
            if not any(os.path.exists(f"/proc/{p}") and p != proc.pid for p in pids) and proc.returncode is not None:
                return
            time.sleep(0.1)


# ---------------------------------------------------------------- windows

def windows():
    """Every window of the display with a size worth looking at: id -> name."""
    out = subprocess.run(["xwininfo", "-root", "-tree"], capture_output=True, text=True, errors="replace").stdout
    found = {}
    for line in out.splitlines():
        m = re.match(r'\s*(0x[0-9a-f]+) (?:"(.*)"|\(has no name\)): .*?\s(\d+)x(\d+)[+-]', line)
        if m and int(m.group(3)) >= 300 and int(m.group(4)) >= 200:
            found[m.group(1)] = m.group(2) or ""
    return found


def viewable(win):
    out = subprocess.run(["xwininfo", "-id", win, "-stats"], capture_output=True, text=True, errors="replace").stdout
    return "IsViewable" in out


def watch(before, title, started, limit):
    """Milliseconds until a new window shows, and until a new window's name holds `title`."""
    first = titled = None
    while time.time() - started < limit and titled is None:
        now = windows()
        at = (time.time() - started) * 1000
        for win, name in now.items():
            if win in before:
                continue
            if first is None and viewable(win):
                first = at
            if first is not None and title in name:
                titled = at
        time.sleep(0.02)
    return first, titled


# ---------------------------------------------------------------- the browsers

class Browser:
    def __init__(self, variant, args):
        self.kind, self.engine, self.sleep = VARIANTS[variant]
        self.light = variant == "platelet-light"
        self.args = args
        self.root = tempfile.mkdtemp(prefix="bench-")
        self.env = {k: v for k, v in os.environ.items() if k not in ("WAYLAND_DISPLAY",)}
        for key, sub in [("HOME", "home"), ("XDG_CONFIG_HOME", "home/config"), ("XDG_CACHE_HOME", "home/cache"),
                         ("XDG_DATA_HOME", "home/data"), ("XDG_RUNTIME_DIR", "run")]:
            self.env[key] = os.path.join(self.root, sub)
            os.makedirs(self.env[key], exist_ok=True)
        os.chmod(self.env["XDG_RUNTIME_DIR"], 0o700)
        # A bus of its own would differ from machine to machine, so there is none for anybody.
        self.env["DBUS_SESSION_BUS_ADDRESS"] = "unix:path=/nonexistent"
        self.proc = None

    def command(self, urls):
        if self.kind == "platelet":
            folder = os.path.join(self.env["XDG_CONFIG_HOME"], "platelet")
            os.makedirs(folder, exist_ok=True)
            lines = ["setup 1", "tint platelet", f"sleep {int(self.sleep)}"]
            if self.light:
                lines.append("dark 0")
            if self.engine:
                lines += [f"{self.engine} 127.0.0.{i + 1}" for i in range(len(PAGES))]
            with open(os.path.join(folder, "settings"), "w") as f:
                f.write("\n".join(lines) + "\n")
            return [self.args.platelet, urls[0]]
        if self.kind in ("firefox", "zen"):
            profile = os.path.join(self.root, "profile")
            os.makedirs(profile, exist_ok=True)
            prefs = {"browser.shell.checkDefaultBrowser": False, "browser.aboutwelcome.enabled": False,
                     "startup.homepage_welcome_url": "", "startup.homepage_welcome_url.additional": "",
                     "datareporting.policy.dataSubmissionEnabled": False,
                     "toolkit.telemetry.reportingpolicy.firstRun": False}
            if self.kind == "zen":
                prefs["zen.welcome-screen.seen"] = True
            with open(os.path.join(profile, "user.js"), "w") as f:
                for k, v in prefs.items():
                    f.write(f'user_pref("{k}", {json.dumps(v)});\n')
            return [getattr(self.args, self.kind), "--no-remote", "--profile", profile, *urls]
        return [self.args.chromium, f"--user-data-dir={os.path.join(self.root, 'profile')}", "--no-first-run",
                "--no-default-browser-check", "--ozone-platform=x11", *self.args.chromium_flag, *urls]

    def start(self, urls):
        cmd = self.command(urls)
        with open(os.path.join(self.root, "log"), "wb") as log:
            self.proc = subprocess.Popen(cmd, env=self.env, stdout=log, stderr=log, start_new_session=True)

    def open_more(self, urls):
        """Platelet takes one address on its command line, so the rest go in through `--do`."""
        if self.kind != "platelet":
            return True
        ok = True
        for url in urls:
            try:
                done = subprocess.run([self.args.platelet, "--do", f"open-tab {url}"], env=self.env,
                                      capture_output=True, timeout=20)
                ok = ok and done.returncode == 0
            except subprocess.TimeoutExpired:
                ok = False
            time.sleep(1)
        return ok

    def alive(self):
        return self.proc.poll() is None

    def explain(self):
        """What there is to know about a browser that did not do as it should."""
        print(f"    alive: {self.alive()}, windows: {list(windows().values())}")
        try:
            with open(os.path.join(self.root, "log"), errors="replace") as f:
                for line in f.read().splitlines()[-25:]:
                    print("    | " + line[:300])
        except OSError:
            pass
        sys.stdout.flush()

    def close(self):
        if self.proc:
            stop(self.proc)
        shutil.rmtree(self.root, ignore_errors=True)


# ---------------------------------------------------------------- one run of one scenario

class Results:
    def __init__(self):
        self.metrics = {}
        self.failures = []

    def add(self, group, metric, variant, value):
        self.metrics.setdefault(group, {}).setdefault(metric, {}).setdefault(variant, []).append(value)

    def fail(self, variant, what):
        print(f"  FAILED {variant}: {what}", flush=True)
        self.failures.append({"variant": variant, "what": what})


def one_tab(variant, args, res, urls):
    url, title = urls[0]
    b = Browser(variant, args)
    try:
        before = set(windows())
        started = time.time()
        b.start([url])
        first, titled = watch(before, title, started, args.limit)
        if first is None or titled is None or not b.alive():
            res.fail(variant, "one tab: no window with the page's title")
            b.explain()
            return
        res.add("local", "first_window_ms", variant, round(first))
        res.add("local", "page_title_ms", variant, round(titled))
        time.sleep(args.settle)
        res.add("local", "memory_1_tab_loaded_mb", variant, pss_mb(b.proc.pid)[0])
        time.sleep(args.idle)
        res.add("local", "memory_1_tab_idle_mb", variant, pss_mb(b.proc.pid)[0])
    finally:
        b.close()


def five_tabs(variant, args, res, group, urls, front_title):
    """Opens five tabs, the first of `urls` being the one in front at the end."""
    b = Browser(variant, args)
    try:
        before = set(windows())
        started = time.time()
        if b.kind == "platelet":
            # The last tab opened is the one in front, so the front page goes in last.
            b.start(urls[1:2])
            watch(before, "", started, args.limit)
            time.sleep(2)
            if not b.open_more(urls[2:] + urls[:1]):
                res.fail(variant, f"{group}: a tab could not be opened")
                return
        else:
            b.start(urls)
        if front_title and watch(before, front_title, started, args.limit)[1] is None:
            res.fail(variant, f"{group}: the front page never showed its title")
            b.explain()
            return
        time.sleep(args.settle * 2)
        if not b.alive():
            res.fail(variant, f"{group}: the browser ended")
            return
        res.add(group, "memory_5_tabs_loaded_mb", variant, pss_mb(b.proc.pid)[0])
        time.sleep(args.idle)
        res.add(group, "memory_5_tabs_idle_mb", variant, pss_mb(b.proc.pid)[0])
    finally:
        b.close()


def speedometer(variant, args, res, port):
    b = Browser(variant, args)
    try:
        Quiet.score = None
        b.start([f"http://127.0.0.1:{port}/index.html?startAutomatically=true"])
        started = time.time()
        deadline = started + args.speedometer_limit
        while Quiet.score is None and time.time() < deadline and b.alive():
            time.sleep(1)
        try:
            res.add("local", "speedometer", variant, float(Quiet.score))
            print(f"  score {Quiet.score} after {time.time() - started:.0f} s", flush=True)
        except (TypeError, ValueError):
            why = "ran out of time" if b.alive() else "the browser ended"
            res.fail(variant, f"speedometer gave no score: {why} after {time.time() - started:.0f} s")
    finally:
        b.close()


REPORT = """<script>
(function wait() {
  const n = document.getElementById("result-number");
  const v = n && parseFloat(n.textContent);
  if (v > 0) fetch("/score", { method: "POST", body: String(v) }); else setTimeout(wait, 1000);
})();
</script>"""


def speedometer_copy(source):
    """A copy of Speedometer that sends its score back, so that nobody has to read it off the screen."""
    folder = os.path.join(tempfile.mkdtemp(prefix="bench-speedometer-"), "site")
    shutil.copytree(source, folder, ignore=shutil.ignore_patterns(".git", "node_modules"))
    index = os.path.join(folder, "index.html")
    with open(index, encoding="utf-8") as f:
        text = f.read()
    if 'id="result-number"' not in text:
        raise SystemExit("This Speedometer has no result-number element; the script needs updating.")
    with open(index, "w", encoding="utf-8") as f:
        f.write(text.replace("</body>", REPORT + "</body>"))
    return folder


# ---------------------------------------------------------------- what was measured, and on what

def size_mb(path):
    if os.path.isfile(path):
        return round(os.path.getsize(path) / 1e6, 1)
    total = 0
    for root, _, files in os.walk(path):
        for name in files:
            p = os.path.join(root, name)
            if not os.path.islink(p):
                total += os.path.getsize(p)
    return round(total / 1e6, 1)


def read_first(path, key):
    try:
        with open(path) as f:
            for line in f:
                if line.startswith(key):
                    return line.split(":" if ":" in line else "=", 1)[1].strip().strip('"')
    except OSError:
        pass
    return None


def version_of(program):
    try:
        out = subprocess.run([program, "--version"], capture_output=True, text=True, timeout=30).stdout.strip()
        return out.splitlines()[0] if out else None
    except (OSError, subprocess.TimeoutExpired):
        return None


def git_commit():
    out = subprocess.run(["git", "-C", HERE, "rev-parse", "HEAD"], capture_output=True, text=True)
    return out.stdout.strip() or None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--platelet", help="the AppImage or built program")
    p.add_argument("--platelet-version", help="what to call it in the report")
    p.add_argument("--firefox")
    p.add_argument("--zen")
    p.add_argument("--chromium")
    p.add_argument("--chromium-flag", action="append", default=[])
    p.add_argument("--variants", help="comma separated; all that can run by default")
    p.add_argument("--rounds", type=int, default=5)
    p.add_argument("--settle", type=float, default=5, help="seconds after loading before the first figure")
    p.add_argument("--idle", type=float, default=60, help="seconds between the two memory figures")
    p.add_argument("--limit", type=float, default=60, help="seconds a page may take")
    p.add_argument("--live", action="store_true", help="also measure five live sites, as a group apart")
    p.add_argument("--speedometer", help="folder holding a copy of Speedometer 3")
    p.add_argument("--speedometer-limit", type=float, default=900)
    p.add_argument("--speedometer-only", action="store_true", help="leave out start times and memory")
    p.add_argument("--unpacked", action="append", default=[], metavar="NAME=PATH", help="folder a package unpacks to")
    p.add_argument("--package", action="append", default=[], metavar="NAME=PATH", help="downloaded package file")
    p.add_argument("--seed", type=int, default=1, help="fixes the order of the variants")
    p.add_argument("--out", default=os.path.join(HERE, "out", "results.json"))
    args = p.parse_args()
    # Told to stop, leave through the `finally` blocks, so that no browser stays behind.
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))

    have = {"platelet": args.platelet, "firefox": args.firefox, "zen": args.zen, "chromium": args.chromium}
    wanted = args.variants.split(",") if args.variants else list(VARIANTS)
    variants = [v for v in wanted if have[VARIANTS[v][0]]]
    if not variants:
        raise SystemExit("No browser given.")
    if not shutil.which("xwininfo") or not os.environ.get("DISPLAY"):
        raise SystemExit("Needs xwininfo and an X display.")
    for kind, path in have.items():
        if path:
            have[kind] = shutil.which(path) or os.path.abspath(path)
    args.platelet, args.firefox, args.zen, args.chromium = (have[k] for k in ("platelet", "firefox", "zen", "chromium"))

    # The test pages are made, not kept in the repository.
    subprocess.run([sys.executable, os.path.join(HERE, "pages.py")], check=True)
    res = Results()
    server = serve(os.path.join(HERE, "pages"))
    urls = local_urls(server.server_address[1])
    speed = None
    if args.speedometer:
        copy = speedometer_copy(args.speedometer)
        atexit.register(shutil.rmtree, os.path.dirname(copy), ignore_errors=True)
        speed = serve(copy)
    order = random.Random(args.seed)
    started_at = datetime.datetime.now(datetime.timezone.utc)
    orders = []
    for round_no in range(1, args.rounds + 1):
        turn = variants[:]
        order.shuffle(turn)
        orders.append(turn)
        for variant in turn:
            print(f"round {round_no}/{args.rounds}: {variant}", flush=True)
            steps = [
                ("one tab", lambda: one_tab(variant, args, res, urls)),
                ("five tabs", lambda: five_tabs(variant, args, res, "local", [u for u, _ in urls], urls[0][1])),
            ]
            if args.live and VARIANTS[variant][1] is None:
                steps.append(("live sites", lambda: five_tabs(variant, args, res, "live", LIVE, None)))
            if variant == "platelet-light" or args.speedometer_only:
                steps.clear()
            if speed and variant in ("platelet", "platelet-light", "firefox", "zen", "chromium"):
                steps.append(("speedometer", lambda: speedometer(variant, args, res, speed.server_address[1])))
            for name, step in steps:
                try:
                    step()
                except Exception as e:  # one broken run must not lose all the others
                    res.fail(variant, f"{name}: {type(e).__name__}: {e}")

    sizes = {}
    for flag, pairs in [("package_mb", args.package), ("unpacked_mb", args.unpacked)]:
        for pair in pairs:
            name, path = pair.split("=", 1)
            sizes.setdefault(flag, {})[name] = size_mb(path)

    memory_kb = read_first("/proc/meminfo", "MemTotal")
    report = {
        "schema": 1,
        "status": "measured" if res.metrics else "waiting",
        "date": started_at.strftime("%Y-%m-%d"),
        "commit": os.environ.get("GITHUB_SHA") or git_commit(),
        "where": "GitHub Actions" if os.environ.get("GITHUB_ACTIONS") else "a local machine",
        "machine": {
            "cpu": read_first("/proc/cpuinfo", "model name"), "cores": os.cpu_count(),
            "memory_gb": round(int(memory_kb.split()[0]) / 1048576, 1) if memory_kb else None,
            "system": read_first("/etc/os-release", "PRETTY_NAME"), "kernel": platform.release(),
            "display": "X server without a graphics card" if os.environ.get("GITHUB_ACTIONS") else "X server",
        },
        "versions": {
            "platelet": args.platelet_version,
            "firefox": version_of(args.firefox) if args.firefox else None,
            "zen": version_of(args.zen) if args.zen else None,
            "chromium": version_of(args.chromium) if args.chromium else None,
        },
        "method": {"rounds": args.rounds, "settle_s": args.settle, "idle_s": args.idle, "seed": args.seed,
                   "order": orders, "memory": "PSS summed over the whole process tree"},
        "metrics": res.metrics,
        "sizes": sizes,
        "failures": res.failures,
    }
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w") as f:
        json.dump(report, f, indent=2)
        f.write("\n")
    print(f"written to {args.out}; {len(res.failures)} failures")
    return 0 if res.metrics else 1


if __name__ == "__main__":
    sys.exit(main())
