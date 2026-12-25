// Checks who may speak for which site. Built and run by hand, with the flags of `build.sh`:
//   cc -std=gnu17 keys_test.c ../keyway.c ../policy.c -o keys_test $(pkg-config --cflags --libs webkit2gtk-4.1) && ./keys_test
#include "../keys.c"
#include <stdio.h>

static int bad;

static void origin(const char *page, const char *want) {
    char *host = NULL, *got = origin_of(page, &host);
    if (g_strcmp0(got, want)) { printf("FAILED %s: %s, not %s\n", page, got ? got : "none", want ? want : "none"); bad++; }
    g_free(got); g_free(host);
}

static void site(const char *host, const char *site, bool want) {
    if (speaks_for(host, site) != want) { printf("FAILED %s for %s\n", host, site); bad++; }
}

int main(void) {
    origin("https://example.com/a?b#c", "https://example.com");
    origin("https://example.com:8443/", "https://example.com:8443");
    origin("https://example.com:443/", "https://example.com");
    origin("https://example.com@evil.example/", "https://evil.example");
    origin("http://localhost:80/", "http://localhost");
    origin("http://shop.localhost:3000/", "http://shop.localhost:3000");
    origin("http://example.com/", NULL);
    origin("http://localhost.example.com/", NULL);
    origin("https://127.0.0.1/", NULL);
    origin("https://[::1]/", NULL);
    origin("about:blank", NULL);
    origin("blob:https://example.com/1", NULL);
    origin("data:text/html,x", NULL);
    origin("file:///etc/passwd", NULL);
    origin(NULL, NULL);
    site("example.com", "example.com", true);
    site("login.example.com", "example.com", true);
    site("a.b.example.co.uk", "example.co.uk", true);
    site("example.co.uk", "co.uk", false);
    site("example.com", "com", false);
    site("me.github.io", "github.io", false);
    site("example.com", "login.example.com", false);
    site("badexample.com", "example.com", false);
    site("example.com", "ample.com", false);
    site("example.com", ".example.com", false);
    site("example.com", ".com", false);
    site("example.com", "", false);
    site("a.localhost", "localhost", false);
    puts(bad ? "keys: FAILED" : "keys: ok");
    return bad != 0;
}
