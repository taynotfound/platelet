// What the browser cannot see of a sideways swipe: whether the page, or a box under the pointer, has
// somewhere to scroll that way, or takes the swipe itself. Asked once, as the fingers start.
(() => {
  const handler = window.webkit && webkit.messageHandlers && webkit.messageHandlers.swipe;
  const answer = busy => {
    if (handler) handler.postMessage(busy ? '0' : '1');
    else globalThis.plateletSwipe = { at: Date.now(), busy };
  };
  const rooted = e => e === document.scrollingElement;
  // Whether `e` or a box around it can still move that way, or has said that swipes end with it.
  const holds = (path, way) => path.some(e => {
    if (!(e instanceof Element)) return false;
    const style = getComputedStyle(e);
    if (style.overscrollBehaviorX !== 'auto') return true;
    if (e.scrollWidth <= e.clientWidth + 1) return false;
    const scrolls = rooted(e) ? style.overflowX !== 'hidden' && getComputedStyle(document.body || e).overflowX !== 'hidden'
      : /auto|scroll/.test(style.overflowX);
    if (!scrolls) return false;
    return way < 0 ? e.scrollLeft > 0 : e.scrollLeft + e.clientWidth < e.scrollWidth - 1;
  });
  const up = e => { const out = []; while (e) { out.push(e); e = e.parentElement || (e.getRootNode && e.getRootNode().host); } return out; };
  // A frame with nothing to scroll asks the page around it.
  const settle = (busy, way) => {
    if (busy || parent === window) answer(busy);
    else parent.postMessage({ plateletSwipe: way }, '*');
  };
  let last = 0, asked = false;
  addEventListener('wheel', e => {
    if (!e.isTrusted) return;
    const now = performance.now();
    if (now - last > 250) asked = false;
    last = now;
    if (asked || Math.abs(e.deltaX) <= Math.abs(e.deltaY) * 1.5) return;
    asked = true;
    const way = e.deltaX < 0 ? -1 : 1;
    const busy = holds(e.composedPath(), way);
    // The page's own listeners run after this one.
    setTimeout(() => settle(busy || e.defaultPrevented, way), 0);
  }, { capture: true, passive: true });
  addEventListener('message', m => {
    const way = m.data && m.data.plateletSwipe;
    if (way !== -1 && way !== 1) return;
    for (const f of document.querySelectorAll('iframe')) if (f.contentWindow === m.source) settle(holds(up(f), way), way);
  });
})();
