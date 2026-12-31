/*
 * widget_data.c — C: the tree view, the table and the calendar. One
 * file: the three data widgets share row geometry and selection
 * patterns. All are themed, keyboard-navigable and in the a11y tree
 * through widget.c's generic walk.
 */
#include "widget_internal.h"

void fdk__list_sync_scrollbars(fdk_widget *w);

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- tree ---- */

static int data_row_height_of(fdk_widget *w);

/* rebuild the visible-row map: a depth walk skipping closed subtrees */
static void tree_remap(fdk_widget *w)
{
    w->tree_vis = 0;
    int n = w->n_items;
    for (int i = 0; i < n; i++) {
        /* is row i visible? walk its ancestor chain */
        int p = w->tree_parent ? w->tree_parent[i] : -1;
        bool vis = true;
        while (p >= 0) {
            if (!w->tree_open || !w->tree_open[p]) {
                vis = false;
                break;
            }
            p = w->tree_parent[p];
        }
        if (!vis)
            continue;
        w->tree_map[w->tree_vis++] = i;
    }
    w->content_h = w->tree_vis * data_row_height_of(w) + 2;
}

/* row height needs the theme+font: use the cached content path */
static int data_row_height_of(fdk_widget *w)
{
    widget_win *ws = fdk__w_wstate(w->win);
    if (!ws)
        return 24;
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    if (!f)
        return 24;
    return fdk_font_ascent(f) + fdk_font_descent(f) + 2 * t.pad;
}

int fdk_widget_tree_row_add(fdk_widget *w, int parent, const char *text)
{
    if (!w || w->type != FDK_W_TREE || !text)
        return -1;
    if (parent < -1 || parent >= w->n_items) return -1;
    if (w->n_items == w->cap_items) {
        size_t cap = w->cap_items ? 2u * (size_t)w->cap_items : 16;
        int *par = realloc(w->tree_parent, sizeof *par * cap);
        if (!par) return -1;
        w->tree_parent = par;
        bool *op = realloc(w->tree_open, sizeof *op * cap);
        if (!op) return -1;
        w->tree_open = op;
        int *map = realloc(w->tree_map, sizeof *map * cap);
        if (!map) return -1;
        w->tree_map = map;
    }
    int idx = fdk__append_item(w, text);
    if (idx < 0) return -1;
    w->tree_parent[idx] = parent;
    w->tree_open[idx] = true; /* subtrees open by default */
    tree_remap(w);
    return idx;
}

const char *fdk_widget_tree_row_text(fdk_widget *w, int row)
{
    if (!w || w->type != FDK_W_TREE || row < 0 || row >= w->n_items)
        return NULL;
    return w->items[row];
}

bool fdk_widget_tree_row_expanded(fdk_widget *w, int row)
{
    if (!w || w->type != FDK_W_TREE || row < 0 || row >= w->n_items
        || !w->tree_open)
        return false;
    return w->tree_open[row];
}

void fdk_widget_tree_set_expanded(fdk_widget *w, int row, bool open)
{
    if (!w || w->type != FDK_W_TREE || row < 0 || row >= w->n_items
        || !w->tree_open)
        return;
    w->tree_open[row] = open;
    tree_remap(w);
    fdk__w_mark_dirty(w);
    fdk__w_layout_root(w->win);
}

/* does row have children? */
static bool tree_has_children(fdk_widget *w, int row)
{
    for (int i = 0; i < w->n_items; i++)
        if (w->tree_parent[i] == row)
            return true;
    return false;
}

/* visible row -> flat row for the selection (selected indexes the
 * VISIBLE rows like the paint does) */
static int tree_vis_to_flat(fdk_widget *w, int vis)
{
    if (vis < 0 || vis >= w->tree_vis || !w->tree_map)
        return -1;
    return w->tree_map[vis];
}

/* ------------------------------------------------------------ table ---- */

int fdk_widget_table_add_column(fdk_widget *w, const char *title)
{
    if (!w || w->type != FDK_W_TABLE || !title)
        return -1;
    if (w->n_cols == w->cap_cols) {
        int cap = w->cap_cols ? w->cap_cols * 2 : 4;
        char **c = realloc(w->cols, sizeof(char *) * (size_t)cap);
        if (!c) return -1;
        w->cols = c;
        int *cw = realloc(w->col_w, sizeof(int) * (size_t)cap);
        if (!cw) return -1;
        w->col_w = cw;
        w->cap_cols = cap;
    }
    char *copy = strdup(title);
    if (!copy)
        return -1;
    /* Existing rows must include the new cell, including at teardown. */
    for (int i = 0; i < w->n_rows; i++) {
        char **row = realloc(w->cells[i], (size_t)(w->n_cols + 1) * sizeof(*row));
        if (!row) {
            free(copy);
            return -1;
        }
        row[w->n_cols] = NULL;
        w->cells[i] = row;
    }
    w->cols[w->n_cols] = copy;
    w->col_w[w->n_cols] = 90; /* default column width */
    return w->n_cols++;
}

int fdk_widget_table_add_row(fdk_widget *w, ...)
{
    if (!w || w->type != FDK_W_TABLE || w->n_cols == 0)
        return -1;
    if (w->n_rows == w->cap_rows) {
        int cap = w->cap_rows ? w->cap_rows * 2 : 8;
        char ***r = realloc(w->cells, sizeof(char **) * (size_t)cap);
        if (!r) return -1;
        w->cells = r;
        int *ro = realloc(w->row_order, sizeof(int) * (size_t)cap);
        if (!ro) return -1;
        w->row_order = ro;
        w->cap_rows = cap;
    }
    char **row = calloc((size_t)w->n_cols, sizeof(char *));
    if (!row)
        return -1;
    va_list ap;
    va_start(ap, w);
    for (int c = 0; c < w->n_cols; c++) {
        const char *cell = va_arg(ap, const char *);
        row[c] = cell ? strdup(cell) : NULL;
    }
    va_end(ap);
    w->cells[w->n_rows] = row;
    w->row_order[w->n_rows] = w->n_rows; /* identity until sorted */
    w->n_rows++;
    fdk__w_mark_dirty(w);
    return w->n_rows - 1;
}

const char *fdk_widget_table_cell(fdk_widget *w, int row, int col)
{
    if (!w || w->type != FDK_W_TABLE || row < 0 || row >= w->n_rows
        || col < 0 || col >= w->n_cols)
        return NULL;
    int r = w->row_order[row];
    return w->cells[r] ? w->cells[r][col] : NULL;
}

void fdk_widget_table_get_sort(fdk_widget *w, int *column, bool *desc)
{
    if (column)
        *column = w ? w->sort_col : -1;
    if (desc)
        *desc = w ? w->sort_desc : false;
}

/* cell comparison for the sort: numeric when both parse, else strcmp */
static int cell_cmp(const char *a, const char *b)
{
    char *ea, *eb;
    long na = strtol(a ? a : "", &ea, 10);
    long nb = strtol(b ? b : "", &eb, 10);
    if (a && *a && b && *b && *ea == '\0' && *eb == '\0')
        return na < nb ? -1 : na > nb ? 1 : 0;
    return strcmp(a ? a : "", b ? b : "");
}

/* sort by column into row_order; stable enough via index tiebreak */
static void table_sort(fdk_widget *w, int col)
{
    if (w->sort_col == col) {
        w->sort_desc = !w->sort_desc;
    } else {
        w->sort_col = col;
        w->sort_desc = false;
    }
    for (int i = 0; i < w->n_rows; i++)
        w->row_order[i] = i;
    for (int i = 1; i < w->n_rows; i++) {
        int key = w->row_order[i];
        int j = i - 1;
        while (j >= 0) {
            int a = w->row_order[j];
            int cmp = cell_cmp(w->cells[a] ? w->cells[a][col] : NULL,
                               w->cells[key] ? w->cells[key][col] : NULL);
            /* ascending: keep shifting while A[j] > key; descending
             * while A[j] < key */
            if (w->sort_desc ? cmp >= 0 : cmp <= 0)
                break;
            w->row_order[j + 1] = w->row_order[j];
            j--;
        }
        w->row_order[j + 1] = key;
    }
    fdk__w_mark_dirty(w);
}

/* --------------------------------------------------------- calendar ---- */

/* days in month (Gregorian; February honors leap years) */
static int cal_days_in(int y, int m)
{
    static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31,
                             30, 31 };
    if (m == 2 && (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)))
        return 29;
    return d[m - 1];
}

/* day of week for y-m-1 (0 = Monday); Sakamoto's algorithm */
static int cal_dow(int y, int m, int d)
{
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3)
        y -= 1;
    int w = (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
    return w < 0 ? w + 7 : w; /* 0 = Sunday in Sakamoto; shift below */
}

void fdk_widget_calendar_set(fdk_widget *w, int year, int month)
{
    if (!w || w->type != FDK_W_CALENDAR)
        return;
    if (year < 1 || month < 1 || month > 12)
        return;
    w->cal_year = year;
    w->cal_month = month;
    if (w->cal_day > cal_days_in(year, month))
        w->cal_day = 0;
    fdk__w_mark_dirty(w);
}

int fdk_widget_calendar_day(const fdk_widget *w)
{
    return w && w->type == FDK_W_CALENDAR ? w->cal_day : 0;
}

void fdk_widget_calendar_get(const fdk_widget *w, int *year, int *month)
{
    if (year)
        *year = w ? w->cal_year : 0;
    if (month)
        *month = w ? w->cal_month : 0;
}

/* --------------------------------------------- measure/paint/dispatch -- */

void fdk__data_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                       int *mh);
void fdk__data_measure(fdk_widget *w, const fdk_theme *t, int *mw,
                       int *mh)
{
    fdk_font *f = fdk__w_default_font(t->font_size);
    int lh = f ? fdk_font_ascent(f) + fdk_font_descent(f) : 16;
    switch (w->type) {
    case FDK_W_TREE:
        *mw = w->fixed_w ? w->fixed_w : 140;
        *mh = w->tree_vis * (lh + 2 * t->pad) + 2;
        break;
    case FDK_W_TABLE: {
        int tw = 0;
        for (int c = 0; c < w->n_cols; c++)
            tw += w->col_w[c];
        *mw = w->fixed_w ? w->fixed_w : (tw + 2);
        *mh = (w->n_rows + 1) * (lh + 2 * t->pad) + 2;
        break;
    }
    case FDK_W_CALENDAR:
        *mw = 7 * 28 + 8;
        *mh = 7 * (lh > 20 ? lh + 4 : 24) + 2; /* week header + 6 week rows */
        break;
    default:
        *mw = 100;
        *mh = 80;
    }
}

/* Share the spare width between the columns. Paint and hit testing
 * must agree on each header's right edge. */
static int column_extra(const fdk_widget *w)
{
    int used = 2;
    for (int c = 0; c < w->n_cols; c++) used += w->col_w[c];
    return w->n_cols && w->w > used ? (w->w - used) / w->n_cols : 0;
}

void fdk__data_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                     fdk_font *f);
void fdk__data_paint(fdk_canvas *cv, fdk_widget *w, fdk_theme *t,
                     fdk_font *f)
{
    if (!f)
        return;
    int lh = fdk_font_ascent(f) + fdk_font_descent(f);
    fdk_color fg = w->enabled ? t->text : t->text_dim;
    switch (w->type) {
    case FDK_W_TREE: {
        fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2,
                             t->widget_bg);
        int row_h = lh + 2 * t->pad;
        for (int v = 0; v < w->tree_vis && v * row_h < w->h - 2; v++) {
            int flat = tree_vis_to_flat(w, v);
            if (flat < 0)
                break;
            int ry = w->y + 1 + v * row_h - w->scroll;
            if (ry + row_h < w->y + 1 || ry > w->y + w->h)
                continue;
            int depth = 0;
            for (int p = w->tree_parent[flat]; p >= 0;
                 p = w->tree_parent[p])
                depth++;
            if (v == w->selected)
                fdk_canvas_fill_rect(cv, w->x + 1, ry, w->w - 2, row_h,
                                     t->widget_bg_active);
            int tx = w->x + t->pad + depth * 16;
            if (tree_has_children(w, flat)) {
                /* the disclosure triangle */
                int ty = ry + row_h / 2;
                if (w->tree_open[flat]) {
                    fdk_canvas_draw_line(cv, tx, ty - 3, tx + 6, ty + 3,
                                         fg);
                    fdk_canvas_draw_line(cv, tx, ty + 3, tx + 6, ty + 3,
                                         fg);
                    fdk_canvas_draw_line(cv, tx, ty - 3, tx, ty + 3, fg);
                } else {
                    fdk_canvas_draw_line(cv, tx, ty - 3, tx + 6, ty - 3,
                                         fg);
                    fdk_canvas_draw_line(cv, tx + 6, ty - 3, tx + 6,
                                         ty + 3, fg);
                    fdk_canvas_draw_line(cv, tx, ty - 3, tx + 6, ty + 3,
                                         fg);
                }
                tx += 12;
            }
            fdk_canvas_draw_text(cv, f, tx,
                                 ry + t->pad + fdk_font_ascent(f),
                                 w->items[flat], -1,
                                 v == w->selected ? t->window_bg : fg);
        }
        w->content_h = w->tree_vis * row_h + 2;
        fdk__list_sync_scrollbars(w);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        break;
    }
    case FDK_W_TABLE: {
        fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2,
                             t->widget_bg);
        int row_h = lh + 2 * t->pad;
        int extra = column_extra(w);
        /* the header row */
        fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, w->w - 2, row_h,
                             t->widget_bg_hover);
        int cx = w->x + 1;
        for (int c = 0; c < w->n_cols; c++) {
            fdk_canvas_draw_text(cv, f, cx + t->pad,
                                 w->y + 1 + t->pad
                                     + fdk_font_ascent(f),
                                 w->cols[c], -1, fg);
            if (w->sort_col == c)
                fdk_canvas_draw_text(cv, f,
                                     cx + w->col_w[c] + extra - 18,
                                     w->y + 1 + t->pad
                                         + fdk_font_ascent(f),
                                     w->sort_desc ? "v" : "^", -1,
                                     t->accent);
            cx += w->col_w[c] + extra;
            fdk_canvas_draw_line(cv, cx - 1, w->y + 1, cx - 1,
                                 w->y + w->h - 1, t->border);
        }
        /* the data rows (sorted order) */
        for (int r = 0; r < w->n_rows; r++) {
            int ry = w->y + 1 + (r + 1) * row_h - w->scroll;
            if (ry >= w->y + w->h)
                break;
            if (ry + row_h < w->y)
                continue;
            if (r == w->selected)
                fdk_canvas_fill_rect(cv, w->x + 1, ry, w->w - 2, row_h,
                                     t->widget_bg_active);
            cx = w->x + 1;
            int flat = w->row_order[r];
            for (int c = 0; c < w->n_cols; c++) {
                const char *cell = w->cells[flat]
                                       ? w->cells[flat][c]
                                       : NULL;
                if (cell)
                    fdk_canvas_draw_text(cv, f, cx + t->pad,
                                         ry + t->pad
                                             + fdk_font_ascent(f),
                                         cell, -1,
                                         r == w->selected
                                             ? t->window_bg
                                             : fg);
                cx += w->col_w[c] + extra;
            }
        }
        w->content_h = (w->n_rows + 1) * row_h + 2;
        fdk__list_sync_scrollbars(w);
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        break;
    }
    case FDK_W_CALENDAR: {
        fdk_canvas_fill_rect(cv, w->x + 1, w->y + 1, w->w - 2, w->h - 2,
                             t->widget_bg);
        static const char *names[] = { "Mo", "Tu", "We", "Th", "Fr",
                                       "Sa", "Su" };
        int cw = w->w / 7;
        int ch = lh > 20 ? lh + 4 : 24;
        for (int i = 0; i < 7; i++)
            fdk_canvas_draw_text(cv, f, w->x + 1 + i * cw + 4,
                                 w->y + 1 + fdk_font_ascent(f),
                                 names[i], -1, t->text_dim);
        /* the month grid: leading blanks + days */
        int first = cal_dow(w->cal_year, w->cal_month, 1); /* Sun = 0 */
        int lead = (first + 6) % 7; /* Monday-first offset */
        int days = cal_days_in(w->cal_year, w->cal_month);
        for (int d = 1; d <= days; d++) {
            int cell = lead + d - 1;
            int gx = w->x + 1 + (cell % 7) * cw;
            int gy = w->y + 1 + ch * (1 + cell / 7);
            char buf[12];
            snprintf(buf, sizeof buf, "%d", d);
            if (d == w->cal_day)
                fdk_canvas_fill_rect(cv, gx + 2, gy + 2, cw - 4,
                                     ch - 4, t->widget_bg_active);
            fdk_canvas_draw_text(cv, f, gx + 6,
                                 gy + 2 + fdk_font_ascent(f), buf, -1,
                                 d == w->cal_day ? t->window_bg : fg);
        }
        fdk_canvas_draw_rect(cv, w->x, w->y, w->w, w->h, t->border);
        break;
    }
    default:
        break;
    }
}

bool fdk__data_dispatch(fdk_widget *w, const fdk_event *ev, fdk_font *f);
bool fdk__data_dispatch(fdk_widget *w, const fdk_event *ev, fdk_font *f)
{
    (void)f;
    if (ev->type != FDK_EVENT_KEY || !ev->as.key.down)
        return false;
    fdk_key sym = ev->as.key.sym;
    switch (w->type) {
    case FDK_W_TREE: {
        int vis = w->selected < 0 ? 0 : w->selected;
        if (sym == FDK_KEY_DOWN) {
            w->selected = vis + 1 < w->tree_vis ? vis + 1 : vis;
            fdk__w_mark_dirty(w);
            return true;
        }
        if (sym == FDK_KEY_UP) {
            w->selected = vis > 0 ? vis - 1 : 0;
            fdk__w_mark_dirty(w);
            return true;
        }
        if (sym == FDK_KEY_RIGHT) { /* expand */
            int flat = tree_vis_to_flat(w, vis);
            if (flat >= 0 && !w->tree_open[flat]) {
                fdk_widget_tree_set_expanded(w, flat, true);
                return true;
            }
            return false;
        }
        if (sym == FDK_KEY_LEFT) { /* collapse */
            int flat = tree_vis_to_flat(w, vis);
            if (flat >= 0 && w->tree_open[flat]) {
                fdk_widget_tree_set_expanded(w, flat, false);
                return true;
            }
            return false;
        }
        return false;
    }
    case FDK_W_TABLE: {
        if (sym == FDK_KEY_DOWN || sym == FDK_KEY_UP) {
            int r = w->selected < 0 ? 0 : w->selected;
            if (sym == FDK_KEY_DOWN && r + 1 < w->n_rows)
                r++;
            if (sym == FDK_KEY_UP && r > 0)
                r--;
            w->selected = r;
            fdk__w_mark_dirty(w);
            if (w->handlers.on_change)
                w->handlers.on_change(w, w->user);
            return true;
        }
        return false;
    }
    case FDK_W_CALENDAR: {
        int days = cal_days_in(w->cal_year, w->cal_month);
        if (sym == FDK_KEY_LEFT && w->cal_day > 1) {
            w->cal_day--;
            fdk__w_mark_dirty(w);
            return true;
        }
        if (sym == FDK_KEY_RIGHT && w->cal_day < days) {
            w->cal_day++;
            fdk__w_mark_dirty(w);
            return true;
        }
        if (sym == FDK_KEY_HOME) {
            w->cal_day = 1;
            fdk__w_mark_dirty(w);
            return true;
        }
        if (sym == FDK_KEY_END) {
            w->cal_day = days;
            fdk__w_mark_dirty(w);
            return true;
        }
        if (sym == FDK_KEY_PAGE_UP || sym == FDK_KEY_PAGE_DOWN) {
            int m = w->cal_month + (sym == FDK_KEY_PAGE_UP ? -1 : 1);
            int y = w->cal_year;
            if (m < 1) {
                m = 12;
                y--;
            }
            if (m > 12) {
                m = 1;
                y++;
            }
            fdk_widget_calendar_set(w, y, m);
            return true;
        }
        return false;
    }
    default:
        return false;
    }
}

/* clicks: tree row select/double-click expand; table header sort and
 * row select; calendar day pick. Called from widget.c's release path. */
/* the column whose header edge (its right side, 4 px either way) is at
 * x in the header row; -1 when none */
int fdk__table_resize_column(const fdk_widget *w, int x, int y);
int fdk__table_resize_column(const fdk_widget *w, int x, int y)
{
    if (w->type != FDK_W_TABLE || !w->n_cols || !w->col_w)
        return -1;
    widget_win *ws = fdk__w_wstate(w->win);
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    int lh = f ? fdk_font_ascent(f) + fdk_font_descent(f) : 16;
    int row_h = lh + 2 * t.pad;
    if (y - w->y >= row_h + 1)
        return -1;
    int cx = w->x + 1;
    int extra = column_extra(w);
    for (int c = 0; c < w->n_cols; c++) {
        int edge = cx + w->col_w[c] + extra;
        if (x >= edge - 4 && x <= edge + 4)
            return c;
        cx = edge;
    }
    return -1;
}

void fdk__table_set_column_width(fdk_widget *w, int col, int px)
{
    if (w->type != FDK_W_TABLE || col < 0 || col >= w->n_cols)
        return;
    w->col_w[col] = px < 24 ? 24 : px;
    fdk__w_mark_dirty(w);
}

int fdk_widget_table_set_column_width(fdk_widget *table, int col, int px)
{
    if (!table || table->type != FDK_W_TABLE || col < 0 || col >= table->n_cols)
        return -1;
    fdk__table_set_column_width(table, col, px);
    return 0;
}

int fdk_widget_table_column_width(const fdk_widget *table, int col)
{
    if (!table || table->type != FDK_W_TABLE || col < 0 || col >= table->n_cols)
        return 0;
    return table->col_w[col];
}

void fdk__data_click(fdk_widget *w, int x, int y, int click_count);
void fdk__data_click(fdk_widget *w, int x, int y, int click_count)
{
    widget_win *ws = fdk__w_wstate(w->win);
    if (!ws)
        return;
    fdk_theme t = fdk__w_theme_of(ws);
    fdk_font *f = fdk__w_default_font(t.font_size);
    if (!f)
        return;
    int lh = fdk_font_ascent(f) + fdk_font_descent(f);
    int row_h = lh + 2 * t.pad;
    switch (w->type) {
    case FDK_W_TREE: {
        int v = (y - w->y - 1 + w->scroll) / row_h;
        if (v < 0 || v >= w->tree_vis)
            return;
        if (click_count >= 2) { /* double-click toggles */
            int flat = tree_vis_to_flat(w, v);
            if (flat >= 0 && tree_has_children(w, flat))
                fdk_widget_tree_set_expanded(w, flat,
                                             !w->tree_open[flat]);
        }
        w->selected = v;
        fdk__w_mark_dirty(w);
        if (w->handlers.on_menu)
            w->handlers.on_menu(w, tree_vis_to_flat(w, v), w->user);
        break;
    }
    case FDK_W_TABLE: {
        if (y - w->y < row_h + 1) { /* the header: sort by column */
            if (fdk__table_resize_column(w, x, y) >= 0)
                return; /* an edge: the drag resizes, no sort */
            int cx = w->x + 1;
            int extra = column_extra(w);
            for (int c = 0; c < w->n_cols; c++) {
                if (x >= cx && x < cx + w->col_w[c] + extra) {
                    table_sort(w, c);
                    if (w->handlers.on_change)
                        w->handlers.on_change(w, w->user);
                    return;
                }
                cx += w->col_w[c] + extra;
            }
            return;
        }
        int r = (y - w->y - 1 - row_h + w->scroll) / row_h;
        if (r < 0 || r >= w->n_rows)
            return;
        w->selected = r;
        fdk__w_mark_dirty(w);
        /* a row selection reports like the tree's (on_menu) */
        if (w->handlers.on_menu)
            w->handlers.on_menu(w, r, w->user);
        if (click_count >= 2 && w->handlers.on_activate)
            w->handlers.on_activate(w, w->user);
        break;
    }
    case FDK_W_CALENDAR: {
        int cw = w->w / 7;
        int ch = lh > 20 ? lh + 4 : 24;
        if (cw < 1) return;
        int col = (x - w->x - 1) / cw;
        int row = (y - w->y - 1) / ch;
        if (col < 0 || col > 6 || row < 1)
            return;
        int first = cal_dow(w->cal_year, w->cal_month, 1);
        int lead = (first + 6) % 7;
        int d = (row - 1) * 7 + col - lead + 1;
        int days = cal_days_in(w->cal_year, w->cal_month);
        if (d >= 1 && d <= days) {
            w->cal_day = d;
            fdk__w_mark_dirty(w);
            if (w->handlers.on_change)
                w->handlers.on_change(w, w->user);
        }
        break;
    }
    default:
        break;
    }
}
/* Table indices are display indices. Preserve the current presentation
 * order across edits, including edits of the active sort column. */
bool fdk_widget_table_set_cell(fdk_widget *w, int row, int col, const char *text)
{
    if (!w || w->type != FDK_W_TABLE || row < 0 || row >= w->n_rows ||
        col < 0 || col >= w->n_cols || !text) return false;
    char *copy = strdup(text);
    if (!copy) return false;
    char **slot = &w->cells[w->row_order[row]][col];
    free(*slot);
    *slot = copy;
    if (w->sort_col == col) w->sort_col = -1;
    fdk__w_mark_dirty(w);
    return true;
}

bool fdk_widget_table_remove_row(fdk_widget *w, int row)
{
    if (!w || w->type != FDK_W_TABLE || row < 0 || row >= w->n_rows) return false;
    int index = w->row_order[row];
    for (int c = 0; c < w->n_cols; c++) free(w->cells[index][c]);
    free(w->cells[index]);
    w->n_rows--;
    memmove(w->cells + index, w->cells + index + 1,
            (size_t)(w->n_rows - index) * sizeof *w->cells);
    for (int i = 0; i < w->n_rows; i++) {
        int old = w->row_order[i + (i >= row)];
        w->row_order[i] = old - (old > index);
    }
    if (w->selected == row) w->selected = -1;
    else if (w->selected > row) w->selected--;
    fdk__w_mark_dirty(w);
    return true;
}

void fdk_widget_table_clear(fdk_widget *w)
{
    if (!w || w->type != FDK_W_TABLE) return;
    while (w->n_rows) {
        int i = --w->n_rows;
        for (int c = 0; c < w->n_cols; c++) free(w->cells[i][c]);
        free(w->cells[i]);
    }
    w->selected = w->sort_col = -1;
    w->scroll = 0;
    fdk__w_mark_dirty(w);
}

bool fdk_widget_tree_rename(fdk_widget *w, int row, const char *text)
{
    if (!text || !fdk_widget_tree_row_text(w, row)) return false;
    char *copy = strdup(text);
    if (!copy) return false;
    free(w->items[row]);
    w->items[row] = copy;
    fdk__w_mark_dirty(w);
    return true;
}

bool fdk_widget_tree_remove(fdk_widget *w, int row)
{
    if (!fdk_widget_tree_row_text(w, row)) return false;
    int *map = malloc((size_t)w->n_items * sizeof *map);
    if (!map) return false;
    int selected = tree_vis_to_flat(w, w->selected);
    int count = 0;
    for (int i = 0; i < w->n_items; i++) {
        int parent = w->tree_parent[i];
        if (i == row || (parent >= 0 && map[parent] < 0)) {
            free(w->items[i]);
            map[i] = -1;
            continue;
        }
        map[i] = count;
        w->items[count] = w->items[i];
        w->tree_parent[count] = parent < 0 ? -1 : map[parent];
        w->tree_open[count++] = w->tree_open[i];
    }
    w->n_items = count;
    tree_remap(w);
    w->selected = -1;
    if (selected >= 0)
        for (int i = 0; i < w->tree_vis; i++)
            if (w->tree_map[i] == map[selected]) w->selected = i;
    free(map);
    fdk__w_mark_dirty(w);
    return true;
}

void fdk_widget_tree_clear(fdk_widget *w)
{
    if (!w || w->type != FDK_W_TREE) return;
    while (w->n_items) free(w->items[--w->n_items]);
    w->selected = -1;
    w->scroll = 0;
    tree_remap(w);
    fdk__w_mark_dirty(w);
}
