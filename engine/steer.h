// The relay for extensions that send the browser's traffic through proxies. WebKit knows one proxy without a
// login, and these services use many, with logins, chosen for each host. So WebKit talks to this relay on
// this machine, and the relay asks the extension for the way of every single connection. What it cannot get
// an answer for is not connected: nothing here falls back to a direct connection by itself.
#pragma once
#include <gio/gio.h>
#include <stdbool.h>

// Who a connection belongs to. Each has a name of its own at the door.
enum { STEER_WEB, STEER_ALONE, STEER_OWN, STEER_APP, STEER_KINDS };
enum { HOP_DIRECT, HOP_HTTP, HOP_HTTPS, HOP_SOCKS5, HOP_SOCKS4 };
enum { WAY_FAIL, WAY_DIRECT, WAY_HOPS, WAY_SCRIPT };

typedef struct { int kind; char *host, *user, *pass, *header; guint16 port; } SteerHop;
SteerHop *steer_hop(const char *kind, const char *host, int port); // NULL for what cannot be used
void steer_hop_free(gpointer hop);

// A question of one connection. It is asked on the main thread, which may answer at any later time.
typedef struct {
    guint id;
    int who;
    char *host;              // where the connection goes
    guint16 port;
    // Set when a proxy wants a login; otherwise the question is which way to go.
    char *proxy, *realm;
    guint16 proxy_port;
    bool secure;
    int tries;
    int refs, way;           // the rest is the relay's
    guint epoch;
    GPtrArray *hops;
    char *user, *pass;
    bool done;
} SteerAsk;

typedef struct {
    void (*ask)(SteerAsk *a);
    // How a connection through a proxy ended: `error` is NULL when it stands.
    void (*told)(guint id, const char *host, guint16 port, const char *error);
} SteerHost;

void steer_start(const SteerHost *host, const char *folder);
// The relay's address with a login for `who`. Starts it; if that fails, an address where nobody answers.
const char *steer_way(int who);
const char *steer_door(void);         // a file with the address for Platelet's other programs, once started
const char *steer_app_way(void);      // the same as an HTTP proxy, for the engine for calls
void steer_script(const char *text);  // the script that WAY_SCRIPT runs, or NULL
void steer_answer(SteerAsk *a, int way, GPtrArray *hops);     // takes `hops`
void steer_login(SteerAsk *a, const char *user, const char *pass); // NULL: no login
SteerAsk *steer_ref(SteerAsk *a);
void steer_unref(SteerAsk *a);
void steer_cut(void);                 // ends what is connected, but for the extension's own
void steer_forget(void);              // logins that proxies took
