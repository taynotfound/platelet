// film.js in a stand-in for a page: who has full screen, what the page is told, and what is put back afterwards.
const fs = require('fs'), path = require('path'), vm = require('vm');
const source = fs.readFileSync(path.join(__dirname, '..', 'film.js'), 'utf8');
let failed = 0;
const check = (name, ok, got) => { if (!ok) failed++; console.log(ok ? 'ok  ' : 'FAIL', name, ok ? '' : JSON.stringify(got)); };

function page() {
  const heard = [], windowEars = {}, stack = [], open = [];
  let doc;
  class Event { constructor(type) { this.type = type; this.isTrusted = false; } stopImmediatePropagation() { this.stopped = true; } }
  // As the browser sends it: the window's capturing listeners first, then the page's at the element and the document.
  const happen = target => {
    const e = new Event('fullscreenchange');
    e.isTrusted = true; e.target = target;
    for (const f of windowEars.fullscreenchange || []) f(e);
    if (!e.stopped) { (target.ears || []).forEach(f => f(e)); heard.push(doc.fullscreenElement && doc.fullscreenElement.name); }
  };
  class Element {
    constructor(name) { this.name = name; this.at = {}; this.ears = []; this.isConnected = true; this.style = { setProperty() {}, removeProperty() {} }; }
    getAttribute(n) { return n in this.at ? this.at[n] : null; }
    setAttribute(n, v) { this.at[n] = v; }
    removeAttribute(n) { delete this.at[n]; }
    getRootNode() { return doc; }
    dispatchEvent(e) { this.ears.forEach(f => f(e)); }
    async requestFullscreen() { if (this.refuse) throw new Error('no'); stack.push(this); happen(this); }
  }
  class HTMLElement extends Element {
    showPopover() { open.push(this); }
    hidePopover() { const i = open.indexOf(this); if (i < 0) throw new Error('closed'); open.splice(i, 1); }
  }
  class HTMLVideoElement extends HTMLElement { constructor(n) { super(n); this.controls = false; } }
  class ShadowRoot {}
  class Document {
    get fullscreenElement() { return stack[stack.length - 1] || null; }
    async exitFullscreen() { const e = stack.pop(); happen(e); }
  }
  doc = new Document();
  doc.documentElement = new HTMLElement('root');
  const world = { document: doc, Document, Element, HTMLElement, HTMLVideoElement, ShadowRoot, Event, setTimeout: () => 0, clearTimeout() {},
    addEventListener(t, f) { (windowEars[t] = windowEars[t] || []).push(f); } };
  vm.runInNewContext(source, world);
  const video = new HTMLVideoElement('film');
  return { doc, video, box: new HTMLElement('box'), heard, open, stack, push: () => windowEars['platelet-film'].forEach(f => f()),
    native: () => { stack.push(video); happen(video); }, happen };
}
const settle = () => new Promise(r => setImmediate(r));

(async () => {
  let p = page();
  p.video.at.style = 'width:50%';
  let atFilm = 0;
  p.video.ears.push(() => atFilm++);
  await p.video.requestFullscreen();
  check('the root has full screen', p.stack.length === 1 && p.stack[0] === p.doc.documentElement, p.stack.map(e => e.name));
  check('the page is told of its video', p.doc.fullscreenElement === p.video && p.heard.join() === 'film' && atFilm === 1, [p.heard, atFilm]);
  check('the film lies on top, with controls', p.open[0] === p.video && p.video.controls, p.open.length);
  await p.doc.exitFullscreen();
  check('leaving is told as well', p.doc.fullscreenElement === null && p.heard.length === 2 && atFilm === 2, [p.heard, atFilm]);
  check('the video is as it was', p.video.at.style === 'width:50%' && !('popover' in p.video.at) && !p.video.controls && !p.open.length, p.video.at);

  p = page();
  await p.box.requestFullscreen();
  check('a box is left alone', p.stack[0] === p.box && !p.open.length && p.heard.join() === 'box', p.heard);

  p = page();
  p.doc.documentElement.refuse = true;
  let refused = false;
  await p.video.requestFullscreen().catch(() => { refused = true; });
  check('a refusal reaches the page and changes nothing', refused && !p.open.length && !('popover' in p.video.at) && p.doc.fullscreenElement === null, p.video.at);

  p = page();
  p.native();
  await settle();
  check('the controls\' button first leaves, unheard', p.stack.length === 0 && p.heard.length === 0, p.heard);
  p.push();
  await settle();
  check('and enters again with the engine\'s push', p.stack[0] === p.doc.documentElement && p.doc.fullscreenElement === p.video, p.stack.length);
  p.native();
  await settle(); await settle();
  check('pressed again, it leaves', p.stack.length === 0 && !p.open.length && p.doc.fullscreenElement === null, [p.stack.map(e => e.name), p.open.length]);
  p.push();
  await settle();
  check('a push nobody waits for does nothing', p.stack.length === 0, p.stack.length);
  process.exit(failed ? 1 : 0);
})();
