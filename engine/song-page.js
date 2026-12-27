// The page's own part of song.js: what it does for "next" and "previous" is known only here.
(() => {
  const proto = globalThis.MediaSession && MediaSession.prototype, set = proto && proto.setActionHandler;
  if (!set) return;
  const kept = new Map();
  proto.setActionHandler = new Proxy(set, {
    apply(f, self, args) {
      const r = Reflect.apply(f, self, args), [name, act] = args;
      if (name === 'nexttrack' || name === 'previoustrack') {
        if (typeof act === 'function') kept.set(name, act); else kept.delete(name);
        document.dispatchEvent(new Event('platelet-song-' + (kept.has(name) ? 'has-' : 'no-') + name));
      }
      return r;
    },
  });
  for (const name of ['nexttrack', 'previoustrack']) {
    document.addEventListener('platelet-song-' + name, () => { const act = kept.get(name); if (act) act({ action: name }); });
  }
})();
