#pragma once
#include "scene.h"
#include "MagneticMorphGeometry.h"

// The sender's OS already paints its native drag image. The receiver uses its
// cached RGBA preview at the established 32-point size throughout the gesture.
static inline void desktop_handoff(Canvas g, int mode, int edge, double elapsed, int reduced,
                                   const Magnet *spring, MorphPlacement place) {
    double nx = (edge == 1) - (edge == 2), ny = (edge == 3) - (edge == 4);
    int receiving = mode == 1 || mode == 2;
    if (receiving)
        place.radius = seamless_preview_size() / 2.;
    if (mode == 0)
        return;
    if (!reduced && mode != 2 && (nx || ny)) {
        static uint64_t generation;
        static double inset[4];
        uint8_t pixels[4096];
        uint64_t current = seamless_read_icon(generation, pixels);
        if (current != generation) {
            generation = current;
            for (int i=0; i<4; i++)
                inset[i] = morph_inset(pixels, i+1);
        }
        double ax = place.x - nx*place.distance, ay = place.y - ny*place.distance;
        double distance = place.distance;
        if (mode == 3)
            distance *= 1 - morph_smooth(elapsed/.24);
        if (mode == 1)
            distance *= morph_smooth(elapsed/.16);
        MagneticMorphRenderer frame;
        if (morph_frame(&frame, ax, ay, nx, ny, distance, place.radius,
                        inset[edge-1]*place.radius/16., spring)) {
            double a = frame.alpha, w = frame.width;
            LiquidLight light = {ax+ny*w, ay-nx*w, ax-ny*w+nx*distance*.35,
                ay+nx*w+ny*distance*.35, frame.highlight,
                {rgba(0x1746a2,a*.76),rgba(0x3b82f6,a*.54),rgba(0xe6f0ff,a*.80),
                 rgba(0x7db2ff,a*.43),rgba(0x3b82f6,a*.26),rgba(0x7db2ff,a*.61),rgba(0x1746a2,a*.68)}};
            const double *v = frame.points;
            g.membrane(g.ctx,v,3,&light);
            for (int i=0;i<=12;i+=12)
                g.curve(g.ctx,v[i],v[i+1],v[i+2],v[i+3],v[i+4],v[i+5],v[i+6],v[i+7],
                        rgba(0xe6f0ff,a*.80),1);
        }
        if (mode == 1)
            {
            place.x = ax + nx*distance;
            place.y = ay + ny*distance;
        }
    }
    if (receiving)
        file_icon(g,place.x,place.y,place.radius/16.,mode == 2 ? 1-morph_smooth(elapsed/.25) : 1,0x3b82f6);
}
