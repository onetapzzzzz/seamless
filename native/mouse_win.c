#define UNICODE
#define _UNICODE
#include "client.h"
#include "mouse_geometry.h"
#include <windows.h>

#define INPUT_MARK ((ULONG_PTR)0x534d4f55)
#define SYNC_POINTER (WM_APP + 47)
#define EXIT_HOTKEY 941
static HWND anchor_window;
static HHOOK hook;
static int physical_left;
static int edge, captured, armed, hotkey;
static POINT center;

void mouse_dimensions(int *w, int *h) {
    *w = GetSystemMetrics(SM_CXSCREEN);
    *h = GetSystemMetrics(SM_CYSCREEN);
}
static int held(void) {
    int buttons[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
    for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); i++)
        if (GetAsyncKeyState(buttons[i]) & 0x8000)
            return 1;
    return 0;
}
static void sync_capture(void) {
    int side, along, mode = seamless_mouse_state(&side, &along), w, h;
    mouse_dimensions(&w, &h);
    if ((mode != POINTER_IDLE || seamless_landing()) && !hotkey) {
        if (!RegisterHotKey(anchor_window, EXIT_HOTKEY, MOD_NOREPEAT, VK_ESCAPE)) {
            seamless_mouse_cancel();
            ui_status("Esc занят другой программой. Управление осталось локальным");
            return;
        }
        hotkey = 1;
    } else if (mode == POINTER_IDLE && !seamless_landing() && hotkey) {
        UnregisterHotKey(anchor_window, EXIT_HOTKEY);
        hotkey = 0;
    }
    if (mode == POINTER_SENDING && !captured) {
        POINT p;
        int files = seamless_capture_drag();
        if (!edge || !GetCursorPos(&p) || (files ? !physical_left : held()) ||
            abs(edge_distance(side, p.x, p.y, w, h)) > (files ? 18 : 3)) {
            seamless_mouse_cancel();
            return;
        }
        if (files) {
            INPUT up = {0};
            up.type = INPUT_MOUSE;
            up.mi.dwFlags = MOUSEEVENTF_LEFTUP;
            up.mi.dwExtraInfo = INPUT_MARK;
            if (SendInput(1, &up, sizeof(up)) != 1) {
                seamless_mouse_cancel();
                return;
            }
        }
        center = (POINT){w / 2, h / 2};
        SetWindowPos(anchor_window, HWND_TOPMOST, center.x - 4, center.y - 4, 9, 9,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (!SetCursorPos(center.x, center.y)) {
            ShowWindow(anchor_window, SW_HIDE);
            seamless_mouse_cancel();
            return;
        }
        captured = 1;
        SetCursor(NULL);
        seamless_captured();
    } else if (mode != POINTER_SENDING && captured) {
        int x, y;
        edge_return(side, along, w, h, &x, &y);
        captured = 0;
        armed = 0;
        ShowWindow(anchor_window, SW_HIDE);
        SetCursorPos(x, y);
        drag_portal(edge, 0);
        if (seamless_landing()) {
            if (physical_left)
                drag_badge(x, y, 1);
            else {
                seamless_drag_cancel();
                ui_status("Удерживайте кнопку до перехода на второй экран");
            }
        }
    }
}
static LRESULT CALLBACK anchor_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == SYNC_POINTER) {
        sync_capture();
        return 0;
    }
    if (msg == WM_HOTKEY && wp == EXIT_HOTKEY) {
        drag_badge(0, 0, 0);
        seamless_mouse_cancel();
        sync_capture();
        return 0;
    }
    if (msg == WM_SETCURSOR) {
        SetCursor(NULL);
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
void mouse_changed(void) {
    if (anchor_window)
        PostMessageW(anchor_window, SYNC_POINTER, 0, 0);
}
static LRESULT CALLBACK intercept(int code, WPARAM msg, LPARAM lp) {
    if (code != HC_ACTION || !edge)
        return CallNextHookEx(NULL, code, msg, lp);
    const MSLLHOOKSTRUCT *e = (const MSLLHOOKSTRUCT *)lp;
    if ((e->flags & LLMHF_INJECTED) || e->dwExtraInfo == INPUT_MARK)
        return CallNextHookEx(NULL, code, msg, lp);
    if (msg == WM_LBUTTONDOWN)
        physical_left = 1;
    if (msg == WM_LBUTTONUP)
        physical_left = 0;
    int side, along, mode = seamless_mouse_state(&side, &along);
    if (mode == POINTER_IDLE && seamless_landing()) {
        if (msg == WM_MOUSEMOVE)
            drag_badge(e->pt.x, e->pt.y, 1);
        if (msg == WM_LBUTTONUP) {
            drag_badge(0, 0, 0);
            seamless_local_drop(e->pt.x, e->pt.y);
            mouse_changed();
            return 1;
        }
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
            seamless_drag_cancel();
            drag_badge(0, 0, 0);
            mouse_changed();
        }
    }
    if (mode == POINTER_SENDING && captured) {
        switch (msg) {
        case WM_MOUSEMOVE: {
            int dx = e->pt.x - center.x, dy = e->pt.y - center.y;
            if (dx || dy)
                seamless_mouse_input(POINTER_MOVE, dx, dy);
            break;
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
            seamless_mouse_input(POINTER_BUTTON, 0, msg == WM_LBUTTONDOWN);
            break;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
            seamless_mouse_input(POINTER_BUTTON, 1, msg == WM_RBUTTONDOWN);
            break;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
            seamless_mouse_input(POINTER_BUTTON, 2, msg == WM_MBUTTONDOWN);
            break;
        case WM_MOUSEWHEEL:
            seamless_mouse_input(POINTER_SCROLL, (SHORT)HIWORD(e->mouseData), 0);
            break;
        case WM_MOUSEHWHEEL:
            seamless_mouse_input(POINTER_SCROLL, 0, (SHORT)HIWORD(e->mouseData));
            break;
        }
        // Suppression keeps the system cursor at the anchor, so each proposed
        // physical movement is measured from the same point, including at a seam.
        return 1;
    }
    int w, h;
    mouse_dimensions(&w, &h);
    int x = e->pt.x, y = e->pt.y;
    if (!MonitorFromPoint(e->pt, MONITOR_DEFAULTTONULL)) {
        POINT actual;
        if (GetCursorPos(&actual) && actual.x >= 0 && actual.x < w && actual.y >= 0 &&
            actual.y < h) {
            if (x < 0)
                x = 0;
            if (x >= w)
                x = w - 1;
            if (y < 0)
                y = 0;
            if (y >= h)
                y = h - 1;
        }
    }
    int d = edge_distance(edge, x, y, w, h);
    BOOL inside = x >= 0 && y >= 0 && x < w && y < h;
    if (mode == POINTER_IDLE && !seamless_landing()) {
        if (msg == WM_MOUSEMOVE && (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
            drag_portal(edge, inside && d < 60);
        if (msg == WM_LBUTTONUP)
            drag_portal(edge, 0);
    }
    if (mode == POINTER_CONNECTING &&
        (msg != WM_MOUSEMOVE || !inside || d > (seamless_capture_drag() ? 18 : 3)))
        seamless_mouse_cancel();
    if (mode == POINTER_IDLE && msg == WM_MOUSEMOVE && inside) {
        if (d >= 5)
            armed = 1;
        if (armed && d <= 0 && !held()) {
            POINT next = {x, y};
            if (edge == EDGE_LEFT)
                next.x--;
            else if (edge == EDGE_RIGHT)
                next.x++;
            else if (edge == EDGE_TOP)
                next.y--;
            else
                next.y++;
            if (!MonitorFromPoint(next, MONITOR_DEFAULTTONULL)) {
                armed = 0;
                seamless_mouse_enter(edge_fraction(edge, x, y, w, h));
            }
        }
    }
    return CallNextHookEx(NULL, code, msg, lp);
}
int mouse_setup(int side) {
    if (side && !anchor_window) {
        HINSTANCE instance = GetModuleHandleW(NULL);
        WNDCLASSW cls = {0};
        cls.hInstance = instance;
        cls.lpfnWndProc = anchor_proc;
        cls.lpszClassName = L"SeamlessPointerAnchor";
        RegisterClassW(&cls);
        anchor_window =
            CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, cls.lpszClassName,
                            L"", WS_POPUP, 0, 0, 9, 9, NULL, NULL, instance, NULL);
        if (!anchor_window) {
            ui_status("Не удалось подготовить указатель Windows");
            return 0;
        }
        SetLayeredWindowAttributes(anchor_window, 0, 1, LWA_ALPHA);
    }
    if (side && !hook) {
        hook = SetWindowsHookExW(WH_MOUSE_LL, intercept, GetModuleHandleW(NULL), 0);
        if (!hook) {
            ui_status("Windows не разрешила подключить мышь");
            return 0;
        }
    }
    drag_badge(0, 0, 0);
    drag_portal(side, 0);
    seamless_mouse_side(side);
    sync_capture();
    edge = side;
    armed = 0;
    if (!side && hook) {
        UnhookWindowsHookEx(hook);
        hook = NULL;
    }
    return 1;
}
static void append(INPUT *list, UINT *n, DWORD flags, DWORD data) {
    INPUT *i = &list[(*n)++];
    i->type = INPUT_MOUSE;
    i->mi.dwFlags = flags;
    i->mi.mouseData = data;
    i->mi.dwExtraInfo = INPUT_MARK;
}
int mouse_inject(int x, int y, int old, int next, int vertical, int horizontal) {
    int w, h;
    mouse_dimensions(&w, &h);
    if (w < 2 || h < 2)
        return 0;
    if ((next | old) & 1) {
        int side = 0, along = 0;
        seamless_mouse_state(&side, &along);
        int local = side % 2 ? side + 1 : side - 1;
        drag_portal(local, (next & 1) && edge_distance(local, x, y, w, h) < 60);
    }
    INPUT list[6] = {0};
    UINT n = 0;
    append(list, &n, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, 0);
    list[0].mi.dx = (LONG)(((int64_t)x * 65536 + 32768) / w);
    list[0].mi.dy = (LONG)(((int64_t)y * 65536 + 32768) / h);
    DWORD down[] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN};
    DWORD up[] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP};
    for (int b = 0; b < 3; b++)
        if ((old ^ next) & (1 << b))
            append(list, &n, next & (1 << b) ? down[b] : up[b], 0);
    if (vertical)
        append(list, &n, MOUSEEVENTF_WHEEL, (DWORD)vertical);
    if (horizontal)
        append(list, &n, MOUSEEVENTF_HWHEEL, (DWORD)horizontal);
    return SendInput(n, list, sizeof(INPUT)) == n;
}
