// The chrome.* / browser.* functions, for one extension. The engine calls this with
// { id, manifest, messages, page, handler } before any script of the extension runs, in the
// extension's own JavaScript world, or in the page itself for the extension's own pages.
(function (EXT) {
    "use strict";
    if (globalThis.__platelet) return;
    const bridge = webkit.messageHandlers[EXT.handler];
    const host = async (op, data) => { const r = await bridge.postMessage(JSON.stringify({ op, ...data })); return r === "" || r == null ? undefined : JSON.parse(r); };
    const root = `platelet-ext://${EXT.id}/`;
    const clone = (v) => (v === undefined ? undefined : JSON.parse(JSON.stringify(v)));
    // The manifest as add-ons see it, with the words of its __MSG_name__ places filled in.
    const worded = (v) => typeof v === "string" ? v.replace(/__MSG_(\w+)__/g, (all, key) => text(key) || all)
        : Array.isArray(v) ? v.map(worded)
        : v && typeof v === "object" ? Object.fromEntries(Object.entries(v).map(([k, x]) => [k, worded(x)])) : v;
    let lastError = null;

    const event = () => {
        const all = new Set();
        return { addListener: (f) => { if (typeof f === "function") all.add(f); }, removeListener: (f) => all.delete(f), hasListener: (f) => all.has(f), hasListeners: () => all.size > 0,
            fire: (...a) => { for (const f of [...all]) try { f(...a); } catch (e) { console.error(e); } }, all };
    };
    const inert = (...names) => Object.fromEntries(names.map((n) => [n, event()]));

    // Works with a callback last, as in Chrome, and with the promise it returns, as in Firefox.
    const call = (f) => (...a) => {
        const back = typeof a[a.length - 1] === "function" ? a.pop() : null;
        const p = (async () => f(...a))();
        if (!back) return p;
        p.then((v) => back(v), (e) => { lastError = { message: String((e && e.message) || e) }; try { back(); } finally { lastError = null; } });
    };
    const nothing = call(async () => undefined);

    // Messages and ports.
    const onMessage = event(), onConnect = event(), ports = new Map(), changed = event(), onInstalled = event(), onStartup = event();
    const makePort = (id, name, sender, post) => {
        const port = { name, sender, onMessage: event(), onDisconnect: event(), postMessage: (m) => post("data", clone(m)), disconnect: () => { ports.delete(id); post("close"); } };
        ports.set(id, port);
        return port;
    };
    const deliver = async (m, sender) => {
        if (m && m.__port) {
            if (m.what === "open") {
                if (!onConnect.hasListeners()) return { no: 1 };
                const tab = sender.tab && sender.tab.id;
                onConnect.fire(makePort(m.__port, m.name, sender, (what, data) => host(tab ? "tabsend" : "send", { tab, msg: { __port: m.__port, what, data } }).catch(() => {})));
                return {};
            }
            const port = ports.get(m.__port);
            if (!port) return { no: 1 };
            if (m.what === "close") { ports.delete(m.__port); port.onDisconnect.fire(port); } else port.onMessage.fire(m.data, port);
            return {};
        }
        const waits = [];
        for (const f of [...onMessage.all]) {
            let answer, settle;
            const answered = new Promise((r) => { settle = r; });
            try { answer = f(m, sender, (v) => settle({ v })); } catch (e) { console.error(e); continue; }
            if (answer && typeof answer.then === "function") waits.push(answer.then((v) => (v === undefined ? null : { v }), (e) => ({ e: String((e && e.message) || e) })));
            else if (answer === true) waits.push(answered);
            else waits.push(Promise.race([answered, Promise.resolve(null)]));
        }
        if (!waits.length) return { no: 1 };
        // The first real answer wins. When every listener has passed, the answer is undefined.
        return await new Promise((done) => {
            let left = waits.length;
            for (const w of waits) w.then((r) => { if (r) done(r); else if (!--left) done({}); });
            setTimeout(done, 60000, {});
        });
    };
    const unwrap = (r) => {
        if (!r || r.no) throw new Error("Could not establish connection. Receiving end does not exist.");
        if (r.e) throw new Error(r.e);
        return r.v;
    };
    const connect = (op, extra, info) => {
        const id = crypto.randomUUID();
        const port = makePort(id, (info && info.name) || "", undefined, (what, data) => opened.then(() => host(op, { ...extra, msg: { __port: id, what, data } })).catch(() => {}));
        const opened = host(op, { ...extra, msg: { __port: id, what: "open", name: port.name } }).then((r) => { if (!r || r.no) { ports.delete(id); port.onDisconnect.fire(port); } });
        return port;
    };

    // Storage. The engine keeps it as one object per area.
    const area = (name) => ({
        get: call(async (keys) => {
            const all = (await host("storage", { area: name, act: "get" })) || {};
            if (keys == null) return all;
            if (typeof keys === "string") keys = [keys];
            const out = Array.isArray(keys) ? {} : { ...keys };
            for (const k of Array.isArray(keys) ? keys : Object.keys(keys)) if (k in all) out[k] = all[k];
            return out;
        }),
        set: call((items) => host("storage", { area: name, act: "set", items: clone(items) })),
        remove: call((keys) => host("storage", { area: name, act: "remove", keys: [].concat(keys) })),
        clear: call(() => host("storage", { area: name, act: "clear" })),
        getBytesInUse: call(async () => 0),
        setAccessLevel: nothing, onChanged: event(), QUOTA_BYTES: 10485760,
    });
    const storage = { local: area("local"), sync: area("sync"), session: area("session"), managed: { get: call(async () => ({})), onChanged: event() }, onChanged: changed };

    const text = (name, subs) => {
        if (name === "@@extension_id") return EXT.id;
        if (name === "@@ui_locale") return navigator.language.replace("-", "_");
        const m = EXT.messages[name.toLowerCase()];
        if (!m) return "";
        const list = subs == null ? [] : [].concat(subs);
        const put = (s) => s.replace(/\$(\d)/g, (_, n) => list[n - 1] ?? "");
        const holders = Object.fromEntries(Object.entries(m.placeholders || {}).map(([k, v]) => [k.toLowerCase(), v.content]));
        return put(m.message.replace(/\$([A-Za-z0-9_@]+)\$/g, (all, k) => holders[k.toLowerCase()] ?? all)).replace(/\$\$/g, "$");
    };

    const tabs = {
        query: call(async (q = {}) => (await host("tabs")).filter((t) => (q.active === undefined || t.active === q.active) && (!q.url || (t.url && [].concat(q.url).some((p) => fits(p, t.url)))))),
        get: call(async (id) => (await host("tabs")).find((t) => t.id === id)),
        getCurrent: call(async () => (await host("self")) || undefined),
        create: call(async (o = {}) => (await host("open", { url: new URL(o.url || "about:blank", root).href, behind: o.active === false })) || { id: -1, index: -1, windowId: 1, active: o.active !== false, url: o.url }),
        update: call(async (id, o) => {
            if (typeof id === "object" && id) { o = id; id = undefined; }
            await host("go", { tab: id ?? undefined, url: o.url && new URL(o.url, root).href, front: o.active === true || o.highlighted === true });
            return tabs.get(id ?? (await tabs.query({ active: true }))[0]?.id);
        }),
        move: call((ids, o) => Promise.all([].concat(ids).map((tab, k) => host("move", { tab, index: o.index < 0 ? -1 : o.index + k })))),
        captureVisibleTab: call(() => host("shot")), captureTab: call((id) => host("shot", { tab: typeof id === "number" ? id : undefined })),
        duplicate: call(async (id) => { const t = await tabs.get(id); return t && t.url && tabs.create({ url: t.url }); }),
        reload: call((id) => host("reload", { tab: typeof id === "number" ? id : undefined })),
        sendMessage: call(async (tab, msg) => unwrap(await host("tabsend", { tab, msg: clone(msg) ?? null }))),
        connect: (tab, info) => connect("tabsend", { tab }, info),
        executeScript: call(async (id, o) => { if (typeof id === "object") { o = id; id = undefined; } return [await host("run", { tab: id, code: o.code, files: o.file ? [o.file] : undefined })]; }),
        insertCSS: call(async (id, o) => { if (typeof id === "object") { o = id; id = undefined; } return host("css", { tab: id, code: o.code, files: o.file ? [o.file] : undefined }); }),
        removeCSS: nothing, remove: call((ids) => host("close", { tabs: [].concat(ids).map(String) })), detectLanguage: call(async () => "und"),
        onUpdated: event(), onActivated: event(), onRemoved: event(), onCreated: event(), onReplaced: event(), ...inert("onMoved", "onAttached", "onDetached", "onHighlighted", "onZoomChange"), TAB_ID_NONE: -1,
    };
    const fits = (pattern, url) => {
        if (pattern === "<all_urls>") return /^https?:/.test(url);
        const m = /^(\*|https?|platelet-ext):\/\/([^/]*)(\/.*)$/.exec(pattern);
        if (!m) return false;
        let u; try { u = new URL(url); } catch { return false; }
        const quote = (s) => s.replace(/[.+?^${}()|[\]\\]/g, "\\$&");
        if (m[1] === "*" ? !/^https?:$/.test(u.protocol) : u.protocol !== m[1] + ":") return false;
        const hostOk = m[2] === "*" || (m[2].startsWith("*.") ? u.hostname === m[2].slice(2) || u.hostname.endsWith(m[2].slice(1)) : u.hostname === m[2]);
        return hostOk && new RegExp("^" + quote(m[3]).replace(/\*/g, ".*") + "$").test(u.pathname + u.search);
    };
    const pack = (buffer) => { const b = new Uint8Array(buffer); let s = ""; for (let i = 0; i < b.length; i += 32768) s += String.fromCharCode(...b.subarray(i, i + 32768)); return btoa(s); };
    const unpack = (text) => Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
    const granted = [...(EXT.manifest.permissions || []), ...(EXT.manifest.host_permissions || []), ...(EXT.more || [])];

    const agreed = () => JSON.parse(localStorage.getItem("platelet:agreed") || "[]");
    const consent = { added: event(), removed: event() };
    const compare = (before, after) => {
        const more = after.filter((c) => !before.includes(c)), less = before.filter((c) => !after.includes(c));
        if (more.length) consent.added.fire({ permissions: [], origins: [], data_collection: more });
        if (less.length) consent.removed.fire({ permissions: [], origins: [], data_collection: less });
    };
    const agree = (after) => { const before = agreed(); localStorage.setItem("platelet:agreed", JSON.stringify(after)); compare(before, after); };
    // The extension's other pages hear of it from the browser.
    if (EXT.page) addEventListener("storage", (e) => { if (e.key === "platelet:agreed") compare(JSON.parse(e.oldValue || "[]"), JSON.parse(e.newValue || "[]")); });

    const timers = new Map();
    const alarms = {
        create: (name, o) => {
            if (typeof name === "object") { o = name; name = ""; }
            alarms.clear(name);
            const wait = o.when ? Math.max(0, o.when - Date.now()) : (o.delayInMinutes ?? o.periodInMinutes ?? 1) * 60000;
            const alarm = { name, scheduledTime: Date.now() + wait, periodInMinutes: o.periodInMinutes };
            const ring = () => {
                if (alarm.periodInMinutes) { alarm.scheduledTime = Date.now() + alarm.periodInMinutes * 60000; timers.set(name, [alarm, setTimeout(ring, alarm.periodInMinutes * 60000)]); } else timers.delete(name);
                alarms.onAlarm.fire({ ...alarm });
            };
            timers.set(name, [alarm, setTimeout(ring, Math.min(wait, 2147483647))]);
            return Promise.resolve();
        },
        clear: call(async (name = "") => { const t = timers.get(name); if (t) clearTimeout(t[1]); return timers.delete(name); }),
        clearAll: call(async () => { for (const t of timers.values()) clearTimeout(t[1]); timers.clear(); return true; }),
        get: call(async (name = "") => timers.get(name)?.[0]), getAll: call(async () => [...timers.values()].map((t) => t[0])), onAlarm: event(),
    };
    let popup = (EXT.manifest.browser_action || EXT.manifest.action || {}).default_popup || "";
    const action = {
        setBadgeText: nothing, setBadgeBackgroundColor: nothing, setBadgeTextColor: nothing, setIcon: nothing, setTitle: nothing, enable: nothing, disable: nothing,
        getBadgeText: call(async () => ""), getTitle: call(async () => EXT.manifest.name), setPopup: call(async (o) => { popup = o.popup; }), getPopup: call(async () => popup && new URL(popup, root).href),
        isEnabled: call(async () => true), openPopup: call(async () => { if (!popup) throw new Error("This extension has no popup."); await host("open", { url: new URL(popup, root).href }); }), onClicked: event(),
    };
    const register = (list) => host("register", { scripts: clone(list).map((s) => ({ ...s, js: (s.js || []).map((f) => f.file || f), css: (s.css || []).map((f) => f.file || f) })) });
    const scripting = {
        executeScript: call(async (o) => {
            const code = o.func ? `(${o.func})(...${JSON.stringify(o.args || [])})` : undefined;
            return [{ frameId: 0, result: await host("run", { tab: o.target.tabId, code, files: o.files, main: o.world === "MAIN" }) }];
        }),
        insertCSS: call((o) => host("css", { tab: o.target.tabId, code: o.css, files: o.files })), removeCSS: nothing,
        registerContentScripts: call(register), unregisterContentScripts: call((o) => host("unregister", { ids: o && o.ids })), getRegisteredContentScripts: call(async () => (await host("registered")) || []), updateContentScripts: call(register),
        ExecutionWorld: { ISOLATED: "ISOLATED", MAIN: "MAIN" },
    };
    // Cookies. The engine only hands out those of sites the extension was allowed.
    const cookieFits = (c, q) => (q.name == null || c.name === q.name) && (q.path == null || c.path === q.path) && (q.secure == null || c.secure === q.secure) && (q.session == null || c.session === q.session)
        && (q.domain == null || `.${c.domain.replace(/^\./, "")}`.endsWith("." + q.domain.replace(/^\./, "")))
        && (q.url == null || (() => {
            const u = new URL(q.url), d = c.domain.replace(/^\./, ""), p = c.path.replace(/\/$/, "");
            return (u.hostname === d || (!c.hostOnly && u.hostname.endsWith("." + d))) && (u.pathname === p || u.pathname.startsWith(p + "/")) && (!c.secure || u.protocol === "https:");
        })());
    const allCookies = async (q = {}) => (await host("cookies", { act: "get" })).filter((c) => cookieFits(c, q));
    const cookies = {
        getAll: call(allCookies),
        // The longest path is the one a site would see first.
        get: call(async (q) => (await allCookies({ url: q.url, name: q.name })).sort((a, b) => b.path.length - a.path.length)[0] || null),
        set: call(async (o) => {
            const u = new URL(o.url), domain = o.domain ? "." + o.domain.replace(/^\./, "") : u.hostname;
            await host("cookies", { act: "set", name: o.name || "", value: o.value || "", domain, path: o.path || "/", secure: !!o.secure, httpOnly: !!o.httpOnly, sameSite: o.sameSite, until: o.expirationDate });
            return cookies.get({ url: o.url, name: o.name || "" });
        }),
        remove: call(async (q) => {
            const c = await cookies.get(q);
            if (!c) return null;
            await host("cookies", { act: "remove", name: c.name, domain: c.domain, path: c.path });
            return { url: q.url, name: q.name, storeId: "firefox-default" };
        }),
        getAllCookieStores: call(async () => [{ id: "firefox-default", tabIds: (await host("tabs")).map((t) => t.id) }]), onChanged: event(),
        SameSiteStatus: { NO_RESTRICTION: "no_restriction", LAX: "lax", STRICT: "strict" }, OnChangedCause: { EXPLICIT: "explicit", OVERWRITE: "overwrite" },
    };
    // The engine says that something changed. What it was comes from comparing.
    let jar = null;
    const compareCookies = async () => {
        if (!cookies.onChanged.hasListeners()) return;
        const key = (c) => [c.domain, c.path, c.name].join("\n"), now = new Map((await allCookies()).map((c) => [key(c), c])), before = jar;
        jar = now;
        if (!before) return;
        for (const [k, c] of now) if (!before.has(k) || JSON.stringify(before.get(k)) !== JSON.stringify(c)) cookies.onChanged.fire({ removed: false, cause: "explicit", cookie: c });
        for (const [k, c] of before) if (!now.has(k)) cookies.onChanged.fire({ removed: true, cause: "explicit", cookie: c });
    };

    // Downloads. Each page keeps a list of those it has heard of.
    const loads = new Map();
    const noteLoad = (d) => {
        const old = loads.get(d.id), full = { exists: true, paused: false, danger: "safe", totalBytes: -1, startTime: new Date().toISOString(), ...old, ...d };
        loads.set(d.id, full);
        if (!old) downloads.onCreated.fire(clone(full));
        else downloads.onChanged.fire({ id: d.id, ...(old.state !== d.state && { state: { previous: old.state, current: d.state } }), ...(old.filename !== d.filename && { filename: { previous: old.filename, current: d.filename } }), ...(d.error && { error: { current: d.error } }) });
    };
    const downloads = {
        download: call(async (o) => {
            // Data an extension made itself exists only in its own page.
            if (/^(blob|data):/.test(o.url)) {
                const r = await fetch(o.url), ending = (r.headers.get("content-type") || "").split(/[/;+]/)[1];
                const saved = await host("save", { filename: o.filename || "download" + (ending ? "." + ending : ""), data: pack(await r.arrayBuffer()) });
                if (!saved) throw new Error("The file could not be written.");
                noteLoad({ id: saved.id, url: o.url, filename: saved.filename, state: "in_progress" });
                setTimeout(() => noteLoad({ id: saved.id, url: o.url, filename: saved.filename, state: "complete" }));
                return saved.id;
            }
            const r = await host("download", { url: o.url, filename: o.filename });
            if (!r) throw new Error("Only http and https addresses can be downloaded.");
            return r.id;
        }),
        search: call(async (q = {}) => [...loads.values()].filter((d) => (q.id == null || d.id === q.id) && (q.state == null || d.state === q.state) && (q.url == null || d.url === q.url)).map(clone)),
        cancel: call((id) => host("stop-download", { id })), erase: call(async (q = {}) => { const ids = [...loads.values()].filter((d) => q.id == null || d.id === q.id).map((d) => d.id); for (const id of ids) loads.delete(id); return ids; }),
        pause: nothing, resume: nothing, open: nothing, show: nothing, showDefaultFolder: nothing, removeFile: nothing, setShelfEnabled: nothing, setUiOptions: nothing, getFileIcon: call(async () => ""),
        ...inert("onChanged", "onCreated", "onErased", "onDeterminingFilename"),
        State: { IN_PROGRESS: "in_progress", INTERRUPTED: "interrupted", COMPLETE: "complete" }, FilenameConflictAction: { UNIQUIFY: "uniquify", OVERWRITE: "overwrite", PROMPT: "prompt" },
    };

    // Entries in the page's menu. The engine holds a copy, since it cannot wait for an answer.
    const entries = new Map();
    let entryCount = 0, listed = false;
    const listMenus = () => {
        if (listed) return;
        listed = true;
        queueMicrotask(() => {
            listed = false;
            const parents = new Set([...entries.values()].map((e) => String(e.parentId ?? "")));
            const contexts = (e) => e.contexts || (e.parentId != null && entries.has(e.parentId) ? contexts(entries.get(e.parentId)) : ["page"]);
            host("menus", { items: [...entries.values()].filter((e) => e.type !== "separator").map((e) => ({
                id: String(e.id), title: (e.title || "").replace(/&(?=\S)/g, ""), contexts: contexts(e), visible: e.visible, enabled: e.enabled,
                parent: parents.has(String(e.id)), under: e.parentId != null && entries.has(e.parentId) ? entries.get(e.parentId).title : "",
            })) }).catch(() => {});
        });
    };
    const menus = {
        create: (o, back) => { const id = o.id ?? ++entryCount; entries.set(id, { ...o, id }); listMenus(); if (back) setTimeout(back); return id; },
        update: call(async (id, o) => { const e = entries.get(id); if (e) { Object.assign(e, o, { id }); listMenus(); } }),
        remove: call(async (id) => { entries.delete(id); for (const [k, e] of entries) if (e.parentId === id) entries.delete(k); listMenus(); }),
        removeAll: call(async () => { entries.clear(); listMenus(); }),
        refresh: nothing, onClicked: event(), ...inert("onShown", "onHidden"),
        ContextType: Object.fromEntries(["all", "page", "frame", "selection", "link", "editable", "image", "video", "audio", "action", "browser_action", "page_action"].map((n) => [n.toUpperCase(), n])),
        ItemType: { NORMAL: "normal", CHECKBOX: "checkbox", RADIO: "radio", SEPARATOR: "separator" },
    };

    // The one kind of request this engine asks about: going to a user script.
    const askers = new Map();
    const asked = {
        addListener: (f, filter, extra) => { askers.set(f, { urls: (filter && filter.urls) || ["<all_urls>"], types: filter && filter.types, may: (extra || []).includes("blocking") }); },
        removeListener: (f) => askers.delete(f), hasListener: (f) => askers.has(f), hasListeners: () => askers.size > 0,
    };

    // The connection. The engine asks these listeners for the way of each one, or runs a script that chooses,
    // into which all other kinds of settings are written. Chrome and Firefox differ in how they put it.
    const fromChrome = /clients2\.google\.com/.test(EXT.manifest.update_url || "");
    const ways = new Map(), authers = new Map(), proxyFailed = event(), steerChanged = event();
    let quiet = null;
    const listening = (on) => host("steer", { act: "listen", on }).catch(() => {});
    const onRequest = {
        addListener: (f, filter) => { if (typeof f !== "function") return; clearTimeout(quiet); quiet = null; ways.set(f, (filter && filter.urls) || ["<all_urls>"]); if (ways.size === 1) listening(true); },
        // Many take one listener away to put the next in its place. That is no moment without a proxy.
        removeListener: (f) => { if (ways.delete(f) && !ways.size) quiet = setTimeout(listening, 80, false); },
        hasListener: (f) => ways.has(f), hasListeners: () => ways.size > 0,
    };
    const hears = (patterns, url) => patterns.some((p) => fits(p, url) || fits(p.replace(/^ws/, "http"), url));
    const findWay = async (d) => {
        if (!ways.size) return { e: "Nobody listens." };
        const q = { requestId: String(d.id), url: d.url, method: "GET", type: "main_frame", tabId: -1, frameId: 0, parentFrameId: -1, incognito: d.alone, cookieStoreId: d.alone ? "firefox-private" : "firefox-default", fromCache: false, requestHeaders: [], timeStamp: Date.now(), thirdParty: false };
        for (const [f, urls] of [...ways]) {
            if (!hears(urls, d.url)) continue;
            const list = [].concat(await f(q)).filter(Boolean).map((w) => ({
                type: String(w.type).toLowerCase(), host: String(w.host ?? ""), port: +w.port || 0, header: w.proxyAuthorizationHeader || undefined,
                username: w.username == null ? undefined : String(w.username), password: w.password == null ? undefined : String(w.password),
            }));
            if (list.length && list[0].type !== "direct") return { way: list };
        }
        // As in Firefox, "direct" here means whatever the settings say, and those may name a proxy.
        return { way: [] };
    };
    const onAuthRequired = {
        addListener: (f, filter, extra) => { if (typeof f === "function") authers.set(f, { urls: (filter && filter.urls) || ["<all_urls>"], may: (extra || []).some((x) => x === "blocking" || x === "asyncBlocking") }); },
        removeListener: (f) => authers.delete(f), hasListener: (f) => authers.has(f), hasListeners: () => authers.size > 0,
    };
    const requestOf = (d) => ({ requestId: String(d.id), url: d.url, method: "GET", type: "main_frame", tabId: -1, frameId: 0, parentFrameId: -1, incognito: !!d.alone, timeStamp: Date.now() });
    const findLogin = async ({ about, proxy }) => {
        const q = { ...requestOf(about), isProxy: true, statusCode: 407, statusLine: "HTTP/1.1 407 Proxy Authentication Required", scheme: "basic", realm: proxy.realm, challenger: { host: proxy.host, port: proxy.port }, responseHeaders: [] };
        for (const [f, a] of [...authers]) {
            if (!a.may || !hears(a.urls, about.url)) continue;
            // Some answer at once, some with a promise, some through the function they are given.
            const r = await new Promise((done, bad) => {
                const back = f(q, (v) => done(v || {}));
                if (back && typeof back.then === "function") back.then((v) => { if (v !== undefined || f.length < 2) done(v); }, bad);
                else if (back !== undefined || f.length < 2) done(back);
            });
            if (r && r.cancel) return {};
            const c = r && r.authCredentials;
            if (c) return { username: String(c.username ?? ""), password: String(c.password ?? "") };
        }
        return {};
    };
    // Runs in the engine, where nothing of this file is at hand.
    const route = function (url, host, rules, leave) {
        host = host.toLowerCase();
        const scheme = url.slice(0, url.indexOf(":")), port = +(/:(\d+)\/$/.exec(url) || [])[1] || (scheme === "http" ? 80 : 443);
        for (let p of leave) {
            const kind = /^([a-z]+):\/\//.exec(p);
            if (kind) { if (kind[1] !== scheme && kind[1] !== (scheme === "http" ? "ws" : "wss")) continue; p = p.slice(kind[0].length); }
            if (p === "<local>") { if (isPlainHostName(host)) return "DIRECT"; continue; }
            if (/^[\d.]+\/\d+$/.test(p)) { if (isInNetEx(host, p)) return "DIRECT"; continue; }
            const at = /^(.*[^:]):(\d+)$/.exec(p);
            if (at) { if (+at[2] !== port) continue; p = at[1]; }
            p = p.replace(/^\[|\]$/g, "").toLowerCase();
            if (p[0] === ".") p = "*" + p;
            if (shExpMatch(host, p) || (rules.wide && dnsDomainIs(host, "." + p.replace(/^\*\./, ""))) || (rules.wide && host === p.replace(/^\*\./, ""))) return "DIRECT";
        }
        return rules[scheme] || rules.all || "DIRECT";
    };
    const written = (rules, leave) => `function FindProxyForURL(url, host) { return (${route})(url, host, ${JSON.stringify(rules)}, ${JSON.stringify(leave)}); }`;
    const word = (p) => p && p.host ? `${{ http: "PROXY", https: "HTTPS", socks4: "SOCKS4", socks5: "SOCKS5" }[p.scheme || "http"] || "UNKNOWN"} ${p.host.includes(":") && p.host[0] !== "[" ? `[${p.host}]` : p.host}:${p.port || { https: 443, socks4: 1080, socks5: 1080 }[p.scheme] || 80}` : "";
    const scriptAt = async (url) => { const r = await fetch(new URL(url, root).href); if (!r.ok && r.status) throw new Error("The proxy script could not be read."); return r.text(); };
    // The settings as a script, or undefined where they ask for no proxy.
    const scriptFor = async (v) => {
        if (!v || typeof v !== "object") throw new Error("Invalid proxy settings.");
        if (v.mode) {
            if (["direct", "system", "auto_detect"].includes(v.mode)) return undefined;
            if (v.mode === "pac_script") return v.pacScript.data || await scriptAt(v.pacScript.url);
            if (v.mode !== "fixed_servers" || !v.rules) throw new Error("Invalid proxy mode.");
            const r = v.rules, rest = word(r.fallbackProxy);
            return written(r.singleProxy ? { all: word(r.singleProxy) } : { http: word(r.proxyForHttp) || rest, https: word(r.proxyForHttps) || rest }, r.bypassList || []);
        }
        if (v.proxyType === "autoConfig") return scriptAt(v.autoConfigUrl);
        if (v.proxyType !== "manual") return undefined;
        const at = (s, kind) => { const p = s && String(s).replace(/^[a-z]+:\/\//, "").replace(/\/$/, ""); return p ? `${kind} ${p}` : ""; };
        const socks = at(v.socks, v.socksVersion === 4 ? "SOCKS4" : "SOCKS5"), http = at(v.http, "PROXY"), ssl = v.httpProxyAll ? http : at(v.ssl, "PROXY");
        return written({ http: http || socks, https: ssl || socks, wide: true }, String(v.passthrough || "").split(/[\s,;]+/).filter(Boolean));
    };
    const steerState = (s) => ({ value: s.value || (fromChrome ? { mode: "system" } : { proxyType: "system", autoConfigUrl: "", autoLogin: false, http: "", httpProxyAll: false, passthrough: "", proxyDNS: true, socks: "", socksVersion: 5, ssl: "" }), levelOfControl: s.levelOfControl });
    const proxy = {
        settings: {
            get: call(async () => steerState(await host("steer", { act: "get" }))),
            set: call(async (o) => {
                // Private tabs go the same way as the others here, so there is nothing to set for them alone.
                if (o && /incognito/.test(o.scope || "")) return true;
                await host("steer", { act: "set", value: clone(o.value), script: await scriptFor(o.value) });
                return true;
            }),
            clear: call(async (o) => { if (!(o && /incognito/.test(o.scope || ""))) await host("steer", { act: "clear" }); return true; }), onChange: steerChanged,
        },
        ...(fromChrome ? { onProxyError: proxyFailed, Mode: { DIRECT: "direct", AUTO_DETECT: "auto_detect", PAC_SCRIPT: "pac_script", FIXED_SERVERS: "fixed_servers", SYSTEM: "system" }, Scheme: { HTTP: "http", HTTPS: "https", QUIC: "quic", SOCKS4: "socks4", SOCKS5: "socks5" } } : { onRequest, onError: proxyFailed, onProxyError: event() }),
    };
    // Settings that Platelet has in some other form or not at all. Extensions read back what they wrote.
    const setting = (name, usual) => {
        const key = "platelet:setting:" + name, onChange = event();
        const now = () => { const s = localStorage.getItem(key); return { value: s === null ? usual : JSON.parse(s), levelOfControl: s === null ? "controllable_by_this_extension" : "controlled_by_this_extension" }; };
        return { get: call(async () => now()), set: call(async (o) => { localStorage.setItem(key, JSON.stringify(o.value)); onChange.fire(now()); return true; }), clear: call(async () => { localStorage.removeItem(key); onChange.fire(now()); return true; }), onChange };
    };
    const settings = (o) => Object.fromEntries(Object.entries(o).map(([k, v]) => [k, setting(k, v)]));
    const itself = async () => ({ id: EXT.id, name: worded(EXT.manifest.name), version: EXT.manifest.version, enabled: true, installType: "normal", type: "extension", mayDisable: true, permissions: granted, hostPermissions: [], optionsUrl: "" });

    // A page of its own that nobody sees, for work that Chrome's background scripts have no page for.
    let offscreen = "";
    const offscreens = {
        createDocument: call(async (o) => { if (offscreen) throw new Error("Only a single offscreen document may be created."); offscreen = new URL(o.url, root).href; try { await host("offscreen", { url: offscreen }); } catch (e) { offscreen = ""; throw e; } }),
        closeDocument: call(async () => { if (!offscreen) throw new Error("No current offscreen document."); offscreen = ""; await host("offscreen", {}); }),
        hasDocument: call(async () => !!offscreen),
        Reason: Object.fromEntries(["TESTING", "AUDIO_PLAYBACK", "IFRAME_SCRIPTING", "DOM_SCRAPING", "BLOBS", "DOM_PARSER", "USER_MEDIA", "DISPLAY_MEDIA", "WEB_RTC", "CLIPBOARD", "LOCAL_STORAGE", "WORKERS", "BATTERY_STATUS", "MATCH_MEDIA", "GEOLOCATION"].map((r) => [r, r])),
    };

    const theWindow = async (o) => ({ id: 1, focused: true, type: "normal", state: "normal", incognito: false, alwaysOnTop: false, ...(o && o.populate && { tabs: await tabs.query({}) }) });
    // WebKit has neither of these two.
    if (EXT.page && !globalThis.requestIdleCallback) {
        globalThis.requestIdleCallback = (f) => setTimeout(() => f({ didTimeout: false, timeRemaining: () => 10 }), 1);
        globalThis.cancelIdleCallback = (id) => clearTimeout(id);
    }
    // WebKit has this only on https pages. An extension's data is kept until it is removed anyway.
    if (EXT.page && !navigator.storage) Object.defineProperty(navigator, "storage", { value: { persist: async () => true, persisted: async () => true, estimate: async () => ({ usage: 0, quota: 1e9 }) } });

    const page = EXT.page;
    const api = {
        runtime: {
            id: EXT.id, getManifest: () => worded(EXT.manifest), getURL: (p) => new URL(p, root).href,
            sendMessage: call(async (...a) => { const msg = a.length > 1 && (a[0] === EXT.id || (a[0] == null && a[1])) ? a[1] : a.length > 1 && typeof a[0] === "string" && typeof a[1] === "object" && a[1] ? a[1] : a[0]; return unwrap(await host("send", { msg: clone(msg) ?? null })); }),
            connect: (...a) => connect("send", {}, a.find((x) => x && typeof x === "object")),
            onMessage, onConnect, onInstalled, onStartup, ...inert("onMessageExternal", "onConnectExternal", "onUpdateAvailable", "onSuspend"),
            get lastError() { return lastError; },
            openOptionsPage: call(() => { const o = (EXT.manifest.options_ui && EXT.manifest.options_ui.page) || EXT.manifest.options_page; return o && host("open", { url: new URL(o, root).href }); }),
            getPlatformInfo: call(async () => ({ os: /Windows/.test(navigator.userAgent) ? "win" : "linux", arch: "x86-64" })),
            getBrowserInfo: call(async () => ({ name: "Platelet", vendor: "Platelet", version: "0.1", buildID: "0" })),
            setUninstallURL: nothing, requestUpdateCheck: call(async () => ({ status: "no_update" })),
            reload: () => { if (page) location.reload(); }, getContexts: call(async (f) => (offscreen && (!f || !f.contextTypes || f.contextTypes.includes("OFFSCREEN_DOCUMENT")) ? [{ contextType: "OFFSCREEN_DOCUMENT", documentUrl: offscreen, tabId: -1, frameId: 0, windowId: -1, incognito: false }] : [])),
            ContextType: { TAB: "TAB", POPUP: "POPUP", BACKGROUND: "BACKGROUND", OFFSCREEN_DOCUMENT: "OFFSCREEN_DOCUMENT", SIDE_PANEL: "SIDE_PANEL" },
            OnInstalledReason: { INSTALL: "install", UPDATE: "update", CHROME_UPDATE: "chrome_update" }, PlatformOs: { WIN: "win", LINUX: "linux" },
        },
        storage,
        i18n: { getMessage: text, getUILanguage: () => navigator.language, getAcceptLanguages: call(async () => [...navigator.languages]), detectLanguage: call(async () => ({ isReliable: false, languages: [] })) },
        extension: { getURL: (p) => new URL(p, root).href, inIncognitoContext: false, isAllowedIncognitoAccess: call(async () => granted.includes("proxy")), isAllowedFileSchemeAccess: call(async () => false), getBackgroundPage: () => null, getViews: () => [globalThis] },
    };
    if (page) Object.assign(api, {
        tabs, scripting, alarms, action, browserAction: action, pageAction: { ...action, show: nothing, hide: nothing },
        contentScripts: { register: call(async (o) => { const id = crypto.randomUUID(); await register([{ ...o, id }]); return { unregister: () => host("unregister", { ids: [id] }) }; }) },
        permissions: {
            contains: call(async (o) => (o.permissions || []).every((p) => granted.includes(p)) && (o.data_collection || []).every((p) => agreed().includes(p)) && (o.origins || []).every((p) => granted.includes(p) || granted.includes("<all_urls>") || granted.includes("*://*/*"))),
            // The browser asks the reader about anything new. Consent to share data is between the
            // reader and the extension, which has just asked.
            request: call(async (o) => {
                const wants = [...(o.permissions || []), ...(o.origins || [])].filter((p) => !granted.includes(p));
                if (wants.length && !(await host("ask", { wants }))) return false;
                agree([...new Set([...agreed(), ...(o.data_collection || [])])]);
                return true;
            }),
            remove: call(async (o) => { const list = o.data_collection || []; agree(agreed().filter((c) => !list.includes(c))); return !(o.permissions || o.origins); }), getAll: call(async () => ({ permissions: granted.filter((p) => !p.includes("/") && p !== "<all_urls>"), origins: granted.filter((p) => p.includes("/") || p === "<all_urls>"), data_collection: agreed() })), onAdded: consent.added, onRemoved: consent.removed,
        },
        windows: { getAll: call(async (o) => [await theWindow(o)]), get: call((id, o) => theWindow(o)), getCurrent: call(theWindow), getLastFocused: call(theWindow), remove: nothing, create: call((o) => o.url && host("open", { url: new URL([].concat(o.url)[0], root).href })), update: nothing, WINDOW_ID_NONE: -1, WINDOW_ID_CURRENT: -2, ...inert("onFocusChanged", "onRemoved", "onCreated") },
        cookies, downloads, proxy,
        // Full engine pages have no WebRTC, and the engine for calls keeps it to the proxy while one is in use.
        privacy: {
            network: settings({ webRTCIPHandlingPolicy: "default", peerConnectionEnabled: true, networkPredictionEnabled: false, webRTCMultipleRoutesEnabled: true, webRTCNonProxiedUdpEnabled: true }),
            websites: settings({ thirdPartyCookiesAllowed: false, doNotTrackEnabled: false, hyperlinkAuditingEnabled: false, referrersEnabled: true, trackingProtectionMode: "always", cookieConfig: { behavior: "reject_trackers", nonPersistentCookies: false }, resistFingerprinting: false, firstPartyIsolate: false, topicsEnabled: false, fledgeEnabled: false, adMeasurementEnabled: false, relatedWebsiteSetsEnabled: false }),
            services: settings({ passwordSavingEnabled: false, autofillAddressEnabled: false, autofillCreditCardEnabled: false }),
            IPHandlingPolicy: { DEFAULT: "default", DEFAULT_PUBLIC_AND_PRIVATE_INTERFACES: "default_public_and_private_interfaces", DEFAULT_PUBLIC_INTERFACE_ONLY: "default_public_interface_only", DISABLE_NON_PROXIED_UDP: "disable_non_proxied_udp" },
        },
        contextMenus: menus,
        commands: { getAll: call(async () => []), onCommand: event() },
        notifications: { create: call(async (id) => (typeof id === "string" ? id : "")), clear: nothing, getAll: call(async () => ({})), ...inert("onClicked", "onClosed", "onButtonClicked") },
        webNavigation: { getAllFrames: call(async () => []), getFrame: call(async () => null), ...inert("onBeforeNavigate", "onCommitted", "onCompleted", "onDOMContentLoaded", "onHistoryStateUpdated", "onReferenceFragmentUpdated", "onCreatedNavigationTarget", "onErrorOccurred") },
        // Requests cannot be watched in this engine. Extensions that only listen on the side still run.
        webRequest: { handlerBehaviorChanged: nothing, ResourceType: {}, OnBeforeRequestOptions: {}, OnBeforeSendHeadersOptions: {}, OnHeadersReceivedOptions: {}, onBeforeRequest: asked, onAuthRequired, OnAuthRequiredOptions: { RESPONSE_HEADERS: "responseHeaders", BLOCKING: "blocking", ASYNC_BLOCKING: "asyncBlocking" }, ...inert("onBeforeSendHeaders", "onSendHeaders", "onHeadersReceived", "onResponseStarted", "onBeforeRedirect", "onCompleted", "onErrorOccurred") },
        management: { getSelf: call(itself), getAll: call(async () => [await itself()]), get: call(async (id) => { if (id !== EXT.id) throw new Error("No such extension."); return itself(); }), setEnabled: nothing, uninstallSelf: nothing, ...inert("onInstalled", "onUninstalled", "onEnabled", "onDisabled") },
        tabGroups: { query: call(async () => []), TAB_GROUP_ID_NONE: -1, ...inert("onCreated", "onUpdated", "onRemoved", "onMoved") },
        // Rules for the engine to block with are taken and forgotten: Platelet has its own filter.
        declarativeNetRequest: {
            getDynamicRules: call(async () => []), getSessionRules: call(async () => []), getEnabledRulesets: call(async () => []), getDisabledRuleIds: call(async () => []), getAvailableStaticRuleCount: call(async () => 0),
            isRegexSupported: call(async () => ({ isSupported: false })), getMatchedRules: call(async () => ({ rulesMatchedInfo: [] })), testMatchOutcome: call(async () => ({ matchedRules: [] })),
            updateDynamicRules: nothing, updateSessionRules: nothing, updateEnabledRulesets: nothing, updateStaticRules: nothing, setExtensionActionOptions: nothing,
            MAX_NUMBER_OF_DYNAMIC_RULES: 30000, MAX_NUMBER_OF_REGEX_RULES: 1000, MAX_NUMBER_OF_UNSAFE_DYNAMIC_RULES: 5000, GUARANTEED_MINIMUM_STATIC_RULES: 30000, MAX_NUMBER_OF_ENABLED_STATIC_RULESETS: 50,
            RuleActionType: { BLOCK: "block", REDIRECT: "redirect", ALLOW: "allow", UPGRADE_SCHEME: "upgradeScheme", MODIFY_HEADERS: "modifyHeaders", ALLOW_ALL_REQUESTS: "allowAllRequests" }, ...inert("onRuleMatchedDebug"),
            ResourceType: Object.fromEntries(["main_frame", "sub_frame", "stylesheet", "script", "image", "font", "object", "xmlhttprequest", "ping", "csp_report", "media", "websocket", "other"].map((t) => [t.toUpperCase(), t])),
            HeaderOperation: { APPEND: "append", SET: "set", REMOVE: "remove" }, RequestMethod: { GET: "get", POST: "post", PUT: "put", HEAD: "head", DELETE: "delete", PATCH: "patch", OPTIONS: "options", CONNECT: "connect" }, DomainType: { FIRST_PARTY: "firstParty", THIRD_PARTY: "thirdParty" },
        },
        ...(granted.includes("offscreen") ? { offscreen: offscreens } : {}),
        // The history stays with the reader, whatever was asked for.
        ...(granted.includes("history") ? { history: { search: call(async () => []), getVisits: call(async () => []), addUrl: nothing, deleteUrl: nothing, deleteRange: nothing, deleteAll: nothing, ...inert("onVisited", "onVisitRemoved", "onTitleChanged") } } : {}),
        // Names are looked up at the end of the proxy, and are nobody else's business.
        ...(granted.includes("dns") ? { dns: { resolve: call(async () => { throw new Error("NS_ERROR_UNKNOWN_HOST"); }) } } : {}),
        idle: { queryState: call(async () => "active"), setDetectionInterval: () => {}, onStateChanged: event() },
    });
    api.menus = api.contextMenus;
    globalThis.chrome = globalThis.browser = api;

    if (page) {
        globalThis.importScripts = (...files) => { for (const f of files) { const r = new XMLHttpRequest(); r.open("GET", new URL(f, root), false); r.send(); (0, eval)(r.responseText + "\n//# sourceURL=" + f); } };
        if (!globalThis.clients) globalThis.clients = { claim: async () => {}, matchAll: async () => [] };
        if (!globalThis.registration) globalThis.registration = { scope: root, active: {}, addEventListener() {}, removeEventListener() {}, update: async () => {}, getNotifications: async () => [], showNotification: async () => {} };
        if (!globalThis.skipWaiting) globalThis.skipWaiting = async () => {};
    } else {
        // Firefox lets page scripts reach the sites an extension was allowed, whatever those sites say
        // about sharing. Here the extension's background page asks for them.
        const direct = globalThis.fetch;
        globalThis.fetch = async (what, how) => {
            const q = new Request(what, how);
            if (new URL(q.url).origin === location.origin || !granted.some((p) => fits(p, q.url))) return direct(what, how);
            const signal = how && how.signal;
            if (signal && signal.aborted) throw signal.reason;
            const body = q.method === "GET" || q.method === "HEAD" ? undefined : pack(await q.arrayBuffer());
            const answer = host("fetch", { msg: { url: q.url, method: q.method, headers: [...q.headers], body, credentials: q.credentials === "include" ? "include" : "omit" } });
            const r = await (signal ? Promise.race([answer, new Promise((_, no) => signal.addEventListener("abort", () => no(signal.reason), { once: true }))]) : answer);
            if (!r || r.no || r.e) throw new TypeError((r && r.e) || "Load failed");
            const out = new Response([101, 204, 205, 304].includes(r.status) ? null : unpack(r.body), { status: r.status, statusText: r.text, headers: r.headers });
            Object.defineProperty(out, "url", { value: r.url });
            return out;
        };
        // Firefox's way to hand values to the page's own scripts. Only plain data crosses here, and
        // only values the extension put there itself can be read back.
        const handed = {};
        const wrapped = new Proxy(handed, {
            set(o, name, value) {
                if (typeof name !== "string" || JSON.stringify(value) === undefined) return false;
                o[name] = value;
                // Takes the same road as the scripts below, so it arrives before any added after it.
                host("hand", { name, value: clone(value) }).catch(() => {});
                return true;
            },
        });
        Object.defineProperty(window, "wrappedJSObject", { value: wrapped });
        globalThis.cloneInto = (value) => structuredClone(value);
        globalThis.XPCNativeWrapper = (value) => value;
        // Many extensions put a <script> of theirs into the page. The page's own rules would block it
        // here, so the engine runs the file in the page instead.
        const mine = (n) => n instanceof HTMLScriptElement && n.src.startsWith(root);
        const run = (n) => { host("inject", { path: n.src.slice(root.length).split(/[?#]/)[0] }).then(() => n.dispatchEvent(new Event("load")), () => n.dispatchEvent(new Event("error"))); };
        for (const [proto, names] of [[Node.prototype, ["appendChild", "insertBefore"]], [Element.prototype, ["append", "prepend"]]]) for (const name of names) {
            const real = proto[name];
            proto[name] = function (...a) {
                if (!mine(a[0])) return real.apply(this, a);
                const src = a[0].src;
                a[0].type = "platelet/injected";
                const r = real.apply(this, a);
                run({ src, dispatchEvent: (e) => a[0].dispatchEvent(e) });
                return r;
            };
        }
    }

    globalThis.__platelet = async (kind, json) => {
        const d = JSON.parse(json);
        if (kind === "fetch") {
            const m = d.msg;
            try {
                const r = await fetch(m.url, { method: m.method, headers: m.headers, body: m.body === undefined ? undefined : unpack(m.body), credentials: m.credentials });
                return JSON.stringify({ status: r.status, text: r.statusText, url: r.url, headers: [...r.headers], body: pack(await r.arrayBuffer()) });
            } catch (e) { return JSON.stringify({ e: String(e.message || e) }); }
        }
        if (kind === "proxy-way") { try { return JSON.stringify(await findWay(d)); } catch (e) { console.error(e); return JSON.stringify({ e: String(e) }); } }
        if (kind === "proxy-login") { try { return JSON.stringify(await findLogin(d)); } catch (e) { console.error(e); return "{}"; } }
        if (kind === "message") return JSON.stringify(await deliver(d.msg, d.sender));
        if (kind === "storage") { changed.fire(d.changes, d.area); storage[d.area].onChanged.fire(d.changes, d.area); }
        else if (kind === "tab") { tabs.onUpdated.fire(d.tab.id, d.change, d.tab); if (d.change.status) { const w = { tabId: d.tab.id, url: d.tab.url, frameId: 0, parentFrameId: -1, timeStamp: Date.now() }; for (const n of d.change.status === "loading" ? ["onBeforeNavigate", "onCommitted"] : ["onDOMContentLoaded", "onCompleted"]) api.webNavigation[n].fire(w); } }
        else if (kind === "start") { onStartup.fire(); if (d.first) onInstalled.fire({ reason: "install" }); }
        else if (kind === "click") { if (action.onClicked.hasListeners()) action.onClicked.fire(d.tab); else if (popup) await action.openPopup(); else await api.runtime.openOptionsPage(); }
        else if (kind === "tabs") {
            for (const t of d.made) tabs.onCreated.fire(t);
            for (const id of d.gone) tabs.onRemoved.fire(id, { windowId: 1, isWindowClosing: false });
            if (d.front) { tabs.onActivated.fire({ tabId: d.front, windowId: 1 }); }
        } else if (kind === "cookies") await compareCookies();
        else if (kind === "allowed") {
            const more = d.filter((p) => !granted.includes(p));
            granted.push(...more);
            if (more.length) consent.added.fire({ permissions: more.filter((p) => !p.includes("/") && p !== "<all_urls>"), origins: more.filter((p) => p.includes("/") || p === "<all_urls>"), data_collection: [] });
        } else if (kind === "steer") steerChanged.fire(steerState(d));
        else if (kind === "proxy-told") {
            const q = requestOf(d.about);
            if (d.about.id && !d.error) api.webRequest.onCompleted.fire({ ...q, statusCode: 200, statusLine: "HTTP/1.1 200 OK", fromCache: false });
            if (d.about.id && d.error) api.webRequest.onErrorOccurred.fire({ ...q, error: d.error, fromCache: false });
            if (!d.about.id) proxyFailed.fire(fromChrome ? { fatal: true, error: d.error, details: "" } : Object.assign(new Error("The proxy did not answer."), { error: d.error }));
        } else if (kind === "download") noteLoad(d);
        else if (kind === "menu") {
            const e = [...entries.values()].find((x) => String(x.id) === d.info.menuItemId);
            if (!e) return "";
            const info = { ...d.info, menuItemId: e.id, parentMenuItemId: e.parentId, modifiers: [] };
            if (typeof e.onclick === "function") e.onclick(info, d.tab); else menus.onClicked.fire(info, d.tab);
        } else if (kind === "request") {
            const q = { requestId: String(Date.now()), url: d.url, method: "GET", tabId: d.tab, frameId: 0, parentFrameId: -1, type: "main_frame", timeStamp: Date.now() };
            for (const [f, a] of [...askers]) {
                if (!a.may || (a.types && !a.types.includes("main_frame")) || !a.urls.some((p) => fits(p, d.url))) continue;
                try { const r = await f(q); if (r && (r.cancel || r.redirectUrl)) return "taken"; } catch (e) { console.error(e); }
            }
        }
        return "";
    };
})
