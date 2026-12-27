// Pictures of a page in full screen go to the desktop without leaving the graphics card. See direct.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

void direct_listen(const char *folder);        // opens the door the window comes through
void direct_set(bool on, void (*go)(void));    // `go` is called when the next picture may come
void direct_begin(int w, int h);               // the page is about to be drawn, for this size
int direct_end(void);                          // which picture that gave, or -1
bool direct_read(uint8_t *to, int w, int h);   // the last one again, in memory: WebKit has none of it there
bool direct_on(void);
void direct_plain(bool begins);                 // the page is about to be drawn into memory, or was
