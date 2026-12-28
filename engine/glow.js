// What YouTube has WebKit do for every picture of a film though hardly anyone sees it. It runs in the page's own
// world, as it answers for `animate`.
(() => {
  // The glow around the film in the dark theme is two small canvases that fade into each other without end, and the
  // whole page is put together sixty times a second for it. The glow stays and follows the film, but changes at once.
  const animate = Element.prototype.animate;
  Element.prototype.animate = function (frames, how) {
    const glow = this instanceof HTMLCanvasElement && this.closest('#cinematics');
    return animate.call(this, frames, glow ? { ...(typeof how === 'object' ? how : {}), duration: 0, delay: 0, fill: 'forwards' } : how);
  };
  // Hundreds of unseen shapes that wait for a touch, each with a layer of its own, and a blurred shine on each button
  // that is blurred anew every time.
  const style = document.createElement('style');
  style.textContent = '[class*="ytSpecTouchFeedbackShape"], yt-interaction .stroke, yt-interaction .fill { will-change: auto !important; }\n' +
    '[class*="contribYtLightShapeStaticWash"] { display: none !important; }';
  document.documentElement?.append(style);
})();
