// YouTube's own ads come from the same servers as its videos, so no address gives them away. They are
// announced in the answer that describes a video, and are taken out there before the player reads it.
// Runs in the page's own world, at the very start.
(() => {
    const NAMES = ['adPlacements', 'adSlots', 'playerAds', 'adBreakHeartbeatParams'];
    const cut = o => {
        if (!o || typeof o !== 'object') return o;
        for (const k of NAMES) if (k in o) delete o[k];
        if (o.playerResponse) cut(o.playerResponse);
        // The notice that ad blockers are not allowed can come along with a video.
        const notes = o.auxiliaryUi?.messageRenderers;
        if (notes) for (const k in notes) if (/enforcement/i.test(k)) delete notes[k];
        // Ads between Shorts.
        if (Array.isArray(o.entries)) o.entries = o.entries.filter(e => !e?.command?.reelWatchEndpoint?.adClientParams?.isAd);
        return o;
    };
    for (const name of ['ytInitialPlayerResponse', 'ytInitialReelWatchSequenceResponse']) {
        let value;
        Object.defineProperty(window, name, { configurable: true, enumerable: true, get: () => value, set: v => { value = cut(v); } });
    }
    // The player asks an advertiser for a tiny script, only to see whether that is blocked. The block lists do block it.
    // It would set this one number. The player gets the number and hears that the script came; the advertiser hears nothing.
    window.google_ad_status = 1;
    addEventListener('error', e => {
        const s = e.target;
        if (s?.localName !== 'script' || !/^https:\/\/static\.doubleclick\.net\/instream\/ad_status\.js/.test(s.src)) return;
        e.stopImmediatePropagation();
        s.dispatchEvent(new Event('load'));
    }, true);
    // If the notice comes all the same, it stops the video. It is taken away, and the video goes on.
    const NOTICE = 'ytd-enforcement-message-view-model';
    const clear = film => {
        const notice = document.querySelector(NOTICE);
        if (!notice) return;
        (notice.closest('tp-yt-paper-dialog') || notice).remove();
        for (const b of document.querySelectorAll('tp-yt-iron-overlay-backdrop')) b.remove();
        film.play()?.catch?.(() => {});
    };
    // The notice may be there a moment before the video stops, or a moment after.
    addEventListener('pause', e => { const f = e.target; if (f?.localName === 'video') { clear(f); setTimeout(clear, 600, f); } }, true);
    // A proxy still looks like the browser's own function to those who ask.
    JSON.parse = new Proxy(JSON.parse, { apply: (f, self, args) => cut(Reflect.apply(f, self, args)) });
    Response.prototype.json = new Proxy(Response.prototype.json, { apply: (f, self, args) => Reflect.apply(f, self, args).then(cut) });
})();
