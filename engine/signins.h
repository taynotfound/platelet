#pragma once
#include <stdbool.h>
#include <webkit2/webkit2.h>
// Handles the two lines of signins.c. `tell` gets the answers, in the main thread.
bool signins_line(const char *verb, const char *rest, WebKitCookieManager *to, void (*tell)(const char *line));
