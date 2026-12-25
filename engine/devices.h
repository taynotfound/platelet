// Everything of `platelet-key` that reaches out of its process: security keys, Bluetooth and the servers
// that connect phones. Tests put another file in the place of `devices.c`.
#pragma once
#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

// `locked`: it is there, but may not be opened. `model` is then what a udev rule can know it by.
typedef struct { char *path, model[16]; size_t in, out; bool locked; } Device;

GPtrArray *devices_usb(void);
int devices_open(const char *path);

// Calls back with the 20 bytes phones send out, until `devices_deaf`. Gives NULL, or why it cannot listen.
const char *devices_listen(void (*heard)(const uint8_t advert[20], void *u), void *u);
void devices_deaf(void);
// The address of the server called `host`, without a path.
char *devices_server(const char *host);

// Reads a HID report descriptor: whether this is a security key, and how long its reports are.
bool device_is_key(const uint8_t *d, size_t n, size_t *in, size_t *out);
