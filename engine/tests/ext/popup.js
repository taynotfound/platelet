chrome.runtime.onMessage.addListener(() => {});
chrome.runtime.sendMessage({ ask: "sum", a: 20, b: 22 }, (r) => { document.title = `popup ${r} ${chrome.i18n.getMessage("name")}`; });
setTimeout(async () => { const [t] = await browser.tabs.query({}); document.title += " " + (await browser.tabs.sendMessage(t.id, { to: "ask late" })); }, 700);
