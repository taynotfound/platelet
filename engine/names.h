// Encrypted DNS (RFC 8484). WebKit cannot do it itself, so it is given a proxy of ours on this machine:
// that looks names up over HTTPS, connects, and passes the bytes along unread.
#pragma once
#include <gio/gio.h>
#include <stdbool.h>
// Starts the relay, once, and gives its address, such as socks5://127.0.0.1:41234, or NULL. `server` is
// an address with a number for a host, https://1.1.1.1/dns-query, as its own name could not be looked up.
const char *names_way(const char *server);
// Another server from now on; what was learned from the last one is forgotten.
void names_ask(const char *server);
// A file with hosts of trackers, see lists.h, or "". Names that only lead to one of them are not found.
void names_block(const char *list);
// Hosts that stay with the system: this machine and the network at home.
extern const char *const names_home[];
// Connects to `host` by itself: its name goes to the server above, or is looked up by the system when there
// is none. Waits, so not for the main thread. `known_host` tells a missing host from one that does not answer.
GSocketConnection *names_connect(const char *host, guint16 port, bool *known_host);
