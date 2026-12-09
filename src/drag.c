/*
 * FDK — the CSD drag geometry, shared by the backends that drive the
 * window themselves (X11 without a window manager, Win32 always): one
 * place computes the rect every pointer position implies, with the
 * minimum-size clamps and the pinned-opposite-corner rule, so the two
 * backends cannot drift apart again.
 *
 * fdk__drag_reconfigured() is the second half: while a backend owns the
 * pointer in its nested drag loop the application's event loop is
 * blocked, yet the window is being resized under it — the canvas is
 * reallocated and a RESIZE event queued that nobody pumps. The drag
 * loop calls this after each geometry change: it pushes the queued
 * platform events through the same handler the main loop uses, then
 * repaints the whole canvas through the present path, so the window
 * tracks the frame live during the resize instead of catching up (or
 * stretching stale pixels) when the button is released.
 */
#include "fdk_internal.h"

#include <string.h>

void fdk__drag_begin(fdk__drag *d, const fdk_window *win, fdk__deco_action act)
{
    memset(d, 0, sizeof(*d));
    d->act = act;
    d->press_root_x = win->deco_press_root_x;
    d->press_root_y = win->deco_press_root_y;
    d->base_w = win->canvas.w;
    d->base_h = win->canvas.h;
    /* min_w/min_h are the app's content minimum; the chrome adds its
     * strips (the caller adds any WM frame it must respect) */
    int th, ew;
    fdk__deco_metrics(win, &th, &ew);
    d->min_w = (win->min_w > 0 ? win->min_w : 1) + 2 * ew;
    d->min_h = (win->min_h > 0 ? win->min_h : 1) + th + ew;
    /* base_x/base_y are the backend's to fill: it knows the frame's
     * position, the core only knows pixels */
}

void fdk__drag_rect(const fdk__drag *d, int ptr_x, int ptr_y, int *x, int *y,
                    int *w, int *h)
{
    int dx = ptr_x - d->press_root_x, dy = ptr_y - d->press_root_y;
    int nx = d->base_x, ny = d->base_y, nw = d->base_w, nh = d->base_h;
    switch (d->act) {
    case FDK__DECO_ACT_MOVE:
        nx = d->base_x + dx;
        ny = d->base_y + dy;
        break;
    case FDK__DECO_ACT_RESIZE_NW:
        nx = d->base_x + dx;
        ny = d->base_y + dy;
        nw = d->base_w - dx;
        nh = d->base_h - dy;
        break;
    case FDK__DECO_ACT_RESIZE_N:
        ny = d->base_y + dy;
        nh = d->base_h - dy;
        break;
    case FDK__DECO_ACT_RESIZE_NE:
        ny = d->base_y + dy;
        nh = d->base_h - dy;
        nw = d->base_w + dx;
        break;
    case FDK__DECO_ACT_RESIZE_E:
        nw = d->base_w + dx;
        break;
    case FDK__DECO_ACT_RESIZE_SE:
        nw = d->base_w + dx;
        nh = d->base_h + dy;
        break;
    case FDK__DECO_ACT_RESIZE_S:
        nh = d->base_h + dy;
        break;
    case FDK__DECO_ACT_RESIZE_SW:
        nx = d->base_x + dx;
        nw = d->base_w - dx;
        nh = d->base_h + dy;
        break;
    case FDK__DECO_ACT_RESIZE_W:
        nx = d->base_x + dx;
        nw = d->base_w - dx;
        break;
    default:
        break;
    }
    if (d->act != FDK__DECO_ACT_MOVE) {
        if (nw < d->min_w)
            nw = d->min_w;
        if (nh < d->min_h)
            nh = d->min_h;
        /* an edge pinned to the window's opposite corner keeps it
         * there when the size clamps to the minimum: the left edges
         * (NW, W, SW) pin x, the top edges (NW, N, NE) pin y — SW and
         * NE pin one axis while the other grows */
        switch (d->act) {
        case FDK__DECO_ACT_RESIZE_NW:
            nx = d->base_x + d->base_w - nw;
            ny = d->base_y + d->base_h - nh;
            break;
        case FDK__DECO_ACT_RESIZE_SW:
            nx = d->base_x + d->base_w - nw;
            break;
        case FDK__DECO_ACT_RESIZE_W:
            nx = d->base_x + d->base_w - nw;
            break;
        case FDK__DECO_ACT_RESIZE_NE:
            ny = d->base_y + d->base_h - nh;
            break;
        case FDK__DECO_ACT_RESIZE_N:
            ny = d->base_y + d->base_h - nh;
            break;
        default:
            break; /* E, SE, S: the top-left corner is the anchor */
        }
    }
    if (x)
        *x = nx;
    if (y)
        *y = ny;
    if (w)
        *w = nw;
    if (h)
        *h = nh;
}

bool fdk__drag_reconfigured(fdk_window *win)
{
    if (!win || !fdk__backend)
        return false;
    /* The backend's drag loop dispatched the configure/size events
     * itself (the app's loop is blocked inside the drag); the canvas
     * was reallocated by fdk__window_resized and a RESIZE event sits
     * queued for the app. Present only a size the loop has not shown
     * yet, so one drag step costs one present. */
    if (win->canvas.w == win->deco_drag_seen_w &&
        win->canvas.h == win->deco_drag_seen_h)
        return false;
    win->deco_drag_seen_w = win->canvas.w;
    win->deco_drag_seen_h = win->canvas.h;
    /* The fresh canvas is marked all-damaged; a widget tree repaints
     * its new layout (the app loop is blocked inside the drag, so its
     * own frame call cannot run), the chrome goes over it, and the
     * whole window present makes the frame track the resize live. A
     * custom canvas keeps its top-left pixels; its own loop redraws
     * when it resumes and pumps the queued RESIZE event. */
    fdk__widgets_resize(win);
    fdk__deco_paint(win);
    fdk_window_present(win);
    return true;
}
