// Writes down every name looked up and every address connected to, by all processes. TESTCA adds a certificate authority.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static void put(const char *kind, const char *what) { char b[500]; int k = snprintf(b, sizeof b, "%s %s %s\n", program_invocation_short_name, kind, what); const char *to = getenv("LEAK"); int f = to ? open(to, O_WRONLY | O_CREAT | O_APPEND, 0600) : -1; if (f >= 0) { if (write(f, b, k)) {} close(f); } }
static void addr(const char *kind, const struct sockaddr *a) {
    char t[80], b[120]; if (!a) return;
    if (a->sa_family == AF_INET) { const struct sockaddr_in *i = (void *)a; inet_ntop(AF_INET, &i->sin_addr, t, 80); snprintf(b, 120, "%s:%d", t, ntohs(i->sin_port)); put(kind, b); }
    if (a->sa_family == AF_INET6) { const struct sockaddr_in6 *i = (void *)a; inet_ntop(AF_INET6, &i->sin6_addr, t, 80); snprintf(b, 120, "[%s]:%d", t, ntohs(i->sin6_port)); put(kind, b); }
}
int getaddrinfo(const char *n, const char *s, const struct addrinfo *h, struct addrinfo **r) { if (!h || !(h->ai_flags & AI_NUMERICHOST)) put("name", n ? n : "-"); return ((int (*)(const char *, const char *, const struct addrinfo *, struct addrinfo **))dlsym(RTLD_NEXT, "getaddrinfo"))(n, s, h, r); }
static int dgram(int f) { int t = 0; socklen_t n = sizeof t; return !getsockopt(f, SOL_SOCKET, SO_TYPE, &t, &n) && t == SOCK_DGRAM; }
static void sent(int f) { struct sockaddr_storage a; socklen_t n = sizeof a; if (dgram(f) && !getpeername(f, (void *)&a, &n)) addr("packet", (void *)&a); }
ssize_t send(int f, const void *b, size_t n, int x) { sent(f); return ((ssize_t (*)(int, const void *, size_t, int))dlsym(RTLD_NEXT, "send"))(f, b, n, x); }
ssize_t sendmsg(int f, const struct msghdr *m, int x) { if (m && m->msg_name) addr("send", m->msg_name); else sent(f); return ((ssize_t (*)(int, const struct msghdr *, int))dlsym(RTLD_NEXT, "sendmsg"))(f, m, x); }
int sendmmsg(int f, struct mmsghdr *m, unsigned n, int x) { if (n && m->msg_hdr.msg_name) addr("send", m->msg_hdr.msg_name); else sent(f); return ((int (*)(int, struct mmsghdr *, unsigned, int))dlsym(RTLD_NEXT, "sendmmsg"))(f, m, n, x); }
int connect(int f, const struct sockaddr *a, socklen_t n) { addr(dgram(f) ? "aim" : "connect", a); return ((int (*)(int, const struct sockaddr *, socklen_t))dlsym(RTLD_NEXT, "connect"))(f, a, n); }
ssize_t sendto(int f, const void *b, size_t n, int x, const struct sockaddr *a, socklen_t m) { if (a) addr("send", a); else sent(f); return ((ssize_t (*)(int, const void *, size_t, int, const struct sockaddr *, socklen_t))dlsym(RTLD_NEXT, "sendto"))(f, b, n, x, a, m); }
void *g_tls_backend_get_default_database(void *b) {
    const char *ca = getenv("TESTCA");
    if (ca) { static void *db; void *(*make)(const char *, void **) = dlsym(RTLD_DEFAULT, "g_tls_file_database_new"); void *(*ref)(void *) = dlsym(RTLD_DEFAULT, "g_object_ref"); if (!db && make) db = make(ca, NULL); if (db) return ref(db); }
    return ((void *(*)(void *))dlsym(RTLD_NEXT, "g_tls_backend_get_default_database"))(b);
}
