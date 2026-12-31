/*
 * widget_input.c — the input widgets of the widget set's second batch:
 * the dial, the range slider and the key sequence editor. The dial is
 * a knob over a range swept over 270 degrees, turned by dragging it up
 * and down or with the arrow keys; the range slider has two handles on
 * the slider's track, the one a press lands nearest follows the
 * pointer; the key sequence editor shows a shortcut and records the
 * next key press as a new one.
 *
 * The low value of a range slider is w->val and its high value lives in
 * the widget's input state (w->inp), as the key sequence's modifiers,
 * key and codepoint do.
 */
#include "widget_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct fdk_input {
    double high;        /* range slider: the high value */
    int handle;         /* range slider: the handle being dragged (0/1) */
    uint32_t mods;      /* key sequence */
    fdk_key key;
    uint32_t codepoint;
    bool recording;     /* key sequence: waiting for a key */
    int drag_x;         /* table: where a column resize started */
} fdk_input;

static fdk_input *inp_of(const fdk_widget *w)
{
    if (!w || !w->inp)
        return NULL;
    return w->inp;
}

static fdk_input *inp_new(fdk_widget *w)
{
    if (w->inp)
        return w->inp;
    fdk_input *in = calloc(1, sizeof *in);
    if (!in)
        return NULL;
    in->high = w->type == FDK_W_RANGESLIDER ? 1.0 : 0.0;
    w->inp = in;
    return in;
}

void fdk__input_destroy(fdk_widget *w);
void fdk__input_destroy(fdk_widget *w)
{
    free(w->inp);
    w->inp = NULL;
}

static double clamp_range(const fdk_widget *w, double v)
{
    double lo = w->min_v, hi = w->max_v > w->min_v ? w->max_v : w->min_v + 1;
    return v < lo ? lo : v > hi ? hi : v;
}

static double range_span(const fdk_widget *w)
{
    return w->max_v > w->min_v ? w->max_v - w->min_v : 1.0;
}

/* ---------------------------------------------------------------- dial */

void fdk_widget_dial_set_value(fdk_widget *w, double value)
{
    if (!w || w->type != FDK_W_DIAL)
        return;
    w->val = clamp_range(w, value);
    fdk__w_mark_dirty(w);
}

double fdk_widget_dial_value(const fdk_widget *w)
{
    return w && w->type == FDK_W_DIAL ? w->val : 0.0;
}

/* the knob's angle: a quarter turn open at the bottom, 270 degrees */
static double dial_angle(double frac)
{
    return -135.0 + 270.0 * frac; /* degrees, 0 = up, clockwise */
}

static void dial_point(fdk_widget *w, double deg, double r, double *x, double *y)
{
    double a = deg * M_PI / 180.0;
    *x = w->x + w->w / 2.0 + r * sin(a);
    *y = w->y + w->h / 2.0 - r * cos(a);
}

static void dial_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t)
{
    double r = (w->w < w->h ? w->w : w->h) / 2.0 - 2;
    if (r < 4)
        return;
    double cx = w->x + w->w / 2.0, cy = w->y + w->h / 2.0;
    double frac = (w->val - w->min_v) / range_span(w);
    bool focused = fdk__w_wstate(w->win) && fdk__w_wstate(w->win)->focus == w;
    fdk_canvas_fill_circle(cv, (int)cx, (int)cy, (int)r,
                           w->pressed ? t->widget_bg_active
                                      : w->hover ? t->widget_bg_hover : t->widget_bg);
    fdk_canvas_draw_circle(cv, (int)cx, (int)cy, (int)r,
                           focused ? t->accent : t->border);
    /* the swept part of the rim, then the pointer */
    double deg = dial_angle(frac);
    double px0, py0, px1, py1;
    dial_point(w, -135.0, r - 1.5, &px0, &py0);
    for (int i = 1; frac > 0 && i <= 24; i++) {
        double d = -135.0 + (deg + 135.0) * i / 24.0;
        dial_point(w, d, r - 1.5, &px1, &py1);
        fdk_canvas_draw_line(cv, (int)px0, (int)py0, (int)px1, (int)py1, t->accent);
        px0 = px1;
        py0 = py1;
    }
    dial_point(w, deg, r * 0.35, &px0, &py0);
    dial_point(w, deg, r * 0.85, &px1, &py1);
    fdk_canvas_draw_line(cv, (int)px0, (int)py0, (int)px1, (int)py1, t->text);
}

/* the dial follows a vertical drag: 150 px sweep the whole range */
static void dial_from_drag(fdk_widget *w, int dy)
{
    fdk_widget_dial_set_value(w, w->val - dy * range_span(w) / 150.0);
}

/* -------------------------------------------------------- range slider */

void fdk_widget_range_set(fdk_widget *w, double low, double high)
{
    if (!w || w->type != FDK_W_RANGESLIDER)
        return;
    fdk_input *in = inp_new(w);
    if (!in)
        return;
    w->val = clamp_range(w, low);
    in->high = clamp_range(w, high);
    if (in->high < w->val)
        in->high = w->val;
    fdk__w_mark_dirty(w);
}

void fdk_widget_range_get(const fdk_widget *w, double *low, double *high)
{
    if (low)
        *low = 0;
    if (high)
        *high = 0;
    fdk_input *in = w && w->type == FDK_W_RANGESLIDER ? inp_of(w) : NULL;
    if (!in) { /* untouched: the whole range */
        if (low && w)
            *low = w->val;
        if (high && w)
            *high = w->max_v;
        return;
    }
    if (low)
        *low = w->val;
    if (high)
        *high = in->high;
}

/* the x of a value on the track */
static int range_x(const fdk_widget *w, double v)
{
    return w->x + 6 + (int)((double)(w->w - 12) * (v - w->min_v) / range_span(w));
}

static double range_at(const fdk_widget *w, int x)
{
    return clamp_range(w, w->min_v + (double)(x - w->x - 6) * range_span(w) / (w->w - 12));
}

static void range_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t)
{
    fdk_input *in = inp_of(w);
    double hi = in ? in->high : w->val;
    int ty = w->y + w->h / 2 - 2;
    fdk_canvas_fill_rect(cv, w->x + 2, ty, w->w - 4, 4, t->border);
    int lx = range_x(w, w->val), hx = range_x(w, hi);
    if (hx > lx)
        fdk_canvas_fill_rect(cv, lx, ty, hx - lx, 4, t->accent);
    for (int h = 0; h < 2; h++) {
        int hx_pos = h ? hx : lx;
        bool active = w->pressed && in && in->handle == h;
        fdk_canvas_fill_rect(cv, hx_pos - 6, ty - 5, 12, 14,
                             active ? t->widget_bg_active : t->widget_bg);
        fdk_canvas_draw_rect(cv, hx_pos - 6, ty - 5, 12, 14, t->border);
    }
}

/* the handle a press lands nearest to (0: low, 1: high) */
static int range_nearest(fdk_widget *w, int x)
{
    fdk_input *in = inp_of(w);
    int lx = range_x(w, w->val), hx = range_x(w, in ? in->high : w->val);
    return abs(x - hx) < abs(x - lx) ? 1 : 0;
}

static void range_move(fdk_widget *w, int handle, double v)
{
    fdk_input *in = inp_new(w);
    if (!in)
        return;
    if (handle == 0) {
        w->val = clamp_range(w, v);
        if (w->val > in->high)
            w->val = in->high;
    } else {
        in->high = clamp_range(w, v);
        if (in->high < w->val)
            in->high = w->val;
    }
    fdk__w_mark_dirty(w);
    if (w->handlers.on_change)
        w->handlers.on_change(w, w->user);
}

/* --------------------------------------------------- key sequence --- */

/* the shortcut's label: "Ctrl+Shift+S" */
static void keyseq_label(fdk_widget *w, char *buf, size_t cap)
{
    fdk_input *in = inp_of(w);
    if (in && in->recording) {
        snprintf(buf, cap, "%s", "New shortcut...");
        return;
    }
    if (!in || (in->mods == 0 && in->key == FDK_KEY_NONE && in->codepoint == 0)) {
        snprintf(buf, cap, "%s", "No shortcut");
        return;
    }
    size_t n = 0;
    buf[0] = 0;
    struct {
        uint32_t bit;
        const char *name;
    } names[] = { { FDK_MOD_CTRL, "Ctrl" }, { FDK_MOD_ALT, "Alt" },
                  { FDK_MOD_SHIFT, "Shift" }, { FDK_MOD_LOGO, "Super" } };
    for (size_t i = 0; i < 4 && n + 1 < cap; i++)
        if (in->mods & names[i].bit)
            n += (size_t)snprintf(buf + n, cap - n, "%s+", names[i].name);
    static const char *keys[] = { "", "Escape", "Enter", "Backspace", "Tab", "Space",
                                  "Left", "Up", "Right", "Down", "Home", "End",
                                  "Page Up", "Page Down", "Delete", "F1", "F2", "F3",
                                  "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11",
                                  "F12" };
    if (n + 1 >= cap)
        return;
    if (in->key != FDK_KEY_NONE && in->key < (fdk_key)(sizeof keys / sizeof keys[0]))
        snprintf(buf + n, cap - n, "%s", keys[in->key]);
    else if (in->codepoint >= 0x20 && in->codepoint < 0x7f)
        snprintf(buf + n, cap - n, "%c", (char)in->codepoint);
    else if (in->codepoint)
        snprintf(buf + n, cap - n, "U+%04X", in->codepoint);
    else if (n)
        buf[n - 1] = 0; /* modifiers only: drop the trailing '+' */
}

void fdk_widget_keyseq_set(fdk_widget *w, uint32_t mods, fdk_key key, uint32_t codepoint)
{
    if (!w || w->type != FDK_W_KEYSEQ)
        return;
    fdk_input *in = inp_new(w);
    if (!in)
        return;
    in->mods = mods;
    in->key = key;
    in->codepoint = codepoint;
    in->recording = false;
    char label[64];
    keyseq_label(w, label, sizeof label);
    fdk_widget_set_text(w, label);
    fdk__w_mark_dirty(w);
}

void fdk_widget_keyseq_get(const fdk_widget *w, uint32_t *mods, fdk_key *key,
                           uint32_t *codepoint)
{
    if (mods)
        *mods = 0;
    if (key)
        *key = FDK_KEY_NONE;
    if (codepoint)
        *codepoint = 0;
    fdk_input *in = w && w->type == FDK_W_KEYSEQ ? inp_of(w) : NULL;
    if (!in)
        return;
    if (mods)
        *mods = in->mods;
    if (key)
        *key = in->key;
    if (codepoint)
        *codepoint = in->codepoint;
}

bool fdk_widget_keyseq_recording(const fdk_widget *w)
{
    fdk_input *in = w && w->type == FDK_W_KEYSEQ ? inp_of(w) : NULL;
    return in && in->recording;
}

/* ------------------------------------------------------ measure/paint --- */

void fdk__input_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    switch (w->type) {
    case FDK_W_DIAL:
        *mw = 36;
        *mh = 36;
        break;
    case FDK_W_RANGESLIDER:
        if (w->vertical) {
            *mw = 22;
            *mh = w->fixed_h ? w->fixed_h : 120;
        } else {
            *mw = w->fixed_w ? w->fixed_w : 160;
            *mh = 22;
        }
        break;
    case FDK_W_KEYSEQ: {
        int tw = 0, th = 0;
        fdk__w_text_size(t, w->text ? w->text : "", &tw, &th);
        *mw = tw + t->pad * 2 + 2;
        *mh = th + t->pad * 2;
        break;
    }
    default:
        break;
    }
}

void fdk__input_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font)
{
    switch (w->type) {
    case FDK_W_DIAL:
        dial_paint(cv, w, t);
        break;
    case FDK_W_RANGESLIDER:
        range_paint(cv, w, t);
        break;
    case FDK_W_KEYSEQ: {
        fdk_input *in = inp_of(w);
        fdk_color bg = w->hover ? t->widget_bg_hover : t->widget_bg;
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, bg);
        if (font)
            fdk_canvas_draw_text(cv, font, w->x + t->pad,
                                 w->y + t->pad + fdk_font_ascent(font), w->text, -1,
                                 in && in->recording ? t->accent
                                                    : w->enabled ? t->text : t->text_dim);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h,
                             in && in->recording ? t->accent : t->border);
        break;
    }
    default:
        break;
    }
}

/* ---------------------------------------------------------- dispatch --- */

static int last_y;

bool fdk__input_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev)
{
    (void)win;
    if (!w->enabled)
        return false;
    fdk_input *in = inp_new(w);
    if (!in)
        return false;
    switch (w->type) {
    case FDK_W_DIAL:
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down
            && ev->as.button.button == 1) {
            last_y = ev->as.button.y;
            w->pressed = true;
            fdk__w_mark_dirty(w);
            return true;
        }
        if (ev->type == FDK_EVENT_POINTER_MOTION && w->pressed) {
            dial_from_drag(w, ev->as.motion.y - last_y);
            last_y = ev->as.motion.y;
            if (w->handlers.on_change)
                w->handlers.on_change(w, w->user);
            return true;
        }
        return false;
    case FDK_W_RANGESLIDER:
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down
            && ev->as.button.button == 1) {
            in->handle = range_nearest(w, ev->as.button.x);
            w->pressed = true;
            range_move(w, in->handle, range_at(w, ev->as.button.x));
            return true;
        }
        if (ev->type == FDK_EVENT_POINTER_MOTION && w->pressed) {
            range_move(w, in->handle, range_at(w, ev->as.motion.x));
            return true;
        }
        return false;
    case FDK_W_TABLE: /* a header edge drags its column's width */
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down
            && ev->as.button.button == 1) {
            int col = fdk__table_resize_column(w, ev->as.button.x, ev->as.button.y);
            if (col < 0)
                return false;
            in->handle = col;
            in->drag_x = ev->as.button.x;
            w->pressed = true;
            return true;
        }
        if (ev->type == FDK_EVENT_POINTER_MOTION && w->pressed) {
            fdk__table_set_column_width(w, in->handle,
                                        fdk_widget_table_column_width(w, in->handle)
                                            + ev->as.motion.x - in->drag_x);
            in->drag_x = ev->as.motion.x;
            return true;
        }
        return false;
    case FDK_W_KEYSEQ:
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.down
            && ev->as.button.button == 1) {
            in->recording = !in->recording;
            char label[64];
            keyseq_label(w, label, sizeof label);
            fdk_widget_set_text(w, label);
            fdk__w_mark_dirty(w);
            return true;
        }
        return false;
    default:
        return false;
    }
}

/* the release ends a drag */
void fdk__input_release(fdk_window *win, fdk_widget *w)
{
    (void)win;
    if (w->type == FDK_W_DIAL || w->type == FDK_W_RANGESLIDER || w->type == FDK_W_TABLE) {
        w->pressed = false;
        fdk__w_mark_dirty(w);
    }
}

/* the keys of the focused input widgets */
bool fdk__input_key(fdk_widget *w, const fdk_event *ev)
{
    if (!w->enabled || ev->type != FDK_EVENT_KEY || !ev->as.key.down)
        return false;
    fdk_input *in = inp_new(w);
    if (!in)
        return false;
    fdk_key sym = ev->as.key.sym;
    uint32_t mods = ev->as.key.mods;
    double step = range_span(w) / ((mods & FDK_MOD_SHIFT) ? 100.0 : 20.0);
    int dir = sym == FDK_KEY_RIGHT || sym == FDK_KEY_UP ? 1
                                                   : sym == FDK_KEY_LEFT || sym == FDK_KEY_DOWN ? -1 : 0;
    switch (w->type) {
    case FDK_W_DIAL:
        if (dir) {
            fdk_widget_dial_set_value(w, w->val + dir * step);
        } else if (sym == FDK_KEY_HOME) {
            fdk_widget_dial_set_value(w, w->min_v);
        } else if (sym == FDK_KEY_END) {
            fdk_widget_dial_set_value(w, w->max_v);
        } else {
            return false;
        }
        if (w->handlers.on_change)
            w->handlers.on_change(w, w->user);
        return true;
    case FDK_W_RANGESLIDER:
        if (dir) {
            fdk_input *ri = inp_of(w);
            double v = (mods & FDK_MOD_SHIFT) ? (ri ? ri->high : w->val) : w->val;
            range_move(w, (mods & FDK_MOD_SHIFT) ? 1 : 0, v + dir * step);
        } else if (sym == FDK_KEY_HOME) {
            range_move(w, mods & FDK_MOD_SHIFT ? 1 : 0, w->min_v);
        } else if (sym == FDK_KEY_END) {
            range_move(w, mods & FDK_MOD_SHIFT ? 1 : 0, w->max_v);
        } else {
            return false;
        }
        return true;
    case FDK_W_KEYSEQ:
        if (!in->recording)
            return false;
        if (sym == FDK_KEY_ESCAPE && !mods) {
            in->recording = false; /* cancelled */
        } else {
            /* a modifier alone does not make a shortcut */
            uint32_t cp = ev->as.key.codepoint;
            bool modifier_only = sym == FDK_KEY_NONE && (cp == 0 || cp > 0x7f);
            if (modifier_only && !mods)
                return true;
            in->mods = mods;
            in->key = sym;
            in->codepoint = cp;
            in->recording = false;
        }
        {
            char label[64];
            keyseq_label(w, label, sizeof label);
            fdk_widget_set_text(w, label);
        }
        fdk__w_mark_dirty(w);
        if (w->handlers.on_change)
            w->handlers.on_change(w, w->user);
        return true;
    default:
        return false;
    }
}
