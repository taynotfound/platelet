// Reading what other browsers keep: shared by `platelet-webkit` (move.c, signins.c) and
// `platelet-vault` (secrets.h). Every file read here counts as written by a stranger.
#pragma once
#include <glib.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdint.h>

// JSON. `text` is changed while it is read, as strings stay where they are in it.
typedef struct J J;
struct J {
    J *next, *first; // the next one beside it, and the first one inside
    const char *key; // its name in an object
    union { const char *s; double n; bool on; };
    char kind; // 'o' object, 'a' list, 's' text, 'n' number, 'b' true or false, '0' null
};
typedef struct { GPtrArray *slabs; guint used; gsize count; } Pool;
Pool *pool_new(void);
void pool_free(Pool *p);
J *json_new(Pool *p, char kind);
// NULL when it is no JSON, is nested over 200 deep or has over 30 million parts.
J *json_read(Pool *p, char *text, gsize n);
J *json_get(const J *o, const char *key);
const char *json_str(const J *o, const char *key); // "" when there is none
double json_num(const J *o, const char *key, double otherwise);
bool json_on(const J *o, const char *key);

// A whole file with a zero byte after it, or NULL when it is missing or longer than `limit`.
char *file_read(const char *path, gsize limit, gsize *n);
// Unpacks Mozilla's form of LZ4. Never more than 256 MB.
char *lz4_moz(const uint8_t *b, gsize n, gsize *out);
// A JSON file, packed or not. `*text` has to live as long as the tree does.
J *json_file(Pool *p, const char *path, char **text);

// A database of a browser that may be running and hold it locked: a private copy, gone from the
// folder as soon as it is open.
sqlite3 *db_borrow(const char *file);
bool db_has(sqlite3 *d, const char *table, const char *column);

// One profile of a browser found on this computer.
typedef struct {
    char kind;        // 'f' Firefox and its relatives, 'c' Chromium and its relatives
    char *path;       // the profile's folder
    char *browser;    // as people call it
    char *name;       // the profile's own name
    const char *app;  // what a Chromium browser calls itself in the keyring
    const char *flat; // its name as a Flatpak, or NULL
} Place;
void place_free(gpointer p);
GPtrArray *places_find(const char *home, const char *config);
// The place with this folder, if it really is one of those found.
Place *place_named(GPtrArray *all, const char *path);

// Prints a field with tabs, line ends and backslashes written out.
char *line_safe(const char *s);

// Chromium's keys for passwords, sign-ins and sessions.
typedef struct { uint8_t old[16], ring[2][16], gate[32]; int rings; bool has_gate; const char *why; } Keys;
void keys_get(const Place *p, Keys *k);
// Opens one sealed value; the result has a zero byte after it. NULL when no key fits.
char *keys_open(const Keys *k, const uint8_t *b, gsize n, gsize *out);
