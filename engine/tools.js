// What Platelet does inside a page when asked: labels on links, the text for the reader's view, and
// picking an element to hide. Runs in our own world, once for each request, so a page that is left
// alone pays nothing for it. `webkit.c` calls it as (what, a, b) and gets a string back.
(what, a, b) => {
    const T = globalThis.plateletTools ??= {};
    const deep = () => { let e = document.activeElement; while (e?.shadowRoot?.activeElement) e = e.shadowRoot.activeElement; return e; };
    const writable = e => !!e && (e.isContentEditable || /^(TEXTAREA|SELECT|IFRAME|EMBED|OBJECT)$/.test(e.tagName)
        || (e.tagName === 'INPUT' && !/^(button|checkbox|radio|submit|reset|image|range|color|file)$/i.test(e.type)));
    const layer = () => {
        const host = document.createElement('div');
        host.style.cssText = 'all:initial;position:fixed;left:0;top:0;width:0;height:0;z-index:2147483647';
        document.documentElement.append(host);
        return { host, root: host.attachShadow({ mode: 'closed' }) };
    };

    if (what === 'typing') return writable(deep()) ? '1' : '';
    if (what === 'blur') { deep()?.blur?.(); return ''; }

    if (what === 'hint') {
        const off = () => { T.hints?.layer.host.remove(); T.hints = null; };
        if (a === 'off') { off(); return 'done'; }
        if (a === 'show') {
            off();
            const all = 'a[href],button,input:not([type=hidden]),textarea,select,summary,[role=button],[role=link],[role=tab],[role=menuitem],[role=option],[role=checkbox],[role=switch],[onclick],[contenteditable=""],[contenteditable=true],video[controls]';
            const found = [], walk = root => {
                for (const e of root.querySelectorAll('*')) {
                    if (found.length >= 600) return;
                    if (e.shadowRoot) walk(e.shadowRoot);
                    if (!e.matches(all) || e.disabled) continue;
                    const r = [...e.getClientRects()].find(r => r.width > 3 && r.height > 3 && r.bottom > 0 && r.right > 0 && r.top < innerHeight && r.left < innerWidth);
                    if (!r) continue;
                    // Only what can be seen: something of the element answers at its middle or near its start.
                    const seen = [[r.left + r.width / 2, r.top + r.height / 2], [r.left + 4, r.top + 4]].some(([x, y]) => { const t = root.elementFromPoint(x, y); return t && (t === e || e.contains(t) || t.contains(e) && t.closest(all) === e.closest(all)); });
                    if (seen) found.push([e, r]);
                }
            };
            walk(document);
            // A link around a button is one thing to press.
            const list = found.filter(([e]) => !found.some(([o]) => o !== e && o.contains(e) && !writable(e)));
            if (!list.length) return 'none';
            const keys = 'asdfghjklweruioxcvnm', long = Math.max(1, Math.ceil(Math.log(list.length) / Math.log(keys.length)));
            const l = layer();
            // Set one by one: a page's rules on content may refuse a style sheet, but not this.
            const looks = 'position:fixed;font:700 12px/1.25 system-ui,sans-serif;padding:1px 5px;border-radius:5px;background:#ffd84d;color:#1b1400;border:1px solid #1b140066;box-shadow:0 1px 4px #0007;text-transform:uppercase;letter-spacing:.06em';
            const marks = list.map(([e, r], n) => {
                let code = '';
                for (let k = 0, m = n; k < long; k++, m = Math.floor(m / keys.length)) code = keys[m % keys.length] + code;
                const tag = document.createElement('b');
                tag.textContent = code;
                tag.style.cssText = looks;
                tag.style.left = Math.max(0, r.left - 2) + 'px';
                tag.style.top = Math.max(0, r.top - 2) + 'px';
                l.root.append(tag);
                return { e, code, tag };
            });
            T.hints = { layer: l, marks, typed: '' };
            return 'more';
        }
        const h = T.hints;
        if (!h) return 'none';
        h.typed += a;
        const left = h.marks.filter(m => m.code.startsWith(h.typed));
        if (!left.length) { off(); return 'none'; }
        const hit = left.find(m => m.code === h.typed);
        if (!hit) {
            for (const m of h.marks) {
                m.tag.hidden = !left.includes(m);
                m.tag.style.display = m.tag.hidden ? 'none' : '';
                const done = document.createElement('i');
                done.textContent = h.typed;
                done.style.cssText = 'font-style:normal;opacity:.35';
                m.tag.replaceChildren(done, m.code.slice(h.typed.length));
            }
            return 'more';
        }
        off();
        const e = hit.e, link = e.closest('a[href]');
        if (b === 'copy') return link ? 'copy ' + link.href : 'none';
        if (b === 'behind' && link) return 'behind ' + link.href;
        if (writable(e)) { e.focus(); return 'focus'; }
        if (link && /^https?:/.test(link.href) && link.target === '_blank') return 'front ' + link.href;
        e.focus?.();
        e.click();
        return 'done';
    }

    if (what === 'article') {
        const junk = /comment|share|social|promo|newsletter|related|recommend|cookie|consent|advert|sponsor|sidebar|breadcrumb|toolbar|popup|modal/i;
        const drop = /^(SCRIPT|STYLE|NOSCRIPT|TEMPLATE|NAV|ASIDE|FOOTER|FORM|BUTTON|INPUT|SELECT|TEXTAREA|SVG|IFRAME|CANVAS|OBJECT|EMBED|DIALOG)$/i;
        const skip = e => drop.test(e.tagName) || e.hidden || e.getAttribute('aria-hidden') === 'true' || (junk.test(e.className + ' ' + e.id) && e.innerText?.length < document.body.innerText.length / 2) || getComputedStyle(e).display === 'none';
        const score = new Map(), add = (e, n) => { if (e && e !== document.documentElement) score.set(e, (score.get(e) || 0) + n); };
        // Notes and sources make one long list of their own, which outweighs any part of an article cut into sections.
        const notes = '[class*=reference],[class*=footnote],[class*=citation],[class*=bibliograph],[class*=endnote],[role=doc-endnotes],[role=doc-bibliography]';
        for (const p of document.querySelectorAll('p,pre,blockquote,li')) {
            const n = p.innerText?.trim().length || 0;
            if (n < 60 || p.closest('nav,aside,footer,form')) continue;
            if (p.tagName === 'LI' && [p.parentElement, p.parentElement?.parentElement, p.parentElement?.parentElement?.parentElement].some(e => e?.matches(notes))) continue;
            const links = [...p.querySelectorAll('a')].reduce((s, l) => s + l.innerText.length, 0);
            if (links > n / 2) continue;
            add(p.parentElement, n); add(p.parentElement?.parentElement, n / 2); add(p.parentElement?.parentElement?.parentElement, n / 4);
        }
        let best = null, most = 0;
        for (const [e, n] of score) if (n > most) { best = e; most = n; }
        const whole = best?.closest('article') || best;
        if (!whole || most < 300) return '';
        const safe = t => t.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/"/g, '&quot;');
        const keep = /^(P|H[1-6]|UL|OL|LI|BLOCKQUOTE|PRE|CODE|EM|STRONG|B|I|FIGURE|FIGCAPTION|DL|DT|DD|TABLE|TR|TD|TH|TBODY|THEAD)$/;
        let size = 0;
        const write = e => {
            let out = '';
            for (const n of e.childNodes) {
                if (size > 400000) return out;
                if (n.nodeType === 3) { size += n.data.length; out += safe(n.data); continue; }
                if (n.nodeType !== 1 || skip(n)) continue;
                const tag = n.tagName;
                if (tag === 'BR' || tag === 'HR') out += `<${tag}>`;
                else if (tag === 'IMG') { const from = n.currentSrc || n.src; if (/^https?:/.test(from) && (n.naturalWidth || n.width) > 60) out += `<img src="${safe(from)}" alt="${safe(n.alt || '')}">`; }
                else if (tag === 'A' && /^https?:/.test(n.href)) out += `<a href="${safe(n.href)}">${write(n)}</a>`;
                else if (keep.test(tag)) out += `<${tag}>${write(n)}</${tag}>`;
                else out += /^(DIV|SECTION|ARTICLE|MAIN|HEADER)$/.test(tag) ? `<div>${write(n)}</div>` : write(n);
            }
            return out;
        };
        const body = write(whole), title = document.querySelector('h1')?.innerText.trim() || document.title;
        return `<title>${safe(title)}</title>${/<h1/i.test(body) ? '' : `<h1>${safe(title)}</h1>`}${body}`;
    }

    // For AI tools the reader has let act: presses, fills in or gives files to what is named, or says what there
    // is. An answer that starts with `!` tells why not.
    if (what === 'act') {
        const [how, name, text = ''] = a.split('\t'), low = t => (t || '').replace(/\s+/g, ' ').trim().toLowerCase();
        const shown = e => { const r = e.getBoundingClientRect(); return r.width > 2 && r.height > 2 && getComputedStyle(e).visibility !== 'hidden'; };
        // The page's own frames too: editors such as TinyMCE keep their text in one.
        const docs = [document], frames = new Map();
        for (let i = 0; i < docs.length && docs.length < 20; i++) for (const f of docs[i].querySelectorAll('iframe')) {
            let d = null;
            try { d = f.contentDocument; } catch { }
            if (d?.body && shown(f)) { docs.push(d); frames.set(d, f); }
        }
        const every = sel => docs.flatMap(d => [...d.querySelectorAll(sel)]);
        // Where an editor begins: the paragraphs inside it are part of it.
        const editor = e => e.isContentEditable && !e.parentElement?.isContentEditable;
        const kinds = /^(button|checkbox|radio|submit|reset|image|range|color|file|hidden)$/i;
        // Words just before a field, or before what holds it, often say what it is when nothing else does.
        const near = e => {
            for (let n = e, k = 0; n && k < 3; n = n.parentElement, k++) {
                for (let p = n.previousElementSibling, j = 0; p && j < 2; p = p.previousElementSibling, j++) {
                    const t = p.innerText?.trim();
                    if (t && t.length < 80 && !p.querySelector('input,textarea,select,[contenteditable]')) return t;
                }
            }
            return '';
        };
        const by = (e, attr) => (e.getAttribute(attr) || '').split(/\s+/).map(id => id && e.ownerDocument.getElementById(id)?.innerText).filter(Boolean).join(' ');
        const hint = e => e.getAttribute('aria-placeholder') || e.getAttribute('data-placeholder') || e.querySelector('[data-placeholder]')?.getAttribute('data-placeholder') || '';
        const names = e => {
            const f = frames.get(e.ownerDocument), rich = e.isContentEditable;
            // What a person reads comes first, as the name to show; what only a program reads after it.
            return [rich || e.tagName === 'SELECT' ? '' : e.innerText, e.tagName === 'INPUT' && /^(submit|button|reset)$/.test(e.type) ? e.value : '', e.getAttribute('aria-label'), by(e, 'aria-labelledby'),
                ...[...(e.labels || [])].map(l => l.innerText), e.title, f ? near(f) : near(e), f?.title, e.placeholder, hint(e), e.name, e.id, rich ? e.innerText.slice(0, 60) : ''].map(n => (n || '').replace(/\s+/g, ' ').trim()).filter(Boolean);
        };
        const called = e => names(e).map(low);
        const label = e => (names(e)[0] || (e.isContentEditable ? 'the text box' : e.tagName.toLowerCase())).slice(0, 80);
        // A frame that is all editor: its body may be no higher than its text, so the frame is what is seen.
        const whole = () => docs.filter(d => d !== document && d.designMode === 'on' && d.body);
        const fields = () => [...every('input,textarea,select,[contenteditable]').filter(e => (e.isContentEditable ? editor(e) : e.tagName !== 'INPUT' || !kinds.test(e.type)) && shown(e)),
            ...whole().map(d => d.body)].filter(e => !e.disabled && !e.readOnly);
        const pick = all => {
            const want = low(name);
            return want ? all.find(e => called(e).includes(want)) || all.find(e => called(e).some(n => n.includes(want))) : null;
        };
        const none = all => `!Nothing here is called "${name}". There is: ${[...new Set(all.map(e => names(e)[0]).filter(Boolean).map(n => n.slice(0, 60)))].slice(0, 40).join('; ') || 'nothing to use'}`;
        const tell = (e, ...kinds) => { for (const kind of kinds) e.dispatchEvent(new Event(kind, { bubbles: true })); };

        if (how === 'fields') {
            const out = [];
            const bodies = whole().map(d => d.body);
            for (const e of [...every('input,textarea,select,[contenteditable]'), ...bodies]) {
                if (out.length >= 200) break;
                if (e.isContentEditable ? !editor(e) && !bodies.includes(e) : e.type === 'hidden' || e.tagName === 'INPUT' && /^(button|submit|reset|image)$/i.test(e.type)) continue;
                if (!shown(e) && e.type !== 'file' && !bodies.includes(e)) continue;
                const kind = e.isContentEditable ? 'rich text' : e.tagName === 'SELECT' ? 'choice' : e.tagName === 'TEXTAREA' ? 'text' : e.type;
                let now = e.isContentEditable ? e.innerText.trim().slice(0, 300) : e.type === 'password' ? (e.value ? '(filled, not shown)' : '')
                    : /^(checkbox|radio)$/.test(e.type) ? (e.checked ? 'on' : 'off') : e.type === 'file' ? [...e.files].map(f => f.name).join(', ')
                    : e.tagName === 'SELECT' ? [...e.selectedOptions].map(o => o.text.trim()).join(', ') : e.value.slice(0, 300);
                const choices = e.tagName === 'SELECT' ? ` (one of: ${[...e.options].map(o => o.text.trim()).filter(Boolean).slice(0, 30).join('; ')})` : '';
                out.push(`${label(e)} [${kind}${e.disabled ? ', cannot be changed' : ''}${e.required ? ', must be filled in' : ''}]${choices}: ${now || '(empty)'}`);
            }
            const presses = [...new Set(every('button,input[type=submit],[role=button]').filter(shown).map(e => names(e)[0]).filter(Boolean).map(n => n.slice(0, 60)))].slice(0, 40);
            return (out.length ? out.join('\n') : 'There are no fields on this page.') + (presses.length ? `\nButtons: ${presses.join('; ')}` : '');
        }

        if (how === 'upload') {
            // Upload fields are mostly hidden behind a button of the page's own making.
            const inputs = every('input[type=file]').filter(e => !e.disabled);
            if (!inputs.length) return '!This page has no place for files.';
            const all = [...inputs, ...every('button,label,[role=button]').filter(shown)];
            let e = pick(all), into = e?.type === 'file' ? e : e?.control || e?.querySelector('input[type=file]');
            for (let n = e?.parentElement, k = 0; n && k < 4 && !into; n = n.parentElement, k++) { const here = n.querySelectorAll('input[type=file]'); if (here.length === 1) into = here[0]; }
            // With no name, or a name of something that has no field near it, the page's only one is meant.
            if (!into && inputs.length === 1 && (!name || e)) into = inputs[0];
            if (into?.type !== 'file') return name ? none(inputs.concat(all.filter(o => o.type !== 'file'))) : `!Name the place for the files. There is: ${inputs.map(label).join('; ')}`;
            into.scrollIntoView({ block: 'center' });
            // The browser hands it the files it was given, as the person's own choice would.
            into.click();
            return `Gave the files to "${label(e || into)}".`;
        }

        if (how === 'click') {
            const all = every('a[href],button,input,select,summary,label,[role=button],[role=link],[role=tab],[role=menuitem],[role=checkbox],[role=radio],[role=switch],[role=option],[onclick]').filter(e => shown(e) && !e.disabled);
            const e = pick(all);
            if (!e) return none(all);
            e.scrollIntoView({ block: 'center' });
            e.focus?.();
            e.click();
            return `Pressed "${label(e)}".`;
        }

        const all = fields(), e = pick(all) || (!name && all.length === 1 ? all[0] : null);
        if (!e) return none(all);
        if (e.type === 'password') return '!Platelet lets no tool fill in passwords.';
        e.scrollIntoView({ block: 'center' });
        if (e.tagName === 'SELECT') {
            const w = low(text), o = [...e.options].find(o => low(o.text) === w || low(o.value) === w) || [...e.options].find(o => w && low(o.text).includes(w));
            if (!o) return `!"${label(e)}" has no choice "${text}". It has: ${[...e.options].map(o => o.text.trim()).filter(Boolean).slice(0, 40).join('; ')}`;
            e.focus();
            Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype, 'value').set.call(e, o.value);
            tell(e, 'input', 'change');
            return `Chose "${o.text.trim()}" for "${label(e)}".`;
        }
        if (!e.isContentEditable) {
            e.focus();
            Object.getOwnPropertyDescriptor(e.tagName === 'TEXTAREA' ? HTMLTextAreaElement.prototype : HTMLInputElement.prototype, 'value').set.call(e, text);
            tell(e, 'input', 'change');
            return `Filled in "${label(e)}".`;
        }
        // A rich-text editor keeps its own idea of what it holds, so the text goes in as typing would: over
        // all that is there, a paragraph for each line.
        const doc = e.ownerDocument, sel = doc.getSelection(), all_of = () => { const r = doc.createRange(); r.selectNodeContents(e); sel.removeAllRanges(); sel.addRange(r); };
        const took = () => { const got = low(e.innerText), w = low(text); return w ? got.includes(w.slice(0, 40)) && got.includes(w.slice(-40)) : !got; };
        e.focus();
        all_of();
        if (!text) doc.execCommand('delete');
        text.split('\n').forEach((line, i) => { if (i) doc.execCommand('insertParagraph'); if (line) doc.execCommand('insertText', false, line); });
        if (!took()) {
            // Some editors only listen for a paste.
            all_of();
            const dt = new DataTransfer();
            dt.setData('text/plain', text);
            e.dispatchEvent(new ClipboardEvent('paste', { clipboardData: dt, bubbles: true, cancelable: true }));
        }
        if (!took()) return `!"${label(e)}" did not take the text. What it holds now: ${e.innerText.trim().slice(0, 200) || '(nothing)'}`;
        return `Filled in "${label(e)}".`;
    }

    // Files from another program. The field nobody sees is given them by `webkit.c`, and they go on to what
    // lies at the place, which may be a cover the page puts up when it hears of them.
    if (what === 'drop') {
        const [x, y] = b.split(' ').map(Number), field = document.createElement('input');
        field.type = 'file';
        field.multiple = true;
        // Nothing else holds it, and it could be gone before the files come.
        T.field = field;
        field.onchange = async () => {
            T.field = null;
            const dt = new DataTransfer();
            for (const f of field.files) dt.items.add(f);
            const at = () => {
                let doc = document, e, dx = x, dy = y;
                for (;;) {
                    e = doc.elementFromPoint(dx, dy);
                    while (e?.shadowRoot) { const inner = e.shadowRoot.elementFromPoint(dx, dy); if (!inner || inner === e) break; e = inner; }
                    let within = null;
                    try { within = e?.contentDocument; } catch { }
                    if (!within) return [e || doc.documentElement, dx, dy];
                    const r = e.getBoundingClientRect();
                    [doc, dx, dy] = [within, dx - r.left - e.clientLeft, dy - r.top - e.clientTop];
                }
            };
            const fire = (type, [e, clientX, clientY]) => !e.dispatchEvent(new DragEvent(type, { bubbles: true, cancelable: type !== 'dragleave', composed: true, clientX, clientY, dataTransfer: dt }));
            const first = at();
            fire('dragenter', first);
            await new Promise(done => setTimeout(done, 50));
            const then = at();
            if (then[0] !== first[0]) { fire('dragenter', then); fire('dragleave', first); }
            if (fire('dragover', then)) { fire('drop', then); return; }
            const into = then[0].closest('input[type=file]') || then[0].closest('label')?.control;
            fire('dragleave', then);
            if (into?.type !== 'file' || into.disabled) return;
            if (!into.multiple) while (dt.items.length > 1) dt.items.remove(1);
            into.files = dt.files;
            for (const type of ['input', 'change']) into.dispatchEvent(new Event(type, { bubbles: true, composed: type === 'input' }));
        };
        field.click();
        return '';
    }
    // Names made by a build tool change with the next release of the site, so they are no use.
    const steady = n => n && n.length < 40 && !/\d{3}|[a-z][A-Z][a-z]+[A-Z]|^(css|sc|jsx)-|__[A-Za-z0-9]{5}$/.test(n);
    const name = n => {
        if (steady(n.id)) return '#' + CSS.escape(n.id);
        const c = [...n.classList].filter(steady).slice(0, 3).map(c => '.' + CSS.escape(c)).join('');
        const kin = n.parentElement ? [...n.parentElement.children].filter(o => o.tagName === n.tagName) : [n];
        const plain = n.tagName.toLowerCase() + c;
        // Rows of a list share their classes, so where it stands tells one from the others.
        return plain + (kin.filter(o => o.matches(plain)).length > 1 ? `:nth-of-type(${kin.indexOf(n) + 1})` : '');
    };
    // A selector that means this one thing and nothing else, as far as that can be said.
    const alone = e => {
        let path = name(e), up = e.parentElement;
        for (let k = 0; k < 6 && up && up !== document.documentElement && !path.startsWith('#') && document.querySelectorAll(path).length > 1; k++, up = up.parentElement) path = name(up) + ' > ' + path;
        return path;
    };
    const boxes = colour => T.zap ??= (() => { const l = layer(); return { layer: l, colour, all: [] }; })();
    const mark = (list, colour) => {
        const z = boxes(colour);
        z.all.forEach(b => b.remove());
        z.all = list.slice(0, 200).map(e => {
            const r = e.getBoundingClientRect(), box = document.createElement('div');
            box.style.cssText = `position:fixed;pointer-events:none;background:${colour}44;outline:2px solid ${colour};left:${r.left}px;top:${r.top}px;width:${r.width}px;height:${r.height}px`;
            z.layer.root.append(box);
            return box;
        });
    };
    if (what === 'zap-off' || what === 'pick-off') { T.zap?.layer.host.remove(); T.zap = null; return ''; }
    if (what === 'zap-over' || what === 'zap' || what === 'pick-over' || what === 'pick') {
        const [x, y] = a.split(' ').map(Number), e = document.elementFromPoint(x, y);
        const none = !e || e === document.documentElement || e === document.body && !what.startsWith('pick');
        mark(none ? [] : [e], what.startsWith('pick') ? '#3b82ff' : '#ff3b3b');
        if (none || what.endsWith('over')) return '';
        if (what === 'zap') return alone(e);
        // The picked part and what is around it, each with how it is named and how it looks.
        const kind = n => n.tagName.toLowerCase() + [...n.classList].filter(steady).slice(0, 2).map(c => '.' + CSS.escape(c)).join('');
        const px = v => Math.max(0, Math.round(parseFloat(v) || 0)), lines = [];
        for (let n = e; n && n !== document.documentElement && lines.length < 12; n = n.parentElement) {
            const s = getComputedStyle(n), all = kind(n), said = (n.innerText || n.getAttribute('alt') || '').replace(/\s+/g, ' ').trim().slice(0, 40);
            lines.push([n === document.body ? 'body' : alone(n), all, document.querySelectorAll(all).length, `${n.tagName.toLowerCase()}${said ? ' “' + said + '”' : ''}`, px(s.fontSize), px(s.paddingTop), px(s.borderTopLeftRadius), +(parseInt(s.fontWeight) >= 600)].join('\t'));
        }
        return lines.join('\n');
    }
    if (what === 'pick-show') {
        // For a moment, so that nothing hangs over the page once it scrolls.
        let list = [];
        try { list = [...document.querySelectorAll(a)]; } catch { /* not a selector */ }
        mark(list, '#3b82ff');
        clearTimeout(T.shown);
        T.shown = setTimeout(() => { T.zap?.layer.host.remove(); T.zap = null; }, 900);
        return '';
    }
    if (what === 'search') {
        // How this site is searched: as it says itself, or as its own search field does it.
        const name = document.querySelector('meta[property="og:site_name"]')?.content || location.hostname.replace(/^www\./, '').split('.')[0];
        const said = document.querySelector('link[rel~="search"][type="application/opensearchdescription+xml"]');
        if (said) try {
            const r = new XMLHttpRequest();
            r.open('GET', said.href, false);
            r.send();
            const x = new DOMParser().parseFromString(r.responseText, 'text/xml');
            const u = [...x.getElementsByTagName('Url')].find(u => u.getAttribute('type') === 'text/html' && !/post/i.test(u.getAttribute('method') || ''));
            const t = u && new URL(u.getAttribute('template'), location.href).href.replace(/%7B/gi, '{').replace(/%7D/gi, '}');
            if (t && t.includes('{searchTerms}')) return (x.getElementsByTagName('ShortName')[0]?.textContent.trim() || name) + '\t' + t.replace('{searchTerms}', '%s').replace(/[?&][^?&=]*=\{[^}]*\?\}/g, m => m[0] === '?' ? '?' : '').replace(/\{[^}]*\}/g, '');
        } catch { }
        const field = [...document.querySelectorAll('input[type=search], input[name=q], input[name=query], input[name=search], input[role=searchbox], form[role=search] input:not([type=hidden])')].find(i => i.name && i.form && (i.form.method || 'get') === 'get');
        if (!field) return '';
        const to = new URL(field.form.action || location.href, location.href);
        for (const i of field.form.elements) if (i.type === 'hidden' && i.name && i.value && !/token|csrf|session/i.test(i.name)) to.searchParams.set(i.name, i.value);
        to.searchParams.delete(field.name);
        return name + '\t' + to.href + (to.search ? '&' : '?') + encodeURIComponent(field.name) + '=%s';
    }
    return '';
}
