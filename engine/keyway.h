// Starts `platelet-key` for one request, and carries lines to it and back.
#pragma once
#include <glib.h>

typedef struct KeyWay KeyWay;

// `ask` is the first line for it, see `key.c`. `said` gets each line that comes back, and NULL once
// when the program has ended by itself.
KeyWay *keyway_start(const char *ask, void (*said)(void *u, const char *line), void *u);
void keyway_say(KeyWay *k, const char *line);
// Calls everything off. The program has a second to tell the keys, on its own time.
void keyway_stop(KeyWay *k);
