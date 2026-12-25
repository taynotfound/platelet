// Picture-in-picture, the page's half: the usual web API, so that sites' own buttons work. All it does
// is pass the wish on by events to Platelet's script, which has the last word.
(() => {
  if (!window.HTMLVideoElement || HTMLVideoElement.prototype.requestPictureInPicture) return;
  let element = null, frame = null;
  class PictureInPictureWindow extends EventTarget {
    constructor(v) { super(); this.width = v.videoWidth; this.height = v.videoHeight; this.onresize = null; }
  }
  const fire = (target, name, extra) => {
    const e = Object.assign(new Event(name, extra), extra && extra.more);
    target.dispatchEvent(e);
    return e;
  };
  const handler = (proto, name) => {
    const kept = new WeakMap();
    Object.defineProperty(proto, 'on' + name, {
      configurable: true, enumerable: true,
      get() { return kept.get(this) || null; },
      set(f) {
        const old = kept.get(this);
        if (old) this.removeEventListener(name, old);
        kept.set(this, typeof f === 'function' ? f : null);
        if (typeof f === 'function') this.addEventListener(name, f);
      }
    });
  };
  const resized = () => {
    if (!frame) return;
    frame.width = innerWidth; frame.height = innerHeight;
    const e = new Event('resize');
    frame.dispatchEvent(e);
    if (frame.onresize) frame.onresize(e);
  };
  addEventListener('platelet-pip-in', e => {
    const v = e.composedPath()[0];
    if (!(v instanceof HTMLVideoElement)) return;
    element = v; frame = new PictureInPictureWindow(v);
    addEventListener('resize', resized);
    fire(v, 'enterpictureinpicture', { bubbles: true, more: { pictureInPictureWindow: frame } });
  }, true);
  addEventListener('platelet-pip-out', e => {
    const v = e.composedPath()[0];
    if (v !== element) return;
    element = frame = null;
    removeEventListener('resize', resized);
    fire(v, 'leavepictureinpicture', { bubbles: true });
  }, true);
  const no = (name, text) => Promise.reject(new DOMException(text, name));
  Object.assign(HTMLVideoElement.prototype, {
    requestPictureInPicture() {
      if (this.hasAttribute('disablepictureinpicture')) return no('InvalidStateError', 'Picture-in-picture is off for this video.');
      if (!this.videoWidth) return no('InvalidStateError', 'The video has not loaded yet.');
      if (element !== this) this.dispatchEvent(new Event('platelet-pip-ask', { bubbles: true, composed: true }));
      return element === this ? Promise.resolve(frame) : no('NotAllowedError', 'Only after a click by the reader.');
    }
  });
  Object.defineProperty(HTMLVideoElement.prototype, 'disablePictureInPicture', {
    configurable: true, enumerable: true,
    get() { return this.hasAttribute('disablepictureinpicture'); },
    set(on) { this.toggleAttribute('disablepictureinpicture', !!on); }
  });
  handler(HTMLVideoElement.prototype, 'enterpictureinpicture');
  handler(HTMLVideoElement.prototype, 'leavepictureinpicture');
  Object.defineProperties(Document.prototype, {
    pictureInPictureEnabled: { configurable: true, enumerable: true, get: () => true },
    pictureInPictureElement: { configurable: true, enumerable: true, get: () => element },
  });
  Document.prototype.exitPictureInPicture = function () {
    if (!element) return no('InvalidStateError', 'Nothing is in picture-in-picture.');
    element.dispatchEvent(new Event('platelet-pip-leave', { bubbles: true, composed: true }));
    return Promise.resolve();
  };
  window.PictureInPictureWindow = PictureInPictureWindow;
})();
