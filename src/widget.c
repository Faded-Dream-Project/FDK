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
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CHILDREN 64
#define TEXT_MAX 256

struct fdk_widget {
    fdk_window *win;
    fdk_widget *parent;
    fdk_widget *children[MAX_CHILDREN];
    int n_children;

    fdk_widget_type type;
    int x, y, w, h;      /* assigned rect (window coords) */
    int fixed_w, fixed_h; /* 0 = content size */
    bool visible, enabled, dirty, hover, pressed, checked;
    char text[TEXT_MAX];
    int caret;            /* entry: byte offset into text */

    fdk_direction dir;
    fdk_align align;
    int pad, spacing;

    fdk_widget_handlers handlers;
    void *user;
};

/* per-window widget state, keyed off win->widgets (weak) */
typedef struct {
    fdk_widget *root;
    fdk_widget *hover, *focus; /* hover and focused widgets */
    fdk_theme theme;
} widget_win;

static widget_win *wstate(fdk_window *win)
{
    if (!win || !win->widgets)
        return NULL;
    return win->widgets;
}

/* -------------------------------------------------------------- theme --- */

void fdk_theme_default(fdk_theme *t)
{
    if (!t)
        return;
    t->window_bg = FDK_RGB(0x12, 0x12, 0x1A);
    t->widget_bg = FDK_RGB(0x1C, 0x1C, 0x28);
    t->widget_bg_hover = FDK_RGB(0x26, 0x26, 0x36);
    t->widget_bg_active = FDK_RGB(0x2C, 0x2C, 0x3E);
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
        else if (strcmp(key, "font_size") == 0)
            t->font_size = atoi(val);
        else if (strcmp(key, "pad") == 0)
            t->pad = atoi(val);
        else if (strcmp(key, "spacing") == 0)
            t->spacing = atoi(val);
        if (col && val[0] == '#' && strlen(val) >= 7)
            *col = FDK_RGB((int)strtol(val + 1, NULL, 16) >> 16 & 0xFF,
                           (int)strtol(val + 1, NULL, 16) >> 8 & 0xFF,
                           (int)strtol(val + 1, NULL, 16) & 0xFF);
    }
    fclose(fp);
    return 0;
}

/* -------------------------------------------------------------- damage --- */

static void mark_dirty(fdk_widget *w)
{
    for (fdk_widget *p = w; p; p = p->parent) {
        p->dirty = true; /* ancestors must repaint their exposed parts */
        if (p->w >= 1 && p->h >= 1 && w->x >= p->x && w->y >= p->y
            && w->x + w->w <= p->x + p->w && w->y + w->h <= p->y + p->h)
            break; /* an ancestor fully covers the damage below */
    }
}

/* ------------------------------------------------------------- measure --- */

/* the default font, cached per process (defined below) */
static fdk_font *default_font(int size);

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

/* a container's natural size wraps its children (recursively) */
static void container_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                              int *mh)
{
    int main = 0, cross = 0, n = 0;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible)
            continue;
        int cw, ch;
        widget_measure(c, t, &cw, &ch);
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
        *mw = cross + w->pad * 2;
        *mh = main + w->pad * 2;
    } else {
        *mw = main + w->pad * 2;
        *mh = cross + w->pad * 2;
    }
}

static void widget_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                           int *mh)
{
    *mw = t->pad * 2;
    *mh = t->pad * 2;
    int tw = 0, th = 0;
    switch (w->type) {
    case FDK_W_CONTAINER:
        container_measure(w, t, mw, mh);
        break;
    case FDK_W_BUTTON:
    case FDK_W_LABEL:
        text_size(t, w->text, &tw, &th);
        *mw = tw + t->pad * 2;
        *mh = th + t->pad * 2;
        break;
    case FDK_W_ENTRY:
        text_size(t, w->text[0] ? w->text : " ", &tw, &th);
        *mw = tw + t->pad * 2 + 2;
        *mh = th + t->pad * 2 + 2;
        break;
    case FDK_W_CHECKBOX:
    case FDK_W_RADIO:
        text_size(t, w->text, &tw, &th);
        *mw = tw + t->pad * 2 + th + 8; /* box + gap + text */
        *mh = th + t->pad * 2;
        break;
    }
}

/* -------------------------------------------------------------- layout --- */

/* bottom-up content sizes, then top-down assignment */
static void layout_assign(fdk_widget *w, int x, int y, int width, int height)
{
    w->x = x;
    w->y = y;
    fdk_theme *t = &wstate(w->win)->theme;

    /* fixed size widgets keep their own footprint */
    if (w->fixed_w > 0)
        width = w->fixed_w;
    if (w->fixed_h > 0)
        height = w->fixed_h;
    w->w = width;
    w->h = height;

    if (w->type != FDK_W_CONTAINER || w->n_children == 0)
        return;

    int total = 0; /* space consumed along the layout axis */
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible)
            continue;
        int cw, ch;
        widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = c->fixed_w;
        if (c->fixed_h > 0)
            ch = c->fixed_h;
        total += (w->dir == FDK_DIR_V) ? ch : cw;
    }
    total += w->spacing * (w->n_children - 1);

    int inner_x = x + w->pad, inner_y = y + w->pad;
    int inner_w = width - w->pad * 2, inner_h = height - w->pad * 2;
    int extra = ((w->dir == FDK_DIR_V) ? inner_h : inner_w) - total;
    if (extra < 0)
        extra = 0;

    int pos = (w->dir == FDK_DIR_V) ? inner_y : inner_x;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible)
            continue;
        int cw, ch;
        widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = c->fixed_w;
        if (c->fixed_h > 0)
            ch = c->fixed_h;
        if (w->dir == FDK_DIR_V) {
            int ch_alloc = ch;
            /* FILL on the cross axis (width); the main axis stays
             * content-sized except ALIGN_FILL stretches the last child */
            int cw_alloc = (w->align == FDK_ALIGN_FILL) ? inner_w : cw;
            if (w->align == FDK_ALIGN_CENTER)
                layout_assign(c, inner_x + (inner_w - cw_alloc) / 2, pos,
                              cw_alloc, ch_alloc);
            else if (w->align == FDK_ALIGN_END)
                layout_assign(c, inner_x + inner_w - cw_alloc, pos,
                              cw_alloc, ch_alloc);
            else
                layout_assign(c, inner_x, pos, cw_alloc, ch_alloc);
            pos += ch_alloc + w->spacing;
        } else {
            int cw_alloc = cw;
            int ch_alloc = (w->align == FDK_ALIGN_FILL) ? inner_h : ch;
            if (w->align == FDK_ALIGN_CENTER)
                layout_assign(c, pos, inner_y + (inner_h - ch_alloc) / 2,
                              cw_alloc, ch_alloc);
            else if (w->align == FDK_ALIGN_END)
                layout_assign(c, pos, inner_y + inner_h - ch_alloc,
                              cw_alloc, ch_alloc);
            else
                layout_assign(c, pos, inner_y, cw_alloc, ch_alloc);
            pos += cw_alloc + w->spacing;
        }
    }
}

static void layout_root(fdk_window *win)
{
    widget_win *ws = wstate(win);
    if (!ws || !ws->root)
        return;
    int w, h;
    fdk_window_get_size(win, &w, &h);
    layout_assign(ws->root, 0, 0, w, h);
}

/* ---------------------------------------------------------------- paint --- */

static void paint_widget(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                         fdk_font *font)
{
    if (!w->visible)
        return;
    fdk_color bg = t->widget_bg;
    if (w->hover && w->type == FDK_W_BUTTON)
        bg = w->pressed ? t->widget_bg_active : t->widget_bg_hover;
    fdk_color fg = w->enabled ? t->text : t->text_dim;

    switch (w->type) {
    case FDK_W_CONTAINER:
        break; /* the window background shows through */
    case FDK_W_BUTTON:
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, bg);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        fdk_canvas_draw_text(cv, font, w->x + t->pad, w->y + w->h - t->pad,
                             w->text, -1, fg);
        break;
    case FDK_W_LABEL:
        fdk_canvas_draw_text(cv, font, w->x + t->pad, w->y + w->h - t->pad,
                             w->text, -1, fg);
        break;
    case FDK_W_ENTRY: {
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, bg);
        fdk_color b = (wstate(w->win)->focus == w) ? t->accent : t->border;
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, b);
        fdk_canvas_draw_text(cv, font, w->x + t->pad, w->y + w->h - t->pad,
                             w->text, -1, fg);
        /* caret: 1px line at the insertion point, focused only */
        if (wstate(w->win)->focus == w) {
            int cw = fdk_text_width(font, w->text, w->caret);
            fdk_canvas_fill_rect(cv, w->x + t->pad + cw, w->y + 4, 1,
                                 w->h - 8, t->accent);
        }
        break;
    }
    case FDK_W_CHECKBOX:
    case FDK_W_RADIO: {
        int box = (w->h - t->pad * 2) - 2; /* square with the text */
        if (box < 6)
            box = 6;
        int by = w->y + (w->h - box) / 2;
        fdk_canvas_draw_rect(cv, w->x + t->pad, by, box, box, t->border);
        if (w->checked) {
            if (w->type == FDK_W_CHECKBOX)
                fdk_canvas_fill_rect(cv, w->x + t->pad + 2, by + 2,
                                     box - 3, box - 3, t->accent);
            else
                fdk_canvas_fill_circle(cv, w->x + t->pad + box / 2,
                                        by + box / 2, box / 2 - 2,
                                        t->accent);
        }
        fdk_canvas_draw_text(cv, font, w->x + t->pad + box + 8,
                             w->y + w->h - t->pad, w->text, -1, fg);
        break;
    }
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
    fdk_theme_default(&ws->theme);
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
    if (parent->type != FDK_W_CONTAINER) {
        fdk__set_error("widget: parent is not a container");
        return NULL;
    }
    if (parent->n_children >= MAX_CHILDREN) {
        fdk__set_error("widget: too many children");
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

void fdk_widget_destroy(fdk_widget *w)
{
    if (!w)
        return;
    for (int i = 0; i < w->n_children; i++)
        fdk_widget_destroy(w->children[i]);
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
        if (ws->hover == w)
            ws->hover = NULL;
        if (ws->focus == w)
            ws->focus = NULL;
    }
    if (!w->parent && ws) {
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
    if (!w || !utf8)
        return;
    snprintf(w->text, sizeof(w->text), "%s", utf8);
    w->caret = (int)strlen(utf8); /* caret trails the new text */
    mark_dirty(w);
    layout_root(w->win); /* text changed the content size */
}

const char *fdk_widget_text(fdk_widget *w)
{
    return w ? w->text : "";
}

void fdk_widget_set_checked(fdk_widget *w, bool checked)
{
    if (!w || w->checked == checked)
        return;
    w->checked = checked;
    if (checked && w->type == FDK_W_RADIO && w->parent) {
        /* sibling radios form a group: uncheck the others */
        for (int i = 0; i < w->parent->n_children; i++) {
            fdk_widget *s = w->parent->children[i];
            if (s != w && s->type == FDK_W_RADIO && s->checked) {
                s->checked = false;
                mark_dirty(s);
            }
        }
    }
    mark_dirty(w);
    if (w->handlers.on_change)
        w->handlers.on_change(w, w->user);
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

void fdk_widget_set_theme(fdk_window *win, const fdk_theme *theme)
{
    widget_win *ws = wstate(win);
    if (!ws || !theme)
        return;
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
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *hit = hit_test(w->children[i], x, y);
        if (hit)
            return hit;
    }
    if (w->type == FDK_W_CONTAINER)
        return NULL; /* containers are not interactive themselves */
    return w;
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

bool fdk_widget_dispatch(fdk_window *win, const fdk_event *ev)
{
    widget_win *ws = wstate(win);
    if (!ws || !ws->root || !ev || ev->window != win)
        return false;

    switch (ev->type) {
    case FDK_EVENT_POINTER_MOTION: {
        fdk_widget *hit = hit_test(ws->root, ev->as.motion.x,
                                   ev->as.motion.y);
        if (hit != ws->hover) {
            if (ws->hover)
                ws->hover->hover = false, mark_dirty(ws->hover);
            ws->hover = hit;
            if (hit) {
                hit->hover = true;
                mark_dirty(hit);
            }
        }
        return hit != NULL;
    }
    case FDK_EVENT_POINTER_BUTTON: {
        int x = ev->as.button.x, y = ev->as.button.y;
        bool down = ev->as.button.down;
        fdk_widget *hit = hit_test(ws->root, x, y);
        if (!down && ws->focus && ws->focus->type == FDK_W_ENTRY) {
            /* release outside the entry still ends the press */
        }
        if (!hit)
            return false;
        if (hit->type == FDK_W_BUTTON) {
            hit->pressed = down;
            mark_dirty(hit);
            if (!down && hit->enabled && hit->handlers.on_click)
                hit->handlers.on_click(hit, hit->user);
            return true;
        }
        if (down && (hit->type == FDK_W_CHECKBOX || hit->type == FDK_W_RADIO)
            && hit->enabled) {
            fdk_widget_set_checked(
                hit, hit->type == FDK_W_RADIO ? true : !hit->checked);
            return true;
        }
        if (hit->type == FDK_W_ENTRY) {
            ws->focus = hit; /* entry: click to focus */
            mark_dirty(hit);
            return true;
        }
        return false;
    }
    case FDK_EVENT_KEY: {
        if (!ev->as.key.down || !ws->focus)
            return false;
        fdk_widget *e = ws->focus;
        if (e->type != FDK_W_ENTRY)
            return false;
        uint32_t cp = ev->as.key.codepoint;
        fdk_key sym = ev->as.key.sym;
        int len = (int)strlen(e->text);
        if (sym == FDK_KEY_BACKSPACE) {
            if (e->caret > 0) {
                int p = prev_utf8(e->text, e->caret);
                memmove(e->text + p, e->text + e->caret,
                        (size_t)(len - e->caret) + 1);
                e->caret = p;
            }
        } else if (sym == FDK_KEY_DELETE) {
            if (e->caret < len) {
                int n = next_utf8(e->text, e->caret);
                memmove(e->text + e->caret, e->text + n,
                        (size_t)(len - n) + 1);
            }
        } else if (sym == FDK_KEY_LEFT) {
            e->caret = prev_utf8(e->text, e->caret);
        } else if (sym == FDK_KEY_RIGHT) {
            e->caret = next_utf8(e->text, e->caret);
        } else if (sym == FDK_KEY_HOME) {
            e->caret = 0;
        } else if (sym == FDK_KEY_END) {
            e->caret = len;
        } else if (cp >= 0x20 && cp != 0x7F && len + 4 < TEXT_MAX) {
            /* insert the UTF-8 encoding of the codepoint at the caret */
            char tmp[5];
            int n = 0;
            if (cp < 0x80) {
                tmp[n++] = (char)cp;
            } else if (cp < 0x800) {
                tmp[n++] = (char)(0xC0 | cp >> 6);
                tmp[n++] = (char)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                tmp[n++] = (char)(0xE0 | cp >> 12);
                tmp[n++] = (char)(0x80 | (cp >> 6 & 0x3F));
                tmp[n++] = (char)(0x80 | (cp & 0x3F));
            } else {
                tmp[n++] = (char)(0xF0 | cp >> 18);
                tmp[n++] = (char)(0x80 | (cp >> 12 & 0x3F));
                tmp[n++] = (char)(0x80 | (cp >> 6 & 0x3F));
                tmp[n++] = (char)(0x80 | (cp & 0x3F));
            }
            memmove(e->text + e->caret + n, e->text + e->caret,
                    (size_t)(len - e->caret) + 1);
            memcpy(e->text + e->caret, tmp, (size_t)n);
            e->caret += n;
        } else {
            return false;
        }
        mark_dirty(e);
        layout_root(win);
        if (e->handlers.on_edit)
            e->handlers.on_edit(e, e->user);
        return true;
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
    if (!w->dirty || !w->visible)
        return;
    fdk_canvas_set_clip(cv, w->x, w->y, w->w, w->h);
    paint_widget(cv, w, t, font);
    fdk_canvas_set_clip(cv, 0, 0, 0, 0); /* clip-in-all */
    clear_subtree(w);
}

void fdk_widget_frame(fdk_window *win)
{
    widget_win *ws = wstate(win);
    if (!ws || !ws->root)
        return;
    fdk_canvas *cv = fdk_window_canvas(win);
    int w, h;
    fdk_window_get_size(win, &w, &h);

    if (ws->root->dirty || ws->root->w != w || ws->root->h != h) {
        /* window resize or a full-tree dirty: relayout + repaint all */
        layout_root(win);
        fdk_canvas_clear(cv, ws->theme.window_bg);
        fdk_font *font = default_font(ws->theme.font_size);
        paint_widget(cv, ws->root, &ws->theme, font);
        clear_subtree(ws->root);
    } else {
        fdk_font *font = default_font(ws->theme.font_size);
        for (int i = 0; i < ws->root->n_children; i++)
            repaint_dirty(cv, ws->root->children[i], &ws->theme, font);
    }
    fdk_window_present(win);
}
