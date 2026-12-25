// A small window of its own for one video: without decoration, above the others, showing only the
// video while the reader goes on elsewhere. See pip.c.
#include <webkit2/webkit2.h>

typedef struct {
    void (*say)(const char *line);
    // The page of view `id` has its full size again, or has just left it.
    void (*moved)(int id);
} PipHost;

void pip_start(const PipHost *host);
// Our own script for every frame, or the one that gives pages the usual API, from a file.
void pip_script(const char *path, bool page);
// Puts both into a view's pages, together with the styles for a video that fills the view.
void pip_dress(WebKitUserContentManager *m, const char *world);
void pip_listen(WebKitWebView *web, const char *world);
// The reader asked, by the command or the page's menu: into the small window, or back.
void pip_toggle(int id, WebKitWebView *web, GtkWidget *source);
// The reader pressed a button or a key in this page. Only then may the page ask for the window.
void pip_touched(WebKitWebView *web);
// The page is gone or another one came: close the window without a word to it.
void pip_drop(WebKitWebView *web);
// The reader closed it: the video pauses.
void pip_close(WebKitWebView *web);
// Whether the hidden window `source` has lent its page to the small window, which gives it its size.
bool pip_holds(GtkWidget *source);
// Whether there is a video to show, for the page's menu.
bool pip_has(WebKitWebView *web);
bool pip_open(WebKitWebView *web);
