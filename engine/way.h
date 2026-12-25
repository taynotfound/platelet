// The way out: a connection that goes through the reader's proxy, or encrypted DNS, when there is one.
#pragma once
#include <libsoup/soup.h>
#include <stdbool.h>
#include "names.h"

// An extension handles the connection, and `file` has the address of its relay (steer.h). If it cannot be read,
// nothing is sent.
static inline void use_door(const char *file) {
    char *to = NULL;
    if (!g_file_get_contents(file, &to, NULL, NULL)) to = g_strdup("socks5://127.0.0.1:9");
    g_setenv("PLATELET_PROXY", to, TRUE);
    g_free(to);
}

static inline SoupSession *new_session(guint timeout, const char *name) {
    SoupSession *s = soup_session_new_with_options("timeout", timeout, "user-agent", name, NULL);
    const char *proxy = g_getenv("PLATELET_PROXY");
    const char *names = g_getenv("PLATELET_DNS");
    bool own = proxy && *proxy;
    if (!own && names && *names) { proxy = names_way(names); if (!proxy) proxy = "socks5://127.0.0.1:9"; }
    if (proxy && *proxy) {
        GProxyResolver *way = g_simple_proxy_resolver_new(proxy, own ? NULL : (char **)names_home);
        soup_session_set_proxy_resolver(s, way);
        g_object_unref(way);
    }
    return s;
}
