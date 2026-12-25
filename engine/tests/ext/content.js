(async () => {
    const out = {};
    const check = async (name, f) => { try { out[name] = await Promise.race([f(), new Promise((r) => setTimeout(r, 4000, "timed out"))]); } catch (e) { out[name] = "error " + e.message; } };
    chrome.runtime.onMessage.addListener((m, s, reply) => { if (m.to === "content") reply("from content");
        // Asked while the popup is open and silent: the background page's answer has to come through.
        if (m.to === "ask late") { chrome.runtime.sendMessage({ ask: "late" }, (r) => reply(r ? "answered" : "lost")); return true; }
    });
    await check("sum", () => new Promise((r) => chrome.runtime.sendMessage({ ask: "sum", a: 1, b: 2 }, r)));
    await check("late", async () => (await browser.runtime.sendMessage({ ask: "late" })).url === location.href);
    await check("promise", () => browser.runtime.sendMessage({ ask: "promise" }));
    await check("nobody", () => browser.runtime.sendMessage({ ask: "sum2" }).then(() => "answered"));
    await check("installed", () => browser.runtime.sendMessage({ ask: "installed" }));
    await check("fetch", () => browser.runtime.sendMessage({ ask: "fetch", url: location.origin + "/private.txt" }));
    await check("fetch over https", async () => (await browser.runtime.sendMessage({ ask: "fetch", url: "https://example.com/" })) > 1);
    await check("foreign fetch", async () => String(await browser.runtime.sendMessage({ ask: "fetch", url: location.origin.replace("127.0.0.1", "localhost") + "/private.txt" })) + (await browser.runtime.sendMessage({ ask: "fetch", url: "https://example.org/" })).includes("rror"));
    await check("fetch from the page", async () => { const r = await fetch("https://example.com/"); return r.status + r.url + (await r.text()).includes("Example Domain"); });
    await check("foreign fetch from the page", () => fetch("https://example.org/").then(() => "reached", () => "refused"));
    await check("hand data to the page", async () => {
        window.wrappedJSObject.handed = cloneInto({ n: 7, s: "</script>" }, window);
        const mine = typeof window.handed;
        await new Promise((r) => { const s = document.createElement("script"); s.src = chrome.runtime.getURL("handed.js"); s.onload = r; document.head.append(s); });
        return mine + document.documentElement.dataset.handed;
    });
    await check("back", () => browser.runtime.sendMessage({ ask: "back" }));
    await check("tabs", async () => (await browser.runtime.sendMessage({ ask: "tabs" })).join() === location.href);
    await check("run", () => browser.runtime.sendMessage({ ask: "run" }));
    await check("changed", () => new Promise((r) => { chrome.storage.onChanged.addListener((c, a) => r(a + c.k.newValue.deep)); chrome.storage.local.set({ k: { deep: "é" }, other: 1 }); }));
    await check("storage", async () => JSON.stringify(await browser.storage.local.get({ k: 0, missing: "default" })));
    await check("removed", async () => { await browser.storage.local.remove("other"); return JSON.stringify(await browser.storage.local.get("other")); });
    await check("port", () => new Promise((r) => { const p = chrome.runtime.connect({ name: "p" }); p.onMessage.addListener(r); p.postMessage("!"); }));
    await check("words", async () => chrome.i18n.getMessage("hello", ["you", "there"]) + chrome.runtime.getManifest().version);
    await check("inside", () => new Promise((r) => { const s = document.createElement("script"); s.src = chrome.runtime.getURL("inside.js"); s.onload = () => r("loaded"); s.onerror = () => r("failed"); document.head.append(s); }));
    await check("style", async () => getComputedStyle(document.body).borderTopWidth);
    await check("excluded", async () => document.documentElement.dataset.never === undefined);
    await check("tabs hidden from page scripts", async () => chrome.tabs === undefined);
    document.documentElement.dataset.result = JSON.stringify(out);
})();
