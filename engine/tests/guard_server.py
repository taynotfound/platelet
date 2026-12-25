"""Several sites on this computer, to see what an engine really sends to them.

guard_server.py PORT LOG [cert.pem]: serves on PORT, on PORT+1 (only its connections matter) and as a proxy on
PORT, so that any name leads here. Each line of LOG is one request as JSON. With a certificate, CONNECT is
answered by a TLS server of its own; without one it is hung up on.
"""
import http.server, json, socket, socketserver, ssl, sys, threading, time

PORT, LOG = int(sys.argv[1]), open(sys.argv[2], 'a', buffering=1)
CERT = sys.argv[3] if len(sys.argv) > 3 else None
lock = threading.Lock()


def note(**what):
    with lock:
        LOG.write(json.dumps({'at': round(time.time(), 2), **what}) + '\n')


# What a frame of the tracker finds of its own, and what it leaves there.
FRAME = '''<!doctype html><script>
(async () => {
  const out = { top: location.search, cookie: document.cookie, error: '' };
  try { out.local = localStorage.getItem('id'); if (!out.local) localStorage.setItem('id', Math.random().toString(36).slice(2)); } catch (e) { out.error = String(e); }
  document.cookie = 'js=' + Math.random().toString(36).slice(2) + '; max-age=99999';
  out.after = document.cookie;
  await fetch('/report', { method: 'POST', body: JSON.stringify(out) });
})();

// The way a sign-in in a frame asks for its cookies.
onclick = () => fetch('/clicked') && (document.requestStorageAccess ? document.requestStorageAccess() : Promise.reject('none')).then(() => 'yes', e => 'no ' + e).then(said =>
    fetch('/quiet').then(() => fetch('/asked', { method: 'POST', body: JSON.stringify({ said, cookie: document.cookie }) })));
</script>frame'''

PAGE = '''<!doctype html><meta charset=utf-8><title>%(host)s</title>%(policy)s
<link rel="dns-prefetch" href="http://names.test/"><link rel="preconnect" href="http://127.0.0.1:%(next)d/">
<link rel="prefetch" href="//%(other)s/prefetched"><link rel="prerender" href="//%(other)s/prerendered">
<h1>%(host)s</h1><p>%(text)s</p>
<img src="//%(other)s/pixel.gif?a=1" width=1 height=1><script src="//%(other)s/script.js"></script>
<iframe src="//%(other)s/frame?in=%(host)s"></iframe>
<a id=link href="//%(other)s/landing?x=1" ping="//%(other)s/ping">link</a>
<script>
fetch('//%(other)s/fetched?deep=1', { credentials: 'include', mode: 'cors' }).catch(() => 0);
navigator.sendBeacon && navigator.sendBeacon('//%(other)s/beacon', 'x');
fetch('/seen', { method: 'POST', body: JSON.stringify({ referrer: document.referrer, cookie: document.cookie, langs: navigator.languages, ua: navigator.userAgent, gpc: navigator.globalPrivacyControl }) });
</script>'''


class Site(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    safe = False

    def log_message(self, *a): pass

    def do_CONNECT(self):
        note(host=self.path, method='CONNECT', path='', headers={})
        if not CERT:
            self.close_connection = True
            return
        self.wfile.write(b'HTTP/1.1 200 OK\r\n\r\n')
        self.wfile.flush()
        how = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        how.load_cert_chain(CERT)
        try:
            wire = how.wrap_socket(self.connection, server_side=True)
            type('Safe', (Site,), {'safe': True})(wire, self.client_address, self.server)
        except Exception as e:
            note(host=self.path, method='TLS', path=str(e), headers={})
        self.close_connection = True

    def answer(self):
        size = int(self.headers.get('Content-Length') or 0)
        body = self.rfile.read(size).decode('utf8', 'replace') if size else ''
        path = self.path
        if path.startswith('http://'):
            path = '/' + path.split('://', 1)[1].partition('/')[2]
        host = self.headers.get('Host', '')
        note(host=host, method=self.command, path=path, safe=self.safe, body=body[:4000], headers={k: v for k, v in self.headers.items()})
        self.reply(host, path)

    do_GET = do_POST = do_HEAD = do_OPTIONS = answer

    def reply(self, host, path):
        port = f':{PORT}' if ':' in host else ''
        other = f'tracker.{"localhost" if port else "test"}{port}'
        code, kind, more, text = 200, 'text/html; charset=utf-8', [], ''
        name = path.partition('?')[0]
        if name == '/frame': text = FRAME
        elif name == '/pixel.gif':
            kind = 'image/gif'
            text = b'GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff!\xf9\x04\x01\x00\x00\x00\x00,\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02D\x01\x00;'
        elif name.endswith('.js'): kind, text = 'text/javascript', '/* nothing */'
        elif name == '/bounce': code, more = 302, [('Location', path.split('to=')[1])]
        elif name == '/quiet': text = f'<title>quiet</title><p>{"Only words here. " * 60}</p>'
        elif name.startswith('/file/'):
            with open(f'{sys.path[0]}/{name[6:].replace("/", "")}') as f: text = f.read()
        elif name in ('/report', '/seen', '/fetched', '/beacon', '/ping'): text = 'ok'
        elif name == '/plain': text = '<title>plain</title>plain'
        else: text = PAGE % {'host': host, 'other': other, 'next': PORT + 1, 'text': 'Words to read. ' * 40, 'policy': '<meta name=referrer content=unsafe-url>' if name == '/loud' else ''}
        if isinstance(text, str): text = text.encode()
        self.send_response(code)
        for k, v in more: self.send_header(k, v)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(text)))
        self.send_header('Cache-Control', 'max-age=600' if name.endswith('.js') else 'no-store')
        if self.headers.get('Origin'):
            self.send_header('Access-Control-Allow-Origin', self.headers['Origin'])
            self.send_header('Access-Control-Allow-Credentials', 'true')
        if 'http=' not in (self.headers.get('Cookie') or ''):
            self.send_header('Set-Cookie', f'http={host.split(".")[0]}-{time.time_ns() % 100000}; Path=/; Max-Age=99999')
            self.send_header('Set-Cookie', f'wide={host.split(".")[0]}-{time.time_ns() % 100000}; Path=/; Max-Age=99999; SameSite=None; Secure')
            self.send_header('Set-Cookie', f'open={host.split(".")[0]}-{time.time_ns() % 100000}; Path=/; Max-Age=99999; SameSite=None')
        self.end_headers()
        if self.command != 'HEAD': self.wfile.write(text)


class Many(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True

    def handle_error(self, *a): pass


def door():
    # A bare connection, as a preconnect makes one, sends nothing.
    s = socket.create_server(('127.0.0.1', PORT + 1))
    while True:
        c, _ = s.accept()
        note(host=f'127.0.0.1:{PORT + 1}', method='OPENED', path='', headers={})
        c.close()


if __name__ == '__main__':
    threading.Thread(target=door, daemon=True).start()
    Many(('127.0.0.1', PORT), Site).serve_forever()
