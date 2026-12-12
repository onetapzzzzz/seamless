// Desktop-independent geometry. Input coordinates are in the overlay's drawing space.
#pragma once
#include "magnet.h"

typedef struct {
    double x, y, distance, radius;
} MorphPlacement;

typedef struct {
    double points[20]; // Start and three cubic segments. The icon covers the end cap.
    double alpha, width, highlight;
} MagneticMorphRenderer;

static inline double morph_smooth(double t) {
    t = fmax(0, fmin(1, t));
    return t*t*t*(10 + t*(6*t - 15));
}

// Sample the visible contour at both shoulders of the join, once per icon.
static inline double morph_inset(const uint8_t *rgba, int edge) {
    int furthest = 0;
    for (int cross = 12; cross <= 20; cross++) {
        int depth = 0;
        for (; depth < 16; depth++) {
            int axial = (edge == 2 || edge == 4) ? 31-depth : depth;
            int x = edge <= 2 ? axial : cross;
            int y = edge <= 2 ? cross : axial;
            if (rgba[4*(y*32+x)+3] >= 100)
                break;
        }
        if (depth > furthest)
            furthest = depth;
    }
    return furthest;
}

static inline int morph_frame(MagneticMorphRenderer *frame, double ax, double ay,
                              double nx, double ny, double distance, double iconRadius,
                              double inset, const Magnet *spring) {
    double gap = fmax(0, distance - iconRadius);
    double contact = 1 - morph_smooth(gap/38.);
    if (contact <= .001 || distance <= 0)
        return 0;
    double tip = fmax(0, distance - iconRadius + inset + 2);
    if (tip <= 0)
        return 0;
    double pressure = fmax(0, fmin(1, 1-spring->position-.025*spring->speed));
    double base = 17 + 13*pressure;
    double shoulder = fmin(6, iconRadius*.32);
    double lag = limited(spring->bend*.40, 6);
    double v[] = {0, -base+lag,
                  0, -.62*base+lag, .60*tip, -shoulder, tip, -shoulder,
                  tip,-shoulder, tip,shoulder, tip,shoulder,
                  .60*tip,shoulder, 0,.62*base+lag, 0,base+lag};
    for (int i=0; i<20; i+=2) {
        frame->points[i] = ax + nx*v[i] - ny*v[i+1];
        frame->points[i+1] = ay + ny*v[i] + nx*v[i+1];
    }
    frame->width = base;
    frame->alpha = contact;
    frame->highlight = .40 + .05*tanh(spring->speed*.4) + .035*tanh(spring->bend*.08);
    return 1;
}
