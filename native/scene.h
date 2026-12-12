// The same vector artwork and gesture timing are drawn by Core Graphics and GDI+.
// Coordinates are logical points. The platform owns the clock and input events.
#pragma once
#include <math.h>
#include "magnet.h"
#include <string.h>
typedef struct {
    double x, y, endX, endY, highlight;
    unsigned colors[7];
} LiquidLight;
typedef struct {
    void *ctx;
    void (*box)(void *, double, double, double, double, double, unsigned, unsigned, double);
    void (*oval)(void *, double, double, double, double, unsigned, unsigned, double);
    void (*curve)(void *, double, double, double, double, double, double, double, double, unsigned,
                  double);
    void (*text)(void *, const char *, double, double, double, double, double, unsigned, int);
    void (*membrane)(void *, const double *, int, const LiquidLight *);
    int (*icon)(void *, double, double, double, double);
} Canvas;
enum {
    VIS_IDLE,
    VIS_LIFT,
    VIS_EDGE,
    VIS_PULL,
    VIS_HOVER,
    VIS_WAIT,
    VIS_DONE,
    VIS_CANCEL,
    VIS_NAME
};
typedef struct {
    unsigned tint;
    int hasTint;
    Magnet pointer;
    int followsPointer;
    int phase;
    double start, pickup, x, y, tracking, settle_from;
    char name[384];
} Gesture;
static inline double unit(double x) { return fmax(0, fmin(1, x)); }
static inline double ease(double x) {
    x = unit(x);
    return x * x * (3 - 2 * x);
}
static inline unsigned rgba(unsigned rgb, double a) {
    return ((unsigned)(unit(a) * 255) << 24) | rgb;
}
#define SOLID(c) (0xff000000u | (c))
static inline void phase(Gesture *s, int p, const char *name, double now) {
    if (p == VIS_LIFT || p == VIS_EDGE && s->phase == VIS_IDLE || p >= VIS_WAIT && p != VIS_NAME)
        s->followsPointer = 0;
    if (name && name[0]) {
        size_t n = strlen(name);
        if (n < sizeof(s->name))
            memcpy(s->name, name, n + 1);
    }
    if (p == VIS_NAME)
        return;
    if (p == s->phase && p != VIS_LIFT)
        return;
    if (p == VIS_LIFT || s->phase == VIS_IDLE || s->phase == VIS_CANCEL)
        s->pickup = now;
    if (p == VIS_LIFT) {
        s->tracking = 0;
        s->settle_from = 0;
    }
    if (p == VIS_DONE)
        s->settle_from = 1;
    s->phase = p;
    s->start = p == VIS_DONE ? fmax(now, s->pickup + .82) : now;
}
static inline void rect(Canvas g, double x, double y, double w, double h, double r, unsigned fill,
                        unsigned stroke, double width) {
    g.box(g.ctx, x, y, w, h, r, fill, stroke, width);
}
static inline void ellipse(Canvas g, double x, double y, double w, double h, unsigned fill,
                           unsigned stroke, double width) {
    g.oval(g.ctx, x, y, w, h, fill, stroke, width);
}
static inline void line(Canvas g, double x, double y, double X, double Y, unsigned tint,
                        double weight) {
    g.curve(g.ctx, x, y, x, y, X, Y, X, Y, tint, weight);
}
static inline void arrow(Canvas g, double x, double y, int dir, unsigned color) {
    line(g, x, y, x + dir * 23, y, color, 2.2);
    line(g, x + dir * 23, y, x + dir * 15, y - 7, color, 2.2);
    line(g, x + dir * 23, y, x + dir * 15, y + 7, color, 2.2);
}
static inline void file_icon(Canvas g, double x, double y, double zoom, double alpha, unsigned tint) {
    if (alpha <= 0 || g.icon(g.ctx, x, y, 32 * zoom, alpha))
        return;
    // A folded sheet while the peer's preview is in flight.
    double r = 11 * zoom;
    rect(g, x-r, y-1.25*r, 2*r, 2.5*r, 2, rgba(tint, alpha), 0, 0);
    line(g, x+.35*r, y-1.15*r, x+.35*r, y-.55*r, rgba(0xffffff, alpha), 1.5);
    line(g, x+.35*r, y-.55*r, x+.9*r, y-.55*r, rgba(0xffffff, alpha), 1.5);
}
static inline void waves(Canvas g, double x, double y, double t, double a, unsigned tint) {
    for (int i = 0; i < 2; i++) {
        double p = unit(t * 1.26 - i * .24);
        double r = 14 + p * 39;
        ellipse(g, x - r, y - r * .66, 2 * r, 1.32 * r, 0, rgba(tint, .34 * a * (1 - p)), 1.3);
    }
}
static inline double smoother(double t) {
    t = unit(t);
    return t*t*t * (t*(t*6 - 15) + 10);
}
static inline unsigned shade(unsigned tint, unsigned light, double amount) {
    unsigned result = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        double base = (tint >> shift) & 255, target = (light >> shift) & 255;
        result |= (unsigned)(base + (target - base) * amount) << shift;
    }
    return result;
}

// Distance is measured from the edge to the icon centre in logical points.
static inline void liquid(Canvas g, double ax, double ay, double nx, double ny, double distance,
                          unsigned tint, double bend, double speed) {
    const double release = 36;
    double contact = (1 - smoother((distance - 17) / (release - 17))) * smoother(distance / 8);
    if (contact < .004)
        return;
    double pressure = unit(1 - distance / release - speed * .05);
    double base = 17 + 10 * pressure, end = 5.5;
    // Both sides widen continuously towards the edge. The far cap sits under the icon.
    double lag = limited(bend * .38, 6);
    double v[] = {0, -base + lag,
                  distance*.12, -base*.71 + lag, distance*.62, -end, distance, -end,
                  distance, -end, distance, end, distance, end,
                  distance*.62, end, distance*.12, base*.71 + lag, 0, base + lag};
    for (unsigned i = 0; i < sizeof(v) / sizeof(*v); i += 2) {
        double u = v[i], across = v[i+1];
        v[i] = ax + nx*u - ny*across;
        v[i+1] = ay + ny*u + nx*across;
    }
    // The reflection follows the curvature and velocity, then rests with the glass.
    double highlight = .35 + .10*smoother(distance/release) + .042*tanh(speed*.45)
                           + .035*tanh(bend*.09);
    LiquidLight light = {
        ax + ny*base, ay - nx*base,
        ax - ny*base + nx*distance*.48, ay + nx*base + ny*distance*.48, highlight,
        {rgba(shade(tint,0x263344,.34),contact*.68), rgba(tint,contact*.62),
         rgba(shade(tint,0xf5fbff,.81),contact*.82),
         rgba(shade(tint,0xf5fbff,.28),contact*.39), rgba(tint,contact*.30),
         rgba(shade(tint,0xc4e4ff,.48),contact*.61), rgba(tint,contact*.72)}
    };
    g.membrane(g.ctx, v, 3, &light);
    // Catch light along the two curved faces. Leave the screen boundary open.
    g.curve(g.ctx, v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7],
            rgba(shade(tint,0xffffff,.90),contact*.84), 1.05);
    g.curve(g.ctx, v[12],v[13],v[14],v[15],v[16],v[17],v[18],v[19],
            rgba(shade(tint,0xebf7ff,.60),contact*.64), .8);
}
static inline void track_window(Gesture *s, double x, double y, double now) {
    double signedDistance = limited((x - 330) / 128., 1);
    magnet_sample(&s->pointer, 64 * fabs(signedDistance), y, now, 4, !s->followsPointer);
    if (!s->followsPointer)
        s->pointer.position = signedDistance;
    s->pointer.target = signedDistance;
    s->followsPointer = 1;
}
static inline void hero(Canvas g, Gesture *s, double now, int motion, int sourceMac) {
    double dt = motion ? fmax(0, now - s->start) : 2;
    if ((s->phase == VIS_DONE || s->phase == VIS_CANCEL) && dt >= .28)
        s->phase = VIS_IDLE;
    double x = 330 + s->x * 5, y = 145 + s->y * 3;
    if (s->phase == VIS_IDLE) {
        for (int i = 12; i > 0; i--)
            ellipse(g, x - i * 5.6, y - i * 4.6, 11.2 * i, 9.2 * i, rgba(0x7db2ff, .012), 0, 0);
        rect(g, x - 5, y - 37, 53, 53, 11, SOLID(0xf1f5ff), SOLID(0x3768db), 2.2);
        rect(g, x - 48, y - 10, 55, 53, 11, rgba(0xf7faff, .94), SOLID(0x88aafa), 2.2);
        arrow(g, x + 7, y - 11, 1, SOLID(0x2254cc));
        arrow(g, x - 8, y + 16, -1, SOLID(0x4a79df));
        return;
    }
    int stage = s->phase;
    // A fast local-network acknowledgement can arrive before the first paint.
    // Finish the handoff visually while the transport continues independently.
    if (motion && (stage == VIS_WAIT || stage == VIS_DONE)) {
        double age = now - s->pickup;
        if (age < .15) {
            stage = VIS_LIFT;
            dt = age;
        } else if (age < .34) {
            stage = VIS_EDGE;
            dt = age - .15;
        } else if (age < .68) {
            stage = VIS_PULL;
            dt = age - .34;
        } else if (age < .82) {
            stage = VIS_HOVER;
            dt = age - .68;
        }
    }
    double target = stage == VIS_LIFT ? 0 : stage == VIS_EDGE ? .20 : stage == VIS_PULL ? .80 : 1;
    if (stage == VIS_DONE || stage == VIS_CANCEL)
        target = s->settle_from;
    double duration = stage == VIS_LIFT   ? .15
                      : stage == VIS_EDGE ? .19
                      : stage == VIS_PULL ? .34
                                          : .24;
    double t = ease(dt / duration);
    double u = stage == VIS_LIFT    ? 0
               : stage == VIS_EDGE  ? .2 * t
               : stage == VIS_PULL  ? .20 + .60 * t
               : stage == VIS_HOVER ? .80 + .20 * t
                                    : target;
    if (stage != VIS_DONE && stage != VIS_CANCEL)
        s->settle_from = u;
    double fade = stage == VIS_DONE || stage == VIS_CANCEL ? 1 - ease(dt / .28) : 1;
    double sx = sourceMac ? 458 : 202, ex = 660 - sx, dir = sourceMac ? -1 : 1;
    unsigned tint = s->hasTint ? s->tint : SEAM_DEFAULT_COLOR;
    double hot = unit((u - .12) * 2.4) * fade;
    for (int i = 0; i < 2; i++) {
        double cx = i ? 458 : 202, active = cx == ex ? hot : 0;
        double w = 158 + active * 6;
        rect(g, cx - w / 2, 112 - active * 2, w, 80 + active * 4, 13,
             rgba(0xe6f0ff, .40 + active * .4), rgba(0x608ee2, .29 + active * .53),
             1 + active * .4);
        g.text(g.ctx, i ? "MacBook" : "Windows PC", cx - 66, 116, 132, 22, 12, SOLID(0x485775), 1);
    }
    if (s->followsPointer && motion && stage <= VIS_HOVER) {
        magnet_step(&s->pointer, now);
        double offset = limited(s->pointer.position, 1), extension = fabs(offset);
        double x = 330 + copysign(128 * ease(extension), offset), y = 156 + s->y * 10;
        liquid(g, 330, y, offset < 0 ? -1 : 1, 0, fabs(x - 330), tint,
               s->pointer.bend, copysign(1, offset) * s->pointer.speed);
        file_icon(g, x, y, .84 + .16 * extension, .25 + .75 * ease(extension), tint);
        return;
    }
    if (stage >= VIS_EDGE) {
        double light = stage == VIS_EDGE ? t : 1;
        line(g, sx + dir * 77, 130, sx + dir * 77, 174, rgba(tint, .55 * light * fade), 2.5);
    }
    if (stage == VIS_PULL && motion) {
        double middle = 330, direction = t < .5 ? -dir : dir;
        double emergence = t < .5 ? 1 - 2 * t : 2 * t - 1;
        double cardX = middle + direction * 85 * ease(emergence);
        liquid(g, middle, 154, direction, 0, fabs(cardX - middle), tint, s->y * 8, 0);
        file_icon(g, cardX, 154, .85 + .15 * emergence, ease(emergence / .16), tint);
        return;
    }
    if (stage == VIS_PULL || stage == VIS_HOVER)
        waves(g, ex, 159, t, .8 * fade, tint);
    double cx = sx + (ex - sx) * u + s->x * 5, cy = 159 - sin(u * 3.14159) * 19;
    if (stage == VIS_DONE) {
        cy += motion ? sin(unit(dt / .24) * 6.283) * 3 : 0;
        waves(g, ex, 160, unit(dt / .26), 1, tint);
    }
    file_icon(g, cx, cy, 1 + .032 * (stage == VIS_LIFT ? t : 1) + .018 * sin(u * 3.14159),
         fade, tint);
}
