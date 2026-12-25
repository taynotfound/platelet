// Draws a QR code: letters first, digits after them.
#pragma once
#include <stdbool.h>

enum { QR_WIDEST = 41 };
// `letters` may hold 0-9 A-Z and $%*+-./: and space. Gives the width, and in `cells` that many rows of that many
// cells, true for black; or 0 when it does not fit, which takes over 200 digits.
int qr_draw(const char *letters, const char *digits, bool cells[QR_WIDEST * QR_WIDEST]);
