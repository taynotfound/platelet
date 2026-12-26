// Gives pages of the engine for calls a push service, which Electron lacks: `PushManager` is there but
// refuses everybody. What a page asks goes to push.js, which takes the site from the engine and not from the
// page. Runs apart from the page; only the function below goes into the page's own world.
'use strict';
const { contextBridge, ipcRenderer, webFrame } = require('electron');

// Which words are wrong is answered by speller.js. The language named here is of no matter.
webFrame.setSpellCheckProvider('en-US', { spellCheck: (words, done) => { ipcRenderer.invoke('spell', words).then(done, () => done([])); } });

// The page's script stands still until the answer is there.
contextBridge.executeInMainWorld({
    func: (ask, late) => {
        let { prompt } = { prompt(message = '', preset = '') { return ask(`${message}`, `${preset}`); } };
        // In a frame Electron puts its own, which only refuses, in after this. The page may still put in another.
        Object.defineProperty(window, 'prompt', { get: () => prompt, set: value => { if (late) late = false; else prompt = value; }, enumerable: true, configurable: true });
    },
    args: [(text, preset) => ipcRenderer.sendSync('prompt', String(text), String(preset)), !process.isMainFrame],
});

// Frames inside a page ask for no push.
if (process.isMainFrame) contextBridge.executeInMainWorld({
    func: call => {
        if (!globalThis.PushManager || !globalThis.ServiceWorkerRegistration) return;
        // What stands between these two marks is also put into service workers, see push.js.
        /* make */
        const bytes = text => Uint8Array.from(atob(text.replace(/-/g, '+').replace(/_/g, '/')), c => c.charCodeAt(0)).buffer;
        const make = (s, drop) => {
            const fixed = value => ({ value, enumerable: true });
            return Object.create(PushSubscription.prototype, {
                endpoint: fixed(s.endpoint), expirationTime: fixed(null),
                options: fixed(Object.freeze({ userVisibleOnly: true, applicationServerKey: s.key ? bytes(s.key) : null })),
                getKey: fixed(name => name === 'p256dh' || name === 'auth' ? bytes(s[name]) : null),
                toJSON: fixed(() => ({ endpoint: s.endpoint, expirationTime: null, keys: { p256dh: s.p256dh, auth: s.auth } })),
                unsubscribe: fixed(async () => drop()),
            });
        };
        /* made */
        const fail = (name, text) => { throw new DOMException(text, name); };
        // A manager does not say whose it is, so that is noted when a page takes it.
        const owner = new WeakMap(), at = ServiceWorkerRegistration.prototype;
        const usual = Object.getOwnPropertyDescriptor(at, 'pushManager');
        Object.defineProperty(at, 'pushManager', { ...usual, get() { const m = usual.get.call(this); owner.set(m, this); return m; } });
        const ask = async (manager, what, key = '') => {
            const r = owner.get(manager);
            if (!r) throw new TypeError('Illegal invocation');
            const got = await call(what, r.scope, key);
            if (got.error) fail(...got.error);
            return got;
        };
        const current = (manager, s) => s ? make(s, async () => (await ask(manager, 'drop')).gone) : null;
        const put = (name, value) => Object.defineProperty(PushManager.prototype, name, { value, writable: true, enumerable: true, configurable: true });
        put('getSubscription', async function getSubscription() { return current(this, (await ask(this, 'get')).sub); });
        put('permissionState', async function permissionState() { return (await ask(this, 'state')).state; });
        put('subscribe', async function subscribe(options = {}) {
            if (!options?.userVisibleOnly) fail('NotAllowedError', 'Only pushes that show something are allowed (userVisibleOnly).');
            let key = options.applicationServerKey ?? '';
            if (typeof key !== 'string') key = btoa(String.fromCharCode(...new Uint8Array(key.buffer ?? key, key.byteOffset ?? 0, key.byteLength)));
            key = key.replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
            const r = owner.get(this);
            if (r && !r.active) fail('AbortError', 'There is no active service worker.');
            return current(this, (await ask(this, 'subscribe', key)).sub);
        });
    },
    args: [(what, scope, key) => ipcRenderer.invoke('push', String(what), String(scope), String(key))],
});
