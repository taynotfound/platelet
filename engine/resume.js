// Films go on where they were stopped. This notes the place of each film and song somebody is in the middle of,
// and asks for it when the page comes back: after the tab was unloaded, after a reload or a crash, and, for what
// lasts ten minutes or more, on any later visit. The engine keeps the places, see resume.c.
(() => {
  const tell = webkit.messageHandlers.resume;
  // Their players break when somebody else moves the film, and they remember the place themselves.
  if (!tell || /(^|\.)(netflix|primevideo|disneyplus)\.com$/.test(location.hostname)) return;
  const LEAST = 60, LONG = 600, EARLY = 10, LATE = 20;
  const TIMES = ['t', 'start', 'time_continue'];
  const NOISE = /^(utm_.*|fbclid|gclid|si|pp|feature|list|index|start_radio|ab_channel|autoplay)$/;
  const kind = performance.getEntriesByType('navigation')[0]?.type;
  const first = location.href;
  const films = new WeakMap();

  const name = () => {
    const at = new URL(location.href), q = at.searchParams;
    if (/(^|\.)youtube(-nocookie)?\.com$/.test(at.hostname)) {
      const id = q.get('v') || (at.pathname.match(/^\/(?:embed|shorts|live)\/([\w-]{11})/) || [])[1];
      if (id) return 'www.youtube.com/watch?v=' + id;
    }
    for (const k of [...q.keys()]) if (NOISE.test(k) || TIMES.includes(k)) q.delete(k);
    q.sort();
    return (at.host + at.pathname + (q.size ? '?' + q : '')).replace(/[\t\n]/g, '').slice(0, 1000);
  };
  const counts = v => v instanceof HTMLMediaElement && isFinite(v.duration) && v.duration >= LEAST && !v.loop && !v.closest('.ad-showing');
  // The page itself has come back, not another one opened from it.
  const back = () => (kind === 'back_forward' || kind === 'reload') && location.href === first;
  const asksForTime = () => TIMES.some(k => new URLSearchParams(location.search).has(k)) || /^#t=/.test(location.hash);

  const film = v => {
    const id = name();
    let f = films.get(v);
    // A length that grows is a broadcast.
    if (f && f.id === id && Math.abs(f.length - v.duration) > 5) { f.length = v.duration; f.live = ++f.grew > 2; }
    if (!f || f.id !== id) { f = { id, length: v.duration, grew: 0, live: false, asked: null, ready: false, noted: 0 }; films.set(v, f); }
    return f;
  };
  const say = (word, f, ...more) => tell.postMessage([word, f.id, f.length.toFixed(1), ...more].join('\t'));

  const bring = async v => {
    if (!counts(v)) return;
    const f = film(v);
    if (f.asked) return;
    const returned = back();
    f.asked = say('ask', f);
    const [at, paused] = ((await f.asked) || '').split(' ').map(Number);
    f.ready = true;
    if (!at || films.get(v) !== f || !(returned || f.length >= LONG)) return;
    if (returned ? v.currentTime > at - 3 : v.currentTime > EARLY || asksForTime()) return;
    const go = () => { if (films.get(v) === f && v.currentTime < at - 3) v.currentTime = at; };
    go();
    // Players set their own beginning when they are ready, some a moment later.
    const until = Date.now() + 4000;
    const again = () => {
      if (Date.now() > until || v.currentTime > at - 3) { v.removeEventListener('seeked', again); return; }
      go();
    };
    v.addEventListener('seeked', again);
    v.addEventListener('playing', () => { if (Date.now() < until) go(); }, { once: true });
    if (paused && kind === 'back_forward' && returned) {
      if (v.paused) v.addEventListener('playing', () => { if (Date.now() < until && !navigator.userActivation?.isActive) v.pause(); }, { once: true });
      else v.pause();
    }
  };

  const note = (v, now) => {
    if (!counts(v)) return;
    const f = film(v);
    if (!f.ready || f.live || (!now && Date.now() - f.noted < 5000)) return;
    f.noted = Date.now();
    if (v.ended || v.currentTime > v.duration - LATE) say('drop', f);
    else if (v.currentTime > EARLY) say('keep', f, v.currentTime.toFixed(1), v.paused ? 1 : 0);
  };
  // Since when nothing plays here: the engine unloads a page with a stopped film only after a while.
  const rest = () => {
    const all = [...document.querySelectorAll('video,audio')];
    if (all.some(v => !v.paused && !v.ended)) globalThis.plateletStopped = 0;
    else globalThis.plateletStopped ||= Date.now();
  };

  const on = (type, f) => document.addEventListener(type, e => { if (e.target instanceof HTMLMediaElement) f(e.target); }, true);
  on('loadedmetadata', bring);
  on('durationchange', bring);
  on('playing', v => { bring(v); rest(); });
  on('timeupdate', v => note(v, false));
  on('pause', v => { note(v, true); rest(); });
  on('ended', v => { note(v, true); rest(); });
  on('seeked', v => { if (v.paused) note(v, true); });
  addEventListener('pagehide', () => document.querySelectorAll('video,audio').forEach(v => { if (!v.paused) note(v, true); }));
})();
