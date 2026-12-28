// YouTube starts films in a low quality and keeps what it has loaded, for half a minute at times, also in full
// screen. This asks its player for the quality that fits the size the film is shown at, when the line is fast
// enough. It runs in the page's own world, as the player cannot be reached from another one. Whoever has chosen a
// quality keeps it, and a film that begins to stall is given back to YouTube's own choice.
(() => {
  const LINES = { tiny: 144, small: 240, medium: 360, large: 480, hd720: 720, hd1080: 1080 };
  const NEEDS = { hd720: 3500, hd1080: 7000 }; // kilobits a second
  let film = '', given = '', gaveUp = false, stall = 0;

  const chosen = () => { try { return !!localStorage.getItem('yt-player-quality'); } catch { return false; } };
  const look = () => {
    const p = document.querySelector('#movie_player'), v = p && p.querySelector('video');
    if (!v || v.paused || !p.setPlaybackQualityRange || !p.getAvailableQualityLevels || !p.getStatsForNerds) return;
    const id = (p.getVideoData && p.getVideoData().video_id) || '';
    if (id !== film) { film = id; gaveUp = false; } // the player takes the quality along to the next film
    if (gaveUp || chosen() || p.classList.contains('ad-showing')) return;
    const need = p.clientHeight * devicePixelRatio * 0.8;
    const there = p.getAvailableQualityLevels().filter(q => LINES[q]).sort((a, b) => LINES[a] - LINES[b]);
    const speed = parseInt(p.getStatsForNerds().bandwidth_kbps) || 0;
    const fits = there.filter(q => speed >= (NEEDS[q] || 0));
    const best = fits.find(q => LINES[q] >= need) || fits[fits.length - 1];
    // Back in the window a film made for the full screen is work for nothing.
    const enough = there.find(q => LINES[q] >= need);
    if (given && enough && LINES[enough] < LINES[given]) {
      given = LINES[enough] < 720 ? '' : enough;
      p.setPlaybackQualityRange(given || 'auto', given || 'auto');
      return;
    }
    if (!best || LINES[best] < 720 || LINES[best] <= (LINES[given] || 0) || v.videoHeight >= LINES[best]) return;
    given = best;
    p.setPlaybackQualityRange(best, best);
  };
  const stalls = e => {
    if (!given || gaveUp || e.target.tagName !== 'VIDEO') return;
    clearTimeout(stall);
    const v = e.target;
    stall = setTimeout(() => {
      if (v.paused || v.readyState > 2) return;
      gaveUp = true;
      given = '';
      document.querySelector('#movie_player')?.setPlaybackQualityRange?.('auto', 'auto');
    }, 4000);
  };
  document.addEventListener('waiting', stalls, true);
  document.addEventListener('playing', () => { clearTimeout(stall); setTimeout(look, 1500); }, true);
  document.addEventListener('fullscreenchange', () => setTimeout(look, 500), true);
  setInterval(() => { if (!document.hidden) look(); }, 5000);
})();
