/*
 * widget_layout.c — A3's layout additions: the OVERLAY (stack) and
 * FLOW (wrap) containers' measure/assign, and the per-child layout
 * setters (margin, min/max, expand weight, scrolled viewport).
 *
 * OVERLAY: every child is assigned the container's full inner rect
 * (children layer over each other, last added on top). A child with a
 * fixed size keeps it (centered), which is how badges on images or
 * floating panels are built.
 *
 * FLOW: children flow left-to-right into rows, wrapping at the
 * container's width like text; the height grows by the tallest child
 * of each row. DIR_H/DIR_V on the flow container sets the flow axis.
 *
 * ScrolledContainer: fdk_widget_set_scrolled(container, true) turns a
 * container into a viewport: its content is laid out to the content
 * size (not the viewport), an inner scroll offset shifts painting
 * and hit-testing, and wheel events scroll it. Built-in scrollbars
 * appear when the content is larger than the viewport.
 */
#include "widget_internal.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- overlay --- */

void fdk__overlay_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                          int *mh);
void fdk__overlay_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                          int *mh)
{
    /* natural size: the widest + tallest child (the stack's content) */
    int maxw = 0, maxh = 0;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (c->abs || !c->visible)
            continue;
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = c->fixed_w;
        if (c->fixed_h > 0)
            ch = c->fixed_h;
        if (cw > maxw)
            maxw = cw;
        if (ch > maxh)
            maxh = ch;
    }
    *mw = maxw + w->pad * 2;
    *mh = maxh + w->pad * 2;
}

void fdk__overlay_assign(fdk_widget *w);
void fdk__overlay_assign(fdk_widget *w)
{
    fdk_theme t;
    {
        widget_win *ws = fdk__w_wstate(w->win);
        if (!ws)
            return;
        t = fdk__w_theme_of(ws);
    }
    /* every child gets the full inner rect (fixed sizes centered) */
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible)
            continue;
        int cw = 0, ch = 0;
        if (c->abs) { /* absolute children keep their position */
            fdk__w_layout_assign(c, c->x, c->y, c->fixed_w, c->fixed_h);
            continue;
        }
        fdk__w_widget_measure(c, &t, &cw, &ch);
        int aw = w->w - w->pad * 2;
        int ah = w->h - w->pad * 2;
        if (c->fixed_w > 0 && c->fixed_w < aw)
            aw = c->fixed_w;
        if (c->fixed_h > 0 && c->fixed_h < ah)
            ah = c->fixed_h;
        fdk__w_layout_assign(c, w->x + w->pad + (w->w - w->pad * 2 - aw) / 2,
                      w->y + w->pad, aw, ah);
    }
}

/* ---------------------------------------------------------------- flow --- */

void fdk__flow_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                       int *mh);
void fdk__flow_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                       int *mh)
{
    /* natural: one row of everything (the wrap point is the assigned
     * width; the height then wraps at assign time) */
    int total = 0, tallest = 0;
    widget_win *ws = fdk__w_wstate(w->win);
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (c->abs || !c->visible)
            continue;
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0) /* the assign honours them too */
            cw = fdk__w_fix_px(c->fixed_w, ws ? ws->scale : 1.0);
        if (c->fixed_h > 0)
            ch = fdk__w_fix_px(c->fixed_h, ws ? ws->scale : 1.0);
        total += cw + w->spacing;
        if (ch > tallest)
            tallest = ch;
    }
    *mw = total > w->spacing ? total - w->spacing + w->pad * 2
                              : w->pad * 2;
    *mh = tallest + w->pad * 2;
}

void fdk__flow_assign(fdk_widget *w);
void fdk__flow_assign(fdk_widget *w)
{
    fdk_theme t;
    {
        widget_win *ws = fdk__w_wstate(w->win);
        if (!ws)
            return;
        t = fdk__w_theme_of(ws);
    }
    /* wrap children into rows at the current width (the DIR axis
     * chooses horizontal rows or vertical columns) */
    int avail = w->w - w->pad * 2;
    int x = w->x + w->pad, y = w->y + w->pad;
    int row_h = 0;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible || c->abs)
            continue;
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, &t, &cw, &ch);
        /* a fixed size wins over the measured one, as in the assign
         * below (otherwise the next child would sit over it) */
        double sc = fdk__w_wstate(w->win) ? fdk__w_wstate(w->win)->scale : 1.0;
        if (c->fixed_w > 0)
            cw = fdk__w_fix_px(c->fixed_w, sc);
        if (c->fixed_h > 0)
            ch = fdk__w_fix_px(c->fixed_h, sc);
        if (x > w->x + w->pad && x + cw > w->x + w->pad + avail) {
            x = w->x + w->pad;      /* wrap to the next row */
            y += row_h + w->spacing;
            row_h = 0;
        }
        fdk__w_layout_assign(c, x, y, cw, ch);
        x += cw + w->spacing;
        if (ch > row_h)
            row_h = ch;
    }
}

/* ------------------------------------------------------ public setters --- */

void fdk_widget_set_margin(fdk_widget *w, int pixels)
{
    if (!w || pixels < 0)
        return;
    w->margin = pixels;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
}

void fdk_widget_set_min_size(fdk_widget *w, int width, int height)
{
    if (!w)
        return;
    w->min_w = width > 0 ? width : 0;
    w->min_h = height > 0 ? height : 0;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
}

void fdk_widget_set_max_size(fdk_widget *w, int width, int height)
{
    if (!w)
        return;
    w->max_w = width > 0 ? width : 0;
    w->max_h = height > 0 ? height : 0;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
}

void fdk_widget_set_expand_weight(fdk_widget *w, int weight)
{
    if (!w || weight < 0)
        return;
    w->expand_weight = weight;
    if (weight > 0)
        w->expand = false; /* the weight carries the expansion now */
    fdk__w_layout_root(w->win);
}

void fdk_widget_set_scrolled(fdk_widget *container, bool scrolled)
{
    if (!container || container->type != FDK_W_CONTAINER)
        return;
    container->scrolled = scrolled;
    fdk__w_mark_dirty(container);
    fdk__w_layout_root(container->win);
}
