// Leaves a small report when this program crashes, for a person who asked for that.
//
// The folder `crashes` beside Platelet's data exists only while crash reports are switched on. Without it nothing
// is written. A report holds the program's part, the signal, and the places in the code as library+offset. It
// never holds memory, addresses of pages, or paths, as these can tell what somebody was reading.
//
// Only calls that are safe inside a signal handler are used there, with two exceptions: backtrace() is safe once
// it has run before, and dladdr() could wait for a lock that the crashed thread holds. The alarm ends that wait.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <execinfo.h>
#include <fcntl.h>
#include <link.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef FAULT_PART
#define FAULT_PART "window"
// Only once a window opens, as the language's own handlers come first and stay behind this one.
#define FAULT_CALLED
#endif

#ifndef FAULT_FOLDER_ONLY
enum { FRAMES = 32, ROOM = 4000 };
static const int kinds[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP, SIGSYS };
enum { KINDS = sizeof kinds / sizeof *kinds };
static struct sigaction before[KINDS];
static char folder[3000];
// The page's process may open no files. It hands its report to the cage around it.
static int pipe_end = -1;
static volatile sig_atomic_t busy;
static char text[ROOM];
static size_t used;

static void put(const char *s) { while (*s && used < sizeof text - 1) text[used++] = *s++; }
static void put_number(uint64_t n, unsigned base) {
    char d[24]; int i = 23; d[i] = 0;
    do { d[--i] = "0123456789abcdef"[n % base]; n /= base; } while (n);
    put(d + i);
}

// The id the linker gave the library, by which its symbols are found again.
static void put_build(const ElfW(Ehdr) *head) {
    if (memcmp(head->e_ident, ELFMAG, SELFMAG) != 0) return;
    const char *base = (const char *)head;
    const ElfW(Phdr) *p = (const void *)(base + head->e_phoff);
    uintptr_t low = UINTPTR_MAX;
    for (int i = 0; i < head->e_phnum; i++) if (p[i].p_type == PT_LOAD && p[i].p_vaddr < low) low = p[i].p_vaddr;
    for (int i = 0; i < head->e_phnum; i++) {
        if (p[i].p_type != PT_NOTE) continue;
        const char *at = base + (p[i].p_vaddr - low), *end = at + p[i].p_memsz;
        while (at + sizeof(ElfW(Nhdr)) <= end) {
            const ElfW(Nhdr) *n = (const void *)at;
            const unsigned char *desc = (const unsigned char *)at + sizeof *n + ((n->n_namesz + 3) & ~3u);
            if (n->n_type == NT_GNU_BUILD_ID && n->n_namesz == 4 && n->n_descsz <= 32 && (const char *)desc + n->n_descsz <= end) {
                put(" ");
                for (unsigned k = 0; k < n->n_descsz; k++) { char two[3] = { "0123456789abcdef"[desc[k] >> 4], "0123456789abcdef"[desc[k] & 15], 0 }; put(two); }
                return;
            }
            at = (const char *)desc + ((n->n_descsz + 3) & ~3u);
        }
    }
}

static void write_down(int sig) {
    put("part " FAULT_PART "\nsignal "); put_number((unsigned)sig, 10); put("\n");
    void *at[FRAMES];
    int n = backtrace(at, FRAMES);
    for (int i = 0; i < n; i++) {
        Dl_info in;
        if (!dladdr(at[i], &in) || !in.dli_fbase) { put("at ?\n"); continue; }
        const char *name = in.dli_fname ? strrchr(in.dli_fname, '/') : NULL;
        put("at "); put(name ? name + 1 : in.dli_fname && *in.dli_fname ? in.dli_fname : "?");
        put("+0x"); put_number((uintptr_t)at[i] - (uintptr_t)in.dli_fbase, 16);
        put_build(in.dli_fbase);
        put("\n");
    }
    int fd = pipe_end;
    if (fd < 0) {
        struct timespec now; clock_gettime(CLOCK_REALTIME, &now);
        // The name is written behind the folder's, digit by digit from the end, as snprintf is not safe here.
        char *end = folder + strlen(folder) + 40;
        *end = 0;
        for (unsigned p = (unsigned)getpid(), i = 0; i < 10; i++, p /= 10) *--end = (char)('0' + p % 10);
        *--end = '-';
        uint64_t t = (uint64_t)now.tv_sec;
        for (int i = 0; i < 21; i++, t /= 10) *--end = (char)('0' + t % 10);
        memcpy(end - 8, "/crash-0", 8);
        // Without the folder this fails, and that is the switch.
        fd = open(folder, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    }
    if (fd >= 0) { ssize_t done = write(fd, text, used); (void)done; }
}

static void on_fault(int sig, siginfo_t *info, void *context) {
    if (!busy) { busy = 1; alarm(5); write_down(sig); alarm(0); }
    // On to whoever was there first, or to the usual end.
    for (int i = 0; i < KINDS; i++) {
        if (kinds[i] != sig) continue;
        sigaction(sig, &before[i], NULL);
        if (before[i].sa_flags & SA_SIGINFO) { before[i].sa_sigaction(sig, info, context); return; }
        if (before[i].sa_handler != SIG_DFL && before[i].sa_handler != SIG_IGN) { before[i].sa_handler(sig); return; }
        signal(sig, SIG_DFL);
        raise(sig);
    }
}

static void watch(void) {
    // A stack that ran over has no room left for the handler.
    static char spare[65536];
    stack_t now;
    if (sigaltstack(NULL, &now) == 0 && (now.ss_flags & SS_DISABLE)) sigaltstack(&(stack_t){ .ss_sp = spare, .ss_size = sizeof spare }, NULL);
    void *first[2];
    backtrace(first, 2);
    struct sigaction a = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO | SA_ONSTACK };
    sigemptyset(&a.sa_mask);
    for (int i = 0; i < KINDS; i++) sigaction(kinds[i], &a, &before[i]);
}

#endif

#ifdef FAULT_PIPE
__attribute__((constructor)) static void fault_start(void) {
    const char *fd = getenv("PLATELET_FAULT_FD");
    if (!fd) return;
    pipe_end = atoi(fd);
    unsetenv("PLATELET_FAULT_FD");
    if (pipe_end > 2 && fcntl(pipe_end, F_SETFD, FD_CLOEXEC) == 0) watch();
}
#else
#include "fault.h"
bool fault_folder(char *to, size_t room) {
    const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME"), *profile = getenv("PLATELET_PROFILE");
    if (!(data && *data) && !(home && *home)) return false;
    bool named = profile && *profile && *profile != '-' && strlen(profile) <= 30;
    for (const char *c = profile; named && *c; c++) if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-')) named = false;
    int n = snprintf(to, room, "%s%s/platelet%s%s/crashes", data && *data ? data : home, data && *data ? "" : "/.local/share", named ? "-" : "", named ? profile : "");
    return n > 0 && (size_t)n + 48 < room;
}
#ifndef FAULT_FOLDER_ONLY
#ifdef FAULT_CALLED
void blood_linux_fault_start(void);
void blood_linux_fault_start(void) {
    static bool done;
    if (done) return;
    done = true;
#else
__attribute__((constructor)) static void fault_start(void) {
#endif
    if (fault_folder(folder, sizeof folder)) watch();
}
#endif
#endif
