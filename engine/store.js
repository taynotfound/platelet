// A banner on the Firefox and Chrome extension stores, whose own buttons do nothing in Platelet.
// It lives in a closed shadow tree, and only a real click counts, so the page cannot press it.
(() => {
    if (top !== window) return;
    const say = (what) => webkit.messageHandlers.store.postMessage(what);
    // The extension this page is about: its name on Mozilla's site, or its id in Chrome's.
    const here = () => {
        const p = location.pathname;
        const m = location.host === "addons.mozilla.org" ? p.match(/\/addon\/([\w@.{}+-]+)/) : p.match(/\/detail\/(?:[^/]+\/)?([a-p]{32})(?:\/|$)/);
        return m ? m[1] : "";
    };
    const box = document.createElement("div");
    box.style.cssText = "all: initial; position: fixed; left: 0; right: 0; bottom: 0; z-index: 2147483647; display: block;";
    const root = box.attachShadow({ mode: "closed" });
    // A sheet made here is not held back by what the page allows for its own styles.
    const sheet = new CSSStyleSheet();
    sheet.replaceSync(`
        div { display: flex; align-items: center; gap: 16px; margin: 0 auto 20px; width: min(760px, calc(100vw - 40px)); box-sizing: border-box; padding: 16px 16px 16px 24px;
            border-radius: 28px; background: #8c1d18; color: #ffdad6; font: 15px/1.4 system-ui, sans-serif; box-shadow: 0 6px 24px #0006; }
        p { margin: 0; flex: 1; } b { display: block; font-size: 17px; color: #fff; }
        button { all: unset; cursor: pointer; padding: 12px 20px; border-radius: 99px; font-weight: 600; background: #ffb4ac; color: #561e1a; white-space: nowrap; }
        button:hover { background: #ffc7c1; } button:focus-visible { outline: 2px solid #fff; outline-offset: 2px; }
        #x { padding: 8px 12px; background: none; color: #ffdad6; } #x:hover { background: #ffffff22; }
    `);
    root.adoptedStyleSheets = [sheet];
    root.innerHTML = `<div role="region" aria-label="Platelet"><p><b></b><span></span></p><button id="go"></button><button id="x" aria-label="Close">✕</button></div>`;
    const part = (s) => root.querySelector(s);
    let seen = null, shut = false;
    part("#go").addEventListener("click", (e) => { if (e.isTrusted) say(here()); });
    part("#x").addEventListener("click", (e) => { if (e.isTrusted) { shut = true; box.remove(); } });
    const show = () => {
        if (shut || !document.body) return;
        // Both stores swap pages without loading, and may throw out what they did not put there.
        if (!box.isConnected) document.documentElement.append(box);
        if (seen === location.href) return;
        seen = location.href;
        const one = here();
        part("b").textContent = one ? "You are using Platelet" : "Platelet has its own store";
        part("span").textContent = one ? "The button on this page will not work. Add the extension here, and see first whether it runs." : "It lists the extensions that were checked to work here.";
        part("#go").textContent = one ? "Add to Platelet" : "Open Platelet's store";
    };
    document.addEventListener("DOMContentLoaded", show);
    setInterval(show, 800);
    show();
})();
