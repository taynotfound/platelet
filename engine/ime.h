// Input methods in web pages. The window belongs to the browser, so the browser talks to the input method,
// and this only passes on what it says, and where the caret is. See ime.c.
#include <stdbool.h>
#include <webkit2/webkit2.h>

// Told when a field gets the caret, when the caret moves, and when it is gone; never for password fields.
typedef void (*ImeSay)(WebKitWebView *web, bool on, int x, int y, int w, int h);

void ime_dress(WebKitWebView *web, ImeSay say);
// What is being put together, with the caret as a place in its bytes; empty once that is over.
void ime_preedit(WebKitWebView *web, const char *text, int caret);
// Puts finished text into the field. False when `text` is better typed as keys, which pages can see one by one.
bool ime_commit(WebKitWebView *web, const char *text);
