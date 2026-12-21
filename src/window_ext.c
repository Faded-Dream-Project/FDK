/*
 * window_ext.c — D2's window-management API. The core side dispatches
 * to the active backend through fdk_backend hooks; the X11 side
 * (EWMH/ICCCM atoms, set below in this file) and the Wayland side
 * (xdg-shell states, wl_output) implement them. Wayland-only limits
 * — the compositor owns window placement and stacking — return -1
 * with fdk_last_error() saying so, never a pretend success.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the Wayland half (implemented in platform_wayland.c) */
#ifdef FDK_HAVE_WAYLAND
extern int fdk__wl_window_fullscreen(fdk_window *win, bool on);
extern int fdk__wl_window_min_size(fdk_window *win, int w, int h);
extern int fdk__wl_window_max_size(fdk_window *win, int w, int h);
extern int fdk__wl_window_transient(fdk_window *win, fdk_window *parent);
extern int fdk__wl_output_count(void);
extern int fdk__wl_output_at(int index, fdk_output *out);
extern const char *fdk__wl_backend_name(void);
extern int fdk__wl_window_set_icon(fdk_window *win, const uint32_t *argb,
                                    int w, int h);
#endif

/* the Win32 half (implemented in platform_win32.c; the same header is
 * included by the backend itself, which compiles under _WIN32) */
#ifdef _WIN32
extern int fdk__win32_fullscreen(fdk_window *win, bool fullscreen);
extern int fdk__win32_size_hints(fdk_window *win, int min_w, int min_h,
                                  int max_w, int max_h);
extern int fdk__win32_transient(fdk_window *win, fdk_window *parent);
extern int fdk__win32_opacity(fdk_window *win, double opacity);
extern int fdk__win32_output_count(void);
extern int fdk__win32_output_at(fdk_window *win, int index,
                                 fdk_output *out);
extern int fdk__win32_set_icon(fdk_window *win, const uint32_t *argb,
                                int w, int h);
extern int fdk__win32_set_position(fdk_window *win, int x, int y);
extern int fdk__win32_get_position(const fdk_window *win, int *x, int *y);
extern int fdk__win32_on_top(fdk_window *win, bool on_top);
#endif

/* --------------------------- X11 implementation (EWMH/ICCCM) --------- */

#ifdef FDK_HAVE_XCB
#include "xcb_ext.h"
#elif defined(FDK_HAVE_X11)
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
extern Display *fdk__x11_display(void);
extern int fdk__x11_screen(void);
extern Atom fdk__x11_atom_netwm_state(void);
extern Atom fdk__x11_atom_netwm_fullscreen(void);
extern Atom fdk__x11_atom_netwm_above(void);
extern Atom fdk__x11_atom_netwm_opacity(void);
extern Atom fdk__x11_atom_netwm_icon(void);
extern Atom fdk__x11_atom_wm_protocols(void);
extern bool fdk__x11_ewmh_has(Atom atom);
extern Window fdk__x11_xid(const fdk_window *win);
extern void fdk__x11_flush(void);
extern void fdk__x11_err(const char *msg);

static bool x11_ready(void)
{
    return fdk__x11_display() != NULL;
}

static int x11_fullscreen(fdk_window *win, bool on)
{
    if (!win || !x11_ready()) {
        fdk__set_error("fullscreen: no window");
        return -1;
    }
    if (!fdk__x11_ewmh_has(fdk__x11_atom_netwm_state())) {
        fdk__set_error("fullscreen: no EWMH window manager is running");
        return -1;
    }
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = fdk__x11_xid(win);
    ev.xclient.message_type = fdk__x11_atom_netwm_state();
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = on ? 1 : 0; /* _NET_WM_STATE_ADD/REMOVE */
    ev.xclient.data.l[1] = (long)fdk__x11_atom_netwm_fullscreen();
    ev.xclient.data.l[2] = 0;
    ev.xclient.data.l[3] = 1; /* source: application */
    XSendEvent(fdk__x11_display(), RootWindow(fdk__x11_display(),
                                               fdk__x11_screen()),
                False, SubstructureRedirectMask | SubstructureNotifyMask,
                &ev);
    fdk__x11_flush();
    return 0;
}

static int x11_set_icon(fdk_window *win, const uint32_t *argb, int w, int h)
{
    if (!win || !argb || w <= 0 || h <= 0) {
        fdk__set_error("set_icon: bad window or image");
        return -1;
    }
    if (!x11_ready()) {
        fdk__set_error("set_icon: no X11 connection");
        return -1;
    }
    /* _NET_WM_ICON: CARDINAL array [w, h, pixel...], ARGB, row-major */
    size_t n = (size_t)w * (size_t)h;
    unsigned long *data = malloc((n + 2) * sizeof *data);
    if (!data) {
        fdk__set_error("set_icon: out of memory");
        return -1;
    }
    data[0] = (unsigned long)w;
    data[1] = (unsigned long)h;
    for (size_t i = 0; i < n; i++)
        data[i + 2] = argb[i];
    XChangeProperty(fdk__x11_display(), fdk__x11_xid(win),
                    fdk__x11_atom_netwm_icon(), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)data, (int)(n + 2));
    free(data);
    fdk__x11_flush();
    return 0;
}

static int x11_size_hints(fdk_window *win, int min_w, int min_h, int max_w,
                          int max_h)
{
    if (!win || !x11_ready()) {
        fdk__set_error("size hints: no window");
        return -1;
    }
    XSizeHints hints;
    long supplied = 0;
    XGetWMSizeHints(fdk__x11_display(), fdk__x11_xid(win), &hints,
                    &supplied, XInternAtom(fdk__x11_display(),
                                            "WM_NORMAL_HINTS", False));
    hints.flags |= PMinSize | PMaxSize;
    hints.min_width = min_w > 0 ? min_w : 1;
    hints.min_height = min_h > 0 ? min_h : 1;
    hints.max_width = max_w > 0 ? max_w : 32767;
    hints.max_height = max_h > 0 ? max_h : 32767;
    XSetWMSizeHints(fdk__x11_display(), fdk__x11_xid(win), &hints,
                    XInternAtom(fdk__x11_display(), "WM_NORMAL_HINTS",
                                False));
    fdk__x11_flush();
    return 0;
}

static int x11_set_pos(fdk_window *win, int x, int y)
{
    if (!win || !x11_ready()) {
        fdk__set_error("set_position: no window");
        return -1;
    }
    XMoveWindow(fdk__x11_display(), fdk__x11_xid(win), x, y);
    fdk__x11_flush();
    return 0;
}

static int x11_get_pos(const fdk_window *win, int *x, int *y)
{
    if (!win || !x || !y || !x11_ready()) {
        fdk__set_error("get_position: no window");
        return -1;
    }
    Window root_ret, child_ret;
    int rx, ry;
    unsigned int rw, rh, bw, depth;
    if (!XTranslateCoordinates(fdk__x11_display(), fdk__x11_xid(win),
                               RootWindow(fdk__x11_display(),
                                          fdk__x11_screen()),
                               0, 0, &rx, &ry, &child_ret)
        || !XGetGeometry(fdk__x11_display(), fdk__x11_xid(win), &root_ret,
                         &rx, &ry, &rw, &rh, &bw, &depth)) {
        fdk__set_error("get_position: X query failed");
        return -1;
    }
    *x = rx;
    *y = ry;
    return 0;
}

static int x11_on_top(fdk_window *win, bool top)
{
    if (!win || !x11_ready()) {
        fdk__set_error("always_on_top: no window");
        return -1;
    }
    if (!fdk__x11_ewmh_has(fdk__x11_atom_netwm_state())) {
        fdk__set_error("always_on_top: no EWMH window manager is running");
        return -1;
    }
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = fdk__x11_xid(win);
    ev.xclient.message_type = fdk__x11_atom_netwm_state();
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = top ? 1 : 0;
    ev.xclient.data.l[1] = (long)fdk__x11_atom_netwm_above();
    ev.xclient.data.l[3] = 1;
    XSendEvent(fdk__x11_display(), RootWindow(fdk__x11_display(),
                                               fdk__x11_screen()),
                False, SubstructureRedirectMask | SubstructureNotifyMask,
                &ev);
    fdk__x11_flush();
    return 0;
}

static int x11_transient(fdk_window *win, fdk_window *parent)
{
    if (!win || !x11_ready()) {
        fdk__set_error("transient: no window");
        return -1;
    }
    XSetTransientForHint(fdk__x11_display(), fdk__x11_xid(win),
                         parent ? fdk__x11_xid(parent)
                                 : RootWindow(fdk__x11_display(),
                                              fdk__x11_screen()));
    fdk__x11_flush();
    return 0;
}

static int x11_opacity(fdk_window *win, double o)
{
    if (!win || !x11_ready()) {
        fdk__set_error("opacity: no window");
        return -1;
    }
    if (o < 0 || o > 1) {
        fdk__set_error("opacity: out of range");
        return -1;
    }
    /* _NET_WM_WINDOW_OPACITY is CARDINAL: opacity * 0xffffffff */
    unsigned long v = (unsigned long)(o * 4294967295.0);
    XChangeProperty(fdk__x11_display(), fdk__x11_xid(win),
                    fdk__x11_atom_netwm_opacity(), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)&v, 1);
    fdk__x11_flush();
    return 0;
}

static int x11_output_count(const fdk_window *win)
{
    (void)win;
    if (!x11_ready()) {
        fdk__set_error("outputs: no X11 connection");
        return -1;
    }
    return 1; /* the root's screen as a single output (no RandR dep) */
}

static int x11_output_at(const fdk_window *win, int index, fdk_output *out)
{
    if (!out || index != 0) {
        fdk__set_error("outputs: no such output");
        return -1;
    }
    out->x = 0;
    out->y = 0;
    out->width = XDisplayWidth(fdk__x11_display(), fdk__x11_screen());
    out->height = XDisplayHeight(fdk__x11_display(), fdk__x11_screen());
    out->scale = 1;
    (void)win;
    return 0;
}
#endif /* FDK_HAVE_X11 */

/* --------------------------- core dispatch ---------------------------- */

int fdk_window_fullscreen(fdk_window *win, bool fullscreen)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_fullscreen(win, fullscreen);
#endif
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_fullscreen(win, fullscreen);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_fullscreen(win, fullscreen);
#endif
    fdk__set_error("fullscreen: not supported on this backend");
    return -1;
}

bool fdk_window_is_fullscreen(const fdk_window *win)
{
    (void)win;
    return false; /* confirmed by PropertyNotify tracking only */
}

int fdk_window_set_icon(fdk_window *win, const uint32_t *argb, int width,
                        int height)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name
        && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_set_icon(win, argb, width, height);
#endif
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_set_icon(win, argb, width, height);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_set_icon(win, argb, width, height);
#endif
    fdk__set_error("set_icon: not supported on this backend");
    return -1;
}

int fdk_window_set_min_size(fdk_window *win, int width, int height)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_min_size(win, width, height);
#endif
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_size_hints(win, width, height, 0, 0);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_size_hints(win, width, height, 0, 0);
#endif
    fdk__set_error("min size: not supported on this backend");
    return -1;
}

int fdk_window_set_max_size(fdk_window *win, int width, int height)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_max_size(win, width, height);
#endif
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_size_hints(win, 0, 0, width, height);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_size_hints(win, 0, 0, width, height);
#endif
    fdk__set_error("max size: not supported on this backend");
    return -1;
}

int fdk_window_set_position(fdk_window *win, int x, int y)
{
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_set_pos(win, x, y);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_set_position(win, x, y);
#endif
    fdk__set_error("set_position: the Wayland compositor owns window "
                   "placement — clients cannot set the position");
    return -1;
}

int fdk_window_get_position(const fdk_window *win, int *x, int *y)
{
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_get_pos(win, x, y);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_get_position(win, x, y);
#endif
    fdk__set_error("get_position: not available on this backend");
    return -1;
}

int fdk_window_set_always_on_top(fdk_window *win, bool on_top)
{
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_on_top(win, on_top);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_on_top(win, on_top);
#endif
    fdk__set_error("always_on_top: the Wayland compositor owns window "
                   "stacking — clients cannot force it");
    return -1;
}

int fdk_window_set_transient_for(fdk_window *win, fdk_window *parent)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_transient(win, parent);
#endif
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_transient(win, parent);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_transient(win, parent);
#endif
    fdk__set_error("transient: not supported on this backend");
    return -1;
}

int fdk_window_set_opacity(fdk_window *win, double opacity)
{
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_opacity(win, opacity);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_opacity(win, opacity);
#endif
    fdk__set_error("opacity: not supported on this backend");
    return -1;
}

int fdk_window_output_count(const fdk_window *win)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_output_count();
#endif
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_output_count(win);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_output_count();
#endif
    fdk__set_error("outputs: not supported on this backend");
    return -1;
}

int fdk_window_output_at(const fdk_window *win, int index, fdk_output *out)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_output_at(index, out);
#endif
#if defined(FDK_HAVE_X11) || defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_output_at(win, index, out);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_output_at((fdk_window *)win, index, out);
#endif
    fdk__set_error("outputs: not supported on this backend");
    return -1;
}

void fdk__desktop_read(fdk_preferences *prefs)
{
    (void)prefs;
#ifdef FDK_HAVE_XCB
    fdk__xcb_preferences(prefs);
#elif defined(FDK_HAVE_X11)
    if (x11_ready()) {
        Display *dpy = fdk__x11_display();
        char selection[64];
        snprintf(selection, sizeof selection, "_XSETTINGS_S%d", fdk__x11_screen());
        Atom manager = XInternAtom(dpy, selection, True);
        Atom settings = XInternAtom(dpy, "_XSETTINGS_SETTINGS", True);
        if (manager != None && settings != None) {
            /* Keep the owner alive between lookup and property read. */
            XGrabServer(dpy);
            Window owner = XGetSelectionOwner(dpy, manager);
            if (owner != None) {
                Atom actual;
                int format;
                unsigned long n, left;
                unsigned char *data = NULL;
                if (XGetWindowProperty(dpy, owner, settings, 0, 262144, False,
                                       settings, &actual, &format, &n, &left,
                                       &data) == Success && format == 8 && !left)
                    fdk__xsettings(prefs, data, n);
                XFree(data);
            }
            XUngrabServer(dpy);
            XFlush(dpy);
        }
        Atom scheme = XInternAtom(dpy, "_NET_WM_COLOR_SCHEME", True);
        if (scheme != None) {
            Atom actual;
            int fmt;
            unsigned long n, left;
            unsigned char *data = NULL;
            if (XGetWindowProperty(dpy,
                                   RootWindow(dpy, fdk__x11_screen()),
                                   scheme, 0, 64, False, XA_STRING,
                                   &actual, &fmt, &n, &left,
                                   &data) == Success && data) {
                fdk_system_theme t = FDK_THEME_UNKNOWN;
                if (strcmp((const char *)data, "prefer-dark") == 0)
                    t = FDK_THEME_DARK;
                else if (strcmp((const char *)data, "prefer-light") == 0)
                    t = FDK_THEME_LIGHT;
                XFree(data);
                if (t != FDK_THEME_UNKNOWN)
                    prefs->scheme = t;
            }
        }
    }
#endif
}

fdk_system_theme fdk_system_theme_get(void)
{
    fdk_preferences prefs = {0};
    fdk__desktop_read(&prefs);
    fdk__portal_read(&prefs);
    if (prefs.scheme != FDK_THEME_UNKNOWN)
        return prefs.scheme;
    fdk__set_error("system theme: no color-scheme preference exposed "
                   "by this desktop");
    return FDK_THEME_UNKNOWN;
}
