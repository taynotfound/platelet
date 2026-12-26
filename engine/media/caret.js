// Tells the browser where the caret is in a page of the engine for calls, so that an input method can put its
// list of words there. Runs in every frame, apart from the page. Password fields are not mentioned.
'use strict';
const { ipcRenderer } = require('electron');

let last = '', due = 0;
const typed = e => e?.isContentEditable || e?.localName === 'textarea' || e?.localName === 'input' && /^(text|search|email|url|tel|number)$/.test(e.type);

// Fields do not tell where their caret is. So the text before it is measured, which is right for one line
// and near enough for more.
let ruler = null;
function in_field(e) {
    const box = e.getBoundingClientRect(), s = getComputedStyle(e), size = parseFloat(s.fontSize) || 16;
    const line = parseFloat(s.lineHeight) || size * 1.2, area = e.localName === 'textarea';
    let before = '';
    try { before = e.value.slice(0, e.selectionEnd ?? undefined); } catch { }
    const rows = before.split('\n');
    ruler ??= document.createElement('canvas').getContext('2d');
    ruler.font = s.font;
    const x = box.left + parseFloat(s.borderLeftWidth) + parseFloat(s.paddingLeft) + ruler.measureText(rows.at(-1)).width - e.scrollLeft;
    const y = area ? box.top + parseFloat(s.borderTopWidth) + parseFloat(s.paddingTop) + (rows.length - 1) * line - e.scrollTop : box.top + (box.height - line) / 2;
    return [Math.min(Math.max(x, box.left), box.right), Math.min(Math.max(y, box.top), box.bottom), 1, line];
}

function in_text(e) {
    const s = getSelection(), r = s.rangeCount ? s.getRangeAt(0).cloneRange() : null;
    r?.collapse(false);
    const box = r?.getClientRects()[0] || e.getBoundingClientRect();
    return [box.left, box.top, 1, Math.min(box.height, 40) || 18];
}

function look() {
    due = 0;
    let e = document.activeElement;
    while (e?.shadowRoot?.activeElement) e = e.shadowRoot.activeElement;
    let now = '';
    if (document.hasFocus() && typed(e)) try { now = (e.isContentEditable ? in_text(e) : in_field(e)).map(Math.round).join(' '); } catch { now = '0 0 1 18'; }
    if (now === last) return;
    last = now;
    ipcRenderer.send('caret', now);
}
const soon = () => { due ||= setTimeout(look, 0); };
for (const n of ['focusin', 'focusout', 'selectionchange', 'input', 'scroll']) document.addEventListener(n, soon, { capture: true, passive: true });
for (const n of ['focus', 'blur']) addEventListener(n, soon);
