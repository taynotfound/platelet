// What the web engine and the window tell each other about pictures on the graphics card. Used by both.
#pragma once
#include <stdint.h>

#define DIRECT_PICTURES 4
enum {
    DIRECT_PICTURE = 1, // engine: here is picture `which`; its DMA-BUF comes along
    DIRECT_SEEN,        // window: the desktop has taken it, the next one may come
    DIRECT_FREE,        // window: nobody looks at it any more
};
typedef struct {
    uint32_t kind, which, w, h, stride, offset, format, spare;
    uint64_t layout;
} DirectNote;
