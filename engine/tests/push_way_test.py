"""Whether the program that waits for push messages goes the way an extension sets, and no other.
push_way_test.py PATH/TO/platelet-push"""
import os, shutil, socket, subprocess, sys, tempfile, threading, time

def listen():
    s = socket.create_server(("127.0.0.1", 0)); s.settimeout(0.2); return s, s.getsockname()[1]

def collect(s, seen, stop, relay):
    while not stop.is_set():
        try: c, _ = s.accept()
        except OSError: continue
        c.settimeout(2)
        try:
            first = c.recv(300)
            if relay and first[:1] == b"\x05":
                c.sendall(b"\x05\x02" if 2 in first[2:2 + first[1]] else b"\x05\x00")
                more = c.recv(300)
                if more[:1] == b"\x01": c.sendall(b"\x01\x00"); seen.append(("login", more)); more = c.recv(300)
                seen.append(("to", more)); c.sendall(b"\x05\x05\x00\x01" + bytes(6))
            else: seen.append(("plain", first))
        except OSError: pass
        c.close()

def run(program, door):
    """What reached the push service directly, and what reached the relay."""
    room = tempfile.mkdtemp(prefix="pw"); stop = threading.Event(); direct, relayed = [], []
    service, port = listen(); relay, at = listen()
    for a in ((service, direct, stop, False), (relay, relayed, stop, True)): threading.Thread(target=collect, args=a, daemon=True).start()
    ear = socket.socket(socket.AF_UNIX); ear.bind(room + "/s"); ear.listen(1); ear.settimeout(10)
    env = {k: v for k, v in os.environ.items() if k not in ("PLATELET_PROXY", "PLATELET_DNS")}
    p = subprocess.Popen([program, room], env=env, stderr=subprocess.DEVNULL)
    try:
        wire, _ = ear.accept()
        lines = []
        if door == "relay": open(room + "/steer", "w").write(f"socks5://name:word@127.0.0.1:{at}")
        if door: lines.append(f"door {room}/steer")
        lines += [f"home {room}/push", f"service ws://127.0.0.1:{port}/", "push-ask 1 https://a.example key"]
        wire.sendall(("\n".join(lines) + "\n").encode()); time.sleep(3)
        alive = p.poll() is None
    finally:
        p.kill(); p.wait(); stop.set(); shutil.rmtree(room)
    return direct, relayed, port, alive

bad = 0
def check(name, ok):
    global bad; bad += not ok; print("ok  " if ok else "FAIL", name)
    if not ok: print("     directly", direct, "\n     through the relay", relayed, "\n     still running", alive)

program = sys.argv[1]
direct, relayed, port, alive = run(program, None)
check("without an extension it reaches the service itself", bool(direct) and not relayed)
direct, relayed, port, alive = run(program, "relay")
check("with one, the relay is asked for the service", any(k == "to" and v.endswith(port.to_bytes(2, "big")) for k, v in relayed))
check("with the relay's login", any(k == "login" and b"name" in v and b"word" in v for k, v in relayed))
check("and nothing goes there directly, though the relay refuses", not direct and alive)
direct, relayed, port, alive = run(program, "missing")
check("with no word from the extension nothing is sent", not direct and not relayed and alive)
sys.exit(bad > 0)
