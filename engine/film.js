// WebKit without the graphics card paints a video black once the video is itself the full-screen element. A box
// with the video in it is painted well. So the page's root takes over full screen, and the video lies above
// everything in it. The page is told that its video has full screen, as it asked for.
(() => {
  const own = (proto, name) => (Object.getOwnPropertyDescriptor(proto, name) || {}).get;
  const real = own(Document.prototype, 'fullscreenElement');
  if (!real || !Element.prototype.requestFullscreen || !HTMLElement.prototype.showPopover) return;
  const ask = Element.prototype.requestFullscreen, leave = Document.prototype.exitFullscreen;
  const LOOK = 'position:fixed!important;inset:0!important;width:100%!important;height:100%!important;max-width:none!important;' +
    'max-height:none!important;margin:0!important;padding:0!important;border:0!important;background:#000!important;' +
    'object-fit:contain!important;transform:none!important;';
  let film = null, was = null, turning = false, swapping = false, waiting = null, timer = 0;

  // The element itself, also inside a component.
  const deepest = () => {
    let e = real.call(document);
    while (e && e.shadowRoot && e.shadowRoot.fullscreenElement) e = e.shadowRoot.fullscreenElement;
    return e;
  };
  const rest = () => { if (film) film.style.setProperty('cursor', 'none', 'important'); };
  const stir = () => {
    if (!film) return;
    film.style.removeProperty('cursor');
    clearTimeout(timer);
    timer = setTimeout(rest, 3000);
  };
  const put = (e, name, value) => { if (value === null) e.removeAttribute(name); else e.setAttribute(name, value); };
  // What was opened last lies on top, so an open one is opened again.
  const raise = () => {
    try { film.hidePopover(); } catch (x) {}
    try { film.showPopover(); } catch (x) {}
  };
  const lift = v => {
    film = v;
    was = { style: v.getAttribute('style'), popover: v.getAttribute('popover'), controls: v.controls };
    v.setAttribute('style', (was.style ? was.style + ';' : '') + LOOK);
    v.controls = true;
    v.setAttribute('popover', 'manual');
    raise();
    stir();
  };
  const lower = () => {
    const v = film;
    film = null;
    clearTimeout(timer);
    try { v.hidePopover(); } catch (x) {}
    put(v, 'popover', was.popover);
    put(v, 'style', was.style);
    v.controls = was.controls;
    // WebKit has no picture for a paused film at its new size until it is given one again.
    setTimeout(() => { if (v.paused && v.readyState > 1 && isFinite(v.duration)) v.currentTime = v.currentTime; }, 150);
    return v;
  };

  const enter = async (v, how) => {
    lift(v);
    turning = true;
    try { await ask.call(document.documentElement, how); } catch (x) { if (film === v) lower(); throw x; } finally { turning = false; }
  };
  const tell = (v, type) => v.dispatchEvent(new Event(type));
  const changed = e => {
    if (!e.isTrusted) return;
    const now = deepest();
    if (now instanceof HTMLVideoElement) {
      // By the button in the film's own controls, which asks nobody. Pressed again, it means to leave.
      e.stopImmediatePropagation();
      if (swapping) return;
      swapping = true;
      waiting = film ? null : now;
      leave.call(document).catch(() => {});
      setTimeout(() => { swapping = false; waiting = null; }, 2000);
      return;
    }
    if (swapping && !film) { e.stopImmediatePropagation(); return; }
    if (!film) return;
    if (swapping && !now) swapping = false;
    // Whoever listens at the video hears it as well: this event comes from the root.
    if (now === document.documentElement) {
      if (swapping && !turning && !waiting) { e.stopImmediatePropagation(); leave.call(document).catch(() => {}); return; }
      // Full screen puts the root above it.
      raise();
      tell(film, e.type);
      return;
    }
    if (!now && !turning) tell(lower(), e.type);
  };
  for (const name of ['fullscreenchange', 'webkitfullscreenchange']) addEventListener(name, changed, true);
  addEventListener('pointermove', stir, true);
  // One click allows one request. The engine says this once full screen has ended, and it counts as a click.
  addEventListener('platelet-film', () => {
    const v = waiting;
    waiting = null;
    if (v) enter(v).catch(() => {}).finally(() => { swapping = false; });
  });
  for (const name of ['requestFullscreen', 'webkitRequestFullscreen', 'webkitRequestFullScreen']) {
    const old = Element.prototype[name];
    if (!old) continue;
    Object.defineProperty(HTMLVideoElement.prototype, name, { configurable: true, writable: true, value: { [name](how) {
      if (!this.isConnected || film) return old.call(this, how);
      return enter(this, how);
    } }[name] });
  }

  for (const name of ['webkitEnterFullscreen', 'webkitEnterFullScreen']) {
    if (name in HTMLVideoElement.prototype) Object.defineProperty(HTMLVideoElement.prototype, name, { configurable: true, writable: true,
      value: { [name]() { if (this.isConnected && !film) enter(this).catch(() => {}); } }[name] });
  }

  for (const name of ['webkitExitFullscreen', 'webkitExitFullScreen']) {
    const old = HTMLVideoElement.prototype[name];
    if (old) Object.defineProperty(HTMLVideoElement.prototype, name, { configurable: true, writable: true,
      value: { [name]() { if (film === this) leave.call(document).catch(() => {}); else old.call(this); } }[name] });
  }
  const showing = own(HTMLVideoElement.prototype, 'webkitDisplayingFullscreen');
  if (showing) Object.defineProperty(HTMLVideoElement.prototype, 'webkitDisplayingFullscreen', { configurable: true, enumerable: true,
    get() { return film === this || showing.call(this); } });

  const told = name => {
    const get = own(Document.prototype, name);
    if (!get) return;
    Object.defineProperty(Document.prototype, name, { configurable: true, enumerable: true, get() {
      const e = get.call(this);
      if (this !== document || !film || !e) return e;
      let v = film;
      while (v.getRootNode() instanceof ShadowRoot) v = v.getRootNode().host;
      return v;
    } });
  };
  for (const name of ['fullscreenElement', 'webkitFullscreenElement', 'webkitCurrentFullScreenElement']) told(name);
})();
