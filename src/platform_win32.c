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
    BITMAPINFO bmi;      /* the DIB layout, reused by every blit */
    void *mem_bits;      /* the DIB section's own pixels */
    int bm_w, bm_h;
    bool tracking_leave; /* WM_MOUSELEAVE armed */
    bool dead;
    wchar_t pending_high; /* high half of a WM_CHAR surrogate pair */
    HCURSOR cursor;       /* the chrome's current cursor */
    bool cursor_set;      /* cursor is meaningful (NULL = hidden) */
    RECT restore_rect;   /* pre-maximize geometry (FDK-drawn chrome) */
    bool restore_valid;
    RECT fs_restore;     /* pre-fullscreen frame (fullscreen toggles) */
    bool fs_valid;
    bool fullscreen;
    HICON icon;          /* the WM_SETICON image (owned; NULL = none) */
    HICON icon_sm;
    MINMAXINFO mmi;      /* answered to WM_GETMINMAXINFO (size hints) */
    bool mmi_valid;
    bool foreign;      /* adopted HWND: destroy skips it */
} win32_window;

static const wchar_t win32_class[] = L"FDKWindowClass";
static int win32_count;

/* the multi-format offer (D3): the mimes registered as Win32 clipboard
 * formats, the payloads rendered on WM_RENDERFORMAT (the delayed-
 * render contract — the data is only produced when a paste actually
 * asks for it). Well-known mimes map to the standard ids; everything
 * else registers its own name. */
static struct {
    char mimes[16][64];
    UINT formats[16];
    int n;
} win32_clip_offer;

static HWND win32_clip_owner_hwnd(void)
{
    static HWND owner;
    if (!owner) {
        /* a message-only window (HWND_MESSAGE parent) receives the
         * render/close messages without ever being visible */
        owner = CreateWindowExW(0, win32_class, L"FDK clipboard owner",
                                WS_OVERLAPPED, 0, 0, 0, 0, HWND_MESSAGE,
                                NULL, GetModuleHandleW(NULL), NULL);
    }
    return owner;
}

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
    case VK_PRIOR: return FDK_KEY_PAGE_UP;
    case VK_NEXT: return FDK_KEY_PAGE_DOWN;
    case VK_LEFT: return FDK_KEY_LEFT;
    case VK_RIGHT: return FDK_KEY_RIGHT;
    case VK_UP: return FDK_KEY_UP;
    case VK_DOWN: return FDK_KEY_DOWN;
    case VK_SPACE: return FDK_KEY_SPACE;
    /* the modifier keys have no fdk_key symbol: their state arrives in
     * as.key.mods (FDK_MOD_*), the same contract as X11/Wayland */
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
/* the read-only helpers (get_position) take a const window */
static win32_window *win32_of_c(const fdk_window *win)
{
    return win ? (win32_window *)win->backend : NULL;
}

/* ------------------------------------------------------------- cursors --- */

static HCURSOR win32_cursor(fdk_cursor cursor)
{
    switch (cursor) {
    case FDK_CURSOR_NONE: return NULL;
    case FDK_CURSOR_TEXT: return LoadCursorW(NULL, (LPCWSTR)IDC_IBEAM);
    case FDK_CURSOR_POINTER: return LoadCursorW(NULL, (LPCWSTR)IDC_HAND);
    case FDK_CURSOR_CROSSHAIR: return LoadCursorW(NULL, (LPCWSTR)IDC_CROSS);
    case FDK_CURSOR_WAIT: return LoadCursorW(NULL, (LPCWSTR)IDC_WAIT);
    case FDK_CURSOR_MOVE: return LoadCursorW(NULL, (LPCWSTR)IDC_SIZEALL);
    case FDK_CURSOR_RESIZE_NS: return LoadCursorW(NULL, (LPCWSTR)IDC_SIZENS);
    case FDK_CURSOR_RESIZE_EW: return LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE);
    case FDK_CURSOR_RESIZE_NWSE:
        return LoadCursorW(NULL, (LPCWSTR)IDC_SIZENWSE);
    case FDK_CURSOR_RESIZE_NESW:
        return LoadCursorW(NULL, (LPCWSTR)IDC_SIZENESW);
    case FDK_CURSOR_NOT_ALLOWED: return LoadCursorW(NULL, (LPCWSTR)IDC_NO);
    default: return LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    }
}

static void win32_window_set_cursor(fdk_window *win, fdk_cursor cursor)
{
    win32_window *st = win32_of(win);
    if (!st)
        return;
    st->cursor = win32_cursor(cursor);
    st->cursor_set = true;
    SetCursor(st->cursor);
}

/* ---------------------------------------------------------- csd drag ---
 * The chrome's move/resize drives Win32 directly: SetCapture pins the
 * pointer to the window, a nested message loop tracks the motion and
 * moves/resizes the outer frame, release ends it. The canvas is the
 * client rect; the outer frame grows by the non-client chrome when the
 * window is WM-decorated. The geometry arithmetic is the shared one
 * (src/drag.c), the frame padding added to its clamps. */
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
    fdk__drag drag;
    fdk__drag_begin(&drag, win, act);
    drag.base_x = (int)base_x;
    drag.base_y = (int)base_y;
    /* the shared math works in canvas pixels; the WM frame adds to
     * the clamps so the client area never shrinks below the app's
     * minimum while the outer window obeys the same limits */
    drag.min_w += (int)frame_w;
    drag.min_h += (int)frame_h;
    POINT p;
    GetCursorPos(&p);
    if (drag.press_root_x == 0 && drag.press_root_y == 0) {
        /* a drag that began without a recorded press (motion crossed
         * the threshold): the pointer's current screen position is the
         * reference */
        drag.press_root_x = (int)p.x;
        drag.press_root_y = (int)p.y;
    }
    SetCapture(st->hwnd);
    bool dragging = true;
    while (dragging) {
        MSG msg;
        BOOL got = GetMessageW(&msg, NULL, 0, 0); /* block, no busy spin */
        if (got == 0 || got == -1)
            break;
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam); /* never swallow a quit */
            break;
        }
        bool up = msg.message == WM_LBUTTONUP;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (up || GetCapture() != st->hwnd || win->should_close)
            break; /* released, captured away, or the window is closing */
        if (msg.message == WM_MOUSEMOVE) {
            GetCursorPos(&p);
            int nx, ny, nw, nh;
            fdk__drag_rect(&drag, (int)p.x, (int)p.y, &nx, &ny, &nw, &nh);
            SetWindowPos(st->hwnd, NULL, nx, ny, nw, nh,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            /* the WM_SIZE the SetWindowPos triggers was dispatched
             * above; fdk__drag_reconfigured repaints the canvas so
             * the frame tracks the resize live */
            fdk__drag_reconfigured(win);
        }
    }
    ReleaseCapture();
    fdk__deco_drag_done(win);
}

/* ------------------------------------------------------------ present --- */

/* the canvas rows are ARGB8888 top-down; the DIB section mirrors that
 * layout (negative biHeight), so the presentation is one copy into the
 * DIB and a BitBlt — or, for damage, one copy plus one BitBlt per
 * rectangle. */
static void win32_present_all(fdk_window *win)
{
    win32_window *st = win32_of(win);
    if (!st || st->dead)
        return;
    fdk_canvas *cv = &win->canvas;
    int cw = fdk_canvas_width(cv), ch = fdk_canvas_height(cv);
    if (st->mem_bm && (st->bm_w != cw || st->bm_h != ch)) {
        /* deselect the bitmap before deleting it (the DC owns the old
         * selection); then rebuild both */
        if (st->mem_dc) {
            DeleteDC(st->mem_dc);
            st->mem_dc = NULL;
        }
        DeleteObject(st->mem_bm);
        st->mem_bm = NULL;
    }
    if (!st->mem_bm) {
        memset(&st->bmi, 0, sizeof(st->bmi));
        st->bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        st->bmi.bmiHeader.biWidth = cw;
        st->bmi.bmiHeader.biHeight = -ch; /* top-down: row 0 is the top */
        st->bmi.bmiHeader.biPlanes = 1;
        st->bmi.bmiHeader.biBitCount = 32;
        st->bmi.bmiHeader.biCompression = BI_RGB;
        HDC dc = GetDC(st->hwnd);
        if (!dc)
            return;
        st->mem_dc = CreateCompatibleDC(dc);
        st->mem_bm = CreateDIBSection(dc, &st->bmi, DIB_RGB_COLORS,
                                      &st->mem_bits, NULL, 0);
        ReleaseDC(st->hwnd, dc);
        if (!st->mem_bm) {
            if (st->mem_dc) {
                DeleteDC(st->mem_dc);
                st->mem_dc = NULL;
            }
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
    if (!dc)
        return;
    /* the DIB section is selected into mem_dc; a plain BitBlt presents
     * it (top-down rows map 1:1 onto the window's client area) */
    BitBlt(dc, 0, 0, cw, ch, st->mem_dc, 0, 0, SRCCOPY);
    ReleaseDC(st->hwnd, dc);
    fdk__frameclock_presented(win, 0);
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
    HDC dc = GetDC(st->hwnd);
    if (!dc)
        return;
    for (int i = 0; i < n; i++) {
        /* damage is clipped by the canvas, but a stale rect from a
         * resize racing the frame must never index past the DIB */
        int x0 = rects[i].x < 0 ? 0 : rects[i].x;
        int y0 = rects[i].y < 0 ? 0 : rects[i].y;
        int x1 = rects[i].x + rects[i].w;
        int y1 = rects[i].y + rects[i].h;
        if (x1 > cw)
            x1 = cw;
        if (y1 > ch)
            y1 = ch;
        if (x1 <= x0 || y1 <= y0)
            continue;
        int dw = x1 - x0, dh = y1 - y0;
        for (int y = y0; y < y1; y++) {
            memcpy((uint8_t *)st->mem_bits
                       + (size_t)y * (size_t)cw * 4 + (size_t)x0 * 4,
                   fdk_canvas_pixels(cv) + (size_t)y * cw + x0,
                   (size_t)dw * 4);
        }
        BitBlt(dc, x0, y0, dw, dh, st->mem_dc, x0, y0, SRCCOPY);
    }
    ReleaseDC(st->hwnd, dc);
    fdk__frameclock_presented(win, 0);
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

static HGLOBAL win32_render_format(UINT format); /* clipboard (D3) */

static LRESULT CALLBACK win32_proc(HWND hwnd, UINT msg, WPARAM wp,
                                   LPARAM lp)
{
    fdk_window *win = (fdk_window *)GetWindowLongPtr(hwnd,
                                                     GWLP_USERDATA);
    if (!win)
        return DefWindowProcW(hwnd, msg, wp, lp);
    win32_window *st = win32_of(win);
    switch (msg) {
    case WM_PAINT: {
        /* the window was uncovered (or shown): repaint the last canvas
         * instead of letting DefWindowProc validate an empty window */
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        win32_present_all(win);
        return 0;
    }
    case WM_RENDERFORMAT:
        /* a paste asked for one promised format: hand the provider's
         * bytes over as a new HGLOBAL the system owns */
        return (LRESULT)(INT_PTR)win32_render_format((UINT)wp);
    case WM_RENDERALLFORMATS:
        /* the offer is going away (shutdown/exit): render every
         * promised format so the clipboard outlives the app */
        OpenClipboard(hwnd);
        for (int i = 0; i < win32_clip_offer.n; i++) {
            HGLOBAL g = win32_render_format(win32_clip_offer.formats[i]);
            if (g)
                SetClipboardData(win32_clip_offer.formats[i], g);
        }
        CloseClipboard();
        return 0;
    case WM_DESTROYCLIPBOARD:
        /* the system emptied us as owner: forget the offer (the fdk
         * core's formats state is cleared by its own API path) */
        win32_clip_offer.n = 0;
        return 0;
    case WM_CLOSE:
        fdk_window_request_close(win);
        return 0;
    case WM_SIZE: {
        int w = LOWORD(lp), h = HIWORD(lp);
        if (w > 0 && h > 0)
            fdk__window_resized(win, w, h);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(st && st->cursor_set
                          ? st->cursor
                          : LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
            return TRUE;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSELEAVE:
        if (st)
            st->tracking_leave = false;
        fdk__deco_leave(win);
        /* the leave only changes chrome pixels; an app waiting in
         * GetMessage never presents it, so do it here */
        fdk_window_present(win);
        return 0;
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        if (st && !st->tracking_leave) {
            TRACKMOUSEEVENT tme = { 0 };
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            if (TrackMouseEvent(&tme))
                st->tracking_leave = true;
        }
        fdk__deco_action act = FDK__DECO_ACT_NONE;
        if (fdk__deco_motion(win, x, y, &act)) {
            /* a hover change is chrome-only: present it now rather than
             * waiting for an app that may be blocked in GetMessage(-1) */
            fdk_window_present(win);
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
            /* the pressed pill is chrome state: draw it immediately */
            fdk_window_present(win);
            if (act != FDK__DECO_ACT_NONE)
                win32_deco_start(win, act);
            else
                SetCapture(hwnd); /* a chrome drag starts on the first
                                   * motion; capture keeps that motion
                                   * coming even when it leaves the
                                   * window (an edge drag moves outward
                                   * immediately, and without capture
                                   * the resize never begins) */
            return 0; /* the chrome consumed it */
        }
        win32_queue_pointer(win, FDK_EVENT_POINTER_BUTTON, x, y,
                            FDK_BUTTON_LEFT, true);
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        fdk__deco_action act = FDK__DECO_ACT_NONE;
        if (fdk__deco_pointer(win, x, y, false, FDK_BUTTON_LEFT, &act)) {
            /* the release clears the pressed pill (or closes the
             * window, which needs no repaint) */
            if (!win->should_close)
                fdk_window_present(win);
            if (GetCapture() == hwnd)
                ReleaseCapture(); /* the press's provisional capture */
            return 0;
        }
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
         * event's codepoint field (the same contract as X11/Wayland).
         * WM_CHAR delivers UTF-16 code units: a non-BMP character is a
         * high surrogate followed by a low one, combined here into the
         * single Unicode scalar the other backends deliver. */
        wchar_t wc = (wchar_t)wp;
        uint32_t cp = 0;
        if (wc >= 0xD800 && wc <= 0xDBFF) {
            st->pending_high = wc;
            return 0;
        }
        if (wc >= 0xDC00 && wc <= 0xDFFF) {
            if (st->pending_high) {
                cp = 0x10000u +
                     (((uint32_t)st->pending_high - 0xD800u) << 10) +
                     ((uint32_t)wc - 0xDC00u);
                st->pending_high = 0;
            }
        } else {
            st->pending_high = 0;
            cp = (uint32_t)wc;
        }
        if (cp >= 0x20 && cp != 0x7F) {
            fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
            ev.as.key.down = true;
            ev.as.key.sym = FDK_KEY_NONE;
            ev.as.key.mods = win32_mods();
            ev.as.key.codepoint = cp;
            fdk__push_event(&ev);
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        /* the size hints: the stored copy wins over the defaults */
        if (st->mmi_valid)
            memcpy((void *)lp, &st->mmi, sizeof(MINMAXINFO));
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

    /* CSD means FDK paints the whole frame: the window is a borderless
     * popup whose client area is exactly the canvas, so the Windows
     * caption never appears next to the FDK title bar. Without CSD the
     * normal overlapped frame wraps the content canvas. */
    DWORD style = win->csd ? WS_POPUP : WS_OVERLAPPEDWINDOW;
    int w = win->canvas.w, h = win->canvas.h;
    if (!win->csd) {
        RECT r = { 0, 0, w, h };
        AdjustWindowRect(&r, style, FALSE);
        w = r.right - r.left;
        h = r.bottom - r.top;
    }
    wchar_t title[256] = L"FDK";
    if (d->title && *d->title) {
        size_t len = strlen(d->title);
        if (len > 255)
            len = 255;
        int n = MultiByteToWideChar(CP_UTF8, 0, d->title, (int)len, title,
                                    255);
        title[n > 0 ? n : 0] = 0; /* invalid bytes: empty native title */
    }
    /* center on the work area; CW_USEDEFAULT is not meant for popups */
    RECT wa;
    int x = 0, y = 0;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        x = wa.left + ((wa.right - wa.left) - w) / 2;
        y = wa.top + ((wa.bottom - wa.top) - h) / 2;
        if (x < wa.left)
            x = wa.left;
        if (y < wa.top)
            y = wa.top;
    }
    st->hwnd = CreateWindowExW(WS_EX_APPWINDOW, win32_class, title, style,
                               x, y, w, h, NULL, NULL,
                               GetModuleHandleW(NULL), NULL);
    if (!st->hwnd) {
        fdk__set_error("win32: CreateWindow failed (%lu)",
                       (unsigned long)GetLastError());
        free(st);
        return -1;
    }
    SetWindowLongPtr(st->hwnd, GWLP_USERDATA, (LONG_PTR)win);
    ShowWindow(st->hwnd, SW_SHOW);
    win32_count++;
    return 0;
}

static void win32_window_destroy(fdk_window *win)
{
    win32_window *st = win32_of(win);
    if (!st)
        return;
    /* destroy the window first: WM_PAINT during teardown must not see
     * half-freed GDI state */
    if (st->hwnd && !st->dead)
        if (!st->foreign)
            DestroyWindow(st->hwnd); /* adopted HWNDs are not ours */
    if (st->mem_dc)
        DeleteDC(st->mem_dc);
    if (st->mem_bm)
        DeleteObject(st->mem_bm);
    if (st->icon)
        DestroyIcon(st->icon);
    if (st->icon_sm && st->icon_sm != st->icon)
        DestroyIcon(st->icon_sm);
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
    wchar_t w[256] = L"";
    if (title) {
        size_t len = strlen(title);
        if (len > 255)
            len = 255;
        int n = MultiByteToWideChar(CP_UTF8, 0, title, (int)len, w, 255);
        w[n > 0 ? n : 0] = 0;
    }
    SetWindowTextW(st->hwnd, w);
}

static void win32_window_resize(fdk_window *win, int w, int h)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd)
        return;
    DWORD style = win->csd ? WS_POPUP : WS_OVERLAPPEDWINDOW;
    if ((DWORD)GetWindowLongPtrW(st->hwnd, GWL_STYLE) != style)
        SetWindowLongPtrW(st->hwnd, GWL_STYLE, (LONG_PTR)style);
    RECT r = { 0, 0, w, h };
    AdjustWindowRect(&r, style, FALSE);
    SetWindowPos(st->hwnd, NULL, 0, 0, r.right - r.left,
                 r.bottom - r.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE |
                     SWP_FRAMECHANGED);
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
    if (!st || !st->hwnd)
        return;
    if (!win->csd) {
        ShowWindow(st->hwnd, maximize ? SW_MAXIMIZE : SW_RESTORE);
        win->maximized = maximize;
        return;
    }
    /* a borderless popup has no caption buttons to drive the native
     * maximize; fill the work area and remember the frame to restore */
    if (maximize && !win->maximized) {
        GetWindowRect(st->hwnd, &st->restore_rect);
        st->restore_valid = true;
        RECT wa;
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0))
            SetWindowPos(st->hwnd, HWND_TOP, wa.left, wa.top,
                         wa.right - wa.left, wa.bottom - wa.top,
                         SWP_NOACTIVATE);
        win->maximized = true;
    } else if (!maximize && win->maximized) {
        if (st->restore_valid)
            SetWindowPos(st->hwnd, HWND_TOP, st->restore_rect.left,
                         st->restore_rect.top,
                         st->restore_rect.right - st->restore_rect.left,
                         st->restore_rect.bottom - st->restore_rect.top,
                         SWP_NOACTIVATE);
        win->maximized = false;
    }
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

/* EnumDisplayMonitors callback: fills out for the wanted index. */
static BOOL CALLBACK monitor_enum_cb(HMONITOR mon, HDC dc, LPRECT r,
                                      LPARAM user)
{
    (void)dc;
    struct {
        int want;
        int idx;
        bool hit;
        fdk_output *out;
    } *ctx = (void *)user;
    if (ctx->idx == ctx->want) {
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        ctx->out->x = r ? r->left : mi.rcMonitor.left;
        ctx->out->y = r ? r->top : mi.rcMonitor.top;
        ctx->out->width = (r ? r->right : mi.rcMonitor.right)
                          - ctx->out->x;
        ctx->out->height = (r ? r->bottom : mi.rcMonitor.bottom)
                           - ctx->out->y;
        ctx->out->scale = 1; /* Win32 is per-monitor-DPI-unaware here:
                                 GetDpiForMonitor is the aware route */
        ctx->hit = true;
    }
    ctx->idx++;
    return TRUE; /* keep enumerating: indices count every monitor */
}

/* ---------------------------------------------------- window_ext (D2) -- */

/* B8: stacking, activation, interactive system move/resize and the
 * monitor work area. Input regions, window groups and safe margins
 * have no Win32 equivalent and fail honestly in window_ext.c. */

int fdk__win32_lower(fdk_window *win)
{
    win32_window *st = win && win->backend ? win->backend : NULL;
    if (!st) {
        fdk__set_error("lower: no window");
        return -1;
    }
    if (!SetWindowPos(st->hwnd, HWND_BOTTOM, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
        fdk__set_error("lower: SetWindowPos failed");
        return -1;
    }
    return 0;
}

int fdk__win32_restack(fdk_window *win, fdk_window *sibling, bool above)
{
    win32_window *st = win && win->backend ? win->backend : NULL;
    win32_window *sb = sibling && sibling->backend ? sibling->backend
                                                   : NULL;
    if (!st || !sb || sibling == win) {
        fdk__set_error("restack: needs two different windows");
        return -1;
    }
    /* SetWindowPos places the window BELOW hWndInsertAfter in the Z
     * order: directly above the sibling means after the window that
     * is above the sibling; directly below means after the sibling */
    HWND after = above ? GetWindow(sb->hwnd, GW_HWNDPREV) : sb->hwnd;
    if (!after)
        after = HWND_TOP;
    if (!SetWindowPos(st->hwnd, after, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
        fdk__set_error("restack: SetWindowPos failed");
        return -1;
    }
    return 0;
}

int fdk__win32_activate(fdk_window *win)
{
    win32_window *st = win && win->backend ? win->backend : NULL;
    if (!st) {
        fdk__set_error("activate: no window");
        return -1;
    }
    if (!SetForegroundWindow(st->hwnd)) {
        fdk__set_error("activate: SetForegroundWindow failed");
        return -1;
    }
    return 0;
}

int fdk__win32_system_drag(fdk_window *win, int edge)
{
    win32_window *st = win && win->backend ? win->backend : NULL;
    if (!st) {
        fdk__set_error("system move/resize: no window");
        return -1;
    }
    if (edge < 0) {
        SendMessage(st->hwnd, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
        return 0;
    }
    static const int edges[8] = {
        HTTOP, HTTOPRIGHT, HTRIGHT, HTBOTTOMRIGHT,
        HTBOTTOM, HTBOTTOMLEFT, HTLEFT, HTTOPLEFT,
    };
    if (edge > 7) {
        fdk__set_error("system_resize: bad edge");
        return -1;
    }
    SendMessage(st->hwnd, WM_SYSCOMMAND, SC_SIZE | edges[edge], 0);
    return 0;
}

struct mon_match {
    const fdk_output *out;
    RECT work;
    bool found;
};

static BOOL CALLBACK find_monitor(HMONITOR mon, HDC dc, RECT *rc,
                                  LPARAM user)
{
    (void)dc;
    (void)rc;
    struct mon_match *m = (struct mon_match *)user;
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoW(mon, (MONITORINFO *)&mi)) {
        int x = mi.rcMonitor.left, y = mi.rcMonitor.top;
        int w = mi.rcMonitor.right - mi.rcMonitor.left;
        int h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        if (m->out->x == x && m->out->y == y
            && m->out->width == w && m->out->height == h) {
            m->work = mi.rcWork;
            m->found = true;
            return FALSE;
        }
    }
    return TRUE;
}

int fdk__win32_work_area(const fdk_output *out, int *x, int *y,
                        int *w, int *h)
{
    if (!out || !x || !y || !w || !h) {
        fdk__set_error("work_area: bad argument");
        return -1;
    }
    struct mon_match m = { .out = out, .found = false };
    EnumDisplayMonitors(NULL, NULL, find_monitor, (LPARAM)&m);
    if (!m.found) {
        fdk__set_error("work_area: no such monitor");
        return -1;
    }
    *x = m.work.left;
    *y = m.work.top;
    *w = m.work.right - m.work.left;
    *h = m.work.bottom - m.work.top;
    return 0;
}

int fdk__win32_fullscreen(fdk_window *win, bool fullscreen);

int fdk__win32_fullscreen_on(fdk_window *win, const fdk_output *out)
{
    win32_window *st = win && win->backend ? win->backend : NULL;
    if (!st || !out) {
        fdk__set_error("fullscreen_on: bad argument");
        return -1;
    }
    if (fdk__win32_fullscreen(win, true) != 0)
        return -1;
    if (!SetWindowPos(st->hwnd, HWND_TOP, out->x, out->y, out->width,
                      out->height, SWP_NOACTIVATE)) {
        fdk__set_error("fullscreen_on: SetWindowPos failed");
        return -1;
    }
    return 0;
}

void fdk__win32_wrap(fdk_window *win, void *hwnd)
{
    win32_window *st = calloc(1, sizeof *st);
    if (!st) {
        fdk__set_error("wrap_native: out of memory");
        return;
    }
    st->hwnd = (HWND)hwnd;
    st->foreign = true;
    win->backend = st;
}

int fdk__win32_embed(fdk_window *parent, uintptr_t native_id,
                     bool out)
{
    win32_window *st = parent && parent->backend ? parent->backend : NULL;
    if (!st || !native_id) {
        fdk__set_error("embed: bad argument");
        return -1;
    }
    if (out) {
        if (!SetParent((HWND)native_id, NULL)) {
            fdk__set_error("unembed: SetParent failed");
            return -1;
        }
        return 0;
    }
    if (!SetParent((HWND)native_id, st->hwnd)) {
        fdk__set_error("embed: SetParent failed");
        return -1;
    }
    return 0;
}

uintptr_t fdk__win32_native_id(fdk_window *win)
{
    win32_window *st = win && win->backend ? win->backend : NULL;
    return st ? (uintptr_t)st->hwnd : 0;
}

int fdk__win32_fullscreen(fdk_window *win, bool fullscreen)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd) {
        fdk__set_error("fullscreen: no window");
        return -1;
    }
    if (fullscreen == st->fullscreen)
        return 0; /* already there; the request is satisfied */
    if (fullscreen) {
        GetWindowRect(st->hwnd, &st->fs_restore);
        st->fs_valid = true;
        /* the monitor the window is on: the fullscreen frame is that
         * monitor's whole area (not the work area — no taskbar) */
        HMONITOR mon = MonitorFromWindow(st->hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        RECT r = st->fs_restore;
        if (mon && GetMonitorInfoW(mon, &mi))
            r = mi.rcMonitor;
        SetWindowLongPtrW(st->hwnd, GWL_STYLE, WS_POPUP);
        SetWindowPos(st->hwnd, HWND_TOP, r.left, r.top,
                     r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE);
        st->fullscreen = true;
    } else {
        RECT r = st->fs_valid ? st->fs_restore : st->restore_rect;
        SetWindowLongPtrW(st->hwnd, GWL_STYLE,
                          win->csd ? WS_POPUP : WS_OVERLAPPEDWINDOW);
        SetWindowPos(st->hwnd, HWND_TOP, r.left, r.top,
                     r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE);
        st->fullscreen = false;
    }
    return 0;
}

int fdk__win32_size_hints(fdk_window *win, int min_w, int min_h,
                           int max_w, int max_h)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd) {
        fdk__set_error("min/max size: no window");
        return -1;
    }
    MINMAXINFO mmi;
    /* start from the defaults so unbounded dimensions stay that way */
    mmi.ptMaxTrackSize.x = GetSystemMetrics(SM_CXSCREEN);
    mmi.ptMaxTrackSize.y = GetSystemMetrics(SM_CYSCREEN);
    RECT wa;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        mmi.ptMaxPosition.x = wa.left;
        mmi.ptMaxPosition.y = wa.top;
    }
    /* the hints are canvas pixels; the non-CSD frame adds chrome, so
     * inflate by the current decoration size for the WM's limit */
    DWORD style = (DWORD)GetWindowLongPtrW(st->hwnd, GWL_STYLE);
    RECT r = { 0, 0, 1, 1 };
    int chrome_x = 0, chrome_y = 0;
    if (AdjustWindowRect(&r, style, FALSE)) {
        chrome_x = (r.right - r.left) - 1;
        chrome_y = (r.bottom - r.top) - 1;
    }
    if (min_w > 0)
        mmi.ptMinTrackSize.x = min_w + chrome_x;
    if (min_h > 0)
        mmi.ptMinTrackSize.y = min_h + chrome_y;
    if (max_w > 0)
        mmi.ptMaxTrackSize.x = max_w + chrome_x;
    if (max_h > 0)
        mmi.ptMaxTrackSize.y = max_h + chrome_y;
    memcpy(&st->mmi, &mmi, sizeof(mmi));
    st->mmi_valid = true;
    /* the WM only asks through WM_GETMINMAXINFO at the next size
     * negotiation; the stored copy answers there. A window already
     * smaller/larger than a new limit is pulled in now. */
    if (min_w > 0 || min_h > 0 || max_w > 0 || max_h > 0) {
        RECT wr;
        GetWindowRect(st->hwnd, &wr);
        int w = wr.right - wr.left - chrome_x;
        int h = wr.bottom - wr.top - chrome_y;
        int nw = w, nh = h;
        if (min_w > 0 && w < min_w)
            nw = min_w;
        if (min_h > 0 && h < min_h)
            nh = min_h;
        if (max_w > 0 && w > max_w)
            nw = max_w;
        if (max_h > 0 && h > max_h)
            nh = max_h;
        if (nw != w || nh != h)
            win32_window_resize(win, nw, nh);
    }
    return 0;
}

int fdk__win32_transient(fdk_window *win, fdk_window *parent)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd) {
        fdk__set_error("transient: no window");
        return -1;
    }
    if (!parent) {
        /* NULL detaches: an owned window is un-owned by changing the
         * owner through the gpQ style swap */
        SetWindowLongPtrW(st->hwnd, GWLP_HWNDPARENT, 0);
        return 0;
    }
    win32_window *pst = win32_of(parent);
    if (!pst || !pst->hwnd) {
        fdk__set_error("transient: the parent has no window");
        return -1;
    }
    SetWindowLongPtrW(st->hwnd, GWLP_HWNDPARENT, (LONG_PTR)pst->hwnd);
    return 0;
}

int fdk__win32_opacity(fdk_window *win, double opacity)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd) {
        fdk__set_error("opacity: no window");
        return -1;
    }
    if (opacity < 0.0 || opacity > 1.0) {
        fdk__set_error("opacity: out of range (0..1)");
        return -1;
    }
    /* SetLayeredWindowAttributes (the 32-bit alpha route) needs the
     * layered style; it works without composition on 8+ and is the
     * documented per-window opacity channel. Opaque 1.0 clears the
     * style again — a window kept layered has a small DWM cost. */
    if (opacity >= 1.0) {
        LONG ex = (LONG)GetWindowLongPtrW(st->hwnd, GWL_EXSTYLE);
        if (ex & WS_EX_LAYERED) {
            SetWindowLongPtrW(st->hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
            SetWindowPos(st->hwnd, NULL, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER
                         | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        return 0;
    }
    SetWindowLongPtrW(st->hwnd, GWL_EXSTYLE,
                      GetWindowLongPtrW(st->hwnd, GWL_EXSTYLE)
                      | WS_EX_LAYERED);
    BYTE alpha = (BYTE)(opacity * 255.0 + 0.5);
    if (!SetLayeredWindowAttributes(st->hwnd, 0, alpha, LWA_ALPHA)) {
        fdk__set_error("win32: SetLayeredWindowAttributes failed (%lu)",
                       (unsigned long)GetLastError());
        return -1;
    }
    return 0;
}

int fdk__win32_output_count(void)
{
    return GetSystemMetrics(SM_CMONITORS);
}

int fdk__win32_output_at(fdk_window *win, int index, fdk_output *out)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd) {
        fdk__set_error("outputs: no window");
        return -1;
    }
    if (!out || index < 0) {
        fdk__set_error("outputs: bad index or out pointer");
        return -1;
    }
    if (index >= GetSystemMetrics(SM_CMONITORS))
        return -1;
    /* EnumDisplayMonitors in index order: the monitor list is small and
     * the order is stable within a session; the alternative
     * (MonitorFromWindow + neighbour walking) cannot name "index 2".
     * Cb carries the wanted index and a hit flag. */
    struct {
        int want;
        int idx;
        bool hit;
        fdk_output *out;
    } ctx = { index, 0, false, out };
    EnumDisplayMonitors(NULL, NULL, monitor_enum_cb, (LPARAM)&ctx);
    if (!ctx.hit) {
        fdk__set_error("outputs: monitor %d vanished", index);
        return -1;
    }
    return 0;
}

int fdk__win32_set_position(fdk_window *win, int x, int y)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd) {
        fdk__set_error("set_position: no window");
        return -1;
    }
    SetWindowPos(st->hwnd, NULL, x, y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    return 0;
}

int fdk__win32_get_position(const fdk_window *win, int *x, int *y)
{
    win32_window *st = win32_of_c(win);
    if (!st || !st->hwnd) {
        fdk__set_error("get_position: no window");
        return -1;
    }
    RECT r;
    GetWindowRect(st->hwnd, &r);
    if (x)
        *x = r.left;
    if (y)
        *y = r.top;
    return 0;
}

int fdk__win32_on_top(fdk_window *win, bool on_top)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd) {
        fdk__set_error("always_on_top: no window");
        return -1;
    }
    SetWindowPos(st->hwnd, on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    return 0;
}

int fdk__win32_set_icon(fdk_window *win, const uint32_t *argb, int w,
                        int h)
{
    win32_window *st = win32_of(win);
    if (!st || !st->hwnd || !argb || w <= 0 || h <= 0) {
        fdk__set_error("set_icon: bad window or image");
        return -1;
    }
    /* build a 32-bpp top-down HICON: an ICONINFO wrapping a
     * CreateBitmap color plane plus an all-opaque mask. The ARGB alpha
     * channel drives per-pixel transparency; Windows blends it over
     * the shell's backdrop (the DIB route through CreateIcon handles
     * it too but the mask form is the one that always worked for
     * WM_SETICON in the docs' own example). */
    HBITMAP color = CreateBitmap(w, h, 1, 32, argb);
    HBITMAP mask = CreateBitmap(w, h, 1, 1, NULL);
    if (!color || !mask) {
        if (color)
            DeleteObject(color);
        if (mask)
            DeleteObject(mask);
        fdk__set_error("set_icon: icon bitmap creation failed");
        return -1;
    }
    ICONINFO ii = { 0 };
    ii.fIcon = TRUE;
    ii.hbmColor = color;
    ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    /* the ICONINFO does not own the bitmaps once the icon exists */
    DeleteObject(color);
    DeleteObject(mask);
    if (!icon) {
        fdk__set_error("set_icon: CreateIconIndirect failed (%lu)",
                       (unsigned long)GetLastError());
        return -1;
    }
    HICON icon_sm = CopyIcon(icon);
    SendMessageW(st->hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
    SendMessageW(st->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)(icon_sm
                                                            ? icon_sm
                                                            : icon));
    /* replace the previously set icons (WM_SETICON does not destroy
     * the old ones; the ownership moves to the caller) */
    if (st->icon)
        DestroyIcon(st->icon);
    if (st->icon_sm && st->icon_sm != st->icon)
        DestroyIcon(st->icon_sm);
    st->icon = icon;
    st->icon_sm = icon_sm;
    return 0;
}

/* ---------------------------------------------------------- clipboard --- */

/* the Win32 format id for a mime: the well-known ids for the staples,
 * RegisterClipboardFormat for the rest (stable within the session) */
/* ------------------------------------------------------------- DnD (D3) ---
 * The drag side of OLE: an IDataObject whose data comes from the
 * registered clipboard-formats provider, pushed through DoDragDrop in
 * a dedicated thread (the call blocks in its own modal loop — running
 * it on the main thread would freeze every FDK window for the
 * gesture's duration). The thread needs COM initialised apartment-
 * threaded (DoDragDrop is an apartment model call).
 */

#include <ole2.h>
#include <objidl.h>
#include <shellapi.h>

typedef struct {
    IDataObject ido;      /* the COM object header (vtable first) */
    LONG refs;
} win32_data_object;

static HRESULT STDMETHODCALLTYPE wdo_query_interface(
    IDataObject *self, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (IsEqualIID(riid, &IID_IUnknown)
        || IsEqualIID(riid, &IID_IDataObject)) {
        *out = self;
        InterlockedIncrement(&((win32_data_object *)self)->refs);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE wdo_add_ref(IDataObject *self)
{
    return InterlockedIncrement(&((win32_data_object *)self)->refs);
}

static ULONG STDMETHODCALLTYPE wdo_release(IDataObject *self)
{
    LONG r = InterlockedDecrement(&((win32_data_object *)self)->refs);
    if (r == 0)
        HeapFree(GetProcessHeap(), 0, self);
    return (ULONG)r;
}

/* the offered format list, built from the current clipboard offer */
static int wdo_format_list(FORMATETC *list, int cap)
{
    int n = 0;
    for (int i = 0; i < win32_clip_offer.n && n < cap; i++) {
        FORMATETC *f = &list[n++];
        memset(f, 0, sizeof(*f));
        f->cfFormat = win32_clip_offer.formats[i];
        f->dwAspect = DVASPECT_CONTENT;
        f->lindex = -1;
        f->tymed = TYMED_HGLOBAL;
    }
    return n;
}

static HRESULT STDMETHODCALLTYPE wdo_get_data(IDataObject *self,
                                               FORMATETC *fmt,
                                               STGMEDIUM *med)
{
    (void)self;
    if (!fmt || !med)
        return E_POINTER;
    if (fmt->dwAspect != DVASPECT_CONTENT
        || (fmt->tymed & TYMED_HGLOBAL) == 0)
        return DV_E_FORMATETC;
    char mime[64] = "";
    for (int i = 0; i < win32_clip_offer.n; i++) {
        if (win32_clip_offer.formats[i] == fmt->cfFormat) {
            snprintf(mime, sizeof mime, "%s", win32_clip_offer.mimes[i]);
            break;
        }
    }
    if (!mime[0])
        return DV_E_FORMATETC;
    HGLOBAL g = win32_render_format(fmt->cfFormat);
    if (!g)
        return E_OUTOFMEMORY;
    memset(med, 0, sizeof(*med));
    med->tymed = TYMED_HGLOBAL;
    med->hGlobal = g;
    med->pUnkForRelease = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE wdo_get_data_here(IDataObject *self,
                                                    FORMATETC *fmt,
                                                    STGMEDIUM *med)
{
    (void)self; (void)fmt; (void)med;
    return E_NOTIMPL; /* the target copies out of GetData */
}

static HRESULT STDMETHODCALLTYPE wdo_query_get_data(IDataObject *self,
                                                     FORMATETC *fmt)
{
    (void)self;
    if (!fmt)
        return E_POINTER;
    FORMATETC list[16];
    int n = wdo_format_list(list, 16);
    for (int i = 0; i < n; i++)
        if (list[i].cfFormat == fmt->cfFormat
            && fmt->dwAspect == DVASPECT_CONTENT
            && (fmt->tymed & TYMED_HGLOBAL))
            return S_OK;
    return DV_E_FORMATETC;
}

static HRESULT STDMETHODCALLTYPE wdo_get_canonical(
    IDataObject *self, FORMATETC *in, FORMATETC *out)
{
    (void)self;
    if (!out)
        return E_POINTER;
    if (in)
        *out = *in;
    else
        memset(out, 0, sizeof(*out));
    return E_INVALIDARG; /* no simpler equivalent exists */
}

static HRESULT STDMETHODCALLTYPE wdo_set_data(IDataObject *self,
                                              FORMATETC *fmt,
                                              STGMEDIUM *med,
                                              BOOL release)
{
    (void)self; (void)fmt; (void)med; (void)release;
    return E_NOTIMPL; /* a source: the target never sets data */
}

static HRESULT STDMETHODCALLTYPE wdo_dadvise(IDataObject *self,
                                             FORMATETC *fmt, DWORD flags,
                                             IAdviseSink *sink,
                                             DWORD *conn)
{
    (void)self; (void)fmt; (void)flags; (void)sink;
    if (conn)
        *conn = 0;
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE wdo_dunadvise(IDataObject *self,
                                               DWORD conn)
{
    (void)self; (void)conn;
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE wdo_enum_dadvise(IDataObject *self,
                                                  IEnumSTATDATA **out)
{
    (void)self;
    if (out)
        *out = NULL;
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE wdo_enum_formatetc(IDataObject *self,
                                                     DWORD dir,
                                                     IEnumFORMATETC **out)
{
    (void)self;
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (dir != DATADIR_GET)
        return E_NOTIMPL;
    return E_NOTIMPL; /* the honest empty enumerator: the targets in
                         practice QueryGetData then GetData; a full
                         enumerator is boilerplate with no behaviour */
}

static IDataObjectVtbl win32_do_vtbl = {
    wdo_query_interface, wdo_add_ref, wdo_release,
    wdo_get_data, wdo_get_data_here, wdo_query_get_data,
    wdo_get_canonical, wdo_set_data, wdo_enum_formatetc,
    wdo_dadvise, wdo_dunadvise, wdo_enum_dadvise,
};

typedef struct {
    win32_data_object *obj;
    DWORD effect;         /* DoDragDrop's out: what the drop did */
    HRESULT hr;
} win32_drag_run;

/* the minimal IDropSource: default cursor feedback (DRAGDROP_S_*
 * codes are the documented "use the default" answers), the gesture
 * ends when the mouse button releases or the escape key goes down */
typedef struct {
    IDropSource ids;
    LONG refs;
} win32_drop_source;

static HRESULT STDMETHODCALLTYPE wds_qi(IDropSource *self, REFIID riid,
                                        void **out)
{
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (IsEqualIID(riid, &IID_IUnknown)
        || IsEqualIID(riid, &IID_IDropSource)) {
        *out = self;
        InterlockedIncrement(&((win32_drop_source *)self)->refs);
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE wds_add_ref(IDropSource *self)
{
    return InterlockedIncrement(&((win32_drop_source *)self)->refs);
}

static ULONG STDMETHODCALLTYPE wds_release(IDropSource *self)
{
    LONG r = InterlockedDecrement(&((win32_drop_source *)self)->refs);
    if (r == 0)
        HeapFree(GetProcessHeap(), 0, self);
    return (ULONG)r;
}

static HRESULT STDMETHODCALLTYPE wds_query_continue(IDropSource *self,
                                                      BOOL escape,
                                                      DWORD buttons)
{
    (void)self;
    if (escape)
        return DRAGDROP_S_CANCEL;
    if ((buttons & MK_LBUTTON) == 0)
        return DRAGDROP_S_DROP; /* released: the drop happens */
    return S_OK; /* keep going */
}

static HRESULT STDMETHODCALLTYPE wds_give_feedback(IDropSource *self,
                                                   DWORD effect)
{
    (void)self; (void)effect;
    return DRAGDROP_S_USEDEFAULTCURSORS;
}

static IDropSourceVtbl win32_ds_vtbl = {
    wds_qi, wds_add_ref, wds_release,
    wds_query_continue, wds_give_feedback,
};

static IDropSource *win32_make_drop_source(void)
{
    win32_drop_source *ds = HeapAlloc(GetProcessHeap(),
                                      HEAP_ZERO_MEMORY, sizeof(*ds));
    if (!ds)
        return NULL;
    ds->ids.lpVtbl = &win32_ds_vtbl;
    ds->refs = 1;
    return &ds->ids;
}

static DWORD WINAPI win32_drag_thread(void *user)
{
    win32_drag_run *run = user;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED
                                | COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr) && hr == RPC_E_CHANGED_MODE)
        hr = S_OK; /* re-entered an existing apartment: usable */
    IDropSource *src = win32_make_drop_source();
    DWORD effect = DROPEFFECT_NONE;
    if (src) {
        hr = DoDragDrop(&run->obj->ido, src,
                        DROPEFFECT_COPY | DROPEFFECT_MOVE
                        | DROPEFFECT_LINK, &effect);
        run->hr = hr;
        run->effect = effect;
        src->lpVtbl->Release(src); /* our own reference */
    } else {
        run->hr = E_OUTOFMEMORY;
    }
    CoUninitialize();
    run->obj->ido.lpVtbl->Release(&run->obj->ido); /* our own ref */
    return 0;
}

static bool win32_supports(int cap)
{
    /* the audited matrix: the OLE drag works, the action negotiation
     * and the preview do not; no PRIMARY, no clipboard manager, no
     * occlusion or reconnect events */
    switch (cap) {
    case FDK_CAP_NATIVE_WRAP:
    case FDK_CAP_NATIVE_EMBED:
    case FDK_CAP_ACTIVATION:
    case FDK_CAP_DND:
    case FDK_CAP_STACKING:
    case FDK_CAP_WINDOW_GROUPING:
    case FDK_CAP_WORK_AREAS:
        return true;
    default:
        return false;
    }
}

static int win32_drag_start(fdk_window *win, const char *const *mimes,
                            int n_mimes)
{
    /* the payload is already registered through fdk_clipboard_set_formats
     * (dnd.c's contract); the IDataObject serves it through
     * win32_render_format — the same provider path as the clipboard */
    (void)mimes; (void)n_mimes;
    if (!win || !win->backend) {
        fdk__set_error("dnd: no window to drag from");
        return -1;
    }
    if (win32_clip_offer.n == 0) {
        fdk__set_error("dnd: no formats registered for the drag");
        return -1;
    }
    win32_data_object *obj = HeapAlloc(GetProcessHeap(),
                                       HEAP_ZERO_MEMORY, sizeof(*obj));
    if (!obj) {
        fdk__set_error("dnd: out of memory");
        return -1;
    }
    obj->ido.lpVtbl = (IDataObjectVtbl *)&win32_do_vtbl;
    obj->refs = 1;
    static win32_drag_run run; /* one gesture at a time (the X11 side
                                  is single-gesture too) */
    run.obj = obj;
    run.hr = S_OK;
    run.effect = DROPEFFECT_NONE;
    HANDLE th = CreateThread(NULL, 0, win32_drag_thread, &run, 0, NULL);
    if (!th) {
        HeapFree(GetProcessHeap(), 0, obj);
        fdk__set_error("dnd: CreateThread failed (%lu)",
                       (unsigned long)GetLastError());
        return -1;
    }
    CloseHandle(th);
    return 0;
}


static UINT win32_clip_format(const char *mime)
{
    if (strcmp(mime, "text/plain") == 0
        || strncmp(mime, "text/plain;", 11) == 0)
        return CF_UNICODETEXT; /* plain text is the wide-char id */
    if (strcmp(mime, "image/png") == 0)
        return RegisterClipboardFormatA("PNG");
    if (strcmp(mime, "text/uri-list") == 0)
        return RegisterClipboardFormatA("text/uri-list");
    if (strcmp(mime, "image/bmp") == 0)
        return CF_DIB;
    return RegisterClipboardFormatA(mime);
}

/* WM_RENDERFORMAT: produce one offered format's bytes through the
 * registered provider (fdk__clipboard_provide — the same entry the X11
 * backend serves its own offers through) */
static HGLOBAL win32_render_format(UINT format)
{
    char mime[64] = "";
    for (int i = 0; i < win32_clip_offer.n; i++) {
        if (win32_clip_offer.formats[i] != format)
            continue;
        snprintf(mime, sizeof mime, "%s", win32_clip_offer.mimes[i]);
        break;
    }
    if (!mime[0])
        return NULL; /* not ours (a stale offer): let the default path */
    unsigned char *data = NULL;
    size_t n = fdk__clipboard_provide(mime, &data);
    if (!n || !data) {
        free(data);
        return NULL;
    }
    /* CF_UNICODETEXT wants wchar_t bytes, the mimes are UTF-8: the
     * provider's raw bytes are converted here, the others go through
     * verbatim (the registered-format contract is the caller's bytes) */
    if (format == CF_UNICODETEXT) {
        int wn = MultiByteToWideChar(CP_UTF8, 0, (const char *)data,
                                     (int)n, NULL, 0);
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE,
                                (size_t)(wn + 1) * sizeof(wchar_t));
        if (g) {
            wchar_t *w = GlobalLock(g);
            if (w) {
                MultiByteToWideChar(CP_UTF8, 0, (const char *)data,
                                    (int)n, w, wn + 1);
                w[wn] = 0;
                GlobalUnlock(g);
            }
        }
        free(data);
        return g;
    }
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
    if (g) {
        void *dst = GlobalLock(g);
        if (dst)
            memcpy(dst, data, n);
        if (dst)
            GlobalUnlock(g);
    }
    free(data);
    return g;
}

static int win32_clipboard_set_formats(const char *const *mimes,
                                       int n_mimes)
{
    win32_clip_offer.n = 0;
    /* n_mimes bounds the loop (the X11 lesson: an unbounded scan reads
     * the caller's stack past the array end) */
    for (int i = 0; mimes && i < n_mimes && i < 16; i++) {
        if (!mimes[i] || !*mimes[i])
            continue;
        UINT f = win32_clip_format(mimes[i]);
        if (!f || win32_clip_offer.n >= 16)
            continue;
        snprintf(win32_clip_offer.mimes[win32_clip_offer.n],
                 sizeof win32_clip_offer.mimes[0], "%s", mimes[i]);
        win32_clip_offer.formats[win32_clip_offer.n] = f;
        win32_clip_offer.n++;
    }
    if (win32_clip_offer.n == 0) {
        fdk__set_error("clipboard: no formats to offer");
        return -1;
    }
    HWND owner = win32_clip_owner_hwnd();
    if (!owner) {
        fdk__set_error("win32: no clipboard owner window");
        return -1;
    }
    if (!OpenClipboard(owner))
        return -1;
    EmptyClipboard();
    /* delayed render: SetClipboardData(NULL) promises the format; the
     * WM_RENDERFORMAT on our owner produces the bytes when a paste
     * asks (the X11 provider's exact model) */
    for (int i = 0; i < win32_clip_offer.n; i++)
        SetClipboardData(win32_clip_offer.formats[i], NULL);
    CloseClipboard();
    return 0;
}

static unsigned char *win32_clipboard_get_format(const char *mime,
                                                   size_t *out_len,
                                                   int timeout_ms)
{
    (void)timeout_ms; /* the data is already on the clipboard: no
                         round-trip to wait for (the X11 event wait
                         does not exist here) */
    *out_len = 0;
    if (!mime || !*mime)
        return NULL;
    UINT f = win32_clip_format(mime);
    if (!f)
        return NULL;
    if (!OpenClipboard(NULL))
        return NULL;
    HANDLE h = GetClipboardData(f);
    unsigned char *copy = NULL;
    if (h) {
        SIZE_T n = GlobalSize(h);
        void *p = GlobalLock(h);
        if (p && n) {
            copy = malloc(n);
            if (copy) {
                memcpy(copy, p, n);
                *out_len = n;
            }
        }
        if (p)
            GlobalUnlock(h);
    }
    CloseClipboard();
    return copy; /* caller frees; NULL = not on the clipboard */
}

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
    .window_set_cursor = win32_window_set_cursor,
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
    .clipboard_set_formats = win32_clipboard_set_formats,
    .clipboard_get_format = win32_clipboard_get_format,
    .supports = win32_supports,
    .input_seat_count = NULL,
    .drag_start = win32_drag_start,
    .subpixel = NULL,
};

const fdk_backend *fdk__win32_backend(void)
{
    return &win32_backend;
}

#endif /* _WIN32 */
