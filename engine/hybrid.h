// The way to a phone by QR code (CTAP 2.2, part 11.5), as far as it is mathematics: what the code says, which
// Bluetooth message answers it, and the handshake and sealing of what goes through the tunnel. Nothing here
// talks to anybody.
#pragma once
#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct Hybrid Hybrid;
Hybrid *hybrid_new(void);
void hybrid_free(Hybrid *h);
// The text of the code after "FIDO:/", all digits.
char *hybrid_digits(const Hybrid *h, bool make, gint64 now);
// Whether these 20 bytes come from a phone that has read this very code. Then it is known where to connect.
bool hybrid_heard(Hybrid *h, const uint8_t advert[20]);
// The server's name and the path there. Of a phone's server only its number is sent, and a name is made from it.
char *hybrid_host(const Hybrid *h);
char *hybrid_path(const Hybrid *h);
// The first message to the phone, and what comes back. After that the two sides are sure of each other.
GByteArray *hybrid_hello(Hybrid *h);
bool hybrid_answer(Hybrid *h, const uint8_t *d, gsize n);
GByteArray *hybrid_seal(Hybrid *h, const uint8_t *d, gsize n);
GByteArray *hybrid_open(Hybrid *h, const uint8_t *d, gsize n);
// Takes the phone's description of itself out of its first sealed message.
GByteArray *hybrid_info(const uint8_t *d, gsize n);
char *hybrid_domain(unsigned number);
