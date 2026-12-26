// Notices a page that asks for WebGPU, or for a call, and cannot do without it, so that Platelet can offer the
// engine that has them. This WebKit lacks both. Put into every page twice: once into the page's own world, where the
// question is asked, and once into ours, which looks at what became of it and is the only one that can tell
// the engine. Many pages only look whether WebGPU is there and draw another way, so asking alone is no sign.
(() => {
    const post = globalThis.webkit?.messageHandlers?.gpu;
    if (!post) {
        // A page that asks for the camera or microphone wants them now, unlike one that only looks around. Without
        // the parts for calls this WebKit answers that there are none. A no of the reader is another error.
        const ask = globalThis.MediaDevices?.prototype.getUserMedia;
        if (ask) MediaDevices.prototype.getUserMedia = new Proxy(ask, { apply(was, self, args) {
            const got = Reflect.apply(was, self, args);
            got.catch(e => { if (/^(NotFound|NotReadable|NotSupported|Overconstrained)Error$/.test(e?.name)) document.dispatchEvent(new Event('platelet-calls')); });
            return got;
        } });
        // WebGPU exists for safe pages only, in every browser.
        if (!isSecureContext || 'gpu' in navigator) return;
        // `navigator.gpu` stays as absent as before, for `in` as well: a property that is there but empty would
        // lead some pages past their other way. What `navigator` lacks is looked for one step up, so that is
        // where to listen. The step is taken away again with the first question.
        const at = Navigator.prototype, before = Object.getPrototypeOf(at);
        const tell = key => {
            if (key !== 'gpu') return;
            Object.setPrototypeOf(at, before);
            document.dispatchEvent(new Event('platelet-gpu'));
        };
        Object.setPrototypeOf(at, new Proxy(Object.create(before), {
            get(target, key, self) { tell(key); return Reflect.get(target, key, self); },
            has(target, key) { tell(key); return Reflect.has(target, key); },
        }));
        return;
    }
    // Frames as well: a call is often in one, and those that the page did not allow the camera get another error.
    document.addEventListener('platelet-calls', () => post.postMessage('calls'), { once: true });
    // A frame from elsewhere, such as an advertisement, does not speak for the page.
    try { void top.document; } catch { return; }
    const no = "not |n't |cannot|no |un(supported|available|able)|requir|needs?|enable|missing|fail|without|nicht|kein|pas |não |non |sin ";
    const says = new RegExp(`web ?gpu[^.!?\\n]{0,120}(${no})|(${no})[^.!?\\n]{0,120}web ?gpu`, 'i');
    let done = false;
    const look = () => {
        if (done || !document.body || !says.test(document.body.innerText.slice(0, 200000))) return;
        done = true;
        post.postMessage('needs');
    };
    // A site for calls that finds no way to make them says so instead of itself, on a page with little else. Only
    // such small pages are read, as reading a large one takes a while.
    const lacks = /web ?rtc|\b(calls?|meetings?|conferenc\w+|video ?chat|videokonferenz\w*|besprechung\w*|visio\w*)\b/i, browser = /browser|navigat(eu|o)r/i, not = new RegExp(no, 'i');
    let told = false;
    const read = () => {
        if (told || top !== self || !isSecureContext || !document.body || document.getElementsByTagName('*').length > 400) return;
        const text = document.body.innerText;
        if (text.length > 3000 || !text.split(/[.!?\n]/).some(l => browser.test(l) && not.test(l)) || !lacks.test(text)) return;
        told = true;
        post.postMessage('calls');
    };
    if (top === self) addEventListener('load', () => { for (const ms of [2000, 6000]) setTimeout(read, ms); }, { once: true });
    document.addEventListener('platelet-gpu', () => {
        // The page may also say it in a dialog, which the engine sees.
        post.postMessage('asked');
        for (const ms of [1000, 3000, 8000]) setTimeout(look, ms);
    }, { once: true });
})();
