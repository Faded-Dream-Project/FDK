/*
 * widget_split.c — C: the split pane (two children, a draggable
 * divider) and the label upgrades (wrap, ellipsize, alignment,
 * selectable). The split pane's measure and assign live here; the
 * widget.c switches delegate. Label painting upgrades (wrap/ellipsis)
 * patch the shared LABEL paint case through helpers exported below.
 */
#include "widget_internal.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ split ---- */

void fdk_widget_set_split_position(fdk_widget *w, double fraction)
{
    if (!w || w->type != FDK_W_SPLIT)
        return;
    if (fraction < 0)
        fraction = 0;
    if (fraction > 1)
        fraction = 1;
    w->split_frac = fraction;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
    if (w->handlers.on_change)
        w->handlers.on_change(w, w->user);
}

double fdk_widget_split_position(const fdk_widget *w)
{
    return w && w->type == FDK_W_SPLIT ? w->split_frac : 0.0;
}

/* the divider thickness in px */
#define SPLIT_BAR 6

void fdk__split_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                        int *mh);
void fdk__split_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                        int *mh)
{
    /* natural size: the two panes side by side (or stacked) */
    int w1 = 0, h1 = 0, w2 = 0, h2 = 0;
    if (w->n_children >= 1 && w->children[0]->visible)
        fdk__w_widget_measure(w->children[0], t, &w1, &h1);
    if (w->n_children >= 2 && w->children[1]->visible)
        fdk__w_widget_measure(w->children[1], t, &w2, &h2);
    if (w->vertical) {
        *mw = w1 > w2 ? w1 : w2;
        *mh = h1 + h2 + SPLIT_BAR;
    } else {
        *mw = w1 + w2 + SPLIT_BAR;
        *mh = h1 > h2 ? h1 : h2;
    }
    *mw += w->pad * 2;
    *mh += w->pad * 2;
}

void fdk__split_assign(fdk_widget *w);
void fdk__split_assign(fdk_widget *w)
{
    /* first pane takes frac of the inner size, the divider, then the
     * rest to the second pane */
    int inner_x = w->x + w->pad, inner_y = w->y + w->pad;
    int inner_w = w->w - w->pad * 2, inner_h = w->h - w->pad * 2;
    if (inner_w < SPLIT_BAR * 2 || inner_h < SPLIT_BAR * 2)
        return;
    if (w->n_children < 2) {
        /* one child: it gets everything */
        if (w->n_children == 1)
            fdk__w_layout_assign(w->children[0], inner_x, inner_y,
                                 inner_w, inner_h);
        return;
    }
    int avail = (w->vertical ? inner_h : inner_w) - SPLIT_BAR;
    int first = (int)((double)avail * w->split_frac);
    if (first < 0)
        first = 0;
    if (first > avail)
        first = avail;
    if (w->vertical) {
        fdk__w_layout_assign(w->children[0], inner_x, inner_y, inner_w,
                             first);
        fdk__w_layout_assign(w->children[1], inner_x,
                             inner_y + first + SPLIT_BAR, inner_w,
                             avail - first);
    } else {
        fdk__w_layout_assign(w->children[0], inner_x, inner_y, first,
                             inner_h);
        fdk__w_layout_assign(w->children[1], inner_x + first + SPLIT_BAR,
                             inner_y, avail - first, inner_h);
    }
}

void fdk__split_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t);
void fdk__split_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t)
{
    /* the divider: a bar the pointer drags */
    int inner_x = w->x + w->pad, inner_y = w->y + w->pad;
    int inner_w = w->w - w->pad * 2, inner_h = w->h - w->pad * 2;
    int avail = (w->vertical ? inner_h : inner_w) - SPLIT_BAR;
    int first = (int)((double)avail * w->split_frac);
    if (first < 0)
        first = 0;
    if (first > avail)
        first = avail;
    fdk_color bar = w->hover || w->pressed ? t->accent : t->border;
    if (w->vertical)
        fdk_canvas_fill_rect(cv, inner_x, inner_y + first, inner_w,
                            SPLIT_BAR, bar);
    else
        fdk_canvas_fill_rect(cv, inner_x + first, inner_y, SPLIT_BAR,
                            inner_h, bar);
}

/* the pointer handling: press/drag on the divider, Ctrl+arrows */
bool fdk__split_dispatch(fdk_widget *w, const fdk_event *ev);
bool fdk__split_dispatch(fdk_widget *w, const fdk_event *ev)
{
    if (w->type != FDK_W_SPLIT)
        return false;
    if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down) {
        /* hit the divider? */
        int inner_x = w->x + w->pad, inner_y = w->y + w->pad;
        int inner_w = w->w - w->pad * 2, inner_h = w->h - w->pad * 2;
        int avail = (w->vertical ? inner_h : inner_w) - SPLIT_BAR;
        int first = (int)((double)avail * w->split_frac);
        if (w->vertical) {
            if (ev->as.button.x >= inner_x
                && ev->as.button.x <= inner_x + inner_w
                && ev->as.button.y >= inner_y + first - 4
                && ev->as.button.y <= inner_y + first + SPLIT_BAR + 4) {
                w->pressed = true;
                return true;
            }
        } else {
            if (ev->as.button.y >= inner_y
                && ev->as.button.y <= inner_y + inner_h
                && ev->as.button.x >= inner_x + first - 4
                && ev->as.button.x <= inner_x + first + SPLIT_BAR + 4) {
                w->pressed = true;
                return true;
            }
        }
        return false; /* clicks inside the panes go to their children */
    }
    if (ev->type == FDK_EVENT_POINTER_MOTION && w->pressed) {
        /* the drag follows the pointer */
        int inner_x = w->x + w->pad, inner_y = w->y + w->pad;
        int inner_w = w->w - w->pad * 2, inner_h = w->h - w->pad * 2;
        int avail = (w->vertical ? inner_h : inner_w) - SPLIT_BAR;
        int pos = w->vertical ? ev->as.motion.y - inner_y
                              : ev->as.motion.x - inner_x;
        double frac = avail > 0 ? (double)pos / (double)avail : 0.0;
        fdk_widget_set_split_position(w, frac);
        return true;
    }
    if (ev->type == FDK_EVENT_POINTER_BUTTON && !ev->as.button.down
        && w->pressed) {
        w->pressed = false;
        return true;
    }
    if (ev->type == FDK_EVENT_KEY && ev->as.key.down
        && (ev->as.key.mods & FDK_MOD_CTRL)) {
        double step = 0.05;
        fdk_key sym = ev->as.key.sym;
        if (sym == FDK_KEY_LEFT || sym == FDK_KEY_UP) {
            fdk_widget_set_split_position(w, w->split_frac - step);
            return true;
        }
        if (sym == FDK_KEY_RIGHT || sym == FDK_KEY_DOWN) {
            fdk_widget_set_split_position(w, w->split_frac + step);
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------ label upgrades -- */

void fdk_widget_set_label_wrap(fdk_widget *w, bool wrap)
{
    if (!w || (w->type != FDK_W_LABEL && w->type != FDK_W_RICHTEXT))
        return;
    w->label_wrap = wrap;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
}

void fdk_widget_set_label_ellipsize(fdk_widget *w, bool ellipsize)
{
    if (!w || w->type != FDK_W_LABEL)
        return;
    w->ellipsize = ellipsize;
    fdk__w_mark_dirty(w);
}

void fdk_widget_set_label_align(fdk_widget *w, fdk_align align)
{
    if (!w || (w->type != FDK_W_LABEL && w->type != FDK_W_RICHTEXT
               && w->type != FDK_W_BUTTONBOX))
        return;
    w->label_align = align;
    fdk__w_mark_dirty(w);
}

void fdk_widget_set_label_selectable(fdk_widget *w, bool selectable)
{
    if (!w || w->type != FDK_W_LABEL)
        return;
    w->label_selectable = selectable;
}

/* the wrapped label's natural height: how many lines the text takes
 * at the given width */
int fdk__label_wrapped_lines(fdk_widget *w, fdk_font *f, int width);
int fdk__label_wrapped_lines(fdk_widget *w, fdk_font *f, int width)
{
    if (!f || width <= 0)
        return 1;
    const char *text = w->text;
    if (!*text)
        return 1;
    int lines = 1;
    const char *line = text;
    while (*line) {
        /* word wrap like the textview's: break at spaces, long words
         * anywhere */
        const char *q = line;
        while (*q && *q != '\n'
               && fdk_text_width(f, line, (int)(q - line + 1)) <= width)
            q++;
        if (q == line)
            q = line + 1; /* a too-wide first char still advances */
        lines++;
        line = *q == '\n' ? q + 1 : q;
        if (!*line)
            break;
        if (*(line - 1) != '\n' && *line == ' ')
            line++; /* skip the space we broke at */
    }
    return lines - 1;
}
