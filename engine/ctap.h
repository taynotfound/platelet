// Talks CTAP to one security key or phone: CTAP2, and the older U2F where a key knows nothing else.
#pragma once
#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

// What the page wants, checked and hashed by the engine.
typedef struct {
    bool make, direct;       // `direct`: the site asks which make of key it is
    char *site;
    uint8_t hash[32];
    int proof, stay;         // user verification, and a key that remembers the account: 0 no, 1 if possible, 2 a must
    uint8_t *user;
    gsize user_n;
    char *user_name, *shown, *site_name;
    int64_t algs[16];
    int alg_count;
    GPtrArray *list;         // GBytes: ids allowed, or for a new one, ids that must not be there
} Ask;

enum { LINK_OK = 0, LINK_GONE = -1, LINK_STOPPED = -2 };

// The way to a device. `send` waits for the answer, however long the reader takes to touch the key.
typedef struct Link Link;
struct Link {
    int (*send)(Link *l, bool cbor, const GByteArray *in, GByteArray *out);
    void (*touch)(void *u);  // the device waits for a touch
    void *u;
    bool cbor, u2f, phone;
    const GByteArray *info;  // a phone sends what it can do without being asked
};

// The way to the reader. `wait` gives the next answer, or NULL when all is called off.
typedef struct {
    void *u;
    void (*tell)(void *u, const char *line);
    char *(*wait)(void *u);
} Talk;

typedef enum { END_DONE, END_GONE, END_STOPPED, END_EMPTY, END_FAILED } End;

// Waits for a touch and nothing else, to find out which of several keys is meant.
End ctap_chosen(Link *l, Talk *t);
// Does what is asked. `out` gets the line for the engine, or what to tell the reader when it failed.
End ctap_run(Link *l, const Ask *ask, Talk *t, GString *out);
char *b64url(const uint8_t *data, gsize n);
uint8_t *b64url_open(const char *s, gsize *n);
