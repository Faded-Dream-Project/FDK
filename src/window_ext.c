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
#endif

/* --------------------------- core dispatch ---------------------------- */

int fdk_window_fullscreen(fdk_window *win, bool fullscreen)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_fullscreen(win, fullscreen);
#endif
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
#if defined(FDK_HAVE_XCB)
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
