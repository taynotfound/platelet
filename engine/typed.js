// Notices a sign-in as it is sent, so that Platelet can offer to keep it, and puts a golden key into a field
// that Bitwarden has a login for. Runs apart from the page, and only while the Bitwarden vault is open. What
// the page does by itself is not listened to, and it is told nothing of what the vault holds.
(() => {
    if (globalThis.plateletTyped || (location.protocol !== 'https:' && location.hostname !== '127.0.0.1')) return;
    globalThis.plateletTyped = true;
    const seen = e => e.offsetParent !== null && !e.disabled;
    let told = '';
    const take = () => {
        const all = [...document.querySelectorAll('input')].filter(seen);
        const words = all.filter(e => e.type === 'password' && e.value);
        if (!words.length) return;
        // Where a password is changed, the new one counts.
        const word = words.find(e => /new-password/.test(e.autocomplete)) ?? words[words.length > 2 ? 1 : 0];
        const names = all.slice(0, all.indexOf(word)).filter(e => ['text', 'email', 'tel', ''].includes(e.type) && e.value);
        const name = names.find(e => /user|email|login/i.test(e.autocomplete + e.name + e.id)) ?? names.pop();
        const line = [location.hostname, name?.value ?? '', word.value].map(s => s.replace(/\\/g, '\\\\').replace(/\t/g, '\\t').replace(/\n/g, '\\n')).join('\t');
        if (line === told || line.length > 2000) return;
        told = line;
        webkit.messageHandlers.typed.postMessage(line);
    };
    addEventListener('submit', e => { if (e.isTrusted) take(); }, true);
    addEventListener('click', e => { if (e.isTrusted && e.target.closest?.('button, input[type=submit], [role=button]')) take(); }, true);
    addEventListener('keydown', e => { if (e.isTrusted && e.key === 'Enter' && e.target.tagName === 'INPUT') take(); }, true);

    // The key. "?field" says that there is a field for a login, "?key x y w h" that its key was clicked.
    const SIZE = 26, NAMES = /user|login|identifier|account|e-?mail/i, PLACE = /log-?in|sign-?in|auth|account|session/i;
    let on = false, field = null, box = null, shown = 0, asked = false;
    const fields = () => {
        const all = [...document.getElementsByTagName('input')].filter(e => seen(e) && !e.readOnly && e.offsetWidth > 90 && e.offsetHeight > 14);
        const word = all.find(e => e.type === 'password' && !/new-password|one-time/.test(e.autocomplete));
        const names = all.filter(e => ['text', 'email', 'tel'].includes(e.type) && !/one-time|search/.test(e.autocomplete + e.name)
            && (/username|webauthn/.test(e.autocomplete) || NAMES.test(e.autocomplete + ' ' + e.name + ' ' + e.id) || e.type === 'email'));
        // An address alone may as well be for a newsletter.
        const name = names.find(e => word ? e.compareDocumentPosition(word) & 4 : /username|webauthn/.test(e.autocomplete) || PLACE.test(location.host + location.pathname + (e.form?.action ?? '')));
        return [name, word].filter(Boolean);
    };
    const build = () => {
        const make = (n, a) => { const e = document.createElementNS('http://www.w3.org/2000/svg', n); for (const k in a) e.setAttribute(k, a[k]); return e; };
        const host = document.createElement('div'), b = document.createElement('button'), svg = make('svg', { viewBox: '0 0 24 24', width: 18, height: 18 });
        const set = (e, o) => { for (const k in o) e.style.setProperty(k, o[k], 'important'); };
        set(host, { all: 'initial', position: 'fixed', 'z-index': 2147483647, width: SIZE + 'px', height: SIZE + 'px', display: 'none' });
        set(b, { all: 'initial', display: 'flex', width: '100%', height: '100%', 'align-items': 'center', 'justify-content': 'center', cursor: 'pointer', 'border-radius': '8px' });
        b.tabIndex = -1; b.title = 'Fill in the login from Bitwarden'; b.setAttribute('aria-label', b.title);
        svg.append(make('circle', { cx: 8, cy: 15.5, r: 4.2, fill: 'none', stroke: '#e0a21b', 'stroke-width': 2.6 }),
            make('path', { d: 'M11.2 12.4 19.5 4.2M16 7.6l3 3', fill: 'none', stroke: '#e0a21b', 'stroke-width': 2.6, 'stroke-linecap': 'round' }));
        b.append(svg);
        b.onpointerenter = () => set(b, { background: 'rgba(224,162,27,.2)' });
        b.onpointerleave = () => set(b, { background: 'none' });
        // The field keeps the caret.
        b.onpointerdown = b.onmousedown = e => { e.preventDefault(); e.stopPropagation(); };
        b.onclick = e => {
            e.preventDefault(); e.stopPropagation();
            // A page may have made the key hard to see, to have it clicked unawares.
            const plain = [host, document.body, document.documentElement].every(x => +getComputedStyle(x).opacity > .9 && getComputedStyle(x).filter === 'none');
            if (!e.isTrusted || !field || !plain || performance.now() - shown < 400) return;
            const r = field.getBoundingClientRect();
            webkit.messageHandlers.typed.postMessage('?key ' + [r.x, r.y, r.width, r.height].map(Math.round).join(' '));
        };
        host.attachShadow({ mode: 'closed' }).append(b);
        return { host, set };
    };
    const place = () => {
        if (!on || !field?.isConnected || !seen(field)) { if (box) box.set(box.host, { display: 'none' }); shown = 0; return; }
        box ??= build();
        if (!box.host.isConnected) document.documentElement.append(box.host);
        const r = field.getBoundingClientRect(), y = r.y + (r.height - SIZE) / 2;
        let x = r.right - SIZE - 6;
        // Steps aside for what the page has there, such as an eye that shows the password.
        box.set(box.host, { display: 'none' });
        for (let i = 0; i < 3; i++) {
            const there = document.elementFromPoint(x + SIZE / 2, y + SIZE / 2);
            if (!there || there === field || there.contains(field) || there.tagName === 'LABEL' || there.offsetWidth > 80) break;
            x = there.getBoundingClientRect().x - SIZE - 4;
        }
        if (x < r.x + r.width / 3) x = r.right - SIZE - 6;
        box.set(box.host, { display: 'block', left: Math.round(x) + 'px', top: Math.round(y) + 'px' });
        shown ||= performance.now();
    };
    const look = () => {
        if (document.hidden || !document.body) return;
        const all = fields(), at = document.activeElement;
        if (all.length && !asked) { asked = true; webkit.messageHandlers.typed.postMessage('?field'); }
        if (!all.length) asked = false;
        if (!on) { if (shown) place(); return; }
        // Stays where the caret is; else the first that is still empty.
        const next = all.includes(at) ? at : all.find(e => !e.value) ?? all[0] ?? null;
        if (next !== field) { field = next; shown = 0; }
        if (field || shown) place();
    };
    globalThis.plateletKey = yes => { on = yes; look(); if (!on) place(); };
    setInterval(look, 700);
    addEventListener('focusin', () => setTimeout(look, 0), true);
    for (const n of ['scroll', 'resize']) addEventListener(n, () => { if (on && field) place(); }, { capture: true, passive: true });
})();
