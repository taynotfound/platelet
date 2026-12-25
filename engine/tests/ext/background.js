let installed = "";
chrome.runtime.onInstalled.addListener((d) => { installed = d.reason; });
chrome.runtime.onMessage.addListener((m, sender, reply) => {
    if (m.ask === "sum") { reply(m.a + m.b); return; }
    if (m.ask === "late") { setTimeout(() => reply({ late: sender.tab.id, url: sender.url }), 30); return true; }
    if (m.ask === "installed") { reply(installed); return; }
    if (m.ask === "fetch") { fetch(m.url).then((r) => r.text()).then((t) => reply(t.length), (e) => reply(String(e))); return true; }
    if (m.ask === "back") { chrome.tabs.sendMessage(sender.tab.id, { to: "content" }, (r) => reply(r)); return true; }
    if (m.ask === "tabs") { browser.tabs.query({ active: true }).then((t) => reply(t.map((x) => x.url))); return true; }
    if (m.ask === "run") { browser.tabs.executeScript(sender.tab.id, { code: "document.body.dataset.ran = 1; 6 * 7" }).then((r) => reply(r[0]), (e) => reply(String(e))); return true; }
});
browser.runtime.onMessage.addListener((m) => (m.ask === "promise" ? Promise.resolve("promised") : undefined));
chrome.runtime.onConnect.addListener((p) => { p.onMessage.addListener((m) => p.postMessage(p.name + m)); });
