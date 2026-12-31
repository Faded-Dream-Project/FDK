/*
 * widget_display.c — the display widgets of the widget set's second
 * batch: the level bar, the seven-segment number, the info bar and the
 * rich text label. Every widget paints from the theme, answers the keys
 * that apply to it and lands in the a11y tree through widget.c's
 * generic walk.
 *
 * Level bar (FDK_W_LEVELBAR): a trough filled to a value of a range,
 * continuous or in blocks; vertical through fdk_widget_set_vertical,
 * filled from the other end when inverted.
 *
 * Seven-segment number (FDK_W_LCD): a number on lit segments over the
 * dim segments that are off, like an LCD; the digits and the decimals
 * are set, the number right-aligns into them and a minus sign lights
 * the middle segment of a narrow cell.
 *
 * Info bar (FDK_W_INFOBAR): a message strip of a kind (info, warning,
 * error, question, other) with a coloured edge and an icon, the
 * message text, buttons the app adds (on_menu fires with the button's
 * response) and an optional close box (on_close).
 *
 * Rich text label (FDK_W_RICHTEXT): a paragraph laid out from a markup
 * string (a subset of Pango's: b, i, u, s, big, small, span with
 * foreground/background, a with href, the five entities); links are
 * hoverable (the hand cursor), clickable and reachable with the
 * keyboard (Left/Right between links, Enter activates; on_menu fires
 * with the link's index). Bold and italic use the faces of the default
 * font's family when the system has them, otherwise its regular face.
 */
#include "widget_internal.h"

#include <fdk/fdk_unicode.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the state of the display widgets (w->disp) */
typedef struct {
    int start, end; /* bytes of the label's text */
    char *uri;
} rich_link;

typedef struct {
    char path[512];
    double px;
    fdk_font *font;
} rich_face;

typedef struct fdk_display {
    int blocks;          /* level bar: 0 = continuous */
    bool inverted;       /* level bar: fill from the end edge */
    int digits, decimals; /* LCD: the cells and the decimals */
    int kind;            /* info bar: fdk_infobar_kind */
    bool close_box;      /* info bar: the close box is shown */
    fdk_paragraph *para; /* rich text: built from source */
    char *source;        /* rich text: what the paragraph was built from */
    char *markup;        /* rich text: the markup the app set (NULL: plain) */
    bool is_markup;
    bool enabled_at_build; /* rich text: w->enabled when the styles were set */
    fdk_color base_at_build;
    rich_link *links;
    int n_links;
    int hover, current, pressed; /* the link under the pointer, the
                                  * keyboard's, the one a press started
                                  * on (-1: none) */
    rich_face faces[8];  /* the faces the markup asked for */
    int n_faces;
    uint64_t frame;      /* the frame clock callback of a spinner or an
                         * indeterminate progress bar (0: none) */
    int64_t anim_start;  /* when its phase was last reset */
} fdk_display;

static fdk_display *disp_new(fdk_widget *w);

/* the frame of an indeterminate progress bar or a spinner: the phase
 * follows the clock (one turn a second), the widget repaints */
static bool display_frame(fdk_window *win, const fdk_frame_times *times, void *user)
{
    (void)win;
    (void)times;
    fdk_widget *w = user;
    fdk_display *d = w->disp;
    if (!d || !w->indeterminate || !w->visible) {
        if (d)
            d->frame = 0;
        return false;
    }
    w->val = fmod((double)(fdk_time_us() - d->anim_start) / 1e6, 1.0);
    fdk__w_mark_dirty(w);
    return true;
}

/* keep the frame clock running while an indeterminate progress bar or
 * a spinner is on screen; reduced motion leaves it still */
void fdk__display_animate(fdk_widget *w, bool on)
{
    fdk_display *d = disp_new(w);
    if (!d)
        return;
    fdk_design design;
    fdk_design_current(&design);
    if (on && !design.reduce_motion) {
        if (!d->frame) {
            d->anim_start = (int64_t)fdk_time_us();
            d->frame = fdk_window_add_frame_callback(w->win, display_frame, w);
        }
    } else if (d->frame) {
        fdk_window_remove_frame_callback(w->win, d->frame);
        d->frame = 0;
    }
}

static fdk_display *disp_of(const fdk_widget *w)
{
    if (!w || !w->disp)
        return NULL;
    return w->disp;
}

static fdk_display *disp_new(fdk_widget *w)
{
    if (w->disp)
        return w->disp;
    fdk_display *d = calloc(1, sizeof *d);
    if (!d)
        return NULL;
    d->hover = d->current = d->pressed = -1;
    if (w->type == FDK_W_LCD)
        d->digits = 4;
    w->disp = d;
    return d;
}

void fdk__display_destroy(fdk_widget *w);
void fdk__display_destroy(fdk_widget *w)
{
    fdk_display *d = w->disp;
    if (!d)
        return;
    if (d->frame)
        fdk_window_remove_frame_callback(w->win, d->frame);
    if (d->para)
        fdk_paragraph_destroy(d->para);
    free(d->source);
    free(d->markup);
    for (int i = 0; i < d->n_links; i++)
        free(d->links[i].uri);
    free(d->links);
    for (int i = 0; i < d->n_faces; i++)
        fdk_font_destroy(d->faces[i].font);
    free(d);
    w->disp = NULL;
}

/* fdk_widget_set_text on a rich text label: plain text again */
void fdk__display_text_changed(fdk_widget *w)
{
    if (w->disp && w->type == FDK_W_RICHTEXT)
        w->disp->is_markup = false;
}

/* a colour between two (t = 0: a, t = 1: b), opaque */
static fdk_color mix(fdk_color a, fdk_color b, double t)
{
    if (t < 0)
        t = 0;
    if (t > 1)
        t = 1;
    unsigned r = (unsigned)(fdk_color_r(a) + (fdk_color_r(b) - fdk_color_r(a)) * t + 0.5);
    unsigned g = (unsigned)(fdk_color_g(a) + (fdk_color_g(b) - fdk_color_g(a)) * t + 0.5);
    unsigned bl = (unsigned)(fdk_color_b(a) + (fdk_color_b(b) - fdk_color_b(a)) * t + 0.5);
    return FDK_RGB(r, g, bl);
}

/* ------------------------------------------------------------ level bar */

void fdk_widget_level_set_value(fdk_widget *w, double value)
{
    if (!w || w->type != FDK_W_LEVELBAR)
        return;
    if (value < w->min_v)
        value = w->min_v;
    if (value > w->max_v)
        value = w->max_v;
    w->val = value;
    fdk__w_mark_dirty(w);
}

double fdk_widget_level_value(const fdk_widget *w)
{
    return w && w->type == FDK_W_LEVELBAR ? w->val : 0.0;
}

void fdk_widget_level_set_range(fdk_widget *w, double min, double max)
{
    if (!w || w->type != FDK_W_LEVELBAR || !(max > min))
        return;
    w->min_v = min;
    w->max_v = max;
    if (w->val < min || w->val > max)
        w->val = min;
    fdk__w_mark_dirty(w);
}

void fdk_widget_level_set_blocks(fdk_widget *w, int blocks)
{
    if (!w || w->type != FDK_W_LEVELBAR)
        return;
    fdk_display *d = disp_new(w);
    if (!d)
        return;
    if (blocks < 0)
        blocks = 0;
    if (blocks > 64)
        blocks = 64;
    d->blocks = blocks;
    fdk__w_mark_dirty(w);
}

int fdk_widget_level_blocks(const fdk_widget *w)
{
    fdk_display *d = w && w->type == FDK_W_LEVELBAR ? disp_of(w) : NULL;
    return d ? d->blocks : 0;
}

void fdk_widget_level_set_inverted(fdk_widget *w, bool inverted)
{
    if (!w || w->type != FDK_W_LEVELBAR)
        return;
    fdk_display *d = disp_new(w);
    if (!d)
        return;
    d->inverted = inverted;
    fdk__w_mark_dirty(w);
}

bool fdk_widget_level_inverted(const fdk_widget *w)
{
    fdk_display *d = w && w->type == FDK_W_LEVELBAR ? disp_of(w) : NULL;
    return d && d->inverted;
}

/* the fraction of the range the value has reached */
static double level_frac(const fdk_widget *w)
{
    if (!(w->max_v > w->min_v))
        return 0;
    return (w->val - w->min_v) / (w->max_v - w->min_v);
}

static void level_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t)
{
    fdk_display *d = disp_of(w);
    double frac = level_frac(w);
    fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
    fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
    int blocks = d ? d->blocks : 0;
    bool inv = d && d->inverted;
    int lit = 0;
    if (blocks > 0) {
        lit = (int)floor(frac * blocks + 1e-9);
        if (lit > blocks)
            lit = blocks;
    }
    if (w->vertical) {
        int h = w->h - 4, wdt = w->w - 4;
        if (h <= 0 || wdt <= 0)
            return;
        if (!blocks) {
            int fh = (int)floor(h * frac + 1e-9);
            if (fh > 0)
                fdk_canvas_fill_rect(cv, w->x + 2, inv ? w->y + 2 : w->y + 2 + h - fh,
                                     wdt, fh, t->accent);
        } else if (lit > 0) {
            int gap = h / blocks > 6 ? 2 : 0;
            int bh = (h - gap * (blocks - 1)) / blocks;
            for (int i = 0; i < lit; i++) {
                /* block i counts from the fill edge */
                int idx = inv ? i : blocks - 1 - i;
                fdk_canvas_fill_rect(cv, w->x + 2, w->y + 2 + idx * (bh + gap), wdt, bh,
                                     t->accent);
            }
        }
    } else {
        int wdt = w->w - 4, h = w->h - 4;
        if (wdt <= 0 || h <= 0)
            return;
        if (!blocks) {
            int fw = (int)floor(wdt * frac + 1e-9);
            if (fw > 0)
                fdk_canvas_fill_rect(cv, inv ? w->x + 2 + wdt - fw : w->x + 2, w->y + 2,
                                     fw, h, t->accent);
        } else if (lit > 0) {
            int gap = wdt / blocks > 6 ? 2 : 0;
            int bw = (wdt - gap * (blocks - 1)) / blocks;
            for (int i = 0; i < lit; i++) {
                int idx = inv ? blocks - 1 - i : i;
                fdk_canvas_fill_rect(cv, w->x + 2 + idx * (bw + gap), w->y + 2, bw, h,
                                     t->accent);
            }
        }
    }
}

/* ---------------------------------------------------- seven-segment number */

void fdk_widget_lcd_set_value(fdk_widget *w, double value)
{
    if (!w || w->type != FDK_W_LCD || !isfinite(value))
        return;
    w->val = value;
    fdk__w_mark_dirty(w);
}

double fdk_widget_lcd_value(const fdk_widget *w)
{
    return w && w->type == FDK_W_LCD ? w->val : 0.0;
}

int fdk_widget_lcd_set_digits(fdk_widget *w, int digits, int decimals)
{
    if (!w || w->type != FDK_W_LCD) {
        fdk__set_error("LCD number: not an LCD number");
        return -1;
    }
    if (digits < 1 || digits > 16 || decimals < 0 || decimals >= digits) {
        fdk__set_error("LCD number: 1..16 digits and fewer decimals than digits");
        return -1;
    }
    fdk_display *d = disp_new(w);
    if (!d) {
        fdk__set_error("LCD number: out of memory");
        return -1;
    }
    d->digits = digits;
    d->decimals = decimals;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
    return 0;
}

int fdk_widget_lcd_digits(const fdk_widget *w, int *decimals)
{
    if (decimals)
        *decimals = 0;
    fdk_display *d = w && w->type == FDK_W_LCD ? disp_of(w) : NULL;
    if (!d)
        return 0;
    if (decimals)
        *decimals = d->decimals;
    return d->digits;
}

/* the digit cell of an LCD number at the theme's size */
typedef struct {
    int h, w, t, gap; /* cell height, cell width, segment thickness, cell gap */
} lcd_cell;

static lcd_cell lcd_cell_of(const fdk_theme *t)
{
    lcd_cell c;
    c.h = t->font_size * 2;
    if (c.h < 20)
        c.h = 20;
    c.w = (int)(c.h * 0.55 + 0.5);
    c.t = c.h / 8;
    if (c.t < 2)
        c.t = 2;
    c.gap = c.t;
    return c;
}

/* segments: a top, b top right, c bottom right, d bottom, e bottom
 * left, f top left, g middle; bit i = segment 'a' + i */
static const unsigned char seg_digit[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
};

/* a lit (or dim) segment as a bevelled bar */
static void lcd_segment(fdk_canvas *cv, int x, int y, int len, int thick,
                        bool vertical, fdk_color colour)
{
    if (len <= 0 || thick <= 0)
        return;
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    double h = thick / 2.0;
    if (!vertical) {
        fdk_path_move_to(p, x, y + h);
        fdk_path_line_to(p, x + h, y);
        fdk_path_line_to(p, x + len - h, y);
        fdk_path_line_to(p, x + len, y + h);
        fdk_path_line_to(p, x + len - h, y + thick);
        fdk_path_line_to(p, x + h, y + thick);
    } else {
        fdk_path_move_to(p, x + h, y);
        fdk_path_line_to(p, x + thick, y + h);
        fdk_path_line_to(p, x + thick, y + len - h);
        fdk_path_line_to(p, x + h, y + len);
        fdk_path_line_to(p, x, y + len - h);
        fdk_path_line_to(p, x, y + h);
    }
    fdk_path_close(p);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, colour);
    fdk_path_destroy(p);
}

static void lcd_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t)
{
    fdk_display *d = disp_of(w);
    lcd_cell c = lcd_cell_of(t);
    /* the glass: the widget background darkened; the lit segments in the
     * accent, the off ones faintly */
    fdk_color glass = mix(t->widget_bg, 0xFF000000u, 0.72);
    fdk_color lit = w->enabled ? t->accent : mix(glass, t->accent, 0.5);
    fdk_color dim = mix(glass, t->accent, w->enabled ? 0.16 : 0.08);
    fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, glass);
    fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
    char buf[64];
    snprintf(buf, sizeof buf, "%.*f", d ? d->decimals : 0, w->val);
    int len = (int)strlen(buf);
    int cy = w->y + (w->h - c.h) / 2; /* the cells' top */
    bool negative = len > 0 && buf[0] == '-';
    int cx = w->x + w->w - t->pad - c.w; /* the right-most cell's left */
    for (int i = len - 1; i >= (negative ? 1 : 0); i--) {
        char ch = buf[i];
        if (ch == '.') {
            /* the point sits in the gap before the cell to its right */
            int px = cx + c.w + c.gap / 2 - c.t / 2;
            fdk_canvas_fill_rect(cv, px, cy + c.h - c.t, c.t, c.t, lit);
            continue;
        }
        if (ch < '0' || ch > '9')
            continue;
        unsigned on = seg_digit[ch - '0'];
        int x = cx, k = c.t;
        int mid = cy + c.h / 2;
        lcd_segment(cv, x + k, cy, c.w - 2 * k, k, false, on & 1 ? lit : dim);
        lcd_segment(cv, x + k, cy + c.h - k, c.w - 2 * k, k, false, on & 8 ? lit : dim);
        lcd_segment(cv, x + k, mid - k / 2, c.w - 2 * k, k, false, on & 0x40 ? lit : dim);
        lcd_segment(cv, x + c.w - k, cy + k, c.h / 2 - k, k, true, on & 2 ? lit : dim);
        lcd_segment(cv, x + c.w - k, mid, c.h / 2 - k, k, true, on & 4 ? lit : dim);
        lcd_segment(cv, x, cy + k, c.h / 2 - k, k, true, on & 0x20 ? lit : dim);
        lcd_segment(cv, x, mid, c.h / 2 - k, k, true, on & 0x10 ? lit : dim);
        cx -= c.w + c.gap;
    }
    if (negative) {
        /* the minus: the middle segment of a narrow cell at the left */
        int k = c.t;
        lcd_segment(cv, cx - c.w / 2, cy + c.h / 2 - k / 2, c.w / 2, k, false, lit);
    }
}

/* -------------------------------------------------------------- info bar */

void fdk_widget_infobar_set_kind(fdk_widget *w, fdk_infobar_kind kind)
{
    if (!w || w->type != FDK_W_INFOBAR || kind < FDK_INFOBAR_INFO
        || kind > FDK_INFOBAR_OTHER)
        return;
    fdk_display *d = disp_new(w);
    if (!d)
        return;
    d->kind = (int)kind;
    fdk__w_mark_dirty(w);
}

fdk_infobar_kind fdk_widget_infobar_kind(const fdk_widget *w)
{
    fdk_display *d = w && w->type == FDK_W_INFOBAR ? disp_of(w) : NULL;
    return d ? (fdk_infobar_kind)d->kind : FDK_INFOBAR_INFO;
}

void fdk_widget_infobar_set_show_close_button(fdk_widget *w, bool show)
{
    if (!w || w->type != FDK_W_INFOBAR)
        return;
    fdk_display *d = disp_new(w);
    if (!d)
        return;
    d->close_box = show;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
}

bool fdk_widget_infobar_show_close_button(const fdk_widget *w)
{
    fdk_display *d = w && w->type == FDK_W_INFOBAR ? disp_of(w) : NULL;
    return d && d->close_box;
}

void fdk_widget_infobar_set_revealed(fdk_widget *w, bool revealed)
{
    fdk_widget_set_visible(w, revealed);
}

bool fdk_widget_infobar_revealed(const fdk_widget *w)
{
    return w && w->visible;
}

/* the close box's square at the end edge */
static int infobar_close_x(fdk_widget *w, const fdk_theme *t)
{
    return w->x + w->w - t->pad - 14;
}

static int infobar_close_y(fdk_widget *w)
{
    return w->y + (w->h - 14) / 2;
}

static bool infobar_on_close(fdk_widget *w, int x, int y, const fdk_theme *t)
{
    fdk_display *d = disp_of(w);
    if (!d || !d->close_box)
        return false;
    int cx = infobar_close_x(w, t), cy = infobar_close_y(w);
    return x >= cx && x < cx + 14 && y >= cy && y < cy + 14;
}

static void infobar_button_clicked(fdk_widget *button, void *user)
{
    fdk_widget *bar = user;
    if (!bar || bar->type != FDK_W_INFOBAR || !bar->handlers.on_menu)
        return;
    /* the response travels as the button's user data */
    bar->handlers.on_menu(bar, (int)(intptr_t)fdk_widget_get_user_data(button), bar->user);
}

int fdk_widget_infobar_add_button(fdk_widget *w, const char *label, int response)
{
    if (!w || w->type != FDK_W_INFOBAR || !label) {
        fdk__set_error("info bar: not an info bar, or no label");
        return -1;
    }
    fdk_widget *b = fdk_widget_add(w, FDK_W_BUTTON);
    if (!b) {
        fdk__set_error("info bar: out of memory");
        return -1;
    }
    fdk_widget_set_text(b, label);
    fdk_widget_set_user_data(b, (void *)(intptr_t)response);
    fdk_widget_handlers h = { 0 };
    h.on_click = infobar_button_clicked;
    fdk_widget_set_handlers(b, &h, w);
    fdk__w_layout_root(w->win);
    for (int i = 0; i < w->n_children; i++)
        if (w->children[i] == b)
            return i;
    return -1;
}

int fdk_widget_infobar_response(fdk_widget *w, int button)
{
    if (!w || w->type != FDK_W_INFOBAR || button < 0 || button >= w->n_children)
        return 0;
    return (int)(intptr_t)fdk_widget_get_user_data(w->children[button]);
}

/* the colour of a kind */
static fdk_color infobar_colour(fdk_widget *w, fdk_theme *t)
{
    fdk_display *d = disp_of(w);
    fdk_design design;
    fdk_design_current(&design);
    switch (d ? d->kind : 0) {
    case FDK_INFOBAR_WARNING:
        return design.warning;
    case FDK_INFOBAR_ERROR:
        return design.error;
    case FDK_INFOBAR_OTHER:
        return t->text_dim;
    default:
        return t->accent;
    }
}

/* the kind's icon in a 16x16 square */
static void infobar_icon(fdk_canvas *cv, int x, int y, int kind, fdk_color col,
                         fdk_font *font)
{
    fdk_stroke_style st = { .width = 1.0, .join = FDK_JOIN_ROUND, .cap = FDK_CAP_ROUND,
                            .miter_limit = 4.0 };
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    if (kind == FDK_INFOBAR_WARNING) {
        /* a triangle with an exclamation mark */
        fdk_path_move_to(p, x + 8, y + 1);
        fdk_path_line_to(p, x + 15, y + 14);
        fdk_path_line_to(p, x + 1, y + 14);
        fdk_path_close(p);
        fdk_canvas_stroke_path(cv, p, &st, col);
        fdk_path_destroy(p);
        fdk_canvas_fill_rect(cv, x + 7, y + 5, 2, 5, col);
        fdk_canvas_fill_rect(cv, x + 7, y + 12, 2, 2, col);
        return;
    }
    if (kind == FDK_INFOBAR_OTHER) {
        fdk_path_destroy(p);
        return;
    }
    /* a circle for the others */
    for (int i = 0; i <= 16; i++) {
        double a = i * 2 * M_PI / 16;
        double px = x + 8 + 7 * cos(a), py = y + 8 + 7 * sin(a);
        if (i == 0)
            fdk_path_move_to(p, px, py);
        else
            fdk_path_line_to(p, px, py);
    }
    fdk_path_close(p);
    fdk_canvas_stroke_path(cv, p, &st, col);
    fdk_path_destroy(p);
    if (kind == FDK_INFOBAR_ERROR) {
        fdk_path *q = fdk_path_create();
        if (q) {
            fdk_path_move_to(q, x + 5, y + 5);
            fdk_path_line_to(q, x + 11, y + 11);
            fdk_path_move_to(q, x + 11, y + 5);
            fdk_path_line_to(q, x + 5, y + 11);
            fdk_canvas_stroke_path(cv, q, &st, col);
            fdk_path_destroy(q);
        }
    } else if (kind == FDK_INFOBAR_INFO) {
        fdk_canvas_fill_rect(cv, x + 7, y + 4, 2, 2, col);
        fdk_canvas_fill_rect(cv, x + 7, y + 7, 2, 5, col);
    } else if (kind == FDK_INFOBAR_QUESTION && font) {
        fdk_canvas_draw_text(cv, font, x + 5, y + 12, "?", 1, col);
    }
}

/* the width the buttons and the close box take at the end edge */
static int infobar_trailing(fdk_widget *w, const fdk_theme *t)
{
    fdk_display *d = disp_of(w);
    int width = 0;
    if (d && d->close_box)
        width += 14 + t->pad;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible)
            continue;
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = c->fixed_w;
        width += cw + t->spacing;
    }
    return width;
}

static void infobar_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    int tw = 0, th = 0;
    fdk__w_text_size(t, w->text ? w->text : "", &tw, &th);
    *mw = w->fixed_w ? w->fixed_w
                     : t->pad * 2 + 24 + tw + t->spacing + infobar_trailing(w, t);
    *mh = (th > 16 ? th : 16) + t->pad * 2;
}

/* place the buttons at the end edge, vertically centred, before the
 * close box (called from the layout pass) */
void fdk__display_assign_children(fdk_widget *w, const fdk_theme *t);
void fdk__display_assign_children(fdk_widget *w, const fdk_theme *t)
{
    if (w->type != FDK_W_INFOBAR)
        return;
    fdk_display *d = disp_of(w);
    int x = w->x + w->w - t->pad;
    if (d && d->close_box)
        x -= 14 + t->pad;
    for (int i = w->n_children - 1; i >= 0; i--) {
        fdk_widget *c = w->children[i];
        if (!c->visible)
            continue;
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = c->fixed_w;
        if (c->fixed_h > 0)
            ch = c->fixed_h;
        x -= cw;
        fdk__w_layout_child(c, x, w->y + (w->h - ch) / 2, cw, ch);
        x -= t->spacing;
    }
}

static void infobar_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font)
{
    fdk_display *d = disp_of(w);
    int kind = d ? d->kind : 0;
    fdk_color col = infobar_colour(w, t);
    fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, mix(t->window_bg, col, 0.12));
    fdk_canvas_fill_rect(cv, w->x, w->y, 4, w->h, col);
    infobar_icon(cv, w->x + t->pad + 4, w->y + (w->h - 16) / 2, kind, col, font);
    if (font && w->text) {
        /* the message after the icon, cut with an ellipsis when it would
         * run under the buttons or the close box */
        int tx = w->x + t->pad + 24;
        int max_w = w->x + w->w - t->pad - infobar_trailing(w, t) - tx;
        const char *s = w->text;
        char buf[512];
        if (max_w > 0 && fdk_text_width(font, s, -1) > max_w) {
            size_t n = 0;
            int ell = fdk_text_width(font, "\xE2\x80\xA6", 3);
            while (s[n]) {
                size_t adv = 0;
                (void)fdk_utf8_next(s + n, &adv);
                if (adv == 0 || n + adv > sizeof buf - 4)
                    break;
                if (fdk_text_width(font, s, (int)(n + adv)) + ell > max_w)
                    break;
                n += adv;
            }
            memcpy(buf, s, n);
            memcpy(buf + n, "\xE2\x80\xA6", 4);
            s = buf;
        }
        fdk_canvas_draw_text(cv, font, tx,
                             w->y + (w->h - fdk_font_ascent(font) - fdk_font_descent(font)) / 2
                                 + fdk_font_ascent(font),
                             s, -1, w->enabled ? t->text : t->text_dim);
    }
    if (d && d->close_box) {
        int x = infobar_close_x(w, t), y = infobar_close_y(w);
        fdk_color ink = w->pressed ? col : t->text;
        fdk_canvas_draw_line(cv, x + 3, y + 3, x + 10, y + 10, ink);
        fdk_canvas_draw_line(cv, x + 10, y + 3, x + 3, y + 10, ink);
    }
}

/* ------------------------------------------------------------ rich text */

int fdk_widget_richtext_link_count(fdk_widget *w)
{
    fdk_display *d = w && w->type == FDK_W_RICHTEXT ? disp_of(w) : NULL;
    return d ? d->n_links : 0;
}

const char *fdk_widget_richtext_link_uri(fdk_widget *w, int index)
{
    fdk_display *d = w && w->type == FDK_W_RICHTEXT ? disp_of(w) : NULL;
    if (!d || index < 0 || index >= d->n_links)
        return NULL;
    return d->links[index].uri;
}

bool fdk_widget_richtext_link_range(fdk_widget *w, int index, int *start, int *end)
{
    if (start)
        *start = 0;
    if (end)
        *end = 0;
    fdk_display *d = w && w->type == FDK_W_RICHTEXT ? disp_of(w) : NULL;
    if (!d || index < 0 || index >= d->n_links)
        return false;
    if (start)
        *start = d->links[index].start;
    if (end)
        *end = d->links[index].end;
    return true;
}

/* a parsed run: the style in effect over a byte range of the text */
typedef struct {
    int start, end; /* end < 0 until the tag closes */
    bool bold, italic, underline, strike;
    int size;       /* +1 big, -1 small */
    bool has_fg, has_bg;
    fdk_color fg, bg;
    bool is_link;    /* inside an <a>: the accent colour */
} rich_run;

typedef struct {
    rich_run *runs;
    int n, cap;
} rich_runs;

static int runs_add(rich_runs *r, const rich_run *run)
{
    if (r->n == r->cap) {
        int cap = r->cap ? r->cap * 2 : 8;
        rich_run *grown = realloc(r->runs, (size_t)cap * sizeof *grown);
        if (!grown)
            return -1;
        r->runs = grown;
        r->cap = cap;
    }
    r->runs[r->n] = *run;
    return r->n++;
}

/* the style state in effect at the current position */
typedef struct {
    bool bold, italic, underline, strike;
    int size;
    bool has_fg, has_bg;
    fdk_color fg, bg;
    bool is_link;
} rich_state;

/* the markup tag stack */
#define RICH_DEPTH 16

typedef struct {
    char name[12]; /* the open tag's name */
    int run;       /* its run (-1: the tag sets no style of its own) */
    int link;      /* the link it opened (-1: none) */
    rich_state saved; /* the state before the tag opened */
} rich_frame;

static bool hex_colour(const char *text, fdk_color *out)
{
    /* #rgb, #rrggbb or #rrggbbaa */
    if (*text == '#')
        text++;
    size_t n = strlen(text);
    if (n != 3 && n != 6 && n != 8)
        return false;
    unsigned v = 0;
    for (size_t i = 0; i < n; i++) {
        char c = text[i];
        unsigned d;
        if (c >= '0' && c <= '9')
            d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            d = (unsigned)(c - 'A' + 10);
        else
            return false;
        v = v << 4 | d;
    }
    if (n == 3) {
        unsigned r = (v >> 8) & 0xF, g = (v >> 4) & 0xF, b = v & 0xF;
        *out = 0xFF000000u | (r << 20) | (r << 16) | (g << 12) | (g << 8) | (b << 4) | b;
    } else if (n == 6) {
        *out = 0xFF000000u | v;
    } else {
        *out = v;
    }
    return true;
}

/* append bytes to the plain text buffer */
static bool plain_append(char **buf, size_t *n, size_t *cap, const char *s, size_t len)
{
    if (*n + len + 1 > *cap) {
        size_t grown_cap = *cap ? *cap * 2 : 64;
        while (grown_cap < *n + len + 1)
            grown_cap *= 2;
        char *grown = realloc(*buf, grown_cap);
        if (!grown)
            return false;
        *buf = grown;
        *cap = grown_cap;
    }
    memcpy(*buf + *n, s, len);
    *n += len;
    (*buf)[*n] = 0;
    return true;
}

static void rich_free_parsed(char *text, rich_runs *runs, rich_link *links, int n_links)
{
    free(text);
    free(runs->runs);
    for (int i = 0; i < n_links; i++)
        free(links[i].uri);
    free(links);
}

/* the markup parser: the plain text, the runs and the links. Returns 0,
 * or -1 on a malformed markup or a failed allocation (nothing is kept). */
static int rich_parse(const char *markup, char **text_out, rich_runs *runs,
                      rich_link **links_out, int *n_links_out)
{
    size_t cap = strlen(markup) + 1, n = 0;
    char *text = malloc(cap);
    rich_link *links = NULL;
    int n_links = 0, cap_links = 0;
    rich_frame stack[RICH_DEPTH];
    int depth = 0;
    rich_state st = { 0 };
    if (!text)
        return -1;
    const char *p = markup;
    for (;;) {
        if (!*p)
            break;
        if (*p != '<') {
            /* a character, or an entity */
            if (*p == '&') {
                const char *semi = strchr(p, ';');
                size_t elen = semi ? (size_t)(semi - p + 1) : 0;
                const char *rep = NULL;
                if (elen == 5 && !memcmp(p, "&amp;", 5))
                    rep = "&";
                else if (elen == 4 && !memcmp(p, "&lt;", 4))
                    rep = "<";
                else if (elen == 4 && !memcmp(p, "&gt;", 4))
                    rep = ">";
                else if (elen == 6 && !memcmp(p, "&quot;", 6))
                    rep = "\"";
                else if (elen == 6 && !memcmp(p, "&apos;", 6))
                    rep = "'";
                if (!rep)
                    goto malformed;
                if (!plain_append(&text, &n, &cap, rep, strlen(rep)))
                    goto oom;
                p = semi + 1;
            } else {
                size_t adv = 0;
                (void)fdk_utf8_next(p, &adv);
                if (adv == 0)
                    goto malformed; /* a truncated UTF-8 sequence */
                if (!plain_append(&text, &n, &cap, p, adv))
                    goto oom;
                p += adv;
            }
            continue;
        }
        /* a tag */
        const char *close = strchr(p, '>');
        if (!close)
            goto malformed;
        size_t tlen = (size_t)(close - p + 1);
        char tag[160];
        if (tlen > sizeof tag)
            goto malformed;
        memcpy(tag, p, tlen - 1);
        tag[tlen - 1] = 0;
        p = close + 1;
        if (tag[1] == '/') {
            /* a closing tag: pop the matching open tag */
            if (depth == 0 || strcmp(tag + 2, stack[depth - 1].name) != 0)
                goto malformed;
            rich_frame *top = &stack[--depth];
            if (top->run >= 0)
                runs->runs[top->run].end = (int)n;
            if (top->link >= 0)
                links[top->link].end = (int)n;
            st = top->saved;
            continue;
        }
        /* an opening tag: the name and its attributes */
        char name[sizeof stack[0].name];
        const char *href = NULL;
        size_t href_len = 0;
        fdk_color fg = 0, bg = 0;
        bool has_fg = false, has_bg = false;
        {
            const char *sp = strchr(tag, ' ');
            size_t nl = sp ? (size_t)(sp - tag - 1) : strlen(tag + 1);
            if (nl == 0 || nl >= sizeof name)
                goto malformed;
            memcpy(name, tag + 1, nl);
            name[nl] = 0;
            const char *a = sp ? sp + 1 : "";
            while (*a == ' ')
                a++;
            while (*a) {
                /* attribute="value" */
                const char *eq = strchr(a, '=');
                if (!eq || eq[1] != '"')
                    goto malformed;
                const char *vend = strchr(eq + 2, '"');
                if (!vend)
                    goto malformed;
                size_t alen = (size_t)(eq - a), vlen = (size_t)(vend - eq - 2);
                char value[32];
                if (alen == 4 && !memcmp(a, "href", 4)) {
                    href = eq + 2;
                    href_len = vlen;
                } else if ((alen == 10 && !memcmp(a, "foreground", 10))
                           || (alen == 10 && !memcmp(a, "background", 10))) {
                    if (vlen >= sizeof value)
                        goto malformed;
                    memcpy(value, eq + 2, vlen);
                    value[vlen] = 0;
                    bool ok = hex_colour(value, a[0] == 'f' ? &fg : &bg);
                    if (!ok)
                        goto malformed;
                    if (a[0] == 'f')
                        has_fg = true;
                    else
                        has_bg = true;
                } else {
                    goto malformed; /* an unknown attribute */
                }
                a = vend + 1;
                while (*a == ' ')
                    a++;
            }
        }
        /* the state inside the tag */
        rich_state inner = st;
        int link = -1;
        bool styled = true;
        if (!strcmp(name, "b")) {
            inner.bold = true;
        } else if (!strcmp(name, "i")) {
            inner.italic = true;
        } else if (!strcmp(name, "u")) {
            inner.underline = true;
        } else if (!strcmp(name, "s")) {
            inner.strike = true;
        } else if (!strcmp(name, "big")) {
            inner.size = 1;
        } else if (!strcmp(name, "small")) {
            inner.size = -1;
        } else if (!strcmp(name, "span")) {
            if (has_fg) {
                inner.fg = fg;
                inner.has_fg = true;
            }
            if (has_bg) {
                inner.bg = bg;
                inner.has_bg = true;
            }
        } else if (!strcmp(name, "a")) {
            if (!href)
                goto malformed;
            if (n_links == cap_links) {
                int grown_cap = cap_links ? cap_links * 2 : 4;
                rich_link *grown = realloc(links, (size_t)grown_cap * sizeof *grown);
                if (!grown)
                    goto oom;
                links = grown;
                cap_links = grown_cap;
            }
            links[n_links].start = links[n_links].end = (int)n;
            links[n_links].uri = malloc(href_len + 1);
            if (!links[n_links].uri)
                goto oom;
            memcpy(links[n_links].uri, href, href_len);
            links[n_links].uri[href_len] = 0;
            link = n_links++;
            inner.underline = true; /* the colour comes from the sync */
            inner.has_fg = true;
            inner.fg = 0; /* replaced by the accent colour at the sync */
            inner.is_link = true;
        } else {
            goto malformed; /* an unknown tag */
        }
        if (depth >= RICH_DEPTH)
            goto malformed;
        rich_frame frame;
        snprintf(frame.name, sizeof frame.name, "%s", name);
        frame.link = link;
        frame.run = -1;
        frame.saved = st;
        if (styled) {
            rich_run run = { .start = (int)n, .end = -1, .bold = inner.bold,
                             .italic = inner.italic, .underline = inner.underline,
                             .strike = inner.strike, .size = inner.size,
                             .has_fg = inner.has_fg, .has_bg = inner.has_bg,
                             .fg = inner.fg, .bg = inner.bg, .is_link = inner.is_link };
            frame.run = runs_add(runs, &run);
            if (frame.run < 0)
                goto oom;
        }
        stack[depth++] = frame;
        st = inner;
        continue;
    malformed:
        rich_free_parsed(text, runs, links, n_links);
        return -1;
    oom:
        rich_free_parsed(text, runs, links, n_links);
        return -1;
    }
    if (depth != 0) {
        rich_free_parsed(text, runs, links, n_links);
        return -1;
    }
    *text_out = text;
    *links_out = links;
    *n_links_out = n_links;
    return 0;
}

/* a face of the default family: bold and/or italic at a size; NULL
 * means the regular face at the UI size (the paragraph's own font) */
static fdk_font *rich_font_for(fdk_display *d, fdk_font *regular, bool bold, bool italic,
                           double px)
{
    fdk_font_info info;
    fdk_font_get_info(regular, &info);
    char found[sizeof info.path];
    const char *path = info.path;
    if (bold || italic) {
        /* the first face of the family with the weight and the slant
         * (the system's fonts, read once per look-up: the list is large
         * and lives on the heap) */
        int total = fdk_font_enumerate(NULL, 0);
        int cap = total < 2048 ? total : 2048;
        fdk_font_info *all = cap > 0 ? malloc((size_t)cap * sizeof *all) : NULL;
        path = NULL;
        if (all) {
            int n = fdk_font_enumerate(all, cap);
            for (int i = 0; i < n && !path; i++) {
                if (strcasecmp(all[i].family, info.family) != 0)
                    continue;
                bool face_bold = all[i].weight >= 600;
                if (face_bold != bold || all[i].italic_face != italic)
                    continue;
                memcpy(found, all[i].path, sizeof found);
                path = found;
            }
            free(all);
        }
        if (!path)
            return NULL; /* the family has no such face: the regular one */
    }
    double ui_px = fdk_font_pixel_height(regular);
    if (!bold && !italic && px == ui_px)
        return NULL;
    for (int i = 0; i < d->n_faces; i++)
        if (d->faces[i].px == px && strcmp(d->faces[i].path, path) == 0)
            return d->faces[i].font;
    if (d->n_faces >= (int)(sizeof d->faces / sizeof d->faces[0]))
        return NULL;
    fdk_font *f = fdk_font_load_px(path, 0, px);
    if (!f)
        return NULL;
    snprintf(d->faces[d->n_faces].path, sizeof d->faces[0].path, "%s", path);
    d->faces[d->n_faces].px = px;
    d->faces[d->n_faces].font = f;
    d->n_faces++;
    return f;
}

/* (re)build the paragraph when the text, the markup, the base colour
 * or the fonts changed */
static void rich_sync(fdk_widget *w, fdk_display *d, const fdk_theme *t)
{
    const char *source = d->is_markup && d->markup ? d->markup : (w->text ? w->text : "");
    fdk_color base = w->enabled ? t->text : t->text_dim;
    if (d->para && d->source && strcmp(d->source, source) == 0
        && d->base_at_build == base)
        return;
    fdk_paragraph *para = fdk_paragraph_create("", 0);
    if (!para)
        return;
    rich_runs runs = { 0 };
    rich_link *links = NULL;
    int n_links = 0;
    char *plain = NULL;
    if (d->is_markup && rich_parse(source, &plain, &runs, &links, &n_links) != 0) {
        fdk_paragraph_destroy(para);
        return; /* keep the previous paragraph */
    }
    if (d->para)
        fdk_paragraph_destroy(d->para);
    for (int i = 0; i < d->n_links; i++)
        free(d->links[i].uri);
    free(d->links);
    d->links = links;
    d->n_links = n_links;
    d->para = para;
    free(d->source);
    d->source = strdup(source);
    d->base_at_build = base;
    d->hover = d->current = d->pressed = -1;
    /* the faces the runs ask for */
    fdk_font *regular = fdk__w_default_font(t->font_size);
    if (!regular) {
        free(plain);
        free(runs.runs);
        return;
    }
    if (plain) {
        /* the markup's text (the paragraph was created empty) */
        fdk_paragraph *full = fdk_paragraph_create(plain, -1);
        free(plain);
        if (!full) {
            free(runs.runs);
            return;
        }
        fdk_paragraph_destroy(para);
        d->para = full;
        para = full;
    }
    fdk_paragraph_set_font(para, regular);
    double ui_px = fdk_font_pixel_height(regular);
    for (int i = 0; i < runs.n; i++) {
        const rich_run *r = &runs.runs[i];
        fdk_run_style style = { 0 };
        style.start = r->start;
        style.end = r->end < 0 ? -1 : r->end;
        style.underline = r->underline;
        style.strike = r->strike;
        style.foreground = r->is_link ? t->accent : (r->has_fg ? r->fg : base);
        style.background = r->has_bg ? r->bg : 0;
        if (r->bold || r->italic || r->size)
            style.font = rich_font_for(d, regular, r->bold, r->italic,
                                   ui_px * (r->size > 0 ? 1.2 : r->size < 0 ? 0.83 : 1.0));
        fdk_paragraph_add_style(para, &style);
    }
    free(runs.runs);
}

int fdk_widget_richtext_set_markup(fdk_widget *w, const char *markup)
{
    if (!w || w->type != FDK_W_RICHTEXT || !markup) {
        fdk__set_error("rich text: not a rich text label, or no markup");
        return -1;
    }
    fdk_display *d = disp_new(w);
    if (!d) {
        fdk__set_error("rich text: out of memory");
        return -1;
    }
    /* the trial parse keeps a malformed markup from changing anything */
    char *plain = NULL;
    rich_runs runs = { 0 };
    rich_link *links = NULL;
    int n_links = 0;
    if (rich_parse(markup, &plain, &runs, &links, &n_links) != 0) {
        fdk__set_error("rich text: malformed markup");
        return -1;
    }
    free(runs.runs);
    for (int i = 0; i < n_links; i++)
        free(links[i].uri);
    free(links);
    char *copy = strdup(markup);
    if (!copy) {
        fdk__set_error("rich text: out of memory");
        free(plain);
        return -1;
    }
    free(d->markup);
    d->markup = copy;
    /* the text the a11y tree and fdk_widget_text report: the markup's
     * (fdk_widget_set_text clears is_markup: set it again after) */
    fdk_widget_set_text(w, plain);
    d->is_markup = true;
    free(plain);
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
    return 0;
}

/* the link at a byte of the text (-1: none) */
static int rich_link_at(fdk_display *d, int byte)
{
    for (int i = 0; i < d->n_links; i++)
        if (byte >= d->links[i].start && byte < d->links[i].end)
            return i;
    return -1;
}

/* the link under a window position (-1: none) */
static int rich_link_at_point(fdk_widget *w, fdk_display *d, const fdk_theme *t, int x, int y)
{
    if (!d->para || d->n_links == 0)
        return -1;
    fdk_caret_affinity aff;
    int byte = fdk_paragraph_hit_test(d->para, (x - w->x - t->pad) * 64,
                                      (y - w->y - t->pad) * 64, &aff);
    if (byte < 0)
        return -1;
    return rich_link_at(d, byte);
}

static void rich_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    fdk_display *d = disp_new(w);
    if (!d) {
        *mw = 0;
        *mh = 0;
        return;
    }
    rich_sync(w, d, t);
    if (!d->para) {
        *mw = t->pad * 2;
        *mh = t->pad * 2;
        return;
    }
    int avail = 0;
    if (w->label_wrap) {
        if (w->fixed_w > 0)
            avail = w->fixed_w - 2 * t->pad;
        else if (w->w > 2 * t->pad)
            avail = w->w - 2 * t->pad;
    }
    fdk_paragraph_set_width(d->para, avail > 0 ? avail * 64 : 0);
    fdk_text_align align = FDK_TEXT_ALIGN_START;
    if (w->label_align == FDK_ALIGN_CENTER)
        align = FDK_TEXT_ALIGN_CENTER;
    else if (w->label_align == FDK_ALIGN_END)
        align = FDK_TEXT_ALIGN_END;
    fdk_paragraph_set_align(d->para, align);
    int width = fdk_paragraph_width_266(d->para);
    *mw = (avail > 0 ? avail * 64 : width + 32) / 64 + t->pad * 2;
    *mh = (fdk_paragraph_height_266(d->para) + 32) / 64 + t->pad * 2;
}

static void rich_paint(fdk_canvas *cv, fdk_widget *w, const fdk_theme *t, fdk_font *font)
{
    (void)font;
    fdk_display *d = disp_of(w);
    if (!d || !d->para)
        return;
    int x = (w->x + t->pad) * 64, y = (w->y + t->pad) * 64;
    /* the hover and the keyboard position highlight the link's boxes */
    int highlight = d->pressed >= 0 ? d->pressed : d->hover;
    if (highlight >= 0 && highlight < d->n_links) {
        fdk_rect_266 boxes[8];
        int n = fdk_paragraph_selection_rects(d->para, d->links[highlight].start,
                                              d->links[highlight].end, boxes, 8);
        for (int i = 0; i < n && i < 8; i++) {
            fdk_canvas_fill_rect(cv, w->x + t->pad + boxes[i].x / 64 - 1,
                                 w->y + t->pad + boxes[i].y / 64,
                                 boxes[i].w / 64 + 2, boxes[i].h / 64,
                                 mix(t->window_bg, t->accent, 0.2));
        }
    }
    fdk_canvas_draw_paragraph(cv, d->para, x, y);
    if (d->current >= 0 && d->current < d->n_links
        && fdk__w_wstate(w->win) && fdk__w_wstate(w->win)->focus == w) {
        /* the keyboard's link: a focus ring around its boxes */
        fdk_rect_266 boxes[8];
        int n = fdk_paragraph_selection_rects(d->para, d->links[d->current].start,
                                              d->links[d->current].end, boxes, 8);
        for (int i = 0; i < n && i < 8; i++)
            fdk_canvas_draw_rect(cv, w->x + t->pad + boxes[i].x / 64 - 1,
                                 w->y + t->pad + boxes[i].y / 64 - 1,
                                 boxes[i].w / 64 + 2, boxes[i].h / 64 + 2, t->accent);
    }
}

/* ------------------------------------------------------ measure/paint --- */

void fdk__display_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    switch (w->type) {
    case FDK_W_LEVELBAR:
        if (w->vertical) {
            *mw = 10;
            *mh = w->fixed_h ? w->fixed_h : 120;
        } else {
            *mw = w->fixed_w ? w->fixed_w : 120;
            *mh = 10;
        }
        break;
    case FDK_W_LCD: {
        fdk_display *d = disp_new(w);
        lcd_cell c = lcd_cell_of(t);
        int cells = d ? d->digits + (d->decimals ? 1 : 0) : 4;
        *mw = t->pad * 2 + cells * c.w + (cells - 1) * c.gap + c.w / 2;
        *mh = c.h + t->pad * 2;
        break;
    }
    case FDK_W_INFOBAR:
        infobar_measure(w, t, mw, mh);
        break;
    case FDK_W_RICHTEXT:
        rich_measure(w, t, mw, mh);
        break;
    default:
        break;
    }
}

void fdk__display_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font)
{
    switch (w->type) {
    case FDK_W_LEVELBAR:
        level_paint(cv, w, t);
        break;
    case FDK_W_LCD:
        lcd_paint(cv, w, t);
        break;
    case FDK_W_INFOBAR:
        infobar_paint(cv, w, t, font);
        break;
    case FDK_W_RICHTEXT:
        rich_paint(cv, w, t, font);
        break;
    default:
        break;
    }
}

/* the cursor over a display widget: -1 lets the generic rule decide */
int fdk__display_cursor(fdk_widget *w, int x, int y)
{
    fdk_display *d = disp_of(w);
    if (!d)
        return -1;
    fdk_theme t = fdk__w_theme_of(fdk__w_wstate(w->win));
    if (w->type == FDK_W_RICHTEXT)
        return rich_link_at_point(w, d, &t, x, y) >= 0 ? FDK_CURSOR_POINTER : -1;
    if (w->type == FDK_W_INFOBAR && infobar_on_close(w, x, y, &t))
        return FDK_CURSOR_POINTER;
    return -1;
}

/* the pointer and the keyboard of the display widgets; true when the
 * event was consumed */
bool fdk__display_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev);
bool fdk__display_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev)
{
    (void)win;
    fdk_display *d = disp_of(w);
    if (!d || !w->enabled)
        return false;
    fdk_theme t = fdk__w_theme_of(fdk__w_wstate(w->win));
    if (w->type == FDK_W_INFOBAR) {
        if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.button == 1) {
            bool on = infobar_on_close(w, ev->as.button.x, ev->as.button.y, &t);
            if (ev->as.button.down) {
                d->pressed = on ? 0 : -1;
                if (on)
                    fdk__w_mark_dirty(w);
                return on;
            }
            if (d->pressed == 0) {
                d->pressed = -1;
                fdk__w_mark_dirty(w);
                if (on && w->handlers.on_close)
                    w->handlers.on_close(w, 0, w->user);
                return true;
            }
        }
        return false;
    }
    if (w->type != FDK_W_RICHTEXT)
        return false;
    if (ev->type == FDK_EVENT_POINTER_MOTION) {
        int link = rich_link_at_point(w, d, &t, ev->as.motion.x, ev->as.motion.y);
        if (link != d->hover) {
            d->hover = link;
            fdk__w_mark_dirty(w);
        }
        return false;
    }
    if (ev->type == FDK_EVENT_POINTER_BUTTON && ev->as.button.button == 1) {
        int link = rich_link_at_point(w, d, &t, ev->as.button.x, ev->as.button.y);
        if (ev->as.button.down) {
            d->pressed = link;
            if (link >= 0) {
                d->current = link;
                fdk__w_mark_dirty(w);
                return true;
            }
            return false;
        }
        if (d->pressed >= 0) {
            int fired = d->pressed == link ? link : -1;
            d->pressed = -1;
            fdk__w_mark_dirty(w);
            if (fired >= 0 && w->handlers.on_menu)
                w->handlers.on_menu(w, fired, w->user);
            return true;
        }
        return false;
    }
    if (ev->type == FDK_EVENT_KEY && ev->as.key.down) {
        int n = d->n_links;
        if (!n)
            return false;
        int cur = d->current;
        switch (ev->as.key.sym) {
        case FDK_KEY_LEFT:
        case FDK_KEY_UP:
            d->current = cur > 0 ? cur - 1 : 0;
            break;
        case FDK_KEY_RIGHT:
        case FDK_KEY_DOWN:
            d->current = cur < n - 1 ? cur + 1 : n - 1;
            break;
        case FDK_KEY_HOME:
            d->current = 0;
            break;
        case FDK_KEY_END:
            d->current = n - 1;
            break;
        case FDK_KEY_ENTER:
        case FDK_KEY_SPACE:
            if (d->current >= 0 && w->handlers.on_menu)
                w->handlers.on_menu(w, d->current, w->user);
            return true;
        default:
            return false;
        }
        fdk__w_mark_dirty(w);
        return true;
    }
    return false;
}
