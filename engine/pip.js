// Picture-in-picture, our half: in a world of its own in every frame. It makes one video fill the
// view and tells the engine, which shows the view in the small window. The page cannot call this.
(() => {
  const post = text => window.webkit && webkit.messageHandlers.pip && webkit.messageHandlers.pip.postMessage(text);
  let video = null, held = [], watcher = null;
  const frames = () => {
    const out = [];
    for (let i = 0; i < window.length; i++) out.push(window[i]);
    return out;
  };
  const down = what => { for (const f of frames()) f.postMessage({ plateletPip: what }, '*'); };
  const all = (root, out) => {
    for (const e of root.querySelectorAll('*')) {
      if (e.localName === 'video') out.push(e);
      if (e.shadowRoot) all(e.shadowRoot, out);
    }
    return out;
  };
  // The video the reader most likely means: one that plays, and of those the largest.
  const pick = () => {
    let best = null, most = 0;
    for (const v of all(document, [])) {
      if (!v.videoWidth) continue;
      const r = v.getBoundingClientRect();
      const score = (1 + r.width * r.height) * (v.paused ? 1 : 100);
      if (score > most) { best = v; most = score; }
    }
    return best;
  };
  // Into the top layer, above whatever the page has, without moving it in the document.
  const lift = e => {
    const was = { e, style: e.getAttribute('style'), popover: e.getAttribute('popover'), controls: e.controls };
    e.setAttribute('data-platelet-pip', '');
    if (e.localName === 'video') e.controls = false;
    try { e.setAttribute('popover', 'manual'); e.showPopover(); } catch (x) {}
    held.push(was);
  };
  const lower = () => {
    for (const { e, style, popover, controls } of held.splice(0)) {
      try { e.hidePopover(); } catch (x) {}
      if (popover === null) e.removeAttribute('popover'); else e.setAttribute('popover', popover);
      e.removeAttribute('data-platelet-pip');
      if (e.localName === 'video') e.controls = controls;
      if (style === null) e.removeAttribute('style'); else e.setAttribute('style', style);
    }
  };
  // WebKitGTK can stop a video for good when its box is taken out of the page's flow. A seek starts it
  // again (to the very same spot does nothing), so look shortly afterwards whether it still moves.
  const nudge = v => setTimeout(() => {
    if (!v.isConnected) return;
    // A paused one shows no picture at all until it is sought.
    if (v.paused) { v.currentTime += 0.001; return; }
    const at = v.currentTime;
    setTimeout(() => { if (!v.paused && v.currentTime === at) v.currentTime = at + 0.001; }, 250);
  }, 300);
  const played = () => { post('play ' + (video.paused ? 0 : 1)); nudge(video); };
  const sized = () => post('size ' + video.videoWidth + ' ' + video.videoHeight);
  const watched = [['play', played], ['pause', played], ['resize', sized]];
  const enter = v => {
    if (video === v) return true;
    if (video) stop(false);
    if (!v.videoWidth || !v.isConnected) return false;
    if (document.fullscreenElement) document.exitFullscreen();
    video = v;
    lift(v);
    nudge(v);
    for (const [name, f] of watched) v.addEventListener(name, f);
    watcher = new MutationObserver(() => { if (video && !video.isConnected) { stop(false); post('close'); } });
    watcher.observe(v.getRootNode(), { childList: true, subtree: true });
    if (parent !== window) parent.postMessage({ plateletPip: 'hold' }, '*');
    post('open ' + v.videoWidth + ' ' + v.videoHeight + ' ' + (v.paused ? 0 : 1));
    v.dispatchEvent(new Event('platelet-pip-in', { bubbles: true, composed: true }));
    return true;
  };
  const stop = pause => {
    const v = video;
    if (v) {
      video = null;
      for (const [name, f] of watched) v.removeEventListener(name, f);
      watcher.disconnect();
      if (pause) v.pause();
      v.dispatchEvent(new Event('platelet-pip-out', { bubbles: true, composed: true }));
    }
    lower();
    if (v) nudge(v);
    down(pause ? 'stop-pause' : 'stop');
  };
  const toggle = () => {
    if (!video) return down('toggle');
    if (video.paused) video.play(); else video.pause();
  };
  const seek = by => {
    if (!video) return down('seek' + (by < 0 ? '-back' : '-on'));
    video.currentTime += by;
  };
  const start = () => {
    if (video) stop(false);
    const v = pick();
    if (v) enter(v); else down('start');
  };
  addEventListener('message', e => {
    const what = e.data && e.data.plateletPip;
    if (typeof what !== 'string') return;
    if (what === 'hold') {
      // A video in a frame: the frame fills this view as well.
      for (const f of document.querySelectorAll('iframe')) if (f.contentWindow === e.source) {
        lift(f);
        if (parent !== window) parent.postMessage({ plateletPip: 'hold' }, '*');
      }
      return;
    }
    if (parent === window || e.source !== parent) return;
    if (what === 'start') start();
    else if (what === 'stop' || what === 'stop-pause') stop(what === 'stop-pause');
    else if (what === 'toggle') toggle();
    else if (what === 'seek-back') seek(-5);
    else if (what === 'seek-on') seek(5);
  }, true);
  // The page's own button, by way of the script in its world. The engine checks the click as well.
  addEventListener('platelet-pip-ask', e => {
    const v = e.composedPath()[0];
    if (!(v instanceof HTMLVideoElement) || !navigator.userActivation.isActive || !enter(v))
      v.dispatchEvent(new Event('platelet-pip-no', { bubbles: true, composed: true }));
  }, true);
  addEventListener('platelet-pip-leave', () => { if (video) { stop(false); post('close'); } }, true);
  addEventListener('loadedmetadata', e => { if (e.target instanceof HTMLVideoElement && e.target.videoWidth) post('video'); }, true);
  addEventListener('pagehide', () => { if (video) { stop(false); post('close'); } });
  globalThis.plateletPip = { start, stop, toggle, seek };
})();
