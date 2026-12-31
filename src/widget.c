/*
 * widget.c — Phase 3's retained widget tree, in raw C.
 *
 * Design: one root widget per window, a tree of typed widgets. The
 * layout pass measures bottom-up (content sizes) and assigns top-down
 * (stack containers, alignment, fixed sizes). Repaint is
 * damage-driven: a widget marks itself (and ancestors up to a covering
 * one) dirty; fdk_widget_frame repaints each dirty rect with the
 * canvas clip set to it, so an idle frame touches no pixels. Input is
 * dispatched to the tree by fdk_widget_dispatch: hit-testing for
 * pointer events, focus for keys.
 */
#include <limits.h>
#include "fdk_internal.h"
#include "widget_internal.h"

#include "fdk/fdk_unicode.h"

#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

/* widget_data.c: C's tree view, table and calendar */
void fdk__data_click(fdk_widget *w, int x, int y, int click_count);
void fdk__data_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                       int *mh);
void fdk__data_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                     fdk_font *f);
bool fdk__data_dispatch(fdk_widget *w, const fdk_event *ev,
                        fdk_font *f);

/* widget_split.c: C's split pane + label upgrades */
int fdk__label_wrapped_lines(fdk_widget *w, fdk_font *f, int width);
void fdk__split_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                        int *mh);
void fdk__split_assign(fdk_widget *w);
void fdk__split_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t);
bool fdk__split_dispatch(fdk_widget *w, const fdk_event *ev);

/* widget_controls.c: C's new widget set */
void fdk__controls_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                           int *mh);
void fdk__controls_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                         fdk_font *f);
bool fdk__controls_dispatch(fdk_window *win, fdk_widget *w,
                             const fdk_event *ev);

/* widget_list.c: B2's list management, navigation, scrollbars */
bool fdk__list_key(fdk_widget *w, const fdk_event *ev);
void fdk__list_activate_or_multi(fdk_widget *w, int row,
                                  int click_count, uint32_t mods);
void fdk__list_sync_scrollbars(fdk_widget *w);

/* widget_entry.c: B1's entry interactions */
bool fdk__entry_press(fdk_widget *e, fdk_font *f, int px, int py,
                      int click_count);
bool fdk__entry_drag(fdk_widget *e, fdk_font *f, int px);
bool fdk__entry_key(fdk_widget *e, const fdk_event *ev,
                      fdk_font *f);
void fdk__entry_insert(fdk_widget *e, const char *utf8, size_t n);
void fdk__entry_delete(fdk_widget *e, bool forward);
bool fdk__entry_undo(fdk_widget *e);
bool fdk__entry_redo(fdk_widget *e);
void fdk__entry_forget_undo(fdk_widget *e);
const char *fdk__entry_display(fdk_widget *e, char *buf, size_t cap);

/* widget_layout.c: A3's overlay/flow containers and layout setters */
void fdk__overlay_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                          int *mh);
void fdk__overlay_assign(fdk_widget *w);
void fdk__flow_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                        int *mh);
void fdk__flow_assign(fdk_widget *w);

/* widget_image.c: the FDK_W_IMAGE widget */
void fdk__image_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                         int *mh);
void fdk__image_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                      fdk_font *f);
void fdk__image_destroy(fdk_widget *w);

/* widget_menu.c: the menu system on FDK_W_MENUBAR */
void fdk__menubar_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                          int *mh);
void fdk__menubar_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                        fdk_font *f);
bool fdk__menubar_dispatch(fdk_window *win, fdk_widget *bar,
                           const fdk_event *ev);
bool fdk__menu_dispatch(fdk_window *, fdk_widget *, const fdk_event *);
bool fdk__menu_accelerate(fdk_window *, fdk_widget *, const fdk_event *);
void fdk__menu_destroy(fdk_widget *w);
bool fdk__menu_is_menu(fdk_widget *w);

#include "widget_internal.h"

/* widget_win and struct fdk_widget live in widget_internal.h */

static widget_win *wstate(fdk_window *win)
{
    if (!win || !win->widgets)
        return NULL;
    return win->widgets;
}

/* layout and paint see the theme with its metrics scaled */
static fdk_theme theme_of(widget_win *ws)
{
    fdk_theme t = ws->theme;
    /* calloc zeroed the scale once; a scale <= 0 is never meaningful */
    double s = ws->scale > 0 ? ws->scale : 1.0;
    if (s != 1.0) {
        if (t.font_size * s < 4)
            return t; /* never scale text below readable */
        t.font_size = (int)(t.font_size * s + 0.5);
        t.pad = (int)(t.pad * s + 0.5);
        t.spacing = (int)(t.spacing * s + 0.5);
    }
    return t;
}


/* -------------------------------------------------------------- theme --- */

void fdk_theme_default(fdk_theme *t)
{
    if (!t)
        return;
    t->window_bg = FDK_RGB(0x12, 0x12, 0x1A);
    t->widget_bg = FDK_RGB(0x1C, 0x1C, 0x28);
    /* hover must be visible on real screens: a +10 step once read as
     * "no hover highlight" */
    t->widget_bg_hover = FDK_RGB(0x34, 0x34, 0x4A);
    t->widget_bg_active = FDK_RGB(0x3E, 0x3E, 0x58);
    t->border = FDK_RGB(0x50, 0x50, 0x64);
    t->text = FDK_RGB(0xE8, 0xE8, 0xF0);
    t->text_dim = FDK_RGB(0x90, 0x90, 0xA0);
    t->accent = FDK_RGB(0x53, 0xE0, 0xD3);
    t->font_size = 16;
    t->pad = 8;
    t->spacing = 8;
}

/* .fdktheme: "key = #rrggbb" or "key = number"; unknown keys are kept
 * so themes can carry forward-looking values. Returns 0 on success. */
int fdk_theme_load(fdk_theme *t, const char *path)
{
    return fdk__theme_parse(t, NULL, path);
}

int fdk__theme_parse(fdk_theme *t, fdk_design *d, const char *path)
{
    if (!t || !path)
        return -1;
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fdk__set_error("widget: cannot open theme %s", path);
        return -1;
    }
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl)
            *nl = '\0';
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *key = line, *val = eq + 1;
        while (*key == ' ' || *key == '\t')
            key++;
        while (*val == ' ' || *val == '\t')
            val++;
        char *end = key + strlen(key);
        while (end > key && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = '\0';
        if (!*key || !*val)
            continue;
        fdk_color *col = NULL;
        if (strcmp(key, "window_bg") == 0)
            col = &t->window_bg;
        else if (strcmp(key, "widget_bg") == 0)
            col = &t->widget_bg;
        else if (strcmp(key, "widget_bg_hover") == 0)
            col = &t->widget_bg_hover;
        else if (strcmp(key, "widget_bg_active") == 0)
            col = &t->widget_bg_active;
        else if (strcmp(key, "border") == 0)
            col = &t->border;
        else if (strcmp(key, "text") == 0)
            col = &t->text;
        else if (strcmp(key, "text_dim") == 0)
            col = &t->text_dim;
        else if (strcmp(key, "accent") == 0)
            col = &t->accent;
        else if (strcmp(key, "font_size") == 0 || !strcmp(key, "pad")
                 || !strcmp(key, "spacing")) {
            long value = strtol(val, &end, 10);
            if (end != val && value >= 0 && value <= 4096) {
                if (!strcmp(key, "font_size") && value > 0)
                    t->font_size = (int)value;
                if (!strcmp(key, "pad"))
                    t->pad = (int)value;
                if (!strcmp(key, "spacing"))
                    t->spacing = (int)value;
            }
        } else if (d) {
            struct { const char *key; fdk_color *color; } extra[] = {
                {"view_bg", &d->view_bg}, {"headerbar", &d->headerbar},
                {"card", &d->card}, {"accent_fg", &d->accent_fg},
                {"destructive", &d->destructive}, {"success", &d->success},
                {"warning", &d->warning}, {"error", &d->error},
                {"disabled", &d->disabled}, {"focus_ring", &d->focus_ring},
                {"selection", &d->selection}, {"scrollbar", &d->scrollbar},
                {"shadow", &d->shadow}, {"accent_hover", &d->accent_hover},
                {"accent_active", &d->accent_active}
            };
            for (size_t i = 0; i < sizeof extra / sizeof *extra; i++)
                if (!strcmp(key, extra[i].key))
                    col = extra[i].color;
        }
        if (col && val[0] == '#' && strspn(val+1, "0123456789abcdefABCDEF") == 6) {
            *col = 0xff000000u | (unsigned)strtoul(val+1, NULL, 16);
            if (d && col == &t->accent)
                fdk__design_accent(d, *col);
        }
    }
    fclose(fp);
    return 0;
}

/* -------------------------------------------------------------- damage --- */

/* mark dirty with an explicit rect (the widget's own, or the union of
 * its old and new rects). An invisible widget cannot repaint itself, so
 * the promotion only stops at a VISIBLE ancestor that covers the rect:
 * hiding a popup once marked only the popup, its pixels stayed on
 * screen until the next unrelated repaint erased them. */
static void mark_dirty_rect(fdk_widget *w, int x, int y, int ww, int hh)
{
    /* A viewport clips its entire subtree, including partial repaints. */
    for (fdk_widget *p = w->parent; p; p = p->parent)
        if (p->scrolled) p->dirty = true;
    for (fdk_widget *p = w; p; p = p->parent) {
        p->dirty = true; /* the widget itself and its ancestors repaint */
        /* Stop at the first ancestor that covers the damage: painting it
         * clears the shared background and then repaints this widget.
         * The widget itself counts as dirty but not as a covering
         * repaint: a transparent label must have its parent's background
         * redrawn under the new text, or every update overdraws the old
         * glyphs (the calculator display was the visible case). */
        if (p != w && p->visible && p->w >= 1 && p->h >= 1 && x >= p->x
            && y >= p->y && x + ww <= p->x + p->w
            && y + hh <= p->y + p->h)
            break;
    }
}

static void mark_dirty(fdk_widget *w)
{
    mark_dirty_rect(w, w->x, w->y, w->w, w->h);
}

static int thumb_height(const fdk_widget *w)
{
    int track = w->h - 4;
    int height = (int)(track * w->thumb);
    if (height < 8) height = 8;
    return height > track ? track : height;
}

static void paint_widget(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                         fdk_font *font);
static void clear_subtree(fdk_widget *w);

/* ------------------------------------------------------------- measure --- */

/* the default font, cached per process (defined below) */
static fdk_font *default_font(int size);
static void te_paint(fdk_widget *w, fdk_canvas *cv, const fdk_theme *t,
                     fdk_font *font);
static void te_caret_at(fdk_widget *w, const fdk_theme *t, fdk_font *font,
                        int px, int py);
static bool te_key(fdk_widget *w, const fdk_event *ev, const fdk_theme *t);
static bool te_save(fdk_widget *w);
static char *te_text(fdk_widget *w);
static void te_set(fdk_widget *w, const char *utf8);

static void te_delete_range(fdk_widget *w, int from, int to);
static void te_sel(const fdk_widget *w, int *start, int *end);
static void te_marks_clamp(fdk_widget *w);
static int tabs_hit(fdk_widget *w, const fdk_theme *t, fdk_font *font,
                    int px, bool *close_box);
static void tabs_apply(fdk_widget *w);

static void text_size(const fdk_theme *t, const char *text, int *w, int *h)
{
    fdk_font *f = default_font(t ? t->font_size : 16);
    if (!f) { /* no font: a conservative estimate keeps layout sane */
        *w = (int)strlen(text) * 8;
        *h = 16;
        return;
    }
    *w = fdk_text_width(f, text, -1);
    *h = fdk_font_ascent(f) + fdk_font_descent(f);
}

static void widget_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                           int *mh);

/* fixed sizes are logical pixels: the metric scale grows them with
 * the fonts (at 1.5x a fixed 96px text view once kept 24px text
 * overflowing its box) */
static int fix_px(int v, double scale)
{
    return scale > 0 && scale != 1.0 ? (int)(v * scale + 0.5) : v;
}

/* a container's natural size wraps its children (recursively) */
static void builtin_vt_measure(fdk_widget *w, const fdk_theme *t,
                               int *mw, int *mh, void *user);
static void builtin_vt_assign(fdk_widget *w, int inner_x, int inner_y,
                              int inner_w, int inner_h, void *user);

/* the built-in layouts ON the interface: one vtable, installable
 * like a custom manager (fdk_layout_builtin_new) and called by the
 * container's default path — the same algorithms, one shape */
const fdk_layout_vtable fdk__builtin_layout_vt = {
    .measure = builtin_vt_measure,
    .assign = builtin_vt_assign,
};

static void container_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                              int *mh)
{
    if (w->layout_manager) {
        /* Phase 1: the custom manager sizes the content; this branch
         * mirrors the scrolled one — the manager's answer is the
         * container's own natural size */
        fdk__lm_measure(w, t, mw, mh);
        return;
    }
    if (w->scrolled) {
        /* A3 ScrolledContainer: the viewport is its own (fixed) size;
         * the content child is measured for scroll_max separately */
        *mw = w->fixed_w ? w->fixed_w : 100;
        *mh = w->fixed_h ? w->fixed_h : 60;
        return;
    }
    /* the built-in algorithms through the interface's own shape
     * (the same vtable fdk_layout_builtin_new installs) */
    builtin_vt_measure(w, t, mw, mh, NULL);
    *mw += w->pad * 2;
    *mh += w->pad * 2;
    if (*mw < 0)
        *mw = 0;
    if (*mh < 0)
        *mh = 0;
}

/* The built-in stack/box/grid algorithms in the layout-manager
 * interface's shape: content semantics (no padding — the caller, or
 * the manager dispatch, frames it), inner-rect assign. This is the
 * vtable fdk_layout_builtin_new() installs; the container's default
 * path calls the same functions. */
static void builtin_vt_measure(fdk_widget *w, const fdk_theme *t,
                               int *mw, int *mh, void *user)
{
    (void)user;
    int main = 0, cross = 0, n = 0;
    if (w->dir == FDK_DIR_GRID) {
        int cols = w->grid_cols > 0 ? w->grid_cols : 1;
        int *colw = calloc((size_t)cols, sizeof(int));
        int *rowh = calloc((size_t)(w->n_children / cols + 1), sizeof(int));
        if (!colw || !rowh) {
            free(colw);
            free(rowh);
            *mw = 0;
            *mh = 0;
            return;
        }
        int rows = 0;
        for (int i = 0; i < w->n_children; i++) {
            fdk_widget *c = w->children[i];
            if (c->abs || !c->visible)
                continue;
            int cw, ch;
            widget_measure(c, t, &cw, &ch);
            /* fixed sizes override the natural ones — the assign
             * branch honors them; the measure must too, or the
             * container's own rect ended before its children
             * (hits below it then missed) */
            double s = wstate(w->win)->scale;
            if (c->fixed_w > 0)
                cw = fix_px(c->fixed_w, s);
            if (c->fixed_h > 0)
                ch = fix_px(c->fixed_h, s);
            int col = i % cols, row = i / cols;
            if (cw > colw[col])
                colw[col] = cw;
            if (ch > rowh[row])
                rowh[row] = ch;
            rows = row + 1;
        }
        int width = 0, height = 0;
        for (int c = 0; c < cols; c++)
            width += colw[c] + (c ? w->spacing : 0);
        for (int r = 0; r < rows; r++)
            height += rowh[r] + (r ? w->spacing : 0);
        free(colw);
        free(rowh);
        *mw = width;
        *mh = height;
        return;
    }
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (c->abs || !c->visible)
            continue;
        int cw, ch;
        widget_measure(c, t, &cw, &ch);
        /* a fixed size overrides the natural one in both branches
         * (a fixed-size list once leaked its natural 800px height
         * into its row's measure) */
        double s = wstate(w->win)->scale;
        if (c->fixed_w > 0)
            cw = fix_px(c->fixed_w, s);
        if (c->fixed_h > 0)
            ch = fix_px(c->fixed_h, s);
        if (w->dir == FDK_DIR_V) {
            main += ch;
            if (cw > cross)
                cross = cw;
        } else {
            main += cw;
            if (ch > cross)
                cross = ch;
        }
        n++;
    }
    if (n > 1)
        main += w->spacing * (n - 1);
    if (n == 0)
        cross = 0;
    if (w->dir == FDK_DIR_V) {
        *mw = cross;
        *mh = main;
    } else {
        *mw = main;
        *mh = cross;
    }
}


/* Phase 1: the pinch recognizer's state; the gesture list on a
 * widget owns it (freed with the widget, along with its hook) */
struct fdk_gesture_impl {
    struct fdk_gesture_impl *next;  /* the widget's list */
    double threshold;
    double accum;            /* the accumulated scale increments */
    fdk_pinch_fn on_pinch;
    void *user;
    fdk_widget *w;           /* the attached widget */
    uint64_t hook;           /* the capture hook id */
};
static bool dispatch_target(fdk_window *win, widget_win *ws,
                            const fdk_event *ev, fdk_widget *target);

/* heap text (A1): every widget's text is unlimited; growth is
 * geometric and the empty string is a shared static. */
static char g_empty_text[1] = ""; /* never freed, never realloc'd */

static void text_free(fdk_widget *w)
{
    if (w->text && w->text != g_empty_text)
        free(w->text);
    w->text = g_empty_text;
}

/* replace the text with a copy of s (empty -> the shared static).
 * Returns false only on OOM (the widget keeps the old text then). */
static bool text_set(fdk_widget *w, const char *s)
{
    size_t n = strlen(s);
    if (n == 0) {
        text_free(w);
        return true;
    }
    if (w->text == g_empty_text)
        w->text = NULL;
    char *p = malloc(n + 1);
    if (!p)
        return false;
    memcpy(p, s, n + 1);
    text_free(w);
    w->text = p;
    return true;
}

/* make room for n more bytes at the caret (entry inserts); the text
 * stays NUL-terminated. 0 on success, -1 on OOM. */
static int w_grow_text_for_insert(fdk_widget *w, size_t n)
{
    size_t old = strlen(w->text);
    char *p = realloc(w->text == g_empty_text ? NULL : w->text,
                      old + n + 1);
    if (!p)
        return -1;
    if (w->text == g_empty_text)
        p[0] = '\0'; /* the fresh buffer is a valid empty string */
    w->text = p;
    return 0;
}

/* children array growth (A2): unlimited children, geometric */
static bool children_reserve(fdk_widget *w, int need)
{
    if (need <= w->cap_children)
        return true;
    int cap = w->cap_children ? w->cap_children * 2 : 8;
    while (cap < need)
        cap *= 2;
    fdk_widget **c = fdk__mem_grow(w->children, (size_t)cap,
                                   sizeof *c);
    if (!c) {
        fdk__set_error("widget: out of memory for children");
        return false;
    }
    w->children = c;
    w->cap_children = cap;
    return true;
}

static int line_height(const fdk_theme *t, fdk_font *f)
{
    (void)t;
    return fdk_font_ascent(f) + fdk_font_descent(f);
}

static void widget_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                           int *mh)
{
    *mw = t->pad * 2;
    *mh = t->pad * 2;
    int tw = 0, th = 0;
    switch (w->type) {
    case FDK_W_CUSTOM:
        if (w->custom.measure) w->custom.measure(w, mw, mh, w->custom_user);
        if (*mw < 0) *mw = 0;
        if (*mh < 0) *mh = 0;
        break;
    case FDK_W_CONTAINER:
        container_measure(w, t, mw, mh);
        break;
    case FDK_W_BUTTON:
    case FDK_W_LABEL:
        text_size(t, w->text, &tw, &th);
        *mw = tw + t->pad * 2;
        *mh = th + t->pad * 2;
        if (w->type == FDK_W_LABEL && w->label_wrap && w->fixed_w > 0) {
            /* C label upgrade: a wrapped label's height grows with the
             * lines at its fixed width */
            fdk_font *f = default_font(t->font_size);
            if (f) {
                int lines = fdk__label_wrapped_lines(w, f,
                                                     w->fixed_w
                                                         - t->pad * 2);
                *mh = lines * (fdk_font_ascent(f) + fdk_font_descent(f))
                      + t->pad * 2;
            }
        }
        break;
    case FDK_W_ENTRY:
        text_size(t, w->text[0] ? w->text : " ", &tw, &th);
        *mw = (w->expand ? 0 : tw) + t->pad * 2 + 2;
        *mh = th + t->pad * 2 + 2;
        break;
    case FDK_W_TEXTEDIT: /* content size: the app sets it (a fallback
                           * 240x120 keeps it visible in plain layouts) */
        *mw = w->fixed_w ? w->fixed_w : 240;
        *mh = w->fixed_h ? w->fixed_h : 120;
        break;
    case FDK_W_MENUBAR:
        fdk__menubar_measure(w, t, mw, mh);
        break;
    case FDK_W_IMAGE:
        fdk__image_measure(w, t, mw, mh);
        break;
    case FDK_W_OVERLAY:
        fdk__overlay_measure(w, t, mw, mh);
        break;
    case FDK_W_FLOW:
        fdk__flow_measure(w, t, mw, mh);
        break;
    case FDK_W_STACK:
    case FDK_W_REVEALER:
    case FDK_W_FORM:
        fdk__containers_measure(w, t, mw, mh);
        break;
    case FDK_W_EMOJICHOOSER:
        fdk__emoji_measure(w, t, mw, mh);
        break;
    case FDK_W_SLIDER:
    case FDK_W_PROGRESS:
    case FDK_W_SPIN:
    case FDK_W_COMBO:
    case FDK_W_SWITCH:
    case FDK_W_SPINNER:
    case FDK_W_SEPARATOR:
    case FDK_W_STATUSBAR:
    case FDK_W_LINK:
        fdk__controls_measure(w, t, mw, mh);
        break;
    case FDK_W_LEVELBAR:
    case FDK_W_LCD:
    case FDK_W_INFOBAR:
    case FDK_W_RICHTEXT:
        fdk__display_measure(w, t, mw, mh);
        break;
    case FDK_W_TOGGLE:
    case FDK_W_MENUBUTTON:
    case FDK_W_SPLITBUTTON:
    case FDK_W_BUTTONBOX:
    case FDK_W_COLORBUTTON:
    case FDK_W_FONTBUTTON:
    case FDK_W_FILEBUTTON:
        fdk__buttons_measure(w, t, mw, mh);
        break;
    case FDK_W_DIAL:
    case FDK_W_RANGESLIDER:
    case FDK_W_KEYSEQ:
        fdk__input_measure(w, t, mw, mh);
        break;
    case FDK_W_GROUPBOX:
    case FDK_W_TOOLBAR:
    case FDK_W_EXPANDER: {
        int cw, ch;
        builtin_vt_measure(w, t, &cw, &ch, NULL);
        text_size(t, w->text, &tw, &th);
        int header = w->type == FDK_W_TOOLBAR ? 0 : th + 4;
        *mw = (cw > tw + 16 ? cw : tw + 16) + 2 * w->pad;
        *mh = header + ch + 2 * w->pad;
        break;
    }
    case FDK_W_SPLIT:
        fdk__split_measure(w, t, mw, mh);
        break;
    case FDK_W_TREE:
    case FDK_W_TABLE:
    case FDK_W_CALENDAR:
        fdk__data_measure(w, t, mw, mh);
        break;
    case FDK_W_TABS: /* the strip: one tab row; pages are siblings */
        text_size(t, "X", &tw, &th);
        *mw = w->fixed_w ? w->fixed_w : tw + t->pad * 8;
        *mh = w->fixed_h ? w->fixed_h : th + t->pad * 2;
        break;
    case FDK_W_CHECKBOX:
    case FDK_W_RADIO:
        text_size(t, w->text, &tw, &th);
        *mw = tw + t->pad * 2 + th + 8; /* box + gap + text */
        *mh = th + t->pad * 2;
        break;
    case FDK_W_TEXTVIEW: {
        /* Fixed dimensions supersede natural size. Avoid reshaping an
         * entire document on each keystroke in a sibling entry. */
        if (w->fixed_w > 0 && w->fixed_h > 0) {
            *mw = w->fixed_w;
            *mh = w->fixed_h;
            break;
        }
        fdk_font *f = default_font(t->font_size);
        if (!f)
            break;
        int widest = 0, lines = 0;
        const char *line = w->text;
        for (;;) {
            const char *nl = strchr(line, '\n');
            size_t len = nl ? (size_t)(nl - line) : strlen(line);
            int width = len ? fdk_text_width(f, line, (int)len) : 0;
            if (width > widest)
                widest = width;
            lines++;
            if (!nl)
                break;
            line = nl + 1;
        }
        /* Wrapping happens at the assigned size. Natural width is
         * the widest unwrapped line, measured without its newline. */
        *mw = widest + t->pad * 2;
        *mh = (w->expand ? 1 : lines) * line_height(t, f) + t->pad * 2;
        break;
    }
    case FDK_W_LIST: {
        fdk_font *f = default_font(t->font_size);
        if (!f)
            break;
        int widest = 0;
        for (int i = 0; i < w->n_items; i++) {
            int wpx = fdk_text_width(f, w->items[i], -1);
            if (wpx > widest)
                widest = wpx;
        }
        *mw = widest + t->pad * 2;
        /* An expanding list needs a viewport, even with thousands of rows. */
        *mh = (w->expand ? 1 : w->n_items) * (line_height(t, f) + 2 * t->pad) + t->pad * 2;
        break;
    }
    case FDK_W_SCROLLBAR:
        *mw = 14;
        *mh = 24 + t->pad * 2; /* small until the layout stretches it */
        break;
    }
}

/* -------------------------------------------------------------- layout --- */

/* bottom-up content sizes, then top-down assignment */
static void assign_abs_children(fdk_widget *w, fdk_theme *t);

static void layout_assign(fdk_widget *w, int x, int y, int width, int height)
{
    w->x = x;
    w->y = y;
    widget_win *ws = wstate(w->win);
    fdk_theme t = theme_of(ws);

    /* fixed size widgets keep their own footprint (logical px) */
    double sc = wstate(w->win)->scale;
    if (w->fixed_w > 0)
        width = fix_px(w->fixed_w, sc);
    if (w->fixed_h > 0)
        height = fix_px(w->fixed_h, sc);
    w->w = width;
    w->h = height;

    /* Phase 1: the custom allocation hook — after the rect lands,
     * before anything draws. The same rect draw/input already see. */
    if (w->type == FDK_W_CUSTOM && w->custom.assign)
        w->custom.assign(w, x, y, width, height, w->custom_user);

    if (w->layout_manager) {
        /* Phase 1: the custom manager assigns; absolute children keep
         * their positions (the same rule the built-in layouts apply) */
        fdk__lm_assign(w);
        assign_abs_children(w, &t);
        return;
    }
    if (w->type == FDK_W_OVERLAY || w->type == FDK_W_FLOW) {
        /* A3 containers lay their children out themselves */
        if (w->n_children > 0) {
            if (w->type == FDK_W_OVERLAY)
                fdk__overlay_assign(w);
            else
                fdk__flow_assign(w);
        }
        return;
    }
    if (w->type == FDK_W_STACK || w->type == FDK_W_REVEALER || w->type == FDK_W_FORM) {
        if (w->n_children > 0)
            fdk__containers_assign(w);
        return;
    }
    if (w->type == FDK_W_SPLIT) { /* C: the split pane assigns both */
        fdk__split_assign(w);
        assign_abs_children(w, &t);
        return;
    }
    if (w->type == FDK_W_GROUPBOX || w->type == FDK_W_TOOLBAR ||
        w->type == FDK_W_EXPANDER) {
        int tw, th;
        text_size(&t, w->text, &tw, &th);
        int header = w->type == FDK_W_TOOLBAR ? 0 : th + 4;
        builtin_vt_assign(w, x + w->pad, y + w->pad + header,
                          width - 2 * w->pad, height - 2 * w->pad - header, NULL);
        return;
    }
    if (w->type == FDK_W_INFOBAR) { /* its buttons sit at the end edge */
        fdk__display_assign_children(w, &t);
        return;
    }
    if (w->type == FDK_W_BUTTONBOX) { /* its buttons form a row */
        fdk__buttons_assign_children(w, &t);
        return;
    }
    if (w->scrolled) {
        /* A3 ScrolledContainer: children keep their natural size at
         * the top-left of the content origin (y - scroll); the paint
         * pass clips to the viewport */
        fdk_theme t2 = theme_of(ws);
        int content_bottom = w->y + w->pad;
        for (int i = 0; i < w->n_children; i++) {
            fdk_widget *c = w->children[i];
            if (!c->visible)
                continue;
            int cw = 0, ch = 0;
            widget_measure(c, &t2, &cw, &ch);
            if (c->fixed_w > 0)
                cw = fix_px(c->fixed_w, sc);
            if (c->fixed_h > 0)
                ch = fix_px(c->fixed_h, sc);
            if (w->align == FDK_ALIGN_FILL && !c->fixed_w)
                cw = width > w->pad * 2 ? width - w->pad * 2 : 0;
            int cx = w->x + w->pad, cy = w->y + w->pad;
            if (w->align == FDK_ALIGN_CENTER) {
                cx += (width - 2 * w->pad - cw) / 2;
                if (ch < height - 2 * w->pad)
                    cy += (height - 2 * w->pad - ch) / 2;
            }
            layout_assign(c, cx, cy - w->scroll, cw, ch);
            if (w->y + w->pad + ch > content_bottom)
                content_bottom = w->y + w->pad + ch;
        }
        w->content_h = content_bottom - w->y + w->pad + 2;
        int limit = fdk_widget_scroll_max(w);
        if (w->scroll > limit) {
            w->scroll = limit;
            layout_assign(w, x, y, width, height);
            return;
        }
        assign_abs_children(w, &t2);
        return;
    }
    if (w->type != FDK_W_CONTAINER || w->n_children == 0)
        return;
    /* the built-in algorithms through the interface's own shape (the
     * same vtable fdk_layout_builtin_new installs) */
    builtin_vt_assign(w, x + w->pad, y + w->pad, width - w->pad * 2,
                      height - w->pad * 2, NULL);
    assign_abs_children(w, &t);
}

/* the built-in assign in the interface's shape: the inner rectangle
 * (the caller framed it); the abs-children pass belongs to the
 * caller so a manager install runs it exactly once */
static void builtin_vt_assign(fdk_widget *w, int inner_x, int inner_y,
                              int inner_w, int inner_h, void *user)
{
    (void)user;
    widget_win *ws = wstate(w->win);
    fdk_theme t = theme_of(ws);
    if (w->n_children == 0)
        return;

    if (w->dir == FDK_DIR_GRID) {
        /* cells at natural size, extra space shared equally per
         * column and per row (keypads, tables) */
        int cols = w->grid_cols > 0 ? w->grid_cols : 1;
        int nrows = 0, ncells = 0;
        for (int i = 0; i < w->n_children; i++) {
            fdk_widget *c = w->children[i];
            if (!c->abs && c->visible)
                ncells++;
        }
        nrows = (ncells + cols - 1) / cols;
        int *colw = calloc((size_t)cols, sizeof(int));
        int *rowh = calloc((size_t)(nrows > 0 ? nrows : 1), sizeof(int));
        if (!colw || !rowh) {
            free(colw);
            free(rowh);
            return;
        }
        for (int i = 0; i < w->n_children; i++) {
            fdk_widget *c = w->children[i];
            if (c->abs || !c->visible)
                continue;
            int cw, ch;
            widget_measure(c, &t, &cw, &ch);
            if (c->fixed_w > 0)
                cw = fix_px(c->fixed_w, ws->scale);
            if (c->fixed_h > 0)
                ch = fix_px(c->fixed_h, ws->scale);
            int col = i % cols, row = i / cols;
            if (cw > colw[col])
                colw[col] = cw;
            if (ch > rowh[row])
                rowh[row] = ch;
        }
        int used_w = 0, used_h = 0;
        for (int c = 0; c < cols; c++)
            used_w += colw[c];
        for (int r = 0; r < nrows; r++)
            used_h += rowh[r];
        int extra_w = inner_w - used_w - w->spacing * (cols - 1);
        int extra_h = inner_h - used_h - w->spacing * (nrows - 1);
        if (extra_w > 0 && cols > 0)
            for (int c = 0; c < cols; c++)
                colw[c] += extra_w / cols;
        if (extra_h > 0 && nrows > 0)
            for (int r = 0; r < nrows; r++)
                rowh[r] += extra_h / nrows;
        int cy = inner_y;
        int cell = 0;
        for (int i = 0; i < w->n_children; i++) {
            fdk_widget *c = w->children[i];
            if (c->abs || !c->visible)
                continue;
            int col = i % cols, row = i / cols;
            if (col == 0 && cell > 0)
                cy += (rowh[row - 1] + w->spacing);
            int cx = inner_x;
            for (int k = 0; k < col; k++)
                cx += colw[k] + w->spacing;
            layout_assign(c, cx, cy, colw[col], rowh[row]);
            cell++;
        }
        free(colw);
        free(rowh);
        assign_abs_children(w, &t);
        return;
    }

    int total = 0; /* space consumed along the layout axis */
    int n = 0;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (c->abs || !c->visible)
            continue;
        int cw, ch;
        widget_measure(c, &t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = fix_px(c->fixed_w, ws->scale);
        if (c->fixed_h > 0)
            ch = fix_px(c->fixed_h, ws->scale);
        total += (w->dir == FDK_DIR_V) ? ch : cw;
        n++;
    }
    total += w->spacing * (n > 1 ? n - 1 : 0);

    int extra = ((w->dir == FDK_DIR_V) ? inner_h : inner_w) - total;
    if (extra < 0)
        extra = 0;

    /* widgets marked expand share the leftover main-axis space (the
     * editor's page grows to fill the window; a fixed keypad does
     * not). A3: a positive expand_weight makes the share weighted;
     * plain expand children count as weight 1 next to them. */
    int n_expand = 0, total_weight = 0;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->abs && c->visible && (c->expand || c->expand_weight > 0)) {
            n_expand++;
            total_weight += c->expand_weight > 0 ? c->expand_weight : 1;
        }
    }
    int expand_share = total_weight ? extra / total_weight : 0;
    int expand_rem = total_weight ? extra % total_weight : 0;
    int expand_seen = 0;

    int pos = (w->dir == FDK_DIR_V) ? inner_y : inner_x;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (c->abs || !c->visible)
            continue;
        int cw, ch;
        widget_measure(c, &t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = fix_px(c->fixed_w, ws->scale);
        if (c->fixed_h > 0)
            ch = fix_px(c->fixed_h, ws->scale);
        int grow = 0;
        if (c->expand || c->expand_weight > 0) {
            int weight = c->expand_weight > 0 ? c->expand_weight : 1;
            grow = expand_share * weight;
            expand_seen++;
            if (expand_seen == n_expand)
                grow += expand_rem;
        }
        /* A3: margins eat into the child's rect; min/max clamp it */
        int mg = c->margin;
        if (w->dir == FDK_DIR_V) {
            int ch_alloc = ch + grow - mg * 2;
            int cw_alloc = (w->align == FDK_ALIGN_FILL)
                               ? inner_w - mg * 2 : cw;
            if (cw_alloc < 0)
                cw_alloc = 0;
            if (c->min_w && cw_alloc < c->min_w)
                cw_alloc = c->min_w;
            if (c->max_w && cw_alloc > c->max_w)
                cw_alloc = c->max_w;
            if (c->min_h && ch_alloc < c->min_h)
                ch_alloc = c->min_h;
            if (c->max_h && ch_alloc > c->max_h)
                ch_alloc = c->max_h;
            int cx = inner_x + mg;
            if (w->align == FDK_ALIGN_CENTER)
                cx += (inner_w - mg * 2 - cw_alloc) / 2;
            else if (w->align == FDK_ALIGN_END)
                cx += inner_w - mg * 2 - cw_alloc;
            layout_assign(c, cx, pos, cw_alloc, ch_alloc);
            pos += ch_alloc + mg * 2 + w->spacing;
        } else {
            int cw_alloc = cw + grow - mg * 2;
            int ch_alloc = (w->align == FDK_ALIGN_FILL)
                               ? inner_h - mg * 2 : ch;
            if (ch_alloc < 0)
                ch_alloc = 0;
            if (c->min_h && ch_alloc < c->min_h)
                ch_alloc = c->min_h;
            if (c->max_h && ch_alloc > c->max_h)
                ch_alloc = c->max_h;
            if (c->min_w && cw_alloc < c->min_w)
                cw_alloc = c->min_w;
            if (c->max_w && cw_alloc > c->max_w)
                cw_alloc = c->max_w;
            int cy = inner_y + mg;
            if (w->align == FDK_ALIGN_CENTER)
                cy += (inner_h - mg * 2 - ch_alloc) / 2;
            else if (w->align == FDK_ALIGN_END)
                cy += inner_h - mg * 2 - ch_alloc;
            layout_assign(c, pos, cy, cw_alloc, ch_alloc);
            pos += cw_alloc + mg * 2 + w->spacing;
        }
    }
}


/* absolute children (popups) keep the position set for them, but
 * their own subtree still needs a layout pass (their children once
 * kept 0x0 rects and painted nowhere) */
static void assign_abs_children(fdk_widget *w, fdk_theme *t)
{
    double s = wstate(w->win)->scale;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->abs || !c->visible)
            continue;
        int cw, ch;
        widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = fix_px(c->fixed_w, s);
        if (c->fixed_h > 0)
            ch = fix_px(c->fixed_h, s);
        layout_assign(c, c->x, c->y, cw, ch);
    }
}

static void snapshot_rects(fdk_widget *w)
{
    w->old_x = w->x;
    w->old_y = w->y;
    w->old_w = w->w;
    w->old_h = w->h;
    for (int i = 0; i < w->n_children; i++)
        snapshot_rects(w->children[i]);
}

/* a relayout can move or resize widgets (text shrinks, a row hides):
 * everything from the old rect to the new one must repaint, or the
 * pixels of the old rect survive as ghosts */
static void damage_changed(fdk_widget *w)
{
    if (w->x != w->old_x || w->y != w->old_y || w->w != w->old_w
        || w->h != w->old_h) {
        int x = w->x < w->old_x ? w->x : w->old_x;
        int y = w->y < w->old_y ? w->y : w->old_y;
        int x1 = w->x + w->w > w->old_x + w->old_w ? w->x + w->w
                                                   : w->old_x + w->old_w;
        int y1 = w->y + w->h > w->old_y + w->old_h ? w->y + w->h
                                                   : w->old_y + w->old_h;
        mark_dirty_rect(w, x, y, x1 - x, y1 - y);
    }
    for (int i = 0; i < w->n_children; i++)
        damage_changed(w->children[i]);
}

/* ------------------------------------------ coordinated layout changes ---
 * With an animation set (fdk_window_set_layout_animation) a relayout
 * that moves or resizes widgets does not jump: every changed widget is
 * drawn on its way from its old rectangle to the new one, all of them
 * on one clock (the window's frame clock), so a sidebar narrowing and
 * the content beside it widening move together. Input uses the final
 * rectangles. A relayout during the animation continues from the
 * rectangles drawn now; a widget that had no rectangle before (shown
 * for the first time) appears in place. Reduced motion lays out at
 * once. */

static double la_progress(const widget_win *ws, uint64_t now_us)
{
    if (!ws->la_active)
        return 1;
    double u = ws->la_duration_ms
                   ? (double)(now_us - ws->la_start_us) / (1000.0 * ws->la_duration_ms)
                   : 1;
    if (!(u > 0))
        u = 0;
    if (u >= 1)
        return 1;
    return fdk_curve_sample(ws->la_curve, u);
}

/* after a relayout: the widgets whose rectangle changed animate from
 * the one before (or from the one drawn now, when they already move) */
static void la_capture(widget_win *ws, fdk_widget *w, double u_prev)
{
    if (w->x != w->old_x || w->y != w->old_y || w->w != w->old_w || w->h != w->old_h) {
        if (w->old_w <= 0 || w->old_h <= 0) {
            w->la_moving = false; /* never laid out: it appears in place */
        } else {
            if (ws->la_active && w->la_moving) {
                /* continue from where it is drawn now */
                w->la_x += (int)((w->old_x - w->la_x) * u_prev + 0.5);
                w->la_y += (int)((w->old_y - w->la_y) * u_prev + 0.5);
                w->la_w += (int)((w->old_w - w->la_w) * u_prev + 0.5);
                w->la_h += (int)((w->old_h - w->la_h) * u_prev + 0.5);
            } else {
                w->la_x = w->old_x;
                w->la_y = w->old_y;
                w->la_w = w->old_w;
                w->la_h = w->old_h;
            }
            w->la_moving = true;
            ws->la_any = true;
        }
    }
    for (int i = 0; i < w->n_children; i++)
        la_capture(ws, w->children[i], u_prev);
}

static void la_clear(fdk_widget *w)
{
    w->la_moving = false;
    for (int i = 0; i < w->n_children; i++)
        la_clear(w->children[i]);
}

/* the frame clock of the animation: the whole tree repaints at the
 * rectangles of now until the end, then once more at the final ones */
static bool la_frame(fdk_window *win, const fdk_frame_times *times, void *user)
{
    widget_win *ws = user;
    (void)win;
    (void)times;
    ws->la_frame = 0;
    if (!ws->la_active || !ws->root)
        return false;
    if (la_progress(ws, fdk_time_us()) >= 1) {
        ws->la_active = false;
        la_clear(ws->root);
    }
    ws->root->dirty = true;
    return ws->la_active;
}

/* paint only: every moving widget takes the rectangle between its
 * start and its place; la_restore gives the layout's rectangles back */
static void la_apply(fdk_widget *w, double u)
{
    if (w->la_moving) {
        w->la_tx = w->x;
        w->la_ty = w->y;
        w->la_tw = w->w;
        w->la_th = w->h;
        w->x = w->la_x + (int)((w->x - w->la_x) * u + 0.5);
        w->y = w->la_y + (int)((w->y - w->la_y) * u + 0.5);
        w->w = w->la_w + (int)((w->w - w->la_w) * u + 0.5);
        w->h = w->la_h + (int)((w->h - w->la_h) * u + 0.5);
        w->la_overridden = true;
    }
    for (int i = 0; i < w->n_children; i++)
        la_apply(w->children[i], u);
}

static void la_restore(fdk_widget *w)
{
    if (w->la_overridden) {
        w->x = w->la_tx;
        w->y = w->la_ty;
        w->w = w->la_tw;
        w->h = w->la_th;
        w->la_overridden = false;
    }
    for (int i = 0; i < w->n_children; i++)
        la_restore(w->children[i]);
}

static void layout_root_animated(fdk_window *win, bool animate)
{
    widget_win *ws = wstate(win);
    if (!ws || !ws->root)
        return;
    int x, y, w, h;
    fdk__deco_content_rect(win, &x, &y, &w, &h);
    uint64_t now = fdk_time_us();
    double u_prev = la_progress(ws, now);
    snapshot_rects(ws->root);
    layout_assign(ws->root, x, y, w, h);
    damage_changed(ws->root);
    fdk_design d;
    fdk_design_current(&d);
    if (!animate || !ws->la_duration_ms || d.reduce_motion) {
        if (ws->la_active) {
            ws->la_active = false;
            la_clear(ws->root);
        }
        return;
    }
    ws->la_any = false;
    la_capture(ws, ws->root, u_prev);
    if (ws->la_any) {
        ws->la_start_us = now;
        if (!ws->la_active) {
            ws->la_active = true;
            ws->la_frame = fdk_window_add_frame_callback(win, la_frame, ws);
            if (!ws->la_frame)
                ws->la_active = false; /* no clock: the final rectangles */
        }
    }
}

static void layout_root(fdk_window *win)
{
    layout_root_animated(win, true);
}

bool fdk_window_layout_animating(fdk_window *win)
{
    widget_win *ws = wstate(win);
    return ws && ws->la_active;
}

void fdk_window_set_layout_animation(fdk_window *win, unsigned duration_ms,
                                     fdk_curve curve)
{
    widget_win *ws = wstate(win);
    if (!ws)
        return;
    ws->la_duration_ms = duration_ms;
    ws->la_curve = curve;
    if (!duration_ms && ws->la_active) {
        ws->la_active = false;
        la_clear(ws->root);
        mark_dirty(ws->root);
    }
}

void fdk__widgets_relayout(fdk_window *win)
{
    layout_root(win);
}

/* Relayout and repaint every widget: the drag loops call this while the
 * application's own event loop is blocked, so a live resize shows the
 * new layout instead of the old pixels cropped or stretched. */
void fdk__widgets_resize(fdk_window *win)
{
    widget_win *ws = wstate(win);
    if (!ws || !ws->root)
        return;
    fdk_canvas *cv = fdk_window_canvas(win);
    fdk_theme t = theme_of(ws);
    layout_root_animated(win, false); /* a live resize follows the pointer */
    fdk_canvas_clear(cv, t.window_bg);
    fdk_font *font = default_font(t.font_size);
    paint_widget(cv, ws->root, &t, font);
    clear_subtree(ws->root);
}

/* ---------------------------------------------------------------- paint --- */

/* the last text an ellipsized label painted (prefix + "..."). Test
 * state only: tests/clients/ellipsis_probe.c reads it through this hidden
 * symbol to assert the clipped text is valid UTF-8, a prefix of the
 * label, and within the ebuf bound — the checks that caught the
 * strcat overflow and the split multi-byte characters. */
char fdk__last_ellipsis[520];

/* display text for labels, buttons, list rows and text view lines:
 * RTL runs reorder for rendering (Phase 4's base-LTR rule). The entry
 * keeps logical order — its caret and editing move on logical bytes.
 * Pure ASCII (the common case) skips the reorder entirely. */
static const char *display_text(const char *text, char *buf, size_t cap)
{
    /* Arabic contextual forms first, then Indic pre-base matras, then
     * the RTL runs reorder; D8-DB lead bytes are the Arabic block,
     * E0-E3 cover the Indic blocks */
    bool non_ascii = false, arabic = false, indic = false;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p < 0x80)
            continue;
        non_ascii = true;
        if (*p >= 0xD8 && *p <= 0xDB)
            arabic = true;
        if (*p == 0xE0)
            indic = true; /* Indic blocks: E0 90-E0 B7 leads */
    }
    if (!non_ascii)
        return text;
    const char *work = text;
    /* A1: the shaping buffers are heap-sized to the text (the old
     * W_TEXT_MAX stack arrays truncated long non-ASCII text) */
    size_t tlen = strlen(text);
    char *shaped = malloc(tlen + 1);
    if (arabic && shaped) {
        size_t n = fdk_shape_arabic(text, shaped, tlen + 1);
        work = n ? shaped : text; /* 0 = overflow: unshaped */
    }
    char *indic_buf = malloc(tlen + 1);
    if (indic && indic_buf) {
        size_t n = fdk_shape_indic(work, indic_buf, tlen + 1);
        if (n)
            work = indic_buf;
    }
    /* the line's own paragraph base (P2/P3): a line that starts with
     * right-to-left text reorders as one, not as an embedded run in a
     * base-LTR line */
    size_t n = fdk_bidi_reorder_ex(work, buf, cap, fdk_bidi_paragraph(work));
    const char *ret = n ? buf : text;
    free(shaped);
    free(indic_buf);
    return ret;
}

static void paint_widget(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                         fdk_font *font)
{
    if (!w->visible)
        return;
    if (w->type == FDK_W_CUSTOM) {
        int x, y, width, height;
        fdk_canvas_get_clip(cv, &x, &y, &width, &height);
        int x0 = x > w->x ? x : w->x;
        int y0 = y > w->y ? y : w->y;
        int x1 = x + width < w->x + w->w ? x + width : w->x + w->w;
        int y1 = y + height < w->y + w->h ? y + height : w->y + w->h;
        if (w->custom.draw && x1 > x0 && y1 > y0) {
            fdk_canvas_set_clip(cv, x0, y0, x1 - x0, y1 - y0);
            w->custom.draw(w, cv, wstate(w->win)->focus == w, w->custom_user);
            fdk_canvas_set_clip(cv, x, y, width, height);
        }
        return;
    }
    /* Rows and entry text can extend beyond their allocated viewport. */
    int clip_x, clip_y, clip_w, clip_h;
    bool clip_content = w->type == FDK_W_LIST || w->type == FDK_W_TEXTVIEW ||
                        w->type == FDK_W_ENTRY;
    if (clip_content) {
        fdk_canvas_get_clip(cv, &clip_x, &clip_y, &clip_w, &clip_h);
        int x = w->x > clip_x ? w->x : clip_x;
        int y = w->y > clip_y ? w->y : clip_y;
        int right = w->x + w->w, bottom = w->y + w->h;
        if (right > clip_x + clip_w) right = clip_x + clip_w;
        if (bottom > clip_y + clip_h) bottom = clip_y + clip_h;
        if (right <= x || bottom <= y) return;
        fdk_canvas_set_clip(cv, x, y, right - x, bottom - y);
    }
    /* A1: the reorder scratch is heap-sized to the longest text this
     * widget paints (its own text and its list rows) */
    size_t dbuf_cap = strlen(w->text) + 1;
    for (int i = 0; i < w->n_items; i++)
        if ((size_t)strlen(w->items[i]) + 1 > dbuf_cap)
            dbuf_cap = strlen(w->items[i]) + 1;
    char *dbuf = malloc(dbuf_cap);
    fdk_color bg = t->widget_bg;
    if (w->hover && (w->type == FDK_W_BUTTON || w->type == FDK_W_SCROLLBAR))
        bg = w->pressed ? t->widget_bg_active : t->widget_bg_hover;
    fdk_color fg = w->enabled ? t->text : t->text_dim;

    switch (w->type) {
    case FDK_W_CUSTOM: break; /* drawn above */
    case FDK_W_TEXTEDIT:
        te_paint(w, cv, t, font);
        break;
    case FDK_W_MENUBAR:
        fdk__menubar_paint(cv, w, t, font);
        break;
    case FDK_W_IMAGE:
        fdk__image_paint(cv, w, t, font);
        break;
    case FDK_W_OVERLAY:
    case FDK_W_FLOW:
    case FDK_W_STACK:
    case FDK_W_REVEALER:
    case FDK_W_FORM:
        /* stack/flow paint the plain window background (children on top) */
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->window_bg);
        break;
    case FDK_W_EMOJICHOOSER:
        fdk__emoji_paint(cv, w, t, font);
        break;
    case FDK_W_SLIDER:
    case FDK_W_PROGRESS:
    case FDK_W_SPIN:
    case FDK_W_COMBO:
    case FDK_W_SWITCH:
    case FDK_W_SPINNER:
    case FDK_W_SEPARATOR:
    case FDK_W_GROUPBOX:
    case FDK_W_STATUSBAR:
    case FDK_W_TOOLBAR:
    case FDK_W_EXPANDER:
    case FDK_W_LINK:
        fdk__controls_paint(cv, w, t, font);
        break;
    case FDK_W_LEVELBAR:
    case FDK_W_LCD:
    case FDK_W_INFOBAR:
    case FDK_W_RICHTEXT:
        fdk__display_paint(cv, w, t, font);
        break;
    case FDK_W_TOGGLE:
    case FDK_W_MENUBUTTON:
    case FDK_W_SPLITBUTTON:
    case FDK_W_BUTTONBOX:
    case FDK_W_COLORBUTTON:
    case FDK_W_FONTBUTTON:
    case FDK_W_FILEBUTTON:
        fdk__buttons_paint(cv, w, t, font);
        break;
    case FDK_W_DIAL:
    case FDK_W_RANGESLIDER:
    case FDK_W_KEYSEQ:
        fdk__input_paint(cv, w, t, font);
        break;
    case FDK_W_SPLIT:
        fdk__split_paint(cv, w, t);
        break;
    case FDK_W_TREE:
    case FDK_W_TABLE:
    case FDK_W_CALENDAR:
        fdk__data_paint(cv, w, t, font);
        break;
    case FDK_W_TABS: {
        if (!font)
            break;
        int th = fdk_font_ascent(font) + fdk_font_descent(font);
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
        int ty = w->y + t->pad;
        /* total strip width: tabs + gaps */
        int total = 0;
        for (int i = 0; i < w->n_items; i++) {
            int lw = fdk_text_width(font, w->items[i], -1);
            bool clos = w->closable[i];
            total += lw + t->pad * 3 + (clos ? th : 0) + t->pad;
        }
        int inner_w = w->w - t->pad * 2;
        bool overflow = total > inner_w;
        int arrow_w = overflow ? th : 0;
        int scroll = overflow ? w->tab_scroll : 0;
        if (overflow) {
            /* clamp: scrolling past the end shows blank */
            int max_scroll = total - inner_w;
            if (scroll > max_scroll)
                scroll = max_scroll;
            if (scroll < 0)
                scroll = 0;
            /* the selected tab stays in view: its right edge past the
             * visible end scrolls to it; before the offset scrolls
             * back (tabs_apply may have run before any font existed) */
            int left = 0;
            for (int i = 0; i < w->selected_tab && i < w->n_items;
                 i++) {
                int lw = fdk_text_width(font, w->items[i], -1);
                bool clos = w->closable[i];
                left += lw + t->pad * 3 + (clos ? th : 0) + t->pad;
            }
            int right = left + t->pad;
            if (right > scroll + inner_w - arrow_w)
                scroll = right - inner_w + arrow_w;
            if (left < scroll)
                scroll = left > 0 ? left : 0;
            if (scroll > max_scroll)
                scroll = max_scroll;
            if (scroll < 0)
                scroll = 0;
        }
        /* the arrows sit at both ends when overflowing */
        if (overflow) {
            fdk_color ac = t->text_dim;
            fdk_canvas_draw_line(cv, w->x + t->pad + 4,
                                  ty + th / 2 - 3, w->x + t->pad + 8,
                                  ty + th / 2 - 3 + 3, ac);
            fdk_canvas_draw_line(cv, w->x + t->pad + 4,
                                  ty + th / 2 - 3 + 3, w->x + t->pad + 8,
                                  ty + th / 2 - 3, ac);
            fdk_canvas_draw_line(cv, w->x + t->pad + 8,
                                  ty + th / 2 - 3, w->x + t->pad + 4,
                                  ty + th / 2 - 3 + 3, ac);
            fdk_canvas_draw_line(cv, w->x + inner_w - 8, ty + th / 2 - 3,
                                  w->x + inner_w - 4, ty + th / 2 - 3 + 3,
                                  ac);
            fdk_canvas_draw_line(cv, w->x + inner_w - 4,
                                  ty + th / 2 - 3, w->x + inner_w - 8,
                                  ty + th / 2 - 3 + 3, ac);
        }
        int tx = w->x + t->pad + arrow_w - scroll;
        for (int i = 0; i < w->n_items; i++) {
            bool sel = i == w->selected_tab;
            const char *label = w->items[i];
            int lw = fdk_text_width(font, label, -1);
            bool clos = w->closable[i];
            int boxw = lw + t->pad * 3 + (clos ? th : 0);
            /* clip to the strip's inner area (past the arrows) */
            if (tx + boxw > w->x + t->pad + arrow_w
                && tx < w->x + inner_w - arrow_w) {
                if (sel)
                    fdk_canvas_fill_rect(cv, tx, ty, boxw, th + t->pad,
                                         t->accent);
                fdk_canvas_draw_text(cv, font, tx + t->pad,
                                     ty + fdk_font_ascent(font), label,
                                     -1, sel ? fdk__accent_ink(t->accent) : t->text);
                if (clos) {
                    int cx = tx + t->pad + lw + t->pad;
                    int cyy = ty + (th - 6) / 2;
                    fdk_canvas_draw_line(cv, cx, cyy, cx + 6, cyy + 6,
                                         sel ? t->window_bg : t->text);
                    fdk_canvas_draw_line(cv, cx + 6, cyy, cx,
                                         cyy + 6,
                                         sel ? t->window_bg : t->text);
                }
            }
            tx += boxw + t->pad;
        }
        w->tab_scroll = scroll;
        break;
    }
    case FDK_W_CONTAINER:
        if (w->popup) {
            /* a menu paints a solid panel: the window background once
             * showed through the padding and gaps between the items,
             * so the content behind the menu peeked out around them */
            fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
            fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        } else {
            /* plain containers paint the window background: a
             * container repaint then erases children that hid or moved
             * (a closed popup once left its pixels on screen) */
            fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->window_bg);
        }
        break;
    case FDK_W_BUTTON:
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, bg);
        fdk_canvas_draw_text(cv, font, w->x + t->pad,
                             w->y + t->pad + fdk_font_ascent(font),
                             display_text(w->text, dbuf, dbuf_cap), -1,
                             fg);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        break;
    case FDK_W_LABEL: {
        /* C label upgrades: ellipsize clips one line with '...', wrap
         * breaks lines at the width, align positions the lines */
        if (w->ellipsize && !w->label_wrap && font) {
            int max_w = w->w - t->pad * 2;
            int full = fdk_text_width(font, w->text, -1);
            if (full > max_w) {
                /* clip with a drawn ellipsis. Step WHOLE UTF-8
                 * characters (fdk_utf8_next) so a multi-byte code
                 * point is never cut in half, and stop before the
                 * buffer can overflow: n bytes + "..." + NUL must
                 * fit. The old byte-counted loop let n land on
                 * 509..511 and strcat() then wrote past ebuf's end
                 * (an ASan stack-buffer-overflow), and a CJK
                 * character could be split mid-byte-sequence. */
                const char *s = w->text;
                char ebuf[512];
                int ell = fdk_text_width(font, "...", -1);
                size_t cap = sizeof ebuf - 4;
                size_t n = 0;
                while (s[n]) {
                    size_t adv = 0;
                    (void)fdk_utf8_next(s + n, &adv);
                    if (adv == 0)
                        break; /* paranoia: always advances >= 1 */
                    if (n + adv > cap)
                        break;
                    if (fdk_text_width(font, s, (int)(n + adv)) + ell
                        > max_w)
                        break;
                    n += adv;
                }
                memcpy(ebuf, s, n);
                memcpy(ebuf + n, "...", 4); /* the dots + NUL */
                /* the regression suite (tests/clients/ellipsis_probe.c)
                 * reads this back to assert the clipped text is a
                 * valid-UTF-8 prefix + "..." — a hidden symbol, test
                 * state only */
                snprintf(fdk__last_ellipsis, sizeof fdk__last_ellipsis,
                         "%s", ebuf);
                fdk_canvas_draw_text(cv, font, w->x + t->pad,
                                     w->y + t->pad + fdk_font_ascent(font),
                                     ebuf, -1, fg);
                break;
            }
        }
        if (w->label_wrap && font) {
            /* wrap like the textview; each line aligned */
            const char *line = w->text;
            int max_w = w->w - t->pad * 2;
            int lh = fdk_font_ascent(font) + fdk_font_descent(font);
            int y = w->y + t->pad;
            while (*line && y + lh <= w->y + w->h + 1) {
                const char *q = line;
                while (*q && *q != '\n'
                       && fdk_text_width(font, line,
                                         (int)(q - line + 1)) <= max_w)
                    q++;
                if (q == line)
                    q = line + 1;
                int seg_len = (int)(q - line);
                char *seg = malloc((size_t)seg_len + 1);
                if (seg) {
                    memcpy(seg, line, (size_t)seg_len);
                    seg[seg_len] = '\0';
                    int lw = fdk_text_width(font, seg, -1);
                    int tx = w->x + t->pad;
                    if (w->label_align == FDK_ALIGN_CENTER)
                        tx += (max_w - lw) / 2;
                    else if (w->label_align == FDK_ALIGN_END)
                        tx += max_w - lw;
                    fdk_canvas_draw_text(cv, font, tx,
                                         y + fdk_font_ascent(font),
                                         display_text(seg, dbuf, dbuf_cap),
                                         -1, fg);
                    free(seg);
                }
                y += lh;
                line = *q == '\n' ? q + 1 : q;
                if (!*line)
                    break;
                if (*(line - 1) != '\n' && *line == ' ')
                    line++;
            }
            break;
        }
        /* plain single line, optionally aligned */
        int lw = fdk_text_width(font, w->text, -1);
        int tx = w->x + t->pad;
        int avail = w->w - t->pad * 2;
        (void)avail;
        if (w->label_align == FDK_ALIGN_CENTER)
            tx += (w->w - t->pad * 2 - lw) / 2;
        else if (w->label_align == FDK_ALIGN_END)
            tx += w->w - t->pad * 2 - lw;
        fdk_canvas_draw_text(cv, font, tx,
                             w->y + t->pad + fdk_font_ascent(font),
                             display_text(w->text, dbuf, dbuf_cap), -1,
                             fg);
        break;
    }
    case FDK_W_ENTRY: {
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, bg);
        fdk_color b = (wstate(w->win)->focus == w) ? t->accent : t->border;
        if (!w->valid) { /* the validator refused the text */
            fdk_design design;
            fdk_design_current(&design);
            b = design.error;
        }
        /* B1 display text: password bullets; placeholder while empty */
        char ebuf[4096];
        const char *edisp = w->text;
        if (w->password && w->text[0]) {
            size_t n = 0;
            for (int i = 0; w->text[i] && n + 3 < sizeof ebuf; i++) {
                ebuf[n++] = '\xE2';
                ebuf[n++] = '\x97';
                ebuf[n++] = '\x8F';
            }
            ebuf[n] = '\0';
            edisp = ebuf;
        }
        bool empty = !w->text[0];
        const char *shown = edisp;
        if (empty && !w->preedit[0] && w->placeholder) {
            shown = w->placeholder;
            fg = t->text_dim;
        }
        /* horizontal caret scroll (B1): keep the caret inside view */
        int car_px = fdk_text_width(font, edisp, w->password
                                    ? w->caret : w->caret);
        int text_w = fdk_text_width(font, edisp, -1);
        int view_w = w->w - t->pad * 2 - 2;
        int hs = 0;
        if (text_w > view_w) {
            hs = car_px - view_w;
            if (hs < 0)
                hs = 0;
            if (hs > text_w - view_w)
                hs = text_w - view_w;
        }
        /* selection highlight behind the selected range */
        if (w->esel_anchor >= 0) {
            int s = w->esel_anchor < w->caret ? w->esel_anchor : w->caret;
            int e2 = w->esel_anchor < w->caret ? w->caret : w->esel_anchor;
            int sx = fdk_text_width(font, edisp, s) - hs;
            int sw = fdk_text_width(font, edisp, e2)
                     - fdk_text_width(font, edisp, s);
            fdk_canvas_fill_rect(cv, w->x + t->pad + sx, w->y + 2,
                                 sw > 0 ? sw : 0, w->h - 4,
                                 t->widget_bg_active);
        }
        fdk_canvas_draw_text(cv, font, w->x + t->pad - hs,
                             w->y + t->pad + fdk_font_ascent(font),
                             shown, -1, fg);
        /* caret: 1px line at the insertion point, focused only; the
         * IME preedit renders right after it, underlined */
        if (wstate(w->win)->focus == w)
            fdk_ime_set_cursor_rect(w->win,w->x+t->pad+car_px-hs,w->y+4,1,w->h-8);
        if (wstate(w->win)->focus == w && (!empty || w->preedit[0])) {
            int cw = fdk_text_width(font, edisp, w->caret);
            fdk_canvas_fill_rect(cv, w->x + t->pad + cw - hs, w->y + 4, 1,
                                 w->h - 8, t->accent);
            if (w->preedit[0] && !w->password) {
                int pw = fdk_text_width(font, w->preedit, -1);
                fdk_canvas_draw_rect(cv, w->x + t->pad + cw + 1 - hs,
                                      w->y + t->pad
                                          + fdk_font_ascent(font) + 1,
                                      pw, 2, t->accent);
                fdk_canvas_draw_text(cv, font,
                                     w->x + t->pad + cw + 1 - hs,
                                     w->y + t->pad + fdk_font_ascent(font),
                                     w->preedit, -1, t->accent);
            }
        }
        /* the border strokes last, over any text that touches the edge */
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, b);
        break;
    }
    case FDK_W_TEXTVIEW: {
        /* wrap to the widget width, scroll under the clip */
        fdk_color b = (wstate(w->win)->focus == w) ? t->accent : t->border;
        fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2,
                             t->widget_bg);
        int max_w = w->w - t->pad * 2 - 2 - (w->sb ? 14 : 0);
        int lh = fdk_font_ascent(font) + fdk_font_descent(font);
        int y = w->y + t->pad - w->scroll;
        int total_h = 0;
        const char *line = w->text;
        while (*line) {
            /* wrap: measure word by word; break long words anywhere */
            const char *p = line;
            const char *line_end = *line == '\n' ? line : NULL;
            while (*p && *p != '\n') {
                while (*p && *p != '\n' && *p != ' ')
                    p++; /* skip a word */
                const char *after = p;
                while (*after == ' ')
                    after++;
                int wpx = fdk_text_width(font, line,
                                          (int)(after - line));
                if (line_end && wpx > max_w)
                    break;
                line_end = p;
                p = after;
            }
            int len = line_end ? (int)(line_end - line) : 0;
            if (len == 0 && *p && *p != '\n') {
                /* single word longer than the line: hard break */
                const char *q = line;
                while (*q && *q != '\n'
                       && fdk_text_width(font, line, (int)(q - line + 1))
                              <= max_w)
                    q++;
                line_end = q > line ? q : line + 1;
                len = (int)(line_end - line);
            }
            if (y < w->y + w->h && y + lh > w->y + t->pad) {
                /* the wrapped segment reorders for display; heap-sized
                 * (A1) so a long line renders instead of truncating */
                char *seg = malloc((size_t)len + 1);
                if (seg) {
                    if (len >= 0) {
                        memcpy(seg, line, (size_t)len);
                        seg[len] = '\0';
                    } else {
                        seg[0] = '\0';
                    }
                    fdk_canvas_draw_text(cv, font, w->x + t->pad,
                                         y + fdk_font_ascent(font),
                                         display_text(seg, dbuf, dbuf_cap),
                                         -1, fg);
                    free(seg);
                }
            }
            y += lh;
            total_h += lh;
            if (!*line_end)
                break;
            line = *line_end == '\n' ? line_end + 1 : line_end;
        }
        w->content_h = total_h + t->pad * 2 + 2; /* for scroll_max */
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, b);
        fdk__list_sync_scrollbars(w);
        break;
    }
    case FDK_W_LIST: {
        fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2,
                             t->widget_bg);
        int lh = fdk_font_ascent(font) + fdk_font_descent(font);
        int row_h = lh + t->pad * 2;
        w->content_h = w->n_items * row_h + 2;
        int limit = fdk_widget_scroll_max(w);
        if (w->scroll > limit) w->scroll = limit;
        int i0 = w->scroll / (row_h ? row_h : 1);
        widget_win *ws = wstate(w->win);
        for (int i = i0; i < w->n_items; i++) {
            int ry = w->y + 1 + i * row_h - w->scroll;
            if (ry >= w->y + w->h - 1)
                break;
            if (ry + row_h < w->y + 1)
                continue;
            if (i == w->selected)
                fdk_canvas_fill_rect(cv, w->x + 1, ry, w->w - 2, row_h,
                                     t->widget_bg_active);
            else if (w->hover && ws->ptr_y >= ry && ws->ptr_y < ry + row_h)
                fdk_canvas_fill_rect(cv, w->x + 1, ry, w->w - 2, row_h,
                                     t->widget_bg_hover);
            fdk_canvas_draw_text(cv, font, w->x + t->pad,
                                 ry + t->pad + fdk_font_ascent(font),
                                 display_text(w->items[i], dbuf,
                                              dbuf_cap),
                                 -1, fg);
        }
        /* B2: wide lists also scroll horizontally */
        if (w->hscroll > 0) {
            /* horizontal offset: rows draw at x - hscroll */
        }
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        fdk__list_sync_scrollbars(w);
        break;
    }
    case FDK_W_SCROLLBAR: {
        /* vertical: track + thumb at value, thumb = visible fraction */
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2,
                             bg);
        int track = w->h - 4;
        int th = thumb_height(w);
        int ty = w->y + 2 + (int)((track - th) * w->value);
        fdk_color tc = w->hover ? t->accent : t->border;
        fdk_canvas_fill_rect(cv, w->x + 3, ty, w->w - 6, th, tc);
        break;
    }
    case FDK_W_CHECKBOX:
    case FDK_W_RADIO: {
        /* square with the text, centred in the widget's height */
        int box = (w->h - t->pad * 2) - 2;
        if (box < 6)
            box = 6;
        int bx = w->x + t->pad;
        int by = w->y + (w->h - box) / 2;
        double half = box / 2.0, cx = bx + half, cy = by + half;
        if (w->type == FDK_W_RADIO) {
            /* a round ring through the pixel centres at the box's edge,
             * and a dot inside it when checked */
            fdk_canvas_draw_ring(cv, cx, cy, half - 0.5, 1.0, t->border);
            if (w->checked)
                fdk_canvas_fill_disc(cv, cx, cy, half - 2.0, t->accent);
        } else {
            /* a rounded square with a tick */
            fdk_canvas_draw_round_rect(cv, bx, by, box, box, 3.0, 1.0,
                                       t->border);
            if (w->checked) {
                double k = box / 13.0;
                double wdt = 1.9 * k > 1.4 ? 1.9 * k : 1.4;
                fdk_canvas_stroke_line(cv, bx + 3.5 * k, by + 7.0 * k,
                                       bx + 5.5 * k, by + 9.0 * k, wdt,
                                       t->accent);
                fdk_canvas_stroke_line(cv, bx + 5.5 * k, by + 9.0 * k,
                                       bx + 9.5 * k, by + 4.2 * k, wdt,
                                       t->accent);
            }
        }
        fdk_canvas_draw_text(cv, font, w->x + t->pad + box + 8,
                             w->y + t->pad + fdk_font_ascent(font),
                             display_text(w->text, dbuf, dbuf_cap), -1,
                             fg);
        break;
    }
    }
    free(dbuf);
    if (clip_content)
        fdk_canvas_set_clip(cv, clip_x, clip_y, clip_w, clip_h);
    /* A3: a scrolled container's children paint through a viewport
     * clip; the clip is restored for the rest of the tree */
    if (w->scrolled) {
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->window_bg);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        int saved_clip_x = cv->clip_x, saved_clip_y = cv->clip_y;
        int saved_clip_w = cv->clip_w, saved_clip_h = cv->clip_h;
        fdk_canvas_set_clip(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2);
        for (int i = 0; i < w->n_children; i++)
            paint_widget(cv, w->children[i], t, font);
        fdk_canvas_set_clip(cv, saved_clip_x, saved_clip_y, saved_clip_w,
                            saved_clip_h);
        return;
    }
    for (int i = 0; i < w->n_children; i++)
        paint_widget(cv, w->children[i], t, font);
}

/* ------------------------------------------------------- font plumbing --- */

/* the default font, cached per process (loaded at the theme size) */
static fdk_font *default_font(int size)
{
    static fdk_font *font;
    static int font_size;
    if (font && font_size == size)
        return font;
    if (font) {
        fdk_font_destroy(font);
        font = NULL;
    }
    font = fdk_font_load_default(size);
    font_size = size;
    return font;
}

/* ----------------------------------------------------------- public API --- */

fdk_widget *fdk_widget_create(fdk_window *win)
{
    if (!win) {
        fdk__set_error("widget: no window");
        return NULL;
    }
    widget_win *ws = calloc(1, sizeof(*ws));
    if (!ws) {
        fdk__set_error("widget: out of memory");
        return NULL;
    }
    fdk_design design;
    fdk_design_current(&design);
    ws->theme = design.theme;
    ws->reduce_motion = design.reduce_motion;
    /* a Wayland per-monitor scale grew the canvas: the tree grows with
     * it (fonts, pads, fixed sizes) so scale-2 surfaces render sharp */
    ws->scale = fdk_window_scale(win);
    fdk_widget *root = calloc(1, sizeof(*root));
    if (!root) {
        free(ws);
        fdk__set_error("widget: out of memory");
        return NULL;
    }
    root->win = win;
    root->type = FDK_W_CONTAINER;
    root->visible = true;
    root->enabled = true;
    root->dirty = true;
    root->dir = FDK_DIR_V;
    root->align = FDK_ALIGN_START;
    root->pad = 8;
    root->spacing = 8;
    root->cursor = -1;
    root->text = g_empty_text;
    ws->root = root;
    win->widgets = ws;
    return root;
}

fdk_widget *fdk_widget_add(fdk_widget *parent, fdk_widget_type type)
{
    if (!parent || !parent->win) {
        fdk__set_error("widget: no parent");
        return NULL;
    }
    if (parent->type != FDK_W_CONTAINER
        && parent->type != FDK_W_MENUBAR
        && parent->type != FDK_W_OVERLAY
        && parent->type != FDK_W_FLOW
        && parent->type != FDK_W_LIST
        && parent->type != FDK_W_TEXTVIEW
        && parent->type != FDK_W_TEXTEDIT
        && parent->type != FDK_W_GROUPBOX
        && parent->type != FDK_W_TOOLBAR
        && parent->type != FDK_W_EXPANDER
        && parent->type != FDK_W_STATUSBAR
        && parent->type != FDK_W_SPLIT
        && parent->type != FDK_W_INFOBAR
        && parent->type != FDK_W_BUTTONBOX
        && parent->type != FDK_W_STACK
        && parent->type != FDK_W_REVEALER
        && parent->type != FDK_W_FORM) {
        /* containers take children; menubar popups, overlay/flow
         * stacks, lists/textviews (scrollbar attachment) and the C
         * container widgets (groupbox, toolbar, expander, statusbar) */
        fdk__set_error("widget: parent is not a container");
        return NULL;
    }
    if (!children_reserve(parent, parent->n_children + 1)) {
        return NULL;
    }
    fdk_widget *w = calloc(1, sizeof(*w));
    if (!w) {
        fdk__set_error("widget: out of memory");
        return NULL;
    }
    w->win = parent->win;
    w->parent = parent;
    w->type = type;
    w->visible = true;
    w->enabled = true;
    w->dirty = true;
    w->thumb = 0.25;
    w->sort_col = -1;
    w->selected = -1;
    w->cursor = -1;
    w->text = g_empty_text;
    w->esel_anchor = -1;
    /* DnD defaults: entries/textedits/textviews accept text drops and
     * drag their selection out; the image widget takes png and file
     * lists; list rows drag out as text (dnd.c's built-ins) */
    if (type == FDK_W_ENTRY || type == FDK_W_TEXTEDIT
        || type == FDK_W_TEXTVIEW || type == FDK_W_LIST) {
        snprintf(w->drag_mimes[0], sizeof w->drag_mimes[0],
                 "text/plain;charset=utf-8");
        w->n_drag_mimes = 1;
    }
    if (type == FDK_W_TOOLBAR || type == FDK_W_EXPANDER || type == FDK_W_GROUPBOX) {
        w->dir = type == FDK_W_TOOLBAR ? FDK_DIR_H : FDK_DIR_V;
        w->pad = 4;
        w->spacing = 6;
    }
    if (type == FDK_W_LEVELBAR) { /* the level bar's default range */
        w->min_v = 0;
        w->max_v = 1;
    }
    w->valid = true; /* no validator: everything is valid */
    for (int i = 0; i < 64; i++)
        w->marks[i] = -1; /* no textedit mark is set */
    if (type == FDK_W_FILEBUTTON) /* no file chosen yet */
        text_set(w, "Choose a file\xE2\x80\xA6");
    if (type == FDK_W_DIAL || type == FDK_W_RANGESLIDER) { /* 0..1 by default */
        w->min_v = 0;
        w->max_v = 1;
    }
    if (type == FDK_W_KEYSEQ)
        text_set(w, "No shortcut");
    if (type == FDK_W_CONTAINER) {
        w->dir = FDK_DIR_V;
        w->align = FDK_ALIGN_START;
        w->pad = 8;
        w->spacing = 8;
    }
    parent->children[parent->n_children++] = w;
    mark_dirty(parent);
    return w;
}

void fdk__widgets_destroy(fdk_window *win)
{
    widget_win *ws = wstate(win);
    if (ws)
        fdk_widget_destroy(ws->root);
}

#include <math.h>
#include "kinetic.inc"

void fdk_widget_destroy(fdk_widget *w)
{
    if (!w)
        return;
    scroll_stop(w);
    if (w->type == FDK_W_MENUBAR)
        fdk__menu_destroy(w);
    if (w->type == FDK_W_IMAGE)
        fdk__image_destroy(w);
    fdk__display_destroy(w);
    fdk__buttons_destroy(w);
    fdk__input_destroy(w);
    fdk__emoji_destroy(w);
    if (w->completion)
        fdk__entry_completion_free(w);
    free(w->mask);
    fdk__gl_area_destroy(w); /* a GL area's GL objects go with the widget */
    /* Phase 1: an installed layout manager is owned by the container
     * ("until detached or destroyed") — release it here */
    if (w->layout_manager)
        fdk_layout_manager_unref(w->layout_manager);
    w->layout_manager = NULL;
    /* Phase 1: the event hooks and gesture recognizers die with the
     * widget (their hooks are removed from this same list) */
    while (w->hooks) {
        event_hook *h = w->hooks->next;
        free(w->hooks);
        w->hooks = h;
    }
    while (w->gestures) {
        struct fdk_gesture_impl *g = w->gestures->next;
        free(w->gestures);
        w->gestures = g;
    }
    text_free(w);
    /* Each destroyed child unlinks itself. */
    while (w->n_children)
        fdk_widget_destroy(w->children[w->n_children - 1]);
    free(w->children);
    w->children = NULL;
    w->n_children = w->cap_children = 0;
    for (int i = 0; i < w->n_items; i++)
        free(w->items[i]);
    free(w->items);
    free(w->sel_set);
    free(w->placeholder);
    free(w->tooltip);
    free(w->etext);
    fdk__entry_forget_undo(w);
    for (int i = 0; i < w->undo_n; i++)
        free(w->undo[i]);
    for (int i = 0; i < w->redo_n; i++)
        free(w->redo[i]);
    free(w->undo);
    free(w->undo_lens);
    free(w->undo_carets);
    free(w->redo);
    free(w->redo_lens);
    free(w->redo_carets);
    if (w->type == FDK_W_TABS) {
        free(w->pages);
        free(w->closable);
    }
    free(w->selection_copy);
    free(w->tree_parent);
    free(w->tree_open);
    free(w->tree_map);
    for (int i = 0; i < w->n_cols; i++)
        free(w->cols[i]);
    free(w->cols);
    free(w->col_w);
    for (int r = 0; r < w->n_rows; r++) {
        for (int c = 0; c < w->n_cols; c++)
            free(w->cells[r][c]);
        free(w->cells[r]);
    }
    free(w->cells);
    free(w->row_order);
    if (w->parent) {
        fdk_widget *p = w->parent;
        for (int i = 0; i < p->n_children; i++) {
            if (p->children[i] == w) {
                memmove(&p->children[i], &p->children[i + 1],
                        (size_t)(p->n_children - 1 - i) * sizeof(w));
                p->n_children--;
                break;
            }
        }
        mark_dirty(p);
    }
    widget_win *ws = wstate(w->win);
    if (ws) {
        if (ws->grab == w) ws->grab = NULL;
        if (ws->press == w) ws->press = NULL;
        if (ws->hover == w)
            ws->hover = NULL;
        if (ws->focus == w)
            ws->focus = NULL;
    }
    if (!w->parent && ws) {
        if (ws->la_frame) { /* the layout animation's clock goes with the tree */
            fdk_window_remove_frame_callback(w->win, ws->la_frame);
            ws->la_frame = 0;
        }
        ws->la_active = false;
        w->win->widgets = NULL;
        free(ws); /* destroying the root tears down the tree state */
    }
    free(w);
}

fdk_widget_type fdk_widget_get_type(const fdk_widget *w)
{
    return w ? w->type : FDK_W_CONTAINER;
}

fdk_widget *fdk_widget_parent(fdk_widget *w)
{
    return w ? w->parent : NULL;
}

void fdk_widget_rect(const fdk_widget *w, int *x, int *y, int *width,
                     int *height)
{
    if (x)
        *x = w ? w->x : 0;
    if (y)
        *y = w ? w->y : 0;
    if (width)
        *width = w ? w->w : 0;
    if (height)
        *height = w ? w->h : 0;
}

void fdk_widget_set_text(fdk_widget *w, const char *utf8)
{
    if (w && w->type == FDK_W_TEXTEDIT) {
        /* the document lives on the heap, not in w->text's 256 bytes */
        te_set(w, utf8);
        return;
    }
    if (!w || !utf8)
        return;
    if (strcmp(w->text, utf8) == 0)
        return; /* unchanged: no relayout, no damage */
    if (!text_set(w, utf8)) {
        fdk__set_error("widget: out of memory for the text");
        return;
    }
    if (w->type==FDK_W_ENTRY) w->esel_anchor=-1;
    w->caret = (int)strlen(utf8); /* caret trails the new text */
    if (w->type == FDK_W_ENTRY && w->mask) /* the mask's slots take what fits */
        fdk__entry_mask_fill(w, utf8);
    if (w->type == FDK_W_ENTRY)
        fdk__entry_edited(w); /* the validator and the completions */
    fdk__display_text_changed(w); /* a rich text label shows plain text */
    mark_dirty(w);
    layout_root(w->win); /* text changed the content size */
}

static bool ime_editor(fdk_widget *w)
{
    return w && (w->type==FDK_W_ENTRY || w->type==FDK_W_TEXTEDIT);
}

static void ime_sync(fdk_widget *w)
{
    if (!ime_editor(w) || wstate(w->win)->focus!=w) return;
    int anchor = w->type==FDK_W_ENTRY ? w->esel_anchor : w->sel_anchor;
    fdk_ime_set_surrounding(w->win,w->password ? "" : fdk_widget_text(w),
                            w->caret,anchor<0 ? w->caret : anchor);
}

bool fdk_ime_reconvert(fdk_widget *w)
{
    if (!ime_editor(w) || wstate(w->win)->focus!=w || w->password ||
        fdk__ime_private()) return false;
    int anchor = w->type==FDK_W_ENTRY ? w->esel_anchor : w->sel_anchor;
    if (anchor<0 || anchor==w->caret) return false;
    int start = anchor<w->caret ? anchor : w->caret;
    int n = abs(anchor-w->caret);
    if ((size_t)n>=sizeof w->preedit) return false;
    fdk_event ev = {.type=FDK_EVENT_IME,.window=w->win};
    ev.as.ime.kind=FDK_IME_PREEDIT;
    memcpy(ev.as.ime.utf8,fdk_widget_text(w)+start,(size_t)n);
    fdk_widget_dispatch(w->win,&ev);
    return true;
}

bool fdk_ime_virtual_key(fdk_widget *w, fdk_key key, const char *text)
{
    if (!ime_editor(w) || wstate(w->win)->focus!=w) return false;
    fdk_event ev = {.window=w->win};
    if (key!=FDK_KEY_NONE) {
        ev.type=FDK_EVENT_KEY;
        ev.as.key.down=true;
        ev.as.key.sym=key;
        return fdk_widget_dispatch(w->win,&ev);
    }
    if (!text || !*text || strlen(text)>=sizeof ev.as.ime.utf8) return false;
    ev.type=FDK_EVENT_IME;
    ev.as.ime.kind=FDK_IME_COMMIT;
    memcpy(ev.as.ime.utf8,text,strlen(text)+1);
    fdk_widget_dispatch(w->win,&ev);
    return true;
}

bool fdk_ime_handwrite(fdk_widget *w,const fdk_ink_point *points,size_t count,
                       fdk_ink_recognizer recognize,void *user)
{
    if (!ime_editor(w) || wstate(w->win)->focus!=w || w->password ||
        fdk__ime_private() || !points || !count || !points[0].stroke_start ||
        !recognize) return false;
    return fdk_ime_virtual_key(w,FDK_KEY_NONE,recognize(points,count,user));
}

void fdk_widget_focus(fdk_widget *w)
{
    if (!w || !w->win)
        return;
    widget_win *ws = wstate(w->win);
    if (!ws)
        return;
    if (ws->focus == w)
        return;
    if (ime_editor(ws->focus)) fdk_ime_disable(w->win);
    if (ws->focus) {
        if (ws->focus->type == FDK_W_ENTRY)
            fdk__entry_completion_hide(ws->focus); /* the list follows the focus */
        mark_dirty(ws->focus);
    }
    ws->focus = w;
    if (ime_editor(w)) {
        fdk_ime_set_surrounding(w->win,"",0,0);
        fdk_ime_set_hint(w->win,w->password ? FDK_IME_PASSWORD : FDK_IME_NORMAL);
        ime_sync(w);
        fdk_ime_enable(w->win);
    }
    mark_dirty(w);
    layout_root(w->win);
    for (fdk_widget *p = w->parent; p; p = p->parent) {
        if (!p->scrolled) continue;
        int delta = 0;
        if (w->y < p->y + 2)
            delta = w->y - p->y - 2;
        else if (w->y + w->h > p->y + p->h - 2)
            delta = w->y + w->h - p->y - p->h + 2;
        fdk_widget_set_scroll(p, p->scroll + delta);
    }
}

const char *fdk_widget_text(fdk_widget *w)
{
    if (w && w->type == FDK_W_TEXTEDIT)
        return te_text(w);
    return w ? w->text : "";
}

/* uncheck every radio in the window with this group id except 'keep' */
void fdk_radio_uncheck_group(fdk_window *win, int id, fdk_widget *keep);

void fdk_widget_set_checked(fdk_widget *w, bool checked)
{
    if (!w || w->checked == checked)
        return;
    w->checked = checked;
    if (checked && w->type == FDK_W_RADIO) {
        /* the group: an explicit id groups radios across containers;
         * id 0 falls back to the sibling rule */
        if (w->radio_group_id) {
            fdk_radio_uncheck_group(w->win, w->radio_group_id, w);
        } else if (w->parent) {
            /* sibling radios form a group: uncheck the others */
            for (int i = 0; i < w->parent->n_children; i++) {
                fdk_widget *s = w->parent->children[i];
                if (s != w && s->type == FDK_W_RADIO && s->checked) {
                    s->checked = false;
                    mark_dirty(s);
                }
            }
        }
    }
    mark_dirty(w);
    if (w->handlers.on_change)
        w->handlers.on_change(w, w->user);
}

void fdk_radio_group(fdk_widget *radio, int id)
{
    if (!radio || radio->type != FDK_W_RADIO)
        return;
    radio->radio_group_id = id;
}

bool fdk_widget_checked(const fdk_widget *w)
{
    return w ? w->checked : false;
}

void fdk_widget_set_enabled(fdk_widget *w, bool enabled)
{
    if (!w || w->enabled == enabled)
        return;
    w->enabled = enabled;
    mark_dirty(w);
}

void fdk_widget_set_visible(fdk_widget *w, bool visible)
{
    if (!w || w->visible == visible)
        return;
    w->visible = visible;
    mark_dirty(w);
    layout_root(w->win);
}

void fdk_widget_set_handlers(fdk_widget *w, const fdk_widget_handlers *h,
                              void *user)
{
    if (!w)
        return;
    if (h)
        w->handlers = *h;
    w->user = user;
}

void fdk_widget_set_size(fdk_widget *w, int width, int height)
{
    if (!w)
        return;
    w->fixed_w = width > 0 ? width : 0;
    w->fixed_h = height > 0 ? height : 0;
    mark_dirty(w);
    layout_root(w->win);
}

void fdk_widget_set_expand(fdk_widget *w, bool expand)
{
    if (!w)
        return;
    w->expand = expand;
    mark_dirty(w);
    layout_root(w->win);
}

void fdk_widget_set_layout(fdk_widget *w, fdk_direction dir, fdk_align align,
                           int pad, int spacing)
{
    if (!w || w->type != FDK_W_CONTAINER)
        return;
    w->dir = dir;
    w->align = align;
    w->pad = pad;
    w->spacing = spacing;
    mark_dirty(w);
    layout_root(w->win);
}

void fdk_widget_set_grid(fdk_widget *w, int cols, int pad, int spacing)
{
    if (!w || w->type != FDK_W_CONTAINER || cols < 1)
        return;
    w->dir = FDK_DIR_GRID;
    w->grid_cols = cols;
    w->pad = pad;
    w->spacing = spacing;
    mark_dirty(w);
    layout_root(w->win);
}

void fdk_widget_set_pos(fdk_widget *w, int x, int y)
{
    if (!w)
        return;
    w->abs = true;
    w->x = x;
    w->y = y;
    mark_dirty(w);
}

void fdk_widget_set_popup(fdk_widget *w, bool popup)
{
    if (!w)
        return;
    w->popup = popup;
}

int fdk_widget_set_cursor(fdk_widget *w, fdk_cursor cursor)
{
    if (!w || cursor < FDK_CURSOR_DEFAULT || cursor >= FDK_CURSOR_COUNT)
        return -1;
    w->cursor = (int)cursor;
    return 0;
}

/* the cursor the pointer should show over this widget (the override,
 * else the widget's natural shape) */
static fdk_cursor widget_natural_cursor(const fdk_widget *w)
{
    if (w->cursor >= 0)
        return (fdk_cursor)w->cursor;
    switch (w->type) {
    case FDK_W_ENTRY:
    case FDK_W_TEXTEDIT:
    case FDK_W_TEXTVIEW:
        return FDK_CURSOR_TEXT;
    case FDK_W_BUTTON:
    case FDK_W_CHECKBOX:
    case FDK_W_RADIO:
    case FDK_W_TABS:
    case FDK_W_MENUBAR:
    case FDK_W_TOGGLE:
    case FDK_W_MENUBUTTON:
    case FDK_W_SPLITBUTTON:
    case FDK_W_COLORBUTTON:
    case FDK_W_FONTBUTTON:
    case FDK_W_FILEBUTTON:
        return FDK_CURSOR_POINTER;
    default:
        return FDK_CURSOR_DEFAULT;
    }
}

int fdk_widget_scroll_max(fdk_widget *w)
{
    if (!w || (w->type != FDK_W_LIST && w->type != FDK_W_TEXTVIEW
               && w->type != FDK_W_TEXTEDIT && !w->scrolled))
        return 0;
    int content = w->content_h; /* measured during the last paint */
    int max = content > w->h ? content - w->h + 2 : 0;
    return max > 0 ? max : 0;
}

void fdk_widget_set_scroll(fdk_widget *w, int px)
{
    if (!w)
        return;
    if (px < 0)
        px = 0;
    if (w->type == FDK_W_LIST || w->type == FDK_W_TEXTVIEW ||
        w->type == FDK_W_TEXTEDIT || w->scrolled) {
        int max = fdk_widget_scroll_max(w);
        if (px > max)
            px = max; /* never scroll past the content */
        if (px == w->scroll)
            return;
        w->scroll = px;
        if (w->scrolled)
            layout_root(w->win);
        mark_dirty(w);
    }
}

int fdk_widget_scroll(fdk_widget *w)
{
    return w ? w->scroll : 0;
}

void fdk_widget_set_value(fdk_widget *w, double value)
{
    if (!w)
        return;
    if (w->type == FDK_W_SLIDER || w->type == FDK_W_SPIN) {
        if (value < w->min_v)
            value = w->min_v;
        if (value > w->max_v)
            value = w->max_v;
        w->val = value;
        if (w->type == FDK_W_SPIN) {
            char buf[32];
            snprintf(buf, sizeof buf, "%.0f", value);
            fdk_widget_set_text(w, buf);
        }
    } else { /* scrollbar: 0..1 */
        if (value < 0)
            value = 0;
        if (value > 1)
            value = 1;
        if (w->value == value) return;
        w->value = value;
    }
    mark_dirty(w);
}

double fdk_widget_value(fdk_widget *w)
{
    if (!w)
        return 0.0;
    if (w->type == FDK_W_SLIDER || w->type == FDK_W_SPIN
        || w->type == FDK_W_PROGRESS)
        return w->val;
    return w->value; /* scrollbar 0..1 */
}

void fdk_widget_set_thumb(fdk_widget *w, double ratio)
{
    if (!w)
        return;
    if (ratio < 0.05)
        ratio = 0.05;
    if (ratio > 1.0)
        ratio = 1.0;
    if (w->thumb == ratio) return;
    w->thumb = ratio;
    mark_dirty(w);
}

int fdk_widget_list_add(fdk_widget *w, const char *utf8)
{
    if (w && w->type == FDK_W_TABS) return fdk_widget_tabs_add(w,utf8,false);
    if (w && w->type == FDK_W_TREE) return fdk_widget_tree_row_add(w,-1,utf8);
    return fdk__append_item(w,utf8);
}

int fdk__append_item(fdk_widget *w, const char *utf8)
{
    /* the tree and the table reuse the items array (their row APIs
     * build on it) */
    if (!w || (w->type != FDK_W_LIST && w->type != FDK_W_TREE
               && w->type != FDK_W_TABLE && w->type != FDK_W_TABS)
        || !utf8)
        return -1;
    if (w->n_items == w->cap_items) {
        int cap = w->cap_items ? w->cap_items * 2 : 16;
        char **items = realloc(w->items, (size_t)cap * sizeof(char *));
        if (!items)
            return -1;
        w->items = items;
        w->cap_items = cap;
    }
    w->items[w->n_items] = strdup(utf8);
    if (!w->items[w->n_items])
        return -1;
    /* content grew: the strip/list repaints and relayouts */
    mark_dirty(w);
    layout_root(w->win);
    return w->n_items++;
}

int fdk_widget_selected(fdk_widget *w)
{
    /* the tree and the table share the selection field */
    return (w && (w->type == FDK_W_LIST || w->type == FDK_W_TREE
                  || w->type == FDK_W_TABLE))
               ? w->selected
               : -1;
}

void fdk_widget_set_scale(fdk_window *win, double scale)
{
    widget_win *ws = wstate(win);
    if (!ws || scale < 0.25 || scale > 4.0)
        return;
    ws->scale = scale;
    if (ws->root)
        mark_dirty(ws->root);
}

void fdk_widget_set_theme(fdk_window *win, const fdk_theme *theme)
{
    widget_win *ws = wstate(win);
    if (!ws || !theme)
        return;
    ws->custom_theme = true;
    ws->theme = *theme;
    if (ws->root)
        mark_dirty(ws->root);
}

/* --------------------------------------------------------------- input --- */

static fdk_widget *hit_test(fdk_widget *w, int x, int y)
{
    if (!w->visible || x < w->x || y < w->y || x >= w->x + w->w
        || y >= w->y + w->h)
        return NULL;
    /* the split pane's divider is the split's own interactive part:
     * it must hit-test to the split BEFORE the panes swallow the
     * pointer */
    if (w->type == FDK_W_SPLIT && w->n_children == 2) {
        int inner_x = w->x + w->pad, inner_y = w->y + w->pad;
        int inner_w = w->w - w->pad * 2, inner_h = w->h - w->pad * 2;
        int avail = (w->vertical ? inner_h : inner_w) - 6;
        int first = (int)((double)avail * w->split_frac);
        if (w->vertical) {
            if (y >= inner_y + first - 4 && y <= inner_y + first + 10)
                return w;
        } else {
            if (x >= inner_x + first - 4 && x <= inner_x + first + 10)
                return w;
        }
    }
    /* a popup (a menu, the completion list, the emoji chooser) is on
     * top: it is tried first, the latest one before the earlier ones */
    for (int i = w->n_children - 1; i >= 0; i--) {
        fdk_widget *c = w->children[i];
        if (!c->popup || !c->visible)
            continue;
        fdk_widget *hit = hit_test(c, x, y);
        if (hit)
            return hit;
    }
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *hit = hit_test(w->children[i], x, y);
        if (hit)
            return hit;
    }
    if (w->type == FDK_W_CONTAINER && !w->scrolled)
        return NULL;
    return w;
}

/* the backends' DnD search: the deepest widget under a window point */
fdk_widget *fdk__widget_at(fdk_window *win, int x, int y)
{
    if (!win)
        return NULL;
    widget_win *ws = wstate(win);
    if (!ws || !ws->root)
        return NULL;
    return hit_test(ws->root, x, y);
}

/* entry editing: caret moves on UTF-8 boundaries */
static int prev_utf8(const char *s, int i)
{
    while (i > 0 && (s[i - 1] & 0xC0) == 0x80)
        i--;
    return i > 0 ? i - 1 : 0;
}

static int next_utf8(const char *s, int i)
{
    if (!s[i])
        return i;
    i++;
    while (s[i] && (s[i] & 0xC0) == 0x80)
        i++;
    return i;
}

/* a press that does not land inside a visible popup hides it; true
 * when a popup was closed (the press is consumed). Menu popups
 * (FDK_W_MENUBAR with ->popup, owned by widget_menu.c) are skipped:
 * the menu system manages its own open/close cycle through its
 * dispatch, which runs right after this in the same event — closing
 * them here would free the popup the menu is about to use. */
static bool close_popups(fdk_widget *w, fdk_widget *hit)
{
    bool closed = false;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        bool menu_popup = c->popup && c->type == FDK_W_MENUBAR;
        if (!menu_popup && c->popup && c->visible && c != hit
            && (!hit || hit->parent != c)) {
            c->visible = false;
            mark_dirty(c);
            closed = true;
        }
        closed |= close_popups(c, hit);
    }
    return closed;
}

/* list row geometry: shared by paint, hit and wheel scrolling */
static int list_row_height(fdk_widget *w)
{
    widget_win *ws = wstate(w->win);
    fdk_theme t = theme_of(ws);
    fdk_font *f = default_font(t.font_size);
    int lh = f ? fdk_font_ascent(f) + fdk_font_descent(f) : 16;
    return lh + t.pad * 2;
}

static int list_row_at(fdk_widget *w, int y)
{
    int row_h = list_row_height(w);
    int row = (y - w->y - 1 + w->scroll) / (row_h ? row_h : 1);
    return (row >= 0 && row < w->n_items) ? row : -1;
}

/* ------------------------------------------------------- accessibility --- */

/* TAB order: the interactive widgets in layout (tree) order */
typedef struct {
    fdk_widget *current, *first, *previous, *next;
    bool reverse;
} focus_walk;

static void visit_focus(fdk_widget *w, focus_walk *walk)
{
    if (!w || !w->visible || !w->enabled || walk->next) return;
    switch (w->type) {
    case FDK_W_BUTTON: case FDK_W_ENTRY: case FDK_W_CHECKBOX:
    case FDK_W_RADIO: case FDK_W_LIST: case FDK_W_TEXTEDIT:
    case FDK_W_CUSTOM: case FDK_W_SLIDER: case FDK_W_SPIN:
    case FDK_W_COMBO: case FDK_W_SWITCH: case FDK_W_TREE:
    case FDK_W_TABLE: case FDK_W_CALENDAR: case FDK_W_SPLIT:
    case FDK_W_LINK: case FDK_W_EXPANDER: case FDK_W_RICHTEXT:
    case FDK_W_TOGGLE: case FDK_W_MENUBUTTON: case FDK_W_SPLITBUTTON:
    case FDK_W_COLORBUTTON: case FDK_W_FONTBUTTON: case FDK_W_FILEBUTTON:
    case FDK_W_DIAL: case FDK_W_RANGESLIDER: case FDK_W_KEYSEQ:
    case FDK_W_EMOJICHOOSER:
        if (!walk->first) walk->first=w;
        if (walk->reverse && w==walk->current) walk->next=walk->previous;
        if (!walk->reverse && walk->previous==walk->current) walk->next=w;
        walk->previous=w;
        break;
    default: break;
    }
    for (int i=0;i<w->n_children && !walk->next;i++)
        visit_focus(w->children[i],walk);
}

static fdk_widget *focus_next(widget_win *ws, bool reverse)
{
    focus_walk walk={.current=ws->focus,.reverse=reverse};
    visit_focus(ws->root,&walk);
    if (walk.next) return walk.next;
    return reverse ? walk.previous : walk.first;
}

/* the accessibility tree walk: depth-first, layout order */
static bool a11y_walk(fdk_widget *w, int depth, int *index, int want,
                     fdk_a11y_node *out)
{
    if (!w || !w->visible)
        return false;
    if (*index == want && out) {
        memset(out, 0, sizeof *out);
        out->depth = depth;
        out->type = w->type;
        out->visible = w->visible;
        out->enabled = w->enabled;
        out->checked = w->checked;
        out->selected = (w->type == FDK_W_LIST && w->selected >= 0);
        out->focused = (wstate(w->win)->focus == w);
        out->x = w->x;
        out->y = w->y;
        out->w = w->w;
        out->h = w->h;
        out->n_children = w->n_children;
        if (w->type == FDK_W_LIST && w->selected >= 0
            && w->items && w->n_items > w->selected)
            snprintf(out->name, sizeof out->name, "%s",
                     w->items[w->selected]);
        else
            snprintf(out->name, sizeof out->name, "%s", w->password ? "" : w->text);
        if (w->custom.describe) w->custom.describe(w, out, w->custom_user);
        out->name[sizeof out->name - 1] = 0;
    }
    (*index)++;
    if (*index > want)
        return true; /* the whole subtree below is done */
    for (int i = 0; i < w->n_children; i++)
        if (a11y_walk(w->children[i], depth + 1, index, want, out))
            return true;
    return false;
}

int fdk_a11y_count(fdk_window *win)
{
    if (!win)
        return 0;
    widget_win *ws = wstate(win);
    if (!ws || !ws->root)
        return 0;
    int index = 0;
    a11y_walk(ws->root, 0, &index, INT_MAX, NULL);
    return index;
}

bool fdk_a11y_get(fdk_window *win, int index, fdk_a11y_node *out)
{
    if (!win || !out || index < 0)
        return false;
    widget_win *ws = wstate(win);
    if (!ws || !ws->root)
        return false;
    int i = 0;
    return a11y_walk(ws->root, 0, &i, index, out);
}

/* insert a NUL-terminated UTF-8 string at the entry caret (the IME
 * commit path; the keyboard path inserts single code points above) */
/* -------------------------------------------------- textedit (Phase 7) --
 * A multi-line editor on the widget layer: heap text, soft wrap,
 * caret, selection (Shift+arrows, Ctrl+A), clipboard, undo/redo and
 * wheel scrolling. The document lives in w->etext (w->text's 256
 * bytes are for labels and one-line entries); fdk_widget_text()
 * returns it. */

static char *te_text(fdk_widget *w)
{
    if (!w->etext) {
        w->ecap = 64;
        w->etext = malloc(w->ecap);
        if (w->etext)
            w->etext[0] = '\0';
        w->elen = 0;
    }
    return w->etext;
}

static bool te_reserve(fdk_widget *w, size_t need)
{
    if (!te_text(w) || need>INT_MAX-w->elen) return false;
    if (w->elen + need + 1 <= w->ecap)
        return true;
    size_t cap = w->ecap;
    while (cap < w->elen + need + 1) {
        if (cap > SIZE_MAX/2) return false;
        cap *= 2;
    }
    char *p = realloc(w->etext, cap);
    if (!p)
        return false;
    w->etext = p;
    w->ecap = cap;
    return true;
}

static void te_set(fdk_widget *w, const char *utf8)
{
    if (!utf8) return;
    size_t n=strlen(utf8);
    if (n>INT_MAX) return;
    char *copy=strdup(utf8);
    if (!copy) return;
    for (int i=0;i<w->undo_n;i++) free(w->undo[i]);
    for (int i=0;i<w->redo_n;i++) free(w->redo[i]);
    free(w->etext);
    w->etext=copy;
    w->ecap=n+1;
    w->scroll=0;
    w->preedit[0]=0;
    w->elen = n;
    w->caret = (int)w->elen;
    w->sel_anchor = -1;
    te_marks_clamp(w);
    w->modified = false;
    w->undo_n = w->redo_n = 0;
    mark_dirty(w);
    layout_root(w->win);
    if (w->handlers.on_edit)
        w->handlers.on_edit(w, w->user);
}

static bool te_stack_push(fdk_widget *w, bool redo_stack);

static bool te_save(fdk_widget *w)
{
    if (!te_stack_push(w,false)) return false;
    for (int i=0;i<w->redo_n;i++) free(w->redo[i]);
    w->redo_n=0;
    return true;
}

/* the marks after [from, to) was replaced by n bytes */
static void te_marks_replaced(fdk_widget *w, int from, int to, int n)
{
    for (int i = 0; i < 64; i++) {
        int m = w->marks[i];
        if (m < 0 || m <= from)
            continue;
        /* inside the range: its start; at its end: after the replacement;
         * beyond: it moves with the text */
        w->marks[i] = m < to ? from : m == to ? from + n : m - (to - from) + n;
    }
}

static void te_marks_clamp(fdk_widget *w)
{
    for (int i = 0; i < 64; i++)
        if (w->marks[i] > (int)w->elen)
            w->marks[i] = (int)w->elen;
}

static void te_restore(fdk_widget *w, char *text, size_t len, int caret)
{
    if (len>w->elen && !te_reserve(w,len-w->elen))
        return;
    memcpy(w->etext, text, len + 1);
    w->elen = len;
    te_marks_clamp(w);
    if (w->caret > (int)len)
        w->caret = (int)len;
    w->sel_anchor=-1;
    w->caret = caret <= (int)len ? caret : (int)len;
    w->modified = true;
    mark_dirty(w);
    layout_root(w->win);
    if (w->handlers.on_edit)
        w->handlers.on_edit(w, w->user);
}

static bool te_stack_push(fdk_widget *w, bool redo_stack)
{
    int *n = redo_stack ? &w->redo_n : &w->undo_n;
    int *cap = redo_stack ? &w->redo_cap : &w->undo_cap;
    char ***buf = redo_stack ? &w->redo : &w->undo;
    size_t **lens = redo_stack ? &w->redo_lens : &w->undo_lens;
    int **carets = redo_stack ? &w->redo_carets : &w->undo_carets;
    if (*n == *cap) {
        if (*cap>INT_MAX/2) return false;
        int ncap = *cap ? *cap * 2 : 8;
        char **t = realloc(*buf, (size_t)ncap * sizeof *t);
        if (!t) return false;
        *buf=t;
        size_t *l = realloc(*lens, (size_t)ncap * sizeof *l);
        if (!l) return false;
        *lens=l;
        int *c = realloc(*carets, (size_t)ncap * sizeof *c);
        if (!c) return false;
        *carets=c;
        *cap = ncap;
    }
    if (!te_text(w)) return false;
    (*buf)[*n] = malloc(w->elen + 1);
    if (!(*buf)[*n])
        return false;
    memcpy((*buf)[*n], te_text(w), w->elen + 1);
    (*lens)[*n] = w->elen;
    (*carets)[*n] = w->caret;
    (*n)++;
    return true;
}

static bool te_undo(fdk_widget *w)
{
    if (w->undo_n == 0)
        return false;
    int top = w->undo_n - 1;
    if (!te_stack_push(w, true)) return false; /* the live state goes to redo */
    te_restore(w, w->undo[top], w->undo_lens[top], w->undo_carets[top]);
    free(w->undo[top]);
    w->undo_n--;
    return true;
}

static bool te_redo(fdk_widget *w)
{
    if (w->redo_n == 0)
        return false;
    int top = w->redo_n - 1;
    if (!te_stack_push(w, false)) return false;
    te_restore(w, w->redo[top], w->redo_lens[top], w->redo_carets[top]);
    free(w->redo[top]);
    w->redo_n--;
    return true;
}

static bool te_replace(fdk_widget *w,const char *utf8,size_t n)
{
    int start,end;
    te_sel(w,&start,&end);
    size_t removed=(size_t)(end-start);
    if (!removed && !n) return true;
    if (n>removed && !te_reserve(w,n-removed)) return false;
    if (!te_save(w)) return false;
    memmove(w->etext+start+n,w->etext+end,w->elen-end+1);
    memcpy(w->etext+start,utf8,n);
    w->elen=w->elen-removed+n;
    w->caret=start+(int)n;
    w->sel_anchor=-1;
    w->modified=true;
    te_marks_replaced(w, start, end, (int)n);
    mark_dirty(w);
    layout_root(w->win);
    if (w->handlers.on_edit) w->handlers.on_edit(w,w->user);
    return true;
}

bool fdk_widget_textedit_replace_selection(fdk_widget *edit,const char *utf8)
{
    if (!edit || edit->type!=FDK_W_TEXTEDIT || !utf8) return false;
    char *copy=strdup(utf8);
    if (!copy) return false;
    bool ok=te_replace(edit,copy,strlen(copy));
    free(copy);
    return ok;
}

bool fdk_widget_textedit_selection(const fdk_widget *edit,int *start,int *end)
{
    if (!edit || edit->type!=FDK_W_TEXTEDIT || !start || !end) return false;
    te_sel(edit,start,end);
    return *start!=*end;
}

static void te_delete_range(fdk_widget *w, int from, int to)
{
    if (from > to) {
        int t = from;
        from = to;
        to = t;
    }
    if (from < 0 || to > (int)w->elen || from == to)
        return;
    memmove(w->etext + from, w->etext + to, w->elen - (size_t)to + 1);
    w->elen -= (size_t)(to - from);
    w->caret = from;
    w->sel_anchor = -1;
    w->modified = true;
    te_marks_replaced(w, from, to, 0);
    mark_dirty(w);
    layout_root(w->win);
    if (w->handlers.on_edit)
        w->handlers.on_edit(w, w->user);
}

/* the selection bounds (start < end), or caret..caret when none */
static void te_sel(const fdk_widget *w, int *start, int *end)
{
    if (w->sel_anchor < 0 || w->sel_anchor == w->caret) {
        *start = *end = w->caret;
        return;
    }
    if (w->sel_anchor < w->caret) {
        *start = w->sel_anchor;
        *end = w->caret;
    } else {
        *start = w->caret;
        *end = w->sel_anchor;
    }
}

/* a visual (possibly wrapped) line: byte range within the document */
typedef struct {
    int start, end; /* byte offsets; end excludes the wrap break */
} te_vline;

/* build the visual line list for the widget's current width */
static te_vline *te_lines(fdk_widget *w, fdk_font *font, int max_w,
                          int *out_n)
{
    te_vline *lines = NULL;
    int n = 0, cap = 0;
    const char *s = te_text(w);
    size_t doc_len = w->elen;
    size_t i = 0;
    while (i <= doc_len) {
        /* one logical line per run of bytes up to '\n' */
        size_t ls = i;
        while (i < doc_len && s[i] != '\n')
            i++;
        size_t le = i; /* just before '\n' (or the end) */
        if (i < doc_len)
            i++;       /* the '\n' belongs to this logical line */
        /* wrap the logical line into visual lines */
        size_t p = ls;
        for (;;) {
            size_t vstart = p;
            size_t vend = p;
            size_t q = p;
            size_t last_fit = p;
            while (q < le) {
                /* advance one grapheme-ish chunk (a word or a byte) */
                size_t word_end = q;
                while (word_end < le && s[word_end] != ' ')
                    word_end++;
                if (word_end == q)
                    word_end = q + 1 > le ? le : q + 1;
                size_t after = word_end;
                while (after < le && s[after] == ' ')
                    after++;
                int wpx = fdk_text_width(font, s + vstart,
                                         (int)(after - vstart));
                if (wpx > max_w && last_fit > vstart) {
                    q = last_fit;
                    break;
                }
                last_fit = after;
                q = after;
                if (wpx > max_w && last_fit == vstart) {
                    /* a single chunk wider than the line: hard break */
                    size_t r = vstart + 1;
                    while (r < le && fdk_text_width(font, s + vstart,
                                                    (int)(r - vstart + 1))
                                       <= max_w)
                        r++;
                    q = r;
                    last_fit = q;
                    break;
                }
            }
            vend = q > vstart ? q : vstart + 1 > le ? le : q;
            if (vend > le)
                vend = le;
            if (n == cap) {
                cap = cap ? cap * 2 : 32;
                te_vline *r = realloc(lines, (size_t)cap * sizeof(*r));
                if (!r) {
                    free(lines);
                    *out_n = 0;
                    return NULL;
                }
                lines = r;
            }
            lines[n].start = (int)vstart;
            lines[n].end = (int)vend;
            n++;
            if (q >= le)
                break;
            p = q;
        }
        if (doc_len == 0) {
            /* an empty document: one empty line so the caret shows */
            if (n == cap) {
                cap = cap ? cap * 2 : 32;
                te_vline *r = realloc(lines, (size_t)cap * sizeof(*r));
                if (!r)
                    break;
                lines = r;
            }
            lines[n].start = 0;
            lines[n].end = 0;
            n++;
        }
        if (i > doc_len || (i == doc_len && doc_len > 0 &&
                            s[doc_len - 1] == '\n')) {
            /* a trailing newline opens a final empty visual line */
            if (n == cap) {
                cap = cap ? cap * 2 : 32;
                te_vline *r = realloc(lines, (size_t)cap * sizeof(*r));
                if (!r)
                    break;
                lines = r;
            }
            lines[n].start = (int)doc_len;
            lines[n].end = (int)doc_len;
            n++;
            break;
        }
        if (i == doc_len)
            break;
    }
    *out_n = n;
    return lines;
}

/* find the visual line holding byte offset b */
static int te_line_of(const te_vline *lines, int n, int b)
{
    for (int i = 0; i < n; i++)
        if (b >= lines[i].start && b <= lines[i].end)
            return i;
    return n > 0 ? n - 1 : 0;
}

/* the gutter's width: the room for the largest line number and a
 * gap (0 without line numbers) */
static int te_gutter(const fdk_widget *w, fdk_font *font)
{
    if (!w->line_numbers || !font)
        return 0;
    int lines = 1;
    for (size_t i = 0; i < w->elen; i++)
        lines += w->etext[i] == '\n';
    char number[16];
    snprintf(number, sizeof number, "%d", lines);
    return fdk_text_width(font, number, -1) + 8;
}

static int te_wrap_width(const fdk_widget *w, int pad)
{
    if (!w->wrap) return 1 << 20;
    int width = w->w - pad * 2 - 2 - (w->sb ? 14 : 0);
    return width < 10 ? 10 : width;
}

static void te_paint(fdk_widget *w, fdk_canvas *cv, const fdk_theme *t,
                     fdk_font *font)
{
    int lh = fdk_font_ascent(font) + fdk_font_descent(font);
    int pad = t->pad;
    fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2,
                         t->widget_bg);
    fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h,
                         wstate(w->win)->focus == w ? t->accent
                                                    : t->border);
    int gutter = te_gutter(w, font);
    int max_w = te_wrap_width(w, pad + gutter);
    int nlines = 0;
    te_vline *lines = te_lines(w, font, max_w, &nlines);
    if (!lines)
        return;
    int text_x = w->x + pad + gutter; /* where the text starts */

    w->content_h = nlines * lh + pad * 2;
    int limit = fdk_widget_scroll_max(w);
    if (w->scroll > limit) w->scroll = limit;
    fdk__list_sync_scrollbars(w);
    int clip_x, clip_y, clip_w, clip_h;
    fdk_canvas_get_clip(cv, &clip_x, &clip_y, &clip_w, &clip_h);
    fdk_canvas_set_clip(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2);
    int sel_s, sel_e;
    te_sel(w, &sel_s, &sel_e);
    int base_y = w->y + pad;
    int line_no = 1, counted = 0;
    for (int i = 0; i < nlines; i++) {
        int ly = base_y + i * lh - w->scroll;
        if (ly + lh < w->y || ly > w->y + w->h)
            continue;
        te_vline *vl = &lines[i];
        int seg_len = vl->end - vl->start;
        /* the logical line number: each byte is counted once, in order;
         * a line after a newline is the first visual line of its line */
        for (int b = counted; b < vl->start; b++)
            line_no += w->etext[b] == '\n';
        counted = vl->start;
        if (gutter && (i == 0 || (vl->start > 0 && w->etext[vl->start - 1] == '\n'))) {
            char number[16];
            snprintf(number, sizeof number, "%d", line_no);
            fdk_canvas_draw_text(cv, font, w->x + pad, ly + fdk_font_ascent(font),
                                 number, -1, t->text_dim);
        }
        /* selection highlight under this line's intersection */
        int hs = sel_s > vl->start ? sel_s : vl->start;
        int he = sel_e < vl->end ? sel_e : vl->end;
        if (sel_s != sel_e && he > hs) {
            int x0 = fdk_text_width(font, w->etext + vl->start,
                                    hs - vl->start);
            int x1 = fdk_text_width(font, w->etext + vl->start,
                                    he - vl->start);
            fdk_canvas_fill_rect(cv, text_x + x0, ly, x1 - x0, lh,
                                 t->accent);
        }
        if (seg_len > 0) {
            fdk_widget *dummy;
            (void)dummy;
            /* segments are short (one visual line); draw directly */
            fdk_canvas_draw_text(cv, font, text_x, ly + fdk_font_ascent(font),
                                 w->etext + vl->start, seg_len, t->text);
        }
        if (wstate(w->win)->focus == w && w->caret >= vl->start &&
            w->caret <= vl->end) {
            int cx = fdk_text_width(font, w->etext + vl->start,
                                    w->caret - vl->start);
            fdk_ime_set_cursor_rect(w->win,text_x+cx,ly,2,lh);
            if (w->preedit[0]) {
                int px = w->x + pad + cx + 2;
                int width = fdk_text_width(font, w->preedit, -1);
                fdk_canvas_draw_text(cv, font, px, ly + fdk_font_ascent(font), w->preedit, -1, t->accent);
                fdk_canvas_fill_rect(cv, px, ly + lh - 1, width, 1, t->accent);
            }
            fdk_canvas_fill_rect(cv, text_x + cx, ly, 2, lh,
                                 t->text);
        }
    }
    fdk_canvas_set_clip(cv, clip_x, clip_y, clip_w, clip_h);
    free(lines);
}

/* caret from a pointer position: the visual line under y, the byte
 * nearest x on it */
static void te_caret_at(fdk_widget *w, const fdk_theme *t, fdk_font *font,
                        int px, int py)
{
    int lh = fdk_font_ascent(font) + fdk_font_descent(font);
    int pad = t->pad;
    int max_w = te_wrap_width(w, pad + te_gutter(w, font)); /* as painted */
    int nlines = 0;
    te_vline *lines = te_lines(w, font, max_w, &nlines);
    if (!lines)
        return;
    int row = (py - (w->y + pad) + w->scroll) / lh;
    if (row < 0)
        row = 0;
    if (row >= nlines)
        row = nlines - 1;
    te_vline *vl = &lines[row];
    int x = px - (w->x + pad + te_gutter(w, font));
    int best = vl->start;
    for (int b = vl->start; b <= vl->end;) {
        int wpx = fdk_text_width(font, w->etext + vl->start, b - vl->start);
        if (wpx >= x)
            break;
        best = b;
        int nb = next_utf8(w->etext, b);
        if (nb <= b)
            break;
        b = nb;
        if (b > vl->end)
            break;
        best = b <= vl->end ? b : vl->end;
    }
    w->caret = best;
    free(lines);
}

/* the public API (declared in fdk.h) */
void fdk_widget_textedit_set_wrap(fdk_widget *edit, bool wrap)
{
    if (!edit || edit->type != FDK_W_TEXTEDIT)
        return;
    edit->wrap = wrap;
    mark_dirty(edit);
    layout_root(edit->win);
}

void fdk_widget_textedit_select(fdk_widget *edit, int start_byte,
                                int end_byte)
{
    if (!edit || edit->type != FDK_W_TEXTEDIT)
        return;
    int len = (int)edit->elen;
    if (start_byte < 0)
        start_byte = 0;
    if (start_byte>len) start_byte=len;
    if (end_byte<0 || end_byte>len) end_byte=len;
    while (start_byte>0 && (edit->etext[start_byte]&0xc0)==0x80) start_byte--;
    while (end_byte>0 && (edit->etext[end_byte]&0xc0)==0x80) end_byte--;
    edit->sel_anchor = start_byte;
    edit->caret = end_byte;
    ime_sync(edit);
    if (edit->h>0 && edit->w>0) {
        fdk_theme theme=theme_of(wstate(edit->win));
        fdk_font *font=default_font(theme.font_size);
        int width=te_wrap_width(edit,theme.pad);
        int n=0;
        te_vline *lines=font ? te_lines(edit,font,width,&n) : NULL;
        if (lines && n) {
            int height=fdk_font_ascent(font)+fdk_font_descent(font);
            int y=te_line_of(lines,n,end_byte)*height;
            int view=edit->h-2*theme.pad;
            if (y<edit->scroll) edit->scroll=y;
            else if (view>=height && y+height>edit->scroll+view)
                edit->scroll=y+height-view;
        }
        free(lines);
    }
    mark_dirty(edit);
}

void fdk_widget_textedit_caret(fdk_widget *edit, int *byte_pos, int *line,
                               int *column)
{
    if (!edit || edit->type != FDK_W_TEXTEDIT || !byte_pos)
        return;
    *byte_pos = edit->caret;
    if (!line || !column)
        return;
    int ls = 0, ln = 0;
    const char *s = te_text(edit);
    for (int i = 0; i < edit->caret && i <= (int)edit->elen; i++) {
        if (s[i] == '\n' && i < edit->caret) {
            ln++;
            ls = i + 1;
        }
    }
    *line = ln;
    *column = edit->caret - ls;
}

bool fdk_widget_textedit_undo(fdk_widget *edit)
{
    return edit && edit->type == FDK_W_TEXTEDIT ? te_undo(edit) : false;
}

bool fdk_widget_textedit_redo(fdk_widget *edit)
{
    return edit && edit->type == FDK_W_TEXTEDIT ? te_redo(edit) : false;
}

bool fdk_widget_textedit_can_undo(const fdk_widget *edit)
{
    return edit && edit->type == FDK_W_TEXTEDIT && edit->undo_n > 0;
}

bool fdk_widget_textedit_can_redo(const fdk_widget *edit)
{
    return edit && edit->type == FDK_W_TEXTEDIT && edit->redo_n > 0;
}

void fdk_widget_textedit_set_line_numbers(fdk_widget *edit, bool on)
{
    if (!edit || edit->type != FDK_W_TEXTEDIT)
        return;
    edit->line_numbers = on;
    mark_dirty(edit);
}

bool fdk_widget_textedit_line_numbers(const fdk_widget *edit)
{
    return edit && edit->type == FDK_W_TEXTEDIT && edit->line_numbers;
}

int fdk_widget_textedit_find(const fdk_widget *edit, const char *needle, int from,
                             int *end, bool wrap)
{
    if (end)
        *end = 0;
    if (!edit || edit->type != FDK_W_TEXTEDIT || !needle || !*needle
        || from < 0 || from > (int)edit->elen)
        return -1;
    size_t n = strlen(needle);
    /* the last byte a match can start at */
    int limit = (int)edit->elen - (int)n;
    for (int pass = 0; pass < 2; pass++) {
        int start = pass ? 0 : from, stop = pass ? (from < limit + 1 ? from : limit + 1) : limit + 1;
        for (int i = start; i < stop; i++)
            if (edit->etext[i] == needle[0] && !memcmp(edit->etext + i, needle, n)) {
                if (end)
                    *end = i + (int)n;
                return i;
            }
        if (!wrap || from == 0)
            break;
    }
    return -1;
}

bool fdk_widget_textedit_replace_range(fdk_widget *edit, int start, int end,
                                       const char *utf8)
{
    if (!edit || edit->type != FDK_W_TEXTEDIT || !utf8 || start < 0 || end < start
        || end > (int)edit->elen)
        return false;
    /* through the selection path: one undoable edit */
    edit->caret = start;
    edit->sel_anchor = end;
    return te_replace(edit, utf8, strlen(utf8));
}

int fdk_widget_textedit_replace_all(fdk_widget *edit, const char *needle,
                                    const char *replacement)
{
    if (!edit || edit->type != FDK_W_TEXTEDIT || !needle || !*needle || !replacement)
        return 0;
    size_t n = strlen(needle);
    int count = 0;
    int undo_before = edit->undo_n; /* the replacements become one step */
    for (int at = fdk_widget_textedit_find(edit, needle, 0, NULL, false); at >= 0;
         at = fdk_widget_textedit_find(edit, needle, at, NULL, false)) {
        if (!fdk_widget_textedit_replace_range(edit, at, at + (int)n, replacement))
            break;
        at += (int)strlen(replacement); /* past the replacement */
        count++;
    }
    /* every replace_range kept the state before it; only the first of
     * those is the state before the whole replacement */
    for (int i = undo_before + 1; i < edit->undo_n; i++)
        free(edit->undo[i]);
    if (edit->undo_n > undo_before + 1)
        edit->undo_n = undo_before + 1;
    return count;
}

bool fdk_widget_textedit_mark_set(fdk_widget *edit, int id, int byte)
{
    if (!edit || edit->type != FDK_W_TEXTEDIT || id < 1 || id > 64 || byte < 0
        || byte > (int)edit->elen)
        return false;
    edit->marks[id - 1] = byte;
    return true;
}

int fdk_widget_textedit_mark(const fdk_widget *edit, int id)
{
    if (!edit || edit->type != FDK_W_TEXTEDIT || id < 1 || id > 64)
        return -1;
    return edit->marks[id - 1];
}

void fdk_widget_textedit_set_modified(fdk_widget *edit, bool modified)
{
    if (edit && edit->type == FDK_W_TEXTEDIT)
        edit->modified = modified;
}

bool fdk_widget_textedit_modified(const fdk_widget *edit)
{
    return edit && edit->type == FDK_W_TEXTEDIT ? edit->modified : false;
}

const char *fdk_widget_textedit_text(fdk_widget *edit)
{
    return edit && edit->type == FDK_W_TEXTEDIT ? te_text(edit) : NULL;
}

/* keyboard handling for the focused textedit; returns true when the
 * event was consumed */
static bool te_key(fdk_widget *w, const fdk_event *ev, const fdk_theme *t)
{
    fdk_key sym = ev->as.key.sym;
    uint32_t cp = ev->as.key.codepoint;
    bool shift = (ev->as.key.mods & FDK_MOD_SHIFT) != 0;
    bool ctrl = (ev->as.key.mods & FDK_MOD_CTRL) != 0;
    int len = (int)w->elen;
    /* X11 and Win32 deliver Ctrl+letter as the corresponding control
     * byte (Ctrl+Z is 0x1A), not the letter; fold it back so the
     * editing shortcuts work on every backend. */
    uint32_t key_cp = cp;
    if (ctrl && cp >= 1 && cp <= 26)
        key_cp = (uint32_t)('a' + cp - 1);

    if (ctrl && key_cp == 'z') {
        return te_undo(w);
    }
    if (ctrl && key_cp == 'y') {
        return te_redo(w);
    }
    if (ctrl && (key_cp == 'a')) {
        w->sel_anchor = 0;
        w->caret = len;
        mark_dirty(w);
        return true;
    }
    if (ctrl && (key_cp == 'c' || key_cp == 'x')) {
        int s, e;
        te_sel(w, &s, &e);
        if (s != e) {
            char saved = w->etext[e];
            w->etext[e] = '\0';
            fdk_clipboard_set_text(w->etext + s);
            w->etext[e] = saved;
            if (key_cp == 'x') {
                te_save(w);
                te_delete_range(w, s, e);
            }
        }
        return true;
    }
    if (ctrl && (key_cp == 'v')) {
        char *buf=fdk_clipboard_read_text(2000);
        if (buf) {
            te_replace(w, buf, strlen(buf));
            free(buf);
        }
        return true;
    }
    if (sym == FDK_KEY_BACKSPACE) {
        te_save(w);
        int s, e;
        te_sel(w, &s, &e);
        if (s != e) {
            te_delete_range(w, s, e);
        } else if (w->caret > 0) {
            te_delete_range(w, prev_utf8(w->etext, w->caret), w->caret);
        }
        return true;
    }
    if (sym == FDK_KEY_DELETE) {
        te_save(w);
        int s, e;
        te_sel(w, &s, &e);
        if (s != e) {
            te_delete_range(w, s, e);
        } else if (w->caret < len) {
            te_delete_range(w, w->caret, next_utf8(w->etext, w->caret));
        }
        return true;
    }
    if (sym == FDK_KEY_ENTER) {
        te_replace(w, "\n", 1);
        return true;
    }
    if (sym == FDK_KEY_TAB) {
        te_replace(w, "    ", 4);
        return true;
    }
    if (sym == FDK_KEY_LEFT || sym == FDK_KEY_RIGHT) {
        int target = w->caret;
        if (sym == FDK_KEY_LEFT) {
            /* Ctrl+Left: word start (simple: previous space boundary) */
            if (ctrl) {
                int b = w->caret;
                while (b > 0 && w->etext[b - 1] == ' ')
                    b--;
                while (b > 0 && w->etext[b - 1] != ' ' &&
                       w->etext[b - 1] != '\n')
                    b = prev_utf8(w->etext, b);
                target = b;
            } else {
                target = prev_utf8(w->etext, w->caret);
            }
        } else {
            if (ctrl) {
                int b = w->caret;
                while (b < len && w->etext[b] == ' ')
                    b++;
                while (b < len && w->etext[b] != ' ' &&
                       w->etext[b] != '\n')
                    b = next_utf8(w->etext, b);
                target = b;
            } else {
                target = next_utf8(w->etext, w->caret);
            }
        }
        if (shift) {
            if (w->sel_anchor < 0)
                w->sel_anchor = w->caret;
        } else {
            w->sel_anchor = -1;
        }
        w->caret = target;
        mark_dirty(w);
        return true;
    }
    if (sym == FDK_KEY_UP || sym == FDK_KEY_DOWN) {
        /* one visual line up/down, keeping the x position */
        fdk_font *font = default_font(t->font_size);
        if (!font)
            return false;
        int max_w = te_wrap_width(w, t->pad);
        int nlines = 0;
        te_vline *lines = te_lines(w, font, max_w, &nlines);
        if (!lines)
            return true;
        int cur = te_line_of(lines, nlines, w->caret);
        int cx = fdk_text_width(font, w->etext + lines[cur].start,
                                w->caret - lines[cur].start);
        int target_row = cur + (sym == FDK_KEY_UP ? -1 : 1);
        if (target_row < 0)
            target_row = 0;
        if (target_row >= nlines)
            target_row = nlines - 1;
        te_vline *vl = &lines[target_row];
        int best = vl->start;
        for (int b = vl->start; b <= vl->end;) {
            if (fdk_text_width(font, w->etext + vl->start,
                               b - vl->start) > cx)
                break;
            best = b;
            int nb = next_utf8(w->etext, b);
            if (nb <= b || nb > vl->end)
                break;
            b = nb;
        }
        if (shift) {
            if (w->sel_anchor < 0)
                w->sel_anchor = w->caret;
        } else {
            w->sel_anchor = -1;
        }
        w->caret = best;
        free(lines);
        mark_dirty(w);
        return true;
    }
    if (sym == FDK_KEY_HOME || sym == FDK_KEY_END) {
        /* logical line bounds */
        int ls = 0, le = (int)w->elen;
        for (int i = w->caret - 1; i >= 0; i--)
            if (w->etext[i] == '\n') {
                ls = i + 1;
                break;
            }
        for (int i = w->caret; i < len; i++)
            if (w->etext[i] == '\n') {
                le = i;
                break;
            }
        if (shift) {
            if (w->sel_anchor < 0)
                w->sel_anchor = w->caret;
        } else {
            w->sel_anchor = -1;
        }
        w->caret = sym == FDK_KEY_HOME ? ls : le;
        mark_dirty(w);
        return true;
    }
    if (cp >= 0x20 && cp != 0x7F) {
        char tmp[4];
        int n = 0;
        if (cp < 0x80) {
            tmp[n++] = (char)cp;
        } else if (cp < 0x800) {
            tmp[n++] = (char)(0xC0 | (cp >> 6));
            tmp[n++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            tmp[n++] = (char)(0xE0 | (cp >> 12));
            tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            tmp[n++] = (char)(0xF0 | (cp >> 18));
            tmp[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[n++] = (char)(0x80 | (cp & 0x3F));
        }
        te_replace(w, tmp, (size_t)n);
        return true;
    }
    return false;
}

/* Phase 1 event propagation: run one widget's hooks along the
 * root..target chain. Capture walks root-first, bubble target-first;
 * a hook returning true consumes the event (the arbitration rule). */
static bool run_hook_phase(fdk_widget *target, const fdk_event *ev,
                           bool capture)
{
    if (!target)
        return false;
    fdk_widget *chain[128];
    int depth = 0;
    for (fdk_widget *w = target; w && depth < 128; w = w->parent)
        chain[depth++] = w;
    if (capture) {
        for (int i = depth - 1; i >= 0; i--)
            for (event_hook *h = chain[i]->hooks; h; h = h->next)
                if (h->capture && h->fn(chain[i], ev, h->user))
                    return true;
    } else {
        for (int i = 0; i < depth; i++)
            for (event_hook *h = chain[i]->hooks; h; h = h->next)
                if (!h->capture && h->fn(chain[i], ev, h->user))
                    return true;
    }
    return false;
}

/* does this event type walk the phases? */
static bool phase_event(const fdk_event *ev)
{
    switch (ev->type) {
    case FDK_EVENT_POINTER_MOTION:
    case FDK_EVENT_POINTER_BUTTON:
    case FDK_EVENT_POINTER_WHEEL:
    case FDK_EVENT_SCROLL:
    case FDK_EVENT_TOUCH:
    case FDK_EVENT_TABLET_PAD:
    case FDK_EVENT_TABLET:
    case FDK_EVENT_GESTURE:
    case FDK_EVENT_KEY:
        return true;
    default:
        return false;
    }
}

bool fdk_widget_dispatch(fdk_window *win, const fdk_event *ev)
{
    widget_win *ws = wstate(win);
    if (!ws || !ws->root || !ev || ev->window != win)
        return false;

    fdk_widget *target = NULL;
    if (ev->type == FDK_EVENT_POINTER_MOTION) {
        ws->ptr_x = ev->as.motion.x;
        ws->ptr_y = ev->as.motion.y;
        target = ws->grab ? ws->grab : hit_test(ws->root, ws->ptr_x, ws->ptr_y);
    } else if (ev->type == FDK_EVENT_POINTER_BUTTON) {
        ws->ptr_x = ev->as.button.x;
        ws->ptr_y = ev->as.button.y;
        target = ws->grab ? ws->grab : hit_test(ws->root, ws->ptr_x, ws->ptr_y);
    } else if (ev->type == FDK_EVENT_POINTER_WHEEL || ev->type == FDK_EVENT_SCROLL) {
        target = hit_test(ws->root, ws->ptr_x, ws->ptr_y);
    } else if (ev->type == FDK_EVENT_TOUCH) {
        target = hit_test(ws->root, (int)ev->as.touch.x, (int)ev->as.touch.y);
    } else if (ev->type == FDK_EVENT_TABLET) {
        target = hit_test(ws->root, (int)ev->as.tablet.x, (int)ev->as.tablet.y);
    } else if (ev->type == FDK_EVENT_TABLET_PAD || ev->type == FDK_EVENT_GESTURE ||
               ev->type == FDK_EVENT_KEY || ev->type == FDK_EVENT_IME ||
               ev->type == FDK_EVENT_WINDOW_FOCUS_IN || ev->type == FDK_EVENT_WINDOW_FOCUS_OUT) {
        target = ws->focus;
    }
    /* the capture phase: root down to the target; a consumer wins
     * outright (arbitration) and nothing else sees the event */
    if (phase_event(ev) && run_hook_phase(target, ev, true))
        return true;
    if (target && target->type == FDK_W_CUSTOM && target->enabled) {
        if (ev->type == FDK_EVENT_POINTER_BUTTON) {
            if (ev->as.button.down) fdk_widget_focus(target);
            ws->grab = ev->as.button.down ? target : NULL;
        }
        if (ev->type == FDK_EVENT_WINDOW_FOCUS_OUT) ws->grab = NULL;
        if (target->custom.input && target->custom.input(target, ev, target->custom_user))
            return true;
    }
    /* the target phase + the bubble */
    bool handled = dispatch_target(win, ws, ev, target);
    if (handled)
        return true;
    if (phase_event(ev) && run_hook_phase(target, ev, false))
        return true;
    return false;
}

static bool dispatch_target(fdk_window *win, widget_win *ws,
                            const fdk_event *ev, fdk_widget *target)
{
    (void)target;

    /* Detached menus live on the root, outside the menu bar hierarchy.
     * Give an open menu first refusal before the underlying controls. */
    if (!ws->press && phase_event(ev)) {
        for (int i = 0; i < ws->root->n_children; i++) {
            fdk_widget *menu = ws->root->children[i];
            if (menu->type == FDK_W_MENUBAR && !menu->visible &&
                fdk__menu_dispatch(win, menu, ev))
                return true;
        }
    }

    switch (ev->type) {
    case FDK_EVENT_POINTER_MOTION: {
        ws->ptr_x = ev->as.motion.x;
        ws->ptr_y = ev->as.motion.y;
        /* while a scrollbar is grabbed the drag goes to it alone */
        if (ws->grab && ws->grab->type == FDK_W_SCROLLBAR) {
            fdk_widget *g = ws->grab;
            int travel = g->h - 4 - thumb_height(g);
            double v = travel > 0
                ? (double)(ev->as.motion.y - g->y - 2 - g->thumb_grab) / travel : 0;
            if (v < 0)
                v = 0;
            if (v > 1)
                v = 1;
            g->value = v;
            mark_dirty(g);
            if (g->handlers.on_change)
                g->handlers.on_change(g, g->user);
            return true;
        }
        /* C: the grabbed slider follows the pointer */
        if (ws->grab && ws->grab->type == FDK_W_SLIDER
            && fdk__controls_dispatch(win, ws->grab, ev))
            return true;
        /* the grabbed dial and range slider follow it too */
        if (ws->grab && (ws->grab->type == FDK_W_DIAL || ws->grab->type == FDK_W_RANGESLIDER
                         || ws->grab->type == FDK_W_TABLE)
            && fdk__input_dispatch(win, ws->grab, ev))
            return true;
        /* C: the pressed split divider follows the pointer */
        if (ws->press && ws->press->type == FDK_W_SPLIT
            && fdk__split_dispatch(ws->press, ev))
            return true;
        /* the drag-OUT start: the armed selection/row leaves its
         * widget and the XDND gesture takes over */
        if (ws->press
            && fdk__dnd_maybe_start(win, ws->press, ev->as.motion.x,
                                    ev->as.motion.y)) {
            ws->press = NULL;
            return true;
        }
        /* B1: dragging over a pressed entry extends the selection */
        if (ws->press && ws->press->type == FDK_W_ENTRY) {
            fdk_theme t = theme_of(ws);
            fdk_font *f = default_font(t.font_size);
            fdk__entry_drag(ws->press, f,
                            ev->as.motion.x - ws->press->x - t.pad);
        }
        fdk_widget *hit = hit_test(ws->root, ev->as.motion.x,
                                   ev->as.motion.y);
        /* the emoji chooser tracks its own cells */
        if (hit && hit->type == FDK_W_EMOJICHOOSER)
            fdk__emoji_dispatch(win, hit, ev);
        if (hit != ws->hover) {
            if (ws->hover)
                ws->hover->hover = false, mark_dirty(ws->hover);
            ws->hover = hit;
            if (hit) {
                hit->hover = true;
                mark_dirty(hit);
                /* per-widget cursor: the hovered widget's shape wins */
                fdk_window_set_cursor(hit->win, widget_natural_cursor(hit));
            }
        }
        /* an open menu chain tracks its own hover (popup rows) */
        for (int i = 0; i < ws->root->n_children; i++) {
            fdk_widget *c = ws->root->children[i];
            if (c->type == FDK_W_MENUBAR
                && fdk__menubar_dispatch(win, c, ev))
                return true;
        }
        return hit != NULL;
    }
    case FDK_EVENT_POINTER_BUTTON: {
        int x = ev->as.button.x, y = ev->as.button.y;
        bool down = ev->as.button.down;
        ws->ptr_x = x;
        ws->ptr_y = y;
        /* D1: the click count the platform sent (kept per press
         * here when the platform does not count) */
        if (ev->as.button.count == 0 && down) {
            double now = (double)clock() / CLOCKS_PER_SEC;
            if (now - ws->last_press_time < 0.35
                && abs(x - ws->last_press_x) < 6
                && abs(y - ws->last_press_y) < 6)
                ws->press_count++;
            else
                ws->press_count = 1;
            ws->last_press_time = now;
            ws->last_press_x = x;
            ws->last_press_y = y;
            ((fdk_event *)ev)->as.button.count = ws->press_count;
        }
        fdk_widget *hit = hit_test(ws->root, x, y);

        /* the PRIMARY selection's classic gestures: a finished
         * selection in an entry/textedit/textview sets PRIMARY, and
         * button 2 (the middle paste) inserts it at the caret. This
         * runs on BOTH down (paste) and up (selection-set) phases. */
        if (ev->as.button.button == 2 && down && hit
            && (hit->type == FDK_W_ENTRY || hit->type == FDK_W_TEXTEDIT
                || hit->type == FDK_W_TEXTVIEW)) {
            /* the middle-click paste: PRIMARY at the caret */
            char primary[FDK_CLIPBOARD_MAX];
            int pn = fdk_primary_get_text(primary, sizeof primary, 250);
            if (pn > 0) {
                if (hit->type == FDK_W_ENTRY) {
                    fdk__entry_insert(hit, primary, (size_t)pn);
                } else if (hit->type == FDK_W_TEXTEDIT) {
                    te_replace(hit, primary, (size_t)pn);
                } else {
                    fdk_widget_set_text(hit, primary);
                }
                mark_dirty(hit);
            }
        }
        if (!down && ws->press
            && (ws->press->type == FDK_W_ENTRY
                || ws->press->type == FDK_W_TEXTEDIT)) {
            ime_sync(ws->press);
            /* a finished selection becomes the PRIMARY selection */
            if (ws->press->type == FDK_W_ENTRY) {
                const char *sel = fdk_widget_entry_selected_text(ws->press);
                if (sel && *sel)
                    fdk_primary_set_text(sel);
            } else {
                fdk_widget *te = ws->press;
                int s, e;
                te_sel(te, &s, &e);
                if (s != e) {
                    char saved = te->etext[e];
                    te->etext[e] = '\0';
                    fdk_primary_set_text(te->etext + s);
                    te->etext[e] = saved;
                }
            }
        }

        /* the drag-OUT arming: a press over an entry's/textedit's
         * SELECTION or a list row may become a drag when the pointer
         * moves beyond the threshold (dnd.c) */
        if (down && hit
            && (hit->type == FDK_W_ENTRY || hit->type == FDK_W_TEXTEDIT
                || hit->type == FDK_W_LIST)) {
            bool armed = false;
            if (hit->type == FDK_W_LIST) {
                armed = hit->n_drag_mimes > 0
                        || fdk_widget_selected(hit) >= 0;
            } else {
                const char *sel = hit->type == FDK_W_ENTRY
                                      ? fdk_widget_entry_selected_text(hit)
                                      : NULL;
                armed = sel && *sel;
            }
            if (armed)
                fdk__dnd_press(win, hit, x, y);
        }

        /* The press target captures the interaction until release: a
         * tiny pointer move off the widget during the click still
         * fires it (a release that genuinely left the widget fires
         * nothing, and no other widget activates on that release). */
        if (!down && ws->press) {
            fdk_widget *p = ws->press;
            ws->press = NULL;
            if (p->type == FDK_W_SCROLLBAR) {
                p->pressed = false;
                ws->grab = NULL;
                mark_dirty(p);
            } else if (p->type == FDK_W_BUTTON || p->type == FDK_W_LINK) {
                p->pressed = false;
                mark_dirty(p);
                if (hit == p && p->enabled && p->handlers.on_click)
                    p->handlers.on_click(p, p->user);
            } else if (p->type == FDK_W_TEXTEDIT && hit == p) {
                fdk_theme t = theme_of(ws);
                fdk_font *f = default_font(t.font_size);
                if (f && p->sel_anchor >= 0) {
                    te_caret_at(p, &t, f, x, y);
                    mark_dirty(p);
                }
            } else if (p->type == FDK_W_ENTRY) {
                /* B1: release keeps the caret; the grab ends */
                ws->grab = NULL;
                layout_root(win);
            } else if (p->type == FDK_W_SLIDER) {
                p->pressed = false;
                ws->grab = NULL;
                mark_dirty(p);
            } else if (p->type == FDK_W_TABLE && p->pressed) {
                fdk__input_release(win, p); /* a column drag ends here */
                ws->grab = NULL;
            } else if ((p->type == FDK_W_TREE || p->type == FDK_W_TABLE
                        || p->type == FDK_W_CALENDAR)
                       && hit == p && p->enabled) {
                fdk__data_click(p, x, y, ev->as.button.count);
            } else if (p->type == FDK_W_LIST && hit == p && p->enabled) {
                int row = list_row_at(p, y);
                if (row >= 0) {
                    /* B2: multi-select modifiers, double-click
                     * activation, plain selection */
                    fdk__list_activate_or_multi(p, row,
                                                ev->as.button.count, 0);
                    if (p->handlers.on_click)
                        p->handlers.on_click(p, p->user);
                }
            } else if (p->type == FDK_W_EMOJICHOOSER) {
                fdk__emoji_dispatch(win, p, ev); /* a choice, or the press ends */
            } else if (fdk__buttons_release(win, p, ev)) {
                /* the toggle, split and picker buttons */
            } else if (p->type == FDK_W_DIAL || p->type == FDK_W_RANGESLIDER
                       || p->type == FDK_W_TABLE) {
                fdk__input_release(win, p); /* the drag ends */
                ws->grab = NULL;
            } else if (fdk__display_dispatch(win, p, ev)) {
                /* a rich text link or an info bar's close box */
            }
            return true;
        }
        if (!down)
            return false; /* a release without our press */

        /* a press outside any visible popup closes it (menus) */
        if (close_popups(ws->root, hit))
            return true;
        if (!hit)
            return false;
        ws->press = hit;

        if (hit->type == FDK_W_MENUBAR) {
            /* the bar or a menu title handles the press (open/close);
             * the open popups are plain containers — their hits land
             * here only after close_popups already ran and missed them
             * because they ARE the popup */
            fdk_widget *bar = hit->parent && hit->parent->type == FDK_W_MENUBAR
                                   ? hit->parent : hit;
            if (bar == hit || hit->parent->type == FDK_W_MENUBAR) {
                if (fdk__menubar_dispatch(win, bar, ev))
                    return true;
            }
        }
        if (hit->type == FDK_W_SPLIT && fdk__split_dispatch(hit, ev)) {
            return true;
        }
        if (hit->type == FDK_W_SLIDER) {
            /* the slider grabs the pointer for dragging */
            if (fdk__controls_dispatch(win, hit, ev)) {
                hit->pressed = true;
                ws->press = hit;
                ws->grab = hit;
                return true;
            }
        }
        if (fdk__controls_dispatch(win, hit, ev))
            return true;
        if (fdk__buttons_dispatch(win, hit, ev))
            return true;
        if (fdk__input_dispatch(win, hit, ev)) {
            hit->pressed = true;
            ws->grab = hit; /* the dial and the range slider drag */
            return true;
        }
        if (hit->type == FDK_W_EMOJICHOOSER && fdk__emoji_dispatch(win, hit, ev))
            return true;
        if (fdk__display_dispatch(win, hit, ev))
            return true;
        if (hit->type == FDK_W_ENTRY) {
            /* B1: click places the caret (double-click selects the
             * word); the drag that follows selects. The press is
             * captured so motion during it drags the selection. The
             * click still focuses the entry (keys flow into it). */
            if (ws->focus != hit)
                fdk_widget_focus(hit);
            fdk_theme t = theme_of(ws);
            fdk_font *f = default_font(t.font_size);
            fdk__entry_press(hit, f, x - hit->x - t.pad, y - hit->y,
                             ev->as.button.count);
            ws->press = hit;
            ws->grab = hit;
            return true;
        }
        if (hit->type == FDK_W_SCROLLBAR) {
            hit->pressed = true;
            ws->grab = hit; /* pointer capture until release */
            int track = hit->h - 4;
            int thumb = thumb_height(hit);
            int position = y - hit->y - 2;
            int start = (int)((track - thumb) * hit->value);
            hit->thumb_grab = position - start;
            if (hit->thumb_grab >= 0 && hit->thumb_grab < thumb)
                return true;
            double v = (double)position / (track > 0 ? track : 1);
            hit->thumb_grab = position - (int)((track - thumb) * v);
            if (v < 0)
                v = 0;
            if (v > 1)
                v = 1;
            hit->value = v;
            mark_dirty(hit);
            if (hit->handlers.on_change)
                hit->handlers.on_change(hit, hit->user);
            return true;
        }
        if (hit->type == FDK_W_LIST)
            return true; /* selection happens on release */
        if (hit->type == FDK_W_TABS && hit->enabled) {
            fdk_theme t = theme_of(ws);
            fdk_font *f = default_font(t.font_size);
            bool close_box = false;
            if (f) {
                int idx = tabs_hit(hit, &t, f, x, &close_box);
                /* the overflow arrows scroll the strip */
                if (idx == -2) {
                    fdk_widget_tab_scroll_by(hit, -60);
                    return true;
                }
                if (idx == -3) {
                    fdk_widget_tab_scroll_by(hit, 60);
                    return true;
                }
                if (idx >= 0 && (close_box &&
                                 !hit->closable[idx]))
                    close_box = false;
                if (idx >= 0) {
                    if (close_box) {
                        if (hit->handlers.on_close)
                            hit->handlers.on_close(hit, idx,
                                                   hit->user);
                    } else if (hit->selected_tab != idx) {
                        hit->selected_tab = idx;
                        tabs_apply(hit);
                    }
                }
            }
            return true;
        }
        if (hit->type == FDK_W_TEXTEDIT && hit->enabled) {
            fdk_widget_focus(hit);
            fdk_theme t = theme_of(ws);
            fdk_font *f = default_font(t.font_size);
            if (f) {
                int old_anchor = hit->sel_anchor;
                if (old_anchor < 0)
                    hit->sel_anchor = hit->caret;
                /* plain press restarts the selection from here */
                te_caret_at(hit, &t, f, x, y);
            }
            mark_dirty(hit);
            return true;
        }
        if (hit->type == FDK_W_BUTTON) {
            hit->pressed = true;
            mark_dirty(hit);
            return true;
        }
        if ((hit->type == FDK_W_CHECKBOX || hit->type == FDK_W_RADIO)
            && hit->enabled) {
            fdk_widget_set_checked(
                hit, hit->type == FDK_W_RADIO ? true : !hit->checked);
            return true;
        }
        if (hit->type == FDK_W_ENTRY || hit->type == FDK_W_TEXTVIEW) {
            fdk_widget_focus(hit);
            ime_sync(hit);
            mark_dirty(hit);
            return true;
        }
        return false;
    }
    case FDK_EVENT_SCROLL:
        return scroll_smooth(hit_test(ws->root,ws->ptr_x,ws->ptr_y),ev);
    case FDK_EVENT_POINTER_WHEEL: {
        if (ev->as.wheel.smooth) return false;
        /* the wheel scrolls the widget under the pointer (it never
         * clicks: X11 once delivered Button4/5 as plain button clicks
         * and wheeling over a list selected rows) */
        fdk_widget *hit = hit_test(ws->root, ws->ptr_x, ws->ptr_y);
        if (!hit)
            return false;
        if (hit->parent && hit == hit->parent->sb)
            hit = hit->parent;
        if (hit->type == FDK_W_LIST) {
            int row_h = list_row_height(hit);
            if (row_h > 0)
                fdk_widget_set_scroll(hit,
                                      hit->scroll - ev->as.wheel.dy * row_h);
            mark_dirty(hit);
            return true;
        }
        if (hit->type == FDK_W_TABS) { /* overflow scrolling */
            fdk_widget_tab_scroll_by(hit, ev->as.wheel.dy * 40);
            return true;
        }
        if (hit->type == FDK_W_TEXTEDIT || hit->type == FDK_W_TEXTVIEW) {
            fdk_theme t = theme_of(ws);
            fdk_font *f = default_font(t.font_size);
            int lh = f ? fdk_font_ascent(f) + fdk_font_descent(f) : 16;
            fdk_widget_set_scroll(hit,
                                  hit->scroll - ev->as.wheel.dy * lh * 3);
            mark_dirty(hit);
            return true;
        }
        while (hit && !hit->scrolled)
            hit = hit->parent;
        if (hit) {
            fdk_theme t = theme_of(ws);
            fdk_font *f = default_font(t.font_size);
            int lh = f ? fdk_font_ascent(f) + fdk_font_descent(f) : 16;
            int offset = hit->scroll - ev->as.wheel.dy * lh * 3;
            fdk_widget_set_scroll(hit, offset < 0 ? 0 : offset);
            return true;
        }
        return false;
    }
    case FDK_EVENT_IME: {
        /* the input method delivered text: the focused entry shows
         * the preedit at its caret, and commits replace it */
        fdk_widget *e = ws->focus;
        if (!e || (e->type != FDK_W_ENTRY && e->type != FDK_W_TEXTEDIT))
            return false; /* nothing to edit: the app still sees the event */
        const char *utf8 = ev->as.ime.utf8;
        if (ev->as.ime.kind == FDK_IME_PREEDIT) {
            snprintf(e->preedit, sizeof e->preedit, "%s", utf8);
        } else if (ev->as.ime.kind == FDK_IME_DELETE) {
            /* the input method reclaims text around the caret: walk
             * whole codepoints in and out before cutting the bytes */
            const char *t = fdk_widget_text(e);
            int b = (int)strlen(t), start = e->caret;
            for (unsigned g = 0; g < ev->as.ime.before && start > 0;
                 g++)
                while (start > 0
                       && ((unsigned char)t[--start] & 0xC0) == 0x80)
                    ;
            int end = e->caret;
            for (unsigned g = 0; g < ev->as.ime.after && t[end]; g++)
                while (t[++end]
                       && ((unsigned char)t[end] & 0xC0) == 0x80)
                    ;
            char merged[1024];
            if (b - (end - start) < (int)sizeof merged) {
                memcpy(merged, t, (size_t)start);
                memcpy(merged + start, t + end,
                       (size_t)(b - end) + 1);
                fdk_widget_set_text(e, merged);
                e->caret = start;
            }
        } else if (ev->as.ime.kind == FDK_IME_COMMIT) {
            e->preedit[0] = '\0';
            if (e->type == FDK_W_TEXTEDIT) {
                te_replace(e,utf8,strlen(utf8));
                ime_sync(e);
                return false;
            }
            fdk__entry_insert(e,utf8,strlen(utf8));
        }
        mark_dirty(e);
        layout_root(win);
        /* keep the input method's view of the context current */
        ime_sync(e);
        if (ev->as.ime.kind == FDK_IME_COMMIT && e->handlers.on_edit)
            e->handlers.on_edit(e, e->user);
        return false; /* apps observe FDK_EVENT_IME too */
    }
    case FDK_EVENT_KEY: {
        if (!ev->as.key.down)
            return false;
        /* the bound application's accelerators run first (Phase 1:
         * app-wide shortcuts beat menus and focus) */
        if (ws->app &&
            fdk_app_accelerator_handle(ws->app, ev->as.key.codepoint,
                                       (fdk_key)ev->as.key.sym,
                                       ev->as.key.mods))
            return true;
        fdk_key sym = ev->as.key.sym;
        if (fdk__menu_accelerate(win, ws->root, ev)) return true;
        /* an open menu chain takes the keys (arrows/Enter/Esc/mnemonics);
         * Alt+mnemonic opens even with nothing focused */
        {
            bool any_open = false;
            for (int i = 0; i < ws->root->n_children; i++)
                if (ws->root->children[i]->type == FDK_W_MENUBAR)
                    any_open = true;
            for (int i = 0; i < ws->root->n_children; i++) {
                fdk_widget *c = ws->root->children[i];
                if (c->type != FDK_W_MENUBAR)
                    continue;
                if (fdk__menubar_dispatch(win, c, ev))
                    return true;
            }
            (void)any_open;
        }
        /* C: the focused tree/table/calendar handle their keys */
        if (ws->focus && fdk__data_dispatch(ws->focus, ev, NULL))
            return true;
        /* C: the focused split takes Ctrl+arrows */
        if (ws->focus && ws->focus->type == FDK_W_SPLIT
            && fdk__split_dispatch(ws->focus, ev))
            return true;
        /* C: the focused control widgets handle their keys */
        if (ws->focus
            && fdk__controls_dispatch(win, ws->focus, ev))
            return true;
        /* the rich text label's links take the arrows and Enter */
        if (ws->focus && fdk__display_dispatch(win, ws->focus, ev))
            return true;
        /* the toggle button works with Enter and Space like a click */
        if (ws->focus && fdk__buttons_key(ws->focus, ev))
            return true;
        /* the dial, the range slider and the key sequence editor */
        if (ws->focus && fdk__input_key(ws->focus, ev))
            return true;
        /* the emoji chooser's cells */
        if (ws->focus && ws->focus->type == FDK_W_EMOJICHOOSER
            && fdk__emoji_dispatch(win, ws->focus, ev))
            return true;
        /* B2: the focused list takes arrows/Page/Home/End/Enter for
         * row navigation and activation (on_activate on Enter) */
        if (ws->focus && ws->focus->type == FDK_W_LIST
            && fdk__list_key(ws->focus, ev))
            return true;
        /* keyboard navigation everywhere (the accessibility
         * fallback): TAB cycles focus through the interactive
         * widgets; arrows walk lists; ENTER/SPACE work the focused
         * button, checkbox and radio like a click */
        if (sym == FDK_KEY_TAB) {
            fdk_widget *next = focus_next(ws, (ev->as.key.mods & FDK_MOD_SHIFT) != 0);
            if (next)
                fdk_widget_focus(next);
            return true;
        }
        if (!ws->focus)
            return false;
        fdk_widget *e = ws->focus;
        /* space arrives as the printable codepoint 0x20, not as
         * FDK_KEY_SPACE (the printable keys deliver codepoints) */
        bool space = sym == FDK_KEY_SPACE
                     || (sym == FDK_KEY_NONE
                         && ev->as.key.codepoint == 0x20);
        if (e->type == FDK_W_BUTTON
            && (sym == FDK_KEY_ENTER || space)
            && e->enabled && e->handlers.on_click) {
            e->handlers.on_click(e, e->user);
            return true;
        }
        if ((e->type == FDK_W_CHECKBOX || e->type == FDK_W_RADIO)
            && space && e->enabled) {
            fdk_widget_set_checked(
                e, e->type == FDK_W_RADIO ? true : !e->checked);
            return true;
        }
        if (e->type == FDK_W_TEXTEDIT) {
            fdk_theme t = theme_of(ws);
            bool handled=te_key(e, ev, &t);
            if (handled) ime_sync(e);
            return handled;
        }
        if (e->type == FDK_W_ENTRY) {
            /* B1: the full entry key handling (selection, clipboard,
             * undo, word moves, on_activate) */
            fdk_theme t = theme_of(ws);
            fdk_font *f = default_font(t.font_size);
            bool used = fdk__entry_key(e, ev, f);
            if (used) {
                ime_sync(e);
                mark_dirty(e);
                layout_root(win);
            }
            return used;
        }
        if (e->type != FDK_W_ENTRY)
            return false;
        return false;
    }
    default:
        return false;
    }
}

/* --------------------------------------------------------------- paint --- */

/* dirty subtree state (it was repainted as part of its ancestor) */
static void clear_subtree(fdk_widget *w)
{
    if (!w)
        return;
    w->dirty = false;
    for (int i = 0; i < w->n_children; i++)
        clear_subtree(w->children[i]);
}

/* one dirty widget: repaint it with the clip confined to its rect;
 * mark_dirty() has already promoted the damage to a covering ancestor */
static void repaint_dirty(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                          fdk_font *font)
{
    if (!w->visible)
        return;
    /* paint only what is dirty (damage-driven frames: a clean widget
     * costs nothing); the descend never stops — a dirty child hides
     * under clean parents (mark_dirty stops at the first covering
     * ancestor, so the hover of a button inside a clean row still
     * reaches the button) */
    if (w->scrolled) {
        if (w->dirty) {
            paint_widget(cv, w, t, font);
            clear_subtree(w);
        }
        return;
    }
    if (w->dirty) {
        fdk_canvas_set_clip(cv, w->x, w->y, w->w, w->h);
        paint_widget(cv, w, t, font);
        fdk_canvas_set_clip(cv, 0, 0, 0, 0); /* clip-in-all */
    }
    for (int i = 0; i < w->n_children; i++)
        repaint_dirty(cv, w->children[i], t, font);
    clear_subtree(w);
}

void fdk_widget_frame(fdk_window *win)
{
    widget_win *ws = wstate(win);
    if (!ws || !ws->root)
        return;
    fdk_canvas *cv = fdk_window_canvas(win);
    int cx, cy, cw, ch;
    fdk__deco_content_rect(win, &cx, &cy, &cw, &ch);

    /* A floating menu must always paint after the content beneath it. */
    for (int i = 0; i < ws->root->n_children; i++) {
        fdk_widget *c = ws->root->children[i];
        if (c->popup && c->visible) ws->root->dirty = true;
    }
    if (ws->root->dirty || ws->root->w != cw || ws->root->h != ch) {
        /* window resize or a full-tree dirty: relayout + repaint all */
        fdk_theme t = theme_of(ws);
        layout_root(win);
        fdk_canvas_clear(cv, t.window_bg);
        fdk_font *font = default_font(t.font_size);
        bool moving = ws->la_active;
        if (moving)
            la_apply(ws->root, la_progress(ws, fdk_time_us()));
        paint_widget(cv, ws->root, &t, font);
        if (moving)
            la_restore(ws->root);
        clear_subtree(ws->root);
    } else {
        fdk_theme t = theme_of(ws);
        fdk_font *font = default_font(t.font_size);
        for (int i = 0; i < ws->root->n_children; i++)
            repaint_dirty(cv, ws->root->children[i], &t, font);
    }
    fdk_window_present(win);
}

/* ------------------------------------------------------- tabs (Phase 7) --
 * A row of tabs: labels (items) with optional close boxes, the page
 * widgets being siblings whose visibility follows the selection. */

/* which tab the pixel sits in; close_box flags the ✕ zone */
static int tabs_hit(fdk_widget *w, const fdk_theme *t, fdk_font *font,
                    int px, bool *close_box)
{
    *close_box = false;
    int th = fdk_font_ascent(font) + fdk_font_descent(font);
    /* total width decides the arrows + the scroll offset */
    int total = 0;
    for (int i = 0; i < w->n_items; i++) {
        int lw = fdk_text_width(font, w->items[i], -1);
        bool clos = w->closable[i];
        total += lw + t->pad * 3 + (clos ? th : 0) + t->pad;
    }
    int inner_w = w->w - t->pad * 2;
    int arrow_w = total > inner_w ? th : 0;
    int scroll = total > inner_w ? w->tab_scroll : 0;
    /* the left/right scroll arrows: negative = left, -2 = right */
    if (arrow_w) {
        if (px >= w->x + t->pad && px < w->x + t->pad + arrow_w)
            return -2; /* the left arrow */
        if (px >= w->x + inner_w - arrow_w && px < w->x + inner_w)
            return -3; /* the right arrow */
    }
    int tx = w->x + t->pad + arrow_w - scroll;
    for (int i = 0; i < w->n_items; i++) {
        int lw = fdk_text_width(font, w->items[i], -1);
        bool clos = w->closable[i];
        int boxw = lw + t->pad * 3 + (clos ? th : 0);
        if (px >= tx && px < tx + boxw) {
            if (clos && px >= tx + t->pad + lw + t->pad) {
                *close_box = true;
            }
            return i;
        }
        tx += boxw + t->pad;
    }
    return -1;
}

int fdk_widget_tab_scroll(const fdk_widget *w)
{
    return w && w->type == FDK_W_TABS ? w->tab_scroll : 0;
}

void fdk_widget_tab_scroll_by(fdk_widget *w, int pixels)
{
    if (!w || w->type != FDK_W_TABS)
        return;
    int next = w->tab_scroll + pixels;
    if (next < 0)
        next = 0;
    w->tab_scroll = next;
    mark_dirty(w);
}

/* show the selected tab's page, hide the others; relayout */
static void tabs_apply(fdk_widget *w)
{
    /* the selected tab scrolls into view when the strip overflows:
     * its right edge past the visible end scrolls the offset to
     * bring it in; its left edge before the offset scrolls back */
    fdk_theme t = theme_of(fdk__w_wstate(w->win));
    fdk_font *f = default_font(t.font_size);
    if (f && w->selected_tab >= 0) {
        int total = 0, left = 0;
        for (int i = 0; i < w->n_items; i++) {
            int lw = fdk_text_width(f, w->items[i], -1);
            bool clos = w->closable[i];
            int boxw = lw + t.pad * 3 + (clos ? 18 : 0);
            if (i < w->selected_tab)
                left += boxw + t.pad;
            total += boxw + t.pad;
        }
        int inner_w = w->w - t.pad * 2;
        if (total > inner_w) { /* only an overflowing strip scrolls */
            int right = left + t.pad;
            if (right > w->tab_scroll + inner_w)
                w->tab_scroll = right - inner_w;
            if (left < w->tab_scroll)
                w->tab_scroll = left > 0 ? left : 0;
        }
    }
    bool move_focus=false;
    for (int i = 0; i < w->n_pages && i < w->n_items; i++) {
        fdk_widget *page = w->pages[i];
        if (!page)
            continue;
        bool want = i == w->selected_tab;
        if (page->visible != want) {
            if (!want) {
                for (fdk_widget *f=wstate(w->win)->focus;f;f=f->parent)
                    if (f==page) move_focus=true;
            }
            page->visible = want;
            mark_dirty(page);
        }
    }
    if (move_focus && w->selected_tab>=0 && w->selected_tab<w->n_pages) {
        focus_walk walk={0};
        visit_focus(w->pages[w->selected_tab],&walk);
        if (walk.first) fdk_widget_focus(walk.first);
        else wstate(w->win)->focus=NULL;
    }
    mark_dirty(w);
    layout_root(w->win);
}

int fdk_widget_tabs_add(fdk_widget *tabs, const char *label, bool closable)
{
    if (!tabs || tabs->type != FDK_W_TABS || !label)
        return -1;
    if (tabs->n_pages==tabs->cap_pages) {
        if (tabs->cap_pages>INT_MAX/2) return -1;
        int cap=tabs->cap_pages ? tabs->cap_pages*2 : 8;
        fdk_widget **pages=realloc(tabs->pages,(size_t)cap*sizeof *pages);
        if (!pages) return -1;
        tabs->pages=pages;
        bool *flags=realloc(tabs->closable,(size_t)cap*sizeof *flags);
        if (!flags) return -1;
        tabs->closable=flags;
        tabs->cap_pages=cap;
    }
    int idx=fdk__append_item(tabs,label);
    if (idx<0) return -1;
    tabs->pages[idx]=NULL;
    tabs->closable[idx]=closable;
    tabs->n_pages++;
    if (tabs->selected_tab < 0)
        tabs->selected_tab = idx;
    mark_dirty(tabs);
    layout_root(tabs->win);
    return idx;
}

bool fdk_widget_tabs_rename(fdk_widget *tabs,int index,const char *label)
{
    if (!tabs || tabs->type!=FDK_W_TABS || !label || index<0 || index>=tabs->n_items)
        return false;
    char *copy=strdup(label);
    if (!copy) return false;
    free(tabs->items[index]);
    tabs->items[index]=copy;
    tabs_apply(tabs);
    return true;
}

void fdk_widget_tabs_select(fdk_widget *tabs, int index)
{
    if (!tabs || tabs->type != FDK_W_TABS || index < 0 ||
        index >= tabs->n_items)
        return;
    tabs->selected_tab = index;
    tabs_apply(tabs);
    mark_dirty(tabs); /* the selected tab repaints (its look changed) */
}

void fdk_widget_tabs_remove(fdk_widget *tabs, int index)
{
    if (!tabs || tabs->type != FDK_W_TABS || index < 0 ||
        index >= tabs->n_items)
        return;
    /* the page widget belongs to the app: hide it, do not free it */
    if (index < tabs->n_pages && tabs->pages[index]) {
        tabs->pages[index]->visible = false;
        mark_dirty(tabs->pages[index]);
    }
    /* shift the labels and pages down over the removed tab */
    free(tabs->items[index]);
    for (int i = index; i < tabs->n_items - 1; i++)
        tabs->items[i] = tabs->items[i + 1];
    tabs->n_items--;
    for (int i = index; i < tabs->n_pages - 1; i++)
        tabs->pages[i] = tabs->pages[i + 1];
    if (index < tabs->n_pages)
        tabs->n_pages--;
    if (tabs->n_items == 0)
        tabs->selected_tab = -1;
    else if (tabs->selected_tab >= tabs->n_items)
        tabs->selected_tab = tabs->n_items - 1;
    else if (tabs->selected_tab > index)
        tabs->selected_tab--;
    for (int i=index;i<tabs->n_pages;i++) tabs->closable[i]=tabs->closable[i+1];
    tabs_apply(tabs);
}

int fdk_widget_tabs_selected(const fdk_widget *tabs)
{
    return tabs && tabs->type == FDK_W_TABS ? tabs->selected_tab : -1;
}

void fdk_widget_tabs_set_page(fdk_widget *tabs, int index, fdk_widget *page)
{
    if (!tabs || tabs->type != FDK_W_TABS || index < 0 ||
        index >= tabs->n_items)
        return;
    tabs->pages[index] = page;
    tabs_apply(tabs);
}

/* exported widget internals (widget_internal.h) — defined after the
 * static helpers they wrap, at the end of the file where every static
 * is already visible */
widget_win *fdk__w_wstate(fdk_window *win)
{
    return wstate(win);
}

fdk_theme fdk__w_theme_of(widget_win *ws)
{
    return theme_of(ws);
}

void fdk__w_mark_dirty_rect(fdk_widget *w, int x, int y, int ww, int hh)
{
    mark_dirty_rect(w, x, y, ww, hh);
}

void fdk__w_mark_dirty(fdk_widget *w)
{
    mark_dirty(w);
}

fdk_font *fdk__w_default_font(int size)
{
    return default_font(size);
}

void fdk__w_text_size(const fdk_theme *t, const char *text, int *w, int *h)
{
    text_size(t, text, w, h);
}

int fdk__w_line_height(const fdk_theme *t, fdk_font *f)
{
    return line_height(t, f);
}

int fdk__w_fix_px(int v, double scale)
{
    return fix_px(v, scale);
}

void fdk__w_layout_root(fdk_window *win)
{
    layout_root(win);
}

/* ------------------------------------------------------- A2 additions --- */

int fdk_widget_child_count(const fdk_widget *w)
{
    return w ? w->n_children : 0;
}

fdk_widget *fdk_widget_child_at(fdk_widget *w, int index)
{
    if (!w || index < 0 || index >= w->n_children)
        return NULL;
    return w->children[index];
}

bool fdk_widget_enabled(const fdk_widget *w)
{
    return w ? w->enabled : false;
}

bool fdk_widget_visible(const fdk_widget *w)
{
    return w ? w->visible : false;
}

bool fdk_widget_has_focus(const fdk_widget *w)
{
    if (!w || !w->win)
        return false;
    widget_win *ws = wstate(w->win);
    return ws && ws->focus == w;
}

void fdk_widget_set_user_data(fdk_widget *w, void *data)
{
    if (w)
        w->user_data = data;
}

void *fdk_widget_get_user_data(const fdk_widget *w)
{
    return w ? w->user_data : NULL;
}

void fdk_widget_remove_all_children(fdk_widget *w)
{
    if (!w)
        return;
    /* destroy children first (they free their own state), then the
     * array itself; the parent stays intact for new children */
    /* Each destroyed child unlinks itself. */
    while (w->n_children)
        fdk_widget_destroy(w->children[w->n_children - 1]);
    free(w->children);
    w->children = NULL;
    w->n_children = w->cap_children = 0;
    mark_dirty(w);
    layout_root(w->win);
}


void fdk__w_widget_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                           int *mh)
{
    widget_measure(w, t, mw, mh);
}

void fdk__w_layout_assign(fdk_widget *w, int x, int y, int width,
                          int height)
{
    layout_assign(w, x, y, width, height);
}

/* the layout-pass theme for the public measure helper: the scaled
 * theme the pass itself uses. Rebuilt per call — theme_of is a pure
 * struct copy plus arithmetic, and caching it would go stale after
 * fdk_widget_set_theme/set_scale mid-session. */
const fdk_theme *fdk__w_layout_theme(fdk_widget *any)
{
    static fdk_theme t;
    if (!any || !any->win)
        return NULL;
    widget_win *ws = wstate(any->win);
    if (!ws)
        return NULL;
    t = theme_of(ws);
    return &t;
}

/* the public child-assign helper: same clamps as the built-ins (a
 * fixed size wins, min/max clamp the rest) so a custom layout can
 * never produce a child rect the built-ins could not */
void fdk__w_layout_child(fdk_widget *child, int x, int y, int width,
                         int height)
{
    double sc = 1.0;
    widget_win *ws = wstate(child->win);
    if (ws)
        sc = ws->scale;
    if (child->fixed_w > 0)
        width = fix_px(child->fixed_w, sc);
    if (child->fixed_h > 0)
        height = fix_px(child->fixed_h, sc);
    int mg = child->margin;
    if (mg > 0) {
        /* the built-ins eat the margin out of the assigned cell */
        x += mg;
        y += mg;
        width -= mg * 2;
        height -= mg * 2;
        if (width < 0)
            width = 0;
        if (height < 0)
            height = 0;
    }
    if (child->min_w && width < child->min_w)
        width = child->min_w;
    if (child->min_h && height < child->min_h)
        height = child->min_h;
    if (child->max_w && width > child->max_w)
        width = child->max_w;
    if (child->max_h && height > child->max_h)
        height = child->max_h;
    layout_assign(child, x, y, width, height);
}

int fdk__w_grow_text_for_insert(fdk_widget *w, size_t n)
{
    return w_grow_text_for_insert(w, n);
}

static void uncheck_group(fdk_widget *w, int id, fdk_widget *keep)
{
    for (int i = 0; i < w->n_children; i++)
        uncheck_group(w->children[i], id, keep);
    if (w != keep && w->type == FDK_W_RADIO && w->radio_group_id == id && w->checked) {
        w->checked = false;
        mark_dirty(w);
        if (w->handlers.on_change) w->handlers.on_change(w, w->user);
    }
}

void fdk_radio_uncheck_group(fdk_window *win, int id, fdk_widget *keep)
{
    widget_win *ws = wstate(win);
    if (ws && ws->root) uncheck_group(ws->root, id, keep);
}

bool fdk__design_refresh(void)
{
    bool changed = false;
    fdk_design design;
    bool read = false;
    for (fdk_window *win = fdk__window_list; win; win = win->next) {
        widget_win *ws = wstate(win);
        if (!ws || !ws->root || ws->custom_theme)
            continue;
        if (!read) {
            fdk_design_current(&design);
            read = true;
        }
        if (win->backend_name && !strcmp(win->backend_name,"x11") &&
            design.desktop_scale >= 1 && design.desktop_scale <= 4 &&
            design.desktop_scale != win->pixel_scale) {
            win->pixel_scale = design.desktop_scale;
            win->buffer_scale = (int)(win->pixel_scale + .5);
            ws->scale = win->pixel_scale;
            mark_dirty(ws->root);
            changed = true;
        }
        if (ws->reduce_motion != design.reduce_motion
            || memcmp(&ws->theme, &design.theme, sizeof ws->theme)) {
            ws->reduce_motion = design.reduce_motion;
            ws->theme = design.theme;
            win->deco_sig = 0;
            mark_dirty(ws->root);
            changed = true;
        }
    }
    return changed;
}


void fdk_widget_set_custom(fdk_widget *w, const fdk_custom_hooks *hooks, void *user)
{
    if (!w || w->type != FDK_W_CUSTOM) return;
    w->custom = hooks ? *hooks : (fdk_custom_hooks){0};
    w->custom_user = user;
    mark_dirty(w);
    layout_root(w->win);
}

void fdk_widget_invalidate(fdk_widget *w)
{
    if (w) mark_dirty(w);
}


/* ---------------------------------------------------- the phase hooks --- */

uint64_t fdk_widget_add_capture(fdk_widget *w, fdk_event_hook_fn fn,
                                void *user)
{
    if (!w || !fn) {
        fdk__set_error("fdk_widget_add_capture: bad argument");
        return 0;
    }
    event_hook *h = malloc(sizeof(*h));
    if (!h) {
        fdk__set_error("fdk_widget_add_capture: out of memory");
        return 0;
    }
    h->id = ++w->next_hook_id;
    h->fn = fn;
    h->user = user;
    h->capture = true;
    h->next = w->hooks;
    w->hooks = h;
    return h->id;
}

uint64_t fdk_widget_add_bubble(fdk_widget *w, fdk_event_hook_fn fn,
                               void *user)
{
    if (!w || !fn) {
        fdk__set_error("fdk_widget_add_bubble: bad argument");
        return 0;
    }
    event_hook *h = malloc(sizeof(*h));
    if (!h) {
        fdk__set_error("fdk_widget_add_bubble: out of memory");
        return 0;
    }
    h->id = ++w->next_hook_id;
    h->fn = fn;
    h->user = user;
    h->capture = false;
    h->next = w->hooks;
    w->hooks = h;
    return h->id;
}

void fdk_widget_remove_hook(fdk_widget *w, uint64_t id)
{
    if (!w || id == 0)
        return;
    for (event_hook **pp = &w->hooks; *pp; pp = &(*pp)->next)
        if ((*pp)->id == id) {
            event_hook *h = *pp;
            *pp = h->next;
            free(h);
            return;
        }
}

int fdk_window_set_app(fdk_window *win, fdk_app *app)
{
    widget_win *ws = wstate(win);
    if (!ws) {
        fdk__set_error("fdk_window_set_app: bad argument");
        return -1;
    }
    ws->app = app;  /* borrowed: outlive the window or unbind */
    return 0;
}

/* -------------------------------------------------- size negotiation --- */

bool fdk_widget_size_request(fdk_widget *w, int *min_w, int *min_h,
                             int *nat_w, int *nat_h)
{
    if (!w) {
        fdk__set_error("fdk_widget_size_request: bad argument");
        return false;
    }
    int mw = 0, mh = 0;
    fdk_theme t = theme_of(wstate(w->win));
    fdk__w_widget_measure(w, &t, &mw, &mh);
    /* a custom widget may separate minimum from natural */
    if (w->type == FDK_W_CUSTOM && w->custom.size_request) {
        int minw = mw, minh = mh;
        w->custom.size_request(w, &minw, &minh, &mw, &mh,
                               w->custom_user);
        if (minw < 0)
            minw = 0;
        if (minh < 0)
            minh = 0;
        if (minw > mw)
            minw = mw;  /* never above the natural */
        if (minh > mh)
            minh = mh;
        if (min_w)
            *min_w = minw;
        if (min_h)
            *min_h = minh;
    } else {
        /* built-ins do not distinguish: the natural is the minimum
         * (documented) */
        if (min_w)
            *min_w = mw;
        if (min_h)
            *min_h = mh;
    }
    if (nat_w)
        *nat_w = mw;
    if (nat_h)
        *nat_h = mh;
    return true;
}

int fdk_widget_baseline(fdk_widget *w)
{
    if (!w)
        return -1;
    if (w->type == FDK_W_CUSTOM)
        return w->custom.baseline ? w->custom.baseline(
                                        w, w->custom_user)
                                  : -1;
    switch (w->type) {
    case FDK_W_LABEL:
    case FDK_W_BUTTON:
    case FDK_W_ENTRY:
    case FDK_W_TEXTEDIT:
    case FDK_W_CHECKBOX:
    case FDK_W_RADIO:
    case FDK_W_COMBO:
        break;
    default:
        return -1;  /* no text line to sit on */
    }
    fdk_theme t = theme_of(wstate(w->win));
    fdk_font *f = default_font(t.font_size);
    return fix_px(t.pad, wstate(w->win)->scale) +
           fix_px(fdk_font_ascent(f), wstate(w->win)->scale);
}

/* -------------------------------------------------- the pinch recognizer --- */

static bool pinch_hook(fdk_widget *w, const fdk_event *ev, void *user)
{
    (void)w;
    struct fdk_gesture_impl *g = user;
    if (ev->type != FDK_EVENT_GESTURE)
        return false;
    g->accum += ev->as.gesture.scale;  /* the events are incremental */
    if (g->accum >= g->threshold || g->accum <= 1.0 / g->threshold) {
        double scale = g->accum;
        g->accum = 1.0;  /* reset after firing */
        if (g->on_pinch)
            g->on_pinch(g->w, scale, g->user);
        return true;  /* claimed: the arbitration winner */
    }
    return false;
}

fdk_gesture *fdk_gesture_pinch_new(fdk_widget *w, double threshold,
                                   fdk_pinch_fn on_pinch, void *user)
{
    if (!w || threshold <= 1.0) {
        fdk__set_error("fdk_gesture_pinch_new: bad argument (the "
                       "threshold is a ratio above 1.0)");
        return NULL;
    }
    struct fdk_gesture_impl *g = calloc(1, sizeof(*g));
    if (!g) {
        fdk__set_error("fdk_gesture_pinch_new: out of memory");
        return NULL;
    }
    g->threshold = threshold;
    g->accum = 1.0;
    g->on_pinch = on_pinch;
    g->user = user;
    g->w = w;
    g->hook = fdk_widget_add_capture(w, pinch_hook, g);
    if (!g->hook) {
        free(g);
        return NULL;
    }
    g->next = w->gestures;
    w->gestures = g;
    return (fdk_gesture *)g;
}
