// Play, pause, next: the keys on the keyboard and the player in the desktop's panel, for films and songs in pages.
// This tells the engine what plays, and does what it is told; the engine speaks with the desktop, see song.c.
(() => {
  const tell = webkit.messageHandlers.song;
  if (!tell) return;
  const me = Math.random().toString(36).slice(2, 12);
  const can = new Set();
  let now = null, waiting = false, last = '', timer = 0;

  const say = (...parts) => tell.postMessage([me, ...parts.map(p => String(p).replace(/[\t\n\r]+/g, ' ').slice(0, 300))].join('\t'));
  // A sound of a click or a silent film in an advert is nothing to steer.
  const counts = v => v instanceof HTMLMediaElement && !v.muted && v.volume > 0 && (v.duration === Infinity || v.duration >= 10);
  // YouTube only names a next one in playlists, though its player always has the button, if hidden.
  const button = () => {
    const b = /(^|\.)youtube\.com$/.test(location.hostname) && !can.has('nexttrack') && document.querySelector('.ytp-next-button');
    return b && b.getAttribute('aria-disabled') !== 'true' && /[?&]v=/.test(b.href || '') ? b : null;
  };
  const tellAll = () => {
    if (!now) return;
    const m = navigator.mediaSession && navigator.mediaSession.metadata;
    const long = isFinite(now.duration) ? now.duration : 0;
    const what = [now.paused ? 0 : 1, long.toFixed(1), can.has('nexttrack') || button() ? 1 : 0, can.has('previoustrack') ? 1 : 0, m && m.title || document.title || location.hostname, m && m.artist || '', m && m.album || ''];
    const all = what.join('\t');
    if (all !== last) { last = all; say('now', now.currentTime.toFixed(1), ...what); }
  };
  const soon = () => { clearTimeout(timer); timer = setTimeout(tellAll, 200); };

  const handler = name => document.dispatchEvent(new Event('platelet-song-' + name));
  const obey = (word, by) => {
    const v = now;
    if (!v) return;
    if (word === 'toggle') word = v.paused ? 'play' : 'pause';
    if (word === 'play') v.play().catch(() => {});
    else if (word === 'pause' || word === 'stop') v.pause();
    else if (word === 'next') { const b = button(); if (b) b.click(); else handler('nexttrack'); }
    else if (word === 'previous') handler('previoustrack');
    else if (isFinite(v.duration) && (word === 'by' || word === 'to')) {
      v.currentTime = Math.min(Math.max((word === 'by' ? v.currentTime : 0) + Number(by), 0), v.duration);
    }
  };
  // The engine answers once there is something to do.
  const wait = async () => {
    if (waiting) return;
    waiting = true;
    try {
      while (now) {
        const [word, by] = String(await say('wait')).split(' ');
        // Another film has taken over, or the engine knows of none here.
        if (!word || word === 'over') break;
        obey(word, by);
      }
    } catch (x) {}
    waiting = false;
  };

  const seen = new WeakSet();
  const start = v => {
    if (!counts(v)) return;
    if (now !== v) { now = v; last = ''; }
    // One that is not in the page is not heard at the document.
    if (!v.isConnected && !seen.has(v)) { seen.add(v); for (const e of ['pause', 'seeked', 'ended']) v.addEventListener(e, stir); }
    // In this order: the engine lets only the one it knows of wait.
    tellAll();
    wait();
  };
  const stir = e => {
    if (e.type === 'playing' || e.type === 'volumechange' && !e.target.paused && !now) { start(e.target); return; }
    if (e.target !== now) return;
    if (e.type === 'seeked') last = '';
    soon();
  };
  for (const e of ['playing', 'pause', 'ended', 'seeked', 'durationchange', 'volumechange']) document.addEventListener(e, stir, true);
  for (const a of ['nexttrack', 'previoustrack']) {
    document.addEventListener('platelet-song-has-' + a, () => { can.add(a); soon(); });
    document.addEventListener('platelet-song-no-' + a, () => { can.delete(a); soon(); });
  }
  // Titles come late, and change with the song.
  setInterval(() => { if (now && !now.paused) tellAll(); }, 2000);
  addEventListener('pagehide', () => { if (now) say('gone'); now = null; last = ''; });
})();
