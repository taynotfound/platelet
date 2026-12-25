// The way to a phone: a code for its camera, its answer by Bluetooth, and a tunnel through a server that the
// phone names. Only one at a time.
#pragma once
#include "ctap.h"

typedef struct {
    void (*say)(const char *line);        // `qr WIDTH CELLS`, `near HOST`, or `fail TEXT`, which is the end
    void (*open)(Link *l);                // the phone is there; `l` is for another thread
} PhoneTalk;

void phone_start(bool make, const PhoneTalk *t);
// Ends the question the phone is at, from any thread.
void phone_drop(void);
// Tells the phone that this was all, once nobody asks it any more. False when there is no phone to tell.
bool phone_end(void);
