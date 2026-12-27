// A calmer YouTube. The engine sets `plateletTube` first, to the parts the reader chose: "shorts",
// "promos" and "ends" are hidden when named, and "autoplay" lets the next video start by itself.
(() => {
    const on = new Set((globalThis.plateletTube ?? "shorts promos ends").split(" "));
    const HIDE = {
      shorts: [
        "ytd-reel-shelf-renderer", "ytd-rich-shelf-renderer[is-shorts]", "ytd-rich-section-renderer:has([is-shorts])",
        "grid-shelf-view-model:has(a[href^='/shorts/'])", "ytd-rich-item-renderer:has(a[href^='/shorts/'])",
        "ytd-video-renderer:has(a[href^='/shorts/'])", "ytd-guide-entry-renderer:has(a[title='Shorts'])",
        "ytd-mini-guide-entry-renderer[aria-label='Shorts']", "yt-chip-cloud-chip-renderer:has([title='Shorts'])",
      ],
      promos: [
        "ytd-ad-slot-renderer", "ytd-rich-item-renderer:has(ytd-ad-slot-renderer)", "#masthead-ad", "#player-ads",
        "ytd-merch-shelf-renderer", "ytd-statement-banner-renderer", "ytd-banner-promo-renderer", "yt-mealbar-promo-renderer",
      ],
      // Cards laid over the last seconds
      ends: [".ytp-ce-element"],
    };
    const style = document.createElement("style");
    // One rule each: a selector the engine does not know would take the others down with it.
    style.textContent = Object.keys(HIDE).filter(k => on.has(k)).flatMap(k => HIDE[k]).map(s => `${s} { display: none !important; }`).join("\n");
    const dress = () => { const at = document.head || document.documentElement; if (at && !style.isConnected) at.append(style); return !!at; };
    if (!dress()) new MutationObserver((_, o) => { if (dress()) o.disconnect(); }).observe(document, { childList: true });

    // A Short is an ordinary video, and the ordinary player can do more with it.
    const straighten = () => {
        if (!on.has("shorts")) return;
        const m = location.pathname.match(/^\/shorts\/([\w-]{11})/);
        if (m) location.replace(`/watch?v=${m[1]}`);
    };
    straighten();

    // YouTube sets its own switch up late, sometimes after the video has started, so for a few seconds
    // of playing it is put right again. A click by the reader ends that at once: they mean it.
    let until = 0, again = 0;
    const calm = () => {
        const toggle = document.querySelector(".ytp-autonav-toggle-button");
        if (!toggle || !toggle.offsetParent) return;
        until ||= Date.now() + 6000;
        if (Date.now() > until) return;
        // It answers a click late at times. A second click before that would undo the first.
        if (Date.now() < again || (toggle.getAttribute("aria-checked") === "true") === on.has("autoplay")) return;
        again = Date.now() + 1500;
        toggle.click();
    };
    document.addEventListener("click", (e) => { if (e.isTrusted && e.target.closest?.(".ytp-autonav-toggle-button, [data-tooltip-target-id='ytp-autonav-toggle-button']")) until = 1; }, true);
    document.addEventListener("yt-navigate-finish", () => { dress(); straighten(); });
    document.addEventListener("playing", calm, true);
    document.addEventListener("timeupdate", calm, true);
})();
