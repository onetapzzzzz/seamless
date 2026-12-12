#import <AppKit/AppKit.h>
#include "scene.h"
static NSColor *scColor(unsigned v) {
    return [NSColor colorWithSRGBRed:((v >> 16) & 255) / 255.
                               green:((v >> 8) & 255) / 255.
                                blue:(v & 255) / 255.
                               alpha:(v >> 24) / 255.];
}
static void scPath(NSBezierPath *p, unsigned fill, unsigned stroke, double width) {
    if (fill >> 24) {
        [scColor(fill) setFill];
        [p fill];
    }
    if (stroke >> 24) {
        [scColor(stroke) setStroke];
        p.lineWidth = width;
        p.lineCapStyle = NSLineCapStyleRound;
        [p stroke];
    }
}
static void scBox(void *c __attribute__((unused)), double x, double y, double w, double h, double r,
                  unsigned f, unsigned s, double z) {
    scPath([NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x, y, w, h) xRadius:r yRadius:r], f,
           s, z);
}
static void scOval(void *c __attribute__((unused)), double x, double y, double w, double h,
                   unsigned f, unsigned s, double z) {
    scPath([NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x, y, w, h)], f, s, z);
}
static void scCurve(void *c __attribute__((unused)), double x, double y, double a, double b,
                    double d, double e, double X, double Y, unsigned tint, double width) {
    NSBezierPath *p = [NSBezierPath bezierPath];
    [p moveToPoint:NSMakePoint(x, y)];
    [p curveToPoint:NSMakePoint(X, Y)
        controlPoint1:NSMakePoint(a, b)
        controlPoint2:NSMakePoint(d, e)];
    scPath(p, 0, tint, width);
}
static void scText(void *c __attribute__((unused)), const char *t, double x, double y, double w,
                   double h, double z, unsigned color, int centered) {
    NSMutableParagraphStyle *ps = [NSMutableParagraphStyle new];
    ps.alignment = centered ? NSTextAlignmentCenter : NSTextAlignmentLeft;
    ps.lineBreakMode = NSLineBreakByTruncatingMiddle;
    NSFont *f = [NSFont systemFontOfSize:z weight:NSFontWeightMedium];
    [@(t) drawInRect:NSMakeRect(x, y + (h - z - 3) / 2, w, z + 5)
        withAttributes:@{
            NSFontAttributeName : f,
            NSForegroundColorAttributeName : scColor(color),
            NSParagraphStyleAttributeName : ps
        }];
}
static void membrane(void *ctx __attribute__((unused)), const double *v, int n, const LiquidLight *light) {
    NSBezierPath *path = [NSBezierPath bezierPath];
    [path moveToPoint:NSMakePoint(v[0], v[1])];
    v += 2;
    for (int i = 0; i < n; i++, v += 6)
        [path curveToPoint:NSMakePoint(v[4], v[5])
             controlPoint1:NSMakePoint(v[0], v[1])
             controlPoint2:NSMakePoint(v[2], v[3])];
    [path closePath];
    CGFloat h = light->highlight;
    CGFloat stops[] = {0, h-.16, h, h+.085, .68, .87, 1};
    NSMutableArray *colors = [NSMutableArray arrayWithCapacity:7];
    for (int i = 0; i < 7; i++)
        [colors addObject:scColor(light->colors[i])];
    NSGradient *gradient = [[NSGradient alloc] initWithColors:colors atLocations:stops
                                                  colorSpace:NSColorSpace.sRGBColorSpace];
    [NSGraphicsContext saveGraphicsState];
    [path addClip];
    [gradient drawFromPoint:NSMakePoint(light->x, light->y)
                    toPoint:NSMakePoint(light->endX, light->endY)
                    options:NSGradientDrawsBeforeStartingLocation | NSGradientDrawsAfterEndingLocation];
    [NSGraphicsContext restoreGraphicsState];
}
static int scIcon(void *ctx, double x, double y, double size, double alpha) {
    static uint64_t generation;
    static NSImage *icon;
    uint8_t pixels[4096];
    uint64_t current = seamless_read_icon(generation, pixels);
    if (current != generation) {
        generation = current;
        icon = nil;
        for (size_t i = 3; i < sizeof(pixels); i += 4) {
            if (!pixels[i])
                continue;
            NSData *data = [NSData dataWithBytes:pixels length:sizeof(pixels)];
            CGDataProviderRef provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
            CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGImageRef image = CGImageCreate(32, 32, 8, 32, 128, space,
                kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big, provider, NULL, true,
                kCGRenderingIntentDefault);
            if (image) {
                icon = [[NSImage alloc] initWithCGImage:image size:NSMakeSize(32, 32)];
                CGImageRelease(image);
            }
            CGColorSpaceRelease(space);
            CGDataProviderRelease(provider);
            break;
        }
    }
    if (!icon)
        return 0;
    [icon drawInRect:NSMakeRect(x-size/2, y-size/2, size, size) fromRect:NSZeroRect
           operation:NSCompositingOperationSourceOver fraction:alpha respectFlipped:YES hints:nil];
    return 1;
}
static Canvas macCanvas(void) { return (Canvas){NULL, scBox, scOval, scCurve, scText, membrane, scIcon}; }
