"""Starts one engine in a home of its own and speaks to it, for guard_test.py.

Set PLATELET_ENGINE to the built `engine` folder, WEBKIT_ROOT as for a build, and for the engine for calls
PLATELET_MEDIA to its folder. A display is needed; DISPLAY names it.
"""
import json, os, select, shutil, signal, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
BUILT = os.environ['PLATELET_ENGINE']


def trusted(home, calls):
    """A certificate for *.test, and what makes the engine take it: (file, environment). The engines have no
    switch for this, so trust.c is loaded ahead of one and the other is started by a script of ours."""
    run = lambda *a: subprocess.run(a, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    at = home + '/trust'
    os.makedirs(at, exist_ok=True)
    open(at + '/ext', 'w').write('subjectAltName=DNS:*.test,' + ','.join(f'DNS:{n}.test' for n in ('one', 'two', 'tracker', 'shop', 'login', 'hop')))
    run('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', at + '/ca.key', '-out', at + '/ca.pem', '-days', '2', '-subj', '/CN=Platelet test')
    run('openssl', 'req', '-newkey', 'rsa:2048', '-nodes', '-keyout', at + '/key', '-out', at + '/ask', '-subj', '/CN=one.test')
    run('openssl', 'x509', '-req', '-in', at + '/ask', '-CA', at + '/ca.pem', '-CAkey', at + '/ca.key', '-CAcreateserial', '-days', '2', '-extfile', at + '/ext', '-out', at + '/cert')
    open(at + '/both', 'w').write(open(at + '/key').read() + open(at + '/cert').read())
    if calls:
        # The cage lets the engine see no folder but its own, so the script has to be in a copy of that.
        own = home + '/engine'
        subprocess.run(['cp', '-al', os.environ['PLATELET_MEDIA'], own], check=True)
        os.rename(own + '/electron', own + '/electron-real')
        open(own + '/electron', 'w').write(f'#!/bin/sh\nexec {own}/electron-real --ignore-certificate-errors "$@"\n')
        os.chmod(own + '/electron', 0o700)
        return at + '/both', {'PLATELET_MEDIA': own}
    run(os.environ.get('CC', 'cc'), '-shared', '-fPIC', '-o', at + '/trust.so', HERE + '/trust.c')
    return at + '/both', {'LD_PRELOAD': at + '/trust.so', 'GUARD_CA': at + '/ca.pem'}


class Sites:
    """The server of guard_server.py, and what it has seen."""

    def __init__(self, port, cert=None):
        self.port, self.log = port, tempfile.mktemp(prefix='guard-log')
        self.p = subprocess.Popen([sys.executable, HERE + '/guard_server.py', str(port), self.log] + ([cert] if cert else []))
        for _ in range(50):
            try:
                socket.create_connection(('127.0.0.1', port), 1).close()
                break
            except OSError:
                time.sleep(0.1)

    def seen(self, **want):
        lines = [json.loads(l) for l in open(self.log)] if os.path.exists(self.log) else []
        return [l for l in lines if all(l.get(k) == v for k, v in want.items())]

    def at(self, path):
        return [l for l in self.seen() if l['path'].startswith(path)]

    def clear(self):
        open(self.log, 'w').close()

    def close(self):
        self.p.kill()
        self.p.wait()
        os.path.exists(self.log) and os.remove(self.log)


class Engine:
    def __init__(self, home, calls=False, env=None):
        self.home, self.lines, self.rest = home, [], b''
        os.makedirs(home + '/config', exist_ok=True)
        self.dir = tempfile.mkdtemp(prefix='guard')
        door = socket.socket(socket.AF_UNIX)
        door.bind(self.dir + '/s')
        door.listen(1)
        e = dict({k: v for k, v in os.environ.items() if k != 'WAYLAND_DISPLAY'}, HOME=home, XDG_CONFIG_HOME=home + '/config', XDG_DATA_HOME=home + '/data',
                 XDG_CACHE_HOME=home + '/cache', DBUS_SESSION_BUS_ADDRESS='unix:path=/nonexistent', PLATELET_MUTE='1', PLATELET_DEBUG='1', **(env or {}))
        self.err = open(home + '/err', 'w')
        self.p = subprocess.Popen([BUILT + ('/media/run.sh' if calls else '/run.sh'), self.dir], env=e, stderr=self.err, stdout=self.err, start_new_session=True)
        door.settimeout(20)
        self.wire = door.accept()[0]
        self.wait('ready', 25)
        self.say('size 1000 700')

    def say(self, line):
        # With GUARD_JAR=1 every usual tab is one of the first container instead, which must change nothing.
        if os.environ.get('GUARD_JAR') and line.startswith('load '): line = 'load-c1' + line[4:]
        self.wire.sendall((line + '\n').encode())

    def wait(self, until=None, secs=5):
        """Reads lines until one starts with UNTIL, which it returns, or the time is up."""
        end = time.time() + secs
        while time.time() < end:
            if not select.select([self.wire], [], [], max(0, end - time.time()))[0]: break
            got = self.wire.recv(65536)
            if not got: break
            self.rest += got
            hit = None
            while b'\n' in self.rest:
                line, self.rest = self.rest.split(b'\n', 1)
                line = line.decode('utf8', 'replace')
                if line.startswith('frame'): self.say('ack')
                else:
                    self.lines.append(line)
                    if until and line.startswith(until): hit = line
            if hit: return hit
        return None

    def open(self, url, tab=1, secs=8, private=False, rest=1.2):
        self.say(f'load{"-private" if private else ""} {tab} {url}')
        self.say(f'show {tab}')
        got = self.wait(f'done {tab}', secs)
        self.wait(None, rest)
        return got

    def js(self, code, tab=1):
        self.say(f'js {tab} ' + ' '.join(code.split('\n')))
        got = self.wait(f'js {tab}', 6)
        return got and got.split(' ', 3)[-1]

    def close(self):
        try: self.say('quit')
        except OSError: pass
        try: self.p.wait(6)
        except subprocess.TimeoutExpired: pass
        try: os.killpg(self.p.pid, signal.SIGKILL)
        except ProcessLookupError: pass
        self.p.wait()
        self.wire.close()
        shutil.rmtree(self.dir, ignore_errors=True)
