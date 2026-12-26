// WebKit keeps films that are playing in /var/tmp, where a caged page (see cage.c) may not write. This
// is loaded into the page's process and gives it a file without a name in its own folder instead.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

// WebKit's film sink waits for the main thread when a film is wound back, and holds the player's state lock
// meanwhile. When the main thread wants that lock just then, because the film came into sight, both wait for
// ever and the page stands still. So the main thread notes when it is in a change of state, and who waits for it
// to come out of one and the same for a quarter of a second takes the request back: it was to drop an old picture.
static atomic_uint inside; // odd while the main thread is in a change of state, and another number each time
static bool is_main(void) { return gettid() == getpid(); }

static void *next(const char *name) {
    void *f = dlsym(RTLD_NEXT, name);
    if (!f) abort();
    return f;
}

int gst_element_set_state(void *element, int state);
int gst_element_set_state(void *element, int state) {
    static int (*real)(void *, int);
    if (!real) real = (int (*)(void *, int))next("gst_element_set_state");
    bool mark = is_main() && !(atomic_load(&inside) & 1);
    if (mark) atomic_fetch_add(&inside, 1);
    int r = real(element, state);
    if (mark) atomic_fetch_add(&inside, 1);
    return r;
}

int gst_element_get_state(void *element, int *state, int *pending, uint64_t timeout);
int gst_element_get_state(void *element, int *state, int *pending, uint64_t timeout) {
    static int (*real)(void *, int *, int *, uint64_t);
    if (!real) real = (int (*)(void *, int *, int *, uint64_t))next("gst_element_get_state");
    bool mark = is_main() && !(atomic_load(&inside) & 1);
    if (mark) atomic_fetch_add(&inside, 1);
    int r = real(element, state, pending, timeout);
    if (mark) atomic_fetch_add(&inside, 1);
    return r;
}

// WTF::Function<void()>: one pointer to an object whose table holds its two destructors and the call.
typedef struct Work Work;
typedef struct { void (*end)(Work *); void (*drop)(Work *); void (*call)(Work *); } Table;
struct Work { const Table *table; struct { Work *work; } *asked; atomic_int state, refs; sem_t done; };
enum { WAITING, TAKEN, WITHDRAWN };

static void let_go(Work *w) { if (atomic_fetch_sub(&w->refs, 1) == 1) { sem_destroy(&w->done); free(w); } }
static void nothing(Work *w) { (void)w; }
static void run(Work *w) {
    int was = WAITING;
    if (!atomic_compare_exchange_strong(&w->state, &was, TAKEN)) return;
    w->asked->work->table->call(w->asked->work);
    sem_post(&w->done);
}
static const Table table = { nothing, let_go, run };

void on_main(void *f) __asm__("_ZN3WTF23callOnMainThreadAndWaitEONS_8FunctionIFvvEEE");
void on_main(void *f) {
    static void (*real)(void *), (*later)(void *);
    if (!real) { later = (void (*)(void *))next("_ZN3WTF16callOnMainThreadEONS_8FunctionIFvvEEE"); real = (void (*)(void *))next("_ZN3WTF23callOnMainThreadAndWaitEONS_8FunctionIFvvEEE"); }
    Work *w = is_main() ? NULL : calloc(1, sizeof *w);
    if (!w) { real(f); return; }
    w->table = &table;
    w->asked = f;
    atomic_init(&w->refs, 2);
    sem_init(&w->done, 0, 0);
    Work *mine = w;
    later(&mine);
    unsigned seen = 0;
    for (int same = 0;;) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += 50000000;
        if (until.tv_nsec >= 1000000000) { until.tv_nsec -= 1000000000; until.tv_sec++; }
        if (!sem_timedwait(&w->done, &until)) break;
        if (errno != ETIMEDOUT) continue;
        unsigned at = atomic_load(&inside);
        same = at & 1 && at == seen ? same + 1 : 0;
        seen = at;
        int was = WAITING;
        if (same >= 5 && atomic_compare_exchange_strong(&w->state, &was, WITHDRAWN)) break;
    }
    let_go(w);
}
