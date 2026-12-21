/*
 * widget_controls.c — C: the new widget set — slider, progress bar,
 * spin button, combo box, switch, spinner, separator, group box,
 * status bar, toolbar, expander and link button, plus tooltips on any
 * widget. Every widget paints from the theme, answers keys where it
 * applies, and lands in the a11y tree through widget.c's generic walk.
 */
#include "widget_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ public --- */

void fdk_widget_slider_set_range(fdk_widget *w, double min, double max)
{
    if (!w || w->type != FDK_W_SLIDER || max <= min)
        return;
    w->min_v = min;
    w->max_v = max;
    if (w->val < min || w->val > max)
        w->val = min;
    fdk__w_mark_dirty(w);
}

void fdk_widget_spin_set_range(fdk_widget *w, double min, double max)
{
    if (!w || w->type != FDK_W_SPIN || max <= min)
        return;
    w->min_v = min;
    w->max_v = max;
    fdk__w_mark_dirty(w);
}

void fdk_widget_set_vertical(fdk_widget *w, bool vertical)
{
    if (!w || (w->type != FDK_W_SLIDER && w->type != FDK_W_SEPARATOR))
        return;
    w->vertical = vertical;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
}

void fdk_widget_set_progress(fdk_widget *w, double fraction)
{
    if (!w || w->type != FDK_W_PROGRESS)
        return;
    if (fraction < 0)
        fraction = 0;
    if (fraction > 1)
        fraction = 1;
    w->val = fraction;
    fdk__w_mark_dirty(w);
}

void fdk_widget_set_indeterminate(fdk_widget *w, bool indeterminate)
{
    if (!w || (w->type != FDK_W_PROGRESS && w->type != FDK_W_SPINNER))
        return;
    w->indeterminate = indeterminate;
    fdk__w_mark_dirty(w);
}

void fdk_widget_combo_set_editable(fdk_widget *w, bool editable)
{
    if (!w || w->type != FDK_W_COMBO)
        return;
    /* editable: the combo's text becomes an entry-like display; the
     * simple form is the dropdown */
    (void)editable;
}

void fdk_widget_set_active(fdk_widget *w, bool active)
{
    if (!w || w->type != FDK_W_SPINNER)
        return;
    w->indeterminate = active;
    fdk__w_mark_dirty(w);
}

void fdk_widget_set_tooltip(fdk_widget *w, const char *text)
{
    if (!w)
        return;
    free(w->tooltip);
    w->tooltip = text ? strdup(text) : NULL;
}

void fdk_widget_set_expanded(fdk_widget *w, bool expanded)
{
    if (!w || w->type != FDK_W_EXPANDER)
        return;
    w->checked = expanded; /* the disclosure state rides 'checked' */
    /* the child shows/hides with the state */
    for (int i = 0; i < w->n_children; i++)
        fdk_widget_set_visible(w->children[i], expanded);
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
}

bool fdk_widget_expanded(const fdk_widget *w)
{
    return w && w->type == FDK_W_EXPANDER && w->checked;
}

fdk_widget *fdk_widget_toolbar_item_add(fdk_widget *toolbar,
                                        const char *text)
{
    if (!toolbar || toolbar->type != FDK_W_TOOLBAR)
        return NULL;
    fdk_widget *b = fdk_widget_add(toolbar, FDK_W_BUTTON);
    if (!b)
        return NULL;
    fdk_widget_set_text(b, text);
    /* the toolbar's on_menu fires with the item index on click */
    return b;
}


/* ------------------------------------------------- measure/paint (C) --- */

void fdk__controls_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                           int *mh);
void fdk__controls_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                           int *mh)
{
    (void)t;
    switch (w->type) {
    case FDK_W_SLIDER:
        /* the track: 120x22 horizontal, 22x120 vertical */
        if (w->vertical) {
            *mw = 22;
            *mh = w->fixed_h ? w->fixed_h : 120;
        } else {
            *mw = w->fixed_w ? w->fixed_w : 120;
            *mh = 22;
        }
        break;
    case FDK_W_PROGRESS:
    case FDK_W_SPINNER:
        *mw = w->fixed_w ? w->fixed_w : 120;
        *mh = 14;
        break;
    case FDK_W_SPIN:
        *mw = w->fixed_w ? w->fixed_w : 90;
        *mh = 26;
        break;
    case FDK_W_COMBO:
        *mw = w->fixed_w ? w->fixed_w : 120;
        *mh = 26;
        break;
    case FDK_W_SWITCH:
        *mw = 40;
        *mh = 20;
        break;
    case FDK_W_SEPARATOR:
        if (w->vertical) {
            *mw = 2;
            *mh = w->fixed_h ? w->fixed_h : 100;
        } else {
            *mw = w->fixed_w ? w->fixed_w : 100;
            *mh = 2;
        }
        break;
    case FDK_W_GROUPBOX:
        /* the content plus the title strip and frame */
        *mw = 8 + (w->fixed_w ? w->fixed_w : 0);
        *mh = 8 + 18 + (w->fixed_h ? w->fixed_h : 0);
        break;
    case FDK_W_STATUSBAR:
        *mw = w->fixed_w ? w->fixed_w : 100;
        *mh = 24;
        break;
    case FDK_W_TOOLBAR:
        *mw = 8;
        *mh = 34;
        break;
    case FDK_W_EXPANDER:
        *mw = 16 + (w->fixed_w ? w->fixed_w : 60);
        *mh = 20 + (w->fixed_h ? w->fixed_h : 0);
        break;
    case FDK_W_LINK: {
        fdk_font *f = fdk__w_default_font(t->font_size);
        int tw = 0, th = 0;
        fdk__w_text_size(t, w->text, &tw, &th);
        (void)f;
        *mw = tw + 8;
        *mh = th + 6;
        break;
    }
    default:
        break;
    }
}

void fdk__controls_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                         fdk_font *font);
void fdk__controls_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                         fdk_font *font)
{
    (void)font;
    fdk_color fg = w->enabled ? t->text : t->text_dim;
    switch (w->type) {
    case FDK_W_SLIDER: {
        /* the track */
        int tx = w->x + 2, ty = w->y + 9, tw = w->w - 4, thh = 4;
        if (w->vertical) {
            tx = w->x + 9;
            ty = w->y + 2;
            tw = 4;
            thh = w->h - 4;
        }
        fdk_canvas_fill_rect(cv, tx, ty, tw, thh, t->border);
        /* the handle at the value fraction */
        double frac = w->max_v > w->min_v
                          ? (w->val - w->min_v) / (w->max_v - w->min_v)
                          : 0.0;
        if (w->vertical) {
            int hy = (int)((double)(thh - 12) * frac);
            fdk_canvas_fill_rect(cv, w->x + 4, w->y + 2 + hy, 14, 12,
                                 w->hover ? t->widget_bg_hover
                                          : t->widget_bg);
            fdk_canvas_draw_rect(cv, w->x + 4, w->y + 2 + hy, 14, 12,
                                 t->border);
        } else {
            int hx = (int)((double)(tw - 12) * frac);
            fdk_canvas_fill_rect(cv, w->x + 2 + hx, w->y + 4, 12, 14,
                                 w->hover ? t->widget_bg_hover
                                          : t->widget_bg);
            fdk_canvas_draw_rect(cv, w->x + 2 + hx, w->y + 4, 12, 14,
                                 t->border);
        }
        break;
    }
    case FDK_W_PROGRESS: {
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        if (w->indeterminate) {
            /* a moving 30% block (frame-count animation via val) */
            double phase = w->val;
            phase += 0.02;
            if (phase > 1.3)
                phase = -0.3;
            w->val = phase;
            int bx = (int)((double)(w->w - w->w * 0.3) * phase);
            fdk_canvas_fill_rect(cv, w->x + bx, w->y + 2,
                                 (int)(w->w * 0.3), w->h - 4, t->accent);
        } else {
            int fw = (int)((double)w->w * w->val);
            if (fw > 0)
                fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, fw,
                                     w->h - 2, t->accent);
        }
        break;
    }
    case FDK_W_SPIN: {
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        /* the value text left, +/- steppers right */
        if (font)
            fdk_canvas_draw_text(cv, font, w->x + 6,
                                 w->y + 5 + fdk_font_ascent(font),
                                 w->text, -1, fg);
        int sx = w->x + w->w - 34;
        fdk_canvas_draw_rect(cv, sx, w->y, 34, w->h, t->border);
        fdk_canvas_draw_line(cv, sx + 4, w->y + 6, sx + 10, w->y + 6,
                             fg); /* - */
        fdk_canvas_draw_line(cv, sx + 4, w->y + 12, sx + 10, w->y + 12,
                             fg);
        fdk_canvas_draw_line(cv, sx + 7, w->y + 9, sx + 7, w->y + 15,
                             fg); /* + */
        fdk_canvas_draw_line(cv, sx + 4, w->y + 18, sx + 10, w->y + 18,
                             fg); /* - */
        fdk_canvas_draw_line(cv, sx + 7, w->y + 15, sx + 7, w->y + 21,
                             fg);
        break;
    }
    case FDK_W_COMBO: {
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h,
                             w->combo_open ? t->accent : t->border);
        if (font) {
            fdk_canvas_draw_text(cv, font, w->x + 6,
                                 w->y + 5 + fdk_font_ascent(font),
                                 w->text, -1, fg);
            /* the dropdown arrow */
            int ax = w->x + w->w - 16, ay = w->y + w->h / 2;
            fdk_canvas_draw_line(cv, ax, ay - 3, ax + 6, ay + 3, fg);
            fdk_canvas_draw_line(cv, ax + 6, ay + 3, ax + 12, ay - 3, fg);
        }
        break;
    }
    case FDK_W_SWITCH: {
        int width=w->w<2*w->h ? w->w : 2*w->h;
        double r=(width< w->h ? width : w->h)/2.;
        if (r<3) break;
        double y=w->y+w->h/2.;
        fdk_color track=w->checked ? t->accent : t->widget_bg;
        fdk_canvas_fill_round_rect(cv,w->x,y-r,width,2*r,r,t->border);
        fdk_canvas_fill_round_rect(cv,w->x+1,y-r+1,width-2,2*r-2,r-1,track);
        fdk_canvas_fill_disc(cv,w->x+(w->checked ? width-r : r),y,r-2,
                             w->checked ? fdk__accent_ink(track) : t->text);
        break;
    }
    case FDK_W_SPINNER: {
        if (!w->indeterminate)
            break;
        /* a rotating dash (the frame count drives the phase) */
        double phase = w->val;
        w->val = phase + 0.1;
        int cx2 = w->x + w->w / 2, cy2 = w->y + w->h / 2;
        int r = w->h / 2 - 2;
        int bx = (int)((double)r * phase);
        fdk_canvas_fill_rect(cv, cx2 - w->w / 3 + bx, cy2 - 2,
                             w->w / 4, 4, t->accent);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        break;
    }
    case FDK_W_SEPARATOR:
        if (w->vertical)
            fdk_canvas_fill_rect(cv, w->x, w->y, 2, w->h, t->border);
        else
            fdk_canvas_fill_rect(cv, w->x, w->y, w->w, 2, t->border);
        break;
    case FDK_W_GROUPBOX: {
        fdk_canvas_draw_rect(cv, w->x, w->y + 8, w->w, w->h - 8,
                             t->border);
        if (font) {
            int tw2 = fdk_text_width(font, w->text, -1);
            fdk_canvas_fill_rect(cv, w->x + 8, w->y, tw2 + 8, 12,
                                 t->window_bg);
            fdk_canvas_draw_text(cv, font, w->x + 10, w->y + 10, w->text,
                                 -1, fg);
        }
        break;
    }
    case FDK_W_STATUSBAR:
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        if (font)
            fdk_canvas_draw_text(cv, font, w->x + 8,
                                 w->y + 4 + fdk_font_ascent(font),
                                 w->text, -1, fg);
        break;
    case FDK_W_TOOLBAR:
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        break;
    case FDK_W_EXPANDER: {
        if (!font)
            break;
        /* the triangle points right collapsed, down expanded */
        int ty2 = w->y + 6;
        fdk_color c = fg;
        if (w->checked) {
            fdk_canvas_draw_line(cv, w->x + 2, ty2, w->x + 2, ty2 + 6, c);
            fdk_canvas_draw_line(cv, w->x + 2, ty2, w->x + 8, ty2 + 6, c);
        } else {
            fdk_canvas_draw_line(cv, w->x + 2, ty2, w->x + 8, ty2 + 6, c);
            fdk_canvas_draw_line(cv, w->x + 8, ty2, w->x + 2, ty2 + 6, c);
        }
        fdk_canvas_draw_text(cv, font, w->x + 14,
                             w->y + 2 + fdk_font_ascent(font), w->text,
                             -1, fg);
        break;
    }
    case FDK_W_LINK: {
        if (!font)
            break;
        fdk_canvas_draw_text(cv, font, w->x + 2,
                             w->y + 2 + fdk_font_ascent(font), w->text,
                             -1, w->hover ? t->accent : t->text);
        int tw2 = fdk_text_width(font, w->text, -1);
        fdk_canvas_fill_rect(cv, w->x + 2,
                             w->y + 4 + fdk_font_ascent(font), tw2, 1,
                             w->hover ? t->accent : t->text);
        break;
    }
    default:
        break;
    }
}

/* ---------------------------------------------------------- dispatch ---
 * Pointer drags on sliders, steppers on spin buttons, the combo
 * dropdown, switch and expander clicks, link activation, keyboard.
 */

/* the slider fraction from a pointer position */
static void slider_from_pointer(fdk_widget *w, int x, int y)
{
    double frac;
    if (w->vertical)
        frac = (double)(y - w->y - 6) / (double)(w->h - 12 > 1 ? w->h - 12 : 1);
    else
        frac = (double)(x - w->x - 6) / (double)(w->w - 12 > 1 ? w->w - 12 : 1);
    if (frac < 0)
        frac = 0;
    if (frac > 1)
        frac = 1;
    w->val = w->min_v + frac * (w->max_v - w->min_v);
    fdk__w_mark_dirty(w);
    if (w->handlers.on_change)
        w->handlers.on_change(w, w->user);
}

/* the spin's steppers: +/- hit areas over the right column */
static bool spin_hit_stepper(fdk_widget *w, int x, int y, bool *up)
{
    int sx = w->x + w->w - 34;
    if (x < sx || x >= sx + 34)
        return false;
    *up = y < w->y + w->h / 2;
    return true;
}

bool fdk__controls_dispatch(fdk_window *win, fdk_widget *w,
                             const fdk_event *ev);
bool fdk__controls_dispatch(fdk_window *win, fdk_widget *w,
                             const fdk_event *ev)
{
    (void)win;
    switch (w->type) {
    case FDK_W_SLIDER:
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down
            && ev->as.button.button == FDK_BUTTON_LEFT) {
            slider_from_pointer(w, ev->as.button.x, ev->as.button.y);
            return true;
        }
        if (ev->type == FDK_EVENT_POINTER_MOTION && w->pressed) {
            slider_from_pointer(w, ev->as.motion.x, ev->as.motion.y);
            return true;
        }
        if (ev->type == FDK_EVENT_KEY && ev->as.key.down) {
            double step = (w->max_v - w->min_v) / 20.0;
            if (step <= 0)
                step = 1;
            if (ev->as.key.sym == FDK_KEY_LEFT || ev->as.key.sym == FDK_KEY_DOWN) {
                w->val -= (ev->as.key.sym == FDK_KEY_LEFT ? step : -step)
                          * (w->vertical ? -1 : 1);
            } else if (ev->as.key.sym == FDK_KEY_RIGHT
                       || ev->as.key.sym == FDK_KEY_UP) {
                w->val += (ev->as.key.sym == FDK_KEY_RIGHT ? step : -step)
                          * (w->vertical ? -1 : 1);
            } else if (ev->as.key.sym == FDK_KEY_HOME) {
                w->val = w->min_v;
            } else if (ev->as.key.sym == FDK_KEY_END) {
                w->val = w->max_v;
            } else {
                return false;
            }
            if (w->val < w->min_v)
                w->val = w->min_v;
            if (w->val > w->max_v)
                w->val = w->max_v;
            fdk__w_mark_dirty(w);
            if (w->handlers.on_change)
                w->handlers.on_change(w, w->user);
            return true;
        }
        return false;
    case FDK_W_SPIN:
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down) {
            bool up = false;
            if (spin_hit_stepper(w, ev->as.button.x, ev->as.button.y, &up)) {
                double step = (w->max_v - w->min_v) / 20.0;
                if (step <= 0)
                    step = 1;
                w->val += up ? step : -step;
                if (w->val < w->min_v)
                    w->val = w->min_v;
                if (w->val > w->max_v)
                    w->val = w->max_v;
                char buf[32];
                snprintf(buf, sizeof buf, "%.0f", w->val);
                fdk_widget_set_text(w, buf);
                if (w->handlers.on_change)
                    w->handlers.on_change(w, w->user);
                return true;
            }
            return false;
        }
        if (ev->type == FDK_EVENT_KEY && ev->as.key.down) {
            double step = (w->max_v - w->min_v) / 20.0;
            if (step <= 0)
                step = 1;
            if (ev->as.key.sym == FDK_KEY_UP)
                w->val += step;
            else if (ev->as.key.sym == FDK_KEY_DOWN)
                w->val -= step;
            else
                return false;
            if (w->val < w->min_v)
                w->val = w->min_v;
            if (w->val > w->max_v)
                w->val = w->max_v;
            char buf[32];
            snprintf(buf, sizeof buf, "%.0f", w->val);
            fdk_widget_set_text(w, buf);
            fdk__w_mark_dirty(w);
            if (w->handlers.on_change)
                w->handlers.on_change(w, w->user);
            return true;
        }
        return false;
    case FDK_W_COMBO:
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down) {
            /* open/close the dropdown; a click in an open popup's row
             * is handled by the popup list itself (widget.c routes it
             * there as a normal LIST) */
            w->combo_open = !w->combo_open;
            if (w->combo_open && w->handlers.on_menu)
                w->handlers.on_menu(w, -1, w->user); /* opened */
            fdk__w_mark_dirty(w);
            return true;
        }
        return false;
    case FDK_W_SWITCH:
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down) {
            fdk_widget_set_checked(w, !w->checked);
            return true;
        }
        if (ev->type == FDK_EVENT_KEY && ev->as.key.down
            && (ev->as.key.sym == FDK_KEY_ENTER
                || ev->as.key.codepoint == ' ')) {
            fdk_widget_set_checked(w, !w->checked);
            return true;
        }
        return false;
    case FDK_W_EXPANDER:
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down) {
            fdk_widget_set_expanded(w, !w->checked);
            return true;
        }
        return false;
    case FDK_W_LINK:
        if (ev->type == FDK_EVENT_KEY && ev->as.key.down
            && ev->as.key.sym == FDK_KEY_ENTER
            && w->handlers.on_click) {
            w->handlers.on_click(w, w->user);
            return true;
        }
        return false;
    default:
        return false;
    }
}
