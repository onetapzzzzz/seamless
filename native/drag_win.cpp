#define UNICODE
#define _UNICODE
#include <exdisp.h>
#include <oleacc.h>
#include <shellapi.h>
#include <shlguid.h>
#include <shlobj.h>
#include <wchar.h>
#include <windows.h>
#include "MagneticMorphGeometry.h"
extern "C" {
#include "mouse_geometry.h"
}

extern "C" void paint_tile(HWND, const char *, double, int, int, bool, Magnet *, MorphPlacement);
static HWND strip, badge;
static char badgeName[384] = "Файл";
static ULONGLONG badgeStart;
static volatile LONG badgeMode;
static int shownMode, shownEdge;
static bool ticking;
static bool animate = true;

static volatile LONG badge_pos = -1, badge_queued;
static int edge;
static volatile LONG wanted;
#define CHANGE (WM_APP + 101)

static Magnet spring;
static MorphPlacement placement;
static POINT sourceOffset;
static int sourceSize = 32;

// Explorer may expose its square drag bitmap and pointer hotspot. Other OLE
// sources can omit the optional format or provide a composite with a label.
static void readDragMetrics(IDataObject *data) {
    sourceOffset = {0,0};
    sourceSize = 32;
    FORMATETC fmt = {(CLIPFORMAT)RegisterClipboardFormatW(L"DragImageBits"), nullptr,
                     DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium = {};
    if (FAILED(data->GetData(&fmt,&medium)))
        return;
    if (medium.tymed == TYMED_HGLOBAL && GlobalSize(medium.hGlobal) >= sizeof(SHDRAGIMAGE)) {
        auto image = (const SHDRAGIMAGE *)GlobalLock(medium.hGlobal);
        if (image) {
            int w = image->sizeDragImage.cx, h = image->sizeDragImage.cy;
            if (w == h && w >= 8 && w <= 96 && image->ptOffset.x >= 0 && image->ptOffset.x < w
                && image->ptOffset.y >= 0 && image->ptOffset.y < h) {
                sourceSize = w;
                sourceOffset = {w/2-image->ptOffset.x,h/2-image->ptOffset.y};
            }
            GlobalUnlock(medium.hGlobal);
        }
    }
    ReleaseStgMedium(&medium);
}
static unsigned badgeTint = SEAM_DEFAULT_COLOR;
extern "C" unsigned drag_icon_tint(const char *path) {
    seamless_set_icon(NULL);
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
    if (!n)
        return SEAM_DEFAULT_COLOR;
    wchar_t *wide = (wchar_t *)calloc(n, sizeof(wchar_t));
    if (!wide)
        return SEAM_DEFAULT_COLOR;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, n);
    SHFILEINFOW info = {};
    auto found = SHGetFileInfoW(wide, 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON);
    free(wide);
    if (!found || !info.hIcon)
        return SEAM_DEFAULT_COLOR;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 32;
    bi.bmiHeader.biHeight = -32;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HDC dc = CreateCompatibleDC(nullptr);
    void *bits = nullptr;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    unsigned tint = SEAM_DEFAULT_COLOR;
    if (dc && bm) {
        auto old = SelectObject(dc, bm);
        uint8_t dark[4096];
        memset(bits, 0, sizeof(dark));
        DrawIconEx(dc, 0, 0, info.hIcon, 32, 32, 0, nullptr, DI_NORMAL);
        GdiFlush();
        memcpy(dark, bits, sizeof(dark));
        memset(bits, 255, sizeof(dark));
        DrawIconEx(dc, 0, 0, info.hIcon, 32, 32, 0, nullptr, DI_NORMAL);
        GdiFlush();
        for (int i = 0; i < 4096; i += 4) {
            int delta = ((uint8_t *)bits)[i] - dark[i];
            dark[i + 3] = 255 - (delta > 0 ? delta : 0);
        }
        tint = icon_tint(dark, 1024, 1);
        for (int i = 0; i < 4096; i += 4) {
            uint8_t blue = dark[i];
            dark[i] = dark[i + 2];
            dark[i + 2] = blue;
        }
        seamless_set_icon(dark);
        SelectObject(dc, old);
    }
    if (bm)
        DeleteObject(bm);
    if (dc)
        DeleteDC(dc);
    DestroyIcon(info.hIcon);
    return tint;
}
extern "C" void drag_set_tint(unsigned rgb) {
    if (strip)
        PostMessageW(strip, CHANGE + 3, rgb, 0);
}
class EdgeTarget final : public IDropTarget {
    bool offered = false;
    char *paths[64] = {};
    UINT count = 0;
    unsigned tint = SEAM_DEFAULT_COLOR;

  public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (!IsEqualIID(id, IID_IUnknown) && !IsEqualIID(id, IID_IDropTarget))
            return E_NOINTERFACE;
        *out = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *data, DWORD, POINTL p,
                                        DWORD *effect) override {
        end_offer();
        FORMATETC fmt = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium = {};
        if (SUCCEEDED(data->GetData(&fmt, &medium))) {
            HDROP drop = (HDROP)medium.hGlobal;
            count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);

            bool ok = count && count <= 64;
            for (UINT i = 0; i < count && ok; i++) {
                UINT n = DragQueryFileW(drop, i, nullptr, 0);
                wchar_t *wide = (wchar_t *)calloc(n + 1, sizeof(wchar_t));
                if (wide && DragQueryFileW(drop, i, wide, n + 1)) {
                    int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, nullptr,
                                                   0, nullptr, nullptr);
                    if (size) {
                        paths[i] = (char *)malloc(size);
                        if (paths[i])
                            WideCharToMultiByte(CP_UTF8, 0, wide, -1, paths[i], size, nullptr,
                                                nullptr);
                    }
                }
                free(wide);
                ok = paths[i] != nullptr;
            }
            if (ok) {
                readDragMetrics(data);
                tint = drag_icon_tint(paths[0]);
                drag_set_tint(tint);
                const char *base = strrchr(paths[0], 92);
                drag_badge_name(base ? base + 1 : paths[0]);
            } else
                end_offer();
            ReleaseStgMedium(&medium);
        }
        return DragOver(0, p, effect);
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL p, DWORD *effect) override {
        if (count && !offered) {
            int w, h;
            mouse_dimensions(&w, &h);
            if (edge_distance(edge, p.x, p.y, w, h) <= 11) {
                offered = seamless_drag_offer(paths, count, edge_fraction(edge, p.x, p.y, w, h),
                                              tint, sourceSize) != 0;
            }
            drag_badge(p.x, p.y, offered ? 3 : 4);
        }
        *effect = offered ? (*effect & DROPEFFECT_COPY) : 0;
        return S_OK;
    }
    bool active() const { return offered; }
    void end_offer() {
        if (count && !offered)
            drag_badge(0, 0, 0);
        for (auto &path : paths) {
            free(path);
            path = nullptr;
        }
        count = 0;
        offered = false;
        if (!InterlockedCompareExchange(&wanted, 0, 0))
            PostMessageW(strip, CHANGE, 0, 0);
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        end_offer();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject *, DWORD, POINTL, DWORD *effect) override {
        *effect = 0;
        end_offer();
        return S_OK;
    }
};
static EdgeTarget target;
static LRESULT CALLBACK portal_proc(HWND hwnd, UINT m, WPARAM wp, LPARAM lp) {
    if (m == CHANGE + 4) {
        if (InterlockedCompareExchange(&badge_pos, 0, 0) == -1)
            ShowWindow(badge, SW_HIDE);
        return 0;
    }
    if (m == CHANGE + 3) {
        badgeTint = (unsigned)wp;
        ui_drag_tint(badgeTint);
        InvalidateRect(badge, nullptr, FALSE);
        return 0;
    }
    if (m == CHANGE + 2) {
        char *name = (char *)lp;
        lstrcpynA(badgeName, name, sizeof(badgeName));
        free(name);
        InvalidateRect(badge, nullptr, FALSE);
        return 0;
    }
    if (hwnd == badge && m == WM_NCHITTEST)
        return HTTRANSPARENT;
    if (m == WM_TIMER && wp == 1) {
        if (hwnd == badge) {
            InvalidateRect(hwnd, nullptr, FALSE);
            if (GetTickCount64() - ((shownMode == 1 || shownMode == 4)
                                        ? (ULONGLONG)(spring.lastSample * 1000)
                                        : badgeStart) >
                (shownMode == 2   ? 280
                 : shownMode == 3 ? 490
                                  : 410)) {
                KillTimer(hwnd, 1);
                ticking = false;
                if (shownMode != 1 && shownMode != 4) {
                    shownMode = 0;
                    ShowWindow(hwnd, SW_HIDE);
                }
            }
        }
        return 0;
    }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        if (hwnd == badge) {
            paint_tile(hwnd, badgeName, (GetTickCount64() - badgeStart) * .001, shownMode,
                       shownEdge, !animate, &spring, placement);
        } else {
            HBRUSH bg = (HBRUSH)GetStockObject(BLACK_BRUSH);
            FillRect(dc, &r, bg);

        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (m == CHANGE + 1) {
        InterlockedExchange(&badge_queued, 0);
        LONG pos = InterlockedCompareExchange(&badge_pos, 0, 0);
        if (pos == -1) {
            if (shownMode == 1 || shownMode == 4)
                ShowWindow(badge, SW_HIDE);
            return 0;
        }
        int x = LOWORD(pos), y = HIWORD(pos), w, h;
        mouse_dimensions(&w, &h);
        int mode = InterlockedCompareExchange(&badgeMode, 0, 0);
        bool begin = !IsWindowVisible(badge) || mode != shownMode;
        int previous = shownMode;
        shownMode = mode;
        if (begin) {
            int side = 0, along = 0;
            int state = seamless_mouse_state(&side, &along);
            shownEdge = (mode == 3 || mode == 4)     ? edge
                        : state == POINTER_RECEIVING ? (side % 2 ? side + 1 : side - 1)
                                                     : side;
            badgeStart = GetTickCount64();
            ticking = SetTimer(badge, 1, 16, nullptr) != 0;
        }
        bool source = mode == 3 || mode == 4;
        if (source) {
            x += sourceOffset.x;
            y += sourceOffset.y;
        }
        magnet_sample(&spring, edge_distance(shownEdge, x, y, w, h), shownEdge <= 2 ? y : x,
                      GetTickCount64() * .001, mode, begin && !(previous == 4 && mode == 3));
        if (!ticking && (mode == 1 || mode == 4))
            ticking = SetTimer(badge, 1, 16, nullptr) != 0;
        int left = x - 120, top = y - 51;
        if (left < 0)
            left = 0;
        if (top < 0)
            top = 0;
        if (left > w - 240)
            left = w - 240;
        if (top > h - 102)
            top = h - 102;
        placement = {(double)(x-left), (double)(y-top),
                     (double)edge_distance(shownEdge,x,y,w,h), source ? sourceSize/2. : 16};
        SetWindowPos(badge, HWND_TOPMOST, left, top, 240, 102, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (begin)
            paint_tile(badge, badgeName, 0, mode, shownEdge, !animate, &spring, placement);
        return 0;
    }
    if (m == CHANGE) {
        int side = InterlockedCompareExchange(&wanted, 0, 0);
        if (!side) {
            if (!target.active())
                ShowWindow(strip, SW_HIDE);
            return 0;
        }
        edge = side;
        int w, h;
        mouse_dimensions(&w, &h);
        SetWindowPos(strip, HWND_TOPMOST, side == EDGE_RIGHT ? w - 60 : 0,
                     side == EDGE_BOTTOM ? h - 60 : 0, side <= EDGE_RIGHT ? 60 : w,
                     side <= EDGE_RIGHT ? h : 60, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        return 0;
    }
    return DefWindowProcW(hwnd, m, wp, lp);
}
extern "C" void drag_windows_init(HWND main) {
    (void)main;
    BOOL effects = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &effects, 0);
    animate = effects;
    WNDCLASSW c = {};
    c.lpfnWndProc = portal_proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"SeamlessFileEdge";
    c.hbrBackground = (HBRUSH)GetStockObject(GRAY_BRUSH);
    RegisterClassW(&c);
    strip = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName,
                            L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, c.hInstance, nullptr);
    badge = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                            c.lpszClassName, L"", WS_POPUP, 0, 0, 114, 24, nullptr, nullptr,
                            c.hInstance, nullptr);
    if (badge) {

        SendMessageW(badge, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), 0);
    }
    if (strip) {
        SetLayeredWindowAttributes(strip, 0, 1, LWA_ALPHA);
        if (FAILED(RegisterDragDrop(strip, &target))) {
            DestroyWindow(strip);
            strip = nullptr;
        }
    }
}
extern "C" void drag_windows_close() {
    if (badge)
        DestroyWindow(badge);
    if (strip) {
        RevokeDragDrop(strip);
        DestroyWindow(strip);
        strip = nullptr;
    }
}
extern "C" void drag_portal(int side, int visible) {
    int next = visible ? side : 0;
    if (InterlockedExchange(&wanted, next) != next && strip)
        PostMessageW(strip, CHANGE, 0, 0);
}

// Match the shell view actually under the pointer, including the active Explorer tab.
template <class T> struct Com {
    T *p = nullptr;
    ~Com() {
        if (p)
            p->Release();
    }
    T *operator->() const { return p; }
};
static bool class_is(HWND h, const wchar_t *name) {
    wchar_t cls[96] = {};
    return GetClassNameW(h, cls, 96) && !wcscmp(cls, name);
}
static bool shell_folder(HWND hit, wchar_t *base) {
    HWND root = GetAncestor(hit, GA_ROOT);
    if (class_is(root, L"Progman") || class_is(root, L"WorkerW")) {
        bool view = false;
        for (HWND h = hit; h && h != root; h = GetParent(h))
            if (class_is(h, L"SHELLDLL_DefView"))
                view = true;
        PWSTR path = nullptr;
        if (!view || FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &path)))
            return false;
        bool ok = wcslen(path) < 32768;
        if (ok)
            wcscpy(base, path);
        CoTaskMemFree(path);
        return ok;
    }
    if (!class_is(root, L"CabinetWClass") && !class_is(root, L"ExploreWClass"))
        return false;
    Com<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(&windows.p))))
        return false;
    long count = 0;
    windows->get_Count(&count);
    for (long i = 0; i < count; i++) {
        VARIANT index = {};
        index.vt = VT_I4;
        index.lVal = i;
        Com<IDispatch> item;
        Com<IWebBrowserApp> browser;
        if (FAILED(windows->Item(index, &item.p)) || !item.p ||
            FAILED(item->QueryInterface(IID_PPV_ARGS(&browser.p))))
            continue;
        SHANDLE_PTR handle = 0;
        if (FAILED(browser->get_HWND(&handle)) || (HWND)handle != root)
            continue;
        Com<IServiceProvider> provider;
        Com<IShellBrowser> shell;
        Com<IShellView> view;
        Com<IFolderView> folder;
        Com<IPersistFolder2> persist;
        if (FAILED(item->QueryInterface(IID_PPV_ARGS(&provider.p))) ||
            FAILED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shell.p))) ||
            FAILED(shell->QueryActiveShellView(&view.p)))
            continue;
        HWND pane = nullptr;
        if (FAILED(view->GetWindow(&pane)) || !(hit == pane || IsChild(pane, hit)) ||
            !IsWindowVisible(pane))
            continue;
        if (FAILED(view->QueryInterface(IID_PPV_ARGS(&folder.p))) ||
            FAILED(folder->GetFolder(IID_PPV_ARGS(&persist.p))))
            continue;
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (FAILED(persist->GetCurFolder(&pidl)) || !pidl)
            continue;
        BOOL ok = SHGetPathFromIDListEx(pidl, base, 32768, GPFIDL_DEFAULT);
        CoTaskMemFree(pidl);
        if (ok)
            return true;
    }
    return false;
}
static bool resolve(POINT pt, char *out, size_t cap) {
    HWND hit = WindowFromPoint(pt);
    wchar_t *base = (wchar_t *)calloc(32768, sizeof(wchar_t));
    if (!base)
        return false;
    bool ok = shell_folder(hit, base);
    if (ok) {
        Com<IAccessible> element;
        VARIANT child = {};
        if (SUCCEEDED(AccessibleObjectFromPoint(pt, &element.p, &child))) {
            VARIANT role = {};
            BSTR name = nullptr;
            if (SUCCEEDED(element->get_accRole(child, &role)) && role.vt == VT_I4 &&
                role.lVal == ROLE_SYSTEM_LISTITEM &&
                SUCCEEDED(element->get_accName(child, &name)) && name) {
                size_t len = wcslen(base);
                if (!wcspbrk(name, L"/\\:") && wcscmp(name, L".") && wcscmp(name, L"..") &&
                    len + 1 + wcslen(name) < 32768) {
                    wcscat(base, L"\\");
                    wcscat(base, name);
                    DWORD attr = GetFileAttributesW(base);
                    ok = attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
                } else
                    ok = false;
            }
            SysFreeString(name);
            VariantClear(&role);
            VariantClear(&child);
        }
    }
    if (ok)
        ok = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, base, -1, out, (int)cap, nullptr,
                                 nullptr) > 0;
    free(base);
    return ok;
}
extern "C" int drop_directory(int x, int y, char *out, size_t cap) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr))
        return 0;
    // The mouse-up queues a hide on the UI thread, but the file worker can
    // reach WindowFromPoint first and hit our own still-visible preview.
    if (badge && strip)
        SendMessageTimeoutW(strip, CHANGE + 4, 0, 0, SMTO_ABORTIFHUNG, 500, nullptr);
    bool ok = resolve(POINT{x, y}, out, cap);
    CoUninitialize();
    return ok;
}

extern "C" void drag_badge(int x, int y, int visible) {
    if (!strip || !badge)
        return;
    InterlockedExchange(&badgeMode, visible);
    InterlockedExchange(&badge_pos, visible ? MAKELONG(x, y) : -1);
    if (!InterlockedExchange(&badge_queued, 1))
        PostMessageW(strip, CHANGE + 1, 0, 0);
}

extern "C" void drag_badge_name(const char *s) {
    char *copy = _strdup(s);
    if (copy && !PostMessageW(strip, CHANGE + 2, 0, (LPARAM)copy))
        free(copy);
}
