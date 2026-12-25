// CTAPHID: how messages to a security key are cut into USB reports.
#pragma once
#include "ctap.h"

// `stop` is a file descriptor that becomes readable when all is called off.
Link *usb_link(int fd, size_t in, size_t out, int stop);
// Gets a channel of our own on the key. Gives LINK_OK, LINK_GONE or LINK_STOPPED.
int usb_start(Link *l);
void usb_free(Link *l);
