#pragma once
#include "window_stream.h"
#include <string.h>
// Accessed on the viewer UI thread only. Collapse only adjacent motion events.
typedef struct {
    StreamInput items[128];
    int count;
} StreamEvents;
static inline void stream_push(StreamEvents *q, StreamInput e) {
    if (e.kind == 1 && q->count && q->items[q->count - 1].kind == 1)
        q->count--;
    if (q->count == 128) {
        q->count = 1;
        q->items[0] = (StreamInput){7, 0, 0, 0};
    }
    q->items[q->count++] = e;
}
static inline int stream_drain(StreamEvents *q, StreamInput *out, int capacity) {
    int n = q->count < capacity ? q->count : capacity;
    memcpy(out, q->items, n * sizeof(*out));
    q->count -= n;
    memmove(q->items, q->items + n, q->count * sizeof(*out));
    return n;
}
