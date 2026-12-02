/*
 * FDK — internal shared declarations. Not installed, not public API.
 */
#ifndef FDK_INTERNAL_H
#define FDK_INTERNAL_H

#include "fdk/fdk.h"

#include <stdarg.h>
#include <stddef.h>

/* ------------------------------------------------------------------ canvas */

struct fdk_canvas {
    int w, h;
    size_t stride;        /* bytes; always w * 4 */
    fdk_color *pixels;    /* ARGB8888, owned */
    int clip_x, clip_y, clip_w, clip_h;
};

/* Allocate/resize/free the pixel buffer of a canvas. Realloc returns -1 on
 * allocation failure and keeps the old buffer valid in that case. */
int fdk__canvas_alloc(fdk_canvas *cv, int w, int h);
void fdk__canvas_free(fdk_canvas *cv);

/* "rgb", "bgr", "none"/"unknown" (any case; the vertical orders are
 * grayscale here): FDK_SUBPIXEL_RGB / _BGR / _NONE, -1 unrecognized */
int fdk__parse_rgba(const char *s);

/* the Bidi_Class of a code point (UAX #9; ucd tables) */
int fdk__bidi_class(uint32_t cp);

/* non-premultiplied "source over" blend (render.c; shared by font.c) */
fdk_color fdk__blend_pixel(fdk_color dst, fdk_color src);

/*
 * Blend an 8-bit coverage glyph (font.c's rasterizer output) in one
 * color at (gx, gy): `a8` is w*h bytes, clipped to the canvas and its
 * clip rect. `lut` remaps every coverage value first (the gamma/contrast
 * table of the text color; a 256-entry identity table keeps raw
 * coverage). render.c; this is the kernel the SIMD blitters specialize.
 */
void fdk__canvas_draw_glyph(fdk_canvas *cv, int gx, int gy, const uint8_t *a8,
                            int w, int h, fdk_color color,
                            const uint8_t *lut);
/* the same for an LCD glyph: rgb holds three coverages per pixel (r, g, b
 * of a pixel in turn) and every channel blends with its own */
void fdk__canvas_draw_glyph_lcd(fdk_canvas *cv, int gx, int gy,
                               const uint8_t *rgb, int w, int h,
                               fdk_color color, const uint8_t *lut);

/* ------------------------------------------------------------------ window */

struct fdk_window {
    fdk_window *prev, *next; /* global list, fdk__window_list */
    fdk_canvas canvas;
    char *title;             /* owned copy, never NULL */
    bool should_close;
    bool resizable;
    int min_w, min_h;
    void *backend;           /* backend-private state */
    void *widgets;
    int buffer_scale;       /* Wayland wl_output scale (1 = none): the
                             * widget tree's metric scale starts at it */           /* widget.c: per-window tree state */
};

extern fdk_window *fdk__window_list;

/*
 * Called by backends when the window changed size. Reallocates the canvas
 * and queues FDK_EVENT_WINDOW_RESIZE. Returns 0 on success.
 */
int fdk__window_resized(fdk_window *win, int new_w, int new_h);

/* ------------------------------------------------------------------ events */

void fdk__push_event(const fdk_event *ev);
/* Whether any event is queued (core.c's pump reports a tick when its
 * callbacks ran and queued none). */
bool fdk__events_pending(void);

/* the platform hook behind fdk_ime_enable/disable (window.c provides
 * the no-op default; platform_wayland overrides it) */
void fdk__ime_notify(fdk_window *win, bool enable);

/* ------------------------------------------------------------------ keymap */

/*
 * Built-in XKB keymap compiler (src/keymap.c) — parses the keymap text a
 * Wayland compositor delivers over wl_keyboard.keymap and resolves
 * keycode+modifier state to keysyms. No libxkbcommon.
 */
typedef struct fdk_keymap fdk_keymap;

fdk_keymap *fdk__keymap_parse(const char *text, size_t len);
void fdk__keymap_free(fdk_keymap *km);
/* evdev keycode (the raw wl_keyboard.key value); keysym or 0 */
uint32_t fdk__keymap_lookup(const fdk_keymap *km, uint32_t evdev_keycode,
                            uint32_t mods_depressed, uint32_t mods_locked);
int fdk__keymap_key_count(const fdk_keymap *km);

/* ------------------------------------------------------------------ errors */

void fdk__set_error(const char *fmt, ...);

/* ------------------------------------------------------------------ backend */

typedef struct fdk_backend {
    const char *name;
    int (*init)(void);
    void (*shutdown)(void);
    int (*window_create)(fdk_window *win, const fdk_window_desc *desc);
    void (*window_destroy)(fdk_window *win);
    void (*window_set_title)(fdk_window *win, const char *title);
    void (*window_set_cursor)(fdk_window *win, fdk_cursor cursor);
    void (*present)(fdk_window *win);
    /*
     * Read pending platform input and queue FDK events. Blocks up to
     * timeout_ms (-1 forever, 0 non-blocking) when no data is ready.
     */
    void (*pump)(int timeout_ms);
    /*
     * Optional (core, async jobs): the read end of core's non-blocking
     * wake pipe. A backend that has the hook includes the fd in every
     * blocking poll of pump() and drains it with fdk__wake_drain() when
     * readable, so a job that finished on a worker interrupts a blocked
     * fdk_wait_event() at once instead of at the timeout. core owns the
     * fd and closes it after shutdown(); it is never -1.
     */
    void (*set_wake_fd)(int fd);
    /* clipboard (optional; NULL when the backend cannot do it) */
    int (*clipboard_set)(const char *utf8, size_t len);
    int (*clipboard_get)(char *buf, size_t cap, int timeout_ms);
    /*
     * Optional: the sub-pixel order of the output as the platform knows
     * it (the compositor's wl_output geometry, the Xft.rgba resource) —
     * the text antialiasing default when neither the app nor
     * FDK_TEXT_RGBA chose one. NULL or FDK_SUBPIXEL_NONE when unknown.
     */
    fdk_subpixel (*subpixel)(void);
} fdk_backend;

extern const fdk_backend *fdk__backend;

/* Empty a non-blocking wake fd (the self-pipe core hands to the
 * backends): reads until EAGAIN, so one wake costs one poll return. */
void fdk__wake_drain(int fd);

/* ------------------------------------------------------------------ async */

/* Milliseconds until the earliest timer is due (0 = due now), -1 when no
 * timer is pending. Reads the clock only when a timer exists. */
int fdk__async_next_due(void);
/* true while a job is queued or running. */
bool fdk__async_busy(void);
/* The write end of the wake pipe (-1 = none): a worker writes one byte
 * to it after queuing a completion. */
void fdk__async_set_wake_fd(int fd);
/*
 * Stop the worker pool and free everything: running jobs are joined (they
 * finish), queued jobs are dropped, callbacks and timers still pending
 * never run. Called by fdk_shutdown() before anything a job might touch
 * goes away. The pool starts again on the next fdk_job_run().
 */
void fdk__async_shutdown(void);

/* ------------------------------------------------------------- cursors ---
 * src/cursor.c — system cursor theme loading, shared by the backends. */

typedef struct {
    int width, height;
    int xhot, yhot;
    uint32_t *argb; /* straight (not premultiplied) ARGB, malloc'd */
} fdk_cursor_image;

/* The image for a shape from the current cursor theme (XCURSOR_THEME /
 * XCURSOR_SIZE), or NULL when the theme has none. Cached per shape. */
const fdk_cursor_image *fdk__cursor_load(fdk_cursor shape);
/* Free the per-shape cache (called by fdk_shutdown). */
void fdk__cursor_shutdown(void);

/* platform_x11.c — testable cursor bitmap packing (X11 builds only) */
#ifdef FDK_HAVE_X11
/* pure 1-bit plane packing (order = LSBFirst/MSBFirst, testable
 * without a display connection) */
void fdk__x11_pack_bitmap(uint8_t *dst, int dst_stride, int order,
                          const uint8_t *bits, int w, int h);
#endif

/* Registered by the backend translation units (weak stubs live in core.c so
 * the library links even when a backend is compiled out). */
const fdk_backend *fdk__x11_backend(void);
const fdk_backend *fdk__wayland_backend(void);

#endif /* FDK_INTERNAL_H */
