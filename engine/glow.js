// YouTube's dark theme lays a glow around the film: two small canvases that fade into each other without end. The
// fade has the whole page put together sixty times a second, for something hardly anyone sees. The glow stays and
// still follows the film, it only changes at once. It runs in the page's own world, as it answers for `animate`.
(() => {
  const animate = Element.prototype.animate;
  Element.prototype.animate = function (frames, how) {
    const glow = this instanceof HTMLCanvasElement && this.closest('#cinematics');
    return animate.call(this, frames, glow ? { ...(typeof how === 'object' ? how : {}), duration: 0, delay: 0, fill: 'forwards' } : how);
  };
})();
