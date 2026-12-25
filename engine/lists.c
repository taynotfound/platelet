// See lists.h.
#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "lists.h"

bool hosts_open(HostList *l, const char *path) {
    // A new list is moved into place under its old name, so the old mapping stays whole until here.
    if (l->text) munmap(l->text, l->size);
    *l = (HostList){ 0 };
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat s;
    void *at = fstat(fd, &s) == 0 && s.st_size > 0 ? mmap(NULL, (size_t)s.st_size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    close(fd);
    if (at == MAP_FAILED) return false;
    *l = (HostList){ at, (unsigned long)s.st_size };
    return true;
}

static bool listed(const HostList *l, const char *name) {
    size_t n = strlen(name), low = 0, high = l->size;
    while (low < high) {
        size_t at = low + (high - low) / 2;
        while (at > low && l->text[at - 1] != '\n') at--;
        const char *line = l->text + at, *end = memchr(line, '\n', l->size - at);
        size_t len = end ? (size_t)(end - line) : l->size - at;
        int c = memcmp(line, name, len < n ? len : n);
        if (!c) c = len < n ? -1 : len > n;
        if (!c) return true;
        if (c < 0) low = at + len + 1; else high = at;
    }
    return false;
}

bool hosts_have(const HostList *l, const char *host) {
    if (!l->text || !host || strlen(host) > 253) return false;
    char low[256];
    size_t n = 0;
    for (; host[n]; n++) low[n] = host[n] >= 'A' && host[n] <= 'Z' ? (char)(host[n] + 32) : host[n];
    low[n] = 0;
    // A last dot says nothing more about a name.
    if (n && low[n - 1] == '.') low[n - 1] = 0;
    for (const char *at = low; at && strchr(at, '.'); at = strchr(at, '.') + 1) if (listed(l, at)) return true;
    return false;
}
