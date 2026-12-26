// Locks in the process that runs a web page, and starts it. WebKit and Chromium keep such processes
// in a sandbox made of user namespaces, which some systems, Ubuntu among them, refuse to programs
// they do not know. Landlock and seccomp are open to everyone.
//
// Installed as `WebKitWebProcess` it starts `WebKitWebProcess.page` beside it. `platelet-cage PROGRAM …`
// locks in any program the same way. `platelet-cage --engine PROGRAM …` is a wider cage for a whole
// browser engine, used for Chromium: it reaches the network and sees the reader's documents, since a
// page may be sent one, but nothing hidden in the home folder, where keys, passwords and settings lie.
// It writes only to the folders in PLATELET_CAGE_OWN, separated by colons.
// Of the desktop's message bus, through which any program can be started, it gets only what
// PLATELET_CAGE_BUS, a filtering proxy, lets through: the dialogs the reader answers, and notifications.
// The proxy's socket lies in PLATELET_CAGE_SOCKETS, whose path has to be short.
// PLATELET_CAGE_READ names more folders it may read, with colons between: its own program text, and lists of hosts.
//
// Inside, a page's process sees no file of the reader's, writes only to a cache folder of its own,
// opens no network connection (the engine's network process does that for it), and reaches no other
// program: of all sockets only the sound server answers.
#define _GNU_SOURCE
#include "../pkg/ui/linux/fault.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef __x86_64__
#error "The list of system calls below is for x86-64."
#endif

// Landlock, spelled out: the headers of older systems lack the newer parts.
struct ruleset { uint64_t fs, net, scope; };
struct __attribute__((packed)) path_rule { uint64_t access; int32_t fd; };
enum { EXECUTE = 1 << 0, READ_FILE = 1 << 2, READ_DIR = 1 << 3, IOCTL_DEV = 1 << 15 };
enum { LOOK = EXECUTE | READ_FILE | READ_DIR };

static bool loud;

static void allow(int rules, const char *path, uint64_t access) {
    int fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0) return;
    struct stat s;
    // Rights about folders cannot be given to a file.
    if (fstat(fd, &s) == 0 && !S_ISDIR(s.st_mode)) access &= EXECUTE | READ_FILE | 1 << 1 | 1 << 14 | IOCTL_DEV;
    struct path_rule r = { access, fd };
    if (syscall(SYS_landlock_add_rule, rules, 1, &r, 0) != 0 && loud) fprintf(stderr, "cage: rule for %s: %s\n", path, strerror(errno));
    close(fd);
}

static void in_home(int rules, const char *variable, const char *usual, const char *name, uint64_t access) {
    const char *base = variable ? getenv(variable) : NULL, *home = getenv("HOME");
    char path[4096];
    if (base && *base) snprintf(path, sizeof path, "%s/%s", base, name);
    else if (home && *home) snprintf(path, sizeof path, "%s/%s%s", home, usual, name);
    else return;
    allow(rules, path, access);
}

static void make_folder(char *path) {
    for (char *p = path + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(path, 0700); *p = '/'; }
    mkdir(path, 0700);
}

// False only when the kernel has Landlock and refuses it.
static bool close_files(const char *tree, bool engine) {
    long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, 1);
    if (abi < 1) { if (loud) fprintf(stderr, "cage: no Landlock here\n"); return true; }
    uint64_t all = (1 << 13) - 1;
    if (abi >= 2) all |= 1 << 13;
    if (abi >= 3) all |= 1 << 14;
    if (abi >= 5) all |= IOCTL_DEV;
    struct ruleset set = { all, abi >= 4 && !engine ? 3 : 0, abi >= 6 ? 3 : 0 };
    int rules = (int)syscall(SYS_landlock_create_ruleset, &set, abi >= 6 ? 24 : abi >= 4 ? 16 : 8, 0);
    if (rules < 0) return false;

    const char *system[] = { "/usr", "/lib", "/lib64", "/lib32", "/bin", "/sbin", "/opt", "/etc", "/sys", "/proc", "/run/host/fonts", "/var/cache/fontconfig", "/var/lib/fonts" };
    for (size_t i = 0; i < sizeof system / sizeof *system; i++) allow(rules, system[i], LOOK);
    allow(rules, tree, LOOK);
    // Graphics and shared memory.
    const char *devices[] = { "/dev/null", "/dev/zero", "/dev/full", "/dev/random", "/dev/urandom", "/dev/shm", "/dev/dri", "/dev/udmabuf", "/dev/kfd" };
    for (size_t i = 0; i < sizeof devices / sizeof *devices; i++) allow(rules, devices[i], all);
    DIR *dev = opendir("/dev");
    for (struct dirent *e; dev && (e = readdir(dev));) if (!strncmp(e->d_name, "nvidia", 6)) { char p[300]; snprintf(p, sizeof p, "/dev/%s", e->d_name); allow(rules, p, all); }
    if (dev) closedir(dev);
    // Fonts and how to draw them, and the key to the sound server.
    in_home(rules, NULL, "", ".fonts", LOOK);
    in_home(rules, "XDG_DATA_HOME", ".local/share/", "fonts", LOOK);
    // The few fonts of the strict setting, see fonts.sh.
    if (getenv("PLATELET_FONTS")) allow(rules, getenv("PLATELET_FONTS"), LOOK);
    in_home(rules, "XDG_CONFIG_HOME", ".config/", "fontconfig", LOOK);
    in_home(rules, "XDG_CACHE_HOME", ".cache/", "fontconfig", LOOK);
    in_home(rules, "XDG_CONFIG_HOME", ".config/", "pulse", LOOK);
    in_home(rules, "XDG_RUNTIME_DIR", ".", "pulse", READ_FILE | READ_DIR);
    const char *own = getenv(engine ? "PLATELET_CAGE_OWN" : "PLATELET_PAGE_CACHE");
    char *list = strdup(own ? own : ""), *rest = list;
    for (char *one; (one = strsep(&rest, ":"));) if (*one == '/') allow(rules, one, all);
    free(list);
    if (engine) {
        char *code = strdup(getenv("PLATELET_CAGE_READ") ? getenv("PLATELET_CAGE_READ") : ""), *left = code;
        for (char *one; (one = strsep(&left, ":"));) if (*one == '/') allow(rules, one, LOOK);
        free(code);
        // Names, cameras, microphones and screens.
        const char *more[] = { "/run/systemd/resolve", "/run/NetworkManager", "/run/udev", "/run/resolvconf", "/dev/snd", "/media", "/mnt", "/run/media", "/tmp/.X11-unix" };
        for (size_t i = 0; i < sizeof more / sizeof *more; i++) allow(rules, more[i], LOOK);
        allow(rules, "/dev/snd", all);
        dev = opendir("/dev");
        for (struct dirent *e; dev && (e = readdir(dev));) if (!strncmp(e->d_name, "video", 5) || !strncmp(e->d_name, "media", 5)) { char p[300]; snprintf(p, sizeof p, "/dev/%s", e->d_name); allow(rules, p, all); }
        if (dev) closedir(dev);
        const char *home = getenv("HOME");
        DIR *files = home ? opendir(home) : NULL;
        for (struct dirent *e; files && (e = readdir(files));) if (e->d_name[0] != '.') in_home(rules, NULL, "", e->d_name, READ_FILE | READ_DIR);
        if (files) closedir(files);
    }

    bool ok = syscall(SYS_landlock_restrict_self, rules, 0) == 0;
    close(rules);
    return ok;
}

#define DENY(call) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_##call, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)
#define LOAD(what) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, what))

#define START \
    LOAD(arch), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS), \
    LOAD(nr), BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS)

// Returns the end on which the kernel asks about `connect`.
static int close_network(bool engine) {
    struct sock_filter code[] = {
        START,
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_connect, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_USER_NOTIF),
        // Only sockets between programs of this computer. io_uring would open others past this list.
        DENY(io_uring_setup), DENY(io_uring_enter), DENY(io_uring_register),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, engine ? 0xFFFF : SYS_socket, 0, 3), LOAD(args[0]), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AF_UNIX, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog program = { sizeof code / sizeof *code, code };
    return (int)syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_NEW_LISTENER, &program);
}

// Comes last, since it takes away setting another list.
static bool close_calls(void) {
    struct sock_filter code[] = {
        START,
        // Looking into other programs, and corners of the kernel that no page needs.
        DENY(ptrace), DENY(process_vm_readv), DENY(process_vm_writev), DENY(process_madvise), DENY(pidfd_getfd), DENY(kcmp), DENY(bpf), DENY(perf_event_open),
        DENY(userfaultfd), DENY(add_key), DENY(request_key), DENY(keyctl), DENY(open_by_handle_at),
        DENY(mount), DENY(umount2), DENY(pivot_root), DENY(chroot), DENY(move_mount), DENY(fsopen), DENY(fsmount), DENY(open_tree),
        DENY(setns), DENY(unshare), DENY(init_module), DENY(finit_module), DENY(delete_module), DENY(kexec_load), DENY(reboot), DENY(swapon), DENY(swapoff),
        DENY(acct), DENY(quotactl), DENY(syslog), DENY(seccomp),
        // New namespaces through clone.
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 0, 4), LOAD(args[0]),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWNET | CLONE_NEWPID | CLONE_NEWIPC | CLONE_NEWUTS | CLONE_NEWCGROUP, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        // Its flags cannot be looked at. The C library does without it.
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone3, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS),
        // Typing into the terminal Platelet was started from.
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_ioctl, 0, 5), LOAD(args[1]), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, TIOCSTI, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, TIOCLINUX, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog program = { sizeof code / sizeof *code, code };
    return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) == 0;
}

static bool pass(int link, int fd) {
    char byte = 0, room[CMSG_SPACE(sizeof(int))] = { 0 };
    struct iovec one = { &byte, 1 };
    struct msghdr m = { .msg_iov = &one, .msg_iovlen = 1, .msg_control = room, .msg_controllen = sizeof room };
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c), &fd, sizeof fd);
    return sendmsg(link, &m, 0) == 1;
}

static int take(int link) {
    char byte, room[CMSG_SPACE(sizeof(int))];
    struct iovec one = { &byte, 1 };
    struct msghdr m = { .msg_iov = &one, .msg_iovlen = 1, .msg_control = room, .msg_controllen = sizeof room };
    int fd = -1;
    if (recvmsg(link, &m, MSG_CMSG_CLOEXEC) != 1) return -1;
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    if (c && c->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(c), sizeof fd);
    return fd;
}

static bool within(const char *path, const char *folder) {
    size_t n = folder ? strlen(folder) : 0;
    return n > 1 && !strncmp(path, folder, n) && path[n] == '/' && !strstr(path, "/../");
}

// Which programs may be reached: the sound server, and for an engine also the screen, the filtered
// message bus and its own sockets.
static bool welcome(const char *path, bool engine) {
    const char *run = getenv("XDG_RUNTIME_DIR");
    char want[4200];
    snprintf(want, sizeof want, "%s/pulse/native", run ? run : "/nonexistent");
    if (!strcmp(path, want)) return true;
    if (!engine) return false;
    snprintf(want, sizeof want, "%s/pipewire-0", run ? run : "/nonexistent");
    if (!strcmp(path, want) || within(path, "/tmp/.X11-unix")) return true;
    const char *screen = getenv("WAYLAND_DISPLAY");
    snprintf(want, sizeof want, "%s/%s", run ? run : "/nonexistent", screen ? screen : "-");
    if (screen && !strcmp(path, want)) return true;
    char *list = strdup(getenv("PLATELET_CAGE_OWN") ? getenv("PLATELET_CAGE_OWN") : ""), *rest = list;
    bool own = false;
    for (char *one; (one = strsep(&rest, ":"));) own |= within(path, one);
    free(list);
    return own;
}

// The process a thread belongs to.
static pid_t whole(pid_t thread) {
    char path[64], line[256];
    snprintf(path, sizeof path, "/proc/%d/status", thread);
    FILE *f = fopen(path, "re");
    int pid = -1;
    while (f && fgets(line, sizeof line, f)) if (sscanf(line, "Tgid: %d", &pid) == 1) break;
    if (f) fclose(f);
    return pid;
}

// Answers one `connect`. The connection is made here, on the asking program's own socket: it could
// change the address between a look at it and the kernel's own.
static void answer(int asks, bool engine) {
    struct seccomp_notif ask;
    struct seccomp_notif_resp reply;
    memset(&ask, 0, sizeof ask);
    memset(&reply, 0, sizeof reply);
    if (ioctl(asks, SECCOMP_IOCTL_NOTIF_RECV, &ask) != 0) return;
    reply.id = ask.id;
    reply.error = -EACCES;
    union { struct sockaddr any; struct sockaddr_un local; char room[sizeof(struct sockaddr_storage) + 1]; } to;
    memset(&to, 0, sizeof to);
    size_t n = ask.data.args[2] < sizeof to - 1 ? ask.data.args[2] : sizeof to - 1;
    struct iovec here = { &to, n }, there = { (void *)(uintptr_t)ask.data.args[1], n };
    pid_t pid = whole((pid_t)ask.pid);
    bool read = pid > 0 && process_vm_readv(pid, &here, 1, &there, 1, 0) == (ssize_t)n && ioctl(asks, SECCOMP_IOCTL_NOTIF_ID_VALID, &ask.id) == 0;
    bool local = to.any.sa_family == AF_UNIX;
    // X11's library tries the socket's file next only after this answer.
    if (local && !to.local.sun_path[0]) reply.error = -ECONNREFUSED;
    if (read && (local ? to.local.sun_path[0] && welcome(to.local.sun_path, engine) : engine)) {
        int who = (int)syscall(SYS_pidfd_open, pid, 0);
        int fd = who < 0 ? -1 : (int)syscall(SYS_pidfd_getfd, who, (int)ask.data.args[0], 0);
        if (fd < 0) reply.error = -errno;
        else reply.error = connect(fd, &to.any, (socklen_t)n) == 0 ? 0 : -errno;
        if (fd >= 0) close(fd);
        if (who >= 0) close(who);
    } else if (loud && local) fprintf(stderr, "cage: no connection to %s%s\n", to.local.sun_path[0] ? "" : "@", to.local.sun_path[0] ? to.local.sun_path : to.local.sun_path + 1);
    ioctl(asks, SECCOMP_IOCTL_NOTIF_SEND, &reply);
}

// Starts the proxy in PLATELET_CAGE_BUS. It ends when the end returned closes, so with this process.
static int filter_bus(void) {
    const char *proxy = getenv("PLATELET_CAGE_BUS"), *bus = getenv("DBUS_SESSION_BUS_ADDRESS"), *own = getenv("PLATELET_CAGE_SOCKETS");
    char usual[300], socket_path[4096], address[4200], number[32];
    int ends[2];
    if (!bus || !*bus) { snprintf(usual, sizeof usual, "unix:path=%s/bus", getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "/nonexistent"); bus = usual; }
    snprintf(socket_path, sizeof socket_path, "%s/bus-%d", own ? own : "/nonexistent", getpid());
    snprintf(address, sizeof address, "unix:path=%s", socket_path);
    if (proxy && *proxy && own && pipe2(ends, O_CLOEXEC) == 0) {
        snprintf(number, sizeof number, "--fd=%d", ends[1]);
        pid_t p = fork();
        if (p == 0) {
            fcntl(ends[1], F_SETFD, 0);
            execl(proxy, proxy, number, bus, socket_path, "--filter", "--talk=org.freedesktop.portal.Desktop", "--talk=org.freedesktop.Notifications", "--talk=org.freedesktop.ScreenSaver", (char *)NULL);
            _exit(127);
        }
        close(ends[1]);
        char ready;
        if (p > 0 && read(ends[0], &ready, 1) == 1) { setenv("DBUS_SESSION_BUS_ADDRESS", address, 1); return ends[0]; }
        close(ends[0]);
    }
    setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent", 1);
    return -1;
}

// Writes down that the page or the other engine crashed, if somebody asked for such reports. See fault.c.
static void report(int sig, int from, bool engine) {
    if (sig != SIGSEGV && sig != SIGBUS && sig != SIGILL && sig != SIGFPE && sig != SIGABRT && sig != SIGTRAP && sig != SIGSYS) return;
    char folder[3000], path[3100], text[4000];
    if (!fault_folder(folder, sizeof folder)) return;
    ssize_t n = from >= 0 ? read(from, text, sizeof text) : 0;
    if (n <= 0) n = snprintf(text, sizeof text, "part %s\nsignal %d\n", engine ? "calls engine" : "page", sig);
    snprintf(path, sizeof path, "%s/crash-%022lld-%010d", folder, (long long)time(NULL), (int)getpid());
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    ssize_t done = write(fd, text, (size_t)n); (void)done;
    close(fd);
}

static pid_t page;
static void pass_on(int sig) { if (page > 0) kill(page, sig); }

int main(int argc, char **argv) {
    loud = getenv("PLATELET_CAGE_LOG") != NULL;
    // Started with these closed, our own sockets would take their numbers.
    for (int fd = open("/dev/null", O_RDWR); fd >= 0; fd = open("/dev/null", O_RDWR)) if (fd > 2) { close(fd); break; }
    char self[4096], program[4200], tree[4096];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n < 0) return 126;
    self[n] = 0;
    const char *name = strrchr(self, '/') + 1;
    char **args = argv;
    bool engine = false;
    int bus = -1;
    if (!strcmp(name, "platelet-cage")) {
        engine = argc > 2 && !strcmp(argv[1], "--engine");
        if (argc < 2) return 126;
        args = argv + (engine ? 2 : 1);
        if (!realpath(args[0], program)) return 126;
        snprintf(tree, sizeof tree, "%s", program);
        *strrchr(tree, '/') = 0;
    } else {
        snprintf(program, sizeof program, "%s.page", self);
        // The tree is `usr`, and this is usr/lib/ARCH/webkit2gtk-4.1/WebKitWebProcess.
        snprintf(tree, sizeof tree, "%s", self);
        for (int i = 0; i < 4; i++) { char *cut = strrchr(tree, '/'); if (cut && cut != tree) *cut = 0; }
    }

    char own[4096];
    const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    snprintf(own, sizeof own, "%s%s/platelet/page", cache && *cache ? cache : home ? home : "/nonexistent", cache && *cache ? "" : "/.cache");
    make_folder(own);
    setenv("PLATELET_PAGE_CACHE", own, 1);
    setenv("MESA_SHADER_CACHE_DIR", own, 1);
    // The other engine has set its own: what it may write to is a list there.
    if (!engine) setenv("TMPDIR", own, 1);
    // Beside the page's program lies a small library that puts films there while they play.
    char *cut = strrchr(self, '/');
    char films[4200];
    snprintf(films, sizeof films, "%.*s/films.so", (int)(cut - self), self);
    if (!engine && access(films, R_OK) == 0) setenv("LD_PRELOAD", films, 1);
    setenv("__GL_SHADER_DISK_CACHE_PATH", own, 1);
    if (getenv("GST_REGISTRY_1_0")) { char r[4200]; snprintf(r, sizeof r, "%s/media-plugins.bin", own); setenv("GST_REGISTRY_1_0", r, 1); }

    if (engine) {
        // Whatever the browser had open is no business of Chromium's.
        close_range(3, ~0U, 0);
        bus = filter_bus();
    }
    // The page may open no files, so it says through this where it crashed.
    int fault[2] = { -1, -1 };
    char number[16];
    if (!engine && pipe2(fault, O_CLOEXEC | O_NONBLOCK) == 0) {
        snprintf(number, sizeof number, "%d", fault[1]);
        setenv("PLATELET_FAULT_FD", number, 1);
    } else unsetenv("PLATELET_FAULT_FD");
    int link[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, link) != 0) return 126;
    pid_t parent = getpid();
    page = fork();
    if (page < 0) return 126;
    if (page == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent) _exit(126);
        if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 || !close_files(tree, engine)) _exit(126);
        int asks = close_network(engine);
        if (asks < 0 || !pass(link[1], asks) || !close_calls()) { fprintf(stderr, "cage: %s\n", strerror(errno)); _exit(126); }
        close(asks);
        if (fault[1] >= 0) fcntl(fault[1], F_SETFD, 0);
        execv(program, args);
        fprintf(stderr, "cage: %s: %s\n", program, strerror(errno));
        _exit(127);
    }
    close(link[1]);
    signal(SIGTERM, pass_on);
    signal(SIGINT, pass_on);
    // What was opened for the page is not ours to hold: the engine notices its end by it.
    int asks = take(link[0]);
    close_range(3, ~0U, CLOSE_RANGE_CLOEXEC);
    DIR *open_ones = opendir("/proc/self/fd");
    for (struct dirent *e; open_ones && (e = readdir(open_ones));) { int fd = atoi(e->d_name); if (fd > 2 && fd != asks && fd != bus && fd != fault[0] && fd != dirfd(open_ones)) close(fd); }
    if (open_ones) closedir(open_ones);
    int status = 0;
    while (asks >= 0) {
        // The end of the page's process closes the other side.
        struct pollfd { int fd; short events, revents; } wait_for = { asks, 1, 0 };
        long got = syscall(SYS_poll, &wait_for, 1, -1);
        if (got < 0 && errno == EINTR) continue;
        if (got < 1 || !(wait_for.revents & 1)) break;
        answer(asks, engine);
    }
    while (waitpid(page, &status, 0) < 0 && errno == EINTR) { }
    if (bus >= 0) unlink(getenv("DBUS_SESSION_BUS_ADDRESS") + strlen("unix:path="));
    if (WIFSIGNALED(status)) report(WTERMSIG(status), fault[0], engine);
    if (WIFSIGNALED(status)) { signal(WTERMSIG(status), SIG_DFL); prctl(PR_SET_DUMPABLE, 0); raise(WTERMSIG(status)); }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
