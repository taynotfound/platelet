// For tests only, loaded ahead of the engine: adds the certificate named in GUARD_CA to those of the system, so
// that the test server can speak HTTPS. The engine itself has no such switch.
#include <dlfcn.h>
#include <stdlib.h>

int gnutls_x509_trust_list_add_system_trust(void *list, unsigned flags, unsigned verify) {
    // The library is loaded for GLib's module alone, so it has to be asked for by name.
    void *lib = dlopen("libgnutls.so.30", RTLD_LAZY);
    int (*real)(void *, unsigned, unsigned) = dlsym(lib, "gnutls_x509_trust_list_add_system_trust");
    int (*more)(void *, const char *, const char *, int, unsigned, unsigned) = dlsym(lib, "gnutls_x509_trust_list_add_trust_file");
    int n = real(list, flags, verify);
    const char *file = getenv("GUARD_CA");
    if (file && more) more(list, file, NULL, 1, flags, verify);
    return n;
}
