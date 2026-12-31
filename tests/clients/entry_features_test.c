/*
 * entry_features_test — the entry features of the second batch on a
 * window under Xvfb: the input mask, the validator, the completions,
 * the search field and the date and time entries. Text is typed
 * through fdk_widget_dispatch with fabricated key events, so the
 * caret, the selections and the mask all see the same path as a user.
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
            printf("entry_features_test: FAIL %s:%d: ", __FILE__, __LINE__); \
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

static void key(fdk_window *win, fdk_key sym, uint32_t codepoint)
{
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
    ev.as.key.down = true;
    ev.as.key.sym = sym;
    ev.as.key.codepoint = codepoint;
    fdk_widget_dispatch(win, &ev);
}

static void type_text(fdk_window *win, const char *text)
{
    for (const char *p = text; *p; p++)
        key(win, FDK_KEY_NONE, (uint32_t)(unsigned char)*p);
}

static void click(fdk_window *win, int x, int y)
{
    fdk_event ev = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    ev.as.button.x = x;
    ev.as.button.y = y;
    ev.as.button.button = 1;
    ev.as.button.down = true;
    fdk_widget_dispatch(win, &ev);
    ev.as.button.down = false;
    fdk_widget_dispatch(win, &ev);
}

/* the completion popup: a visible list among the root's children */
static fdk_widget *find_popup(void)
{
    for (int i = 0; i < fdk_widget_child_count(root); i++) {
        fdk_widget *c = fdk_widget_child_at(root, i);
        if (fdk_widget_get_type(c) == FDK_W_LIST && fdk_widget_list_count(c) > 0
            && fdk_widget_visible(c))
            return c;
    }
    return NULL;
}

static bool at_least_three(fdk_widget *entry, const char *text, void *user)
{
    (void)entry;
    (void)user;
    return strlen(text) >= 3;
}

static int edit_count;
static void on_edit(fdk_widget *w, void *user)
{
    (void)w;
    (void)user;
    edit_count++;
}

static void test_mask(fdk_window *win)
{
    fdk_widget *e = place(root, FDK_W_ENTRY, 10, 10, 140, 28);
    CHECK(e, "the masked entry");
    if (!e)
        return;
    CHECK(fdk_widget_entry_set_mask(e, "####-##-##") == 0, "the mask is set");
    CHECK(!strcmp(fdk_widget_text(e), "    -  -  "), "the text starts as the mask (%s)",
          fdk_widget_text(e));
    CHECK(!fdk_widget_entry_mask_complete(e), "the mask is not complete");
    CHECK(!strcmp(fdk_widget_entry_mask(e), "####-##-##"), "the mask reads back");
    fdk_widget_focus(e);
    type_text(win, "2026x0230");
    CHECK(!strcmp(fdk_widget_text(e), "2026-02-30"), "typing fills the slots and steps over literals (%s)",
          fdk_widget_text(e));
    CHECK(fdk_widget_entry_mask_complete(e), "the mask is complete");
    key(win, FDK_KEY_BACKSPACE, 0);
    CHECK(!strcmp(fdk_widget_text(e), "2026-02-3 "), "Backspace empties the slot before the caret (%s)",
          fdk_widget_text(e));
    CHECK(!fdk_widget_entry_mask_complete(e), "the mask is incomplete again");
    type_text(win, "1");
    CHECK(!strcmp(fdk_widget_text(e), "2026-02-31"), "typing fills the slot again");
    /* a full mask takes nothing more */
    type_text(win, "9");
    CHECK(!strcmp(fdk_widget_text(e), "2026-02-31"), "a full mask takes nothing more");
    /* Delete at the start empties the first slot */
    key(win, FDK_KEY_HOME, 0);
    key(win, FDK_KEY_DELETE, 0);
    CHECK(!strcmp(fdk_widget_text(e), " 026-02-31"), "Delete empties the slot at the caret (%s)",
          fdk_widget_text(e));
    /* set_text fills the slots from what fits */
    fdk_widget_set_text(e, "2024-01-15");
    CHECK(!strcmp(fdk_widget_text(e), "2024-01-15") && fdk_widget_entry_mask_complete(e),
          "set_text fills the mask (%s)", fdk_widget_text(e));
    fdk_widget_set_text(e, "abc");
    CHECK(!strcmp(fdk_widget_text(e), "    -  -  "), "characters that fit nothing are dropped (%s)",
          fdk_widget_text(e));
    fdk_widget_set_text(e, "1-2-3");
    CHECK(!strcmp(fdk_widget_text(e), "1   -2 -3 "), "literals in the text are stepped over (%s)",
          fdk_widget_text(e));
    /* letters and a literal backslash */
    CHECK(fdk_widget_entry_set_mask(e, "\\AA##") == 0, "a backslash literal");
    type_text(win, "7a1x2");
    CHECK(!strcmp(fdk_widget_text(e), "\\ax2 "), "a letter slot takes letters only (%s)",
          fdk_widget_text(e));
    CHECK(fdk_widget_entry_set_mask(e, "a\tb") == -1, "a tab in a mask is refused");
    CHECK(fdk_widget_entry_set_mask(e, NULL) == 0 && fdk_widget_text(e)[0] == 0,
          "removing the mask empties the entry");
    type_text(win, "free");
    CHECK(!strcmp(fdk_widget_text(e), "free"), "free text again");
    fdk_widget_destroy(e);
}

static void test_validator(fdk_window *win)
{
    fdk_design d;
    fdk_design_current(&d);
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *e = place(root, FDK_W_ENTRY, 160, 10, 140, 28);
    CHECK(e, "the validated entry");
    if (!e)
        return;
    CHECK(fdk_widget_entry_valid(e), "without a validator everything is valid");
    fdk_widget_handlers h = { 0 };
    h.on_edit = on_edit;
    fdk_widget_set_handlers(e, &h, NULL);
    fdk_widget_entry_set_validator(e, at_least_three, NULL);
    CHECK(fdk_widget_entry_valid(e) == false, "an empty text fails the validator");
    fdk_widget_focus(root);
    frame(win);
    int x, y, w, hh;
    fdk_widget_rect(e, &x, &y, &w, &hh);
    CHECK(px(x, y) == d.error, "an invalid entry has the error border (%08x)", px(x, y));
    fdk_widget_set_text(e, "abcd");
    CHECK(fdk_widget_entry_valid(e), "four characters pass");
    frame(win);
    CHECK(px(x, y) == t.border, "a valid entry has the plain border (%08x)", px(x, y));
    edit_count = 0;
    fdk_widget_focus(e);
    key(win, FDK_KEY_BACKSPACE, 0);
    key(win, FDK_KEY_BACKSPACE, 0);
    CHECK(!strcmp(fdk_widget_text(e), "ab") && !fdk_widget_entry_valid(e) && edit_count == 2,
          "editing runs the validator (%s, %d edits)", fdk_widget_text(e), edit_count);
    frame(win);
    CHECK(px(x, y) == d.error, "the border turns to the error colour after an edit");
    fdk_widget_destroy(e);
}

static void test_completions(fdk_window *win)
{
    static const char *const words[] = { "apple", "apricot", "banana", "Cherry" };
    fdk_widget *e = place(root, FDK_W_ENTRY, 10, 50, 140, 28);
    CHECK(e, "the completing entry");
    if (!e)
        return;
    CHECK(fdk_widget_entry_set_completions(e, words, 4) == 0, "the completions are set");
    CHECK(!fdk_widget_entry_completing(e), "nothing drops down for an empty text");
    fdk_widget_focus(e);
    type_text(win, "ap");
    CHECK(fdk_widget_entry_completing(e), "typing drops the matching candidates");
    fdk_widget *popup = find_popup();
    CHECK(popup && fdk_widget_list_count(popup) == 2, "two candidates match 'ap'");
    int px0, py0, pw, ph, ex, ey, ew, eh;
    fdk_widget_rect(popup ? popup : e, &px0, &py0, &pw, &ph);
    fdk_widget_rect(e, &ex, &ey, &ew, &eh);
    CHECK(py0 >= ey + eh && px0 == ex, "the list drops down under the entry");
    key(win, FDK_KEY_DOWN, 0);
    key(win, FDK_KEY_ENTER, 0);
    CHECK(!strcmp(fdk_widget_text(e), "apricot") && !fdk_widget_entry_completing(e),
          "Down and Enter take the second candidate (%s)", fdk_widget_text(e));
    fdk_widget_set_text(e, "c");
    CHECK(fdk_widget_entry_completing(e) && fdk_widget_list_count(find_popup()) == 1,
          "the match ignores case ('c' finds Cherry)");
    key(win, FDK_KEY_ESCAPE, 0);
    CHECK(!fdk_widget_entry_completing(e) && !strcmp(fdk_widget_text(e), "c"),
          "Escape closes the list and keeps the text");
    /* a click on a row takes it */
    fdk_widget_set_text(e, "ba");
    popup = find_popup();
    CHECK(popup && fdk_widget_list_count(popup) == 1, "'ba' matches banana");
    if (popup) {
        fdk_widget_rect(popup, &px0, &py0, &pw, &ph);
        frame(win);
        click(win, px0 + pw / 2, py0 + ph / 2);
        CHECK(!strcmp(fdk_widget_text(e), "banana"), "a click on the row takes it (%s)",
              fdk_widget_text(e));
    }
    /* a full candidate has nothing to add; the focus takes the list away */
    fdk_widget_set_text(e, "apple");
    CHECK(!fdk_widget_entry_completing(e), "a complete candidate drops nothing down");
    type_text(win, "s");
    CHECK(!fdk_widget_entry_completing(e), "an unknown text drops nothing down");
    fdk_widget_set_text(e, "ap");
    CHECK(fdk_widget_entry_completing(e), "'ap' drops the list again");
    fdk_widget_focus(root);
    CHECK(!fdk_widget_entry_completing(e), "losing the focus closes the list");
    CHECK(fdk_widget_entry_set_completions(e, NULL, 0) == 0 && !fdk_widget_entry_completing(e),
          "the completions can be cleared");
    fdk_widget_destroy(e);
}

static void test_search_and_dates(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *search = fdk_widget_search_field_new(root, NULL);
    CHECK(search && fdk_widget_get_type(search) == FDK_W_ENTRY, "the search field");
    if (!search)
        return;
    frame(win);
    int x, y, w, hh, ink = 0;
    fdk_widget_rect(search, &x, &y, &w, &hh);
    /* the placeholder is drawn in the empty entry */
    for (int j = y; j < y + hh; j++)
        for (int i = x; i < x + w; i++)
            if (px(i, j) == t.text_dim)
                ink++;
    CHECK(ink > 10, "the placeholder shows in the empty field (%d px)", ink);
    fdk_widget_focus(search);
    type_text(win, "find me");
    CHECK(!strcmp(fdk_widget_text(search), "find me"), "typing in the search field (%s)",
          fdk_widget_text(search));
    frame(win);
    ink = 0;
    for (int j = y; j < y + hh; j++)
        for (int i = x; i < x + w; i++)
            if (px(i, j) == t.text)
                ink++;
    CHECK(ink > 10, "the typed text shows (%d px)", ink);
    /* the clear button sits after the entry in the same row */
    fdk_widget *row = fdk_widget_parent(search);
    CHECK(row && fdk_widget_child_count(row) == 2, "the row holds the entry and the button");
    fdk_widget *clear = row ? fdk_widget_child_at(row, 1) : NULL;
    CHECK(clear && !strcmp(fdk_widget_text(clear), "Clear"), "the button is labelled Clear");
    if (clear) {
        int bx, by, bw, bh;
        fdk_widget_rect(clear, &bx, &by, &bw, &bh);
        CHECK(bx >= x + w, "the button follows the entry");
        fdk_widget_focus(clear);
        click(win, bx + bw / 2, by + bh / 2);
        CHECK(!strcmp(fdk_widget_text(search), "") && fdk_widget_has_focus(search),
              "Clear empties the field and focuses it (%s)", fdk_widget_text(search));
    }
    /* the date entry */
    fdk_widget *date = fdk_widget_date_entry_new(root);
    CHECK(date && !strcmp(fdk_widget_text(date), "    -  -  "), "the date entry starts masked");
    if (date) {
        fdk_widget_focus(date);
        type_text(win, "20260229");
        CHECK(!strcmp(fdk_widget_text(date), "2026-02-29") && !fdk_widget_entry_valid(date),
              "29 February 2026 is refused (%s)", fdk_widget_text(date));
        fdk_widget_set_text(date, "20240229");
        CHECK(fdk_widget_entry_valid(date), "29 February 2024 is a date");
        fdk_widget_set_text(date, "20241301");
        CHECK(!fdk_widget_entry_valid(date), "month 13 is refused");
        fdk_widget_set_text(date, "2024");
        CHECK(fdk_widget_entry_valid(date), "an unfinished date has no verdict yet");
    }
    /* the time entry */
    fdk_widget *time = fdk_widget_time_entry_new(root);
    CHECK(time && !strcmp(fdk_widget_text(time), "  :  :  "), "the time entry starts masked");
    if (time) {
        fdk_widget_set_text(time, "235960");
        CHECK(!fdk_widget_entry_valid(time), "60 seconds is refused");
        fdk_widget_set_text(time, "120000");
        CHECK(fdk_widget_entry_valid(time), "12:00:00 is a time");
        fdk_widget_set_text(time, "240000");
        CHECK(!fdk_widget_entry_valid(time), "24 hours is refused");
    }
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("entry_features_test: FDK did not start: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc desc = { .title = "Entry features", .width = 420, .height = 300,
                             .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    CHECK(win, "the window");
    if (!win || !(root = fdk_widget_create(win))) {
        fdk_shutdown();
        return 1;
    }
    frame(win);
    test_mask(win);
    test_validator(win);
    test_completions(win);
    test_search_and_dates(win);
    fdk_window_destroy(win);
    fdk_shutdown();
    printf(fails ? "entry_features_test: %d failure(s)\n"
                 : "entry_features_test: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}
