// Runs in every page before its own scripts, in the page's own world, as (seed, level, gpc). It makes the values
// that tell one computer from another less telling. What is changed here works as before: a drawing is off by one
// step of colour in a few places, never in a plain area. The changes differ from site to site and from run to run, but
// stay the same within one, so a page that compares two readings finds them equal.
(seed, level, gpc) => {
    'use strict';
    const names = new WeakMap(), apply = Reflect.apply, define = Object.defineProperty, read = Object.getOwnPropertyDescriptor;
    // Replaces a function with one that looks the same when asked for its text, name and length.
    const swap = (at, name, make, part = 'value') => {
        const d = at && read(at, name), was = d?.[part];
        if (typeof was !== 'function') return;
        const now = make(was);
        define(now, 'name', read(was, 'name'));
        define(now, 'length', read(was, 'length'));
        names.set(now, was);
        define(at, name, { ...d, [part]: now });
    };
    swap(Function.prototype, 'toString', was => ({ toString() { const real = names.get(this); return typeof real === 'string' ? real : apply(was, real ?? this, arguments); } }).toString);

    if (gpc && !('globalPrivacyControl' in Navigator.prototype)) {
        const get = read({ get globalPrivacyControl() { if (!(this instanceof Navigator)) throw new TypeError('Illegal invocation'); return true; } }, 'globalPrivacyControl').get;
        names.set(get, Function.prototype.toString.call(read(Navigator.prototype, 'userAgent').get).replace('userAgent', 'globalPrivacyControl'));
        define(Navigator.prototype, 'globalPrivacyControl', { get, set: undefined, enumerable: true, configurable: true });
    }
    if (!level) return;

    // The page the reader is at decides, so that a frame cannot know the reader again on another site.
    let site = location.hostname;
    try { const over = location.ancestorOrigins; if (over?.length) site = new URL(over[over.length - 1]).hostname; } catch { }
    let state = 2166136261;
    for (const c of seed + site) state = Math.imul(state ^ c.charCodeAt(0), 16777619) >>> 0;
    const dice = () => { let s = state; return () => { s = s + 0x6D2B79F5 | 0; let t = Math.imul(s ^ s >>> 15, 1 | s); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return (t ^ t >>> 14) >>> 0; }; };

    // Moves a few of the points that differ from their neighbour, by one step.
    const stir = (data, w) => {
        const all = data.length >> 2, next = dice();
        if (all < 256 || w < 2) return;
        for (let tries = 0, done = 0; tries < 6000 && done < 14; tries++) {
            const at = next() % all, i = at * 4;
            if (at % w === 0 || data[i + 3] !== 255) continue;
            if (data[i] === data[i - 4] && data[i + 1] === data[i - 3] && data[i + 2] === data[i - 2]) continue;
            const part = i + next() % 3;
            data[part] = data[part] ? data[part] - 1 : 1;
            done++;
        }
    };

    // Only drawings with writing in them, or made by the graphics card, differ between computers. Photos and
    // games are left as they are, unless the reader wants it strict.
    const written = new WeakSet(), Flat = globalThis.CanvasRenderingContext2D, Canvas = globalThis.HTMLCanvasElement;
    if (Flat && Canvas) {
        const context = Canvas.prototype.getContext, take = Flat.prototype.getImageData, put = Flat.prototype.putImageData, paint = Flat.prototype.drawImage;
        const wide = read(Canvas.prototype, 'width').get, high = read(Canvas.prototype, 'height').get, create = Document.prototype.createElement;
        const whose = read(Flat.prototype, 'canvas').get;
        const telling = c => level > 1 || written.has(c);
        for (const name of ['fillText', 'strokeText']) swap(Flat.prototype, name, was => ({ f() { written.add(apply(whose, this, [])); return apply(was, this, arguments); } }).f);
        swap(Canvas.prototype, 'getContext', was => ({ f(kind) { const got = apply(was, this, arguments); if (got && /webgl/.test(kind)) written.add(this); return got; } }).f);
        // What was written may be copied into another drawing first.
        swap(Flat.prototype, 'drawImage', was => ({ f(from) { if (from instanceof Canvas && written.has(from)) written.add(apply(whose, this, [])); return apply(was, this, arguments); } }).f);
        swap(Flat.prototype, 'getImageData', was => ({ f() { const got = apply(was, this, arguments); try { if (telling(apply(whose, this, []))) stir(got.data, got.width); } catch { } return got; } }).f);
        const copy = c => {
            const w = apply(wide, c, []), h = apply(high, c, []);
            if (!telling(c) || !w || !h || w * h > 16e6) return c;
            const to = apply(create, document, ['canvas']);
            to.width = w; to.height = h;
            const x = apply(context, to, ['2d']);
            apply(paint, x, [c, 0, 0]);
            const all = apply(take, x, [0, 0, w, h]);
            stir(all.data, w);
            apply(put, x, [all, 0, 0]);
            return to;
        };
        const safe = c => { try { return c instanceof Canvas ? copy(c) : c; } catch { return c; } };
        swap(Canvas.prototype, 'toDataURL', was => ({ f() { return apply(was, safe(this), arguments); } }).f);
        swap(Canvas.prototype, 'toBlob', was => ({ f(done) { return apply(was, safe(this), arguments); } }).f);
        for (const kind of [globalThis.WebGLRenderingContext, globalThis.WebGL2RenderingContext]) if (kind) {
            // The name of the graphics card. WebKit gives the same one everywhere by itself.
            if (/Chrome/.test(navigator.userAgent)) swap(kind.prototype, 'getParameter', was => ({ f(what) {
                const got = apply(was, this, arguments);
                return what === 37445 && got ? 'Google Inc. (Intel)' : what === 37446 && got ? 'ANGLE (Intel, Mesa Intel(R) UHD Graphics, OpenGL ES 3.2)' : got;
            } }).f);
            swap(kind.prototype, 'readPixels', was => ({ f(x, y, w, h, form, type, to) {
                const got = apply(was, this, arguments);
                if (form === 6408 && type === 5121 && to instanceof Uint8Array && level > 1) stir(to, w);
                return got;
            } }).f);
        }
    }
    // How full the battery is belongs to nobody but the reader. Two of the three great browsers have no such thing.
    if (Navigator.prototype.getBattery) { delete Navigator.prototype.getBattery; delete globalThis.BatteryManager; }
    const give = (name, value) => { if (name in Navigator.prototype) swap(Navigator.prototype, name, was => read({ get f() { apply(was, this, []); return value; } }, 'f').get, 'get'); };
    if ((navigator.deviceMemory ?? 0) > 8) give('deviceMemory', 8);
    if (level < 2) return;

    give('hardwareConcurrency', 4);
    if (navigator.deviceMemory) give('deviceMemory', 8);
    const stirred = new WeakSet(), sound = globalThis.AudioBuffer;
    if (sound) {
        const get = sound.prototype.getChannelData;
        const once = (buffer) => {
            if (stirred.has(buffer) || buffer.length > 3e5) return;
            stirred.add(buffer);
            const next = dice();
            for (let c = 0; c < buffer.numberOfChannels; c++) {
                const d = apply(get, buffer, [c]);
                for (let i = 0; i < 40; i++) { const at = next() % d.length; d[at] *= 1 + (next() % 200 - 100) * 1e-7; }
            }
        };
        const offline = globalThis.OfflineAudioContext?.prototype;
        // Only sound worked out in silence is used to tell computers apart. What is heard stays as it is.
        swap(offline, 'startRendering', was => ({ f() { const got = apply(was, this, arguments); return got?.then ? got.then(b => { once(b); return b; }) : got; } }).f);
        swap(globalThis.OfflineAudioCompletionEvent?.prototype, 'renderedBuffer', was => read({ get f() { const b = apply(was, this, []); once(b); return b; } }, 'f').get, 'get');
    }
}
