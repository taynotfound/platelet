// Notices a sign-in as it is sent, so that Platelet can offer to keep it. Runs apart from the page, and
// only while the Bitwarden vault is open. What the page does by itself is not listened to.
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
})();
