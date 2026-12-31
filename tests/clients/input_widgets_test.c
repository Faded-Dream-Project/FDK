/*
 * input_widgets_test — the input widgets of the second batch on a
 * window under Xvfb: the dial, the range slider and the key sequence
 * editor. Drags and keys arrive through fdk_widget_dispatch with
 * fabricated events.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fails++;                                                         \
            printf("input_widgets_test: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
        }                                                                    \
    } while (0)

static fdk_canvas *cv;
static fdk_widget *root;

static fdk_color px(int x, int y)
{
    return fdk_canvas_pixels(cv)[y * fdk_canvas_width(cv) + x];
}

static void frame(fdk_window *win)
{
    fdk_widget_frame(win);
    cv = fdk_window_canvas(win);
}

static fdk_widget *place(fdk_widget *parent, fdk_widget_type type, int x, int y, int w,
                         int h)
{
    fdk_widget *widget = fdk_widget_add(parent, type);
    if (!widget)
        return NULL;
    fdk_widget_set_pos(widget, x, y);
    fdk_widget_set_size(widget, w, h);
    return widget;
}

static void button(fdk_window *win, int x, int y, bool down)
{
    fdk_event ev = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    ev.as.button.x = x;
    ev.as.button.y = y;
    ev.as.button.button = 1;
    ev.as.button.down = down;
    fdk_widget_dispatch(win, &ev);
}

static void motion(fdk_window *win, int x, int y)
{
    fdk_event ev = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
    ev.as.motion.x = x;
    ev.as.motion.y = y;
    fdk_widget_dispatch(win, &ev);
}

static void key(fdk_window *win, fdk_key sym, uint32_t codepoint, uint32_t mods)
{
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
    ev.as.key.down = true;
    ev.as.key.sym = sym;
    ev.as.key.codepoint = codepoint;
    ev.as.key.mods = mods;
    fdk_widget_dispatch(win, &ev);
}

static int change_count;
static void on_change(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    change_count++;
}

static void test_dial(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *dial = place(root, FDK_W_DIAL, 10, 10, 36, 36);
    CHECK(dial, "the dial");
    if (!dial)
        return;
    fdk_widget_handlers h = { 0 };
    h.on_change = on_change;
    fdk_widget_set_handlers(dial, &h, NULL);
    CHECK(fdk_widget_dial_value(dial) == 0, "a dial starts at its minimum");
    frame(win);
    int x, y, w, hh, accent = 0;
    fdk_widget_rect(dial, &x, &y, &w, &hh);
    for (int j = y; j < y + hh; j++)
        for (int i = x; i < x + w; i++)
            if (px(i, j) == t.accent)
                accent++;
    CHECK(accent == 0, "nothing is swept at the minimum (%d px)", accent);
    /* drag up 75 px: half the range */
    change_count = 0;
    button(win, x + 18, y + 18, true);
    motion(win, x + 18, y + 18 - 75);
    button(win, x + 18, y + 18 - 75, false);
    CHECK(fdk_widget_dial_value(dial) > 0.45 && fdk_widget_dial_value(dial) < 0.55
              && change_count == 1,
          "dragging up turns the dial to %.2f (%d changes)", fdk_widget_dial_value(dial),
          change_count);
    frame(win);
    accent = 0;
    for (int j = y; j < y + hh; j++)
        for (int i = x; i < x + w; i++)
            if (px(i, j) == t.accent)
                accent++;
    CHECK(accent > 10, "the swept rim is drawn in the accent (%d px)", accent);
    motion(win, x + 18, y - 200); /* no drag without a press */
    CHECK(fdk_widget_dial_value(dial) < 0.55, "a motion without a press does nothing");
    fdk_widget_dial_set_value(dial, 5);
    CHECK(fdk_widget_dial_value(dial) == 1, "the value clamps to the range");
    fdk_widget_dial_set_value(dial, 0.5);
    /* the keyboard */
    fdk_widget_focus(dial);
    key(win, FDK_KEY_RIGHT, 0, 0);
    CHECK(fdk_widget_dial_value(dial) > 0.54 && fdk_widget_dial_value(dial) < 0.56,
          "Right steps a twentieth (%.3f)", fdk_widget_dial_value(dial));
    key(win, FDK_KEY_LEFT, 0, FDK_MOD_SHIFT);
    CHECK(fdk_widget_dial_value(dial) > 0.535 && fdk_widget_dial_value(dial) < 0.545,
          "Shift+Left steps a hundredth (%.3f)", fdk_widget_dial_value(dial));
    key(win, FDK_KEY_END, 0, 0);
    CHECK(fdk_widget_dial_value(dial) == 1, "End turns it to the maximum");
    fdk_widget_slider_set_range(dial, 0, 360);
    key(win, FDK_KEY_HOME, 0, 0);
    key(win, FDK_KEY_RIGHT, 0, 0);
    CHECK(fdk_widget_dial_value(dial) == 18, "a range of 0..360 steps by 18 (%.1f)",
          fdk_widget_dial_value(dial));
    fdk_widget_destroy(dial);
}

static void test_range(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *rs = place(root, FDK_W_RANGESLIDER, 60, 10, 200, 22);
    CHECK(rs, "the range slider");
    if (!rs)
        return;
    fdk_widget_handlers h = { 0 };
    h.on_change = on_change;
    fdk_widget_set_handlers(rs, &h, NULL);
    double lo = -1, hi = -1;
    fdk_widget_range_get(rs, &lo, &hi);
    CHECK(lo == 0 && hi == 1, "a range starts at 0..1");
    fdk_widget_range_set(rs, 0.25, 0.75);
    fdk_widget_range_get(rs, &lo, &hi);
    CHECK(lo == 0.25 && hi == 0.75, "the range reads back (%.2f..%.2f)", lo, hi);
    frame(win);
    int x, y, w, hh, accent = 0;
    fdk_widget_rect(rs, &x, &y, &w, &hh);
    for (int j = y; j < y + hh; j++)
        for (int i = x; i < x + w; i++)
            if (px(i, j) == t.accent)
                accent++;
    CHECK(accent > 20, "the span between the handles is drawn (%d px)", accent);
    /* the press lands nearest the high handle: dragging it right */
    change_count = 0;
    int hx = x + 6 + (int)(0.75 * (w - 12));
    button(win, hx, y + hh / 2, true);
    motion(win, hx + 20, y + hh / 2);
    button(win, hx + 20, y + hh / 2, false);
    fdk_widget_range_get(rs, &lo, &hi);
    CHECK(lo == 0.25 && hi > 0.8 && change_count >= 1, "the high handle follows (%.2f..%.2f)",
          lo, hi);
    /* the low handle cannot pass the high one */
    fdk_widget_range_set(rs, 0.2, 0.4);
    int lx = x + 6 + (int)(0.2 * (w - 12));
    button(win, lx, y + hh / 2, true);
    motion(win, x + w, y + hh / 2);
    button(win, x + w, y + hh / 2, false);
    fdk_widget_range_get(rs, &lo, &hi);
    CHECK(lo == 0.4 && hi == 0.4, "the handles meet but do not cross (%.2f..%.2f)", lo, hi);
    fdk_widget_range_set(rs, 0.2, 0.8);
    fdk_widget_focus(rs);
    key(win, FDK_KEY_RIGHT, 0, 0);
    fdk_widget_range_get(rs, &lo, &hi);
    CHECK(lo > 0.24 && lo < 0.26 && hi == 0.8, "Right moves the low handle (%.2f)", lo);
    key(win, FDK_KEY_LEFT, 0, FDK_MOD_SHIFT);
    fdk_widget_range_get(rs, &lo, &hi);
    CHECK(hi > 0.785 && hi < 0.795, "Shift+Left moves the high handle (%.3f)", hi);
    fdk_widget_destroy(rs);
}

static void test_keyseq(fdk_window *win)
{
    fdk_widget *ks = place(root, FDK_W_KEYSEQ, 10, 60, 160, 28);
    CHECK(ks, "the key sequence editor");
    if (!ks)
        return;
    CHECK(!strcmp(fdk_widget_text(ks), "No shortcut"), "no shortcut yet (%s)",
          fdk_widget_text(ks));
    fdk_widget_handlers h = { 0 };
    h.on_change = on_change;
    fdk_widget_set_handlers(ks, &h, NULL);
    fdk_widget_keyseq_set(ks, FDK_MOD_CTRL | FDK_MOD_SHIFT, FDK_KEY_NONE, 'S');
    CHECK(!strcmp(fdk_widget_text(ks), "Ctrl+Shift+S"), "the label is Ctrl+Shift+S (%s)",
          fdk_widget_text(ks));
    uint32_t mods = 0, cp = 0;
    fdk_key key_sym = FDK_KEY_NONE;
    fdk_widget_keyseq_get(ks, &mods, &key_sym, &cp);
    CHECK(mods == (FDK_MOD_CTRL | FDK_MOD_SHIFT) && cp == 'S', "the sequence reads back");
    fdk_widget_keyseq_set(ks, 0, FDK_KEY_F5, 0);
    CHECK(!strcmp(fdk_widget_text(ks), "F5"), "a function key is named (%s)",
          fdk_widget_text(ks));
    fdk_widget_keyseq_set(ks, FDK_MOD_ALT, FDK_KEY_NONE, 'x');
    CHECK(!strcmp(fdk_widget_text(ks), "Alt+x"), "a modifier and a letter (%s)",
          fdk_widget_text(ks));
    /* recording */
    int x, y, w, hh;
    fdk_widget_rect(ks, &x, &y, &w, &hh);
    change_count = 0;
    button(win, x + w / 2, y + hh / 2, true);
    button(win, x + w / 2, y + hh / 2, false);
    CHECK(fdk_widget_keyseq_recording(ks) && !strcmp(fdk_widget_text(ks), "New shortcut..."),
          "a click starts recording (%s)", fdk_widget_text(ks));
    fdk_widget_focus(ks);
    key(win, FDK_KEY_NONE, 'k', FDK_MOD_CTRL);
    CHECK(!fdk_widget_keyseq_recording(ks) && !strcmp(fdk_widget_text(ks), "Ctrl+k")
              && change_count == 1,
          "the next key becomes the shortcut (%s, %d changes)", fdk_widget_text(ks),
          change_count);
    fdk_widget_keyseq_get(ks, &mods, &key_sym, &cp);
    CHECK(mods == FDK_MOD_CTRL && cp == 'k', "the recorded sequence reads back");
    /* Escape cancels a recording */
    button(win, x + w / 2, y + hh / 2, true);
    button(win, x + w / 2, y + hh / 2, false);
    CHECK(fdk_widget_keyseq_recording(ks), "recording again");
    key(win, FDK_KEY_ESCAPE, 0, 0);
    CHECK(!fdk_widget_keyseq_recording(ks) && !strcmp(fdk_widget_text(ks), "Ctrl+k"),
          "Escape cancels and keeps the shortcut (%s)", fdk_widget_text(ks));
    /* a second click stops the recording */
    button(win, x + w / 2, y + hh / 2, true);
    button(win, x + w / 2, y + hh / 2, false);
    button(win, x + w / 2, y + hh / 2, true);
    button(win, x + w / 2, y + hh / 2, false);
    CHECK(!fdk_widget_keyseq_recording(ks), "a second click stops recording");
    fdk_widget_destroy(ks);
}

static void test_table_resize(fdk_window *win)
{
    fdk_widget *table = fdk_widget_add(root, FDK_W_TABLE);
    CHECK(table, "the table");
    if (!table)
        return;
    fdk_widget_set_pos(table, 10, 100);
    fdk_widget_set_size(table, 400, 120);
    int a = fdk_widget_table_add_column(table, "Name");
    int b = fdk_widget_table_add_column(table, "Size");
    CHECK(a == 0 && b == 1, "two columns");
    fdk_widget_table_add_row(table, "one", "1", (char *)NULL);
    CHECK(fdk_widget_table_column_width(table, 0) == 90, "a column starts 90 wide");
    CHECK(fdk_widget_table_set_column_width(table, 0, 10) == 0
              && fdk_widget_table_column_width(table, 0) == 24,
          "the least width is 24");
    CHECK(fdk_widget_table_set_column_width(table, 5, 50) == -1
              && fdk_widget_table_column_width(table, 5) == 0, "a bad column is refused");
    fdk_widget_table_set_column_width(table, 0, 90);
    frame(win);
    int x, y, w, h;
    fdk_widget_rect(table, &x, &y, &w, &h);
    /* the first column's right edge in the header: the width plus the
     * share of the leftover width */
    int edge = x + 1 + 90 + (w - 2 - 180) / 2;
    int ty = y + 6;
    int change_before = change_count;
    fdk_widget_handlers hs = { 0 };
    hs.on_change = on_change;
    fdk_widget_set_handlers(table, &hs, NULL);
    change_count = 0;
    button(win, edge, ty, true);
    motion(win, edge + 40, ty);
    button(win, edge + 40, ty, false);
    CHECK(fdk_widget_table_column_width(table, 0) == 130, "dragging the edge widens the column (%d)",
          fdk_widget_table_column_width(table, 0));
    CHECK(change_count == 0, "a drag on an edge does not sort (changes %d, before %d)",
          change_count, change_before);
    int edge2 = x + 1 + 130 + (w - 2 - 220) / 2; /* the edge moved with the width */
    button(win, edge2, ty, true);
    motion(win, edge2 - 200, ty);
    button(win, edge2 - 200, ty, false);
    CHECK(fdk_widget_table_column_width(table, 0) == 24, "dragging back stops at 24 (%d)",
          fdk_widget_table_column_width(table, 0));
    /* a click in the header's text sorts as before */
    button(win, x + 20, ty, true);
    button(win, x + 20, ty, false);
    CHECK(change_count == 1, "a click on the title sorts (%d)", change_count);
    fdk_widget_destroy(table);
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("input_widgets_test: FDK did not start: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc desc = { .title = "Input widgets", .width = 420, .height = 260,
                             .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    CHECK(win, "the window");
    if (!win || !(root = fdk_widget_create(win))) {
        fdk_shutdown();
        return 1;
    }
    frame(win);
    test_dial(win);
    test_range(win);
    test_keyseq(win);
    test_table_resize(win);
    fdk_window_destroy(win);
    fdk_shutdown();
    printf(fails ? "input_widgets_test: %d failure(s)\n"
                 : "input_widgets_test: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}
