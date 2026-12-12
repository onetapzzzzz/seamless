#pragma once
#include <math.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint8_t seamless_preview_size(void);
void seamless_set_icon(const uint8_t *pixels);
uint64_t seamless_read_icon(uint64_t generation, uint8_t *out);
#ifdef __cplusplus
}
#endif
#define SEAM_DEFAULT_COLOR 0x4681e4u
// Pixels are premultiplied RGBA. Pick the most represented colour family;
// shadows and nearly transparent antialiasing should not dominate the face.
static inline unsigned icon_tint(const uint8_t *pixels, int count, int bgra) {
    unsigned weight[64] = {0}, sum[64][3] = {{0}};
    for (int i = 0; i < count; i++) {
        const uint8_t *p = pixels + 4 * i;
        int a = p[3];
        if (a < 80)
            continue;
        int r = (int)fmin(255, p[bgra ? 2 : 0] * 255 / a), g = (int)fmin(255, p[1] * 255 / a),
            b = (int)fmin(255, p[bgra ? 0 : 2] * 255 / a);
        int chroma = (int)(fmax(r, fmax(g, b)) - fmin(r, fmin(g, b)));
        unsigned k = (r >> 6) * 16 + (g >> 6) * 4 + (b >> 6),
                 w = 1 + (unsigned)(chroma * chroma / 128);
        weight[k] += w;
        sum[k][0] += r * w;
        sum[k][1] += g * w;
        sum[k][2] += b * w;
    }
    int best = 0;
    for (int k = 1; k < 64; k++)
        if (weight[k] > weight[best])
            best = k;
    if (!weight[best])
        return SEAM_DEFAULT_COLOR;
    return ((sum[best][0] / weight[best]) << 16) | ((sum[best][1] / weight[best]) << 8) |
           (sum[best][2] / weight[best]);
}
typedef struct {
    double position, speed, target, bend, bendSpeed, bendTarget, lastSample, lastFrame, along;
} Magnet;
static inline double limited(double x, double m) { return fmax(-m, fmin(m, x)); }
static inline void magnet_sample(Magnet *s, double distance, double along, double now, int mode,
                                 int reset) {
    double p = fmin(1, fmax(0, distance / 64.));
    // Attraction pulls the icon closer only inside the magnetic range.
    p -= .38 * p * (1 - p) * (1 - p);
    if (reset) {
        *s = (Magnet){0};
        s->position = mode == 1 ? 0 : mode == 3 ? 1 : p;
        s->lastFrame = now;
    }
    double dt = now - s->lastSample;
    if (!reset && dt > .001) {
        double measured = limited((along - s->along) / dt * .027, 18);
        s->bendTarget += (measured - s->bendTarget) * -expm1(-dt / .045);
    }
    s->along = along;
    s->lastSample = now;
    // At handoff the source releases its attachment. Otherwise the cursor
    // controls extension continuously, including pauses and reversals.
    s->target = mode == 3 ? 0 : p;
}
static inline void magnet_step(Magnet *s, double now) {
    double dt = fmin(.12, fmax(0, now - s->lastFrame));
    s->lastFrame = now;
    double idleTime = fmin(dt, fmax(0, now - s->lastSample - .035));
    s->bendTarget *= exp(-idleTime / .055);
    while (dt > 1e-7) {
        double h = fmin(dt, 1. / 120);
        dt -= h;
        s->speed += ((s->target - s->position) * 245 - 28 * s->speed) * h;
        s->position += s->speed * h;
        s->bendSpeed += ((s->bendTarget - s->bend) * 195 - 25 * s->bendSpeed) * h;
        s->bend += s->bendSpeed * h;
    }
}
