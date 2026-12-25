// What keeps the reader's traces small in the engine for calls. ../guard.c does the same for the other engine,
// and ../guard.js, which runs in the pages, is shared by both.
'use strict';
const { app, ipcMain, session } = require('electron');
const crypto = require('crypto'), fs = require('fs'), path = require('path');

const SLOW = 15000, BRIEF = 10000, LATER = process.env.PLATELET_DEBUG ? 2000 : 60000;
// Hosts without a certificate for good reasons, as in ../guard.c.
const near_home = h => !h.includes('.') || /^[\d.]+$/.test(h) || h.includes(':') || /\.(localhost|local|lan|internal|home\.arpa|onion)$/.test(h);
const number = h => /^[\d.]+$/.test(h) || h.includes(':');
const host = url => { try { return new URL(url).hostname; } catch { return ''; } };
const web = url => /^https?:/.test(url || '');
// Two hosts are of one site when they share the part one can register. Chromium knows the list of endings, but
// tells nobody, so the short ones that sell names below them stand here.
const SHARED = /^(co|com|net|org|gov|edu|ac|or|ne|go|gob|nom|github|gitlab|pages|web|vercel|netlify|herokuapp|blogspot)$/;
function site(h) {
    if (/^[\d.]+$/.test(h) || h.includes(':')) return h;
    const p = h.split('.');
    return p.slice(p.length > 2 && (SHARED.test(p[p.length - 2]) && (p[p.length - 1].length === 2 || /^(io|dev|app|com)$/.test(p[p.length - 1]))) ? -3 : -2).join('.');
}

class Guard {
    constructor(host_) {
        Object.assign(this, { h: host_, level: 1, first: true, gpc: false, script: '', bad: '' });
        this.seed = crypto.randomBytes(12).toString('hex');
        this.file = path.join(app.getPath('userData'), 'used-sites');
        this.used = null;
        // The sites to forget in each session, as a site may only pass the reader on in one container.
        this.doomed = new Map();
        // Decided when Chromium starts: cookies of others are kept away, and no click is reported.
        app.commandLine.appendSwitch('test-third-party-cookie-phaseout');
        app.commandLine.appendSwitch('no-pings');
        // What a frame has to know before its page's scripts run.
        ipcMain.on('guard', e => {
            const f = e.senderFrame, top = host(f?.top?.url || '') || host(e.sender.getURL());
            const level = top && host_.known('traits', top) === false ? 0 : this.level;
            e.returnValue = web(f?.url) || f?.url === 'about:blank' || !f?.url ? { script: this.script, seed: this.seed, level, gpc: this.gpc } : null;
        });
    }

    line(verb, rest) {
        switch (verb) {
            case 'guard': { const [l, f] = rest.split(' '); this.level = Math.min(Math.max(+l || 0, 0), 2); this.first = f !== '0'; return true; }
            case 'guard-script': fs.readFile(rest, 'utf8', (e, t) => { if (!e) this.script = t.replace(/^(\/\/.*\n)+/, ''); }); return true;
            case 'bad-hosts': this.bad = rest; return true;
        }
        return false;
    }

    // Looks a host and the domains it is part of up in the sorted file, which stays on the disk.
    listed(h) {
        if (!this.bad) return false;
        let f;
        try {
            f = fs.openSync(this.bad, 'r');
            const size = fs.fstatSync(f).size, part = Buffer.alloc(512);
            for (let name = h.replace(/\.$/, ''); name.includes('.'); name = name.slice(name.indexOf('.') + 1)) {
                const want = Buffer.from(name);
                for (let low = 0, high = size; low < high;) {
                    const at = low + Math.floor((high - low) / 2), from = Math.max(at - 256, 0), n = fs.readSync(f, part, 0, 512, from);
                    let a = at - from, b = a;
                    while (a > 0 && part[a - 1] !== 10) a--;
                    while (b < n && part[b] !== 10) b++;
                    const c = Buffer.compare(part.subarray(a, b), want);
                    if (!c) return true;
                    if (c < 0) low = from + b + 1; else high = from + a;
                }
            }
        } catch { } finally { if (f !== undefined) fs.closeSync(f); }
        return false;
    }

    /* ---- requests ---- */

    // The page a request is for. A page's own address is still the old one while the next is on its way.
    page(d) { return d.resourceType === 'mainFrame' ? d.url : d.webContents?.getURL() || d.frame?.top?.url || d.referrer || ''; }
    far(d) { const at = host(this.page(d)); return !!at && site(at) !== site(host(d.url)); }

    // Where a request must go instead, or not at all: what webRequest.onBeforeRequest wants, or null.
    before(d, v) {
        if (d.resourceType !== 'mainFrame') return null;
        const h = host(d.url);
        if (v && this.listed(h) && this.h.known('danger', h) !== true) { this.h.say(`stopped ${v.id} danger ${d.url}`); return { cancel: true }; }
        if (!this.first || !v || !d.url.startsWith('http://') || near_home(h) || new URL(d.url).port || this.h.known('http', h) === true) return null;
        // A site that sends its visitors back from https has no use for it.
        if (v.guard.plain === d.url && v.guard.tried) { this.stop_plain(v); return { cancel: true }; }
        v.guard.plain = d.url;
        v.guard.tried = true;
        clearTimeout(v.guard.slow);
        v.guard.slow = setTimeout(() => { if (v.wc.isDestroyed()) return; this.stop_plain(v); v.wc.stop(); }, SLOW);
        return { redirectURL: 'https' + d.url.slice(4) };
    }

    stop_plain(v) { const g = v.guard; clearTimeout(g.slow); if (g.plain) this.h.say(`stopped ${v.id} plain ${g.plain}`); g.plain = ''; g.tried = false; }

    // The headers to send, or null for a request that is not to be made.
    async headers(d) {
        const h = d.requestHeaders, far = this.far(d);
        const named = n => Object.keys(h).find(k => k.toLowerCase() === n);
        // Fetched ahead of a click, a page of another site would learn of a reader who never went there.
        if (named('ping-to') || far && [named('purpose'), named('sec-purpose')].some(k => k && /prefetch/.test(h[k]))) return null;
        if (this.gpc) h['Sec-GPC'] = '1';
        const from = named('referer');
        if (from && site(host(h[from])) !== site(host(d.url))) try { h[from] = new URL(h[from]).origin + '/'; } catch { delete h[from]; }
        if (far && d.url.startsWith('https:') && this.h.known('cross', host(this.page(d))) === true) {
            const jar = await (d.webContents?.session ?? session.defaultSession).cookies.get({ url: d.url }).catch(() => []);
            const k = named('cookie') || 'Cookie', have = new Set((h[k] || '').split('; ').map(c => c.split('=')[0]));
            const more = jar.filter(c => c.sameSite === 'no_restriction' && c.secure && !have.has(c.name)).map(c => `${c.name}=${c.value}`);
            if (more.length) h[k] = [h[k], ...more].filter(Boolean).join('; ');
        }
        return h;
    }

    // Chromium throws away what others on the page set. For a site with the exception it is put in by hand.
    took(d) {
        if (!d.url.startsWith('https:') || !this.far(d) || this.h.known('cross', host(this.page(d))) !== true) return;
        const jar = (d.webContents?.session ?? session.defaultSession).cookies;
        for (const [k, all] of Object.entries(d.responseHeaders || {})) if (k.toLowerCase() === 'set-cookie') for (const line of all) {
            const [pair, ...parts] = line.split(';').map(p => p.trim()), cut = pair.indexOf('=');
            const said = Object.fromEntries(parts.map(p => { const i = p.indexOf('='); return [(i < 0 ? p : p.slice(0, i)).toLowerCase(), i < 0 ? '' : p.slice(i + 1)]; }));
            if (cut < 1 || (said.samesite || '').toLowerCase() !== 'none' || !('secure' in said) || 'partitioned' in said) continue;
            const c = { url: d.url, name: pair.slice(0, cut), value: pair.slice(cut + 1), secure: true, httpOnly: 'httponly' in said, sameSite: 'no_restriction' };
            if (said.domain) c.domain = said.domain;
            if (said.path) c.path = said.path;
            if ('max-age' in said) c.expirationDate = Date.now() / 1000 + +said['max-age']; else if (Date.parse(said.expires)) c.expirationDate = Date.parse(said.expires) / 1000;
            jar.set(c).catch(() => { });
        }
    }

    /* ---- views ---- */

    // How calls may look for a way. The usual one shows a page every address of this computer.
    calls(proxy) { return proxy ? 'disable_non_proxied_udp' : 'default_public_interface_only'; }

    adopt(v) {
        const g = v.guard = { at: '', from: '', since: 0, handled: false, hops: [], plain: '', tried: false, slow: 0, fresh: false, blocked: new Map(), total: 0 };
        v.wc.on('did-start-navigation', e => {
            if (!e.isMainFrame || e.isSameDocument) return;
            if (g.at && !g.fresh && !g.handled && Date.now() - g.since < BRIEF) g.hops.push(g.at); else { g.hops = []; g.from = g.at; }
            g.fresh = false;
            g.going = site(host(e.url));
        });
        v.wc.on('did-redirect-navigation', e => { if (!e.isMainFrame) return; const to = site(host(e.url)); if (g.going && g.going !== to) g.hops.push(g.going); g.going = to; });
        v.wc.on('did-navigate', (e, url) => {
            clearTimeout(g.slow);
            Object.assign(g, { plain: '', tried: false, at: web(url) ? site(host(url)) : '', since: Date.now(), handled: false, total: 0 });
            g.blocked.clear();
            this.arrived(v);
        });
        v.wc.once('destroyed', () => clearTimeout(g.slow));
    }

    // True when a page failed that was tried with encryption.
    failed(v, url) {
        const g = v.guard, mine = g.plain && url.startsWith('https:') && host(url) === host(g.plain);
        if (mine) this.stop_plain(v);
        return !!mine;
    }

    block(v, h) { if (!v) return; const g = v.guard; g.total++; if (g.blocked.size < 60 || g.blocked.has(h)) g.blocked.set(h, (g.blocked.get(h) || 0) + 1); }
    tell(v) { this.h.say(`shield ${v.id} ${v.guard.total}${[...v.guard.blocked].map(([h, n]) => ` ${h} ${n}`).join('')}`); }

    /* ---- sites that only pass the reader on ---- */

    read_used() {
        if (this.used) return this.used;
        this.used = new Set();
        try { this.used = new Set(fs.readFileSync(this.file, 'utf8').split('\n').filter(Boolean)); } catch {
            // As in ../guard.c: what has data already counts as wanted.
            this.write_used();
            session.defaultSession.cookies.get({}).then(all => { for (const c of all) this.used.add(site(c.domain.replace(/^\./, ''))); this.write_used(); }).catch(() => { });
        }
        return this.used;
    }
    write_used() { fs.mkdirSync(path.dirname(this.file), { recursive: true }); fs.writeFileSync(this.file, [...this.used, ''].join('\n'), { mode: 0o600 }); }

    // Data can only be asked away by the whole address it belongs to. Those with a port of their own cannot be
    // guessed from the name of a site, so they are written down, as `http://host:port`.
    note_port(url) {
        let at; try { at = new URL(url); } catch { return; }
        if (!at.port || !web(url) || this.read_used().has(at.origin)) return;
        this.used.add(at.origin);
        this.write_used();
    }
    ported(want) { return [...this.read_used()].filter(o => web(o) && want(site(host(o)))); }

    touched(v) {
        const g = v.guard;
        if (g.handled) return;
        g.handled = true;
        if (v.alone || !g.at || this.read_used().has(g.at)) return;
        this.used.add(g.at);
        this.write_used();
    }

    arrived(v) {
        const g = v.guard, hops = g.hops;
        g.hops = [];
        if (v.alone) return;
        this.note_port(v.wc.getURL());
        if (!this.level) return;
        const s = v.wc.session;
        for (const hop of hops) if (hop !== g.at && hop !== g.from && !this.read_used().has(hop)) this.doomed.set(s, (this.doomed.get(s) || new Set()).add(hop));
        if (this.doomed.size && !this.timer) this.timer = setTimeout(() => {
            this.timer = null;
            for (const [s, all] of this.doomed) {
                const gone = [...all].filter(x => !this.used.has(x));
                if (gone.length) this.forget_in(s, gone).catch(() => { });
            }
            this.doomed.clear();
        }, LATER);
    }

    /* ---- forgetting ---- */

    // Forgets sites with all that belongs to them, on whichever host below them and wherever they were embedded.
    async forget(sites) {
        const own = this.ported(o => sites.some(x => site(x) === o));
        await Promise.all(this.h.homes().map(s => this.forget_in(s, sites)));
        for (const o of own) this.used.delete(o);
        for (const h of sites) this.used.delete(site(h));
        this.write_used();
    }

    async forget_in(s, sites) {
        const all = await s.cookies.get({});
        // An address of numbers has no names below it, and one made up would be refused with all the others.
        const hosts = new Set(sites.flatMap(h => number(h) ? [h] : [h, site(h), 'www.' + site(h)]));
        for (const c of all) { const h = c.domain.replace(/^\./, ''); if (sites.some(x => site(x) === site(h))) hosts.add(h); }
        const own = this.ported(o => sites.some(x => site(x) === o));
        await s.clearData({ origins: [...hosts].flatMap(h => [`https://${h}`, `http://${h}`]).concat(own), originMatchingMode: 'third-parties-included' });
        // Kept files are not sorted by site in a way that could be asked for.
        await s.clearCache();
        await s.cookies.flushStore();
    }

    // Forgets every site but those named.
    async sweep(names) {
        const keep = names.split(' ').filter(Boolean);
        this.used = new Set([...this.read_used()].filter(u => keep.some(k => site(k) === (web(u) ? site(host(u)) : u))));
        this.write_used();
        await Promise.all(this.h.homes().map(async s => {
            if (!keep.length) await s.clearData();
            else await s.clearData({ excludeOrigins: keep.flatMap(h => [`https://${h}`, `http://${h}`, `https://${site(h)}`, `http://${site(h)}`]).concat(this.ported(() => true)) });
            await s.clearCache();
            await s.cookies.flushStore();
        }));
    }

    // The same as the last thing before the end. Chromium only marks what it stored as deleted, and the words stay
    // in its files for long. Without a site to keep, the files go; with one, those that just hold names.
    async end(names) {
        await this.sweep(names);
        const all = ['Local Storage', 'Session Storage', 'IndexedDB', 'Service Worker', 'WebStorage', 'File System', 'blob_storage', 'databases', 'shared_proto_db', 'Cache', 'Code Cache', 'Network Persistent State', 'TransportSecurity', 'Trust Tokens', 'Trust Tokens-journal', 'Cookies', 'Cookies-journal', 'used-sites'];
        const some = ['DIPS', 'DIPS-wal', 'DIPS-journal', 'DIPS-shm', 'Network Persistent State', 'SharedStorage', 'SharedStorage-wal', 'InterestGroups', 'PrivateAggregation'];
        for (const s of this.h.homes()) for (const f of names.trim() ? some : [...some, ...all]) fs.rmSync(path.join(s.getStoragePath(), f), { recursive: true, force: true });
    }
}

module.exports = { Guard };
