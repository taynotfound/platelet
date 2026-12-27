// The player in the desktop's panel and the media keys. See song.c.
#pragma once
#include <webkit2/webkit2.h>

// What song.js in tab `view` said. Keeps `reply` until there is something to do, and is false if it did not.
bool song_say(int view, bool alone, const char *text, WebKitScriptMessageReply *reply);
void song_gone(int view); // the tab was closed or put to sleep
