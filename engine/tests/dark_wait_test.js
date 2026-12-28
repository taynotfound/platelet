// dark.js in a frame that was made empty: it is never told that it is loaded, and must not ask for frames without end,
// as each has WebKit put the whole page around it together.
const fs = require('fs'), path = require('path'), vm = require('vm');
const source = fs.readFileSync(path.join(__dirname, '..', 'dark.js'), 'utf8');
let failed = 0;
const check = (name, ok, got) => { if (!ok) failed++; console.log(ok ? 'ok  ' : 'FAIL', name, ok ? '' : got); };

function frame({ size = 0, loaded = false }) {
  let now = 0, asked = 0; const due = [];
  class HTMLElement { constructor() { this.style = {}; this.classList = { contains: () => false }; } append() {} remove() {} setAttribute() {} hasAttribute() { return false; } }
  const html = new HTMLElement(), document = {
    documentElement: html, body: new HTMLElement(), readyState: 'loading', addEventListener() {}, createElement: () => new HTMLElement(),
  };
  const world = {
    document, HTMLElement, MutationObserver: class { observe() {} }, location: { hostname: '' }, performance: { now: () => now }, top: {},
    innerWidth: size, innerHeight: size, addEventListener() {}, getComputedStyle: () => ({ backgroundColor: 'rgba(0, 0, 0, 0)', color: 'rgb(0, 0, 0)', colorScheme: 'normal' }),
    requestAnimationFrame: f => { asked++; due.push([now + 16, f]); }, setTimeout: (f, d) => due.push([now + (d || 0), f]),
    plateletDark: () => { world.DarkReader = { setFetchMethod() {}, isEnabled: () => true, enable() {} }; },
  };
  world.self = world.window = world.globalThis = world;
  vm.runInNewContext(source, world);
  if (loaded) document.readyState = 'complete';
  while (due.length && now < 60000) { due.sort((a, b) => a[0] - b[0]); const [at, f] = due.shift(); now = at; f(); }
  return asked;
}
for (const [name, how, most] of [['an empty frame without a size', { loaded: true }, 2], ['an empty frame with a size', { size: 300, loaded: true }, 2],
  ['a frame without a size that loads for a minute', {}, 2], ['a frame that loads for a minute', { size: 300 }, 130]]) {
  const asked = frame(how); check(`${name} asks for few pictures`, asked <= most, `${asked} in a minute`);
}
process.exit(failed ? 1 : 0);
