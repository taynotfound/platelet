// Chrome and Firefox extensions on WebKit: enough of their interface for add-ons that change pages.
#pragma once
#include <jsc/jsc.h>
#include <stdbool.h>
#include <webkit2/webkit2.h>
#include "steer.h"

// A tab of the browser. `web` is NULL while the full engine does not hold it.
typedef struct { int id, index; WebKitWebView *web; bool active; const char *url, *title; } ExtTab;

// What the layer needs from the rest of the helper.
typedef struct {
    int (*tabs)(ExtTab *out, int max);
    void (*redress)(void);
    void (*open)(const char *url);
    void (*note)(const char *line);
    // A free path among the reader's downloads for a file called `name`. Free it.
    char *(*place)(const char *name);
    // Web pages go another way from now on: through the relay in steer.h, or no longer.
    void (*rewire)(void);
    // A context apart from that of web pages, for extensions that steer the connection.
    WebKitWebContext *(*apart)(void);
} ExtHost;

// Lets the pages of another context load what extensions lend them.
void ext_modules(const char *path); // the program that puts modules together
void ext_prepare(WebKitWebContext *context);
void ext_start(WebKitWebContext *context, const char *shim, const ExtHost *host);
// Loads a .xpi, .crx or .zip and starts it as `id`. Says `ext-on ID NAME` or `ext-bad ID WHY`.
void ext_add(const char *id, const char *path);
void ext_remove(const char *id, bool forget);
// Adds every extension's page scripts to a web page's view.
void ext_dress(WebKitUserContentManager *m);
// Views for an extension's own pages are set apart from those for the web.
bool ext_is_url(const char *url);
WebKitWebView *ext_view(const char *url);
void ext_tab_changed(WebKitWebView *web, const char *status);
// The page behind the extension's button, or its settings. Free it.
char *ext_page(const char *id, bool options);
// The reader pressed the extension's button and it has no page to show; false when it has no button.
bool ext_click(const char *id);
// Lends the tab in front to an extension the reader has just called, if it asks for `activeTab`.
void ext_lend(const char *id);
// A view for tab `id` came to be. Whoever asked for `url` hears its number.
void ext_opened(int id, const char *url);
// Which tabs there are has changed.
void ext_tabs_differ(const int *made, int n_made, const int *gone, int n_gone, int front);
void ext_cookies_differ(void);
// Holds a navigation to a user script back until the script managers have seen it. False when none
// is there.
bool ext_offer_script(WebKitWebView *web, WebKitPolicyDecision *d, const char *url);

// The reader's answer to `ext-ask ID ...`.
void ext_answer(const char *id, bool yes);

// What was under the pointer when the reader asked for a menu.
typedef struct { const char *link, *image, *selection, *page; bool editable; } ExtSpot;
// Names each entry extensions add there: `add(extension, entry, label)`.
void ext_menu(const ExtSpot *spot, void (*add)(const char *ext, const char *entry, const char *label));
void ext_menu_pick(const char *ext, const char *entry, const ExtSpot *spot);

// Extensions that steer the connection. One does at a time. `ext_steer` names the one that did when Platelet
// ended: until it is back, nothing is connected. `ext_steer_not` goes on without it, at the reader's word.
void ext_steer(const char *id);
void ext_steer_not(void);
// The reader's own proxy wins over every extension.
void ext_steer_barred(bool barred);
// The relay's questions, and how its connections ended.
void ext_steer_ask(SteerAsk *a);
void ext_steer_told(guint id, const char *to, guint16 port, const char *error);
// Whether connections have to go through the relay in steer.h.
bool ext_steers(void);
// Why nothing could be connected, for the reader. NULL while no extension steers. The caller frees it.
char *ext_steer_why(void);

// The folder of this profile among the reader's data.
const char *place_name(void);
