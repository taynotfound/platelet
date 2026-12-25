// Passkeys for pages. The scripts `keys.js` and `keyrelay.js` bring a page's request here, where it is
// checked and written down; the browser asks the reader; the vault signs.
#include <stdbool.h>
#include <webkit2/webkit2.h>

void keys_start(void (*say)(const char *line));
// Whether pages are offered passkeys at all, whether there is a vault to keep them in, and the two scripts.
bool keys_allow(bool on, bool with_vault);
void keys_script(bool relay, const char *path);
void keys_dress(WebKitUserContentManager *mail, const char *world);
// A page has come. Only this address counts as the page's, never what a script says.
void keys_came(WebKitWebView *web, int view);
void keys_left(int view);
// A page or a frame is about to be shown. Its headers say who in it may use passkeys.
void keys_saw(WebKitWebView *web, WebKitURIResponse *r);
void keys_ask(WebKitWebView *web, int view, bool shown, const char *text, WebKitScriptMessageReply *reply);
void keys_done(const char *rest);
// A request of the engine for calls, before the way for it.
void keys_lend(const char *rest);
// Another way than the vault, and what the reader says on it.
void keys_way(const char *rest);
void keys_say(const char *rest);
