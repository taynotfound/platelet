// YouTube's own ads come from the same servers as its videos, so no address gives them away. They are
// announced in the answer that describes a video, and are taken out there before the player reads it.
// Runs in the page's own world, at the very start.
(() => {
    const NAMES = ['adPlacements', 'adSlots', 'playerAds', 'adBreakHeartbeatParams'];
    // Films by their id: whose last answer had ads, which were asked for anew because of that and when, and which
    // YouTube only gives in the usual way.
    const stale = new Set(), renewed = new Map(), usual = new Set();
    const cut = o => {
        if (!o || typeof o !== 'object') return o;
        const id = o.videoDetails?.videoId;
        if (id && o.streamingData) {
            const ads = o.adPlacements?.length || o.adSlots?.length || o.playerAds?.length;
            if (ads && !usual.has(id) && !(Date.now() - renewed.get(id) < 60000)) stale.add(id); else stale.delete(id);
        }
        for (const k of NAMES) if (k in o) delete o[k];
        if (o.playerResponse) cut(o.playerResponse);
        // The notice that ad blockers are not allowed can come along with a video.
        const notes = o.auxiliaryUi?.messageRenderers;
        if (notes) for (const k in notes) if (/enforcement/i.test(k)) delete notes[k];
        // Ads between Shorts.
        if (Array.isArray(o.entries)) o.entries = o.entries.filter(e => !e?.command?.reelWatchEndpoint?.adClientParams?.isAd);
        return o;
    };
    // Cutting ads out of an answer is only the second best: the server knows that it sent them, and may hold the film
    // back when they never play ("Something went wrong", sound without a picture). So the page asks for films in the
    // way that gets an answer without ads. Some answers are not asked for like that, such as the one
    // that comes with the page itself. If one had ads, the player gets the film anew, once, when it starts. Films that YouTube refuses to give this way
    // are asked for as usual.
    const PLAIN = 'eAFgAQ';
    const plain = o => typeof o?.videoId === 'string' && o.playbackContext?.contentPlaybackContext && !o.params && !usual.has(o.videoId)
        ? { ...o, params: PLAIN } : o;
    JSON.stringify = new Proxy(JSON.stringify, { apply: (f, self, args) => {
        const o = args[0];
        // By itself, or together with what stands around the next film.
        if (o?.context?.client) {
            const inner = plain(o.playerRequest), whole = inner === o.playerRequest ? plain(o) : { ...o, playerRequest: inner };
            if (whole !== o) args = [whole, ...args.slice(1)];
        }
        return Reflect.apply(f, self, args);
    } });
    const anew = (p, id, at) => {
        const n = p.getPlaylist?.()?.length ? p.getPlaylistIndex?.() : -1;
        if (n >= 0) p.playVideoAt(n); else p.loadVideoById(id, at);
    };
    const refused = () => {
        const p = document.querySelector('#movie_player'), id = p?.getVideoData?.()?.video_id;
        if (!id || usual.has(id) || !p.querySelector('.ytp-error')) return;
        usual.add(id);
        anew(p, id, Math.floor(p.getCurrentTime?.() || 0));
    };
    addEventListener('DOMContentLoaded', () => new MutationObserver(ms => {
        if (ms.some(m => [...m.addedNodes].some(n => n.classList?.contains('ytp-error')))) setTimeout(refused, 300);
    }).observe(document.documentElement, { childList: true, subtree: true }));
    addEventListener('play', e => {
        const p = e.target.closest?.('#movie_player'), id = p?.getVideoData?.()?.video_id;
        if (!id || !p.loadVideoById || !stale.delete(id)) return;
        renewed.set(id, Date.now());
        anew(p, id, Math.floor(p.getCurrentTime?.() || 0));
    }, true);
    for (const name of ['ytInitialPlayerResponse', 'ytInitialReelWatchSequenceResponse']) {
        let value;
        Object.defineProperty(window, name, { configurable: true, enumerable: true, get: () => value,
            set: v => { value = cut(v); } });
    }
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
