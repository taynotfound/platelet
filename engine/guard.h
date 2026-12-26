// What keeps the reader's traces small in the full engine: addresses without encryption are tried with it,
// nothing is fetched ahead of a click, sites that only pass the reader on are forgotten, and pages learn less
// about the computer. webkit.c calls in here; the browser chooses with the line `guard`.
#pragma once
#include <stdbool.h>
#include <webkit2/webkit2.h>

typedef struct {
    void (*say)(const char *line);
    // What the reader decided about a KIND for the site of URL, or `usual`.
    bool (*may)(const char *kind, const char *url, bool usual);
    // Calls `each` with every host for which KIND was decided to be `on`.
    void (*every)(const char *kind, bool on, void (*each)(const char *host, void *u), void *u);
    // Puts scripts and filters into all pages anew.
    void (*dress_all)(void);
} GuardHost;

// USUAL is the data of tabs in no container.
void guard_start(const GuardHost *host, WebKitUserContentFilterStore *store, const char *data, WebKitWebsiteDataManager *usual);
// A context keeps its data in DATA and the signs of sites in ICONS. Once for the usual one and each container.
void guard_folder(const char *data, const char *icons);
// The engine ends. SITES are those that were to be forgotten in this run, or NULL.
void guard_end(const GPtrArray *sites);
// Takes one of its own lines. False if it is none.
bool guard_run(const char *verb, const char *rest);
// The reader decided something about KIND.
void guard_decided(const char *kind);
// Waits until the rules are in force. Nothing may load before.
void guard_settle(void);
void guard_view(WebKitWebView *web, int id, bool alone);
// URL is asked for, by the reader or the page. It may turn out to be for a frame only.
void guard_asked(WebKitWebView *web, const char *url);
// The page itself goes to URL.
void guard_site(WebKitWebView *web, const char *url);
void guard_dress(WebKitWebView *web, WebKitUserContentManager *m, bool gpc);
// True when the page must not be opened. The browser has been told.
bool guard_stops(WebKitWebView *web, const char *url);
void guard_moved(WebKitWebView *web, WebKitLoadEvent event);
// True when a failure was that of a page tried with encryption, which the browser has been told.
bool guard_failed(WebKitWebView *web, const char *url);
// The browser itself sends the page somewhere, as the reader asked.
void guard_fresh(WebKitWebView *web);
// The reader clicked or typed in the page.
void guard_touched(WebKitWebView *web);
// Forgets that the reader ever used a site, or all of them for NULL.
void guard_forget(const char *site);
// Forgets that the reader used any site but those named, with spaces between.
void guard_keep(const char *names);
// Says what was blocked on the page.
void guard_tell(WebKitWebView *web, int id);
