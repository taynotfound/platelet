// Buttons on notifications, and push messages that are not text, in a real service worker: `electron engine/tests/push_note_test.js`
// on any screen. The site is a small server in here.
'use strict';
const { app, BrowserWindow } = require('electron'), http = require('http'), crypto = require('crypto'), fs = require('fs'), os = require('os'), path = require('path');
const { Push, make_keys } = require('../media/push.js');
const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'pn')), heard = [], said = [], bad = [];
app.setPath('userData', folder);

const worker = `addEventListener('install', () => skipWaiting());
const tell = x => fetch('/tell', { method: 'POST', body: JSON.stringify(x) });
addEventListener('push', e => e.waitUntil((async () => {
    await tell(['push', e.data ? [...new Uint8Array(e.data.arrayBuffer())] : null, e instanceof PushEvent, Notification.maxActions]);
    await registration.showNotification('Call', { body: 'Anna', data: { room: 7 }, actions: [{ action: 'yes', title: 'Take\\tit' }, { action: 'no', title: 'Decline' }, { action: 'x', title: 'Third' }] });
})()));
addEventListener('notificationclick', e => e.waitUntil(tell(['click', e.action, e.notification.data.room, e.notification.actions.length])));`;

const server = http.createServer((q, r) => {
    if (q.url === '/tell') { let b = ''; q.on('data', d => b += d).on('end', () => { heard.push(JSON.parse(b)); r.end(); }); return; }
    r.setHeader('content-type', q.url === '/sw.js' ? 'text/javascript' : 'text/html');
    r.end(q.url === '/sw.js' ? worker : '<!doctype html><title>x</title>');
});

function seal(text, keys) {
    const derive = (salt, secret, info, n) => Buffer.from(crypto.hkdfSync('sha256', secret, salt, info, n)), mine = crypto.createECDH('prime256v1'), salt = crypto.randomBytes(16);
    mine.generateKeys();
    const to = Buffer.from(keys.p256dh, 'base64url'), from = mine.getPublicKey();
    const ikm = derive(Buffer.from(keys.auth, 'base64url'), mine.computeSecret(to), Buffer.concat([Buffer.from('WebPush: info\0'), to, from]), 32);
    const c = crypto.createCipheriv('aes-128-gcm', derive(salt, ikm, 'Content-Encoding: aes128gcm\0', 16), derive(salt, ikm, 'Content-Encoding: nonce\0', 12)), size = Buffer.alloc(5);
    size.writeUInt32BE(4096); size[4] = 65;
    return Buffer.concat([salt, size, from, c.update(Buffer.concat([text, Buffer.from([2])])), c.final(), c.getAuthTag()]).toString('base64');
}
const check = (what, ok) => { console.log((ok ? 'ok   ' : 'BAD  ') + what); if (!ok) bad.push(what); };
const until = async f => { for (let i = 0; i < 160 && !f(); i++) await new Promise(r => setTimeout(r, 50)); return f(); };

app.whenReady().then(async () => {
    await new Promise(r => server.listen(0, '127.0.0.1', r));
    const origin = `http://127.0.0.1:${server.address().port}`, w = new BrowserWindow({ show: false });
    await w.loadURL(origin + '/');
    await w.webContents.executeJavaScript(`navigator.serviceWorker.register('/sw.js').then(() => navigator.serviceWorker.ready).then(() => 0)`);
    const p = new Push(folder, { say: l => said.push(l), known: () => true, picture: async () => '', find_page: () => 0,
        porter: async () => { const h = new BrowserWindow({ show: false }); await h.loadURL('about:blank'); return h.webContents; } });
    const s = { channel: 'c', endpoint: 'x', origin, scope: origin + '/', ...make_keys() };
    p.on = true; p.subs = [s];
    const send = async bytes => { heard.length = said.length = 0; p.line('push-msg', `c 1 aes128gcm ${seal(Buffer.from(bytes), s)}`); await until(() => said.some(l => l.startsWith('push-took'))); return heard[0]; };

    const text = await send(Buffer.from('gr\u00fcn'));
    check('a text arrives', text?.[0] === 'push' && Buffer.from(text[1]).toString() === 'gr\u00fcn');
    const raw = [0, 255, 254, 128, 10, 195], got = await send(raw);
    check('bytes that are no text arrive unharmed, in a real PushEvent', JSON.stringify(got?.[1]) === JSON.stringify(raw) && got[2] === true);
    check('a site may use two buttons', got?.[3] === 2);
    const note = said.find(l => l.startsWith('push-note '))?.split('\t') ?? [];
    check('both buttons are named, a third is not', note.length === 8 && note[5] === 'Take it' && note[6] === 'Decline');
    for (const [press, name] of [[' 1', 'no'], [' 0', 'yes'], ['', '']]) {
        heard.length = 0;
        p.line('push-click', note[7] + press);
        const click = await until(() => heard[0]);
        check(`pressing "${name}" is told to the site`, click?.[0] === 'click' && click[1] === name && click[2] === 7 && click[3] === 2);
    }
    if (bad.length) console.log(said.filter(l => l.startsWith('log')));
    app.exit(bad.length ? 1 : 0);
}).catch(e => { console.log('BAD  ' + e.stack); app.exit(1); });
app.on('quit', () => fs.rmSync(folder, { recursive: true, force: true }));
