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
extern int fdk__wl_window_input_region(fdk_window *win, const int *rects,
                                        unsigned n, bool reset);
extern int fdk__wl_window_system_drag(fdk_window *win, int edge); /* -1 move */
extern int fdk__wl_window_activate(fdk_window *win);
extern int x11_wrap_native(fdk_window *win, uintptr_t native_id,
                           int *w, int *h);
extern int fdk__wl_window_fullscreen_on(fdk_window *win, fdk_output *out);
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
extern int fdk__win32_lower(fdk_window *win);
extern int fdk__win32_restack(fdk_window *win, fdk_window *sibling,
                              bool above);
extern int fdk__win32_system_drag(fdk_window *win, int edge); /* -1 move */
extern int fdk__win32_work_area(const fdk_output *out, int *x, int *y,
                                 int *w, int *h);
extern int fdk__win32_fullscreen_on(fdk_window *win, const fdk_output *out);
extern int fdk__win32_activate(fdk_window *win);
extern int fdk__win32_embed(fdk_window *parent, uintptr_t native_id,
                            bool out);
extern uintptr_t fdk__win32_native_id(fdk_window *win);
extern void fdk__win32_wrap(fdk_window *win, void *hwnd);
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

int fdk_window_lower(fdk_window *win)
{
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_lower(win);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_lower(win);
#endif
    fdk__set_error("lower: the Wayland compositor owns window "
                   "stacking — clients cannot force it");
    return -1;
}

int fdk_window_restack(fdk_window *win, fdk_window *sibling, bool above)
{
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_restack(win, sibling, above);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_restack(win, sibling, above);
#endif
    fdk__set_error("restack: the Wayland compositor owns window "
                   "stacking — clients cannot force it");
    return -1;
}

int fdk_window_set_input_region(fdk_window *win, const int *rects,
                                unsigned n)
{
    (void)win; (void)rects; (void)n; /* a backend may honestly not
    support them; the error path names the capability, not the args */
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_input_region(win, rects, n, false);
#endif
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_input_region(win, rects, n);
#endif
    fdk__set_error("set_input_region: not supported on this backend");
    return -1;
}

int fdk_window_reset_input_region(fdk_window *win)
{
    (void)win; /* honest failure where no branch covers it */
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_input_region(win, NULL, 0, true);
#endif
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_reset_input_region(win);
#endif
    fdk__set_error("reset_input_region: not supported on this backend");
    return -1;
}

int fdk_window_system_move(fdk_window *win)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_system_drag(win, -1);
#endif
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_system_move(win);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_system_drag(win, -1);
#endif
    fdk__set_error("system_move: not supported on this backend");
    return -1;
}

int fdk_window_system_resize(fdk_window *win, fdk_resize_edge edge)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_system_drag(win, (int)edge);
#endif
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_system_resize(win, (int)edge);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_system_drag(win, (int)edge);
#endif
    fdk__set_error("system_resize: not supported on this backend");
    return -1;
}

int fdk_monitor_work_area(const fdk_output *out, int *x, int *y,
                          int *w, int *h)
{
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_work_area(out, x, y, w, h);
#endif
#ifdef _WIN32
    if (x) /* the Win32 path does not need a window: monitor math */
        return fdk__win32_work_area(out, x, y, w, h);
#endif
#ifdef FDK_HAVE_WAYLAND
    /* the core protocol has no work-area concept: the usable area is
     * the output itself (panels are drawn over it, not subtracted) */
    if (out && x && y && w && h) {
        *x = out->x; *y = out->y; *w = out->width; *h = out->height;
        return 0;
    }
#endif
    fdk__set_error("work_area: not available on this backend");
    return -1;
}

int fdk_monitor_safe_margins(const fdk_output *out, int *top, int *right,
                             int *bottom, int *left)
{
    if (!out || !top || !right || !bottom || !left)
        return -1;
    /* no desktop platform in this build reports notch or system-bar
     * insets today; the query stays for the platforms that do */
    *top = *right = *bottom = *left = 0;
    return 0;
}

int fdk_window_fullscreen_on(fdk_window *win, const fdk_output *out)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_fullscreen_on(win, (fdk_output *)out);
#endif
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_fullscreen_on(win, out);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_fullscreen_on(win, out);
#endif
    fdk__set_error("fullscreen_on: not supported on this backend");
    return -1;
}

int fdk_window_set_group(fdk_window *win, fdk_window *leader)
{
    (void)win; (void)leader;
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_set_group(win, leader);
#endif
    fdk__set_error("set_group: this platform groups windows by its "
                   "own rules (taskbar grouping is not client-set)");
    return -1;
}

int fdk_window_activate(fdk_window *win)
{
#ifdef FDK_HAVE_WAYLAND
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_window_activate(win);
#endif
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_activate(win);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_activate(win);
#endif
    fdk__set_error("activate: this compositor offers no activation "
                   "protocol (xdg-activation is not advertised)");
    return -1;
}

uintptr_t fdk_window_native_id(fdk_window *win)
{
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_native_id(win);
#endif
#ifdef _WIN32
    if (win && win->backend_name && strcmp(win->backend_name, "win32") == 0)
        return fdk__win32_native_id(win);
#endif
    return 0; /* wl_surface has no integer id; a NULL query is not an error */
}

fdk_window *fdk_window_wrap_native(uintptr_t native_id)
{
#if defined(FDK_HAVE_XCB)
    if (x11_ready() && native_id) {
        fdk_window *win = calloc(1, sizeof *win);
        if (!win) {
            fdk__set_error("wrap_native: out of memory");
            return NULL;
        }
        int w, h;
        if (x11_wrap_native(win, native_id, &w, &h) != 0) {
            free(win);
            return NULL; /* fdk__set_error already set */
        }
        if (fdk__canvas_alloc(&win->canvas, w, h) != 0) {
            free(win->backend);
            free(win);
            return NULL;
        }
        win->backend_name = "x11";
        win->prev = NULL;
        win->next = fdk__window_list;
        if (fdk__window_list)
            fdk__window_list->prev = win;
        fdk__window_list = win;
        fdk_event ev = { .type = FDK_EVENT_WINDOW_EXPOSE, .window = win };
        fdk__push_event(&ev);
        return win;
    }
#endif
#ifdef _WIN32
    if (native_id) {
        fdk_window *win = calloc(1, sizeof *win);
        if (!win) {
            fdk__set_error("wrap_native: out of memory");
            return NULL;
        }
        fdk__win32_wrap(win, (void *)native_id); /* fills backend */
        if (win->backend && fdk__canvas_alloc(&win->canvas, 1, 1) == 0) {
            win->backend_name = "win32";
            fdk_event ev = { .type = FDK_EVENT_WINDOW_EXPOSE,
                             .window = win };
            fdk__push_event(&ev);
            return win;
        }
        free(win->backend);
        free(win);
        fdk__set_error("wrap_native: adopting the HWND failed");
        return NULL;
    }
#endif
    (void)native_id;
    fdk__set_error("wrap_native: this backend does not adopt foreign "
                   "windows (no foreign-window protocol is advertised)");
    return NULL;
}

int fdk_window_embed(fdk_window *parent, uintptr_t native_id)
{
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_embed(parent, native_id, false);
#endif
#ifdef _WIN32
    if (parent && parent->backend_name
        && strcmp(parent->backend_name, "win32") == 0)
        return fdk__win32_embed(parent, native_id, false);
#endif
    fdk__set_error("embed: this backend does not host foreign windows "
                   "(no foreign-window protocol is advertised)");
    return -1;
}

int fdk_window_unembed(fdk_window *parent, uintptr_t native_id)
{
#if defined(FDK_HAVE_XCB)
    if (x11_ready())
        return x11_embed(parent, native_id, true);
#endif
#ifdef _WIN32
    if (parent && parent->backend_name
        && strcmp(parent->backend_name, "win32") == 0)
        return fdk__win32_embed(parent, native_id, true);
#endif
    fdk__set_error("unembed: this backend does not host foreign windows");
    return -1;
}

int fdk_window_on_output(const fdk_window *win, int index)
{
#ifdef FDK_HAVE_WAYLAND
    extern int fdk__wl_on_output(const fdk_window *, int);
    if (win && win->backend_name && !strcmp(win->backend_name, "wayland"))
        return fdk__wl_on_output(win, index);
#else
    (void)win;
    (void)index;
#endif
    fdk__set_error("surface output membership requires Wayland");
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

int fdk_window_output_color(const fdk_window *win, int index, fdk_output_color *out)
{
#ifdef FDK_HAVE_WAYLAND
    extern int fdk__wl_output_color(int index, fdk_output_color *out);
    if (win && win->backend_name && strcmp(win->backend_name, "wayland") == 0)
        return fdk__wl_output_color(index, out);
#else
    (void)win;
    (void)index;
    (void)out;
#endif
    fdk__set_error("output colour space: not reported on this backend");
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
