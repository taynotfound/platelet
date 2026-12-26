// Web push for the engine for calls: which site has a subscription, the keys that open its messages, and
// handing a message to the site's service worker, with no tab of it open.
//
// The connection to the push service is not here but in ../push.c, a small program that runs as long as a
// site is subscribed, while this engine starts only when a message has come. That program and the push service
// see messages that only the keys kept here can open (RFC 8291).
'use strict';
const crypto = require('crypto'), fs = require('fs'), path = require('path'), { isUtf8 } = require('buffer');

const CURVE = 'prime256v1', b64 = b => Buffer.from(b).toString('base64url'), bin = t => Buffer.from(String(t), 'base64url');

function make_keys() {
    const pair = crypto.createECDH(CURVE);
    pair.generateKeys();
    return { priv: b64(pair.getPrivateKey()), p256dh: b64(pair.getPublicKey()), auth: b64(crypto.randomBytes(16)) };
}

// Whether a site's own key is a point on the curve, written out in full.
function good_key(text) {
    const raw = bin(text);
    if (raw.length !== 65 || raw[0] !== 4) return false;
    try { crypto.ECDH.convertKey(raw, CURVE, undefined, undefined, 'uncompressed'); return true; } catch { return false; }
}

const hkdf = (salt, secret, info, n) => Buffer.from(crypto.hkdfSync('sha256', secret, salt, info, n));

// Opens a message in the encoding aes128gcm (RFC 8188, with the keys of RFC 8291). Raises if it was not
// written for these keys.
function open_message(body, keys) {
    if (!body.length) return Buffer.alloc(0);
    if (body.length < 21 + 65 + 17) throw new Error('too short');
    const salt = body.subarray(0, 16), size = body.readUInt32BE(16), n = body[20], from = body.subarray(21, 21 + n);
    if (n !== 65 || size < 18) throw new Error('not a push message');
    const mine = crypto.createECDH(CURVE);
    mine.setPrivateKey(bin(keys.priv));
    const secret = hkdf(bin(keys.auth), mine.computeSecret(from), Buffer.concat([Buffer.from('WebPush: info\0'), bin(keys.p256dh), from]), 32);
    const key = hkdf(salt, secret, 'Content-Encoding: aes128gcm\0', 16), nonce = hkdf(salt, secret, 'Content-Encoding: nonce\0', 12);
    const rest = body.subarray(21 + n);
    // RFC 8291 allows one record only.
    if (rest.length > size || rest.length < 17) throw new Error('more than one record');
    const d = crypto.createDecipheriv('aes-128-gcm', key, nonce);
    d.setAuthTag(rest.subarray(rest.length - 16));
    const plain = Buffer.concat([d.update(rest.subarray(0, rest.length - 16)), d.final()]);
    let end = plain.length - 1;
    while (end >= 0 && plain[end] === 0) end--;
    if (end < 0 || plain[end] !== 2) throw new Error('bad padding');
    return plain.subarray(0, end);
}

const safe = origin => /^https:\/\//.test(origin) || /^http:\/\/(localhost|127\.0\.0\.1|\[::1\])(:\d+)?$/.test(origin);
const host = origin => new URL(origin).hostname;
const within = (url, origin) => { try { return new URL(url).origin === origin; } catch { return false; } };

// Electron shows no notifications of service workers, tells them of no click, and opens no page for them. So
// these are replaced in a worker before a message goes to it. `say` leads here.
const worker_script = (name, sub, make) => `{
const say = globalThis[${JSON.stringify(name)}]; delete globalThis[${JSON.stringify(name)}];
const tell = (what, value) => say(JSON.stringify([what, value]));
${make}
let sub = ${JSON.stringify(sub)}, clicked = false;
const put = (at, name, value) => Object.defineProperty(at.prototype, name, { value, writable: true, enumerable: true, configurable: true });
put(PushManager, 'getSubscription', async function getSubscription() { return sub && make(sub, async () => { tell('drop'); sub = null; return true; }); });
put(PushManager, 'subscribe', async function subscribe() { if (sub) return this.getSubscription(); throw new DOMException('Subscribe from a page of the site.', 'NotAllowedError'); });
put(PushManager, 'permissionState', async function permissionState() { return 'granted'; });
put(ServiceWorkerRegistration, 'showNotification', async function showNotification(title, o = {}) {
    let data = null;
    try { data = JSON.parse(JSON.stringify(o.data ?? null)); } catch { }
    tell('note', { title: String(title), body: String(o.body ?? ''), tag: String(o.tag ?? ''), icon: o.icon ? new URL(o.icon, location).href : '', data,
        actions: [...(o.actions ?? [])].slice(0, 2).map(a => ({ action: String(a.action), title: String(a.title) })) });
});
put(Clients, 'openWindow', async function openWindow(url) {
    if (!clicked) throw new DOMException('Only after a click on a notification.', 'InvalidAccessError');
    tell('open', new URL(url, location).href);
    return null;
});
put(WindowClient, 'focus', async function focus() { if (clicked) tell('front', this.url); return this; });
const fixed = value => ({ value, enumerable: true });
Object.defineProperty(Notification, 'maxActions', { value: 2, configurable: true });
// The protocol only carries text. Other messages go to the worker as an event of our own.
globalThis[${JSON.stringify(name + 'bytes')}] = async text => {
    const waits = [], e = new PushEvent('push', { data: Uint8Array.from(atob(text), c => c.charCodeAt(0)) });
    Object.defineProperty(e, 'waitUntil', fixed(p => { waits.push(p); }));
    dispatchEvent(e);
    await Promise.allSettled(waits);
};
globalThis[${JSON.stringify(name + 'click')}] = async (note, action) => {
    const waits = [], e = new ExtendableEvent('notificationclick');
    Object.defineProperties(e, { action: fixed(action), reply: fixed(null), waitUntil: fixed(p => { waits.push(p); }),
        notification: fixed(Object.create(Notification.prototype, { title: fixed(note.title), body: fixed(note.body), tag: fixed(note.tag), icon: fixed(note.icon), data: fixed(note.data), actions: fixed(note.actions), close: fixed(() => { }) })) });
    clicked = true;
    try { dispatchEvent(e); await Promise.allSettled(waits); } finally { clicked = false; }
};
}`;

class Push {
    // `h` is what main.js lends: say, known, ask, view_of, find_page, porter (makes a hidden page), session.
    constructor(folder, h) {
        this.h = h;
        this.file = path.join(folder, 'push.json');
        this.on = false;
        this.waiting = new Map(); // questions to the push service, by number
        this.seq = 0;
        this.workers = new Map(); // service workers listened to, by session
        this.queue = Promise.resolve();
        try { this.subs = JSON.parse(fs.readFileSync(this.file, 'utf8')); } catch { this.subs = []; }
        const text = fs.readFileSync(path.join(__dirname, 'page.js'), 'utf8');
        this.make = text.slice(text.indexOf('/* make */'), text.indexOf('/* made */'));
    }

    save() {
        if (!this.subs.length) { fs.rmSync(this.file, { force: true }); return; }
        fs.writeFileSync(this.file + '.new', JSON.stringify(this.subs), { mode: 0o600 });
        fs.renameSync(this.file + '.new', this.file);
    }

    allowed(origin) { return this.h.known('notifications', host(origin)) === true; }

    drop(s) {
        this.subs = this.subs.filter(x => x !== s);
        this.save();
        this.h.say(`push-drop ${s.channel}`);
    }

    // The subscription of a site, unless the reader has taken the right to notify away since.
    current(origin, scope) {
        const s = this.subs.find(x => x.origin === origin && x.scope === scope);
        if (s && !this.allowed(origin)) { this.drop(s); return null; }
        return s && this.on ? s : null;
    }

    // What a page asks. The site is the one the engine says the page is from.
    async asked(event, what, scope, key) {
        const no = (name, text) => ({ error: [name, text] });
        const v = this.h.view_of(event.sender), frame = event.senderFrame;
        if (!v || !frame || frame !== event.sender.mainFrame || !safe(frame.origin)) return no('NotAllowedError', 'Not for this page.');
        const origin = frame.origin;
        if (!within(scope, origin)) return no('SecurityError', 'That is another site.');
        // Messages come in through the usual session, so a container has none: its subscription would live outside it.
        const shut = v.alone || v.jar > 0;
        const shown = s => s && { endpoint: s.endpoint, p256dh: s.p256dh, auth: s.auth, key: s.key };
        if (what === 'get') return { sub: shown(shut ? null : this.current(origin, scope)) };
        if (what === 'state') { const k = shut ? false : this.h.known('notifications', host(origin)); return { state: k === undefined ? 'prompt' : k ? 'granted' : 'denied' }; }
        if (what === 'drop') { const s = shut ? null : this.current(origin, scope); if (s) this.drop(s); return { gone: !!s }; }
        if (what !== 'subscribe') return no('NotSupportedError', 'Unknown.');
        // Nothing of a private tab may outlive it. The words are those of a reader who said no, as a page is not told
        // that its tab is private.
        if (shut) return no('NotAllowedError', 'Registration failed - permission denied');
        if (!this.on) { this.h.say(`push-off ${v.id} ${host(origin)}`); return no('AbortError', 'Registration failed - push service not available'); }
        if (key && !good_key(key)) return no('InvalidAccessError', 'The applicationServerKey is not valid.');
        const old = this.current(origin, scope);
        if (old) return old.key === key ? { sub: shown(old) } : no('InvalidStateError', 'There is a subscription with another key.');
        if (this.subs.filter(s => s.origin === origin).length >= 8 || [...this.waiting.values()].some(w => w.origin === origin)) return no('AbortError', 'Too many at once.');
        if (!await this.h.ask(v, host(origin))) return no('NotAllowedError', 'Registration failed - permission denied');
        const got = await new Promise(done => {
            const n = ++this.seq, late = setTimeout(() => { this.waiting.delete(n); done({ why: 'The push service did not answer.' }); }, 25000);
            this.waiting.set(n, { origin, done: r => { clearTimeout(late); this.waiting.delete(n); done(r); } });
            this.h.say(`push-ask ${n} ${origin} ${key || '-'}`);
        });
        if (got.why) return no('AbortError', got.why);
        const s = { channel: got.channel, endpoint: got.endpoint, origin, scope, key, ...make_keys() };
        this.subs.push(s);
        this.save();
        return { sub: shown(s) };
    }

    // A line from the push service's side: true if it was one.
    line(verb, rest) {
        const word = rest.split(' ');
        switch (verb) {
            case 'push': this.on = rest === '1'; return true;
            // Which channels still stand. What is no longer among them has ended while this engine was off.
            case 'push-live': {
                const live = new Set(word), left = this.subs.filter(s => live.has(s.channel));
                if (left.length !== this.subs.length) { this.subs = left; this.save(); }
                return true;
            }
            case 'push-made': this.waiting.get(+word[0])?.done({ channel: word[1], endpoint: word[2] }); return true;
            case 'push-fail': this.waiting.get(+word[0])?.done({ why: word.slice(1).join(' ') || 'The push service refused.' }); return true;
            // One after another, so that a worker is not taken away under the next.
            case 'push-msg': this.queue = this.queue.then(() => this.message(...word)).catch(e => this.h.say('log push ' + e.message)).then(() => this.h.say(`push-took ${word[0]} ${word[1]}`)); return true;
            case 'push-click': this.queue = this.queue.then(() => this.click(rest)).catch(e => this.h.say('log push ' + e.message)).then(() => this.h.say('push-took - -')); return true;
        }
        return false;
    }

    async message(channel, id, encoding, body) {
        const s = this.subs.find(x => x.channel === channel);
        if (!s) { this.h.say(`push-drop ${channel}`); return; }
        if (!this.allowed(s.origin)) { this.drop(s); return; }
        if (body && encoding !== 'aes128gcm') throw new Error('unknown encoding ' + encoding);
        const plain = body ? open_message(Buffer.from(body, 'base64'), s) : Buffer.alloc(0);
        const w = await this.worker(s.origin, s.scope, s);
        if (!w) { this.drop(s); return; } // The site took its worker away, or its data was cleared.
        if (!isUtf8(plain)) {
            await Promise.race([w.run(`globalThis[${JSON.stringify(w.name + 'bytes')}](${JSON.stringify(plain.toString('base64'))})`), new Promise(r => setTimeout(r, 15000))]);
            return;
        }
        await w.send('ServiceWorker.deliverPushMessage', { origin: s.origin, registrationId: w.registration, data: plain.toString('utf8') });
        // The protocol does not say when the worker is done with it, only that it was told.
        await new Promise(r => setTimeout(r, 3000));
    }

    // `text` is what `told` gave along, and the number of the button if one was pressed.
    async click(text) {
        const [back, button] = text.split(' ');
        const { origin, scope, note } = JSON.parse(Buffer.from(back, 'base64').toString('utf8'));
        const s = this.subs.find(x => x.origin === origin && x.scope === scope);
        if (!s || !this.allowed(origin)) return;
        const w = await this.worker(origin, scope, s);
        if (!w) return;
        w.clicked = true;
        await Promise.race([w.run(`globalThis[${JSON.stringify(w.name + 'click')}](${JSON.stringify(note)}, ${JSON.stringify(note.actions?.[button]?.action ?? '')})`), new Promise(r => setTimeout(r, 15000))]);
        w.clicked = false;
    }

    // Starts the service worker for a scope, if it is not running, and puts our script into it.
    async worker(origin, scope, sub) {
        const d = await this.porter();
        const reg = () => [...d.regs.values()].find(r => r.scopeURL === scope && !r.isDeleted);
        for (let i = 0; !reg() && i < 20; i++) await new Promise(r => setTimeout(r, 50));
        const registration = reg()?.registrationId;
        if (!registration) return null;
        const running = () => [...d.versions.values()].find(v => v.registrationId === registration && v.status === 'activated' && v.runningStatus === 'running' && v.targetId);
        if (!running()) await d.send('ServiceWorker.startWorker', { scopeURL: scope });
        for (let i = 0; !running() && i < 200; i++) await new Promise(r => setTimeout(r, 50));
        const target = running()?.targetId;
        if (!target) throw new Error('the service worker does not start');
        const known = [...this.workers.values()].find(w => w.target === target);
        if (known) return known;
        const { sessionId } = await d.send('Target.attachToTarget', { targetId: target, flatten: true });
        const w = { target, registration, origin, scope, clicked: false, notes: 0, name: 'p' + crypto.randomBytes(8).toString('hex'), send: d.send };
        w.run = expression => d.send('Runtime.evaluate', { expression, awaitPromise: true }, sessionId).then(r => { if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || 'script'); });
        this.workers.set(sessionId, w);
        await d.send('Runtime.enable', {}, sessionId);
        await d.send('Runtime.addBinding', { name: w.name }, sessionId);
        const { priv, ...shown } = sub;
        await w.run(worker_script(w.name, shown, this.make));
        return w;
    }

    // A hidden, empty page whose protocol connection reaches the service workers. Gone when the engine is.
    async porter() {
        if (this.carrier) return this.carrier;
        const wc = await this.h.porter(), d = { regs: new Map(), versions: new Map(), send: (m, p, session) => wc.debugger.sendCommand(m, p, session) };
        wc.debugger.attach('1.3');
        wc.debugger.on('message', (e, method, p, session) => {
            if (method === 'ServiceWorker.workerRegistrationUpdated') for (const r of p.registrations) d.regs.set(r.registrationId, r);
            if (method === 'ServiceWorker.workerVersionUpdated') for (const v of p.versions) d.versions.set(v.versionId, v);
            if (method === 'Target.detachedFromTarget') this.workers.delete(p.sessionId);
            if (method === 'Runtime.bindingCalled') { const w = this.workers.get(session); if (w && p.name === w.name) this.told(w, p.payload).catch(() => { }); }
        });
        await d.send('ServiceWorker.enable');
        return this.carrier = d;
    }

    // A service worker shows a notification or answers a click. It is a page's program: the site is ours to name.
    async told(w, payload) {
        if (payload.length > 200000) return;
        const [what, value] = JSON.parse(payload), s = this.subs.find(x => x.origin === w.origin && x.scope === w.scope);
        if (!s || !this.allowed(w.origin)) return;
        if (what === 'drop') return this.drop(s);
        if (what === 'open' && w.clicked && /^https?:\/\//i.test(value)) return this.h.say(`push-open ${new URL(value).href}`);
        if (what === 'front' && w.clicked) { const id = this.h.find_page(String(value), w.origin); return id ? this.h.say(`push-front ${id}`) : undefined; }
        if (what !== 'note') return;
        // A worker that shows one after another without end is stopped for a while.
        if (++w.notes > 20) return;
        setTimeout(() => { w.notes--; }, 60000);
        const flat = (t, n) => String(t ?? '').slice(0, n).replace(/\\/g, '\\\\').replace(/\r?\n/g, '\\n').replace(/\t/g, ' ');
        const note = { title: String(value.title).slice(0, 300), body: String(value.body).slice(0, 2000), tag: String(value.tag).slice(0, 200), icon: String(value.icon).slice(0, 2000), data: value.data,
            actions: (Array.isArray(value.actions) ? value.actions : []).slice(0, 2).map(a => ({ action: String(a?.action).slice(0, 200), title: String(a?.title).slice(0, 60) })) };
        const icon = await this.h.picture(note.icon).catch(() => '');
        const back = Buffer.from(JSON.stringify({ origin: w.origin, scope: w.scope, note })).toString('base64');
        this.h.say(`push-note ${host(w.origin)}\t${flat(note.title, 300)}\t${flat(note.body, 1000)}\t${flat(note.tag, 200)}\t${icon}\t${[0, 1].map(i => flat(note.actions[i]?.title, 60)).join('\t')}\t${back}`);
    }
}

module.exports = { Push, make_keys, good_key, open_message };
