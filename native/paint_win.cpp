#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include "MagneticMorphRenderer.h"
using namespace Gdiplus;
static ULONG_PTR token;
static HDC overlayDC;
static HBITMAP overlayBitmap;
static HGDIOBJ originalBitmap;
static void *overlayPixels;
extern "C" void paint_init() {
    GdiplusStartupInput cfg;
    GdiplusStartup(&token, &cfg, nullptr);
}
extern "C" void paint_close() {
    if (overlayBitmap) {
        SelectObject(overlayDC, originalBitmap);
        DeleteObject(overlayBitmap);
        overlayBitmap = nullptr;
    }
    if (overlayDC) {
        DeleteDC(overlayDC);
        overlayDC = nullptr;
    }
    if (token)
        GdiplusShutdown(token);
}
static void paint(Graphics *g, GraphicsPath &p, unsigned f, unsigned s, double z) {
    if (f >> 24) {
        SolidBrush b{Color(f)};
        g->FillPath(&b, &p);
    }
    if (s >> 24) {
        Pen pen(Color(s), (REAL)z);
        pen.SetLineJoin(LineJoinRound);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        g->DrawPath(&pen, &p);
    }
}
static void box(void *c, double x, double y, double w, double h, double r, unsigned f, unsigned s,
                double z) {
    GraphicsPath p;
    REAL a = x, b = y, v = w, k = h, d = 2 * r;
    p.AddArc(a, b, d, d, 180, 90);
    p.AddArc(a + v - d, b, d, d, 270, 90);
    p.AddArc(a + v - d, b + k - d, d, d, 0, 90);
    p.AddArc(a, b + k - d, d, d, 90, 90);
    p.CloseFigure();
    paint((Graphics *)c, p, f, s, z);
}
static void oval(void *c, double x, double y, double w, double h, unsigned f, unsigned s,
                 double z) {
    GraphicsPath p;
    p.AddEllipse((REAL)x, (REAL)y, (REAL)w, (REAL)h);
    paint((Graphics *)c, p, f, s, z);
}
static void curve(void *c, double x, double y, double a, double b, double d, double e, double X,
                  double Y, unsigned tint, double width) {
    GraphicsPath p;
    p.AddBezier((REAL)x, (REAL)y, (REAL)a, (REAL)b, (REAL)d, (REAL)e, (REAL)X, (REAL)Y);
    paint((Graphics *)c, p, 0, tint, width);
}
static void label(void *c, const char *s, double x, double y, double w, double h, double z,
                  unsigned color, int center) {
    WCHAR text[384];
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, text, 384))
        return;
    Font font(L"Segoe UI", (REAL)z, FontStyleRegular, UnitPixel);
    StringFormat fmt;
    fmt.SetAlignment(center ? StringAlignmentCenter : StringAlignmentNear);
    fmt.SetLineAlignment(StringAlignmentCenter);
    fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush b{Color(color)};
    ((Graphics *)c)->DrawString(text, -1, &font, RectF(x, y, w, h), &fmt, &b);
}
static void membrane(void *ctx, const double *v, int count, const LiquidLight *light) {
    GraphicsPath path;
    for (int i = 0; i < count; i++, v += 6)
        path.AddBezier((REAL)v[0], (REAL)v[1], (REAL)v[2], (REAL)v[3], (REAL)v[4], (REAL)v[5],
                       (REAL)v[6], (REAL)v[7]);
    path.CloseFigure();
    Color colors[7];
    for (int i = 0; i < 7; i++)
        colors[i] = Color(light->colors[i]);
    REAL h = (REAL)light->highlight;
    REAL stops[] = {0, h-.16f, h, h+.085f, .68f, .87f, 1};
    LinearGradientBrush brush(PointF(light->x, light->y), PointF(light->endX, light->endY),
                              colors[0], colors[6]);
    brush.SetWrapMode(WrapModeTileFlipXY);
    brush.SetInterpolationColors(colors, stops, 7);
    ((Graphics *)ctx)->FillPath(&brush, &path);
}
static int drawIcon(void *ctx, double x, double y, double size, double alpha) {
    static uint64_t generation;
    static BYTE bgra[4096];
    static bool visible;
    uint64_t current = seamless_read_icon(generation, bgra);
    if (current != generation) {
        generation = current;
        visible = false;
        for (size_t i = 0; i < sizeof(bgra); i += 4) {
            BYTE red = bgra[i];
            bgra[i] = bgra[i + 2];
            bgra[i + 2] = red;
            visible |= bgra[i + 3] != 0;
        }
    }
    if (!visible)
        return 0;
    Bitmap image(32, 32, 128, PixelFormat32bppPARGB, bgra);
    ColorMatrix matrix = {};
    for (int i = 0; i < 5; ++i)
        matrix.m[i][i] = 1;
    matrix.m[3][3] = (REAL)alpha;
    ImageAttributes attrs;
    attrs.SetColorMatrix(&matrix);
    ((Graphics *)ctx)->DrawImage(&image, RectF(x-size/2, y-size/2, size, size),
                                 0, 0, 32, 32, UnitPixel, &attrs);
    return 1;
}
static Canvas canvas(Graphics &g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    return Canvas{&g, box, oval, curve, label, membrane, drawIcon};
}
extern "C" void paint_scene(HDC dc, Gesture *s, double now, int motion, int sourceMac) {
    Graphics g(dc);
    LinearGradientBrush paper(Point(0, 0), Point(660, 414), Color(255, 251, 252, 255),
                              Color(255, 238, 242, 251));
    g.FillRectangle(&paper, 0, 0, 660, 414);
    hero(canvas(g), s, now, motion, sourceMac);
}
// Layered windows consume premultiplied BGRA, preserving the soft shadow and rings.
extern "C" void paint_tile(HWND hwnd, const char *name, double seconds, int mode, int edge,
                           bool reduced, Magnet *spring, MorphPlacement placement) {
    RECT pos;
    GetWindowRect(hwnd, &pos);
    SIZE size = {240, 102};
    POINT dest = {pos.left, pos.top}, origin = {0, 0};
    if (!overlayDC)
        overlayDC = CreateCompatibleDC(nullptr);
    if (!overlayDC)
        return;
    if (!overlayBitmap) {
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        overlayBitmap = CreateDIBSection(overlayDC, &info, DIB_RGB_COLORS, &overlayPixels, nullptr, 0);
        if (!overlayBitmap)
            return;
        originalBitmap = SelectObject(overlayDC, overlayBitmap);
    }
    {
        Bitmap image(size.cx,size.cy,size.cx*4,PixelFormat32bppPARGB,(BYTE *)overlayPixels);
        Graphics g(&image);
        g.Clear(Color(0u));
        magnet_step(spring,GetTickCount64()*.001);
        desktop_handoff(canvas(g),mode,edge,seconds,reduced,spring,placement);
    }
    BLENDFUNCTION blend = {AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd,nullptr,&dest,&size,overlayDC,&origin,0,&blend,ULW_ALPHA);
}
