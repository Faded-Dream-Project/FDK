/*
 * widget_buttons.c — the button family of the widget set's second
 * batch: the toggle button, the menu button, the split button, the
 * button box and the three picker buttons (colour, font, file). The
 * widgets draw with the plain button's look (the widget background,
 * its border, the text at the padding) and share its hover and press
 * states; the picker buttons open the modal dialogs of dialogs.c.
 *
 * The state lives in w->btn; the popup menus of the menu and split
 * buttons are context menus of the window (fdk_menu_create) whose
 * on_menu is forwarded to the button.
 */
#include "widget_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct fdk_buttons {
    fdk_color colour;  /* colour button */
    int size;          /* font button: the pixel size */
    char *title;       /* the picker dialog's title (NULL: the kind's) */
    char *path;        /* file button: the chosen absolute path */
    char *filters;     /* file button: the dialog's filters */
    bool save;         /* file button: a save dialog */
    fdk_widget *menu;  /* menu/split button: its context menu */
} fdk_buttons;

static fdk_buttons *btn_of(const fdk_widget *w)
{
    if (!w || !w->btn)
        return NULL;
    return w->btn;
}

static fdk_buttons *btn_new(fdk_widget *w)
{
    if (w->btn)
        return w->btn;
    fdk_buttons *b = calloc(1, sizeof *b);
    if (!b)
        return NULL;
    b->size = 12;
    b->colour = 0xFF808080u;
    w->btn = b;
    return b;
}

void fdk__buttons_destroy(fdk_widget *w);
void fdk__buttons_destroy(fdk_widget *w)
{
    fdk_buttons *b = w->btn;
    if (!b)
        return;
    free(b->title);
    free(b->path);
    free(b->filters);
    free(b);
    w->btn = NULL;
}

/* the width of the arrow part of a menu or split button */
#define ARROW_W 22

static fdk_color ink(const fdk_widget *w, const fdk_theme *t)
{
    return w->enabled ? t->text : t->text_dim;
}

/* the button's face: the background by hover, press and the active
 * (checked, menu open) state, then the border */
static void button_face(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, bool active)
{
    fdk_color bg = t->widget_bg;
    if (active)
        bg = t->widget_bg_active;
    else if (w->hover)
        bg = w->pressed ? t->widget_bg_active : t->widget_bg_hover;
    fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, bg);
}

/* a down arrow in an ARROW_W wide part at the right edge */
static void arrow(fdk_canvas *cv, fdk_widget *w, fdk_theme *t)
{
    int cx = w->x + w->w - ARROW_W / 2 - 1, cy = w->y + w->h / 2;
    fdk_canvas_draw_line(cv, cx - 4, cy - 2, cx, cy + 2, ink(w, t));
    fdk_canvas_draw_line(cv, cx, cy + 2, cx + 4, cy - 2, ink(w, t));
}

/* ------------------------------------------------------------ toggle --- */

/* --------------------------------------------------------- menu button */

/* the button's context menu, created with its first item */
static fdk_widget *menu_of_button(fdk_widget *w, bool create)
{
    fdk_buttons *b = btn_of(w);
    if (!b && create)
        b = btn_new(w);
    if (!b)
        return NULL;
    if (!b->menu && create) {
        fdk_widget *menu = fdk_menu_create(w->win);
        if (!menu)
            return NULL;
        b->menu = menu;
    }
    return b->menu;
}

/* the menu's choice is the button's */
static void menu_chosen(fdk_widget *menu, int item, void *user)
{
    (void)menu;
    fdk_widget *button = user;
    if (button->handlers.on_menu)
        button->handlers.on_menu(button, item, button->user);
}

static int menu_add(fdk_widget *w, const char *label)
{
    fdk_widget *menu = menu_of_button(w, true);
    if (!menu || !label) {
        fdk__set_error("menu button: out of memory, or no label");
        return -1;
    }
    fdk_widget_handlers h = { 0 };
    h.on_menu = menu_chosen;
    fdk_widget_set_handlers(menu, &h, w);
    return fdk_widget_menu_item(menu, label, NULL);
}

int fdk_widget_menu_button_add(fdk_widget *w, const char *label)
{
    if (!w || w->type != FDK_W_MENUBUTTON) {
        fdk__set_error("menu button: not a menu button");
        return -1;
    }
    return menu_add(w, label);
}

int fdk_widget_split_button_add(fdk_widget *w, const char *label)
{
    if (!w || w->type != FDK_W_SPLITBUTTON) {
        fdk__set_error("split button: not a split button");
        return -1;
    }
    return menu_add(w, label);
}

/* the popup menu is showing */
static bool menu_open(fdk_widget *w)
{
    fdk_buttons *b = btn_of(w);
    return b && b->menu && fdk_widget_menu_popup(b->menu) != NULL;
}

/* open the menu under the button, or close it when it is open */
static void menu_popup(fdk_widget *w)
{
    fdk_widget *menu = menu_of_button(w, true);
    if (!menu) {
        fdk__set_error("menu button: the menu could not be created");
        return;
    }
    if (menu_open(w)) {
        fdk__menu_close(menu);
        return;
    }
    fdk_menu_context(w->win, w->x, w->y + w->h + 1, menu);
}

/* -------------------------------------------------------- button box --- */

static void box_button_clicked(fdk_widget *button, void *user)
{
    fdk_widget *box = user;
    if (!box || box->type != FDK_W_BUTTONBOX || !box->handlers.on_menu)
        return;
    box->handlers.on_menu(box, (int)(intptr_t)fdk_widget_get_user_data(button), box->user);
}

int fdk_widget_button_box_add(fdk_widget *w, const char *label, int response)
{
    if (!w || w->type != FDK_W_BUTTONBOX || !label) {
        fdk__set_error("button box: not a button box, or no label");
        return -1;
    }
    fdk_widget *b = fdk_widget_add(w, FDK_W_BUTTON);
    if (!b) {
        fdk__set_error("button box: out of memory");
        return -1;
    }
    fdk_widget_set_text(b, label);
    fdk_widget_set_user_data(b, (void *)(intptr_t)response);
    fdk_widget_handlers h = { 0 };
    h.on_click = box_button_clicked;
    fdk_widget_set_handlers(b, &h, w);
    fdk__w_layout_root(w->win);
    for (int i = 0; i < w->n_children; i++)
        if (w->children[i] == b)
            return i;
    return -1;
}

/* the extent of the row: the children plus the spacing between them */
static void box_extent(fdk_widget *w, const fdk_theme *t, int *along, int *across)
{
    *along = 0;
    *across = 0;
    int n = 0;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible)
            continue;
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = c->fixed_w;
        if (c->fixed_h > 0)
            ch = c->fixed_h;
        *along += (w->vertical ? ch : cw) + (n ? t->spacing : 0);
        if ((w->vertical ? cw : ch) > *across)
            *across = w->vertical ? cw : ch;
        n++;
    }
}

void fdk__buttons_assign_children(fdk_widget *w, const fdk_theme *t);
void fdk__buttons_assign_children(fdk_widget *w, const fdk_theme *t)
{
    if (w->type != FDK_W_BUTTONBOX)
        return;
    int along, across, n = 0;
    box_extent(w, t, &along, &across);
    int inner = (w->vertical ? w->h : w->w) - t->pad * 2;
    int pos = t->pad;
    int extra = 0;
    if (w->label_align == FDK_ALIGN_CENTER)
        pos += (inner - along) / 2;
    else if (w->label_align == FDK_ALIGN_END)
        pos += inner - along;
    else if (w->label_align == FDK_ALIGN_FILL && along > 0) {
        /* the buttons share the leftover space equally */
        int count = 0;
        for (int i = 0; i < w->n_children; i++)
            count += w->children[i]->visible;
        extra = count ? (inner - along) / count : 0;
        if (extra < 0)
            extra = 0;
    }
    if (pos < t->pad)
        pos = t->pad;
    for (int i = 0; i < w->n_children; i++) {
        fdk_widget *c = w->children[i];
        if (!c->visible)
            continue;
        int cw = 0, ch = 0;
        fdk__w_widget_measure(c, t, &cw, &ch);
        if (c->fixed_w > 0)
            cw = c->fixed_w;
        if (c->fixed_h > 0)
            ch = c->fixed_h;
        if (w->vertical) {
            int y = w->y + pos;
            int x = w->x + t->pad + (w->w - t->pad * 2 - cw) / 2;
            fdk__w_layout_child(c, x, y, cw, ch + extra);
            pos += ch + extra + t->spacing;
        } else {
            int x = w->x + pos;
            int y = w->y + t->pad + (w->h - t->pad * 2 - ch) / 2;
            fdk__w_layout_child(c, x, y, cw + extra, ch);
            pos += cw + extra + t->spacing;
        }
        n++;
    }
    (void)n;
}

/* -------------------------------------------------------- pickers --- */

void fdk_widget_color_button_set_color(fdk_widget *w, fdk_color color)
{
    if (!w || w->type != FDK_W_COLORBUTTON)
        return;
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    b->colour = color | 0xFF000000u;
    char label[16];
    snprintf(label, sizeof label, "#%02X%02X%02X", fdk_color_r(b->colour),
             fdk_color_g(b->colour), fdk_color_b(b->colour));
    fdk_widget_set_text(w, label);
    fdk__w_mark_dirty(w);
}

fdk_color fdk_widget_color_button_color(const fdk_widget *w)
{
    fdk_buttons *b = w && w->type == FDK_W_COLORBUTTON ? btn_of(w) : NULL;
    return b ? b->colour : 0;
}

void fdk_widget_font_button_set_font(fdk_widget *w, const char *family, int size)
{
    if (!w || w->type != FDK_W_FONTBUTTON || !family)
        return;
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    b->size = size > 0 ? size : 12;
    char label[128];
    snprintf(label, sizeof label, "%s %d", family, b->size);
    fdk_widget_set_text(w, label);
    fdk__w_mark_dirty(w);
}

bool fdk_widget_font_button_font(const fdk_widget *w, char *family, size_t cap, int *size)
{
    if (size)
        *size = 0;
    if (family && cap)
        family[0] = 0;
    fdk_buttons *b = w && w->type == FDK_W_FONTBUTTON ? btn_of(w) : NULL;
    if (!b || !w->text)
        return false;
    /* the label is "Family Size": the family is everything before the
     * last space */
    const char *last = strrchr(w->text, ' ');
    if (!last)
        return false;
    if (size)
        *size = b->size;
    if (family && cap) {
        size_t n = (size_t)(last - w->text);
        if (n >= cap)
            n = cap - 1;
        memcpy(family, w->text, n);
        family[n] = 0;
    }
    return true;
}

void fdk_widget_file_button_set_path(fdk_widget *w, const char *path)
{
    if (!w || w->type != FDK_W_FILEBUTTON)
        return;
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    char *copy = path ? strdup(path) : NULL;
    if (path && !copy) {
        fdk__set_error("file button: out of memory");
        return;
    }
    free(b->path);
    b->path = copy;
    const char *name = path ? strrchr(path, '/') : NULL;
#ifdef _WIN32
    const char *bs = path ? strrchr(path, '\\') : NULL;
    if (bs && (!name || bs > name))
        name = bs;
#endif
    name = name ? name + 1 : path;
    fdk_widget_set_text(w, name && *name ? name : "Choose a file\xE2\x80\xA6");
    fdk__w_mark_dirty(w);
}

const char *fdk_widget_file_button_path(const fdk_widget *w)
{
    fdk_buttons *b = w && w->type == FDK_W_FILEBUTTON ? btn_of(w) : NULL;
    return b && b->path ? b->path : "";
}

void fdk_widget_file_button_set_filters(fdk_widget *w, const char *filters)
{
    if (!w || w->type != FDK_W_FILEBUTTON)
        return;
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    char *copy = filters ? strdup(filters) : NULL;
    if (filters && !copy)
        return;
    free(b->filters);
    b->filters = copy;
}

void fdk_widget_file_button_set_save(fdk_widget *w, bool save)
{
    if (!w || w->type != FDK_W_FILEBUTTON)
        return;
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    b->save = save;
}

void fdk_widget_picker_set_title(fdk_widget *w, const char *title)
{
    if (!w || (w->type != FDK_W_COLORBUTTON && w->type != FDK_W_FONTBUTTON
               && w->type != FDK_W_FILEBUTTON))
        return;
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    char *copy = title ? strdup(title) : NULL;
    if (title && !copy)
        return;
    free(b->title);
    b->title = copy;
}

static const char *picker_title(fdk_buttons *b, const char *fallback)
{
    return b && b->title ? b->title : fallback;
}

/* a picker's dialog chose something: record it and tell the app */
static void picked(fdk_widget *w)
{
    fdk__w_mark_dirty(w);
    if (w->handlers.on_change)
        w->handlers.on_change(w, w->user);
}

/* the colour dialog */
static void pick_colour(fdk_widget *w)
{
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    fdk_color out = b->colour;
    if (fdk_dialog_color(w->win, picker_title(b, "Choose a colour"), b->colour, &out)) {
        fdk_widget_color_button_set_color(w, out);
        picked(w);
    }
}

/* the font dialog */
static void pick_font(fdk_widget *w)
{
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    char family[96] = "";
    if (b->size <= 0)
        b->size = 12;
    int size = b->size;
    if (fdk_dialog_font(w->win, picker_title(b, "Choose a font"), b->size, family,
                        sizeof family, &size)) {
        fdk_widget_font_button_set_font(w, family, size);
        picked(w);
    }
}

/* the file dialog: the chosen path is copied into the button */
static void pick_file(fdk_widget *w)
{
    fdk_buttons *b = btn_new(w);
    if (!b)
        return;
    char out[4096];
    fdk_dialog_desc desc = { 0 };
    desc.title = picker_title(b, b->save ? "Save a file" : "Choose a file");
    desc.filters = b->filters;
    const char *name = strrchr(b->path ? b->path : "", '/');
#ifdef _WIN32
    const char *bs = strrchr(b->path ? b->path : "", '\\');
    if (bs && (!name || bs > name))
        name = bs;
#endif
    desc.suggested = name ? name + 1 : NULL;
    bool got = b->save ? fdk_dialog_save_file(w->win, &desc, out, sizeof out)
                       : fdk_dialog_open_file(w->win, &desc, out, sizeof out);
    if (got) {
        fdk_widget_file_button_set_path(w, out);
        picked(w);
    }
}

/* ------------------------------------------------------ measure/paint --- */

void fdk__buttons_measure(fdk_widget *w, const fdk_theme *t, int *mw, int *mh)
{
    int tw = 0, th = 0;
    switch (w->type) {
    case FDK_W_TOGGLE:
        fdk__w_text_size(t, w->text ? w->text : "", &tw, &th);
        *mw = tw + t->pad * 2 + 2;
        *mh = th + t->pad * 2;
        break;
    case FDK_W_MENUBUTTON:
    case FDK_W_SPLITBUTTON:
        fdk__w_text_size(t, w->text ? w->text : "", &tw, &th);
        *mw = w->fixed_w ? w->fixed_w : tw + t->pad * 2 + ARROW_W + 2;
        *mh = th + t->pad * 2;
        break;
    case FDK_W_BUTTONBOX: {
        int along, across;
        box_extent(w, t, &along, &across);
        if (w->vertical) {
            *mw = w->fixed_w ? w->fixed_w : across + t->pad * 2;
            *mh = along + t->pad * 2;
        } else {
            *mw = w->fixed_w ? w->fixed_w : along + t->pad * 2;
            *mh = across + t->pad * 2;
        }
        break;
    }
    case FDK_W_COLORBUTTON:
        fdk__w_text_size(t, w->text ? w->text : "", &tw, &th);
        *mw = tw + t->pad * 2 + 24;
        *mh = (th > 16 ? th : 16) + t->pad * 2;
        break;
    case FDK_W_FONTBUTTON:
    case FDK_W_FILEBUTTON:
        fdk__w_text_size(t, w->text ? w->text : "", &tw, &th);
        *mw = tw + t->pad * 2 + 2;
        *mh = th + t->pad * 2;
        break;
    default:
        break;
    }
}

/* is the pointer over the arrow part of a split button? */
static bool on_arrow(fdk_widget *w, int x)
{
    return x >= w->x + w->w - ARROW_W;
}

void fdk__buttons_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t, fdk_font *font)
{
    bool open = (w->type == FDK_W_MENUBUTTON || w->type == FDK_W_SPLITBUTTON)
                && menu_open(w);
    switch (w->type) {
    case FDK_W_TOGGLE:
        button_face(cv, w, t, w->checked);
        if (font)
            fdk_canvas_draw_text(cv, font, w->x + t->pad + 1,
                                 w->y + t->pad + fdk_font_ascent(font), w->text, -1,
                                 ink(w, t));
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h,
                             w->checked ? t->accent : t->border);
        break;
    case FDK_W_MENUBUTTON:
        button_face(cv, w, t, open);
        if (font)
            fdk_canvas_draw_text(cv, font, w->x + t->pad,
                                 w->y + t->pad + fdk_font_ascent(font), w->text, -1,
                                 ink(w, t));
        arrow(cv, w, t);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h,
                             open ? t->accent : t->border);
        break;
    case FDK_W_SPLITBUTTON: {
        button_face(cv, w, t, false);
        /* the arrow part: its own face, pressed or open */
        int ax = w->x + w->w - ARROW_W;
        fdk_color face = open ? t->widget_bg_active
                              : w->pressed ? t->widget_bg_active
                                           : w->hover ? t->widget_bg_hover : t->widget_bg;
        fdk_canvas_fill_rect(cv, ax, w->y, ARROW_W, w->h, face);
        fdk_canvas_draw_line(cv, ax, w->y, ax, w->y + w->h - 1, t->border);
        if (font)
            fdk_canvas_draw_text(cv, font, w->x + t->pad,
                                 w->y + t->pad + fdk_font_ascent(font), w->text, -1,
                                 ink(w, t));
        arrow(cv, w, t);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h,
                             open ? t->accent : t->border);
        break;
    }
    case FDK_W_BUTTONBOX:
        /* the buttons paint themselves; the box draws a rule under a
         * horizontal row when it sits at a window's end */
        break;
    case FDK_W_COLORBUTTON: {
        fdk_buttons *b = btn_of(w);
        button_face(cv, w, t, false);
        int s = 14;
        int sx = w->x + t->pad + 1, sy = w->y + (w->h - s) / 2;
        fdk_canvas_fill_round_rect(cv, sx, sy, s, s, 3, b ? b->colour : 0xFF808080u);
        fdk_canvas_draw_rect(cv, sx, sy, s, s, t->border);
        if (font)
            fdk_canvas_draw_text(cv, font, sx + s + t->pad,
                                 w->y + t->pad + fdk_font_ascent(font), w->text, -1,
                                 ink(w, t));
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        break;
    }
    case FDK_W_FONTBUTTON:
    case FDK_W_FILEBUTTON:
        button_face(cv, w, t, false);
        if (font)
            fdk_canvas_draw_text(cv, font, w->x + t->pad,
                                 w->y + t->pad + fdk_font_ascent(font), w->text, -1,
                                 ink(w, t));
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        break;
    default:
        break;
    }
}

/* ---------------------------------------------------------- dispatch --- */

bool fdk__buttons_dispatch(fdk_window *win, fdk_widget *w, const fdk_event *ev)
{
    (void)win;
    if (!w->enabled)
        return false;
    if (ev->type != FDK_EVENT_POINTER_BUTTON || ev->as.button.button != 1
        || !ev->as.button.down)
        return false;
    int x = ev->as.button.x;
    switch (w->type) {
    case FDK_W_MENUBUTTON:
        menu_popup(w);
        return true;
    case FDK_W_SPLITBUTTON:
        if (on_arrow(w, x)) {
            menu_popup(w);
            return true;
        }
        break;
    default:
        break;
    }
    return false;
}

/* the release of a press that started on the widget (the generic
 * button release handles BUTTON and LINK; this handles the family) */
bool fdk__buttons_release(fdk_window *win, fdk_widget *w, const fdk_event *ev)
{
    (void)win;
    if (!w->enabled)
        return false;
    bool hit = ev->as.button.x >= w->x && ev->as.button.x < w->x + w->w
               && ev->as.button.y >= w->y && ev->as.button.y < w->y + w->h;
    switch (w->type) {
    case FDK_W_TOGGLE:
        if (hit) {
            w->checked = !w->checked;
            fdk__w_mark_dirty(w);
            if (w->handlers.on_change)
                w->handlers.on_change(w, w->user);
        }
        return true;
    case FDK_W_SPLITBUTTON:
        if (hit && !on_arrow(w, ev->as.button.x) && w->handlers.on_click)
            w->handlers.on_click(w, w->user);
        return true;
    case FDK_W_COLORBUTTON:
        if (hit)
            pick_colour(w);
        return true;
    case FDK_W_FONTBUTTON:
        if (hit)
            pick_font(w);
        return true;
    case FDK_W_FILEBUTTON:
        if (hit)
            pick_file(w);
        return true;
    default:
        return false;
    }
}

/* the keyboard of the toggle button (the focused widget) */
bool fdk__buttons_key(fdk_widget *w, const fdk_event *ev);
bool fdk__buttons_key(fdk_widget *w, const fdk_event *ev)
{
    if (w->type != FDK_W_TOGGLE || !w->enabled || ev->type != FDK_EVENT_KEY
        || !ev->as.key.down)
        return false;
    fdk_key sym = ev->as.key.sym;
    bool space = sym == FDK_KEY_SPACE
                 || (sym == FDK_KEY_NONE && ev->as.key.codepoint == 0x20);
    if (sym != FDK_KEY_ENTER && !space)
        return false;
    w->checked = !w->checked;
    fdk__w_mark_dirty(w);
    if (w->handlers.on_change)
        w->handlers.on_change(w, w->user);
    return true;
}
