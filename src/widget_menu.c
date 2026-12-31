/*
 * widget_menu.c — the menu system (FDK_W_MENUBAR): declared in fdk.h
 * since Phase 3, implemented here (widget.c's cases were empty).
 *
 * Design: the bar is a normal layout child; each menu title opens a
 * popup container (fdk_widget_set_popup) holding LABEL-like menu items.
 * A menu item is a child FDK_W_MENUBAR-item widget? No — items are
 * data: label, shortcut, kind (normal / check / radio / separator) and
 * a submenu, stored per menu widget. The popup's painted rows come from
 * that data, so measure/hit/dispatch all read the same arrays.
 *
 * '&' mnemonics: "E&xit" underlines 'x' and Alt+X opens/activates.
 * Keyboard: arrows move, Enter runs, Escape closes, first letter after
 * a mnemonic press jumps. on_menu fires with the item index of the
 * TOP-LEVEL menu that owns the item (menus pass their own index in
 * their user data so one handler serves the whole bar).
 */

#include "widget_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* one menu item */
typedef enum {
    MI_NORMAL = 0,
    MI_CHECK,
    MI_RADIO,
    MI_SEPARATOR,
    MI_SUBMENU,
} menu_item_kind;

typedef struct menu_item {
    char *label;      /* '&' marks the mnemonic */
    char *shortcut;   /* right-aligned hint ("Ctrl+O"), may be NULL    */
    menu_item_kind kind;
    bool checked;     /* MI_CHECK / MI_RADIO                            */
    fdk_widget *submenu; /* MI_SUBMENU: the nested menu widget (which
                          * itself is FDK_W_MENUBAR with one title)    */
    int id;           /* the index reported through on_menu           */
} menu_item;

/* per-menu state, hung on the menu widget through w->items pointers is
 * wrong (items is the list widget's API); menus use pages[] + a side
 * allocation kept in w->user? No: keep it in a small registry keyed by
 * the widget pointer — simpler and safe for the sizes menus reach. */
typedef struct menu_state {
    fdk_widget *w;         /* the menu widget (a MENUBAR row item)     */
    menu_item *items;
    int n_items, cap_items;
    fdk_widget *popup;     /* the open popup container, NULL when shut */
    int hover_item;        /* row under the pointer (-1)                */
    int open_col;          /* menubar: which column is open (-1)       */
    struct menu_state *parent_menu; /* submenu chain                   */
    char *title;           /* '&' mnemonic included                     */
    char title_noamp[64];  /* display form                              */
    int mnemonic;          /* codepoint after '&' (0 = none)            */
    bool open;
} menu_state;

/* registry: linear, menus are few */
static menu_state *g_menus[128];
static int g_n_menus;

static menu_state *menu_state_new(fdk_widget *w, const char *title)
{
    if (g_n_menus >= (int)(sizeof g_menus / sizeof g_menus[0]))
        return NULL;
    menu_state *m = calloc(1, sizeof(*m));
    if (!m)
        return NULL;
    m->w = w;
    m->hover_item = -1;
    m->open_col = -1;
    m->title = strdup(title ? title : "");
    if (!m->title) {
        free(m);
        return NULL;
    }
    /* strip '&' for display, remember the mnemonic */
    const char *amp = strchr(m->title, '&');
    if (amp && amp[1]) {
        char pre[64];
        size_t n = (size_t)(amp - m->title);
        if (n > sizeof pre - 2)
            n = sizeof pre - 2;
        memcpy(pre, m->title, n);
        snprintf(pre + n, sizeof pre - n, "%s", amp + 1);
        snprintf(m->title_noamp, sizeof m->title_noamp, "%s", pre);
        /* the mnemonic is the codepoint after '&' (UTF-8 aware) */
        unsigned char c0 = (unsigned char)amp[1];
        if (c0 < 0x80)
            m->mnemonic = c0;
        else if ((c0 & 0xE0) == 0xC0 && amp[2])
            m->mnemonic = (c0 & 0x1F) << 6 | (amp[2] & 0x3F);
        else if ((c0 & 0xF0) == 0xE0 && amp[3])
            m->mnemonic = (c0 & 0x0F) << 12 | (amp[1 + 1] & 0x3F) << 6
                          | (amp[3] & 0x3F);
        else
            m->mnemonic = 0;
        m->mnemonic = (uint32_t)toupper((int)(unsigned char)m->mnemonic)
                      | (m->mnemonic & 0x7F);
        /* normalize: A-Z compare ASCII-upper; keep UTF-8 letters raw */
        if (m->mnemonic >= 'a' && m->mnemonic <= 'z')
            m->mnemonic = m->mnemonic - 'a' + 'A';
    } else {
        snprintf(m->title_noamp, sizeof m->title_noamp, "%s", m->title);
    }
    g_menus[g_n_menus++] = m;
    return m;
}

static void menu_state_free(menu_state *m)
{
    if (!m)
        return;
    for (int i = 0; i < m->n_items; i++) {
        free(m->items[i].label);
        free(m->items[i].shortcut);
    }
    free(m->items);
    if (m->popup)
        fdk_widget_destroy(m->popup);
    free(m->title);
    free(m);
}

/* state lookup by the widget that carries it. The state lives in
 * w->pages[0] (the tabs page array — menus never use it), NOT in
 * w->user: fdk_widget_set_handlers() overwrites ->user with the app's
 * own callback data, and the menu must survive that (the text_editor
 * example sets handlers on every menu). */
static menu_state *menu_of(fdk_widget *w)
{
    if (!w || w->type != FDK_W_MENUBAR)
        return NULL;
    return (menu_state *)w->pages;
}

/* store the state on a menu widget */
static void menu_set_state(fdk_widget *w, menu_state *m)
{
    w->pages = (fdk_widget **)m;
}

/* strip '&' from a label into out (max bytes); returns the mnemonic
 * codepoint the same way menu_state_new computes it, and *ul the
 * display index of the underline (byte offset after stripping) */
static uint32_t label_plain(const char *label, char *out, size_t cap,
                            int *ul)
{
    size_t o = 0;
    *ul = -1;
    uint32_t mn = 0;
    for (const char *p = label; *p && o + 5 < cap;) {
        if (*p == '&' && p[1] && p[1] != '&') {
            const char *c = p + 1;
            if (*ul < 0)
                *ul = (int)o;
            unsigned char c0 = (unsigned char)*c;
            int clen = 1;
            if ((c0 & 0xE0) == 0xC0)
                clen = 2;
            else if ((c0 & 0xF0) == 0xE0)
                clen = 3;
            else if ((c0 & 0xF8) == 0xF0)
                clen = 4;
            for (int k = 0; k < clen && c[k] && o + 1 < cap; k++)
                out[o++] = c[k];
            if (*ul == (int)o - clen || *ul == (int)o - (int)strlen(c)) {
                /* mnemonic: first codepoint of the stripped run */
                if (c0 < 0x80)
                    mn = c0;
                else if ((c0 & 0xE0) == 0xC0)
                    mn = (c0 & 0x1F) << 6 | (c[1] & 0x3F);
                else if ((c0 & 0xF0) == 0xE0)
                    mn = (c0 & 0x0F) << 12 | (c[1] & 0x3F) << 6
                         | (c[2] & 0x3F);
            }
            p += 1 + clen;
            continue;
        }
        out[o++] = *p++;
    }
    out[o] = '\0';
    if (mn >= 'a' && mn <= 'z')
        mn = mn - 'a' + 'A';
    return mn;
}

/* ---------------------------------------------------------------- public -- */

fdk_widget *fdk_widget_menu_add(fdk_widget *bar, const char *title)
{
    if (!bar || bar->type != FDK_W_MENUBAR) {
        fdk__set_error("menu: parent is not a menu bar");
        return NULL;
    }
    fdk_widget *menu = fdk_widget_add(bar, FDK_W_MENUBAR);
    if (!menu)
        return NULL;
    menu_state *m = menu_state_new(menu, title);
    if (!m) {
        fdk__set_error("menu: out of memory");
        /* the child must not stay in the bar: a state-less MENUBAR
         * would crash menu_of() derefs (any_open, dispatch) */
        fdk_widget_destroy(menu);
        return NULL;
    }
    menu_set_state(menu, m);
    /* heap text (A1): the title is unlimited */
    fdk_widget_set_text(menu, m->title_noamp);
    menu->handlers = bar->handlers; /* inherit; apps override per menu */
    fdk__w_mark_dirty(bar);
    return menu;
}

/* sentinel labels for special items */
#define MENU_SEP "\x01"

int fdk_widget_menu_item(fdk_widget *menu, const char *label,
                          const char *shortcut)
{
    menu_state *m = menu_of(menu);
    if (!m || m->w != menu) {
        fdk__set_error("menu: not a menu widget");
        return -1;
    }
    if (m->n_items >= 4096) {
        fdk__set_error("menu: too many items");
        return -1;
    }
    if (m->cap_items == m->n_items) {
        int cap = m->cap_items ? m->cap_items * 2 : 8;
        menu_item *ni = realloc(m->items, (size_t)cap * sizeof *ni);
        if (!ni) {
            fdk__set_error("menu: out of memory");
            return -1;
        }
        m->items = ni;
        m->cap_items = cap;
    }
    menu_item *it = &m->items[m->n_items];
    memset(it, 0, sizeof *it);
    it->label = strdup(label ? label : "");
    it->shortcut = shortcut ? strdup(shortcut) : NULL;
    if (!it->label || (shortcut && !it->shortcut)) {
        fdk__set_error("menu: out of memory");
        free(it->label);
        it->label = NULL;
        return -1;
    }
    it->kind = MI_NORMAL;
    it->id = m->n_items;
    return m->n_items++;
}

/* extra item APIs the '&' features need (public, additive) */
static int menu_add_kind(fdk_widget *menu, menu_item_kind kind,
                         const char *label, const char *shortcut,
                         bool checked)
{
    menu_state *m = menu_of(menu);
    if (!m) {
        fdk__set_error("menu: not a menu widget");
        return -1;
    }
    int idx = fdk_widget_menu_item(menu, label, shortcut);
    if (idx < 0)
        return -1;
    m->items[idx].kind = kind;
    m->items[idx].checked = checked;
    return idx;
}

int fdk_widget_menu_item_check(fdk_widget *menu, const char *label,
                                const char *shortcut, bool checked)
{
    return menu_add_kind(menu, MI_CHECK, label, shortcut, checked);
}

int fdk_widget_menu_item_radio(fdk_widget *menu, const char *label,
                                const char *shortcut)
{
    return menu_add_kind(menu, MI_RADIO, label, shortcut, true);
}

int fdk_widget_menu_item_separator(fdk_widget *menu)
{
    menu_state *m = menu_of(menu);
    if (!m) {
        fdk__set_error("menu: not a menu widget");
        return -1;
    }
    int idx = fdk_widget_menu_item(menu, MENU_SEP, NULL);
    if (idx < 0)
        return -1;
    m->items[idx].kind = MI_SEPARATOR;
    return idx;
}

int fdk_widget_menu_item_submenu(fdk_widget *menu, const char *label,
                                  fdk_widget *submenu)
{
    menu_state *m = menu_of(menu);
    menu_state *sm = menu_of(submenu);
    if (!m || !sm || submenu->type != FDK_W_MENUBAR) {
        fdk__set_error("menu: submenu is not a menu widget");
        return -1;
    }
    if (sm->parent_menu) {
        fdk__set_error("menu: submenu already attached");
        return -1;
    }
    int idx = fdk_widget_menu_item(menu, label, NULL);
    if (idx < 0)
        return -1;
    m->items[idx].kind = MI_SUBMENU;
    m->items[idx].submenu = submenu;
    sm->parent_menu = m;
    return idx;
}

void fdk_widget_menu_item_set_checked(fdk_widget *menu, int index,
                                       bool checked)
{
    menu_state *m = menu_of(menu);
    if (!m || index < 0 || index >= m->n_items)
        return;
    if (m->items[index].kind == MI_RADIO && checked) {
        /* radio: uncheck the siblings of the same run */
        int run_s = index;
        while (run_s > 0 && m->items[run_s - 1].kind == MI_RADIO)
            run_s--;
        int run_e = index;
        while (run_e + 1 < m->n_items && m->items[run_e + 1].kind == MI_RADIO)
            run_e++;
        for (int i = run_s; i <= run_e; i++)
            m->items[i].checked = false;
    }
    m->items[index].checked = checked;
    if (m->popup)
        fdk__w_mark_dirty(m->popup);
}

bool fdk_widget_menu_item_checked(fdk_widget *menu, int index)
{
    menu_state *m = menu_of(menu);
    return m && index >= 0 && index < m->n_items && m->items[index].checked;
}

/* ------------------------------------------------------------- geometry ---
 * Row geometry of an open popup, shared by paint/hit/measure.
 * Row height: text line + 2*pad/3. Columns: [mark 22px][label][shortcut].
 */

static int menu_row_h(const fdk_theme *t, fdk_font *f)
{
    int lh = fdk_font_ascent(f) + fdk_font_descent(f);
    return lh + (t->pad * 2) / 3 + 4;
}

static int menu_shortcut_w(const fdk_theme *t, fdk_font *f,
                            const menu_item *it)
{
    (void)t;
    if (!it->shortcut)
        return 0;
    return fdk_text_width(f, it->shortcut, -1) + 12;
}

/* popup width: the widest label + marks + shortcut column */
static int menu_popup_w(menu_state *m, const fdk_theme *t, fdk_font *f)
{
    int mark = 22 + t->pad;
    int w = 8;
    for (int i = 0; i < m->n_items; i++) {
        menu_item *it = &m->items[i];
        if (it->kind == MI_SEPARATOR)
            continue;
        char plain[W_TEXT_MAX];
        int ul;
        label_plain(it->label, plain, sizeof plain, &ul);
        int lw = fdk_text_width(f, plain, -1);
        int rw = mark + lw + menu_shortcut_w(t, f, it) + t->pad * 2 + 6;
        if (rw > w)
            w = rw;
    }
    return w;
}

static int menu_popup_h(menu_state *m, const fdk_theme *t, fdk_font *f)
{
    int h = 2;
    for (int i = 0; i < m->n_items; i++) {
        if (m->items[i].kind == MI_SEPARATOR)
            h += 5;
        else
            h += menu_row_h(t, f);
    }
    return h;
}

/* rebuild (create) the popup container for a menu under (x, y):
 * an abs-positioned FDK_W_CONTAINER child of the ROOT, popup-flagged */
static void menu_open_at(fdk_window *win, menu_state *m, int x, int y)
{
    widget_win *ws = fdk__w_wstate(win);
    if (!ws || m->popup)
        return;
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    if (!f)
        return;
    fdk_widget *root = ws->root;
    /* the popup paints through the MENUBAR paint path: it carries the
     * owner's menu_state in ->user, so rows render with the same code
     * that paints bar titles */
    fdk_widget *pop = fdk_widget_add(root, FDK_W_MENUBAR);
    if (!pop)
        return;
    menu_set_state(pop, m); /* the OWNER's state (menu_of(pop) == m) */
    pop->dir = FDK_DIR_V;
    pop->align = FDK_ALIGN_START;
    pop->pad = 0;
    pop->spacing = 0;
    fdk_widget_set_pos(pop, x, y);
    fdk_widget_set_popup(pop, true);
    pop->fixed_w = menu_popup_w(m, &t, f);
    pop->fixed_h = menu_popup_h(m, &t, f);
    m->popup = pop;
    m->open = true;
    m->hover_item = -1;
    fdk__w_layout_root(win);
}

/* close this menu's popup and every submenu below it */
static void menu_close(menu_state *m)
{
    if (!m)
        return;
    /* close submenus first (they are items of this menu) */
    for (int i = 0; i < m->n_items; i++) {
        if (m->items[i].kind == MI_SUBMENU && m->items[i].submenu)
            menu_close(menu_of(m->items[i].submenu));
    }
    if (m->popup) {
        fdk_widget *pop = m->popup;
        m->popup = NULL;
        m->open = false;
        m->hover_item = -1;
        /* the popup widget carries THIS state; detach it first so
         * fdk_widget_destroy -> fdk__menu_destroy does not free the
         * state we are still using */
        menu_set_state(pop, NULL);
        fdk_widget_destroy(pop);
        fdk__w_layout_root(m->w->win);
    }
    m->open = false;
}

/* the deepest open submenu chain */
static menu_state *deepest_open(menu_state *m)
{
    while (m && m->open) {
        menu_state *next = NULL;
        for (int i = 0; i < m->n_items; i++) {
            if (m->items[i].kind == MI_SUBMENU && m->items[i].submenu
                && menu_of(m->items[i].submenu)->open) {
                next = menu_of(m->items[i].submenu);
                break;
            }
        }
        if (!next)
            return m;
        m = next;
    }
    return NULL;
}

/* fire an item: separators and submenus do nothing; check items toggle */
static void menu_fire(fdk_window *win, menu_state *m, int index)
{
    if (!m || index < 0 || index >= m->n_items)
        return;
    menu_item *it = &m->items[index];
    if (it->kind == MI_SEPARATOR || it->kind == MI_SUBMENU)
        return;
    if (it->kind == MI_CHECK)
        fdk_widget_menu_item_set_checked(m->w, index, !it->checked);
    if (it->kind == MI_RADIO)
        fdk_widget_menu_item_set_checked(m->w, index, true);
    /* the menu carries the app's handlers: on_menu(item index) */
    fdk_widget *w = m->w;
    void (*cb)(fdk_widget *, int, void *) = w->handlers.on_menu;
    void *user = w->user;
    /* close the whole chain after a normal item fires */
    menu_close(m);
    if (cb)
        cb(w, index, user);
    (void)win;
}

/* Match ASCII accelerator labels independently of the current font. */
static bool accelerator(const char *label, const fdk_event *ev)
{
    if (!label || !*label) return false;
    unsigned mods = 0;
    for (;;) {
        const char *plus = strchr(label, '+');
        if (!plus || plus == label) break;
        size_t len = plus - label;
        unsigned bit = 0;
#define TOKEN(s) (len == sizeof(s)-1 && !strncasecmp(label, s, len))
        if (TOKEN("Ctrl") || TOKEN("Control")) bit = FDK_MOD_CTRL;
        if (TOKEN("Alt")) bit = FDK_MOD_ALT;
        if (TOKEN("Shift")) bit = FDK_MOD_SHIFT;
        if (TOKEN("Logo") || TOKEN("Super")) bit = FDK_MOD_LOGO;
#undef TOKEN
        if (!bit || (mods & bit)) return false;
        mods |= bit;
        label = plus + 1;
    }
    if (mods != ev->as.key.mods || !*label) return false;
    if (!label[1]) {
        unsigned cp = ev->as.key.codepoint;
        if ((mods & FDK_MOD_CTRL) && cp && cp <= 26) cp += 'a' - 1;
        return cp >= 32 && cp < 127 &&
               toupper((int)cp) == toupper((unsigned char)*label);
    }
    if (ev->as.key.sym >= FDK_KEY_F1 && ev->as.key.sym <= FDK_KEY_F12) {
        char name[8];
        snprintf(name, sizeof name, "F%u", ev->as.key.sym - FDK_KEY_F1 + 1);
        return !strcasecmp(name, label);
    }
    static const struct { const char *name; unsigned key; } names[] = {
        {"Enter", FDK_KEY_ENTER}, {"Delete", FDK_KEY_DELETE},
        {"Tab", FDK_KEY_TAB}, {"Esc", FDK_KEY_ESCAPE},
        {"Backspace", FDK_KEY_BACKSPACE}, {"Left", FDK_KEY_LEFT},
        {"Right", FDK_KEY_RIGHT}, {"Up", FDK_KEY_UP}, {"Down", FDK_KEY_DOWN}
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (names[i].key == ev->as.key.sym && !strcasecmp(names[i].name, label))
            return true;
    return false;
}

bool fdk__menu_accelerate(fdk_window *win, fdk_widget *w, const fdk_event *ev)
{
    if (!w->visible || !w->enabled) return false;
    menu_state *m = w->type == FDK_W_MENUBAR ? menu_of(w) : NULL;
    if (m) {
        for (int i = 0; i < m->n_items; i++) {
            if (accelerator(m->items[i].shortcut, ev)) {
                if (!ev->as.key.repeat) menu_fire(win, m, i);
                return true;
            }
        }
    }
    for (int i = 0; i < w->n_children; i++)
        if (fdk__menu_accelerate(win, w->children[i], ev)) return true;
    return false;
}

/* item under a y inside the popup (row walk; separators skipped) */
static int menu_item_at(menu_state *m, const fdk_theme *t, fdk_font *f,
                        int py)
{
    int y = 1;
    for (int i = 0; i < m->n_items; i++) {
        int rh = m->items[i].kind == MI_SEPARATOR ? 5 : menu_row_h(t, f);
        if (py >= y && py < y + rh)
            return i;
        y += rh;
    }
    return -1;
}

/* y of item index (top of its row) */
static int menu_item_y(menu_state *m, const fdk_theme *t, fdk_font *f,
                       int index)
{
    int y = 1;
    for (int i = 0; i < index && i < m->n_items; i++)
        y += m->items[i].kind == MI_SEPARATOR ? 5 : menu_row_h(t, f);
    return y;
}

/* ------------------------------------------------- measure/paint/dispatch --
 * Called from widget.c's empty FDK_W_MENUBAR cases. The bar itself lays
 * its titles left to right (it is a plain child in the app's layout);
 * a menu title widget carries menu_state in ->user and paints itself.
 */

/* bar: one row of titles */
void fdk__menubar_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                          int *mh);
void fdk__menubar_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                          int *mh)
{
    fdk_font *f = fdk__w_default_font(t->font_size);
    int th = f ? fdk_font_ascent(f) + fdk_font_descent(f) : 16;
    int wpx = 0;
    if (f)
        wpx = fdk_text_width(f, w->text, -1);
    *mw = wpx + t->pad * 4;
    *mh = th + t->pad;
    /* a title with children: sum them (the bar measures itself over its
     * title children when the app made the BAR the container) */
    for (int i = 0; i < w->n_children; i++) {
        int cw = 0, chh = 0;
        fdk__menubar_measure(w->children[i], t, &cw, &chh);
        wpx += cw;
        if (chh > *mh)
            *mh = chh;
    }
    if (w->n_children > 0)
        *mw = wpx;
}

/* one row (bar or open popup) */
static void menu_paint_row(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                           fdk_font *f)
{
    if (!f)
        return;
    menu_state *m = menu_of(w);
    fdk_color ink=fdk__accent_ink(t->accent);
    bool is_bar = w->parent && w->parent->type != FDK_W_MENUBAR
                  && !w->popup;
    if (is_bar) {
        /* the bar row: titles are the child widgets' text */
        fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->window_bg);
        int tx = w->x + t->pad;
        for (int i = 0; i < w->n_children; i++) {
            fdk_widget *c = w->children[i];
            menu_state *cm = menu_of(c);
            if (!cm)
                continue;
            if (c->visible == false)
                continue;
            int lw = fdk_text_width(f, c->text, -1);
            bool open = cm->open;
            if (c->hover || open)
                fdk_canvas_fill_round_rect(cv, tx - t->pad / 2, w->y + 1,
                                     lw + t->pad, w->h - 2, t->pad*.6,
                                     open ? t->accent : t->widget_bg_hover);
            fdk_canvas_draw_text(cv, f, tx,
                                 w->y + t->pad / 2 + fdk_font_ascent(f),
                                 c->text, -1, open ? ink : t->text);
            /* underline the mnemonic letter */
            char pre[64];
            int ul;
            label_plain(cm->title, pre, sizeof pre, &ul);
            if (ul >= 0) {
                int uw = fdk_text_width(f, pre, ul + 1)
                         - fdk_text_width(f, pre, ul);
                int ux = tx + fdk_text_width(f, pre, ul);
                fdk_canvas_fill_rect(cv, ux, w->y + w->h - 4,
                                     uw > 0 ? uw : 4, 1, open ? ink : t->text);
            }
            tx += lw + t->pad * 3;
        }
        return;
    }

    /* a popup panel: paint the owner menu's rows (w->user -> state) */
    if (!m || !w->popup)
        return;
    fdk_canvas_fill_rect(cv, w->x, w->y, w->w, w->h, t->widget_bg);
    fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
    int y = 1;
    int mark_x = w->x + 4;
    for (int i = 0; i < m->n_items; i++) {
        menu_item *it = &m->items[i];
        int rh = it->kind == MI_SEPARATOR ? 5 : menu_row_h(t, f);
        if (it->kind == MI_SEPARATOR) {
            fdk_canvas_fill_rect(cv, w->x + 2, w->y + y + 2, w->w - 4, 1,
                                 t->border);
            y += 5;
            continue;
        }
        bool hov = i == m->hover_item;
        if (hov)
            fdk_canvas_fill_round_rect(cv, w->x + 3, w->y + y + 1, w->w - 6, rh-2, t->pad*.6,
                                 t->accent);
        int my = w->y + y + rh / 2;
        if (it->kind == MI_CHECK) {
            if (it->checked) {
                fdk_canvas_draw_line(cv, mark_x, my, mark_x + 6, my + 6,
                                     hov ? ink : t->text);
                fdk_canvas_draw_line(cv, mark_x + 6, my + 6, mark_x + 12,
                                     my - 6, hov ? ink : t->text);
            }
        } else if (it->kind == MI_RADIO) {
            if (it->checked)
                fdk_canvas_fill_circle(cv, mark_x + 6, my, 4,
                                       hov ? ink : t->text);
            else
                fdk_canvas_draw_circle(cv, mark_x + 6, my, 4,
                                      hov ? ink : t->text);
        } else if (it->kind == MI_SUBMENU) {
            fdk_canvas_draw_line(cv, mark_x + 8, my - 4, mark_x + 12, my,
                                 hov ? ink : t->text);
            fdk_canvas_draw_line(cv, mark_x + 12, my, mark_x + 8, my + 4,
                                 hov ? ink : t->text);
        }
        char plain[W_TEXT_MAX];
        int ul;
        label_plain(it->label, plain, sizeof plain, &ul);
        fdk_color fg = hov ? ink : t->text;
        int basey = w->y + y + (rh + fdk_font_ascent(f)
                                - fdk_font_descent(f)) / 2;
        fdk_canvas_draw_text(cv, f, w->x + 22 + t->pad, basey,
                             plain, -1, fg);
        if (ul >= 0) {
            int uw = fdk_text_width(f, plain, ul + 1)
                     - fdk_text_width(f, plain, ul);
            int ux = w->x + 22 + t->pad + fdk_text_width(f, plain, ul);
            fdk_canvas_fill_rect(cv, ux, w->y + y + rh - 5,
                                 uw > 0 ? uw : 4, 1, fg);
        }
        if (it->shortcut) {
            int sw = fdk_text_width(f, it->shortcut, -1);
            fdk_canvas_draw_text(cv, f, w->x + w->w - sw - t->pad - 8,
                                 basey, it->shortcut, -1,
                                 hov ? ink : t->text_dim);
        }
        y += rh;
    }
}

/* paint hook: bar rows and open popup panels call here */
void fdk__menubar_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                        fdk_font *f);
void fdk__menubar_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                        fdk_font *f)
{
    menu_paint_row(cv, w, t, f);
}

/* which title of the bar is under x (bar coords) */
static int bar_title_at(fdk_widget *bar, const fdk_theme *t, fdk_font *f,
                        int px)
{
    int tx = bar->x + t->pad;
    for (int i = 0; i < bar->n_children; i++) {
        fdk_widget *c = bar->children[i];
        int lw = fdk_text_width(f, c->text, -1);
        if (px >= tx - t->pad / 2 && px < tx + lw + t->pad)
            return i;
        tx += lw + t->pad * 3;
    }
    return -1;
}

static int bar_title_x(fdk_widget *bar, const fdk_theme *t, fdk_font *f,
                       int index)
{
    int tx = bar->x + t->pad;
    for (int i = 0; i < index && i < bar->n_children; i++)
        tx += fdk_text_width(f, bar->children[i]->text, -1) + t->pad * 3;
    return tx;
}

/* open the i-th title's menu below it (and close others) */
static void bar_open(fdk_window *win, fdk_widget *bar, int i,
                     const fdk_theme *t, fdk_font *f)
{
    for (int c = 0; c < bar->n_children; c++)
        menu_close(menu_of(bar->children[c]));
    if (i < 0 || i >= bar->n_children)
        return;
    fdk_widget *menu = bar->children[i];
    menu_state *m = menu_of(menu);
    if (!m || !m->n_items)
        return;
    int tx = bar_title_x(bar, t, f, i);
    int ty = bar->y + bar->h;
    /* keep the popup inside the window horizontally */
    fdk_canvas *cv = fdk_window_canvas(win);
    int pw = menu_popup_w(m, t, f);
    if (tx + pw > cv->w)
        tx = cv->w - pw - 1;
    if (tx < 0)
        tx = 0;
    menu_open_at(win, m, tx, ty);
    fdk__w_mark_dirty(bar);
}

/* dispatch: the bar gets clicks/hover; open menus get motion/hover;
 * keys move through the open chain. Returns true when consumed. */
bool fdk__menubar_dispatch(fdk_window *win, fdk_widget *bar,
                           const fdk_event *ev);
bool fdk__menubar_dispatch(fdk_window *win, fdk_widget *bar,
                           const fdk_event *ev)
{
    widget_win *ws = fdk__w_wstate(win);
    if (!ws)
        return false;
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    if (!f)
        return false;

    if (ev->type == FDK_EVENT_POINTER_MOTION) {
        int x = ev->as.motion.x, y = ev->as.motion.y;
        /* inside an open popup: hover the item (submenus open on hover) */
        for (int c = 0; c < bar->n_children; c++) {
            menu_state *m = menu_of(bar->children[c]);
            if (!m || !m->open || !m->popup)
                continue;
            fdk_widget *pop = m->popup;
            if (x >= pop->x && x < pop->x + pop->w && y >= pop->y
                && y < pop->y + pop->h) {
                int idx = menu_item_at(m, &t, f, y - pop->y);
                if (idx != m->hover_item) {
                    m->hover_item = idx;
                    fdk__w_mark_dirty(pop);
                }
                /* submenu opens on hover after a delay: open now */
                if (idx >= 0 && m->items[idx].kind == MI_SUBMENU
                    && m->items[idx].submenu) {
                    menu_state *sm = menu_of(m->items[idx].submenu);
                    if (!sm->open)
                        menu_open_at(win, sm, pop->x + pop->w - 3,
                                     pop->y + menu_item_y(m, &t, f, idx));
                } else if (idx < 0 || m->items[idx].kind != MI_SUBMENU) {
                    /* leaving a submenu row closes that submenu */
                    for (int k = 0; k < m->n_items; k++) {
                        if (m->items[k].kind == MI_SUBMENU
                            && m->items[k].submenu)
                            menu_close(menu_of(m->items[k].submenu));
                    }
                }
                return true;
            }
        }
        /* bar row hover */
        if (x >= bar->x && x < bar->x + bar->w && y >= bar->y
            && y < bar->y + bar->h) {
            int idx = bar_title_at(bar, &t, f, x);
            for (int c = 0; c < bar->n_children; c++)
                bar->children[c]->hover = (c == idx);
            /* a click-drag over titles switches menus (open already) */
            bool any_open = false;
            for (int c = 0; c < bar->n_children; c++)
                if (menu_of(bar->children[c])->open)
                    any_open = true;
            if (any_open && idx >= 0) {
                /* switch only when a DIFFERENT menu is open */
                int open_idx = -1;
                for (int c = 0; c < bar->n_children; c++)
                    if (menu_of(bar->children[c])->open)
                        open_idx = c;
                if (open_idx >= 0 && open_idx != idx)
                    bar_open(win, bar, idx, &t, f);
            }
            fdk__w_mark_dirty(bar);
            return true;
        }
        return false;
    }

    if (ev->type == FDK_EVENT_POINTER_BUTTON) {
        int x = ev->as.button.x, y = ev->as.button.y;
        bool down = ev->as.button.down;

        /* a click inside an open popup runs the item */
        for (int c = 0; c < bar->n_children; c++) {
            menu_state *m = menu_of(bar->children[c]);
            if (!m || !m->open || !m->popup)
                continue;
            fdk_widget *pop = m->popup;
            if (x >= pop->x && x < pop->x + pop->w && y >= pop->y
                && y < pop->y + pop->h) {
                if (down)
                    return true;
                int idx = menu_item_at(m, &t, f, y - pop->y);
                if (idx >= 0 && m->items[idx].kind == MI_SEPARATOR)
                    return true;
                if (idx >= 0 && m->items[idx].kind == MI_SUBMENU)
                    return true; /* hover opens it */
                menu_fire(win, m, idx);
                return true;
            }
        }
        /* bar title press: toggle the menu */
        if (x >= bar->x && x < bar->x + bar->w && y >= bar->y
            && y < bar->y + bar->h) {
            int idx = bar_title_at(bar, &t, f, x);
            if (idx < 0)
                return false;
            menu_state *m = menu_of(bar->children[idx]);
            if (!down) {
                /* release over the title: leave open for drag-through */
                return true;
            }
            if (!m)
                return false; /* a state-less child owns no menu */
            if (m->open) {
                menu_close(m);
                fdk__w_mark_dirty(bar);
            } else {
                bar_open(win, bar, idx, &t, f);
            }
            return true;
        }
        return false;
    }

    if (ev->type == FDK_EVENT_KEY) {
        if (!ev->as.key.down)
            return false;
        fdk_key sym = ev->as.key.sym;
        uint32_t mods = ev->as.key.mods;
        uint32_t cp = ev->as.key.codepoint;

        /* Alt+mnemonic: open that menu (or fire when it is a top-level
         * menu item? No: Alt+letter opens the MENU titled with it) */
        if (mods & FDK_MOD_ALT) {
            uint32_t up = cp >= 'a' && cp <= 'z' ? cp - 'a' + 'A' : cp;
            for (int c = 0; c < bar->n_children; c++) {
                menu_state *m = menu_of(bar->children[c]);
                if (m->mnemonic && (uint32_t)m->mnemonic == up) {
                    if (m->open)
                        menu_close(m);
                    else
                        bar_open(win, bar, c, &t, f);
                    return true;
                }
            }
            return false;
        }

        /* keyboard walk through the open chain */
        menu_state *top = NULL;
        for (int c = 0; c < bar->n_children; c++)
            if (menu_of(bar->children[c])->open)
                top = menu_of(bar->children[c]);
        if (!top)
            return false;
        menu_state *m = deepest_open(top);
        if (!m->popup)
            return false;
        fdk_widget *pop = m->popup;

        int dir = 0;
        if (sym == FDK_KEY_DOWN)
            dir = 1;
        else if (sym == FDK_KEY_UP)
            dir = -1;
        if (dir) {
            if (getenv("FDK_MENU_DEBUG"))
                fprintf(stderr, "key walk m=%p hover=%d dir=%d\n",
                        (void *)m, m->hover_item, dir);
            int i=m->hover_item;
            int visited=0;
            do {
                if (visited++>=m->n_items) return true;
                i+=dir;
                if (i<0 || i>=m->n_items) i=dir>0 ? 0 : m->n_items-1;
            } while (m->items[i].kind==MI_SEPARATOR);
            m->hover_item = i;
            /* submenu on the hovered row opens when walked onto it */
            if (m->items[i].kind == MI_SUBMENU && m->items[i].submenu) {
                menu_state *sm = menu_of(m->items[i].submenu);
                if (!sm->open)
                    menu_open_at(win, sm, pop->x + pop->w - 3,
                                 pop->y + menu_item_y(m, &t, f, i));
            }
            fdk__w_mark_dirty(pop);
            return true;
        }
        if (sym == FDK_KEY_ENTER && m->hover_item >= 0) {
            menu_fire(win, m, m->hover_item);
            return true;
        }
        if (sym == FDK_KEY_ESCAPE) {
            menu_close(top);
            fdk__w_mark_dirty(bar);
            return true;
        }
        if (sym == FDK_KEY_LEFT || sym == FDK_KEY_RIGHT) {
            /* left/right: walk the top-level menus (closes submenus) */
            int cur = -1;
            for (int c = 0; c < bar->n_children; c++)
                if (menu_of(bar->children[c])->open)
                    cur = c;
            int next = cur;
            if (sym == FDK_KEY_RIGHT)
                next = cur + 1 >= bar->n_children ? 0 : cur + 1;
            else
                next = cur - 1 < 0 ? bar->n_children - 1 : cur - 1;
            if (cur >= 0)
                menu_close(menu_of(bar->children[cur]));
            bar_open(win, bar, next, &t, f);
            return true;
        }
        /* a plain letter: jump to the item with that mnemonic */
        if (cp >= 0x20) {
            uint32_t up = cp >= 'a' && cp <= 'z' ? cp - 'a' + 'A' : cp;
            for (int i = 0; i < m->n_items; i++) {
                if (m->items[i].kind == MI_SEPARATOR
                    || m->items[i].kind == MI_SUBMENU)
                    continue;
                char plain[W_TEXT_MAX];
                int ul;
                uint32_t mn = label_plain(m->items[i].label, plain,
                                          sizeof plain, &ul);
                if (mn && mn == up) {
                    menu_fire(win, m, i);
                    return true;
                }
            }
        }
        return false;
    }
    return false;
}

/* is any menu of this bar open? (widget.c uses this to keep popups
 * from being closed by its own close_popups pass) */
bool fdk__menubar_any_open(fdk_widget *bar);
bool fdk__menubar_any_open(fdk_widget *bar)
{
    for (int i = 0; i < bar->n_children; i++) {
        /* a raw fdk_widget_add(bar, FDK_W_MENUBAR) child has no
         * menu state: skip it instead of dereferencing NULL */
        menu_state *m = menu_of(bar->children[i]);
        if (m && m->open)
            return true;
    }
    return false;
}

/* ------------------------------------------------------------ context menu
 * Public helper: pop up an existing menu widget at the pointer.
 * The menu must be a FDK_W_MENUBAR with items; it is shown detached
 * (its bar may be NULL — a context menu is a standalone menu widget
 * parented to the root for painting). We create an invisible carrier
 * if needed: the simplest honest approach — a menu widget created via
 * fdk_widget_menu_add needs a bar; for a context menu the app builds
 * one bar-less: we allow a MENUBAR child of the ROOT to carry state.
 */
fdk_widget *fdk_menu_context(fdk_window *win, int x, int y,
                              fdk_widget *menu);
fdk_widget *fdk_menu_context(fdk_window *win, int x, int y,
                              fdk_widget *menu)
{
    if (!win || !menu)
        return NULL;
    menu_state *m = menu_of(menu);
    if (!m || !m->n_items) {
        fdk__set_error("context menu: no items");
        return NULL;
    }
    widget_win *ws = fdk__w_wstate(win);
    if (!ws)
        return NULL;
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    if (!f)
        return NULL;
    menu_close(m);
    /* clamp inside the window */
    fdk_canvas *cv = fdk_window_canvas(win);
    int pw = menu_popup_w(m, &t, f);
    int ph = menu_popup_h(m, &t, f);
    if (x + pw > cv->w)
        x = cv->w - pw - 1;
    if (y + ph > cv->h)
        y = cv->h - ph - 1;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    menu_open_at(win, m, x, y);
    m->hover_item = -1;
    return m->popup;
}

/* the popup showing a menu's items (NULL when the menu is closed) */
fdk_widget *fdk_widget_menu_popup(fdk_widget *menu)
{
    menu_state *m = menu_of(menu);
    return m ? m->popup : NULL;
}

/* close a menu's popup (internal: the menu and split buttons) */
void fdk__menu_close(fdk_widget *menu)
{
    menu_close(menu_of(menu));
}

/* create a standalone context menu widget (parented on the root so it
 * can paint); items are added with fdk_widget_menu_item and friends */
fdk_widget *fdk_menu_create(fdk_window *win)
{
    if (!win)
        return NULL;
    widget_win *ws = fdk__w_wstate(win);
    if (!ws)
        return NULL;
    /* an invisible one-cell bar at the top of the root hosts the menu */
    fdk_widget *menu = fdk_widget_add(ws->root, FDK_W_MENUBAR);
    if (!menu)
        return NULL;
    menu_state *m = menu_state_new(menu, "");
    if (!m) {
        fdk__set_error("menu: out of memory");
        /* the widget would stay parented on the root, empty */
        fdk_widget_destroy(menu);
        return NULL;
    }
    menu_set_state(menu, m);
    menu->visible = false; /* the title row never paints */
    fdk__w_layout_root(win);
    return menu;
}

/* dispatch for a standalone context menu (widget.c calls it when the
 * event lands in a MENUBAR that has no bar parent) */
bool fdk__menu_dispatch(fdk_window *win, fdk_widget *menu,
                        const fdk_event *ev);
bool fdk__menu_dispatch(fdk_window *win, fdk_widget *menu,
                        const fdk_event *ev)
{
    widget_win *ws = fdk__w_wstate(win);
    if (!ws)
        return false;
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    if (!f)
        return false;
    menu_state *m = menu_of(menu);
    if (!m || !m->open || !m->popup)
        return false;
    fdk_widget *pop = m->popup;

    if (ev->type == FDK_EVENT_POINTER_MOTION) {
        int x = ev->as.motion.x, y = ev->as.motion.y;
        if (x < pop->x || x >= pop->x + pop->w || y < pop->y
            || y >= pop->y + pop->h)
            return false;
        int idx = menu_item_at(m, &t, f, y - pop->y);
        if (idx != m->hover_item) {
            m->hover_item = idx;
            fdk__w_mark_dirty(pop);
        }
        if (idx >= 0 && m->items[idx].kind == MI_SUBMENU
            && m->items[idx].submenu) {
            menu_state *sm = menu_of(m->items[idx].submenu);
            if (!sm->open)
                menu_open_at(win, sm, pop->x + pop->w - 3,
                             pop->y + menu_item_y(m, &t, f, idx));
        }
        return true;
    }
    if (ev->type == FDK_EVENT_POINTER_BUTTON) {
        int x = ev->as.button.x, y = ev->as.button.y;
        if (x < pop->x || x >= pop->x + pop->w || y < pop->y
            || y >= pop->y + pop->h) {
            if (ev->as.button.down) menu_close(m);
            return true;
        }
        if (!ev->as.button.down) {
            int idx = menu_item_at(m, &t, f, y - pop->y);
            if (idx >= 0 && m->items[idx].kind != MI_SEPARATOR
                && m->items[idx].kind != MI_SUBMENU) {
                menu_fire(win, m, idx);
                return true;
            }
        }
        return true;
    }
    if (ev->type == FDK_EVENT_KEY && ev->as.key.down) {
        fdk_key sym = ev->as.key.sym;
        if (sym == FDK_KEY_ESCAPE) {
            menu_close(m);
            return true;
        }
        if (sym == FDK_KEY_DOWN || sym == FDK_KEY_UP) {
            int dir = sym == FDK_KEY_DOWN ? 1 : -1;
            int i = m->hover_item + dir;
            for (;;) {
                if (i < 0 || i >= m->n_items)
                    i = dir > 0 ? 0 : m->n_items - 1;
                if (m->items[i].kind != MI_SEPARATOR)
                    break;
                i += dir;
            }
            m->hover_item = i;
            fdk__w_mark_dirty(pop);
            return true;
        }
        if (sym == FDK_KEY_ENTER && m->hover_item >= 0) {
            menu_fire(win, m, m->hover_item);
            return true;
        }
    }
    return false;
}

/* destroy hook: free the state and drop it from the registry */
void fdk__menu_destroy(fdk_widget *w);
void fdk__menu_destroy(fdk_widget *w)
{
    menu_state *m = menu_of(w);
    if (!m)
        return;
    /* Popups borrow the owner state and can be unlinked first. */
    if (m->popup == w) {
        m->popup = NULL;
        m->open = false;
        return;
    }
    for (int i = 0; i < m->n_items; i++) {
        menu_state *child = menu_of(m->items[i].submenu);
        if (child)
            child->parent_menu = NULL;
    }
    /* detach from the parent menu's item first */
    if (m->parent_menu) {
        for (int i = 0; i < m->parent_menu->n_items; i++) {
            if (m->parent_menu->items[i].submenu == w)
                m->parent_menu->items[i].submenu = NULL;
        }
        m->parent_menu = NULL;
    }
    for (int i = 0; i < g_n_menus; i++) {
        if (g_menus[i] == m) {
            memmove(&g_menus[i], &g_menus[i + 1],
                    (size_t)(g_n_menus - 1 - i) * sizeof m);
            g_n_menus--;
            break;
        }
    }
    w->pages = NULL;
    menu_state_free(m);
}

bool fdk__menu_is_menu(fdk_widget *w);
bool fdk__menu_is_menu(fdk_widget *w)
{
    return w && w->type == FDK_W_MENUBAR && menu_of(w) != NULL;
}
