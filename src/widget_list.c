/*
 * widget_list.c — B2: the list's item management, keyboard navigation,
 * selection API, multi-select and the built-in scrollbars (vertical
 * for list and textview, horizontal for wide lists). The base list
 * painting/scrolling stays in widget.c; this file adds the public
 * surface and hooks into the shared dispatch paths.
 */
#include "widget_internal.h"

#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------- item API --- */

int fdk_widget_list_clear(fdk_widget *w)
{
    if (!w || w->type != FDK_W_LIST)
        return -1;
    for (int i = 0; i < w->n_items; i++)
        free(w->items[i]);
    w->n_items = 0;
    w->selected = -1;
    w->scroll = 0;
    if (w->sel_set) {
        w->n_sel = 0; /* the set array itself stays for reuse */
    }
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
    return 0;
}

int fdk_widget_list_remove(fdk_widget *w, int index)
{
    if (!w || w->type != FDK_W_LIST)
        return -1;
    if (index < 0 || index >= w->n_items)
        return -1;
    free(w->items[index]);
    memmove(&w->items[index], &w->items[index + 1],
            (size_t)(w->n_items - 1 - index) * sizeof(char *));
    w->n_items--;
    /* keep the selection on the same index when possible */
    if (w->selected == index)
        w->selected = index < w->n_items ? index : w->n_items - 1;
    else if (w->selected > index)
        w->selected--;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
    return 0;
}

int fdk_widget_list_insert(fdk_widget *w, int index, const char *utf8)
{
    if (!w || w->type != FDK_W_LIST || !utf8)
        return -1;
    if (index < 0 || index > w->n_items)
        return -1;
    if (w->n_items == w->cap_items) {
        int cap = w->cap_items ? w->cap_items * 2 : 16;
        char **items = realloc(w->items, (size_t)cap * sizeof(char *));
        if (!items)
            return -1;
        w->items = items;
        w->cap_items = cap;
    }
    memmove(&w->items[index + 1], &w->items[index],
            (size_t)(w->n_items - index) * sizeof(char *));
    w->items[index] = strdup(utf8);
    if (!w->items[index])
        return -1;
    w->n_items++;
    if (w->selected >= index)
        w->selected++;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
    return 0;
}

int fdk_widget_list_set_item(fdk_widget *w, int index, const char *utf8)
{
    if (!w || w->type != FDK_W_LIST || !utf8)
        return -1;
    if (index < 0 || index >= w->n_items)
        return -1;
    char *copy = strdup(utf8);
    if (!copy)
        return -1;
    free(w->items[index]);
    w->items[index] = copy;
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
    return 0;
}

/* ---------------------------------------------------- selection API --- */

void fdk_widget_set_selected(fdk_widget *w, int index)
{
    if (!w || w->type != FDK_W_LIST)
        return;
    if (index >= w->n_items)
        index = w->n_items - 1;
    w->selected = index;
    /* multi-select single call: the set becomes just this row */
    if (w->multiselect) {
        w->n_sel = 0;
        if (index >= 0 && w->sel_set)
            w->sel_set[w->n_sel++] = index;
    }
    fdk_widget_list_ensure_visible(w, index);
}

void fdk_widget_list_ensure_visible(fdk_widget *w, int index)
{
    if (!w || w->type != FDK_W_LIST || index < 0 || index >= w->n_items)
        return;
    /* row geometry shared with widget.c: row_h = line height + 2*pad */
    widget_win *ws = fdk__w_wstate(w->win);
    if (!ws)
        return;
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    if (!f)
        return;
    /* the exact row height widget.c paints: line height + 2*pad */
    int row_h = fdk_font_ascent(f) + fdk_font_descent(f) + 2 * t.pad;
    int row_y = index * row_h;
    if (row_y < w->scroll)
        w->scroll = row_y;
    else if (row_y + row_h > w->scroll + w->h)
        w->scroll = row_y + row_h - w->h;
    if (w->scroll < 0)
        w->scroll = 0;
    int max = fdk_widget_scroll_max(w);
    if (w->scroll > max)
        w->scroll = max;
    fdk__w_mark_dirty(w);
}

void fdk_widget_set_multiselect(fdk_widget *w, bool multi)
{
    if (!w || w->type != FDK_W_LIST)
        return;
    if (multi && !w->sel_set) {
        w->sel_set = malloc(8 * sizeof(int));
        w->cap_sel = 8;
        w->n_sel = 0;
    }
    w->multiselect = multi;
    if (multi && w->selected >= 0 && w->sel_set) {
        w->n_sel = 1;
        w->sel_set[0] = w->selected;
    }
}

int fdk_widget_selected_count(const fdk_widget *w)
{
    if (!w || w->type != FDK_W_LIST)
        return 0;
    if (w->multiselect)
        return w->n_sel;
    return w->selected >= 0 ? 1 : 0;
}

int fdk_widget_selected_at(const fdk_widget *w, int occurrence)
{
    if (!w || w->type != FDK_W_LIST || !w->multiselect)
        return -1;
    if (occurrence < 0 || occurrence >= w->n_sel)
        return -1;
    return w->sel_set[occurrence];
}

/* ---------------------------------------------------- keyboard nav ---- */

/* the focused list's keys: arrows/Page/Home/End move the selection,
 * Enter activates. Called from widget.c's KEY path. */
bool fdk__list_key(fdk_widget *w, const fdk_event *ev);
bool fdk__list_key(fdk_widget *w, const fdk_event *ev)
{
    if (ev->type != FDK_EVENT_KEY || !ev->as.key.down)
        return false;
    if (ev->as.key.mods & FDK_MOD_CTRL)
        return false; /* the app's shortcuts stay the app's */
    fdk_key sym = ev->as.key.sym;
    int n = w->n_items;
    if (!n)
        return false;
    int cur = w->selected >= 0 ? w->selected : 0;
    int page = w->h > 0 ? w->h / 28 : 5;
    if (page < 1)
        page = 1;
    switch (sym) {
    case FDK_KEY_DOWN:
        cur = cur + 1 < n ? cur + 1 : n - 1;
        break;
    case FDK_KEY_UP:
        cur = cur > 0 ? cur - 1 : 0;
        break;
    case FDK_KEY_PAGE_DOWN:
        cur = cur + page < n ? cur + page : n - 1;
        break;
    case FDK_KEY_PAGE_UP:
        cur = cur - page > 0 ? cur - page : 0;
        break;
    case FDK_KEY_HOME:
        cur = 0;
        break;
    case FDK_KEY_END:
        cur = n - 1;
        break;
    case FDK_KEY_ENTER:
        if (w->handlers.on_activate)
            w->handlers.on_activate(w, w->user);
        return true;
    default:
        return false;
    }
    fdk_widget_set_selected(w, cur);
    if (w->handlers.on_change)
        w->handlers.on_change(w, w->user);
    return true;
}

/* click/double-click handling for the list (called from widget.c's
 * release path): single click selects (multi: toggle or range),
 * double click activates. */
void fdk__list_activate_or_multi(fdk_widget *w, int row, int click_count,
                                  uint32_t mods);
void fdk__list_activate_or_multi(fdk_widget *w, int row, int click_count,
                                  uint32_t mods)
{
    if (row < 0)
        return;
    if (w->multiselect && (mods & (FDK_MOD_CTRL | FDK_MOD_SHIFT))) {
        if (!w->sel_set) {
            w->sel_set = malloc(8 * sizeof(int));
            w->cap_sel = 8;
        }
        if (!w->sel_set)
            return;
        if (mods & FDK_MOD_SHIFT && w->selected >= 0) {
            /* range from the last single selection to this row */
            int from = w->selected < row ? w->selected : row;
            int to = w->selected < row ? row : w->selected;
            w->n_sel = 0;
            for (int i = from; i <= to && i < w->n_items; i++) {
                if (w->n_sel == w->cap_sel) {
                    int grown = w->cap_sel ? w->cap_sel * 2 : 8;
                    int *set = realloc(w->sel_set,
                                      (size_t)grown * sizeof(int));
                    if (!set)
                        return; /* old set intact, cap unchanged */
                    w->sel_set = set;
                    w->cap_sel = grown;
                }
                w->sel_set[w->n_sel++] = i;
            }
        } else {
            /* Ctrl: toggle this row in the set */
            int found = -1;
            for (int i = 0; i < w->n_sel; i++)
                if (w->sel_set[i] == row)
                    found = i;
            if (found >= 0) {
                memmove(&w->sel_set[found], &w->sel_set[found + 1],
                        (size_t)(w->n_sel - 1 - found) * sizeof(int));
                w->n_sel--;
            } else {
                if (w->n_sel == w->cap_sel) {
                    int grown = w->cap_sel ? w->cap_sel * 2 : 8;
                    int *set = realloc(w->sel_set,
                                      (size_t)grown * sizeof(int));
                    if (!set)
                        return; /* old set intact, cap unchanged */
                    w->sel_set = set;
                    w->cap_sel = grown;
                }
                if (w->n_sel < w->cap_sel)
                    w->sel_set[w->n_sel++] = row;
            }
        }
        w->selected = row;
        fdk__w_mark_dirty(w);
        return;
    }
    /* plain click: single selection; double click also activates */
    if (w->selected != row) {
        w->selected = row;
        if (w->multiselect && w->sel_set) {
            w->n_sel = 1;
            w->sel_set[0] = row;
        }
        fdk__w_mark_dirty(w);
    }
    if (click_count >= 2 && w->handlers.on_activate)
        w->handlers.on_activate(w, w->user);
}

/* ------------------------------------------------- built-in scrollbars -- */

/* attach (or remove) the auto scrollbar on the right edge; it syncs
 * with the widget's scroll through the normal scrollbar on_change. */
static void scroll_changed(fdk_widget *bar, void *user)
{
    fdk_widget *view = user;
    fdk_widget_set_scroll(view, (int)(fdk_widget_scroll_max(view) * bar->value + 0.5));
}

void fdk_widget_set_built_in_scrollbar(fdk_widget *w, bool on)
{
    if (!w || (w->type != FDK_W_LIST && w->type != FDK_W_TEXTVIEW &&
               w->type != FDK_W_TEXTEDIT))
        return;
    if (on == w->builtin_sb)
        return;
    w->builtin_sb = on;
    if (on) {
        /* the scrollbar is an ABSOLUTE child over the right edge; its
         * layout updates in the paint pass below */
        fdk_widget *sb = fdk_widget_add(w, FDK_W_SCROLLBAR);
        if (!sb)
            return;
        fdk_widget_set_pos(sb, 0, 0);
        sb->abs = true;
        w->sb = sb;
        fdk_widget_set_handlers(sb, &(fdk_widget_handlers){.on_change = scroll_changed}, w);
        fdk__w_layout_root(w->win);
    } else if (w->sb) {
        fdk_widget_destroy(w->sb);
        w->sb = NULL;
        fdk__w_layout_root(w->win);
    }
}

void fdk_widget_set_built_in_hscrollbar(fdk_widget *w, bool on)
{
    if (!w || w->type != FDK_W_LIST)
        return;
    if (on == w->builtin_hsb)
        return;
    w->builtin_hsb = on;
    if (on) {
        fdk_widget *hs = fdk_widget_add(w, FDK_W_SCROLLBAR);
        if (!hs)
            return;
        fdk_widget_set_pos(hs, 0, 0);
        hs->abs = true;
        hs->dir = FDK_DIR_H;
        w->hsb = hs;
        fdk__w_layout_root(w->win);
    } else if (w->hsb) {
        fdk_widget_destroy(w->hsb);
        w->hsb = NULL;
        fdk__w_layout_root(w->win);
    }
}

/* sync the attached scrollbars' geometry after a paint (content_h is
 * fresh); called from widget.c's list/textview paint cases. */
void fdk__list_sync_scrollbars(fdk_widget *w);
void fdk__list_sync_scrollbars(fdk_widget *w)
{
    int max = fdk_widget_scroll_max(w);
    if (w->sb) {
        /* geometry: right edge, full height minus the h-scrollbar */
        int hs_h = w->hsb ? 14 : 0;
        w->sb->x = w->x + w->w - 14;
        w->sb->y = w->y;
        w->sb->w = 14;
        w->sb->h = w->h - hs_h > 8 ? w->h - hs_h : 8;
        w->sb->fixed_w = 0;
        w->sb->fixed_h = 0;
        w->sb->thumb = w->h > 0 && w->content_h > 0
                           ? (double)w->h / (double)w->content_h
                           : 1.0;
        if (w->sb->thumb > 1.0)
            w->sb->thumb = 1.0;
        w->sb->value = max > 0
                           ? (double)w->scroll / (double)max
                           : 0.0;
    }
    if (w->hsb) {
        w->hsb->x = w->x;
        w->hsb->y = w->y + w->h - 14;
        w->hsb->w = w->w - (w->sb ? 14 : 0);
        w->hsb->h = 14;
        w->hsb->fixed_w = 0;
        w->hsb->fixed_h = 0;
    }
}

int fdk_widget_list_count(const fdk_widget *w)
{
    return (w && (w->type == FDK_W_LIST || w->type == FDK_W_TREE
                  || w->type == FDK_W_TABLE))
               ? w->n_items
               : 0;
}

const char *fdk_widget_list_item(const fdk_widget *w, int index)
{
    if (!w || w->type != FDK_W_LIST || index < 0 || index >= w->n_items)
        return NULL;
    return w->items[index];
}
