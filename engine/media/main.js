// The engine for calls and protected video: Chromium, drawing into memory. It speaks the same lines
// as webkit.c, so the browser treats both alike.
'use strict';
const { app, BrowserWindow, clipboard, components, desktopCapturer, ipcMain, nativeImage, nativeTheme, net: electronNet, session, shell, webFrameMain } = require('electron');
const crypto = require('crypto'), fs = require('fs'), net = require('net'), path = require('path');
const { Push } = require('./push.js'), { Guard } = require('./guard.js');
const { Where } = require('./where.js'), { Speller } = require('./speller.js');

const BUFFER = 4096 * 2304 * 4, MAX_W = 4096, MAX_H = 2304;
// Numbers this engine gives out, kept apart from webkit.c's.
const BASE = 1000000000;
const dir = process.argv[process.argv.length - 1];
const quiet = !!process.env.PLATELET_MUTE, windows = process.platform === 'win32';

app.commandLine.appendSwitch('autoplay-policy', 'no-user-gesture-required');
if (process.env.PLATELET_FAKE_MEDIA) app.commandLine.appendSwitch('use-fake-device-for-media-stream');
// WebGPU, for sites the reader chose it for: the browser leaves a file named so. Otherwise everything is
// drawn without the graphics card, which takes some 80 MB less and keeps pages away from its driver.
const features = windows ? [] : ['WebRTCPipeWireCapturer'], graphics = fs.existsSync(path.join(dir, 'graphics'));
if (!graphics) app.disableHardwareAcceleration();
else if (!windows) {
    const card = !process.env.PLATELET_SOFT_GPU && fs.existsSync('/dev/dri') && fs.readdirSync('/dev/dri').some(n => {
        try { fs.accessSync('/dev/dri/' + n, fs.constants.R_OK | fs.constants.W_OK); return n.startsWith('renderD'); } catch { return false; }
    });
    // A canvas with WebGPU can only be put on the page if all of Chromium draws with Vulkan. With a card,
    // Chromium's own list of bad drivers still holds.
    features.push('Vulkan', 'DefaultANGLEVulkan', 'VulkanFromANGLE');
    app.commandLine.appendSwitch('use-angle', card ? 'vulkan' : 'swiftshader');
    if (!card) {
        // The processor draws, which is slow but works anywhere. Chromium gives that out for WebGPU only with the
        // word "unsafe", which also opens functions of WebGPU that are still being tried.
        app.commandLine.appendSwitch('use-vulkan', 'swiftshader');
        app.commandLine.appendSwitch('use-webgpu-adapter', 'swiftshader');
        app.commandLine.appendSwitch('enable-unsafe-webgpu');
    }
}
app.commandLine.appendSwitch('enable-features', features.join(','));
// Passkeys are done by `passkeys.js`, with a card of ours for each.
app.commandLine.appendSwitch('disable-blink-features', 'WebAuth');
// Its book of sites that only passed the reader on. Platelet keeps a shorter one, see guard.js.
app.commandLine.appendSwitch('disable-features', 'DIPS');
// The proxy holds from the first connection on, which is the one for Widevine.
let proxy = process.env.PLATELET_PROXY || '', relay = null, way = Promise.resolve();
// Encrypted DNS, with no way back to the open kind.
function secureNames(server) {
    app.configureHostResolver(server ? { secureDnsMode: 'secure', secureDnsServers: [server] } : { secureDnsMode: 'off' });
}
if (process.env.PLATELET_DNS) app.whenReady().then(() => secureNames(process.env.PLATELET_DNS));
// The relay for extensions that handle the connection wants a login, which Chromium asks for when it is there.
function bare(to) {
    const m = /^http:\/\/(\w+):(\w+)@(127\.0\.0\.1:(\d+))$/.exec(to);
    relay = m && { name: m[1], word: m[2], port: +m[4] };
    return m ? `http://${m[3]}` : to;
}
if (proxy) app.commandLine.appendSwitch('proxy-server', bare(proxy));
// Dark pages, by the same script as in the other engine. It leaves pages alone that are dark already.
let dark = false, dark_script = null;
function darken(wc) {
    if (!dark || !/^https?:/.test(wc.getURL())) return;
    try { dark_script ??= fs.readFileSync(path.join(__dirname, '../dark-all.js'), 'utf8'); } catch { return; }
    wc.executeJavaScriptInIsolatedWorld(98, [{ code: dark_script }]).catch(() => { });
}

// The sign-ins of a site, as the other engine has them. With `over` they take the place of all the site has here.
// Otherwise one with the name of a cookie that is here comes in only if it lasts longer, as it was set later then.
async function take_cookies(rest, over) {
    const n = parseInt(rest), text = unescape(rest.slice(String(n).length + 1)), jar = home(n).cookies, lines = text.split('\n').map(l => l.split('\t')).filter(p => p.length === 8 && p[2]);
    const bare = d => d.replace(/^\./, ''), sites = new Set(lines.map(p => bare(p[0])));
    const of_them = d => [...sites].some(s => d === s || d.endsWith('.' + s) || s.endsWith('.' + d));
    const had = await jar.get({}), have = new Map();
    for (const c of had) {
        const at = (c.hostOnly || c.domain.startsWith('.') ? '' : '.') + c.domain;
        if (over && of_them(bare(c.domain))) await jar.remove(`${c.secure ? 'https' : 'http'}://${bare(c.domain)}${c.path}`, c.name).catch(() => null);
        else have.set(`${at}\t${c.path}\t${c.name}`, c);
    }
    await Promise.all(lines.map(([domain, where, name, value, ends, secure, hidden, same]) => {
        const here = have.get(`${domain}\t${where}\t${name}`);
        if (here && (here.value === value || (+ends || 0) <= (here.expirationDate || 0))) return null;
        const c = { url: `${secure === '1' ? 'https' : 'http'}://${bare(domain)}${where}`, name, value, path: where, secure: secure === '1', httpOnly: hidden === '1', sameSite: ['no_restriction', 'lax', 'strict'][+same] };
        if (c.sameSite === 'no_restriction' && !c.secure) c.sameSite = 'unspecified';
        // A name without a dot in front belongs to that one host, and so do those with these prefixes.
        if (domain.startsWith('.')) c.domain = domain;
        if (+ends) c.expirationDate = +ends;
        return jar.set(c).catch(() => null);
    }));
    say('cookies-in 0');
}

// The cookies of a site for another engine, as on_cookies in webkit.c tells them. `rest` is the container and an
// address whose host is the site.
async function give_cookies(rest) {
    const n = parseInt(rest), url = rest.slice(String(n).length + 1).trim();
    let site = '';
    try { site = new URL(url).hostname; } catch { }
    const all = site ? await home(n).cookies.get({ domain: site }).catch(() => []) : [];
    const lines = all.filter(c => ![c.name, c.value, c.path].some(x => /[\t\n]/.test(x))).map(c => [
        (c.hostOnly ? '' : '.') + c.domain.replace(/^\./, ''), c.path, c.name, c.value, Math.floor(c.expirationDate || 0), c.secure ? 1 : 0, c.httpOnly ? 1 : 0,
        c.sameSite === 'strict' ? 2 : c.sameSite === 'lax' ? 1 : c.sameSite === 'no_restriction' ? 0 : 1].join('\t'));
    say(`cookies ${n} ${escape(lines.join('\n'))}`);
}

// The session of container `n`, or the usual one for 0. Each container keeps cookies, storage and cache in a
// folder of its own.
const kept = new Map();
function home(n) {
    if (!n) return session.defaultSession;
    if (!kept.has(n)) {
        const s = session.fromPartition(`persist:jar-${n}`);
        kept.set(n, s);
        dress(s);
        // Nothing loads in it before it goes the way of all the others.
        way = way.then(() => s.setProxy(proxy_rules())).catch(() => { });
    }
    return kept.get(n);
}
const proxy_rules = () => { const to = bare(proxy); return to ? { proxyRules: to } : { mode: 'system' }; };
// The usual session and those of all containers there are, for what is to be done to every one.
function homes() {
    let names = [];
    try { names = fs.readdirSync(path.join(app.getPath('userData'), 'Partitions')); } catch { }
    for (const n of names) if (/^jar-\d+$/.test(n)) home(+n.slice(4));
    return [session.defaultSession, ...kept.values()];
}
// Sites that always open in one container, with its number.
let jar_sites = [];
function to_jar(v, url) {
    if (v.alone || !web(url)) return false;
    const h = host(url), rule = jar_sites.find(([where]) => h === where || h.endsWith('.' + where));
    if (!rule || rule[1] === v.jar) return false;
    // Whether the tab has shown anything yet. One that was opened just for this is of no more use.
    say(`jar ${v.id} ${+!/^(about:blank)?$/.test(v.wc.getURL())} ${url}`);
    return true;
}

const data = process.env.XDG_DATA_HOME || (windows && process.env.LOCALAPPDATA) || path.join(app.getPath('home'), '.local/share');
app.setPath('userData', path.join(data, process.env.PLATELET_PROFILE ? `platelet-${process.env.PLATELET_PROFILE}` : 'platelet', 'media'));
app.setName('Platelet');
// Everything Chromium writes is the reader's alone.
fs.mkdirSync(app.getPath('userData'), { recursive: true, mode: 0o700 });
fs.chmodSync(app.getPath('userData'), 0o700);

// On Windows it is a pipe, and the file says its name: see app/win/pipe.c.
const wire = net.connect(windows ? fs.readFileSync(path.join(dir, 's'), 'utf8') : path.join(dir, 's'));
wire.on('error', () => app.exit(1));
wire.on('close', () => leaving || app.exit(0));
let leaving = false;
const say = line => wire.writable && wire.write(line.replace(/[\r\n]/g, ' ') + '\n');
const escape = s => String(s ?? '').replace(/\\/g, '\\\\').replace(/\r\n/g, '\n').replace(/\n/g, '\\n').replace(/\t/g, '\\t');
const unescape = s => s.replace(/\\(.)/g, (_, c) => c === 'n' ? '\n' : c === 't' ? '\t' : c);
const host = url => { try { return new URL(url).hostname; } catch { return ''; } };

// On Windows start.c has made it, as a file that takes no space on the disk.
const frames = fs.openSync(path.join(dir, 'frames'), windows ? 'r+' : 'w+', 0o600);
if (!windows) fs.ftruncateSync(frames, BUFFER * 10);

const views = new Map(); // by number
// What each window of the browser shows. `screen N` says whose the next lines are. Pictures 2 and 3 stay unused, as
// in the other engine they are the side panel's.
const screens = [0, 1, 2, 3].map(n => ({ first: n ? 2 + 2 * n : 0, active: null, width: 1000, height: 700, buffer: 0, waiting: false, fresh: null }));
let scr = screens[0], zoom = 1;
const screen_of = v => screens.find(s => s.active === v);
const gone = v => { const s = screen_of(v); if (s) s.active = null; };
let popups = BASE + Math.floor(Date.now() / 1000) % 1000000 * 1000, seq = BASE, blocked = new Set(), blocking = true;
const passkeys = require('./passkeys')({ say, dir, view: wc => of(wc), front: v => v === scr.active, number: () => ++seq });
const questions = new Map(), decided = new Map(), fetching = new Map();

function send(s) {
    if (s.waiting || !s.fresh || !s.active) return;
    const image = s.fresh, size = image.getSize(1), n = s.first + s.buffer;
    s.fresh = null;
    if (!size.width || size.width > MAX_W || size.height > MAX_H) return;
    fs.writeSync(frames, image.toBitmap({ scaleFactor: 1 }), 0, size.width * size.height * 4, n * BUFFER);
    s.waiting = true;
    say(`frame ${s.active.id} ${n} ${size.width} ${size.height}`);
    s.buffer ^= 1;
}

/* ---- questions ---- */

function ask(v, kind, where, text, preset, answer) {
    questions.set(++seq, { view: v.id, answer });
    const flat = s => escape(s).replace(/\\t/g, ' ').slice(0, 4000);
    say(`ask ${v.id} ${seq} ${kind} ${where || '-'}\t${flat(text)}\t${flat(preset)}`);
}

function take_answer(rest) {
    const [number, word, one = '', two = ''] = rest.split('\t');
    const q = questions.get(+number);
    if (!q) return;
    questions.delete(+number);
    if (word === 'hush' && views.get(q.view)) views.get(q.view).hushed = true;
    q.answer(word === 'yes', unescape(one), unescape(two));
}

function drop_questions(v) {
    for (const [n, q] of questions) if (q.view === v.id) { questions.delete(n); q.answer(false, '', ''); }
}

function wishes(permission, details) {
    if (permission === 'media') {
        const t = details.mediaTypes || (details.mediaType ? [details.mediaType] : []);
        return t.includes('video') && t.includes('audio') ? 'camera-microphone' : t.includes('video') ? 'camera' : 'microphone';
    }
    return { 'display-capture': 'screen', geolocation: 'location', notifications: 'notifications', 'clipboard-read': 'clipboard' }[permission];
}

const FREE = ['fullscreen', 'mediaKeySystem', 'clipboard-sanitized-write', 'speaker-selection', 'background-sync'];

// What was decided for a wish. Camera and microphone together follow from each alone.
function known(kind, where) {
    const one = decided.get(`${kind} ${where}`);
    if (one !== undefined) return one;
    const both = decided.get(`camera-microphone ${where}`);
    if ((kind === 'camera' || kind === 'microphone') && both) return true;
    if (kind === 'camera-microphone' && decided.get(`camera ${where}`) && decided.get(`microphone ${where}`)) return true;
}

const guard = new Guard({ say, known, homes });
const dressed = new Set(), whereabouts = new Where(), speller = new Speller();
function dress(s) {
    if (dressed.has(s)) return;
    dressed.add(s);
    s.registerPreloadScript({ type: 'frame', id: 'guard', filePath: path.join(__dirname, 'guard-page.js') });
    // With the session too, as a window takes only one script of its own, which is that for passkeys.
    s.registerPreloadScript({ type: 'frame', id: 'push', filePath: path.join(__dirname, 'page.js') });
    s.registerPreloadScript({ type: 'frame', id: 'caret', filePath: path.join(__dirname, 'caret.js') });
    // Twice the same language would be a mark of its own.
    const tongues = [...new Set(app.getPreferredSystemLanguages().slice(0, 2).flatMap(l => [l, l.split('-')[0]]))];
    s.setUserAgent(app.userAgentFallback, tongues.join(',') || 'en');
    s.setPermissionRequestHandler((wc, permission, done, details) => {
        const v = of(wc);
        if (permission === 'openExternal') { done(false); if (v && details.externalURL) say(`external ${v.id} ${details.externalURL}`); return; }
        if (permission === 'clipboard-sanitized-write') copied();
        if (FREE.includes(permission)) return done(true);
        if (/storage-access/.test(permission)) return done(known('cross', host(wc.getURL())) === true);
        const kind = wishes(permission, details), where = host(details.requestingUrl || wc.getURL());
        if (!v || !kind) return done(false);
        const before = known(kind, where);
        // The place has to be known before the page hears that it may ask for it.
        const answer = yes => yes && kind === 'location' ? whereabouts.want(v.wc).then(() => done(true)) : done(yes);
        if (before !== undefined) return answer(before);
        ask(v, kind, where, '', '', answer);
    });
    s.setPermissionCheckHandler((wc, permission, origin, details) => {
        if (permission === 'clipboard-sanitized-write') copied();
        if (FREE.includes(permission)) return true;
        if (/storage-access/.test(permission)) return !!wc && known('cross', host(wc.getURL())) === true;
        const kind = wishes(permission, details);
        return !!kind && known(kind, host(origin)) === true;
    });
    // On Wayland, asking for the sources makes the desktop show its own picker.
    s.setDisplayMediaRequestHandler((request, done) => {
        const v = [...views.values()].find(x => x.wc.mainFrame === request.frame?.top) || scr.active;
        const where = host(request.securityOrigin || request.frame?.url);
        const go = async yes => {
            let from = [];
            if (yes) from = await desktopCapturer.getSources({ types: process.env.WAYLAND_DISPLAY ? ['screen', 'window'] : ['screen'], thumbnailSize: { width: 0, height: 0 } }).catch(() => []);
            try { done(from.length ? { video: from[0] } : null); } catch { }
        };
        if (v) ask(v, 'screen', where, '', '', go); else go(false);
    });
    s.webRequest.onBeforeRequest({ urls: ['http://*/*', 'https://*/*', 'ws://*/*', 'wss://*/*'] }, (d, done) => {
        const v = d.webContents && of(d.webContents), other = guard.before(d, v);
        if (other) return done(other);
        if (!blocking || d.resourceType === 'mainFrame') return done({});
        let h = host(d.url);
        const page = host(d.webContents?.getURL() || '');
        while (h.includes('.')) { if (blocked.has(h) && page !== h && !page.endsWith('.' + h)) { guard.block(v, h); return done({ cancel: true }); } h = h.slice(h.indexOf('.') + 1); }
        done({});
    });
    s.webRequest.onBeforeSendHeaders((d, done) => guard.headers(d).then(h => done(h ? { requestHeaders: h } : { cancel: true }), () => done({})));
    s.webRequest.onHeadersReceived((d, done) => {
        guard.took(d);
        // Names of other sites are looked up when the reader goes there, not before.
        if (d.resourceType !== 'mainFrame' && d.resourceType !== 'subFrame') return done({});
        const h = Object.fromEntries(Object.entries(d.responseHeaders || {}).filter(([k]) => k.toLowerCase() !== 'x-dns-prefetch-control'));
        done({ responseHeaders: { ...h, 'X-DNS-Prefetch-Control': ['off'] } });
    });
    s.on('will-download', (e, item) => {
        const n = ++seq, folder = process.env.PLATELET_DOWNLOADS || app.getPath('downloads');
        const named = path.parse(path.basename(item.getFilename()) || 'download');
        let to = path.join(folder, named.base);
        for (let i = 1; fs.existsSync(to); i++) to = path.join(folder, `${named.name} (${i})${named.ext}`);
        item.setSavePath(to);
        fetching.set(n, item);
        say(`dl ${n} start ${windows ? to.replace(/\\/g, '/') : to}`);
        const from = item.getURLChain()[0] || '';
        if (web(from)) say(`dl ${n} from ${s === session.defaultSession ? 'kept' : 'alone'} ${from}`);
        let told = 0;
        item.on('updated', () => { if (Date.now() - told > 300) { told = Date.now(); say(`dl ${n} got ${item.getReceivedBytes()} ${item.getTotalBytes()}`); } });
        // Windows asks before it runs a program that says where it is from.
        item.once('done', (_, state) => { fetching.delete(n); if (windows && state === 'completed') try { fs.writeFileSync(to + ':Zone.Identifier', '[ZoneTransfer]\r\nZoneId=3\r\n'); } catch { } say(state === 'completed' ? `dl ${n} done ${item.getReceivedBytes()}` : `dl ${n} fail ${state === 'cancelled' ? 'Stopped.' : 'The connection broke.'}`); });
    });
}

// What a page copies must reach the browser, as this program has no window of its own.
let copying;
function copied() { clearTimeout(copying); copying = setTimeout(() => { const t = clipboard.readText(); if (t && t.length < 1000000) say('clip ' + escape(t)); }, 150); }

/* ---- views ---- */

const of = wc => [...views.values()].find(v => v.wc === wc);
const web = url => /^https?:/i.test(url);
const foreign = url => !/^(https?|about|data|blob|javascript|file|chrome|devtools|ws|wss|view-source|blood|platelet[a-z-]*):/i.test(url);
const prefs = s => ({ offscreen: true, session: s, nodeIntegrationInSubFrames: true, sandbox: true, contextIsolation: true, nodeIntegration: false, spellcheck: false, backgroundThrottling: false, ...passkeys.prefs() });

function open(id, alone, jar) {
    const s = alone ? session.fromPartition('private') : home(jar);
    dress(s);
    return adopt(id, new BrowserWindow({ show: false, frame: false, fullscreenable: false, width: scr.width, height: scr.height, webPreferences: prefs(s) }), alone, jar);
}

function adopt(id, win, alone, jar) {
    const wc = win.webContents, v = { id, win, wc, alone, jar, hushed: false, held: [], pressed: new Set(), mods: 0, entries: null, kids: new Map() };
    views.set(id, v);
    wc.setFrameRate(60);
    const hush = () => wc.setAudioMuted(quiet || !!v.muted || decided.get(`sound ${host(wc.getURL())}`) === false);
    v.hush = hush;
    hush();
    wc.setWebRTCIPHandlingPolicy(guard.calls(proxy));
    guard.adopt(v);
    wc.on('paint', (e, dirty, image) => { const s = screen_of(v); if (s) { s.fresh = image; send(s); } });
    // Ctrl and the wheel, where the page has no use of its own for them.
    wc.on('zoom-changed', (e, way) => say(`zoom-wheel ${id} ${way === 'in' ? -1000 : 1000}`));
    wc.on('page-title-updated', (e, title) => say(`title ${id} ${title}`));
    // The addresses on either side follow, nearest first, so that a tab that leaves this engine keeps its steps.
    const side = way => {
        const h = wc.navigationHistory, out = [];
        for (let i = h.getActiveIndex() + way; i >= 0 && i < h.length() && out.length < 30; i += way) {
            const u = (h.getEntryAtIndex(i) || {}).url;
            if (!u || /\s/.test(u) || u.length > 4096) break;
            out.push(u);
        }
        return `${out.length}${out.map(u => ' ' + u).join('')}`;
    };
    const moved = url => { say(`url ${id} ${url}`); say(`history ${id} ${+wc.navigationHistory.canGoBack()} ${+wc.navigationHistory.canGoForward()} ${side(-1)} ${side(1)}`); };
    wc.on('did-navigate', (e, url) => { v.hushed = false; whereabouts.drop(wc); hush(); wc.setZoomFactor(zoom); moved(url); });
    wc.on('did-navigate-in-page', (e, url, main) => main && moved(url));
    wc.on('did-start-loading', () => { say(`start ${id}`); say(`progress ${id} 30`); });
    wc.on('dom-ready', () => { say(`progress ${id} 70`); darken(wc); });
    wc.on('did-stop-loading', () => { say(`progress ${id} 100`); say(`done ${id}`); });
    wc.on('did-fail-load', (e, code, why, url, main) => { if (main && code !== -3 && code !== -20 && (code === -105 || !guard.failed(v, url))) say(`failed-at ${id} ${url}`), say(`fail ${id} ${why || 'The page did not answer.'}`); });
    wc.on('render-process-gone', (e, d) => { drop_questions(v); if (d.reason !== 'clean-exit') say(`fail ${id} The page crashed.`); });
    wc.on('update-target-url', (e, url) => { v.link = url; hover(v); });
    wc.on('cursor-changed', (e, type) => { v.cursor = type === 'hand' ? 1 : type === 'text' ? 2 : 0; hover(v); });
    wc.on('enter-html-full-screen', () => { const s = screen_of(v) || scr; win.setContentSize(s.width, s.height); say(`full ${id} 1`); });
    wc.on('leave-html-full-screen', () => say(`full ${id} 0`));
    wc.on('audio-state-changed', e => say(`sound ${id} ${+e.audible}`));
    wc.on('found-in-page', (e, r) => { if (r.finalUpdate) say(`found ${id} ${r.matches}`); });
    wc.on('page-favicon-updated', (e, urls) => { if (!alone) icon(v, urls); });
    wc.on('context-menu', async (e, p) => menu(v, p, p.isEditable && p.misspelledWord ? await speller.ask('guess', [p.misspelledWord]) : []));
    wc.on('did-frame-finish-load', (e, main, pid, rid) => watch_swipes(webFrameMain.fromId(pid, rid)));
    wc.on('login', (e, details, info, done) => {
        e.preventDefault();
        if (info.isProxy && relay && info.host === '127.0.0.1' && info.port === relay.port) { done(relay.name, relay.word); return; }
        ask(v, v.tried === info.host ? 'signin-again' : 'signin', `${info.host}:${info.port}`, info.realm, /^https:/.test(details.url) ? 'safe' : 'open', (yes, name, word) => { v.tried = yes ? info.host : ''; yes ? done(name, word) : done(); });
    });
    const leave = (e, url) => { if (foreign(url)) { e.preventDefault(); say(`external ${id} ${url}`); } else if (/^(blood|platelet|file):/i.test(url)) e.preventDefault(); };
    wc.on('will-navigate', e => { leave(e, e.url); if (!e.defaultPrevented && to_jar(v, e.url)) e.preventDefault(); });
    wc.on('will-redirect', e => { if (e.isMainFrame && to_jar(v, e.url)) e.preventDefault(); });
    wc.setWindowOpenHandler(({ url, disposition }) => {
        if (foreign(url)) { say(`external ${id} ${url}`); return { action: 'deny' }; }
        if (disposition === 'background-tab') { if (web(url)) say(`open-behind ${id} ${url}`); return { action: 'deny' }; }
        if (to_jar(v, url)) return { action: 'deny' };
        // It stays tied to the page that opened it: sign-in windows report back that way.
        return { action: 'allow', overrideBrowserWindowOptions: { show: false, frame: false, fullscreenable: false, width: scr.width, height: scr.height, webPreferences: prefs(wc.session) } };
    });
    wc.on('did-create-window', (made, d) => { const n = ++popups; made.setContentSize(scr.width, scr.height); adopt(n, made, alone, jar); say(`popup ${id} ${n} ${d.url || 'about:blank'}`); });
    win.on('closed', () => { whereabouts.drop(wc); if (views.get(id) === v) { views.delete(id); drop_questions(v); gone(v); say(`ext-close ${id}`); } });
    // Chromium's own dialogs would be bare windows on the desktop.
    try {
        wc.debugger.attach('1.3');
        wc.debugger.on('message', (e, method, p, from) => {
            if (method.startsWith('Target.')) return on_kid(v, method, p, from);
            if (method !== 'Page.javascriptDialogOpening') return;
            const reply = (accept, promptText) => wc.debugger.sendCommand('Page.handleJavaScriptDialog', { accept, promptText }).catch(() => { });
            if (v.hushed) return reply(p.type === 'beforeunload', '');
            ask(v, p.type === 'beforeunload' ? 'leave' : p.type, host(p.url), p.message, p.defaultPrompt, (yes, text) => reply(yes, text));
        });
        wc.debugger.sendCommand('Page.enable').catch(() => { });
        passkeys.dress(v);
        watch_kids(v, null);
    } catch { }
    if (!screen_of(v)) wc.stopPainting();
    return v;
}

function hover(v) { if (screen_of(v)) say(`hover ${v.id} ${v.link ? 1 : v.cursor || 0} ${v.link || ''}`); }

async function icon(v, urls) {
    for (const url of urls.slice(0, 4)) try {
        const r = await v.wc.session.fetch(url);
        const image = nativeImage.createFromBuffer(Buffer.from(await r.arrayBuffer()));
        if (image.isEmpty()) continue;
        const b = image.resize({ width: 32, height: 32, quality: 'best' }).toBitmap({ scaleFactor: 1 });
        if (b.length !== 4096) continue;
        for (let i = 0; i < b.length; i += 4) { const blue = b[i]; b[i] = b[i + 2]; b[i + 2] = blue; }
        say(`icon ${v.id} ${b.toString('base64')}`);
        return;
    } catch { }
}

/* ---- the page's menu ---- */

// Whether a sideways swipe would find anything to scroll: motion.js, in every frame, notes it as the
// fingers start. A page that answered wrongly could only keep or allow its own swipe.
let motion_script = null;
function watch_swipes(frame) {
    try { motion_script ??= fs.readFileSync(path.join(__dirname, '../motion.js'), 'utf8'); } catch { return; }
    frame?.executeJavaScript(motion_script).catch(() => { });
}
function swiped(v) {
    // The wheel was sent just before; give the page a moment to see it.
    setTimeout(async () => {
        if (v.wc.isDestroyed()) return;
        const seen = 'globalThis.plateletSwipe && Date.now() - plateletSwipe.at < 1000 ? (plateletSwipe.busy ? 2 : 1) : 0';
        let free = false, busy = false;
        for (const f of v.wc.mainFrame.framesInSubtree) {
            const said = await f.executeJavaScript(seen).catch(() => 0);
            if (said === 1) free = true;
            if (said === 2) busy = true;
        }
        say(`swipe ${v.id} ${free && !busy ? 1 : 0}`);
    }, 80);
}

// Chromium has picture-in-picture of its own. The command stands for the reader's click, which it asks
// for. It brings back the video that is out, from whichever tab, or else looks through the frames of
// this one for a video.
async function pip(v) {
    const out = 'document.pictureInPictureElement ? (document.exitPictureInPicture(), 1) : 0';
    const into = `(() => { const best = [...document.querySelectorAll('video')].filter(e => e.videoWidth).sort((a, b) => a.paused - b.paused || b.clientWidth * b.clientHeight - a.clientWidth * a.clientHeight)[0];
        if (!best) return 0; best.disablePictureInPicture = false; return best.requestPictureInPicture().then(() => 1, () => 0); })()`;
    for (const one of views.values()) for (const f of one.wc.mainFrame.framesInSubtree) if (await f.executeJavaScript(out).catch(() => 0)) return;
    for (const f of v.wc.mainFrame.framesInSubtree) if (await f.executeJavaScript(into, true).catch(() => 0)) return;
    say(`pip ${v.id} none`);
}

function menu(v, p, guesses) {
    if (v.wc.isDestroyed()) return;
    const list = [], add = (label, act) => list.push({ label, act });
    if (speller.on && p.isEditable && p.misspelledWord) {
        for (const g of guesses) add(g, () => v.wc.replaceMisspelling(g));
        // Put in its own place once more, so that it is looked at again.
        add('Add to dictionary', () => speller.ask('learn', [p.misspelledWord]).then(() => v.wc.isDestroyed() || v.wc.replaceMisspelling(p.misspelledWord)));
    }
    if (p.mediaType === 'video') add('Picture in picture', () => pip(v));
    if (web(p.linkURL)) {
        add('Open link in new tab', () => say(`open-behind ${v.id} ${p.linkURL}`));
        add('Copy link address', () => say('clip ' + escape(p.linkURL)));
        add('Save link', () => v.wc.downloadURL(p.linkURL));
    }
    if (p.mediaType === 'image' && web(p.srcURL)) {
        add('Open picture in new tab', () => say(`open-behind ${v.id} ${p.srcURL}`));
        add('Save picture', () => v.wc.downloadURL(p.srcURL));
    }
    if (p.isEditable) {
        if (p.selectionText) { add('Cut', () => { feed(v, { type: 'edit', what: 'cut' }); copied(); }); }
        if (p.selectionText) { add('Copy', () => { feed(v, { type: 'edit', what: 'copy' }); copied(); }); }
        add('Paste', () => say('want-paste'));
        add('Select all', () => feed(v, { type: 'edit', what: 'selectAll' }));
    } else if (p.selectionText) {
        add('Copy', () => { feed(v, { type: 'edit', what: 'copy' }); copied(); });
        add('Search the web for this', () => say(`search ${v.id} ${escape(p.selectionText).slice(0, 500)}`));
    }
    if (!list.length) {
        add('Back', () => v.wc.navigationHistory.goBack());
        add('Reload', () => v.wc.reload());
        add('Print', () => v.wc.print());
        add('Inspect', () => v.wc.openDevTools({ mode: 'detach' }));
    }
    v.entries = list;
    say(`menu ${v.id} ${Math.round(p.x)} ${Math.round(p.y)} ${Math.round(260 * zoom)} ${list.length}`);
    list.forEach((x, i) => say(`item ${v.id} ${i} 1 0 ${x.label}`));
}

/* ---- keys ---- */

const NAMES = { 65289: 'Tab', 65293: 'Enter', 65307: 'Escape', 65288: 'Backspace', 32: 'Space', 65379: 'Insert', 65535: 'Delete', 65360: 'Home', 65361: 'Left', 65362: 'Up', 65363: 'Right', 65364: 'Down', 65365: 'PageUp', 65366: 'PageDown', 65367: 'End' };
const held = m => { const l = []; if (m & 1) l.push('shift'); if (m & 4) l.push('control'); if (m & 8) l.push('alt'); return l; };

// Chromium runs frames of other sites in processes of their own, and a page that is drawn into memory does not hand
// clicks and keys on to those. So each such frame is reached by the debugger: `v.kids` holds its session there, and
// the page is asked what lies under the cursor. Pages without such frames have none of this.
const CODES = { Tab: 9, Enter: 13, Escape: 27, Backspace: 8, Space: 32, Insert: 45, Delete: 46, Home: 36, Left: 37, Up: 38, Right: 39, Down: 40, PageUp: 33, PageDown: 34, End: 35 };
const HELD = { alt: 1, control: 2, shift: 8 }, DOWN = { leftButtonDown: 1, rightButtonDown: 2, middleButtonDown: 4 };
const tell = (v, kid, what, more) => v.wc.debugger.sendCommand(what, more, kid?.id);

function on_kid(v, method, p, from) {
    if (method === 'Target.detachedFromTarget') {
        const gone = v.kids.get(p.sessionId), within = k => k && (k === gone || within(k.holder));
        if (!gone) return;
        for (const x of ['over', 'typing', 'grabbed']) if (within(v[x])) v[x] = null;
        for (const k of [...v.kids.values()].filter(within)) v.kids.delete(k.id);
    }
    if (method !== 'Target.attachedToTarget' || p.targetInfo.type !== 'iframe') return;
    const kid = { id: p.sessionId, frame: p.targetInfo.targetId, holder: v.kids.get(from) || null, x: 0, y: 0 };
    v.kids.set(kid.id, kid);
    watch_kids(v, kid);
    tell(v, kid.holder, 'DOM.enable', {}).catch(() => { });
}

function watch_kids(v, kid) {
    tell(v, kid, 'Target.setAutoAttach', { autoAttach: true, waitForDebuggerOnStart: false, flatten: true, filter: [{ type: 'iframe' }] }).catch(() => { });
}

// The innermost frame of its own process at a place of the page, in the page's own pixels, or null.
async function under(v, x, y, holder = null) {
    const near = [...v.kids.values()].filter(k => k.holder === holder);
    if (!near.length) return holder;
    const hit = await tell(v, holder, 'DOM.getNodeForLocation', { x: Math.floor(x), y: Math.floor(y) }).catch(() => null);
    for (const kid of hit ? near : []) {
        kid.node ??= (await tell(v, holder, 'DOM.getFrameOwner', { frameId: kid.frame }).catch(() => null))?.backendNodeId;
        if (kid.node !== hit.backendNodeId) continue;
        const box = await tell(v, holder, 'DOM.getBoxModel', { backendNodeId: kid.node }).catch(() => null);
        if (!box) return holder;
        [kid.x, kid.y] = [(holder?.x || 0) + box.model.content[0], (holder?.y || 0) + box.model.content[1]];
        return under(v, x - box.model.content[0], y - box.model.content[1], kid);
    }
    return holder;
}

function feed(v, e) {
    if (!v.kids.size && !v.feeding && e.type !== 'drop') { if (e.type === 'letters') letters(v, null, e.text); else if (e.type === 'text') v.wc.insertText(e.text); else if (e.type === 'edit') v.wc[e.what](); else if (e.type === 'compose') tell(v, null, 'Input.imeSetComposition', e.more).catch(() => { }); else v.wc.sendInputEvent(e); return; }
    // One after the other, but a frame that hangs does not hold up the rest for long. Of moves that have to wait, only the last one counts.
    if (e.type === 'mouseMove' && v.moving) { Object.assign(v.moving, e); return; }
    if (e.type === 'mouseMove') v.moving = e; else v.moving = null;
    const mine = v.feeding = (v.feeding || Promise.resolve()).then(() => Promise.race([deliver(v, e), new Promise(r => setTimeout(r, 3000))])).catch(() => { }).then(() => { if (v.feeding === mine) v.feeding = null; });
}

async function deliver(v, e) {
    if (v.moving === e) v.moving = null;
    const modifiers = (e.modifiers || []).reduce((n, m) => n | (HELD[m] || 0), 0);
    if (e.type.startsWith('mouse')) {
        const x = e.x / zoom, y = e.y / zoom, kid = v.grabbed === undefined || v.grabbed === null ? await under(v, x, y) : v.grabbed;
        if (e.type === 'mouseDown') {
            v.grabbed = kid;
            // The cursor for typing goes along.
            if (v.typing !== kid) {
                if (v.typing) await tell(v, v.typing, 'Emulation.setFocusEmulationEnabled', { enabled: false }).catch(() => { });
                if (kid) await tell(v, kid, 'Emulation.setFocusEmulationEnabled', { enabled: true });
                v.typing = kid;
            }
        } else if (e.type === 'mouseUp') v.grabbed = null;
        const buttons = (e.modifiers || []).reduce((n, m) => n | (DOWN[m] || 0), 0);
        if (v.over && v.over !== kid) await tell(v, v.over, 'Input.dispatchMouseEvent', { type: 'mouseMoved', x: -1, y: -1, button: 'none', buttons }).catch(() => { });
        v.over = kid;
        if (!kid) return v.wc.sendInputEvent(e);
        const type = { mouseDown: 'mousePressed', mouseUp: 'mouseReleased', mouseMove: 'mouseMoved', mouseWheel: 'mouseWheel' }[e.type];
        // Waiting for a wheel to be done would hold up what comes after it.
        const done = tell(v, kid, 'Input.dispatchMouseEvent', { type, x: x - kid.x, y: y - kid.y, modifiers, buttons, button: e.button || 'none', clickCount: e.clickCount || 0, ...(e.type === 'mouseWheel' ? { deltaX: -e.deltaX, deltaY: -e.deltaY } : {}) });
        if (e.type === 'mouseWheel') done.catch(() => { }); else await done;
        return;
    }
    if (e.type === 'drop') {
        const x = e.x / zoom, y = e.y / zoom, kid = await under(v, x, y);
        for (const type of ['dragEnter', 'dragOver', 'dragOver', 'drop']) await tell(v, kid, 'Input.dispatchDragEvent', { type, x: x - (kid?.x || 0), y: y - (kid?.y || 0), data: { items: [], files: e.files, dragOperationsMask: 1 } });
        return;
    }
    const kid = v.typing, k = e.keyCode;
    if (e.type === 'letters') return letters(v, kid, e.text);
    if (!kid) { if (e.type === 'text') return v.wc.insertText(e.text); if (e.type === 'compose') return tell(v, null, 'Input.imeSetComposition', e.more); if (e.type === 'edit') return v.wc[e.what](); return v.wc.sendInputEvent(e); }
    if (e.type === 'text') return tell(v, kid, 'Input.insertText', { text: e.text });
    if (e.type === 'compose') return tell(v, kid, 'Input.imeSetComposition', e.more);
    if (e.type === 'edit') return tell(v, kid, 'Input.dispatchKeyEvent', { type: 'rawKeyDown', commands: [e.what] });
    if (e.type === 'char') return tell(v, kid, 'Input.dispatchKeyEvent', { type: 'char', text: k, key: k, modifiers });
    const vk = CODES[k] || { Shift: 16, Control: 17, Alt: 18 }[k] || (/^F\d+$/.test(k) ? 111 + +k.slice(1) : /^[a-z0-9]$/i.test(k) ? k.toUpperCase().charCodeAt(0) : 0);
    const name = { Space: ' ', Left: 'ArrowLeft', Up: 'ArrowUp', Right: 'ArrowRight', Down: 'ArrowDown' }[k] || k;
    const code = /^(Shift|Control|Alt)$/.test(k) ? k + 'Left' : /^[a-z]$/i.test(k) ? 'Key' + k.toUpperCase() : /^\d$/.test(k) ? 'Digit' + k : k === 'Space' || !vk ? k : name;
    return tell(v, kid, 'Input.dispatchKeyEvent', { type: e.type === 'keyDown' ? 'rawKeyDown' : 'keyUp', key: name, code, windowsVirtualKeyCode: vk, modifiers, autoRepeat: !!e.modifiers?.includes('isautorepeat') });
}

// Electron has no `prompt()`. The page's script waits here until the reader has answered, as with the other dialogs.
ipcMain.on('prompt', (event, text, preset) => {
    const v = of(event.sender), frame = event.senderFrame;
    // A page of another site inside this one may not ask, as in every browser.
    if (!v || v.hushed || !frame || frame.origin !== event.sender.mainFrame.origin) { event.returnValue = null; return; }
    ask(v, 'prompt', host(frame.url), String(text), String(preset), (yes, answer) => { event.returnValue = yes ? answer : null; });
});

// Where the caret of the page is, from caret.js. Each frame counts from its own corner. One within the page's own
// process is found by its place in its parent; the corner of one with a process of its own is known from the click.
ipcMain.on('caret', (event, line) => {
    const v = of(event.sender), frame = event.senderFrame;
    if (!v || !frame || typeof line !== 'string' || !/^(-?\d+( -?\d+){3})?$/.test(line)) return;
    const mine = `${frame.processId} ${frame.routingId}`;
    if (!line) { if (v.caret === mine) { v.caret = null; say(`caret ${v.id} 0`); } return; }
    v.caret = mine;
    const [x, y, w, h] = line.split(' ').map(Number), kid = frame.parent ? v.typing : null;
    say(`caret ${v.id} 1 ${[x + (kid?.x || 0), y + (kid?.y || 0), w, h].map(n => Math.round(n * zoom)).join(' ')}`);
});

const named = sym => NAMES[sym] || (sym >= 65470 && sym <= 65481 ? 'F' + (sym - 65469) : String.fromCodePoint(sym >= 0x01000000 ? sym - 0x01000000 : sym));

// A key goes down; `char` is what it types. Down again before it was let go, it repeats.
function press(v, code, m, char) {
    const modifiers = v.pressed.has(code) ? [...m, 'isautorepeat'] : m;
    v.pressed.add(code);
    feed(v, { type: 'keyDown', keyCode: code, modifiers });
    if (char) feed(v, { type: 'char', keyCode: char, modifiers });
}

function let_go(v, code, m) { if (v.pressed.delete(code)) feed(v, { type: 'keyUp', keyCode: code, modifiers: m }); }

// Shift, Control and Alt are keys to a page too. They come as the set of those that are down now.
function hold_mods(v, mods) {
    for (const [bit, code] of [[1, 'Shift'], [4, 'Control'], [8, 'Alt']]) if ((mods ^ v.mods) & bit) {
        v.mods ^= bit;
        feed(v, { type: mods & bit ? 'keyDown' : 'keyUp', keyCode: code, modifiers: held(v.mods) });
    }
}

function let_all_go(v) {
    for (const code of [...v.pressed]) let_go(v, code, []);
    hold_mods(v, 0);
}

function key(v, sym, mods) {
    const m = held(mods), code = named(sym);
    press(v, code, m, mods & 12 ? '' : code === 'Enter' ? '\r' : code === 'Space' ? ' ' : code.length === 1 ? code : '');
    if (mods === 4) {
        if (code === 'a') feed(v, { type: 'edit', what: 'selectAll' });
        if (code === 'c') { feed(v, { type: 'edit', what: 'copy' }); copied(); }
        if (code === 'x') { feed(v, { type: 'edit', what: 'cut' }); copied(); }
        if (code === 'z') feed(v, { type: 'edit', what: 'undo' });
        if (code === 'y') feed(v, { type: 'edit', what: 'redo' });
    }
    if (mods === 5 && /^z$/i.test(code)) feed(v, { type: 'edit', what: 'redo' });
}

// Two fingers on the screen. `by` is a thousandth of the logarithm of how much larger, and 0 the end.
function pinch(v, x, y, by) {
    if (!by) { v.pinch = null; return; }
    const p = v.pinch ??= { x, y, by: 0 };
    p.by += by;
    if (p.busy) return;
    p.busy = true;
    // Chromium keeps the corner of the page where it is. The wheel then moves it so that what is between the
    // fingers stays there. What comes in meanwhile makes up the next step.
    (async () => {
        if (p.scale === undefined) await v.wc.setVisualZoomLevelLimits(1, 5);
        p.scale ??= (await tell(v, null, 'Page.getLayoutMetrics')).cssVisualViewport.scale;
        while (p.by) {
            const to = Math.min(Math.max(p.scale * Math.exp(p.by / 1000), 1), 5), more = to / p.scale - 1;
            p.by = 0;
            if (!more) continue;
            p.scale = to;
            await tell(v, null, 'Emulation.setPageScaleFactor', { pageScaleFactor: to });
            // Asked for its answer, the page has really taken the new scale; a wheel before that undoes it.
            await tell(v, null, 'Page.getLayoutMetrics');
            v.wc.sendInputEvent({ type: 'mouseWheel', x: p.x, y: p.y, deltaX: -p.x * more, deltaY: -p.y * more, hasPreciseScrollingDeltas: true, canScroll: true });
        }
    })().catch(() => {}).then(() => { p.busy = false; });
}

// What an input method puts together, with the caret as a place in its bytes.
function compose(v, line) {
    const cut = line.indexOf(' '), text = cut < 0 ? '' : line.slice(cut + 1);
    if (!text && !v.composing) return;
    v.composing = !!text;
    const at = Buffer.from(text).subarray(0, parseInt(line) || 0).toString().length;
    feed(v, { type: 'compose', more: { text, selectionStart: at, selectionEnd: at } });
}

// Each as a key that has no name, only a letter.
const letters = (v, kid, text) => Promise.all([...text].map(c => tell(v, kid, 'Input.dispatchKeyEvent', { type: 'char', text: c, unmodifiedText: c }).catch(() => { })));
function type(v, text) {
    // The end of a composition is one piece, more than a letter was no key, and Chromium knows only the keys of
    // an English keyboard.
    if (v.composing) { v.composing = false; feed(v, { type: 'text', text }); return; }
    // `insertText` would overtake the keys a busy page has not come to yet, and turn "für" into "frü".
    if ([...text].length > 1 || text < ' ' || text > '~') { feed(v, { type: [...text].length > 40 || /[\x00-\x1f]/.test(text) ? 'text' : 'letters', text }); return; }
    press(v, text, /[A-Z]/.test(text) ? ['shift'] : [], text);
}

const BUTTONS = [, 'left', 'middle', 'right'];

const FILL = `const seen = e => e && e.offsetParent !== null && !e.disabled && !e.readOnly;
const put = (e, t) => { e.focus(); Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(e, t);
  e.dispatchEvent(new Event('input', { bubbles: true })); e.dispatchEvent(new Event('change', { bubbles: true })); };
const all = [...document.querySelectorAll('input')].filter(seen);
const p = all.find(e => e.type === 'password');
const names = all.filter(e => ['text', 'email', 'tel', ''].includes(e.type));
let u = names.find(e => /user|email|login/i.test(e.autocomplete + e.name + e.id));
if (p) { const before = all.slice(0, all.indexOf(p)).filter(e => names.includes(e)); u = before.pop() || u; }
if (u && user) put(u, user);
if (p && pass) put(p, pass);`;

function show(v) {
    if (scr.active === v) return;
    if (scr.active && !scr.active.wc.isDestroyed()) { let_all_go(scr.active); scr.active.wc.stopPainting(); }
    // A page is in one window only.
    if (v) gone(v);
    scr.active = v;
    scr.fresh = null;
    if (v) { v.win.setContentSize(scr.width, scr.height); v.wc.startPainting(); v.wc.invalidate(); }
}

/* ---- web push, see push.js ---- */

const push = new Push(app.getPath('userData'), {
    say, known, view_of: of,
    ask: (v, where) => new Promise(done => {
        const before = known('notifications', where);
        if (before !== undefined) return done(before);
        // The browser remembers a yes and tells it back with `decided`, but only after this answer.
        ask(v, 'notifications', where, '', '', yes => { if (yes) decided.set(`notifications ${where}`, true); done(yes); });
    }),
    find_page: (url, origin) => [...views.values()].find(v => !v.alone && !v.jar && v.wc.getURL() === url && new URL(url).origin === origin)?.id,
    porter: async () => {
        dress(session.defaultSession);
        const win = new BrowserWindow({ show: false, webPreferences: { offscreen: true, sandbox: true, contextIsolation: true } });
        win.webContents.stopPainting();
        await win.loadURL('about:blank');
        return win.webContents;
    },
    // A notification's picture, as 64 by 64 pixels of red, green, blue and alpha.
    picture: async url => {
        if (!/^https?:/i.test(url)) return '';
        const r = await session.defaultSession.fetch(url, { signal: AbortSignal.timeout(4000) });
        const image = nativeImage.createFromBuffer(Buffer.from(await r.arrayBuffer()));
        if (image.isEmpty()) return '';
        const b = image.resize({ width: 64, height: 64, quality: 'good' }).toBitmap({ scaleFactor: 1 });
        for (let i = 0; i < b.length; i += 4) { const blue = b[i]; b[i] = b[i + 2]; b[i + 2] = blue; }
        return b.toString('base64');
    },
});
ipcMain.handle('spell', (event, words) => of(event.sender) && Array.isArray(words) ? speller.ask('check', words) : []);
ipcMain.handle('push', (event, what, scope, key) => push.asked(event, what, scope, key));

/* ---- lines from the browser ---- */

function run(line) {
    const cut = line.indexOf(' '), verb = cut < 0 ? line : line.slice(0, cut), rest = cut < 0 ? '' : line.slice(cut + 1);
    if (leaving || guard.line(verb, rest)) return;
    if (verb.startsWith('push') && push.line(verb, rest)) return;
    switch (verb) {
        case 'ack': { const s = screens[+rest] || screens[0]; s.waiting = false; send(s); return; }
        case 'screen': { const s = screens[+rest]; if (!s || s === scr) return; if (scr.active && !scr.active.wc.isDestroyed()) let_all_go(scr.active); scr = s; if (s.active) s.active.wc.focus(); return; }
        case 'size': { const [w, h] = rest.split(' ').map(Number); scr.width = Math.min(Math.max(w || 1, 50), MAX_W); scr.height = Math.min(Math.max(h || 1, 50), MAX_H); if (scr.active) scr.active.win.setContentSize(scr.width, scr.height); return; }
        case 'zoom': zoom = Math.min(Math.max(parseFloat(rest) || 1, 0.25), 5); for (const v of views.values()) v.wc.setZoomFactor(zoom); return;
        case 'dark': dark = rest === '1'; nativeTheme.themeSource = dark ? 'dark' : 'system'; return;
        case 'passkeys': passkeys.allow(+rest || 0); return;
        case 'passkey-done': case 'passkey-way': case 'passkey-key': passkeys.run(verb, rest); return;
        case 'signal': guard.gpc = rest === '1'; return;
        case 'dns': secureNames(rest); return;
        case 'proxy':
            if (rest === proxy) return;
            proxy = rest;
            const all = [session.defaultSession, session.fromPartition('private'), ...kept.values()], rules = proxy_rules();
            way = Promise.all(all.map(s => s.setProxy(rules))).then(() => Promise.all(all.map(s => s.closeAllConnections()))).catch(() => { });
            for (const v of views.values()) v.wc.setWebRTCIPHandlingPolicy(guard.calls(proxy));
            return;
        case 'cookies': case 'cookies-over': take_cookies(rest, verb === 'cookies-over'); return;
        case 'move-cookies': give_cookies(rest); return;
        case 'block': blocking = rest === '1'; return;
        case 'hosts': fs.readFile(rest, 'utf8', (e, text) => {
            if (e) return;
            const found = new Set();
            // Only rules against a whole host; this engine takes no others.
            for (const m of text.matchAll(/"url-filter":"\^\[a-z-\]\+:\/\/\(\[\^\/\]\+\\\\\.\)\?((?:[a-z0-9-]+\\\\\.)+[a-z0-9-]+)\[\^a-z0-9_\.%-\]"(?!.*(?:if|unless)-domain).*"type":"block"/g)) found.add(m[1].replace(/\\/g, ''));
            blocked = found;
        }); return;
        case 'spell': speller.on = rest === 'on'; if (!speller.on) speller.end(); return;
        case 'answer': take_answer(rest); return;
        case 'decided': { const [kind, where, how] = rest.split(' '); if (how === '-') decided.delete(`${kind} ${where}`); else decided.set(`${kind} ${where}`, how === '1'); return; }
        case 'dl-again': {
            const [who, url] = rest.split(' ');
            if (!web(url || '')) return;
            const s = who === 'alone' ? session.fromPartition('private') : session.defaultSession;
            dress(s);
            way.then(() => s.downloadURL(url)).catch(() => { });
            return;
        }
        case 'dl-stop': fetching.get(+rest)?.cancel(); return;
        case 'jar-sites': jar_sites = rest.split(' ').filter(Boolean).map(x => x.split('=')).map(([where, n]) => [where, +n]); return;
        case 'drop-jar': {
            const n = +rest;
            if (!(n > 0)) return;
            for (const v of [...views.values()]) if (v.jar === n) { views.delete(v.id); drop_questions(v); gone(v); v.win.destroy(); }
            const s = home(n);
            // Chromium holds the folder open while it runs, so it is emptied rather than deleted.
            s.clearData().then(() => s.clearCache()).then(() => s.cookies.flushStore()).catch(() => { });
            return;
        }
        case 'clear-data': guard.sweep('').then(() => say('cleared 1'), () => say('cleared 0')); return;
        // Nothing loads before the sites of the last run are forgotten.
        case 'sweep': way = way.then(() => guard.sweep(rest)).catch(() => { }); return;
        case 'forget-site': guard.forget([rest]).then(() => say('cleared 1'), () => say('cleared 0')); return;
        case 'quit-sweep':
            leaving = true;
            for (const v of views.values()) v.win.destroy();
            views.clear();
            Promise.race([guard.end(rest), new Promise(r => setTimeout(r, 4000))]).catch(() => { }).then(() => app.exit(0));
            return;
        case 'show': show(views.get(+rest) || null); return;
        // Forgotten first, or the windows that close now would be told as tabs their pages closed.
        case 'quit': views.clear(); app.exit(0); return;
    }
    const gap = rest.indexOf(' '), id = +(gap < 0 ? rest : rest.slice(0, gap)), arg = gap < 0 ? '' : rest.slice(gap + 1);
    let v = views.get(id);
    // `load`, `load-private`, or `load-c3` for the third container.
    const place = /^load(-private|-c([1-9]\d*))?$/.exec(verb);
    if (place) {
        if (!id) return;
        const jar = +(place[2] || 0);
        if (v && !v.alone && v.jar !== jar) { views.delete(id); drop_questions(v); gone(v); v.win.destroy(); v = null; }
        v ||= open(id, place[1] === '-private', jar);
        v.guard.fresh = true;
        way.then(() => v.wc.isDestroyed() || v.wc.loadURL(arg)).catch(() => { });
        return;
    }
    if (!v) return;
    const n = arg.split(' ').map(Number), wc = v.wc;
    if (verb === 'down' || verb === 'key' || verb === 'text') guard.touched(v);
    switch (verb) {
        case 'close': views.delete(id); drop_questions(v); gone(v); v.win.destroy(); return;
        case 'back': wc.navigationHistory.goBack(); return;
        case 'forward': wc.navigationHistory.goForward(); return;
        case 'reload': wc.reload(); return;
        case 'shield': guard.tell(v); return;
        case 'stop': wc.stop(); return;
        case 'focus':
            if (arg === '1') wc.focus(); else let_all_go(v);
            // The window behind the page is never shown, so Chromium would say that nothing in it has the focus.
            tell(v, null, 'Emulation.setFocusEmulationEnabled', { enabled: arg === '1' }).catch(() => { });
            return;
        case 'mute': v.muted = arg === '1'; v.hush(); return;
        case 'print': wc.print(); return;
        case 'pip': pip(v); return;
        case 'swipe-ask': swiped(v); return;
        case 'inspect': wc.openDevTools({ mode: 'detach' }); return;
        case 'unfull': wc.executeJavaScriptInIsolatedWorld(99, [{ code: 'document.exitFullscreen()' }]).catch(() => { }); return;
        case 'find': v.sought = arg; if (arg) wc.findInPage(arg); else wc.stopFindInPage('keepSelection'); return;
        case 'find-next': if (v.sought) wc.findInPage(v.sought, { findNext: false }); return;
        case 'find-prev': if (v.sought) wc.findInPage(v.sought, { findNext: false, forward: false }); return;
        case 'paste': clipboard.writeText(unescape(arg)); feed(v, { type: 'edit', what: 'paste' }); return;
        case 'option': { const e = v.entries?.[+arg]; v.entries = null; say('menu-close'); e?.act(); return; }
        case 'down': { const [x, y, m, b, clicks] = n, button = BUTTONS[b] || 'left'; wc.focus(); v.held.push(button + 'ButtonDown'); feed(v, { type: 'mouseDown', x, y, button, clickCount: clicks || 1, modifiers: [...held(m), ...v.held] }); return; }
        case 'up': { const [x, y, m, b] = n, button = BUTTONS[b] || 'left'; v.held = v.held.filter(h => h !== button + 'ButtonDown'); feed(v, { type: 'mouseUp', x, y, button, clickCount: 1, modifiers: held(m) }); return; }
        case 'move': { const [x, y, m] = n; feed(v, { type: 'mouseMove', x, y, modifiers: [...held(m), ...v.held] }); return; }
        case 'wheel': { const [x, y, dx, dy, m] = n; feed(v, { type: 'mouseWheel', x, y, deltaX: -dx / 10, deltaY: -dy / 10, ...(m & 16 ? { hasPreciseScrollingDeltas: true } : {}), canScroll: true, modifiers: held(m) }); return; }
        case 'key': key(v, n[0], n[1]); return;
        case 'pinch': pinch(v, n[0], n[1], n[2]); return;
        case 'drop-file': (v.files ??= []).push(arg); return;
        case 'drop': if (v.files) feed(v, { type: 'drop', x: n[0], y: n[1], files: v.files }); v.files = null; return;
        case 'key-up': let_go(v, named(n[0]), held(n[1])); return;
        case 'mods': hold_mods(v, n[0]); return;
        case 'tap': key(v, n[0], 0); let_go(v, named(n[0]), []); return;
        case 'text': type(v, arg); return;
        case 'preedit': compose(v, arg); return;
        case 'fill': {
            const [where, user, pass] = arg.split('\t');
            if (wc.getURL().startsWith('https://') && host(wc.getURL()) === where && pass !== undefined)
                wc.executeJavaScriptInIsolatedWorld(99, [{ code: `{ const user = ${JSON.stringify(unescape(user))}, pass = ${JSON.stringify(unescape(pass))}; ${FILL} }` }]).catch(() => { });
            return;
        }
        case 'js': if (process.env.PLATELET_DEBUG) wc.executeJavaScript(arg).then(r => say(`js ${id} ok ${r}`), e => say(`js ${id} bad ${e}`)); return;
    }
}

app.on('window-all-closed', () => { });
// A certificate that nobody known vouches for, such as a router's own. The reader may take this very one
// for this site, unless the site is known to want safe connections only (HSTS).
app.on('certificate-error', (e, wc, url, error, cert, done, main) => {
    e.preventDefault();
    const v = of(wc), h = host(url), kind = 'cert:' + crypto.createHash('sha256').update(Buffer.from(cert.data.replace(/-----[^-]+-----|\s/g, ''), 'base64')).digest('hex');
    if (!v) return done(false);
    strict(wc.session, h).then(so => {
        if (!so && decided.get(`${kind} ${h}`) === true) return done(true);
        // The page itself is asked about; a part of it from elsewhere only stays away.
        if (main && !(v.guard.plain && guard.failed(v, url))) {
            if (!so) say(`stopped ${v.id} ${kind} ${url}`);
            else { say(`failed-at ${v.id} ${url}`); say(`fail ${v.id} The site's certificate is not valid. The site asked for safe connections only, so there is no way around that.`); }
        }
        done(false);
    });
});
// Chromium does not say whether it knows a site as strict. But it changes the address of one before anything
// goes out, and port 1 is one that it never connects to.
function strict(s, h) {
    return new Promise(tell => {
        const r = electronNet.request({ url: `http://${h}:1/`, session: s, redirect: 'manual' });
        const end = so => { clearTimeout(late); tell(so); try { r.abort(); } catch { } };
        const late = setTimeout(end, 3000, true);
        r.on('redirect', (code, how, to) => end(to.startsWith('https:')));
        r.on('error', () => end(false));
        r.on('response', () => end(false));
        r.end();
    });
}
// Sites turn away what does not call itself a browser.
app.userAgentFallback = app.userAgentFallback.replace(/ (Electron|platelet-media|Platelet)\/\S+/gi, '');
// As Chrome says it, and as the light engine does: app/net.blood.
if (windows) app.userAgentFallback = app.userAgentFallback.replace(/(Chrome\/\d+)[\d.]+/, '$1.0.0.0');

app.whenReady().then(async () => {
    // Electron as its makers build it has no Widevine and no `components`.
    if (components) await fetch_widevine();
    listen();
});

async function fetch_widevine() {
    // Asking for a newer Widevine tells Google that somebody uses this program, so it is done once a week only.
    const asked = path.join(app.getPath('userData'), 'widevine-asked');
    const day = 86400000, last = (() => { try { return fs.statSync(asked).mtimeMs; } catch { return 0; } })();
    const have = (() => { try { return fs.readdirSync(path.join(app.getPath('userData'), 'WidevineCdm')).some(f => /^\d/.test(f)); } catch { return false; } })();
    if (have && Date.now() - last < 7 * day) components.updatesEnabled = false;
    else components.whenReady().then(() => fs.writeFileSync(asked, ''), () => { });
    // Fetches Google's Widevine on the first start; pages load once it is there. Without a
    // connection, everything but protected video still works.
    await Promise.race([components.whenReady().catch(e => say('log widevine ' + e)), new Promise(r => setTimeout(r, 20000))]);
}

function listen() {
    say('ready');
    let rest = '';
    wire.setEncoding('utf8');
    wire.on('data', d => { rest += d; const lines = rest.split('\n'); rest = lines.pop(); for (const l of lines) try { run(l); } catch (e) { say('log ' + e); } });
}
