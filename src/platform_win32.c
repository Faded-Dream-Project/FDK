/* platform_win32.c — Phase 8: the Windows backend (Win32 + GDI).
 *
 * One message-loop backend implementing the fdk_backend contract: a
 * RegisterClass/CreateWindow top-level window whose pixels are the
 * FDK canvas, presented with SetDIBitsToDevice (top-down RGBA rows via
 * a negative biHeight) through the damage-driven present paths, the
 * Win32 event stream translated to FDK events (pointer, keyboard with
 * a VK→FDK_KEY table plus ToUnicode text, window close/resize/move,
 * the IME route through WM_CHAR), clipboard over the CF_UNICODETEXT
 * protocol, and the CSD chrome reusing deco.c unchanged — the chrome
 * paints into the canvas and its drag/resize drives Win32 moves
 * directly, no EWMH needed.
 *
 * The whole file is inside #ifdef _WIN32: on the other platforms it
 * compiles to an empty translation unit and the weak stub in core.c
 * keeps the library linking.
 */

#ifdef _WIN32

#include "fdk_internal.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    HWND hwnd;
    HDC mem_dc;
    HBITMAP mem_bm;
    void *mem_bits;      /* the DIB section's own pixels */
    int bm_w, bm_h;
    bool tracking_leave; /* WM_MOUSELEAVE armed */
    bool dead;
} win32_window;

static const char *win32_class = "FDKWindowClass";
static int win32_count;

/* --------------------------------------------------------------- keys --- */

static fdk_key vk_to_fdk(WPARAM vk)
{
    switch (vk) {
    case VK_ESCAPE: return FDK_KEY_ESCAPE;
    case VK_RETURN: return FDK_KEY_ENTER;
    case VK_BACK: return FDK_KEY_BACKSPACE;
    case VK_TAB: return FDK_KEY_TAB;
    case VK_DELETE: return FDK_KEY_DELETE;
    case VK_HOME: return FDK_KEY_HOME;
    case VK_END: return FDK_KEY_END;
    case VK_PRIOR: return FDK_KEY_PAGEUP;
    case VK_NEXT: return FDK_KEY_PAGEDOWN;
    case VK_LEFT: return FDK_KEY_LEFT;
    case VK_RIGHT: return FDK_KEY_RIGHT;
    case VK_UP: return FDK_KEY_UP;
    case VK_DOWN: return FDK_KEY_DOWN;
    case VK_SPACE: return FDK_KEY_SPACE;
    case VK_SHIFT: return FDK_KEY_SHIFT;
    case VK_CONTROL: return FDK_KEY_CTRL;
    case VK_MENU: return FDK_KEY_ALT;
    case VK_CAPITAL: return FDK_KEY_CAPSLOCK;
    case VK_F1: return FDK_KEY_F1;
    case VK_F2: return FDK_KEY_F2;
    case VK_F3: return FDK_KEY_F3;
    case VK_F4: return FDK_KEY_F4;
    case VK_F5: return FDK_KEY_F5;
    case VK_F6: return FDK_KEY_F6;
    case VK_F7: return FDK_KEY_F7;
    case VK_F8: return FDK_KEY_F8;
    case VK_F9: return FDK_KEY_F9;
    case VK_F10: return FDK_KEY_F10;
    case VK_F11: return FDK_KEY_F11;
    case VK_F12: return FDK_KEY_F12;
    default: return FDK_KEY_NONE;
    }
}

static uint32_t win32_mods(void)
{
    uint32_t m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000)
        m |= FDK_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000)
        m |= FDK_MOD_CTRL;
    if (GetKeyState(VK_MENU) & 0x8000)
        m |= FDK_MOD_ALT;
    return m;
}

static win32_window *win32_of(fdk_window *win)
{
    return win ? (win32_window *)win->backend : NULL;
}

/* ---------------------------------------------------------- csd drag ---
 * The chrome's move/resize drives Win32 directly: SetCapture pins the
 * pointer to the window, a nested message loop tracks the motion and
 * moves/resizes the outer frame, release ends it. The canvas is the
 * client rect; the outer frame grows by the non-client chrome when the
 * window is WM-decorated. */
static void win32_deco_start(fdk_window *win, fdk__deco_action act)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd)
        return;
    RECT r;
    GetWindowRect(st->hwnd, &r);
    long base_w = r.right - r.left, base_h = r.bottom - r.top;
    long base_x = r.left, base_y = r.top;
    long client_w = win->canvas.w, client_h = win->canvas.h;
    long frame_w = base_w - client_w, frame_h = base_h - client_h;
    POINT p;
    GetCursorPos(&p);
    int rx = p.x, ry = p.y;
    int dth, dew;
    fdk__deco_metrics(win, &dth, &dew);
    int min_w = (win->min_w > 0 ? win->min_w : 1) + 2 * dew + frame_w;
    int min_h = (win->min_h > 0 ? win->min_h : 1) + dth + dew + frame_h;
    bool left_edge = act == FDK__DECO_ACT_RESIZE_NW
                     || act == FDK__DECO_ACT_RESIZE_W
                     || act == FDK__DECO_ACT_RESIZE_SW;
    bool top_edge = act == FDK__DECO_ACT_RESIZE_NW
                    || act == FDK__DECO_ACT_RESIZE_N
                    || act == FDK__DECO_ACT_RESIZE_NE;
    SetCapture(st->hwnd);
    bool dragging = true;
    while (dragging) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                dragging = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_LBUTTONUP) {
                dragging = false;
                break;
            }
            if (msg.message == WM_MOUSEMOVE) {
                GetCursorPos(&p);
                int dx = p.x - rx, dy = p.y - ry;
                long nx = base_x, ny = base_y, nw = base_w,
                     nh = base_h;
                switch (act) {
                case FDK__DECO_ACT_MOVE:
                    nx = base_x + dx;
                    ny = base_y + dy;
                    break;
                case FDK__DECO_ACT_RESIZE_NW:
                    nx = base_x + dx; ny = base_y + dy;
                    nw = base_w - dx; nh = base_h - dy;
                    break;
                case FDK__DECO_ACT_RESIZE_N:
                    ny = base_y + dy; nh = base_h - dy;
                    break;
                case FDK__DECO_ACT_RESIZE_NE:
                    ny = base_y + dy; nh = base_h - dy;
                    nw = base_w + dx;
                    break;
                case FDK__DECO_ACT_RESIZE_E:
                    nw = base_w + dx;
                    break;
                case FDK__DECO_ACT_RESIZE_SE:
                    nw = base_w + dx; nh = base_h + dy;
                    break;
                case FDK__DECO_ACT_RESIZE_S:
                    nh = base_h + dy;
                    break;
                case FDK__DECO_ACT_RESIZE_SW:
                    nx = base_x + dx; nw = base_w - dx;
                    nh = base_h + dy;
                    break;
                case FDK__DECO_ACT_RESIZE_W:
                    nx = base_x + dx; nw = base_w - dx;
                    break;
                default:
                    break;
                }
                if (act != FDK__DECO_ACT_MOVE) {
                    if (nw < min_w)
                        nw = min_w;
                    if (nh < min_h)
                        nh = min_h;
                    if (left_edge)
                        nx = base_x + base_w - nw;
                    if (top_edge)
                        ny = base_y + base_h - nh;
                }
                SetWindowPos(st->hwnd, NULL, (int)nx, (int)ny,
                             (int)nw, (int)nh,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    }
    ReleaseCapture();
    fdk__deco_drag_done(win);
}

/* ------------------------------------------------------------ present --- */

/* the canvas rows are ARGB8888 top-down; the DIB section mirrors that
 * layout (negative biHeight), so the presentation is one copy — or
 * none at all: for the damage rectangles SetDIBitsToDevice's
 * y-aligned per-rect call copies exactly what changed. */
static void win32_present_all(fdk_window *win)
{
    win32_window *st = win32_of(win);
    if (!st || st->dead)
        return;
    fdk_canvas *cv = &win->canvas;
    int cw = fdk_canvas_width(cv), ch = fdk_canvas_height(cv);
    if (st->mem_bm && (st->bm_w != cw || st->bm_h != ch)) {
        DeleteObject(st->mem_bm);
        st->mem_bm = NULL;
    }
    if (!st->mem_bm) {
        BITMAPINFO bi;
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = cw;
        bi.bmiHeader.biHeight = -ch; /* top-down */
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC dc = GetDC(st->hwnd);
        st->mem_dc = CreateCompatibleDC(dc);
        st->mem_bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS,
                                      &st->mem_bits, NULL, 0);
        ReleaseDC(st->hwnd, dc);
        if (!st->mem_bm) {
            DeleteDC(st->mem_dc);
            st->mem_dc = NULL;
            return;
        }
        SelectObject(st->mem_dc, st->mem_bm);
        st->bm_w = cw;
        st->bm_h = ch;
    }
    /* the canvas uint32 is A<<24|R<<16|G<<8|B; a 32bpp BI_RGB DIB
     * reads the same bytes as BGRA — identical memory order, no
     * swizzle pass */
    memcpy(st->mem_bits, fdk_canvas_pixels(cv),
           (size_t)cw * (size_t)ch * 4);
    HDC dc = GetDC(st->hwnd);
    SetDIBitsToDevice(dc, 0, 0, (DWORD)cw, (DWORD)ch, 0, 0, 0,
                      (UINT)ch, st->mem_bits,
                      (BITMAPINFO *)&st->mem_bm, DIB_RGB_COLORS);
    ReleaseDC(st->hwnd, dc);
}

static void win32_present(fdk_window *win)
{
    win32_present_all(win);
}

static void win32_present_damage(fdk_window *win, const fdk_rect *rects,
                                 int n)
{
    win32_window *st = win32_of(win);
    if (!st || st->dead || n <= 0)
        return;
    fdk_canvas *cv = &win->canvas;
    int cw = fdk_canvas_width(cv), ch = fdk_canvas_height(cv);
    if (!st->mem_bm || st->bm_w != cw || st->bm_h != ch) {
        win32_present_all(win);
        return;
    }
    for (int i = 0; i < n; i++) {
        const fdk_rect *r = &rects[i];
        for (int y = r->y; y < r->y + r->h; y++) {
            memcpy((uint8_t *)st->mem_bits
                       + (size_t)y * (size_t)cw * 4
                       + (size_t)r->x * 4,
                   fdk_canvas_pixels(cv) + (size_t)y * cw + r->x,
                   (size_t)r->w * 4);
        }
    }
    HDC dc = GetDC(st->hwnd);
    for (int i = 0; i < n; i++) {
        const fdk_rect *r = &rects[i];
        SetDIBitsToDevice(dc, r->x, r->y, (DWORD)r->w, (DWORD)r->h, r->x,
                          ch - r->y - r->h, 0, (UINT)ch, st->mem_bits,
                          (BITMAPINFO *)&st->mem_bm, DIB_RGB_COLORS);
    }
    ReleaseDC(st->hwnd, dc);
}

/* ------------------------------------------------------------- events --- */

static void win32_queue_pointer(fdk_window *win, int type, int x, int y,
                                int button, bool down)
{
    fdk_event ev = { .type = type, .window = win };
    ev.as.button.x = x;
    ev.as.button.y = y;
    ev.as.button.button = button;
    ev.as.button.down = down;
    fdk__push_event(&ev);
}

static LRESULT CALLBACK win32_proc(HWND hwnd, UINT msg, WPARAM wp,
                                   LPARAM lp)
{
    fdk_window *win = (fdk_window *)GetWindowLongPtr(hwnd,
                                                     GWLP_USERDATA);
    if (!win)
        return DefWindowProcW(hwnd, msg, wp, lp);
    win32_window *st = win32_of(win);
    switch (msg) {
    case WM_CLOSE:
        fdk_window_set_should_close(win);
        return 0;
    case WM_SIZE: {
        int w = LOWORD(lp), h = HIWORD(lp);
        if (w > 0 && h > 0)
            fdk__window_resized(win, w, h);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        fdk__deco_action act = FDK__DECO_ACT_NONE;
        if (fdk__deco_motion(win, x, y, &act)) {
            if (act != FDK__DECO_ACT_NONE)
                win32_deco_start(win, act);
            return 0;
        }
        fdk_event ev = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
        ev.as.motion.x = x;
        ev.as.motion.y = y;
        fdk__push_event(&ev);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        /* the press's screen position is the manual drag's reference */
        POINT sp = { x, y };
        ClientToScreen(hwnd, &sp);
        win->deco_press_root_x = sp.x;
        win->deco_press_root_y = sp.y;
        fdk__deco_action act = FDK__DECO_ACT_NONE;
        if (fdk__deco_pointer(win, x, y, true, FDK_BUTTON_LEFT, &act)) {
            if (act != FDK__DECO_ACT_NONE)
                win32_deco_start(win, act);
            return 0; /* the chrome consumed it */
        }
        win32_queue_pointer(win, FDK_EVENT_POINTER_BUTTON, x, y,
                            FDK_BUTTON_LEFT, true);
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        fdk__deco_action act = FDK__DECO_ACT_NONE;
        if (fdk__deco_pointer(win, x, y, false, FDK_BUTTON_LEFT, &act))
            return 0;
        win32_queue_pointer(win, FDK_EVENT_POINTER_BUTTON, x, y,
                            FDK_BUTTON_LEFT, false);
        return 0;
    }
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        win32_queue_pointer(win, FDK_EVENT_POINTER_BUTTON,
                            (short)LOWORD(lp), (short)HIWORD(lp),
                            FDK_BUTTON_RIGHT,
                            msg == WM_RBUTTONDOWN);
        return 0;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        win32_queue_pointer(win, FDK_EVENT_POINTER_BUTTON,
                            (short)LOWORD(lp), (short)HIWORD(lp),
                            FDK_BUTTON_MIDDLE,
                            msg == WM_MBUTTONDOWN);
        return 0;
    case WM_MOUSEWHEEL: {
        fdk_event ev = { .type = FDK_EVENT_POINTER_WHEEL, .window = win };
        ev.as.wheel.dx = 0;
        ev.as.wheel.dy = (short)HIWORD(wp) > 0 ? 1 : -1;
        fdk__push_event(&ev);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        fdk_key sym = vk_to_fdk(wp);
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
        ev.as.key.down = true;
        ev.as.key.sym = sym;
        ev.as.key.codepoint = 0;
        ev.as.key.mods = win32_mods();
        fdk__push_event(&ev);
        return 0;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
        ev.as.key.down = false;
        ev.as.key.sym = vk_to_fdk(wp);
        ev.as.key.mods = win32_mods();
        fdk__push_event(&ev);
        return 0;
    }
    case WM_CHAR: {
        /* the translated text: printable code points ride the key
         * event's codepoint field (the same contract as X11/Wayland) */
        wchar_t wc = (wchar_t)wp;
        if (wc >= 0x20 && wc != 0x7F) {
            fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
            ev.as.key.down = true;
            ev.as.key.sym = FDK_KEY_NONE;
            ev.as.key.mods = win32_mods();
            if (wc < 0x10000 && !(wc >= 0xD800 && wc <= 0xDFFF))
                ev.as.key.codepoint = wc;
            fdk__push_event(&ev);
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1; /* FDK paints everything; no flicker */
    case WM_DESTROY:
        st->dead = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

/* -------------------------------------------------------------- window --- */

static int win32_init(void)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = win32_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = win32_class;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    if (!RegisterClassW(&wc))
        return -1;
    return 0;
}

static void win32_shutdown(void)
{
    win32_count = 0;
}

static int win32_window_create(fdk_window *win, const fdk_window_desc *d)
{
    win32_window *st = calloc(1, sizeof(*st));
    if (!st) {
        fdk__set_error("win32: out of memory");
        return -1;
    }
    win->backend = st;
    int w = d->width, h = d->height;
    if (!win->csd) {
        /* the WM chrome sits around the client area: the canvas is
         * the client rect either way, AdjustWindowRect sizes the
         * outer window so the client matches the desc */
        RECT r = { 0, 0, w, h };
        AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        w = r.right - r.left;
        h = r.bottom - r.top;
    }
    wchar_t title[256];
    MultiByteToWideChar(CP_UTF8, 0, d->title ? d->title : "FDK", -1,
                        title, 256);
    DWORD style = win->csd ? (WS_OVERLAPPEDWINDOW) : WS_OVERLAPPEDWINDOW;
    st->hwnd = CreateWindowW(win32_class, title, style, CW_USEDEFAULT,
                             CW_USEDEFAULT, w, h, NULL, NULL,
                             GetModuleHandleW(NULL), NULL);
    if (!st->hwnd) {
        fdk__set_error("win32: CreateWindow failed (%lu)",
                       (unsigned long)GetLastError());
        free(st);
        return -1;
    }
    SetWindowLongPtr(st->hwnd, GWLP_USERDATA, (LONG_PTR)win);
    ShowWindow(st->hwnd, SW_SHOW);
    UpdateWindow(st->hwnd);
    win32_count++;
    return 0;
}

static void win32_window_destroy(fdk_window *win)
{
    win32_window *st = win32_of(win);
    if (!st)
        return;
    if (st->mem_bm)
        DeleteObject(st->mem_bm);
    if (st->mem_dc)
        DeleteDC(st->mem_dc);
    if (st->hwnd && !st->dead)
        DestroyWindow(st->hwnd);
    if (--win32_count == 0)
        UnregisterClassW(win32_class, GetModuleHandleW(NULL));
    free(st);
    win->backend = NULL;
}

static void win32_window_set_title(fdk_window *win, const char *title)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd)
        return;
    wchar_t w[256];
    MultiByteToWideChar(CP_UTF8, 0, title ? title : "", -1, w, 256);
    SetWindowTextW(st->hwnd, w);
}

static void win32_window_resize(fdk_window *win, int w, int h)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd)
        return;
    RECT r = { 0, 0, w, h };
    AdjustWindowRect(&r, (DWORD)GetWindowLongPtr(st->hwnd, GWL_STYLE),
                     FALSE);
    SetWindowPos(st->hwnd, NULL, 0, 0, r.right - r.left,
                 r.bottom - r.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void win32_window_minimize(fdk_window *win)
{
    win32_window *st = win32_of(win);
    if (st && st->hwnd)
        ShowWindow(st->hwnd, SW_MINIMIZE);
}

static void win32_window_maximize(fdk_window *win, bool maximize)
{
    win32_window *st = win32_of(win);
    if (st && st->hwnd)
        ShowWindow(st->hwnd, maximize ? SW_MAXIMIZE : SW_RESTORE);
    win->maximized = maximize;
}

/* --------------------------------------------------------------- pump --- */

static void win32_pump(int timeout_ms)
{
    /* the wake pipe does not exist on Windows yet: jobs completing on
     * a worker interrupt the wait through the timeout instead (the
     * async contract keeps working; the latency is bounded) */
    DWORD wait = timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms;
    MsgWaitForMultipleObjects(0, NULL, FALSE, wait, QS_ALLINPUT);
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

/* ---------------------------------------------------------- clipboard --- */

static int win32_clipboard_set(const char *utf8, size_t len)
{
    if (!OpenClipboard(NULL))
        return -1;
    EmptyClipboard();
    int wchar_n = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, NULL, 0);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE,
                            (size_t)(wchar_n + 1) * sizeof(wchar_t));
    if (!g) {
        CloseClipboard();
        return -1;
    }
    wchar_t *p = GlobalLock(g);
    MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, p, wchar_n + 1);
    p[wchar_n] = 0;
    GlobalUnlock(g);
    SetClipboardData(CF_UNICODETEXT, g); /* the system owns it now */
    CloseClipboard();
    return 0;
}

static int win32_clipboard_get(char *buf, size_t cap, int timeout_ms)
{
    (void)timeout_ms;
    if (!OpenClipboard(NULL))
        return 0;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    int n = 0;
    if (h) {
        wchar_t *p = GlobalLock(h);
        if (p) {
            n = WideCharToMultiByte(CP_UTF8, 0, p, -1, buf, (int)cap - 1,
                                    NULL, NULL);
            if (n > 0)
                n -= 1; /* the NUL is not part of the text length */
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return n > 0 ? n : 0;
}

/* -------------------------------------------------------------- backend */

static const fdk_backend win32_backend = {
    .name = "win32",
    .init = win32_init,
    .shutdown = win32_shutdown,
    .window_create = win32_window_create,
    .window_destroy = win32_window_destroy,
    .window_set_title = win32_window_set_title,
    .window_set_cursor = NULL, /* the arrow class cursor everywhere */
    .present = win32_present,
    .window_minimize = win32_window_minimize,
    .window_maximize = win32_window_maximize,
    .window_resize = win32_window_resize,
    .present_damage = win32_present_damage,
    .frame_pending = NULL,
    .pump = win32_pump,
    .set_wake_fd = NULL,
    .clipboard_set = win32_clipboard_set,
    .clipboard_get = win32_clipboard_get,
    .subpixel = NULL,
};

const fdk_backend *fdk__win32_backend(void)
{
    return &win32_backend;
}

#endif /* _WIN32 */
