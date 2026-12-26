// See shelf.c.
#pragma once
#include "borrow.h"
#include <webkit2/webkit2.h>

typedef struct { char *origin; GPtrArray *pairs; } Shelf; // pairs: key, value, key, value, as UTF-8
// What the pages of `sites` keep in the browser at `place`. Only from https, and none of what is kept inside other pages.
GPtrArray *shelf_read(const Place *place, char **sites, const char *(*site_of)(const char *host));
// Puts one into this browser, over nothing that is there. No request is made. `done` is called in any case.
void shelf_put(WebKitWebContext *to, const Shelf *s, void (*done)(gpointer), gpointer u);
bool snappy(const uint8_t *b, gsize n, GByteArray *to); // move.c
