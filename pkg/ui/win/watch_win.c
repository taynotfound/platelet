// Watches, for Windows: `blood_ui_watch_fd` and what belongs to it, as shell_linux.c has them for descriptors.
//
// What is watched here is a handle that can be waited for, such as an event that is set while there is something to
// read. The caller gives its number. One thread waits for all of them and wakes the window: the window's own wait
// takes 63 at most as well, and would have to know them all. A socket is no such handle.
#include <windows.h>
#include "ui_win.h"

enum { WATCH_CAP = MAXIMUM_WAIT_OBJECTS - 1 };

typedef struct {
    uint64_t host, handle;
    HANDLE   what;     // our own duplicate; closed by the thread, which may be waiting for it
    int32_t  original;
    uint32_t kind;
    bool     open, armed;
    uint64_t pending_ns;
} Watch;

static SRWLOCK g_mu = SRWLOCK_INIT;
static Watch   g_watches[WATCH_CAP];
static HANDLE  g_bell; // has the thread look at the list again

static uint64_t now_ns(void) {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    uint64_t hz = (uint64_t)f.QuadPart, n = (uint64_t)t.QuadPart;
    return n / hz * 1000000000uLL + n % hz * 1000000000uLL / hz;
}

static void ring(void) { SetEvent(g_bell); }

static DWORD WINAPI wait_for_all(void *unused) {
    (void)unused;
    for (;;) {
        HANDLE all[1 + WATCH_CAP];
        uint64_t handles[1 + WATCH_CAP], hosts[WATCH_CAP];
        DWORD n = 1;
        uint32_t found = 0;
        all[0] = g_bell;
        AcquireSRWLockExclusive(&g_mu);
        for (uint32_t i = 0; i < WATCH_CAP; i++) {
            Watch *w = &g_watches[i];
            if (w->open && !w->host) { CloseHandle(w->what); w->open = false; }
            if (!w->open || !w->armed) continue;
            handles[n] = w->handle;
            all[n++] = w->what;
        }
        ReleaseSRWLockExclusive(&g_mu);
        if (WaitForMultipleObjects(n, all, FALSE, INFINITE) == WAIT_FAILED) { Sleep(10); continue; }
        AcquireSRWLockExclusive(&g_mu);
        for (DWORD i = 1; i < n; i++) {
            Watch *w = &g_watches[(handles[i] & 0xffffu) - 1u];
            // Only this thread closes them, so each is still the one it was.
            if (WaitForSingleObject(all[i], 0) != WAIT_OBJECT_0 || w->handle != handles[i] || !w->host || !w->armed) continue;
            w->armed = false;
            if (w->kind) w->pending_ns = now_ns();
            hosts[found++] = w->host;
        }
        ReleaseSRWLockExclusive(&g_mu);
        for (uint32_t i = 0; i < found; i++) ui_win_wake(hosts[i]);
    }
}

// Caller holds g_mu.
static bool start_thread(void) {
    if (g_bell) return true;
    g_bell = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE thread = g_bell ? CreateThread(NULL, 0, wait_for_all, NULL, 0, NULL) : NULL;
    if (thread) { CloseHandle(thread); return true; }
    if (g_bell) CloseHandle(g_bell);
    g_bell = NULL;
    return false;
}

uint64_t blood_ui_watch_fd(uint64_t host, int32_t fd, uint32_t event_kind) {
    if (!host || fd < 0) return 0uLL;
    uint64_t handle = 0uLL;
    AcquireSRWLockExclusive(&g_mu);
    HANDLE copy = NULL, me = GetCurrentProcess();
    if (!start_thread() || !DuplicateHandle(me, (HANDLE)(intptr_t)fd, me, &copy, SYNCHRONIZE, FALSE, 0)) copy = NULL;
    for (uint32_t i = 0; copy && i < WATCH_CAP; i++) {
        Watch *w = &g_watches[i];
        if (w->open) continue;
        uint32_t gen = (uint32_t)(w->handle >> 16) + 1u;
        if (!gen) gen = 1u;
        handle = ((uint64_t)gen << 16) | (i + 1u);
        *w = (Watch){ .host = host, .handle = handle, .what = copy, .original = fd, .kind = event_kind, .open = true, .armed = true };
        break;
    }
    if (!handle && copy) CloseHandle(copy);
    if (handle) ring();
    ReleaseSRWLockExclusive(&g_mu);
    return handle;
}

// Caller holds g_mu.
static Watch *watch_locked(uint64_t handle) {
    uint32_t slot = (uint32_t)(handle & 0xffffu);
    if (!slot || slot > WATCH_CAP) return NULL;
    Watch *w = &g_watches[slot - 1u];
    return w->host && w->handle == handle ? w : NULL;
}

uint64_t blood_ui_rearm_fd(uint64_t watch) {
    AcquireSRWLockExclusive(&g_mu);
    Watch *w = watch_locked(watch);
    if (w && !w->armed) {
        w->armed = true;
        w->pending_ns = 0uLL;
        ring();
    }
    ReleaseSRWLockExclusive(&g_mu);
    return w != NULL;
}

uint64_t blood_ui_unwatch_fd(uint64_t watch) {
    AcquireSRWLockExclusive(&g_mu);
    Watch *w = watch_locked(watch);
    if (w) { w->host = 0uLL; ring(); }
    ReleaseSRWLockExclusive(&g_mu);
    return w != NULL;
}

void ui_win_watch_reset(uint64_t host) {
    AcquireSRWLockExclusive(&g_mu);
    bool any = false;
    for (uint32_t i = 0; i < WATCH_CAP; i++) if (g_watches[i].host == host) { g_watches[i].host = 0uLL; any = true; }
    if (any) ring();
    ReleaseSRWLockExclusive(&g_mu);
}

bool ui_win_watch_pending(uint64_t host) {
    bool any = false;
    AcquireSRWLockShared(&g_mu);
    for (uint32_t i = 0; i < WATCH_CAP && !any; i++) any = g_watches[i].host == host && g_watches[i].pending_ns;
    ReleaseSRWLockShared(&g_mu);
    return any;
}

uint64_t ui_win_watch_drain(uint64_t host, HostEvent *out, uint64_t cap) {
    uint64_t n = 0uLL;
    AcquireSRWLockExclusive(&g_mu);
    for (uint32_t i = 0; i < WATCH_CAP && n < cap; i++) {
        Watch *w = &g_watches[i];
        if (w->host != host || !w->pending_ns) continue;
        out[n++] = (HostEvent){ .kind = w->kind, .a = w->original, .t_ns = w->pending_ns };
        w->pending_ns = 0uLL;
    }
    ReleaseSRWLockExclusive(&g_mu);
    return n;
}
