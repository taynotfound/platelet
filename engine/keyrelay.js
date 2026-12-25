// Carries passkey requests from the page to the engine and answers back. It runs in our own world, in every
// frame, where pages can reach neither it nor the engine's ear, so that what it says about its own frame
// holds. A frame that asks also has the pages around it vouch for it, one after the other up to the top: each
// one's relay says whose frame it holds and what it hands on to it. The engine puts that together.
(() => {
    const ear = webkit.messageHandlers.passkey, inner = parent !== window;
    // Pages can change the address they show later on; headers belong to the one they came from.
    const page = location.href;
    const number = () => crypto.getRandomValues(new Uint32Array(4)).join("-");
    const post = o => ear.postMessage(JSON.stringify(o));
    let frame;
    // The port makes our messages easy to tell from the page's own, which are then not even unpacked.
    const climb = (chain, up) => parent.postMessage({ plateletChain: chain, up }, "*", [new MessageChannel().port1]);

    document.addEventListener("platelet-passkey", e => {
        if (typeof e.detail !== "string" || e.detail.length > 60000) return;
        frame ??= number();
        const chain = inner ? number() : "";
        post({ frame, chain, page, deep: location.ancestorOrigins.length, origin: window.origin, secure: isSecureContext, touched: !!navigator.userActivation?.isActive, ask: e.detail })
            .then(text => document.dispatchEvent(new CustomEvent("platelet-passkey-done", { detail: text })), () => {});
        if (inner) climb(chain, 0);
        if (!watched && JSON.parse(e.detail).quiet) watch();
    });

    // Once a page wants passkeys offered beside its name field, the engine hears when the reader goes there.
    let watched = false, there = false;
    const look = () => {
        let e = document.activeElement;
        while (e?.shadowRoot?.activeElement) e = e.shadowRoot.activeElement;
        const now = e instanceof HTMLInputElement && /(^|\s)webauthn(\s|$)/i.test(e.getAttribute("autocomplete") || "");
        if (now || there) post({ frame, field: now, touched: !!navigator.userActivation?.isActive });
        there = now;
    };
    const watch = () => {
        watched = true;
        // A click on the field that has the reader's cursor already counts too. When the window loses the
        // cursor nothing is said, so that a click on the browser's own card does not take the card away.
        addEventListener("focusin", look, true);
        // The engine for calls draws into a window that never has the cursor, so there no such event comes at all.
        addEventListener("click", look, true);
        addEventListener("keyup", e => { if (e.key === "Tab") look(); }, true);
        look();
    };

    const holder = (root, from) => {
        for (const f of root.querySelectorAll("iframe, frame, object, embed")) if (f.contentWindow === from) return f;
        for (const e of root.querySelectorAll("*")) { const f = e.shadowRoot && holder(e.shadowRoot, from); if (f) return f; }
        return null;
    };
    const given = f => {
        const at = f.hasAttribute("srcdoc") ? "" : f.getAttribute("src");
        try { const u = at && new URL(at, document.baseURI); return u && u.protocol !== "about:" ? u.origin : window.origin; } catch { return "null"; }
    };
    addEventListener("message", e => {
        if (e.ports.length !== 1 || typeof e.data?.plateletChain !== "string") return;
        e.stopImmediatePropagation();
        const f = e.source && holder(document, e.source), { plateletChain: chain, up } = e.data;
        if (!f || !(up < 8)) return;
        post({ chain, up, page, origin: window.origin, child: e.origin, allow: f.getAttribute("allow"), src: given(f) });
        if (inner) climb(chain, up + 1);
    });
    addEventListener("pagehide", () => { if (frame) post({ frame, left: true }); });
})();
