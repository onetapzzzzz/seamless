#pragma once
#include "mouse.h"
#include <stdint.h>
static inline int edge_distance(int side, int x, int y, int w, int h) {
    switch (side) {
    case EDGE_LEFT:
        return x;
    case EDGE_RIGHT:
        return w - 1 - x;
    case EDGE_TOP:
        return y;
    default:
        return h - 1 - y;
    }
}
static inline int edge_fraction(int edge, int x, int y, int w, int h) {
    int v = edge <= EDGE_RIGHT ? y : x, n = edge <= EDGE_RIGHT ? h : w;
    return n < 2 ? 0 : (int)((int64_t)v * 65535 / (n - 1));
}
static inline void edge_return(int side, int along, int w, int h, int *x, int *y) {
    *x = (int)((int64_t)(w - 1) * along / 65535);
    *y = (int)((int64_t)(h - 1) * along / 65535);
    switch (side) {
    case EDGE_LEFT:
        *x = 12;
        break;
    case EDGE_RIGHT:
        *x = w - 13;
        break;
    case EDGE_TOP:
        *y = 12;
        break;
    case EDGE_BOTTOM:
        *y = h - 13;
        break;
    }
}
