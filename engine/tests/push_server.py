#!/usr/bin/env python3
"""A push service for tests, on this computer only, and a site that uses it.

Speaks the two protocols of ../push.c: Mozilla's autopush (one WebSocket) and ntfy (a stream of JSON lines).
Usage: push_server.py PORT LOG. The service is ws://127.0.0.1:PORT/ and http://127.0.0.1:PORT/, the site is
http://127.0.0.1:PORT/site/. `GET /send?text=...` encrypts a message for the last subscription the site handed
in, as a site's server would (RFC 8291), and posts it to its endpoint."""
import base64, hashlib, json, os, socket, struct, sys, threading, time, urllib.parse, urllib.request, uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

unb64 = lambda t: base64.urlsafe_b64decode(t + '=' * (-len(t) % 4))
b64 = lambda b: base64.urlsafe_b64encode(b).decode().rstrip('=')
raw = lambda k: k.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
derive = lambda salt, secret, info, n: HKDF(hashes.SHA256(), n, salt, info).derive(secret)
SITE_KEY = b64(raw(ec.generate_private_key(ec.SECP256R1())))


def seal(text, p256dh, auth, salt=None, key=None):
    to, salt, key = unb64(p256dh), salt or os.urandom(16), key or ec.generate_private_key(ec.SECP256R1())
    shared = key.exchange(ec.ECDH(), ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), to))
    ikm = derive(unb64(auth), shared, b'WebPush: info\0' + to + raw(key), 32)
    cek, nonce = derive(salt, ikm, b'Content-Encoding: aes128gcm\0', 16), derive(salt, ikm, b'Content-Encoding: nonce\0', 12)
    return salt + struct.pack('>IB', 4096, 65) + raw(key) + AESGCM(cek).encrypt(nonce, text + b'\2', None)


log_lock, state = threading.Lock(), threading.Condition()
sockets, uaids, chans, kept, topics, waiting, sub = {}, {}, {}, {}, {}, [], None


def log(*a):
    with log_lock, open(sys.argv[2], 'a') as f: print(*a, file=f, flush=True)


SITE = '''<!doctype html><title>Site</title><body style="font:20px sans-serif;background:#fff"><button id=b style="font:24px sans-serif;width:400px;height:80px">Subscribe</button><p id=t>-</p><script>
const say=t=>{document.getElementById('t').textContent=t;fetch('/said?'+encodeURIComponent(t))};
const go=async()=>{try{await navigator.serviceWorker.register('/site/sw.js');const r=await navigator.serviceWorker.ready;
let s=await r.pushManager.getSubscription();const old=!!s;s??=await r.pushManager.subscribe({userVisibleOnly:true,applicationServerKey:'KEY'});
await fetch('/subscribed',{method:'POST',body:JSON.stringify(s)});say((old?'still ':'new ')+(s instanceof PushSubscription)+' '+new Uint8Array(s.getKey('p256dh')).length+' '+await r.pushManager.permissionState())}catch(e){say('failed '+e.name+': '+e.message)}};
document.getElementById('b').onclick=go;
if(location.hash=='#look')navigator.serviceWorker.ready.then(r=>r.pushManager.getSubscription()).then(s=>say('look '+(s?s.endpoint.length>0:null)));
if(location.hash=='#end')navigator.serviceWorker.ready.then(r=>r.pushManager.getSubscription()).then(s=>s.unsubscribe()).then(x=>say('ended '+x));
</script>'''.replace('KEY', SITE_KEY)
WORKER = '''self.addEventListener('install',e=>skipWaiting());self.addEventListener('activate',e=>e.waitUntil(clients.claim()));
self.addEventListener('push',e=>e.waitUntil((async()=>{const t=e.data?e.data.text():'(empty)';await fetch('/got?'+encodeURIComponent(t+' | tabs '+(await clients.matchAll({includeUncontrolled:true})).length+' | trusted '+e.isTrusted));
await self.registration.showNotification('News <b>',{body:t,tag:'one',icon:'/site/icon.png',data:{room:7}})})()));
self.addEventListener('notificationclick',e=>{e.notification.close();e.waitUntil(clients.openWindow('/site/room?'+e.notification.data.room))});'''


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a): pass

    def reply(self, body, kind='text/html', code=200):
        body = body if isinstance(body, bytes) else body.encode()
        self.send_response(code); self.send_header('Content-Type', kind); self.send_header('Content-Length', str(len(body))); self.end_headers(); self.wfile.write(body)

    def do_GET(self):
        path, _, query = self.path.partition('?')
        if self.headers.get('Upgrade', '').lower() == 'websocket': return self.autopush()
        if path.endswith('/json'): return self.ntfy(path[1:-5].split(','), query)
        if path == '/site/sw.js': return self.reply(WORKER, 'text/javascript')
        if path == '/site/icon.png': return self.reply(base64.b64decode('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg=='), 'image/png')
        if path in ('/said', '/got'): log(path[1:], urllib.parse.unquote(query)); return self.reply('')
        if path == '/state': return self.reply(json.dumps({'sockets': len(sockets), 'streams': len(waiting), 'channels': len(chans), 'kept': sum(map(len, kept.values()))}), 'application/json')
        if path == '/send':
            text = urllib.parse.parse_qs(query).get('text', [''])[0].encode()
            r = urllib.request.Request(sub['endpoint'], seal(text, sub['keys']['p256dh'], sub['keys']['auth']) if text else b'', {'Content-Encoding': 'aes128gcm', 'TTL': '60'}, method='POST')
            try: code = urllib.request.urlopen(r).status
            except urllib.error.HTTPError as e: code = e.code
            return self.reply(str(code))
        if path.startswith('/site/'): log('page', self.path); return self.reply(SITE)
        self.reply('', code=404)

    def do_POST(self):
        global sub
        body, path = self.rfile.read(int(self.headers.get('Content-Length', 0))), self.path.partition('?')[0]
        if path == '/subscribed': sub = json.loads(body); open(sys.argv[2] + '.sub', 'wb').write(body); log('subscribed', sub['endpoint'].split('/')[3]); return self.reply('')
        with state:
            if path.startswith('/wpush/'):
                ch = path[7:]
                if ch not in chans: return self.reply('', code=410)
                note = {'messageType': 'notification', 'channelID': ch, 'version': uuid.uuid4().hex}
                if body: note.update(data=b64(body), headers={'encoding': 'aes128gcm'})
                kept.setdefault(chans[ch], []).append(note)
                if chans[ch] in sockets: self.frame(sockets[chans[ch]], note)
            else:
                topics.setdefault(path[1:], []).append({'id': b64(os.urandom(9)).replace('-', 'x'), 'time': int(time.time()), 'event': 'message', 'topic': path[1:], 'message': base64.b64encode(body).decode(), 'encoding': 'base64'})
                state.notify_all()
        self.reply('', code=201)

    def ntfy(self, names, query):
        log('ntfy', len(names), query)
        since = urllib.parse.parse_qs(query).get('since', ['all'])[0]
        self.close_connection = True
        self.send_response(200); self.send_header('Content-Type', 'application/x-ndjson'); self.send_header('Connection', 'close'); self.end_headers()
        send = lambda x: (self.wfile.write((json.dumps(x) + '\n').encode()), self.wfile.flush())
        told, me = set(), object()
        waiting.append(me)
        try:
            send({'id': 'o', 'event': 'open', 'topic': ','.join(names)})
            while True:
                with state:
                    fresh = [m for n in names for m in topics.get(n, []) if m['id'] not in told]
                    old = [m['id'] for n in names for m in topics.get(n, [])]
                    if since in old: fresh = [m for m in fresh if old.index(m['id']) > old.index(since)]
                    if not fresh: state.wait(1)
                for m in fresh: told.add(m['id']); send(m)
                if not fresh: send({'id': 'k', 'event': 'keepalive', 'topic': 'x'})
        except OSError: pass
        finally: waiting.remove(me)

    @staticmethod
    def frame(sock, value):
        d = json.dumps(value).encode()
        sock.sendall(b'\x81' + (bytes([len(d)]) if len(d) < 126 else b'\x7e' + struct.pack('>H', len(d))) + d)

    def autopush(self):
        accept = base64.b64encode(hashlib.sha1((self.headers['Sec-WebSocket-Key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()).decode()
        self.close_connection = True
        self.wfile.write(f'HTTP/1.1 101 x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {accept}\r\n\r\n'.encode())
        me = None
        try:
            while True:
                a, b = self.rfile.read(2); n = b & 127
                if n == 126: n, = struct.unpack('>H', self.rfile.read(2))
                mask, d = self.rfile.read(4), self.rfile.read(n)
                d = bytes(c ^ mask[i % 4] for i, c in enumerate(d))
                if a & 15 == 8: break
                if a & 15 != 1: continue
                m = json.loads(d); kind = m['messageType']; log('ws', kind, m.get('code', ''), 'uaid' if m.get('uaid') else '')
                with state:
                    if kind == 'hello':
                        me = m.get('uaid') if m.get('uaid') in uaids else uuid.uuid4().hex
                        uaids[me] = True; sockets[me] = self.connection
                        self.frame(self.connection, {'messageType': 'hello', 'uaid': me, 'status': 200, 'use_webpush': True})
                        for note in kept.get(me, []): self.frame(self.connection, note)
                    elif kind == 'register':
                        chans[m['channelID']] = me
                        self.frame(self.connection, {'messageType': 'register', 'channelID': m['channelID'], 'status': 200, 'pushEndpoint': f'http://127.0.0.1:{sys.argv[1]}/wpush/{m["channelID"]}'})
                    elif kind == 'unregister':
                        chans.pop(m['channelID'], None); self.frame(self.connection, {'messageType': 'unregister', 'channelID': m['channelID'], 'status': 200})
                    elif kind == 'ack':
                        for u in m['updates']: kept[me] = [x for x in kept.get(me, []) if x['version'] != u['version']]
        except (OSError, ValueError): pass
        finally:
            with state:
                if me and sockets.get(me) is self.connection: del sockets[me]
            log('ws gone')


if __name__ == '__main__':
    # The site remembers its reader when this is started again.
    if os.path.exists(sys.argv[2] + '.sub'): sub = json.load(open(sys.argv[2] + '.sub'))
    ThreadingHTTPServer.daemon_threads = True
    ThreadingHTTPServer(('127.0.0.1', int(sys.argv[1])), Handler).serve_forever()
