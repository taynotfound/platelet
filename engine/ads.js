// YouTube's own ads come from the same servers as its videos, so no address gives them away. They are
// announced in the answer that describes a video, and are taken out there before the player reads it.
// Runs in the page's own world, at the very start.
(() => {
    const NAMES = ['adPlacements', 'adSlots', 'playerAds', 'adBreakHeartbeatParams'];
    const cut = o => {
        if (!o || typeof o !== 'object') return o;
        for (const k of NAMES) if (k in o) delete o[k];
        if (o.playerResponse) cut(o.playerResponse);
        // Ads between Shorts.
        if (Array.isArray(o.entries)) o.entries = o.entries.filter(e => !e?.command?.reelWatchEndpoint?.adClientParams?.isAd);
        return o;
    };
    for (const name of ['ytInitialPlayerResponse', 'ytInitialReelWatchSequenceResponse']) {
        let value;
        Object.defineProperty(window, name, { configurable: true, enumerable: true, get: () => value, set: v => { value = cut(v); } });
    }
    // A proxy still looks like the browser's own function to those who ask.
    JSON.parse = new Proxy(JSON.parse, { apply: (f, self, args) => cut(Reflect.apply(f, self, args)) });
    Response.prototype.json = new Proxy(Response.prototype.json, { apply: (f, self, args) => Reflect.apply(f, self, args).then(cut) });
})();
