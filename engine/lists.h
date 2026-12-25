// A list of hosts in a file, sorted by their bytes and one on each line. It is mapped, not read, so that a
// long one costs next to no memory.
#pragma once
#include <stdbool.h>

typedef struct { char *text; unsigned long size; } HostList;

// Takes the list at `path` in place of what was there. False when there is none.
bool hosts_open(HostList *l, const char *path);
// Whether `host`, or a domain it is part of, is on the list.
bool hosts_have(const HostList *l, const char *host);
