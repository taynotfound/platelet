// Runs at the start of every page, with Dark Reader's library waiting in `plateletDark`: the build
// puts it there. Setting the library up takes tens of megabytes, so only light pages do. Covers the first paint in dark,
// then lets Dark Reader loose only if the page turns out to be light by itself. Starting it on
// pages with a dark style of their own costs time and can upset their scripts.
(() => {
    if (typeof plateletDark === "undefined" || !(document.documentElement instanceof HTMLElement)) return;
    // Black writing in pictures, which only turning over makes readable.
    const wiki = /(^|\.)(wikipedia|wiktionary|wikimedia|wikidata|wikibooks|wikiquote|wikisource|wikivoyage|wikiversity|wikinews|mediawiki)\.org$/;
    const fixes = { url: ["*"], invert: wiki.test(location.hostname) ? [".mw-logo-wordmark", ".mw-logo-tagline", ".mwe-math-fallback-image-inline", ".mwe-math-fallback-image-display"] : [],
        css: "", ignoreInlineStyle: [], ignoreImageAnalysis: [], disableStyleSheetsProxy: false, disableCustomElementRegistryProxy: false, ignoreCSSUrl: [] };
    const theme = { brightness: 100, contrast: 95, darkSchemeBackgroundColor: "#1a1110", darkSchemeTextColor: "#f1dfdc" };

    // Sites with dark colours of their own that wait for a mark on the page. Theirs cost nothing, while Dark Reader
    // copies every style sheet, which on such large pages takes seconds and hundreds of megabytes.
    const html = document.documentElement, at = location.hostname;
    const own = /(^|\.)youtube(-nocookie|kids)?\.com$/.test(at) ? () => { if (!html.hasAttribute("dark")) html.setAttribute("dark", ""); }
        : wiki.test(at) ? () => {
            if (html.classList.contains("skin-theme-clientpref-day")) html.classList.replace("skin-theme-clientpref-day", "skin-theme-clientpref-night");
            if (html.classList.contains("skin-theme-clientpref-os")) html.classList.replace("skin-theme-clientpref-os", "skin-theme-clientpref-night");
        } : null;
    if (own) {
        own();
        // Their scripts set the mark anew once they know what the visitor chose.
        new MutationObserver(own).observe(html, { attributes: true, attributeFilter: ["dark", "class"] });
    }

    // What Dark Reader watches the page with. A page that changes all the time would be held up by it at every
    // change, so it hears of them together, after the next picture and ten times a second at most. New style
    // sheets cannot wait: the page would be seen light for a moment.
    const sheets = "style, link";
    const urgent = records => records.some(r => r.target.localName === "style" ||
        [...r.addedNodes].some(n => n.nodeType === 1 && (n.matches(sheets) || (n.firstElementChild && n.querySelector(sheets)))));
    class Later extends MutationObserver {
        #held = []; #due = false; #ran = 0; #run;
        constructor(heard) {
            super(records => {
                for (const r of records) this.#held.push(r);
                if (urgent(records)) this.#run(); else this.#wait();
            });
            this.#run = () => {
                const records = this.#held;
                this.#held = [];
                this.#ran = performance.now();
                if (records.length) heard(records, this);
            };
        }
        #wait() {
            if (this.#due) return;
            this.#due = true;
            let done = false;
            const go = () => { if (done) return; done = true; this.#due = false; this.#run(); };
            const rest = Math.max(0, 100 - (performance.now() - this.#ran));
            requestAnimationFrame(() => setTimeout(go, rest));
            setTimeout(go, 300); // pages that are not seen draw no pictures
        }
        disconnect() { this.#held = []; super.disconnect(); }
        takeRecords() { const held = this.#held; this.#held = []; return held.concat(super.takeRecords()); }
    }

    // Many pages carry frames that nobody sees. One is made dark when it gets a size.
    const seen = () => self === top || (innerWidth > 4 && innerHeight > 4);
    const darken = () => {
        if (!seen()) { addEventListener("resize", darken, { once: true }); return; }
        if (typeof DarkReader === "undefined") { plateletDark(Later); DarkReader.setFetchMethod(window.fetch); }
        if (!DarkReader.isEnabled()) DarkReader.enable(theme, fixes);
    };

    // It lies over the page's own background as a picture, so that this can be read while the cover is still
    // there: taking the cover away first would make WebKit style the whole page once more. The sheet on top
    // hides light parts that lie on that background.
    const cover = document.createElement("style");
    cover.className = "darkreader"; // Dark Reader leaves its own styles alone
    cover.textContent = "html, body { background-image: linear-gradient(#1a1110, #1a1110) !important; color: #f1dfdc !important; }" +
        "html::after { content: \"\" !important; position: fixed !important; inset: 0 !important; z-index: 2147483647 !important; background: #1a1110 !important; pointer-events: none !important; }";
    document.documentElement.append(cover);

    const luminance = color => {
        const m = color.match(/[\d.]+/g);
        if (!m || (m.length > 3 && +m[3] < 0.5)) return null;
        return (0.2126 * m[0] + 0.7152 * m[1] + 0.0722 * m[2]) / 255;
    };
    const isDark = () => {
        const back = [document.body, document.documentElement].map(e => luminance(getComputedStyle(e).backgroundColor)).find(l => l !== null);
        if (back !== undefined) return back < 0.35;
        cover.remove(); // its text colour would be read
        // No colour of its own: light, unless the page asks for the system's dark one.
        return getComputedStyle(document.documentElement).colorScheme.includes("dark") || luminance(getComputedStyle(document.body).color) > 0.7;
    };
    let decided = false;
    const decide = () => {
        if (decided) return;
        decided = true;
        if (document.body && !isDark()) darken();
        cover.remove();
    };
    if (document.readyState === "loading") {
        document.addEventListener("DOMContentLoaded", decide);
        // A long page need not be hidden until all of it is there. Its style sheets are in by the first picture:
        // if it has a dark colour then, it can be seen at once. A light one gets a moment to change its mind.
        // Asking for a frame has WebKit put the whole page together, so this must come to an end: a frame that was
        // made empty is never told that it is loaded, and nobody sees one without a size.
        const until = performance.now() + 2000;
        const look = () => {
            if (decided) return;
            if (document.readyState !== "loading") { decide(); return; }
            if (!seen()) { addEventListener("resize", look, { once: true }); return; }
            const back = document.body && [document.body, document.documentElement].map(e => luminance(getComputedStyle(e).backgroundColor)).find(l => l !== null);
            if (back == null) { if (performance.now() < until) requestAnimationFrame(look); else setTimeout(look, 250); return; }
            if (back < 0.35) decide(); else setTimeout(decide, 400);
        };
        requestAnimationFrame(look);
    } else decide();
    // Some pages only put on their colours once their scripts have run.
    window.addEventListener("load", () => setTimeout(() => {
        if (document.body && !isDark()) darken();
    }, 800));
})();
