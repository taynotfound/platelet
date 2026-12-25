// Passkeys in the engine for calls: what `keys.c` does in the other one, with the same scripts in the page and the
// same lines to the browser, which are described there. What differs is where the facts come from:
//  - Which frame asks, its origin and those of the pages around it are Chromium's own, known in this process. The
//    message comes by a way that belongs to one frame, so no page can speak for another.
//  - Whether the pages around a frame let it use passkeys is asked of Chromium's permission policy, in our own world
//    beside the page, where pages cannot reach.
// Chromium's own passkeys are switched off. They have no card, and a page can get at them through an empty frame,
// where no script of ours runs.
// This engine may not touch security keys: `passkey VIEW SEQ\tlend\tLINE` has the other engine ask them (LINE is what
// `platelet-key` wants to hear), and the result comes back as `passkey-key SEQ\tLINE`.
'use strict';
const crypto = require('crypto'), fs = require('fs'), path = require('path');
const { ipcMain, session } = require('electron');

const HOST = /^[a-z0-9._-]{1,253}$/, B64 = /^[A-Za-z0-9_-]*$/;
const url64 = data => Buffer.from(data).toString('base64url');
const refuse = (id, error, why) => JSON.stringify({ id, error, why });

// The page's origin and its host, if pages like it may have passkeys.
function place(origin) {
    let u;
    try { u = new URL(origin); } catch { return null; }
    const h = u.hostname, near = h === 'localhost' || h.endsWith('.localhost');
    if (u.origin !== origin || !HOST.test(h) || /^[0-9.]+$/.test(h) || !(u.protocol === 'https:' || (near && u.protocol === 'http:'))) return null;
    return { origin, host: h };
}

// Chromium knows which domains nobody can own, such as co.uk, but tells only by not taking a cookie for them. The
// jar for that is in memory and holds nothing else.
async function ownable(host, site) {
    const jar = session.fromPartition('passkey-names').cookies, url = `https://${host}/`;
    try { await jar.set({ url, domain: site, name: 'a', value: 'a' }); } catch { return false; }
    jar.remove(url, 'a').catch(() => { });
    return true;
}

// Whether a page on `host` may speak for `site`. Only a domain somebody can register has a dot.
const speaks_for = async (host, site) => host === site || (site.includes('.') && !site.startsWith('.') && host.endsWith('.' + site) && await ownable(host, site));

// Characters that turn the direction of text around could make the card say something else.
const plain = text => [...String(text ?? '')].filter(c => !/[\p{Cc}\p{Cs}\u200e\u200f\u2028-\u202e\u2066-\u2069]/u.test(c)).slice(0, 120).join('').replace(/\\/g, '\\\\');

// The CBOR map { "fmt": "none", "attStmt": {}, "authData": data } around what the vault made.
function attestation(data) {
    const d = Buffer.from(data, 'base64url');
    return url64(Buffer.concat([Buffer.from('\xa3\x63fmt\x64none\x67attStmt\xa0\x68authData\x59', 'latin1'), Buffer.from([d.length >> 8, d.length & 255]), d]));
}

// `tools`: `say` to the browser, `view` that a page belongs to, `front` whether a view is on screen, `number` for the
// next request, and `dir`, a folder of this run.
module.exports = ({ say, view, front, number, dir }) => {
    const open = [], file = path.join(dir, 'passkeys-page.js');
    let level = 0;

    // Puts the scripts of the other engine into one file that Chromium runs beside each page.
    function allow(n) {
        if (n === level) return;
        level = n;
        let page, relay;
        try { [page, relay] = ['keys.js', 'keyrelay.js'].map(f => fs.readFileSync(path.join(__dirname, '..', f), 'utf8')); } catch { level = 0; return; }
        fs.writeFileSync(file, `const { contextBridge, ipcRenderer } = require('electron');
const policy = document.permissionsPolicy || document.featurePolicy, may = what => policy.allowsFeature('publickey-credentials-' + what);
const webkit = { messageHandlers: { passkey: { postMessage: text => ipcRenderer.invoke('passkey', text, { get: may('get'), create: may('create') }) } } };
${relay}
contextBridge.executeInMainWorld({ func: function (vault) {\n${page}\n}, args: [${n > 1}] });\n`, { mode: 0o600 });
    }

    function settle(r, text) {
        const at = open.indexOf(r);
        if (at < 0) return;
        open.splice(at, 1);
        clearTimeout(r.timer);
        r.reply(text);
    }
    // Lets go of requests, and has the browser take their card away.
    function drop(which, text = '{}') { for (const r of open.filter(which)) { settle(r, text); say(`passkey ${r.view} ${r.seq}\tgone`); } }

    async function take(v, frame, said, may, ask) {
        const id = Number(ask.id) | 0, make = ask.kind === 'create', quiet = !make && ask.quiet === true, touched = said.touched === true;
        const no = (error, why) => refuse(id, error, why);
        if (!make && ask.kind !== 'get') return '{}';
        const here = place(frame.origin), around = [];
        for (let f = frame.parent; f; f = f.parent) around.push(f.origin);
        const all = around.map(place), top = all.at(-1);
        if (!level || !here || said.origin !== here.origin || said.secure !== true || all.includes(null)) return no(around.length ? 'NotAllowedError' : 'SecurityError', 'Passkeys are not available to this page.');
        if (may?.[make ? 'create' : 'get'] !== true) return no('NotAllowedError', around.length ? 'The page around this frame does not let it use passkeys.' : 'This page has switched passkeys off for itself.');
        const text = name => typeof ask[name] === 'string' ? ask[name] : '';
        const site = ask.given === true ? text('site').toLowerCase() : here.host, list = text('list'), algs = text('algs'), user = text('userId');
        if (!HOST.test(site) || !await speaks_for(here.host, site)) return no('SecurityError', 'This page may not use passkeys of that site.');
        const challenge = text('challenge');
        if (!challenge || challenge.length > 4096 || !B64.test(challenge) || list.length > 40000 || !/^[A-Za-z0-9_ -]*$/.test(list) || !/^[0-9 -]{0,200}$/.test(algs) || !B64.test(user) || user.length > 86 || (make && !user)) return no('NotAllowedError', 'The request is too large.');
        // That took a moment, in which the page may have left.
        try { if (frame.detached || frame.origin !== here.origin) return '{}'; } catch { return '{}'; }
        if (!front(v) && !quiet) return no('NotAllowedError', 'The page is not in front.');
        const cross = around.some(o => o !== here.origin);
        if (make && cross && !touched) return no('NotAllowedError', 'Nothing was clicked in this frame.');
        // One question is free. After that the reader has to have done something on the page. A quiet request is no
        // question yet.
        if (!quiet && !touched && v.passkey_asked) return no('NotAllowedError', 'Nothing was clicked.');
        if (!quiet) v.passkey_asked = true;
        for (const old of open.filter(r => r.quiet === quiet && (!quiet || r.view === v.id))) drop(r => r === old, refuse(old.id, 'NotAllowedError', 'Another request took its place.'));

        const client = JSON.stringify({ type: make ? 'webauthn.create' : 'webauthn.get', challenge, origin: here.origin, crossOrigin: cross, ...(cross ? { topOrigin: top.origin } : {}) });
        const hash = url64(crypto.createHash('sha256').update(client).digest());
        const upto = (name, most) => Math.min(Math.max(Number(ask[name]) | 0, 0), most);
        // A list that names only kinds of keys we do not know fits none of ours, which is not the same as no list.
        const ids = ask.strangers === true ? '-' : list, proof = upto('proof', 2), stay = upto('stay', 2), direct = +(ask.direct === true);
        const who = make ? '\t' + [user, plain(ask.user), plain(ask.shown), plain(ask.name)].join('\t') : '';
        return new Promise(reply => {
            const r = { seq: number(), view: v.id, frame, id, make, quiet, client, reply, where: `${frame.processId} ${frame.routingId}` };
            r.ask = `${make ? 'make' : 'get'} ${site}\t${hash}\t${ids}\t${proof}` + (make ? `${who}\t${algs}\t${stay}\t${direct}` : '');
            open.push(r);
            // Long enough to unlock the vault, which may take a code from elsewhere.
            const wait = Number(ask.wait) || 0;
            if (!quiet) r.timer = setTimeout(() => drop(x => x === r, no('NotAllowedError', 'The request timed out.')), wait > 0 ? Math.min(Math.max(wait, 120000), 600000) : 300000);
            say(`passkey ${v.id} ${r.seq}\t${make ? 'new' : quiet ? 'quiet' : 'get'}\t${+(proof === 2)}\t${site}\t${here.host}\t${hash}\t${ids}\t${upto('where', 2)}` + (make ? `${who}\t${+(stay > 0)}\t${direct}` : '') + `\t${cross ? top.host : ''}`);
        });
    }

    ipcMain.handle('passkey', async (e, text, may) => {
        const frame = e.senderFrame, v = view(e.sender);
        let said, ask;
        try { said = JSON.parse(text); ask = said.ask ? JSON.parse(said.ask) : null; } catch { return '{}'; }
        if (!frame || !v || !said) return '{}';
        const mine = r => r.frame === frame;
        if (ask?.kind === 'abort') { drop(r => mine(r) && r.id === ask.id); return '{}'; }
        if (ask) return take(v, frame, said, may, ask);
        if (said.left) drop(mine);
        else if ('field' in said && front(v)) for (const r of open) if (r.quiet && mine(r)) say(`passkey ${v.id} ${r.seq}\tfield\t${+!!said.field}\t${+!!said.touched}`);
        return '{}';
    });

    const base64 = (parts, n) => parts.length === n && parts.every(p => B64.test(p) && p.length <= 16000);
    const made = (r, credential, data, whole, key, alg, ways, stays, outside) => settle(r, JSON.stringify({ id: r.id, credential, data, key, attestation: whole, client: url64(r.client), alg, ways, stays, outside }));
    const signed = (r, [credential, data, signature, handle], outside) => settle(r, JSON.stringify({ id: r.id, credential, data, signature, handle, client: url64(r.client), outside }));
    const held = r => settle(r, refuse(r.id, 'InvalidStateError', 'There is a passkey for this account already.'));

    return {
        allow,
        // What a window needs, so that the scripts run in all its frames.
        prefs: () => level ? { preload: file, nodeIntegrationInSubFrames: true } : {},
        dress(v) {
            // Browser-side, for all frames of this window: Chromium looks for passkeys on devices that do not exist.
            v.wc.debugger.sendCommand('WebAuthn.enable', { enableUI: false }).catch(() => { });
            v.wc.on('did-navigate', () => { v.passkey_asked = false; drop(r => r.view === v.id); });
            v.wc.on('did-frame-navigate', (e, url, code, status, main, process, routing) => drop(r => r.view === v.id && r.where === `${process} ${routing}`));
            v.wc.on('render-process-gone', () => drop(r => r.view === v.id));
            v.win.on('closed', () => drop(r => r.view === v.id));
        },
        run(verb, rest) {
            const [seq, ...p] = rest.split('\t'), r = open.find(x => x.seq === +seq), word = p[0] ?? '';
            if (!r) return;
            if (verb === 'passkey-way') { if (word) say(`passkey ${r.view} ${r.seq}\tlend\t${r.ask}`); return; }
            if (word === 'held' && r.make) return held(r);
            if (verb === 'passkey-done') {
                if (r.make && word === 'made' && base64(p.slice(1), 3)) made(r, p[1], p[2], attestation(p[2]), p[3], -7, 'hybrid,internal', true, false);
                else if (!r.make && word === 'signed' && base64(p.slice(1), 4)) signed(r, p.slice(1), false);
                else settle(r, refuse(r.id, 'NotAllowedError', 'The request was not allowed.'));
            } else if (verb === 'passkey-key') {
                const first = word.slice(word.indexOf(' ') + 1);
                if (r.make && word.startsWith('made ') && p.length === 7 && base64([first, p[1], p[2], p[3]], 4) && /^-?\d{1,5}$/.test(p[4]) && /^[a-z,-]{0,80}$/.test(p[5])) made(r, first, p[1], p[2], p[3], +p[4], p[5], p[6] === '1', true);
                else if (!r.make && word.startsWith('signed ') && base64([first, ...p.slice(1)], 4)) signed(r, [first, ...p.slice(1)], true);
            }
        },
    };
};

module.exports.speaks_for = speaks_for;
