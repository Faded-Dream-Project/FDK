/*
 * textedit_commands_test — the editor commands of the second batch on a
 * window under Xvfb: the public undo and redo, the line number gutter,
 * find, replace_range and replace_all, and the marks that edits keep in
 * place. Text is typed through fdk_widget_dispatch with fabricated key
 * events.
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
            printf("textedit_commands_test: FAIL %s:%d: ", __FILE__, __LINE__); \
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

static void key(fdk_window *win, fdk_key sym, uint32_t codepoint, uint32_t mods)
{
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
    ev.as.key.down = true;
    ev.as.key.sym = sym;
    ev.as.key.codepoint = codepoint;
    ev.as.key.mods = mods;
    fdk_widget_dispatch(win, &ev);
}

static void type_text(fdk_window *win, const char *text)
{
    for (const char *p = text; *p; p++)
        key(win, FDK_KEY_NONE, (uint32_t)(unsigned char)*p, 0);
}

static void test_undo_redo(fdk_window *win)
{
    fdk_widget *edit = fdk_widget_add(root, FDK_W_TEXTEDIT);
    CHECK(edit, "the editor");
    if (!edit)
        return;
    fdk_widget_set_size(edit, 300, 120);
    fdk_widget_set_text(edit, "ab");
    CHECK(!fdk_widget_textedit_can_undo(edit) && !fdk_widget_textedit_can_redo(edit),
          "a loaded text has no undo history");
    CHECK(!fdk_widget_textedit_undo(edit), "nothing to undo returns false");
    fdk_widget_focus(edit);
    type_text(win, "cd");
    CHECK(!strcmp(fdk_widget_textedit_text(edit), "abcd"), "typed 'cd' (%s)",
          fdk_widget_textedit_text(edit));
    CHECK(fdk_widget_textedit_can_undo(edit), "the edits can be undone");
    CHECK(fdk_widget_textedit_undo(edit) && !strcmp(fdk_widget_textedit_text(edit), "abc"),
          "undo removes the last character (%s)", fdk_widget_textedit_text(edit));
    CHECK(fdk_widget_textedit_redo(edit) && !strcmp(fdk_widget_textedit_text(edit), "abcd"),
          "redo brings it back (%s)", fdk_widget_textedit_text(edit));
    CHECK(fdk_widget_textedit_undo(edit) && fdk_widget_textedit_undo(edit)
              && !strcmp(fdk_widget_textedit_text(edit), "ab"),
          "two undos reach the loaded text (%s)", fdk_widget_textedit_text(edit));
    CHECK(fdk_widget_textedit_can_redo(edit) && !fdk_widget_textedit_can_undo(edit),
          "the stacks follow");
    /* a new edit drops the redo stack */
    type_text(win, "X");
    CHECK(!fdk_widget_textedit_can_redo(edit) && !strcmp(fdk_widget_textedit_text(edit), "abX"),
          "a new edit drops the redo stack (%s)", fdk_widget_textedit_text(edit));
    fdk_widget *not_an_editor = fdk_widget_add(root, FDK_W_LABEL);
    CHECK(!fdk_widget_textedit_undo(not_an_editor), "undo needs an editor");
    fdk_widget_destroy(not_an_editor);
    fdk_widget_destroy(edit);
}

static void test_line_numbers(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    fdk_widget *edit = fdk_widget_add(root, FDK_W_TEXTEDIT);
    CHECK(edit, "the editor");
    if (!edit)
        return;
    fdk_widget_set_size(edit, 300, 100);
    fdk_widget_set_text(edit, "one\ntwo\nthree");
    fdk_widget_set_pos(edit, 10, 10);
    fdk_widget_focus(root);
    frame(win);
    int x, y, w, h;
    fdk_widget_rect(edit, &x, &y, &w, &h);
    /* without the gutter the text starts at the padding */
    int ink_at_pad = 0;
    for (int j = y; j < y + h; j++)
        for (int i = x + t.pad; i < x + t.pad + 3; i++)
            if (px(i, j) == t.text)
                ink_at_pad++;
    CHECK(ink_at_pad > 0, "the text starts at the padding (%d px)", ink_at_pad);
    CHECK(!fdk_widget_textedit_line_numbers(edit), "no gutter by default");
    fdk_widget_textedit_set_line_numbers(edit, true);
    frame(win);
    CHECK(fdk_widget_textedit_line_numbers(edit), "the gutter is on");
    /* the numbers are drawn in the dim colour at the left, the text
     * moved right */
    int dim_ink = 0, text_at_pad = 0;
    for (int j = y; j < y + h; j++)
        for (int i = x + t.pad; i < x + t.pad + 3; i++) {
            if (px(i, j) == t.text_dim)
                dim_ink++;
            if (px(i, j) == t.text)
                text_at_pad++;
        }
    CHECK(dim_ink > 0 && text_at_pad == 0, "the gutter holds the numbers and pushes the text (%d, %d)",
          dim_ink, text_at_pad);
    /* the caret hit test knows the gutter: a click at the far left
     * lands before the first character, not inside the gutter */
    fdk_event click = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    click.as.button.x = x + t.pad;
    click.as.button.y = y + t.pad + 6;
    click.as.button.button = 1;
    click.as.button.down = true;
    fdk_widget_dispatch(win, &click);
    int caret = -1, line = -1, column = -1;
    fdk_widget_textedit_caret(edit, &caret, &line, &column);
    CHECK(caret == 0 && line == 0, "a click in the gutter area puts the caret at the start (%d)",
          caret);
    fdk_widget_textedit_set_line_numbers(edit, false);
    fdk_widget_destroy(edit);
}

static void test_find_replace(fdk_window *win)
{
    (void)win;
    fdk_widget *edit = fdk_widget_add(root, FDK_W_TEXTEDIT);
    CHECK(edit, "the editor");
    if (!edit)
        return;
    fdk_widget_set_size(edit, 300, 100);
    fdk_widget_set_text(edit, "cat dog cat bird cat");
    int end = -1;
    CHECK(fdk_widget_textedit_find(edit, "cat", 0, &end, false) == 0 && end == 3,
          "the first match starts at 0");
    CHECK(fdk_widget_textedit_find(edit, "cat", 3, &end, false) == 8 && end == 11,
          "the next match starts at 8");
    CHECK(fdk_widget_textedit_find(edit, "cat", 20, &end, false) == -1, "no match after 20");
    CHECK(fdk_widget_textedit_find(edit, "cat", 20, &end, true) == 0, "wrapping finds the first");
    CHECK(fdk_widget_textedit_find(edit, "cow", 0, &end, true) == -1, "an absent needle");
    CHECK(fdk_widget_textedit_find(edit, "", 0, &end, true) == -1, "an empty needle");
    /* replace_range: one undoable edit, the caret after the text */
    CHECK(fdk_widget_textedit_replace_range(edit, 0, 3, "CAT"), "replace_range");
    CHECK(!strcmp(fdk_widget_textedit_text(edit), "CAT dog cat bird cat"),
          "the range is replaced (%s)", fdk_widget_textedit_text(edit));
    fdk_widget_textedit_caret(edit, &end, NULL, NULL);
    CHECK(end == 3, "the caret lands after the replacement (%d)", end);
    CHECK(fdk_widget_textedit_undo(edit) && !strcmp(fdk_widget_textedit_text(edit), "cat dog cat bird cat"),
          "replace_range undoes (%s)", fdk_widget_textedit_text(edit));
    CHECK(!fdk_widget_textedit_replace_range(edit, 5, 3, "x"), "a reversed range is refused");
    CHECK(!fdk_widget_textedit_replace_range(edit, 0, 1000, "x"), "a range past the end is refused");
    /* replace_all: every match, one undo step */
    CHECK(fdk_widget_textedit_replace_all(edit, "cat", "fish") == 3, "three replacements");
    CHECK(!strcmp(fdk_widget_textedit_text(edit), "fish dog fish bird fish"),
          "every match is replaced (%s)", fdk_widget_textedit_text(edit));
    CHECK(fdk_widget_textedit_undo(edit) && !strcmp(fdk_widget_textedit_text(edit), "cat dog cat bird cat"),
          "replace_all undoes in one step (%s)", fdk_widget_textedit_text(edit));
    CHECK(fdk_widget_textedit_replace_all(edit, "cat", "cat") == 3
              && !strcmp(fdk_widget_textedit_text(edit), "cat dog cat bird cat"),
          "replacing a needle by itself terminates");
    CHECK(fdk_widget_textedit_replace_all(edit, "cat", "catalog") == 3
              && !strcmp(fdk_widget_textedit_text(edit), "catalog dog catalog bird catalog"),
          "a replacement containing the needle is not re-scanned (%s)",
          fdk_widget_textedit_text(edit));
    fdk_widget_destroy(edit);
}

static void test_marks(fdk_window *win)
{
    (void)win;
    fdk_widget *edit = fdk_widget_add(root, FDK_W_TEXTEDIT);
    CHECK(edit, "the editor");
    if (!edit)
        return;
    fdk_widget_set_size(edit, 300, 100);
    fdk_widget_set_text(edit, "hello world");
    CHECK(fdk_widget_textedit_mark(edit, 1) == -1, "a mark starts unset");
    CHECK(!fdk_widget_textedit_mark_set(edit, 0, 0) && !fdk_widget_textedit_mark_set(edit, 65, 0)
              && !fdk_widget_textedit_mark_set(edit, 1, 100),
          "bad ids and offsets are refused");
    CHECK(fdk_widget_textedit_mark_set(edit, 1, 5) && fdk_widget_textedit_mark_set(edit, 2, 11),
          "two marks: before and at the end");
    /* an insertion before a mark moves it with the text */
    fdk_widget_textedit_replace_range(edit, 0, 0, "say ");
    CHECK(fdk_widget_textedit_mark(edit, 1) == 9 && fdk_widget_textedit_mark(edit, 2) == 15,
          "marks after an insertion move with it (%d, %d)", fdk_widget_textedit_mark(edit, 1),
          fdk_widget_textedit_mark(edit, 2));
    /* a replacement around a mark pulls it to the start */
    fdk_widget_textedit_replace_range(edit, 4, 9, "SHOUT");
    CHECK(fdk_widget_textedit_mark(edit, 1) == 9 && fdk_widget_textedit_mark(edit, 2) == 15,
          "a mark at the end of a replacement sits after it (%d, %d)",
          fdk_widget_textedit_mark(edit, 1), fdk_widget_textedit_mark(edit, 2));
    CHECK(!strcmp(fdk_widget_textedit_text(edit), "say SHOUT world"), "the text (%s)",
          fdk_widget_textedit_text(edit));
    fdk_widget_textedit_mark_set(edit, 3, 7); /* inside "SHOUT" */
    fdk_widget_textedit_replace_range(edit, 4, 9, "hi");
    CHECK(fdk_widget_textedit_mark(edit, 3) == 4, "a mark inside a replaced range moves to its start (%d)",
          fdk_widget_textedit_mark(edit, 3));
    CHECK(!strcmp(fdk_widget_textedit_text(edit), "say hi world"), "the text (%s)",
          fdk_widget_textedit_text(edit));
    /* a deletion before a mark */
    fdk_widget_textedit_mark_set(edit, 4, 10); /* the 'd' of world */
    fdk_widget_textedit_replace_range(edit, 4, 6, ""); /* "hi" gone */
    CHECK(fdk_widget_textedit_mark(edit, 4) == 8 && !strcmp(fdk_widget_textedit_text(edit), "say  world"),
          "a mark after a deletion moves back (%d, %s)", fdk_widget_textedit_mark(edit, 4),
          fdk_widget_textedit_text(edit));
    /* loading clamps */
    fdk_widget_set_text(edit, "short");
    CHECK(fdk_widget_textedit_mark(edit, 4) == 5 && fdk_widget_textedit_mark(edit, 2) == 5,
          "loading a shorter text clamps the marks (%d, %d)", fdk_widget_textedit_mark(edit, 4),
          fdk_widget_textedit_mark(edit, 2));
    fdk_widget_destroy(edit);
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("textedit_commands_test: FDK did not start: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc desc = { .title = "Editor commands", .width = 420, .height = 420,
                             .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    CHECK(win, "the window");
    if (!win || !(root = fdk_widget_create(win))) {
        fdk_shutdown();
        return 1;
    }
    frame(win);
    test_undo_redo(win);
    test_line_numbers(win);
    test_find_replace(win);
    test_marks(win);
    fdk_window_destroy(win);
    fdk_shutdown();
    printf(fails ? "textedit_commands_test: %d failure(s)\n"
                 : "textedit_commands_test: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}
