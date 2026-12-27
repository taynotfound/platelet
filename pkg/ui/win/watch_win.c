// Watches on sockets, for Windows: `blood_ui_watch_fd` and what belongs to it, as shell_linux.c has them.
//
// A window waits for its messages with MsgWaitForMultipleObjectsEx, which does not take sockets. Having Winsock set an
// event would make them non-blocking for everybody, so one thread waits for all of them and wakes the window. Files and
// pipes cannot be watched this way: `blood_ui_watch_fd` returns 0 for them.
#include <winsock2.h>
#include <windows.h>
#include "ui_win.h"

enum { WATCH_CAP = 64 };

typedef struct {
    uint64_t host, handle;
    SOCKET   fd;       // our own duplicate; closed by the thread, which may be waiting for it
    int32_t  original;
    uint32_t kind;
    bool     open, armed;
    uint64_t pending_ns;
} Watch;

static SRWLOCK g_mu = SRWLOCK_INIT;
static Watch   g_watches[WATCH_CAP];
static SOCKET  g_bell = INVALID_SOCKET; // sends to itself, to have the thread look at the list again

static uint64_t now_ns(void) {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    uint64_t hz = (uint64_t)f.QuadPart, n = (uint64_t)t.QuadPart;
    return n / hz * 1000000000uLL + n % hz * 1000000000uLL / hz;
}

static void ring(void) { (void)send(g_bell, "", 1, 0); }

static DWORD WINAPI wait_for_sockets(void *unused) {
    (void)unused;
    for (;;) {
        WSAPOLLFD fds[1 + WATCH_CAP];
        uint64_t handles[1 + WATCH_CAP];
        ULONG n = 1;
        fds[0] = (WSAPOLLFD){ .fd = g_bell, .events = POLLRDNORM };
        AcquireSRWLockExclusive(&g_mu);
        for (uint32_t i = 0; i < WATCH_CAP; i++) {
            Watch *w = &g_watches[i];
            if (w->open && !w->host) { closesocket(w->fd); w->open = false; }
            if (!w->open || !w->armed) continue;
            handles[n] = w->handle;
            fds[n++] = (WSAPOLLFD){ .fd = w->fd, .events = POLLRDNORM };
        }
        ReleaseSRWLockExclusive(&g_mu);
        if (WSAPoll(fds, n, -1) <= 0) { Sleep(10); continue; }
        char drop[64];
        if (fds[0].revents) (void)recv(g_bell, drop, sizeof drop, 0);
        uint64_t hosts[WATCH_CAP];
        uint32_t found = 0;
        AcquireSRWLockExclusive(&g_mu);
        for (ULONG i = 1; i < n; i++) {
            Watch *w = &g_watches[(handles[i] & 0xffffu) - 1u];
            if (!fds[i].revents || w->handle != handles[i] || !w->host || !w->armed) continue;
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
    if (g_bell != INVALID_SOCKET) return true;
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return false;
    SOCKET s = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    int len = sizeof me;
    HANDLE thread = NULL;
    if (s != INVALID_SOCKET && !bind(s, (struct sockaddr *)&me, sizeof me) && !getsockname(s, (struct sockaddr *)&me, &len)
        && !connect(s, (struct sockaddr *)&me, sizeof me)) {
        g_bell = s;
        thread = CreateThread(NULL, 0, wait_for_sockets, NULL, 0, NULL);
    }
    if (thread) { CloseHandle(thread); return true; }
    g_bell = INVALID_SOCKET;
    if (s != INVALID_SOCKET) closesocket(s);
    WSACleanup();
    return false;
}

uint64_t blood_ui_watch_fd(uint64_t host, int32_t fd, uint32_t event_kind) {
    if (!host || fd < 0) return 0uLL;
    uint64_t handle = 0uLL;
    AcquireSRWLockExclusive(&g_mu);
    WSAPROTOCOL_INFOW info;
    SOCKET copy = INVALID_SOCKET;
    if (start_thread() && !WSADuplicateSocketW((SOCKET)fd, GetCurrentProcessId(), &info))
        copy = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &info, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    for (uint32_t i = 0; copy != INVALID_SOCKET && i < WATCH_CAP; i++) {
        Watch *w = &g_watches[i];
        if (w->open) continue;
        uint32_t gen = (uint32_t)(w->handle >> 16) + 1u;
        if (!gen) gen = 1u;
        handle = ((uint64_t)gen << 16) | (i + 1u);
        *w = (Watch){ .host = host, .handle = handle, .fd = copy, .original = fd, .kind = event_kind, .open = true, .armed = true };
        break;
    }
    if (!handle && copy != INVALID_SOCKET) closesocket(copy);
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
