// Runs at the start of every page, with Dark Reader's library waiting in `plateletDark`: the build
// puts it there. Setting the library up takes tens of megabytes, so only light pages do. Covers the first paint in dark,
// then lets Dark Reader loose only if the page turns out to be light by itself. Starting it on
// pages with a dark style of their own costs time and can upset their scripts.
(() => {
    if (typeof plateletDark === "undefined" || !(document.documentElement instanceof HTMLElement)) return;
    const theme = { brightness: 100, contrast: 95, darkSchemeBackgroundColor: "#1a1110", darkSchemeTextColor: "#f1dfdc" };
    const darken = () => {
        if (typeof DarkReader === "undefined") { plateletDark(); DarkReader.setFetchMethod(window.fetch); }
        if (!DarkReader.isEnabled()) DarkReader.enable(theme);
    };

    const cover = document.createElement("style");
    cover.textContent = "html, body { background: #1a1110 !important; color: #f1dfdc !important; }";
    document.documentElement.append(cover);

    const luminance = color => {
        const m = color.match(/[\d.]+/g);
        if (!m || (m.length > 3 && +m[3] < 0.5)) return null;
        return (0.2126 * m[0] + 0.7152 * m[1] + 0.0722 * m[2]) / 255;
    };
    const isDark = () => {
        const back = [document.body, document.documentElement].map(e => luminance(getComputedStyle(e).backgroundColor)).find(l => l !== null);
        if (back !== undefined) return back < 0.35;
        // No colour of its own: light, unless the page asks for the system's dark one.
        return getComputedStyle(document.documentElement).colorScheme.includes("dark") || luminance(getComputedStyle(document.body).color) > 0.7;
    };
    const decide = () => {
        cover.remove();
        if (document.body && !isDark()) darken();
    };
    if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", decide); else decide();
    // Some pages only put on their colours once their scripts have run.
    window.addEventListener("load", () => setTimeout(() => {
        if (document.body && !isDark()) darken();
    }, 800));
})();
