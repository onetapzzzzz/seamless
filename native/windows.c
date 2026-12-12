#define UNICODE
#define _UNICODE
#define COBJMACROS
#include <wchar.h>
#include <windows.h>
#include <ole2.h>
#include <math.h>
#include <windowsx.h>

#include <commctrl.h>
#include <shellapi.h>
#include <stdlib.h>
#include "window_stream.h"
#include "client.h"
#include "mouse.h"
#include "scene.h"
void paint_init(void);
void paint_close(void);
void paint_scene(HDC, Gesture *, double, int, int);
static HWND direction;

static HWND window;
static wchar_t status_text[640];
static Gesture gesture;
void ui_drag_tint(unsigned tint) {
    gesture.tint = tint;
    gesture.hasTint = 1;
}
static BOOL online, sourceMac;
static wchar_t neighbor[256] = L"Ищем устройство в локальной сети";
static HFONT heading, brand, body;
static HBRUSH paper;

static BOOL dragging, motion = TRUE;
static double mx, my, tx, ty;
static int hover[4], want[4];
static POINT magnet[4];
static ULONGLONG changed;
enum { STATUS_MESSAGE = WM_APP + 1, NEIGHBOR_MESSAGE, VISUAL_MESSAGE, TRANSFER_MESSAGE, ANIMATE = 2 };
#define BG RGB(246, 248, 254)
#define INK RGB(23, 32, 50)
#define BLUE RGB(39, 87, 190)

static double now(void) { return GetTickCount64() * .001; }
static void animate(void) {
    if (window && !IsIconic(window))
        SetTimer(window, ANIMATE, 16, NULL);
}
void ui_neighbor(const char *, int);
typedef struct {
    int phase, mac;
    char name[384];
} Visual;
void ui_gesture(int p, const char *name, int mac) {
    Visual *v = calloc(1, sizeof(*v));
    if (!v)
        return;
    v->phase = p;
    v->mac = mac;
    if (name)
        lstrcpynA(v->name, name, sizeof(v->name));
    if (!PostMessageW(window, VISUAL_MESSAGE, 0, (LPARAM)v))
        free(v);
}

static wchar_t *to_wide(const char *text) {
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (!length)
        return NULL;
    wchar_t *result = calloc((size_t)length, sizeof(wchar_t));
    if (result)
        MultiByteToWideChar(CP_UTF8, 0, text, -1, result, length);
    return result;
}
void ui_transfer(const char *text, int percent) {
    wchar_t *message = text ? to_wide(text) : NULL;
    if (!PostMessageW(window, TRANSFER_MESSAGE, (WPARAM)(INT_PTR)percent, (LPARAM)message))
        free(message);
}

static void transfer_panel(HWND owner, const wchar_t *message, int percent) {
    static HWND panel, caption, bar;
    static BOOL marquee;
    if (!message) {
        if (panel) {
            SendMessageW(bar, PBM_SETMARQUEE, FALSE, 0);
            marquee = FALSE;
            ShowWindow(panel, SW_HIDE);
        }
        return;
    }
    if (!panel) {
        INITCOMMONCONTROLSEX init = {sizeof(init), ICC_PROGRESS_CLASS};
        InitCommonControlsEx(&init);
        panel = CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
            L"STATIC",L"",WS_POPUP|WS_BORDER,0,0,320,78,NULL,NULL,NULL,NULL);
        SetLayeredWindowAttributes(panel,0,255,LWA_ALPHA);
        caption = CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE|SS_NOPREFIX|SS_ENDELLIPSIS,
            12,7,294,43,panel,NULL,NULL,NULL);
        SendMessageW(caption,WM_SETFONT,(WPARAM)body,FALSE);
        bar = CreateWindowW(PROGRESS_CLASSW,L"",WS_CHILD|WS_VISIBLE|PBS_SMOOTH,
            12,57,294,8,panel,NULL,NULL,NULL);
    }
    SetWindowTextW(caption,message);
    if ((percent < 0) != marquee || !IsWindowVisible(panel)) {
        marquee = percent < 0;
        LONG_PTR style = GetWindowLongPtrW(bar,GWL_STYLE);
        SetWindowLongPtrW(bar,GWL_STYLE,marquee ? style|PBS_MARQUEE : style&~PBS_MARQUEE);
        SendMessageW(bar,PBM_SETMARQUEE,marquee,45);
    }
    if (!marquee) SendMessageW(bar,PBM_SETPOS,percent,0);
    if (!IsWindowVisible(panel)) {
        MONITORINFO info = {sizeof(info)};
        GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTOPRIMARY),&info);
        SetWindowPos(panel,HWND_TOPMOST,info.rcWork.right-336,info.rcWork.bottom-94,320,78,
                     SWP_NOACTIVATE|SWP_SHOWWINDOW);
    }
}
void ui_status(const char *text) {
    wchar_t *message = to_wide(text);
    if (message && !PostMessageW(window, STATUS_MESSAGE, 0, (LPARAM)message))
        free(message);
}
void ui_open_directory(const char *path) {
    wchar_t *wide = to_wide(path);
    if (wide) {
        ShellExecuteW(window, L"open", wide, NULL, NULL, SW_SHOWNORMAL);
        free(wide);
    }
}
static void action(int kind, const wchar_t *path) {
    int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, NULL, 0, NULL, NULL);
    char *utf8 = length ? malloc((size_t)length) : NULL;
    if (utf8) {
        WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, length, NULL, NULL);
        seamless_action(kind, utf8);
        free(utf8);
    }
}
void ui_neighbor(const char *text, int active) {
    wchar_t *v = to_wide(text);
    if (v && !PostMessageW(window, NEIGHBOR_MESSAGE, active, (LPARAM)v))
        free(v);
}
static void choose(int id) {
    if (id == OPEN_INBOX) {
        seamless_action(id, NULL);
        return;
    }
    HMENU m = CreatePopupMenu();
    char name[256];
    unsigned char keys[16][32];
    int n = 0;
    while (n < 16 && seamless_candidate(n, name, sizeof(name), keys[n])) {
        wchar_t *v = to_wide(name);
        if (v) {
            AppendMenuW(m, MF_STRING, 100 + n, v);
            free(v);
        }
        n++;
    }
    if (n)
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 10, L"Адрес этого компьютера");
    AppendMenuW(m, MF_STRING, 11, L"Забыть устройство…");
    RECT r;
    GetWindowRect(GetDlgItem(window, SETTINGS), &r);
    int item =
        TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTALIGN, r.right, r.bottom + 3, 0, window, NULL);
    DestroyMenu(m);
    if (item >= 100 && item < 100 + n)
        seamless_select(keys[item - 100]);
    if (item == 10)
        seamless_addresses();
    if (item == 11 && MessageBoxW(window, L"Забыть связанное устройство?", L"Seamless",
                                  MB_YESNO | MB_DEFBUTTON2) == IDYES)
        seamless_action(FORGET, NULL);
}
static LRESULT CALLBACK hover_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id,
                                   DWORD_PTR ref) {
    (void)ref;
    if (msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE)
        animate();
    if (msg == WM_MOUSEMOVE) {
        RECT r;
        GetClientRect(hwnd, &r);
        magnet[id].x = motion ? (GET_X_LPARAM(lp) - r.right / 2) / 15 : 0;
        magnet[id].y = motion ? (GET_Y_LPARAM(lp) - r.bottom / 2) / 10 : 0;
        if (!want[id]) {
            TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&t);
            want[id] = 8;
        }
        InvalidateRect(hwnd, NULL, FALSE);
    } else if (msg == WM_MOUSELEAVE) {
        want[id] = 0;
        magnet[id] = (POINT){0, 0};
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
static HWND button(HWND hwnd, const wchar_t *text, int id, int x, int y, int w, int h) {
    HWND b = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, x, y,
                           w, h, hwnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SetWindowSubclass(b, hover_proc, id, 0);
    return b;
}
static void draw_button(DRAWITEMSTRUCT *item) {
    HDC dc = item->hDC;
    RECT r = item->rcItem;
    int id = item->CtlID;
    int light = hover[id];
    if (item->itemState & ODS_SELECTED)
        light = 8;
    COLORREF fill = id == OPEN_INBOX ? RGB(223 - light * 2, 233 - light, 255)
                                     : RGB(232 - light * 2, 236 - light, 247);
    FillRect(dc, &r, paper);
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, (item->itemState & ODS_FOCUS) ? BLUE : fill);
    HGDIOBJ ob = SelectObject(dc, brush), op = SelectObject(dc, pen);
    RoundRect(dc, 0, 0, r.right, r.bottom, 20, 20);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(brush);
    DeleteObject(pen);
    wchar_t text[64];
    GetWindowTextW(item->hwndItem, text, 64);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, id == OPEN_INBOX ? BLUE : INK);
    SelectObject(dc, body);
    OffsetRect(&r, magnet[id].x, magnet[id].y);
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
}
static void point_at(POINT p, BOOL drag) {
    animate();
    tx = motion ? fmax(-1, fmin(1, (p.x - 330) / 220.)) * (drag ? 13 : 6) : 0;
    ty = motion ? fmax(-1, fmin(1, (p.y - 145) / 95.)) * (drag ? 8 : 4) : 0;
}
static void set_drag(BOOL active) {
    if (active == dragging)
        return;
    dragging = active;
    RECT r = {0, 76, 660, 267};
    InvalidateRect(window, &r, FALSE);
    if (!active)
        point_at((POINT){330, 145}, FALSE);
}
// OLE supplies the drag position before release. Coordinates stay in the local window.
static HRESULT STDMETHODCALLTYPE drop_query(IDropTarget *self, REFIID iid, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IDropTarget) && !IsEqualIID(iid, &IID_IUnknown))
        return E_NOINTERFACE;
    *out = self;
    return S_OK;
}
static ULONG STDMETHODCALLTYPE drop_ref(IDropTarget *self) {
    (void)self;
    return 1;
}
static HRESULT STDMETHODCALLTYPE drag_over(IDropTarget *self, DWORD keys, POINTL where,
                                           DWORD *effect) {
    (void)self;
    (void)keys;
    POINT p = {where.x, where.y};
    ScreenToClient(window, &p);
    if (dragging) {
        gesture.tracking = p.x > 15 && p.y > 15 && p.x < 645 && p.y < 399;
        track_window(&gesture, p.x, p.y, now());
        point_at(p, TRUE);
    }
    *effect = dragging ? (*effect & DROPEFFECT_COPY) : DROPEFFECT_NONE;
    return S_OK;
}
static FORMATETC drop_format = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
static HRESULT STDMETHODCALLTYPE drag_enter(IDropTarget *self, IDataObject *data, DWORD keys,
                                            POINTL p, DWORD *effect) {
    STGMEDIUM medium;
    BOOL valid = SUCCEEDED(IDataObject_GetData(data, &drop_format, &medium));
    if (valid) {
        WCHAR path[32768];
        char name[384] = "Файл";
        if (DragQueryFileW((HDROP)medium.hGlobal, 0, path, 32768)) {
            int size = WideCharToMultiByte(CP_UTF8, 0, path, -1, NULL, 0, NULL, NULL);
            char *utf = size ? malloc(size) : NULL;
            if (utf) {
                WideCharToMultiByte(CP_UTF8, 0, path, -1, utf, size, NULL, NULL);
                ui_drag_tint(drag_icon_tint(utf));
                free(utf);
            }
            WCHAR *leaf = wcsrchr(path, L'\\');
            WideCharToMultiByte(CP_UTF8, 0, leaf ? leaf + 1 : path, -1, name, sizeof(name), NULL,
                                NULL);
        }
        ReleaseStgMedium(&medium);
        sourceMac = FALSE;
        phase(&gesture, VIS_LIFT, name, now());
        animate();
    }
    set_drag(valid);
    return drag_over(self, keys, p, effect);
}
static HRESULT STDMETHODCALLTYPE drag_leave(IDropTarget *self) {
    (void)self;
    phase(&gesture, VIS_CANCEL, NULL, now());
    animate();
    set_drag(FALSE);
    return S_OK;
}
static void send_files(HDROP drop) {
    UINT count = DragQueryFileW(drop, 0xffffffff, NULL, 0);
    for (UINT i = 0; i < count; i++) {
        UINT len = DragQueryFileW(drop, i, NULL, 0);
        wchar_t *path = calloc((size_t)len + 1, sizeof(wchar_t));
        if (path) {
            if (DragQueryFileW(drop, i, path, len + 1))
                action(SEND_FILE, path);
            free(path);
        }
    }
}
static HRESULT STDMETHODCALLTYPE drop_files(IDropTarget *self, IDataObject *data, DWORD keys,
                                            POINTL p, DWORD *effect) {
    drag_over(self, keys, p, effect);
    STGMEDIUM medium;
    if (*effect && SUCCEEDED(IDataObject_GetData(data, &drop_format, &medium))) {
        send_files((HDROP)medium.hGlobal);
        ReleaseStgMedium(&medium);
    } else
        *effect = DROPEFFECT_NONE;
    phase(&gesture, *effect ? VIS_WAIT : VIS_CANCEL, NULL, now());
    animate();
    set_drag(FALSE);
    return S_OK;
}
static IDropTargetVtbl drop_vtbl = {drop_query, drop_ref,   drop_ref,  drag_enter,
                                    drag_over,  drag_leave, drop_files};
static IDropTarget drop_target = {&drop_vtbl};
static BOOL registered;
static void text_line(HDC dc, HFONT font, const wchar_t *text, RECT r, UINT align, COLORREF tint) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, tint);
    SelectObject(dc, font);
    DrawTextW(dc, text, -1, &r, align | DT_NOPREFIX);
}
static LRESULT CALLBACK handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        direction = CreateWindowW(L"COMBOBOX", NULL,
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST, 267, 23,
                                  169, 170, hwnd, (HMENU)(INT_PTR)20, GetModuleHandleW(NULL), NULL);
        const wchar_t *names[] = {L"Мышь выключена", L"Сосед слева", L"Сосед справа",
                                  L"Сосед сверху", L"Сосед снизу"};
        for (int i = 0; i < 5; i++)
            SendMessageW(direction, CB_ADDSTRING, 0, (LPARAM)names[i]);
        SendMessageW(direction, CB_SETCURSEL, 0, 0);
        SendMessageW(direction, WM_SETFONT, (WPARAM)body, TRUE);
        button(hwnd, L"Входящие ↗", OPEN_INBOX, 447, 21, 127, 34);
        button(hwnd, L"⚙", SETTINGS, 585, 21, 42, 34);
        return 0;
    }
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED)
            KillTimer(hwnd, ANIMATE);
        else
            animate();
        return 0;
    case WM_MOUSEMOVE: {
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (p.y < 65 || p.y > 250)
            p = (POINT){330, 145};
        point_at(p, FALSE);
        TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE:
        point_at((POINT){330, 145}, FALSE);
        return 0;
    case WM_HOTKEY:
        if (wp==410 && !seamless_stop_stream()) {
            HWND selected=GetForegroundWindow();DWORD pid=0;
            GetWindowThreadProcessId(selected,&pid);
            if (selected && pid && pid!=GetCurrentProcessId())
                seamless_share_window((uintptr_t)selected,pid);
        }
        return 0;
    case TRANSFER_MESSAGE:
        transfer_panel(hwnd,(const wchar_t *)lp,(int)(INT_PTR)wp);
        free((void *)lp);
        return 0;
    case WM_TIMER:
        if (wp == 66) {
            KillTimer(hwnd, 66);
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (wp == ANIMATE) {
            double age = now() - gesture.start;
            if (dragging && gesture.tracking && age > .15 && gesture.phase == VIS_LIFT)
                phase(&gesture, VIS_EDGE, NULL, now());
            else if (dragging && gesture.tracking && age > .19 && gesture.phase == VIS_EDGE)
                phase(&gesture, VIS_PULL, NULL, now());
            else if (age > .34 && gesture.phase == VIS_PULL)
                phase(&gesture, VIS_HOVER, NULL, now());
            mx += (tx - mx) * .24;
            my += (ty - my) * .24;
            gesture.x = mx / 10;
            gesture.y = my / 6;
            BOOL active = fabs(tx - mx) + fabs(ty - my) > .08 ||
                          (now() - gesture.start < .48 ||
                           (gesture.phase == VIS_WAIT && now() - gesture.pickup < .85)) ||
                          GetTickCount64() - changed < 240;
            for (int i = 1; i <= 3; i++)
                if (hover[i] != want[i]) {
                    hover[i] += hover[i] < want[i] ? 1 : -1;
                    InvalidateRect(GetDlgItem(hwnd, i), NULL, FALSE);
                    active = TRUE;
                }
            InvalidateRect(hwnd, NULL, FALSE);
            if (!active)
                KillTimer(hwnd, ANIMATE);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_DRAWITEM:
        draw_button((DRAWITEMSTRUCT *)lp);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == 20 && HIWORD(wp) == CBN_SELCHANGE) {
            int selected = (int)SendMessageW(direction, CB_GETCURSEL, 0, 0);
            if (!mouse_setup(selected))
                SendMessageW(direction, CB_SETCURSEL, 0, 0);
            else
                ui_status(selected ? "Подведите мышь к выбранному краю · Esc для возврата"
                                   : "Общая мышь выключена");
            return 0;
        }
        if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) >= 1 && LOWORD(wp) <= 3)
            choose(LOWORD(wp));
        return 0;
    case WM_DROPFILES:
        send_files((HDROP)wp);
        DragFinish((HDROP)wp);
        return 0;
    case VISUAL_MESSAGE: {
        Visual *v = (Visual *)lp;
        sourceMac = v->mac;
        phase(&gesture, v->phase, v->name, now());
        free(v);
        animate();
        return 0;
    }
    case NEIGHBOR_MESSAGE:
        online = (BOOL)wp;
        lstrcpynW(neighbor, (wchar_t *)lp, 256);
        free((void *)lp);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case STATUS_MESSAGE:
        lstrcpynW(status_text, (wchar_t *)lp, 640);
        free((void *)lp);
        changed = GetTickCount64();
        animate();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        // Composite the invalid area in memory so the idle pulse never flashes.
        RECT r;
        GetClientRect(hwnd, &r);
        int w = r.right, h = r.bottom;
        if (w && h) {
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bm = CreateCompatibleBitmap(dc, w, h);
            HGDIOBJ old = SelectObject(mem, bm);
            FillRect(mem, &r, paper);
            paint_scene(mem, &gesture, now(), motion, sourceMac);
            text_line(mem, brand, L"Seamless", (RECT){30, 18, 215, 59}, DT_SINGLELINE | DT_VCENTER,
                      INK);
            text_line(mem, heading,
                      dragging                    ? L"Отпустите файл"
                      : gesture.phase == VIS_WAIT ? L"Передача файла"
                                                  : L"Перетащите файл",
                      (RECT){16, 216, 644, 264}, DT_SINGLELINE | DT_CENTER | DT_VCENTER, INK);
            text_line(mem, body, status_text, (RECT){36, 270, 624, 322}, DT_CENTER | DT_WORDBREAK,
                      RGB(96, 109, 134));
            RECT rule = {32, 331, 628, 332};
            HBRUSH brush = CreateSolidBrush(RGB(212, 222, 238));
            FillRect(mem, &rule, brush);
            DeleteObject(brush);
            brush = CreateSolidBrush(online ? BLUE : RGB(160, 174, 197));
            HGDIOBJ oldBrush = SelectObject(mem, brush),
                    oldPen = SelectObject(mem, GetStockObject(NULL_PEN));
            Ellipse(mem, 34, 368, 43, 377);
            SelectObject(mem, oldPen);
            SelectObject(mem, oldBrush);
            DeleteObject(brush);
            text_line(mem, body, neighbor, (RECT){54, 355, 628, 390},
                      DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, RGB(79, 97, 124));
            BitBlt(dc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bm);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CLOSE: {
        int edge, along;
        if (seamless_mouse_state(&edge, &along)) {
            seamless_mouse_cancel();
            SetTimer(hwnd, 66, 50, NULL);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY:
        if (registered)
            RevokeDragDrop(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static HFONT font(int size, int weight) {
    return CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                       L"Segoe UI");
}
void drag_windows_init(HWND main);
void drag_windows_close(void);
void ui_run(void) {
    HINSTANCE instance = GetModuleHandleW(NULL);
    SetProcessDPIAware();
    OleInitialize(NULL);
    paint_init();
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);
    paper = CreateSolidBrush(BG);
    brand = font(27, FW_SEMIBOLD);
    heading = font(36, FW_SEMIBOLD);
    body = font(16, FW_NORMAL);

    WNDCLASSW cls = {0};
    cls.lpfnWndProc = handle;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.lpszClassName = L"SeamlessDesktop";
    if (!RegisterClassW(&cls))
        return;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT r = {0, 0, 660, 414};
    AdjustWindowRect(&r, style, FALSE);
    window = CreateWindowW(cls.lpszClassName, L"Seamless", style, CW_USEDEFAULT, CW_USEDEFAULT,
                           r.right - r.left, r.bottom - r.top, NULL, NULL, instance, NULL);
    if (!window)
        return;
    drag_windows_init(window);
    registered = SUCCEEDED(RegisterDragDrop(window, &drop_target));
    if (!registered)
        DragAcceptFiles(window, TRUE);
    ShowWindow(window, SW_SHOW);
    seamless_start();
    stream_watch();
    RegisterHotKey(window,410,MOD_ALT|MOD_SHIFT|MOD_NOREPEAT,VK_F10);
    int saved = seamless_mouse_preference();
    if (saved && mouse_setup(saved))
        SendMessageW(direction, CB_SETCURSEL, saved, 0);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    DeleteObject(body);
    DeleteObject(heading);
    DeleteObject(brand);
    paint_close();
    DeleteObject(paper);
    drag_windows_close();
    OleUninitialize();
}
