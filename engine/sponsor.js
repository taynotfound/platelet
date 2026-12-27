// Skips sponsored parts of YouTube videos, using the crowd-made data of SponsorBlock
// (https://sponsor.ajay.app, CC BY-NC-SA 4.0). Only the first four digits of the video id's hash
// are sent, so the server does not learn which video is playing.
(() => {
    const API = "https://sponsor.ajay.app/api/skipSegments/";
    const CATEGORIES = ["sponsor", "selfpromo", "interaction"];
    const NAMES = { sponsor: "sponsor", selfpromo: "self-promotion", interaction: "reminder" };
    let current = null;
    let segments = [];
    // Parts the viewer went back into on purpose are left alone.
    let allowed = new Set();

    const videoId = () => {
        const u = new URL(location.href);
        if (u.pathname === "/watch") return u.searchParams.get("v");
        const m = u.pathname.match(/^\/(?:embed|live)\/([\w-]{11})/);
        return m ? m[1] : null;
    };

    const load = async id => {
        const bytes = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(id));
        const hash = [...new Uint8Array(bytes)].map(b => b.toString(16).padStart(2, "0")).join("");
        const reply = await fetch(`${API}${hash.slice(0, 4)}?categories=${encodeURIComponent(JSON.stringify(CATEGORIES))}`, { credentials: "omit" });
        if (!reply.ok) return [];
        const mine = (await reply.json()).find(v => v.videoID === id);
        return (mine ? mine.segments : []).filter(s => s.actionType === "skip" && s.segment[1] - s.segment[0] > 0.5);
    };

    const note = (video, segment) => {
        const host = video.closest(".html5-video-player") || document.body;
        const button = document.createElement("button");
        button.textContent = `Skipped ${NAMES[segment.category] || "part"} · Undo`;
        button.style.cssText = "position:absolute;right:16px;bottom:72px;z-index:9999;padding:10px 20px;border:0;border-radius:20px;background:#ffdad5;color:#3b0906;font:500 14px sans-serif;cursor:pointer";
        button.onclick = event => {
            event.stopPropagation();
            allowed.add(segment.UUID);
            video.currentTime = segment.segment[0];
            button.remove();
        };
        host.append(button);
        setTimeout(() => button.remove(), 5000);
    };

    const check = event => {
        const video = event.target;
        // Ads play in the same element, on a clock of their own.
        if (!(video instanceof HTMLVideoElement) || video.closest(".ad-showing")) return;
        const at = video.currentTime;
        for (const s of segments) {
            if (at >= s.segment[0] && at < s.segment[1] - 0.3 && !allowed.has(s.UUID)) {
                // Sent to its very end, a film starts over in WebKit and the next one never comes.
                video.currentTime = Math.min(s.segment[1], video.duration - 0.001 || s.segment[1]);
                note(video, s);
                return;
            }
        }
    };

    const refresh = () => {
        const id = videoId();
        if (id === current) return;
        current = id;
        segments = [];
        allowed = new Set();
        if (id) load(id).then(found => { if (id === current) segments = found; }, () => {});
    };

    document.addEventListener("timeupdate", check, true);
    document.addEventListener("yt-navigate-finish", refresh);
    // Moves within the site do not always announce themselves.
    document.addEventListener("loadedmetadata", refresh, true);
    refresh();
})();
