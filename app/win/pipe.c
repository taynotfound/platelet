// The wires of ../wire.blood on Windows: named pipes. Elsewhere there are sockets, and nothing here is ever called.
//
// A pipe has no place among the files as a socket has. Its name is made up anew each time, too long to guess, and
// written where the socket would be: whoever may read that file may connect. The number of a wire is the handle of an
// event that is set while there is something to take, so the window can wait for it; see pkg/ui/win/watch_win.c.
#include <stddef.h>
#include <stdint.h>
#ifndef _WIN32
int32_t platelet_pipe_listen(const uint8_t *path, size_t n) { (void)path; (void)n; return -1; }
int32_t platelet_pipe_accept(int32_t door) { (void)door; return -1; }
int32_t platelet_pipe_connect(const uint8_t *path, size_t n) { (void)path; (void)n; return -1; }
int32_t platelet_pipe_read(int32_t wire, uint8_t *out, size_t room, uint32_t wait) { (void)wire; (void)out; (void)room; (void)wait; return 0; }
int32_t platelet_pipe_write(int32_t wire, const uint8_t *text, size_t n) { (void)wire; (void)text; (void)n; return -1; }
void platelet_pipe_close(int32_t wire) { (void)wire; }
#else
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

enum { NAME = 64, WIRES = 32, PART = 65536, PATIENCE = 10000 };

typedef struct {
    HANDLE     pipe, ready; // `ready` is set by Windows itself once `now` is done
    OVERLAPPED now;         // the connection or the reading under way
    bool       door, gone;
    DWORD      from, have;  // what of `part` was not taken yet
    char       name[NAME];
    char       part[PART];
} Wire;

static SRWLOCK g_mu = SRWLOCK_INIT;
static Wire   *g_wires[WIRES];

static Wire *find(int32_t id) {
    Wire *w = NULL;
    AcquireSRWLockShared(&g_mu);
    for (int i = 0; i < WIRES && !w; i++) if (g_wires[i] && (int32_t)(intptr_t)g_wires[i]->ready == id) w = g_wires[i];
    ReleaseSRWLockShared(&g_mu);
    return w;
}

static void drop(Wire *w) {
    if (w->pipe != INVALID_HANDLE_VALUE) {
        DWORD n;
        // Windows writes into `now` and `part` until it says that it has stopped.
        if (CancelIoEx(w->pipe, &w->now) || GetLastError() != ERROR_NOT_FOUND) (void)GetOverlappedResult(w->pipe, &w->now, &n, TRUE);
        CloseHandle(w->pipe);
    }
    if (w->ready) CloseHandle(w->ready);
    free(w);
}

// Takes the wire in, or drops it if there is no room.
static int32_t keep(Wire *w) {
    AcquireSRWLockExclusive(&g_mu);
    for (int i = 0; i < WIRES; i++) if (!g_wires[i]) {
        g_wires[i] = w;
        ReleaseSRWLockExclusive(&g_mu);
        return (int32_t)(intptr_t)w->ready;
    }
    ReleaseSRWLockExclusive(&g_mu);
    drop(w);
    return -1;
}

static Wire *fresh(void) {
    Wire *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    w->pipe = INVALID_HANDLE_VALUE;
    w->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!w->ready) { free(w); return NULL; }
    return w;
}

// Has Windows read on. The other side hanging up is something to take too.
static void read_on(Wire *w) {
    w->now = (OVERLAPPED){ .hEvent = w->ready };
    if (ReadFile(w->pipe, w->part, PART, NULL, &w->now) || GetLastError() == ERROR_IO_PENDING) return;
    w->gone = true;
    SetEvent(w->ready);
}

// Another end of the pipe `w->name`, for the next one who comes.
static bool open_end(Wire *w, bool first) {
    SECURITY_ATTRIBUTES who = { .nLength = sizeof who };
    // For whoever owns it alone, and not from other computers.
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;GA;;;OW)", SDDL_REVISION_1, &who.lpSecurityDescriptor, NULL)) return false;
    w->pipe = CreateNamedPipeA(w->name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                               PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, 1 << 16, 1 << 16, 0, &who);
    LocalFree(who.lpSecurityDescriptor);
    if (w->pipe == INVALID_HANDLE_VALUE) return false;
    w->now = (OVERLAPPED){ .hEvent = w->ready };
    if (ConnectNamedPipe(w->pipe, &w->now)) return true;
    DWORD e = GetLastError();
    if (e == ERROR_PIPE_CONNECTED) SetEvent(w->ready);
    return e == ERROR_PIPE_CONNECTED || e == ERROR_IO_PENDING;
}

static bool wide(const uint8_t *path, size_t n, wchar_t *out, int room) {
    int k = n && n < 32768 ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)n, out, room - 1) : 0;
    out[k > 0 ? k : 0] = 0;
    return k > 0;
}

int32_t platelet_pipe_listen(const uint8_t *path, size_t n) {
    static const char hex[] = "0123456789abcdef";
    unsigned char r[16];
    wchar_t at[1024];
    if (!wide(path, n, at, 1024) || BCryptGenRandom(NULL, r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return -1;
    Wire *w = fresh();
    if (!w) return -1;
    w->door = true;
    strcpy(w->name, "\\\\.\\pipe\\platelet-");
    size_t len = strlen(w->name);
    for (size_t i = 0; i < sizeof r; i++) { w->name[len++] = hex[r[i] >> 4]; w->name[len++] = hex[r[i] & 15]; }
    if (!open_end(w, true)) { drop(w); return -1; }
    HANDLE f = CreateFileW(at, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD done = 0;
    bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, w->name, (DWORD)len, &done, NULL) && done == len;
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (!ok) { drop(w); return -1; }
    return keep(w);
}

int32_t platelet_pipe_accept(int32_t door) {
    Wire *d = find(door);
    if (!d || !d->door || WaitForSingleObject(d->ready, 0) != WAIT_OBJECT_0) return -1;
    Wire *w = fresh();
    if (!w) return -1;
    // The end that is taken goes to the new wire, and the door gets another. Who came and left again is let in too:
    // what was said is still there to read.
    w->pipe = d->pipe;
    d->pipe = INVALID_HANDLE_VALUE;
    ResetEvent(d->ready);
    if (!open_end(d, false)) d->gone = true;
    read_on(w);
    return keep(w);
}

int32_t platelet_pipe_connect(const uint8_t *path, size_t n) {
    wchar_t at[1024];
    char name[NAME] = "";
    if (!wide(path, n, at, 1024)) return -1;
    HANDLE f = CreateFileW(at, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    DWORD got = 0;
    bool ok = ReadFile(f, name, NAME - 1, &got, NULL);
    CloseHandle(f);
    // The file might lead anywhere, such as to another computer.
    if (!ok || strncmp(name, "\\\\.\\pipe\\platelet-", 18)) return -1;
    Wire *w = fresh();
    if (!w) return -1;
    for (int i = 0; i < 20 && w->pipe == INVALID_HANDLE_VALUE; i++) {
        // Whoever has the pipe must not act in our name.
        w->pipe = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        // Between two guests there is a moment without a free end.
        if (w->pipe == INVALID_HANDLE_VALUE) { if (GetLastError() != ERROR_PIPE_BUSY) break; Sleep(50); }
    }
    if (w->pipe == INVALID_HANDLE_VALUE) { drop(w); return -1; }
    read_on(w);
    return keep(w);
}

// How much was read, 0 once the other side has hung up, or -1 if there is nothing yet.
int32_t platelet_pipe_read(int32_t wire, uint8_t *out, size_t room, uint32_t wait) {
    Wire *w = find(wire);
    if (!w || w->door || !room) return 0;
    if (!w->have) {
        if (WaitForSingleObject(w->ready, wait ? INFINITE : 0) != WAIT_OBJECT_0) return -1;
        if (w->gone || !GetOverlappedResult(w->pipe, &w->now, &w->have, FALSE)) { w->gone = true; w->have = 0; return 0; }
        w->from = 0;
        if (!w->have) { ResetEvent(w->ready); read_on(w); return -1; }
    }
    DWORD n = w->have < room ? w->have : (DWORD)room;
    memcpy(out, w->part + w->from, n);
    w->from += n;
    w->have -= n;
    if (!w->have) { ResetEvent(w->ready); read_on(w); }
    return (int32_t)n;
}

int32_t platelet_pipe_write(int32_t wire, const uint8_t *text, size_t n) {
    Wire *w = find(wire);
    if (!w || w->door) return -1;
    OVERLAPPED o = { .hEvent = CreateEventW(NULL, TRUE, FALSE, NULL) };
    if (!o.hEvent) return -1;
    bool ok = true;
    while (ok && n) {
        DWORD done = 0, part = n > 1u << 20 ? 1u << 20 : (DWORD)n;
        ok = WriteFile(w->pipe, text, part, NULL, &o) || GetLastError() == ERROR_IO_PENDING;
        if (!ok) break;
        // An engine that no longer listens must not hold the window for ever.
        if (WaitForSingleObject(o.hEvent, PATIENCE) != WAIT_OBJECT_0) CancelIoEx(w->pipe, &o);
        ok = GetOverlappedResult(w->pipe, &o, &done, TRUE) && done;
        text += done;
        n -= done;
    }
    CloseHandle(o.hEvent);
    return ok ? 0 : -1;
}

void platelet_pipe_close(int32_t wire) {
    Wire *w = NULL;
    AcquireSRWLockExclusive(&g_mu);
    for (int i = 0; i < WIRES && !w; i++) if (g_wires[i] && (int32_t)(intptr_t)g_wires[i]->ready == wire) { w = g_wires[i]; g_wires[i] = NULL; }
    ReleaseSRWLockExclusive(&g_mu);
    if (w) drop(w);
}

// Only on Linux.
int32_t platelet_direct_open(uint64_t host, const uint8_t *path, size_t n) { (void)host; (void)path; (void)n; return 0; }
int32_t platelet_direct_show(uint64_t host, uint32_t which, int32_t x, int32_t y, int32_t w, int32_t h) { (void)host; (void)which; (void)x; (void)y; (void)w; (void)h; return 0; }
void platelet_direct_hide(uint64_t host) { (void)host; }
#endif
