/*
 * FDK — client-side decorations. FDK draws its own window chrome: the
 * title bar with the title text and the minimize/maximize/close
 * buttons, drag-to-move, and the edge/corner strips that resize.
 *
 * The module is shared by both backends: they feed pointer events into
 * fdk__deco_pointer()/fdk__deco_motion() and execute the returned
 * move/resize action through their own protocol (X11: the EWMH
 * _NET_WM_MOVERESIZE client message, with a direct drag when no window
 * manager answers; Wayland: xdg_toplevel.move/resize, as the protocol
 * requires). Painting goes straight into the window canvas on every
 * present — the chrome overwrites the top strip and the edges, so the
 * two backends share one composition path and the widget root fills
 * the content rectangle below it.
 *
 * The chrome keeps its own flat palette (a dark header bar reads
 * cleanly on every app background, the look GTK's header bar and
 * every CSD toolkit settled on).
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the chrome palette */
#define DECO_BG          FDK_RGB(0x24, 0x26, 0x2E) /* title bar         */
#define DECO_EDGE_BG     FDK_RGB(0x2C, 0x2F, 0x37) /* resize strips     */
#define DECO_LINE        FDK_RGB(0x15, 0x16, 0x1B) /* separator         */
#define DECO_FG          FDK_RGB(0xD6, 0xD9, 0xDF) /* title, glyphs     */
#define DECO_FG_DIM      FDK_RGB(0xA8, 0xAC, 0xB6) /* glyph back sheet  */
#define DECO_HOVER       FDK_RGB(0x35, 0x39, 0x44) /* button hover      */
#define DECO_ACTIVE      FDK_RGB(0x47, 0x4C, 0x5A) /* button pressed    */
#define DECO_CLOSE_HOVER FDK_RGB(0xC0, 0x45, 0x40) /* close button hover*/
#define DECO_CLOSE_ACTIVE FDK_RGB(0xD9, 0x53, 0x4D)

static double deco_scale(const fdk_window *win)
{
    return fdk_window_scale(win);
}

void fdk__deco_metrics(const fdk_window *win, int *title_h, int *edge_w)
{
    if (!win->csd) {
        *title_h = 0;
        *edge_w = 0;
        return;
    }
    double s = deco_scale(win);
    *title_h = FDK_DECO_TITLE_PX * s;
    *edge_w = (win->resizable ? FDK_DECO_EDGE_PX : FDK_DECO_EDGE_FIXED_PX) * s;
}

void fdk__deco_content_rect(const fdk_window *win, int *x, int *y, int *w,
                            int *h)
{
    int th, ew;
    fdk__deco_metrics(win, &th, &ew);
    if (x)
        *x = ew;
    if (y)
        *y = th;
    if (w)
        *w = win->canvas.w - 2 * ew > 0 ? win->canvas.w - 2 * ew : 0;
    if (h)
        *h = win->canvas.h - th - ew > 0 ? win->canvas.h - th - ew : 0;
}

/* ---------------------------------------------------------------- zones --- */

/* Paint and hit-test the same integer slots, even at fractional scale. */
static int button_width(double scale)
{
    return (int)(FDK_DECO_BTN_W_PX * scale);
}

int fdk__deco_zone_at(const fdk_window *win, int x, int y)
{
    int th, ew;
    fdk__deco_metrics(win, &th, &ew);
    if (th == 0)
        return FDK__DECO_NONE;
    double s = deco_scale(win);
    int W = win->canvas.w, H = win->canvas.h;
    bool resizable = win->resizable;

    /* X11 implicit grabs deliver releases outside the window too. */
    if (x < 0 || y < 0 || x >= W || y >= H)
        return FDK__DECO_NONE;
    if (y < th) {
        /* Leave the outer corner reachable without hitting Close. */
        if (resizable && !win->maximized && y < 4*s && x >= W-12*s)
            return FDK__DECO_EDGE_NE;
        /* the three buttons own the right end of the bar */
        if (x >= W - 3 * button_width(s)) {
            if (x >= W - 2 * button_width(s))
                return x >= W - button_width(s) ? FDK__DECO_BTN_CLOSE
                                                        : FDK__DECO_BTN_MAX;
            return FDK__DECO_BTN_MIN;
        }
        if (!resizable)
            return FDK__DECO_TITLE;
        /* The top strip resizes above the title. */
        if (y < 4 * s)
            return x < 12 * s ? FDK__DECO_EDGE_NW : FDK__DECO_EDGE_N;
        return FDK__DECO_TITLE;
    }

    if (!resizable)
        return FDK__DECO_NONE; /* fixed windows: strips paint, no zones */

    int corner = 8 * s; /* corner reach inside a side strip */
    bool in_left = x < ew, in_right = x >= W - ew;
    if (y >= H - ew) {
        if (in_left)
            return FDK__DECO_EDGE_SW;
        if (in_right)
            return FDK__DECO_EDGE_SE;
        return FDK__DECO_EDGE_S;
    }
    if (in_left)
        return y < th + corner ? FDK__DECO_EDGE_NW : FDK__DECO_EDGE_W;
    if (in_right)
        return y < th + corner ? FDK__DECO_EDGE_NE : FDK__DECO_EDGE_E;
    return FDK__DECO_NONE;
}

static fdk_cursor zone_cursor(int zone)
{
    switch (zone) {
    case FDK__DECO_EDGE_N:
    case FDK__DECO_EDGE_S:
        return FDK_CURSOR_RESIZE_NS;
    case FDK__DECO_EDGE_E:
    case FDK__DECO_EDGE_W:
        return FDK_CURSOR_RESIZE_EW;
    case FDK__DECO_EDGE_NW:
    case FDK__DECO_EDGE_SE:
        return FDK_CURSOR_RESIZE_NWSE;
    case FDK__DECO_EDGE_NE:
    case FDK__DECO_EDGE_SW:
        return FDK_CURSOR_RESIZE_NESW;
    default:
        return FDK_CURSOR_DEFAULT;
    }
}

/* ------------------------------------------------------------- pointer --- */

static bool deco_debug(void)
{
    static int dbg = -1;
    if (dbg < 0)
        dbg = getenv("FDK_CSD_DEBUG") != NULL;
    return dbg;
}

bool fdk__deco_motion(fdk_window *win, int x, int y, fdk__deco_action *act)
{
    if (act)
        *act = FDK__DECO_ACT_NONE;
    if (!win->csd)
        return false;
    int zone = fdk__deco_zone_at(win, x, y);
    if (deco_debug() && (zone != win->deco_hover || act))
        fprintf(stderr, "csd: motion (%d,%d) zone=%d press=%d drag=%d\n",
                x, y, zone, win->deco_press, win->deco_dragging);

    if (win->deco_dragging)
        return true; /* a protocol move/resize owns the pointer */

    if (win->deco_press) {
        /* a held press inside the chrome: the title bar starts an
         * interactive move past a small threshold, an edge strip the
         * matching resize (buttons just wait for the release) */
        int pz = win->deco_press_zone;
        if (pz == FDK__DECO_TITLE || pz >= FDK__DECO_EDGE_NW) {
            double s = deco_scale(win);
            int dx = x - win->deco_press_x, dy = y - win->deco_press_y;
            if (dx * dx + dy * dy > 4 * s * 4 * s) {
                win->deco_dragging = true;
                if (act)
                    *act = pz == FDK__DECO_TITLE
                               ? FDK__DECO_ACT_MOVE
                               : (fdk__deco_action)(FDK__DECO_ACT_RESIZE_NW +
                                                    (pz - FDK__DECO_EDGE_NW));
            }
        }
        return true;
    }

    if (zone != win->deco_hover) {
        win->deco_hover = zone;
        fdk_window_set_cursor(win, zone_cursor(zone));
    }
    return zone != FDK__DECO_NONE;
}

bool fdk__deco_pointer(fdk_window *win, int x, int y, bool down, int button,
                       fdk__deco_action *act)
{
    if (act)
        *act = FDK__DECO_ACT_NONE;
    if (!win->csd)
        return false;
    int zone = fdk__deco_zone_at(win, x, y);

    if (button == FDK_BUTTON_LEFT && zone != win->deco_hover) {
        win->deco_hover = zone;
        fdk_window_set_cursor(win, zone_cursor(zone));
    }
    if (!down) {
        if (button != FDK_BUTTON_LEFT)
            return zone != FDK__DECO_NONE;
        bool was_press = win->deco_press;
        int btn = win->deco_pressed_btn;
        win->deco_press = false;
        win->deco_pressed_btn = 0;
        win->deco_dragging = false;
        if (was_press && btn) {
            /* a click completes when the release lands on the same
             * button the press started on */
            if (zone == btn) {
                if (btn == FDK__DECO_BTN_CLOSE) {
                    fdk_window_request_close(win);
                } else if (btn == FDK__DECO_BTN_MIN) {
                    if (fdk__backend->window_minimize)
                        fdk__backend->window_minimize(win);
                } else if (btn == FDK__DECO_BTN_MAX && win->resizable) {
                    if (fdk__backend->window_maximize)
                        fdk__backend->window_maximize(win, !win->maximized);
                }
            }
            return true;
        }
        return was_press; /* release of a chrome press, no action */
    }

    if (button != FDK_BUTTON_LEFT)
        return zone != FDK__DECO_NONE;
    if (zone == FDK__DECO_NONE) {
        win->deco_press = false;
        return false;
    }
    win->deco_press = true;
    win->deco_dragging = false;
    win->deco_pressed_btn =
        (zone == FDK__DECO_BTN_CLOSE || zone == FDK__DECO_BTN_MAX ||
         zone == FDK__DECO_BTN_MIN)
            ? zone
            : 0;
    win->deco_press_x = x;
    win->deco_press_y = y;
    win->deco_press_zone = zone;

    if (zone == FDK__DECO_TITLE && win->resizable) {
        /* a second press on the bar within 400 ms toggles maximize */
        uint64_t now = fdk_time_ms();
        double s = deco_scale(win);
        if (now - win->deco_last_click <= 400 &&
            abs(x - win->deco_last_x) <= 6 * s &&
            abs(y - win->deco_last_y) <= 6 * s) {
            win->deco_last_click = 0;
            win->deco_press = false;
            if (fdk__backend->window_maximize)
                fdk__backend->window_maximize(win, !win->maximized);
            return true;
        }
        win->deco_last_click = now;
        win->deco_last_x = x;
        win->deco_last_y = y;
    }
    return true;
}

void fdk__deco_drag_done(fdk_window *win)
{
    win->deco_dragging = false;
    win->deco_press = false;
    win->deco_pressed_btn = 0;
    win->deco_drag_seen_w = win->deco_drag_seen_h = 0; /* per-drag state */
    win->deco_hover = fdk__deco_zone_at(
        win, win->deco_press_x, win->deco_press_y);
    fdk_window_set_cursor(win, zone_cursor(win->deco_hover));
}

void fdk__deco_leave(fdk_window *win)
{
    if (!win->csd)
        return;
    win->deco_hover = FDK__DECO_NONE;
    if (!win->deco_press && !win->deco_dragging)
        fdk_window_set_cursor(win, FDK_CURSOR_DEFAULT);
}

/* --------------------------------------------------------------- paint --- */

/* the chrome's font: the system default at 13 logical px, one instance
 * per process re-fitted when a window of another scale presents */
static fdk_font *deco_font;
static double deco_font_scale;

static void deco_ensure_font(double scale)
{
    if (deco_font && deco_font_scale == scale)
        return;
    if (deco_font)
        fdk_font_destroy(deco_font);
    deco_font = fdk_font_load_default_px(13.0 * scale);
    deco_font_scale = scale;
}

void fdk__deco_shutdown(void)
{
    if (deco_font) {
        fdk_font_destroy(deco_font);
        deco_font = NULL;
    }
    deco_font_scale = 0;
}

/* "…" ends the title when it does not fit the bar: drop whole UTF-8
 * characters from the end until the ellipsis version fits */
static void draw_title(fdk_canvas *cv, const fdk_font *font, int x, int y,
                       int max_w, const char *title, fdk_color color)
{
    if (fdk_text_width(font, title, -1) <= max_w) {
        fdk_canvas_draw_text(cv, font, x, y, title, -1, color);
        return;
    }
    char buf[512];
    size_t len = strlen(title);
    /* keep at most a buffer minus the "…" + NUL. The old clamp
     * (sizeof(buf) - 1) could still leave len on 509..511, where the
     * loop's len + 3 >= sizeof(buf) guard bailed out early — a
     * 509-byte title in a window wide enough to show it degraded to a
     * bare "…" (no overflow, but wrong). */
    if (len > sizeof(buf) - 4)
        len = sizeof(buf) - 4;
    memcpy(buf, title, len);
    while (len > 0) {
        /* back up one UTF-8 character */
        do {
            len--;
        } while (len > 0 && ((unsigned char)buf[len] & 0xC0) == 0x80);
        buf[len] = '\0';
        memcpy(buf + len, "…", 4); /* the 3-byte ellipsis + NUL */
        if (fdk_text_width(font, buf, -1) <= max_w) {
            fdk_canvas_draw_text(cv, font, x, y, buf, -1, color);
            return;
        }
    }
    /* nothing fits: draw the ellipsis alone */
    fdk_canvas_draw_text(cv, font, x, y, "…", -1, color);
}

/* the chrome's look signature: everything the paint depends on. A
 * present repaints the chrome only when this changes or the app drew
 * over the chrome area — an idle title bar costs nothing. */
static uint32_t deco_signature(const fdk_window *win)
{
    uint32_t sig = 2166136261u;
    const char *t = win->title ? win->title : "";
    for (const unsigned char *p = (const unsigned char *)t; *p; p++)
        sig = (sig ^ *p) * 16777619u;
    sig ^= (uint32_t)(win->deco_hover * 131 + win->deco_pressed_btn * 31 +
                      win->maximized * 7 + win->canvas.w * 3 +
                      win->canvas.h * 5);
    return sig ? sig : 1; /* never 0: 0 means "never painted" */
}

uint32_t fdk__deco_signature(const fdk_window *win)
{
    return win->csd ? deco_signature(win) : 0;
}

/* whether any of the rectangles (the app's damage) reaches into the
 * chrome: the title bar, the side strips or the bottom strip */
bool fdk__deco_hits_chrome(const fdk_window *win, const fdk_rect *rects,
                           int n)
{
    if (!win->csd)
        return false;
    int th, ew;
    fdk__deco_metrics(win, &th, &ew);
    int W = win->canvas.w, H = win->canvas.h;
    for (int i = 0; i < n; i++) {
        int x0 = rects[i].x, y0 = rects[i].y;
        int x1 = rects[i].x + rects[i].w, y1 = rects[i].y + rects[i].h;
        if (y0 < th) /* the bar */
            return true;
        if (x0 < ew || x1 > W - ew) /* the side strips */
            return true;
        if (y1 > H - ew) /* the bottom strip */
            return true;
    }
    return false;
}

void fdk__deco_paint(fdk_window *win)
{
    if (!win->csd)
        return;
    fdk_canvas *cv = &win->canvas;
    double s = deco_scale(win);
    int th, ew;
    fdk__deco_metrics(win, &th, &ew);
    int W = cv->w, H = cv->h;
    if (th <= 0 || W <= 0 || H <= 0)
        return;
    win->deco_sig = deco_signature(win);

    fdk_design design;
    fdk_design_current(&design);
    bool themed = design.theme.window_bg == FDK_RGB(0xf6,0xf6,0xf8) ||
                  design.theme.window_bg == FDK_RGB(0,0,0);
    fdk_color header = themed ? design.headerbar : DECO_BG;
    fdk_color title = themed ? design.theme.text : DECO_FG;
    fdk_color edge = themed ? design.theme.border : DECO_EDGE_BG;
    /* the resize strips: left, right, bottom — tiled so they do not
     * overlap (two overlapping marks merge into their bounding box,
     * and left + bottom would box the whole canvas) */
    if (ew > 0) {
        fdk_canvas_fill_rect(cv, 0, th, ew, H - th - ew, edge);
        fdk_canvas_fill_rect(cv, W - ew, th, ew, H - th - ew, edge);
        fdk_canvas_fill_rect(cv, 0, H - ew, W, ew, edge);
    }

    /* the title bar */
    fdk_canvas_fill_rect(cv, 0, 0, W, th, header);
    fdk_canvas_fill_rect(cv, 0, th - s, W, s, themed ? edge : DECO_LINE);

    /* the buttons (min, max, close, left to right): a circular hover
     * pill in each slot, glyphs stroked with the vector engine so they
     * anti-alias like everything else on screen */
    int btn_w = button_width(s);
    double pill_r = 13.0 * s;
    for (int i = 0; i < 3; i++) {
        int zone = i == 0 ? FDK__DECO_BTN_MIN
                   : i == 1 ? FDK__DECO_BTN_MAX
                            : FDK__DECO_BTN_CLOSE;
        double cx = (double)(W - (3 - i) * btn_w) + btn_w / 2.0;
        double cy = th / 2.0;
        bool hover = win->deco_hover == zone;
        bool pressed = win->deco_pressed_btn == zone;
        if (hover || pressed) {
            /* the pill: red on the close button, gray on the others */
            fdk_color pill =
                zone == FDK__DECO_BTN_CLOSE
                    ? (pressed ? DECO_CLOSE_ACTIVE : DECO_CLOSE_HOVER)
                    : themed ? (pressed ? design.theme.widget_bg_active : design.theme.widget_bg_hover)
                             : (pressed ? DECO_ACTIVE : DECO_HOVER);
            fdk_canvas_fill_disc(cv, cx, cy, pill_r, pill);
        }
        fdk_color fg = zone == FDK__DECO_BTN_CLOSE && (hover || pressed)
                           ? FDK_RGB(0xFF, 0xF2, 0xF0)
                           : title;
        fdk_color fg_dim =
            zone == FDK__DECO_BTN_CLOSE && (hover || pressed)
                ? FDK_RGB(0xFF, 0xD9, 0xD6)
                : (themed ? title : DECO_FG_DIM);

        if (zone == FDK__DECO_BTN_MIN) {
            /* —  a bar in the lower third, like every toolkit's */
            fdk_canvas_stroke_line(cv, cx - 4.5 * s, cy + 4 * s,
                                   cx + 4.5 * s, cy + 4 * s, 2.0 * s, fg);
        } else if (zone == FDK__DECO_BTN_MAX) {
            if (!win->maximized) {
                /* □  a rounded sheet */
                fdk_canvas_draw_round_rect(cv, cx - 4.5 * s, cy - 4.5 * s,
                                           9.0 * s, 9.0 * s, 2.0 * s,
                                           1.8 * s, fg);
            } else {
                /* ❐  restore: a front sheet over a back one */
                fdk_canvas_draw_round_rect(cv, cx - 2.0 * s, cy - 4.0 * s,
                                           7.5 * s, 7.5 * s, 1.5 * s,
                                           1.6 * s, fg_dim);
                fdk_canvas_fill_round_rect(cv, cx - 4.5 * s, cy - 1.5 * s,
                                           7.5 * s, 7.5 * s, 1.5 * s,
                                           header);
                fdk_canvas_draw_round_rect(cv, cx - 4.5 * s, cy - 1.5 * s,
                                           7.5 * s, 7.5 * s, 1.5 * s,
                                           1.8 * s, fg);
            }
        } else {
            /* ✕  two round-capped strokes, the diagonal of a square */
            double a = 3.2 * s;
            fdk_canvas_stroke_line(cv, cx - a, cy - a, cx + a, cy + a,
                                   2.0 * s, fg);
            fdk_canvas_stroke_line(cv, cx - a, cy + a, cx + a, cy - a,
                                   2.0 * s, fg);
        }
    }

    /* the title text: centered in the bar, left of the buttons */
    deco_ensure_font(s);
    if (!deco_font)
        return;
    int asc = fdk_font_ascent(deco_font);
    int desc = fdk_font_descent(deco_font);
    int baseline = (th - (asc + desc)) / 2 + asc;
    int btns = 3 * btn_w;
    int left = ew + 10 * s;
    int avail = W - btns - left - 10 * s;
    if (avail > 20 * s) {
        int tw = fdk_text_width(deco_font, win->title, -1);
        int tx = left + (avail - tw > 0 ? (avail - tw) / 2 : 0);
        draw_title(cv, deco_font, tx, baseline, avail, win->title, title);
    }
}
