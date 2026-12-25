// WebKit keeps films that are playing in /var/tmp, where a caged page (see cage.c) may not write. This
// is loaded into the page's process and gives it a file without a name in its own folder instead.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int g_mkstemp(char *name);
int g_mkstemp(char *name) {
    const char *own = getenv("PLATELET_PAGE_CACHE");
    if (own && name && !strncmp(name, "/var/tmp/WebKit-Media-", 22)) {
        int fd = open(own, O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
        if (fd >= 0) return fd;
        // Not every file system can do that.
        char path[4096];
        snprintf(path, sizeof path, "%s/film-XXXXXX", own);
        fd = mkostemp(path, O_CLOEXEC);
        if (fd >= 0) { unlink(path); return fd; }
    }
    int (*usual)(char *) = (int (*)(char *))dlsym(RTLD_NEXT, "g_mkstemp");
    return usual ? usual(name) : -1;
}
