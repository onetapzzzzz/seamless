#define UNICODE
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cmath>
#include <new>
#include "stream_events.h"
extern "C" {
#include "mouse_geometry.h"
}
#include "stream_capture_win.h"
using namespace Gdiplus;
static HWND moving;
static RECT before;
static void CALLBACK moved(HWINEVENTHOOK, DWORD event, HWND win, LONG object, LONG, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_MOVESIZESTART) {
        moving = win;
        GetWindowRect(win, &before);
        return;
    }
    if (win != moving)
        return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE && object != OBJID_WINDOW)
        return;
    if (event == EVENT_SYSTEM_MOVESIZEEND)
        moving = nullptr;
    DWORD pid = 0;
    GetWindowThreadProcessId(win, &pid);
    RECT r;
    POINT p;
    int w, h;
    int edge = seamless_mouse_preference();
    mouse_dimensions(&w, &h);
    if (!edge || !GetCursorPos(&p) || edge_distance(edge, p.x, p.y, w, h) > 10 ||
        pid == GetCurrentProcessId() || !GetWindowRect(win, &r) || GetAncestor(win, GA_ROOT) != win)
        return;
    if ((r.right - r.left == before.right - before.left &&
         r.bottom - r.top == before.bottom - before.top) &&
        (abs(r.left - before.left) > 5 || abs(r.top - before.top) > 5)) {
        moving = nullptr;
        seamless_share_window((uintptr_t)win, pid);
    }
}
extern "C" void stream_watch() {
    SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, moved, 0, 0,
                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, nullptr, moved, 0, 0,
                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}
struct Source {
    HWND win;
    DWORD pid;
    int buttons;
    WindowFrames frames;
};
static bool valid(Source *s) {
    DWORD pid = 0;
    return IsWindow(s->win) && GetWindowThreadProcessId(s->win, &pid) && pid == s->pid;
}
extern "C" void *stream_source(uint64_t wid, uint32_t pid) {
    void *storage = malloc(sizeof(Source));
    Source *s = storage ? new (storage) Source{} : nullptr;
    if (s) {
        s->win = (HWND)(uintptr_t)wid;
        s->pid = pid;
    }
    if (s && !valid(s)) {
        s->~Source();
        free(s);
        return nullptr;
    }
    if (s && !s->frames.start(s->win))
        s->frames.stop();
    return s;
}
static const CLSID jpegEncoder = {
    0x557cf401, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
static int encode(Bitmap &original, int w, int h, uint8_t *jpeg, int cap) {
    int bytes = 0;
    double z = fmin(1., 1280. / fmax(w, h));
    Bitmap small((INT)fmax(1, w * z), (INT)fmax(1, h * z), PixelFormat24bppRGB);
    {
        Graphics g(&small);
        g.DrawImage(&original, 0, 0, (INT)small.GetWidth(), (INT)small.GetHeight());
    }
    IStream *stream = nullptr;
    if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) {
        if (small.Save(stream, &jpegEncoder, nullptr) == Ok) {
            STATSTG stat = {};
            stream->Stat(&stat, STATFLAG_NONAME);
            if (stat.cbSize.QuadPart > 0 && stat.cbSize.QuadPart <= (unsigned)cap) {
                LARGE_INTEGER start = {};
                stream->Seek(start, STREAM_SEEK_SET, nullptr);
                ULONG n = 0;
                if (SUCCEEDED(stream->Read(jpeg, stat.cbSize.LowPart, &n)))
                    bytes = n;
            }
        }
        stream->Release();
    }
    return bytes;
}
extern "C" int stream_frame(void *raw, uint8_t *jpeg, int cap) {
    auto s = (Source *)raw;
    if (!valid(s))
        return -1;
    RECT r;
    if (!GetClientRect(s->win, &r) || IsIconic(s->win))
        return 0;
    int w = r.right, h = r.bottom;
    if (w < 1 || h < 1 || w > 8192 || h > 8192 || int64_t(w) * h > 33554432)
        return 0;
    if (s->frames.session) {
        int bytes = s->frames.read(s->win, jpeg, cap);
        if (bytes >= 0)
            return bytes;
        s->frames.stop();
    }
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bm = CreateCompatibleBitmap(screen, w, h);
    ReleaseDC(nullptr, screen);
    if (!dc || !bm) {
        if (dc)
            DeleteDC(dc);
        if (bm)
            DeleteObject(bm);
        return -1;
    }
    HGDIOBJ old = SelectObject(dc, bm);
    PatBlt(dc, 0, 0, w, h, BLACKNESS);
    BOOL ok = PrintWindow(s->win, dc, PW_CLIENTONLY | 2);
    SelectObject(dc, old);
    DeleteDC(dc);
    int bytes = 0;
    if (ok) {
        Bitmap original(bm, nullptr);
        bytes = encode(original, w, h, jpeg, cap);
    }
    DeleteObject(bm);
    return bytes;
}
extern "C" void stream_control(void *raw, const StreamInput *e) {
    auto s = (Source *)raw;
    if (!valid(s))
        return;
    if (e->kind == 7) {
        s->buttons = 0;
        return;
    }
    RECT r;
    GetClientRect(s->win, &r);
    POINT p = {(LONG)((int64_t)(r.right - 1) * e->x / 65535),
               (LONG)((int64_t)(r.bottom - 1) * e->y / 65535)};
    HWND target = s->win;
    if (e->kind >= 5) {
        GUITHREADINFO info = {sizeof(info)};
        if (GetGUIThreadInfo(GetWindowThreadProcessId(target, nullptr), &info) &&
            (info.hwndFocus == target || IsChild(target, info.hwndFocus)))
            target = info.hwndFocus;
        if (e->value > 255)
            return;
        UINT scan = MapVirtualKeyW(e->value, MAPVK_VK_TO_VSC);
        PostMessageW(target, e->kind == 5 ? WM_KEYDOWN : WM_KEYUP, e->value,
                     1 | (scan << 16) | (e->kind == 6 ? 0xc0000000u : 0));
        return;
    }
    for (int i = 0; i < 16; i++) {
        HWND child = ChildWindowFromPointEx(
            target, p, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
        if (!child || child == target)
            break;
        DWORD pid = 0;
        GetWindowThreadProcessId(child, &pid);
        if (pid != s->pid)
            break;
        MapWindowPoints(target, child, &p, 1);
        target = child;
    }
    UINT msg = WM_MOUSEMOVE;
    if (e->kind == 4) {
        ClientToScreen(target, &p);
        PostMessageW(target, WM_MOUSEWHEEL, MAKEWPARAM(s->buttons, (short)e->value * WHEEL_DELTA),
                     MAKELPARAM(p.x, p.y));
        return;
    }
    if (e->kind == 2 || e->kind == 3) {
        if (e->value > 2)
            return;
        const int flags[] = {MK_LBUTTON, MK_RBUTTON, MK_MBUTTON};
        const UINT down[] = {WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN},
                   up[] = {WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP};
        if (e->kind == 2)
            s->buttons |= flags[e->value];
        else
            s->buttons &= ~flags[e->value];
        msg = e->kind == 2 ? down[e->value] : up[e->value];
    }
    PostMessageW(target, msg, s->buttons, MAKELPARAM(p.x, p.y));
}
extern "C" void stream_source_close(void *raw) {
    auto s = (Source *)raw;
    s->frames.stop();
    s->~Source();
    free(raw);
}

struct Viewer {
    HWND win;
    Bitmap *image;
    RECT pic;
    StreamEvents q;
    bool closed;
};
static LRESULT CALLBACK view_proc(HWND win, UINT msg, WPARAM wp, LPARAM lp) {
    auto v = (Viewer *)GetWindowLongPtrW(win, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        v = (Viewer *)((CREATESTRUCTW *)lp)->lpCreateParams;
        SetWindowLongPtrW(win, GWLP_USERDATA, (LONG_PTR)v);
    }
    if (!v)
        return DefWindowProcW(win, msg, wp, lp);
    switch (msg) {
    case WM_CLOSE:
        v->closed = true;
        ShowWindow(win, SW_HIDE);
        return 0;
    case WM_KILLFOCUS:
        stream_push(&v->q, {7});
        return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
        if (msg == WM_SYSKEYDOWN && wp == VK_F4) {
            PostMessageW(win, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wp == VK_SHIFT)
            wp = MapVirtualKeyW((lp >> 16) & 255, MAPVK_VSC_TO_VK_EX);
        if (wp == VK_CONTROL)
            wp = (lp & (1 << 24)) ? VK_RCONTROL : VK_LCONTROL;
        if (wp == VK_MENU)
            wp = (lp & (1 << 24)) ? VK_RMENU : VK_LMENU;
        stream_push(&v->q, {(uint16_t)((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) ? 5 : 6), 0, 0,
                            (uint16_t)wp});
        return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_MOUSEWHEEL: {
        int w = v->pic.right - v->pic.left, h = v->pic.bottom - v->pic.top;
        if (!w || !h)
            return 0;
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        bool down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN;
        bool up = msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP;
        if (msg == WM_MOUSEWHEEL)
            ScreenToClient(win, &p);
        if (!up && !PtInRect(&v->pic, p))
            return 0;
        if (down)
            SetCapture(win);
        if (up)
            ReleaseCapture();
        int b = (msg == WM_RBUTTONUP || msg == WM_RBUTTONDOWN)   ? 1
                : (msg == WM_MBUTTONUP || msg == WM_MBUTTONDOWN) ? 2
                                                                 : 0;
        stream_push(
            &v->q,
            {(uint16_t)(down                   ? 2
                        : up                   ? 3
                        : msg == WM_MOUSEWHEEL ? 4
                                               : 1),
             (uint16_t)fmin(65535, fmax(0, (p.x - v->pic.left) * 65535. / w)),
             (uint16_t)fmin(65535, fmax(0, (p.y - v->pic.top) * 65535. / h)),
             (uint16_t)(msg == WM_MOUSEWHEEL ? (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1) : b)});
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(win, &ps);
        RECT r;
        GetClientRect(win, &r);
        Graphics g(dc);
        g.Clear(Color::Black);
        if (v->image) {
            double z = fmin(r.right / (double)v->image->GetWidth(),
                            r.bottom / (double)v->image->GetHeight());
            int w = v->image->GetWidth() * z, h = v->image->GetHeight() * z, x = (r.right - w) / 2,
                y = (r.bottom - h) / 2;
            v->pic = {x, y, x + w, y + h};
            g.DrawImage(v->image, x, y, w, h);
        }
        EndPaint(win, &ps);
        return 0;
    }
    }
    return DefWindowProcW(win, msg, wp, lp);
}
extern "C" void *stream_view() {
    WNDCLASSW cls = {};
    cls.lpfnWndProc = view_proc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"SeamlessWindowStream";
    RegisterClassW(&cls);
    auto v = (Viewer *)calloc(1, sizeof(Viewer));
    if (!v)
        return nullptr;
    v->win = CreateWindowW(cls.lpszClassName, L"Seamless · Окно с соседнего компьютера",
                           WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 920, 600,
                           nullptr, nullptr, cls.hInstance, v);
    if (!v->win) {
        free(v);
        return nullptr;
    }
    return v;
}
extern "C" int stream_present(void *raw, const uint8_t *jpeg, int n, StreamInput *events, int cap) {
    auto v = (Viewer *)raw;
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (v->closed)
        return -1;
    if (n) {
        IStream *data = nullptr;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &data)))
            return -1;
        LARGE_INTEGER zero = {};
        data->Write(jpeg, n, nullptr);
        data->Seek(zero, STREAM_SEEK_SET, nullptr);
        Bitmap *copy = nullptr;
        {
            Bitmap image(data);
            UINT w = image.GetWidth(), h = image.GetHeight();
            if (w && h && w <= 4096 && h <= 4096)
                copy = image.Clone(0, 0, (INT)w, (INT)h, PixelFormat32bppRGB);
        }
        data->Release();
        if (!copy)
            return -1;
        delete v->image;
        v->image = copy;
        InvalidateRect(v->win, nullptr, FALSE);
        UpdateWindow(v->win);
    }
    return stream_drain(&v->q, events, cap);
}
extern "C" void stream_view_close(void *raw) {
    auto v = (Viewer *)raw;
    DestroyWindow(v->win);
    delete v->image;
    free(v);
}
