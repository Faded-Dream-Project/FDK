/*
 * containers_test — the containers of the second batch on a window under
 * Xvfb: the stack, the revealer and the form, read back through their
 * children's rectangles after a frame.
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
            printf("containers_test: FAIL %s:%d: ", __FILE__, __LINE__);    \
            printf(__VA_ARGS__);                                             \
            printf("\n");                                                    \
        }                                                                    \
    } while (0)

static fdk_widget *root;
static fdk_canvas *cv;

static void frame(fdk_window *win)
{
    fdk_widget_frame(win);
    cv = fdk_window_canvas(win);
}

static bool px_cell(int x, int y, fdk_color c)
{
    return fdk_canvas_pixels(cv)[y * fdk_canvas_width(cv) + x] == c;
}


static void rect_of(fdk_widget *w, int *x, int *y, int *width, int *height)
{
    fdk_widget_rect(w, x, y, width, height);
}

static void test_stack(fdk_window *win)
{
    fdk_widget *stack = fdk_widget_add(root, FDK_W_STACK);
    CHECK(stack, "the stack");
    if (!stack)
        return;
    fdk_widget_set_size(stack, 300, 100);
    fdk_widget *a = fdk_widget_add(stack, FDK_W_LABEL);
    fdk_widget_set_text(a, "A");
    fdk_widget *b = fdk_widget_add(stack, FDK_W_BUTTON);
    fdk_widget_set_text(b, "BBBBBB");
    fdk_widget *c = fdk_widget_add(stack, FDK_W_ENTRY);
    CHECK(fdk_widget_stack_count(stack) == 3, "three pages");
    frame(win);
    CHECK(fdk_widget_stack_current(stack) == 0 && fdk_widget_visible(a) && !fdk_widget_visible(b)
              && !fdk_widget_visible(c),
          "the first page shows first (%d)", fdk_widget_stack_current(stack));
    CHECK(!fdk_widget_stack_set_current(stack, 3) && !fdk_widget_stack_set_current(stack, -1),
          "a bad index is refused");
    CHECK(fdk_widget_stack_set_current(stack, 1) && fdk_widget_stack_current(stack) == 1
              && fdk_widget_visible(b) && !fdk_widget_visible(a),
          "the second page shows");
    frame(win);
    int sx, sy, sw, sh, bx, by, bw, bh;
    rect_of(stack, &sx, &sy, &sw, &sh);
    rect_of(b, &bx, &by, &bw, &bh);
    CHECK(bx >= sx && by >= sy && bx + bw <= sx + sw && by + bh <= sy + sh,
          "the page sits inside the stack (%d,%d %dx%d in %d,%d %dx%d)", bx, by, bw, bh, sx, sy,
          sw, sh);
    CHECK(bw >= sw / 2, "the page takes the stack's width (%d of %d)", bw, sw);
    CHECK(fdk_widget_stack_current(fdk_widget_add(root, FDK_W_LABEL)) == -1, "only a stack has a page");
}

static void test_revealer(fdk_window *win)
{
    fdk_widget *revealer = fdk_widget_add(root, FDK_W_REVEALER);
    CHECK(revealer, "the revealer");
    if (!revealer)
        return;
    fdk_widget_set_size(revealer, 300, 0);
    fdk_widget *content = fdk_widget_add(revealer, FDK_W_LABEL);
    fdk_widget_set_text(content, "Details");
    CHECK(!fdk_widget_revealer_reveal_child(revealer), "hidden by default");
    frame(win);
    int rx, ry, rw, rh;
    rect_of(revealer, &rx, &ry, &rw, &rh);
    CHECK(rh == 0 && !fdk_widget_visible(content), "a hidden revealer has no height (%d)", rh);
    fdk_widget_revealer_set_reveal_child(revealer, true);
    frame(win);
    rect_of(revealer, &rx, &ry, &rw, &rh);
    CHECK(fdk_widget_revealer_reveal_child(revealer) && rh > 0 && fdk_widget_visible(content),
          "a revealed revealer takes its child's height (%d)", rh);
    fdk_widget_revealer_set_reveal_child(revealer, false);
    frame(win);
    rect_of(revealer, &rx, &ry, &rw, &rh);
    CHECK(rh == 0, "hidden again (%d)", rh);
}

static void test_form(fdk_window *win)
{
    fdk_widget *form = fdk_widget_add(root, FDK_W_FORM);
    CHECK(form, "the form");
    if (!form)
        return;
    fdk_widget_set_size(form, 360, 0);
    fdk_widget *name = fdk_widget_add(form, FDK_W_ENTRY);
    int r1 = fdk_widget_form_add(form, "Name", name);
    fdk_widget *address = fdk_widget_add(form, FDK_W_ENTRY);
    int r2 = fdk_widget_form_add(form, "Email address", address);
    fdk_widget *notes = fdk_widget_add(form, FDK_W_ENTRY);
    int r3 = fdk_widget_form_add(form, "Notes", notes);
    fdk_widget *span = fdk_widget_add(form, FDK_W_BUTTON);
    fdk_widget_set_text(span, "A wide button");
    int r4 = fdk_widget_form_add_row(form, span);
    CHECK(r1 == 0 && r2 == 1 && r3 == 2 && r4 == 3, "four rows (%d, %d, %d, %d)", r1, r2, r3, r4);
    CHECK(fdk_widget_form_add(form, "x", fdk_widget_add(root, FDK_W_LABEL)) == -1,
          "a field of another parent is refused");
    frame(win);
    int fx, fy, fw, fh;
    rect_of(form, &fx, &fy, &fw, &fh);
    fdk_widget *l1 = fdk_widget_child_at(form, 0), *l2 = fdk_widget_child_at(form, 2),
               *l3 = fdk_widget_child_at(form, 4);
    int ax, ay, aw, ah, bx, by, bw, bh, cx, cy, cw, ch;
    rect_of(l1, &ax, &ay, &aw, &ah);
    rect_of(l2, &bx, &by, &bw, &bh);
    rect_of(l3, &cx, &cy, &cw, &ch);
    CHECK(aw == bw && bw == cw, "the labels share the widest label's width (%d, %d, %d)", aw, bw, cw);
    CHECK(ay < by && by < cy, "the rows run top to bottom (%d, %d, %d)", ay, by, cy);
    int ex, ey, ew, eh;
    rect_of(name, &ex, &ey, &ew, &eh);
    CHECK(ex >= ax + aw && ey == ay, "the field sits right of its label on the same row");
    CHECK(ex + ew <= fx + fw, "the field stays inside the form");
    rect_of(address, &bx, &by, &bw, &bh);
    CHECK(bx == ex, "the fields line up (%d against %d)", bx, ex);
    int sx, sy, sw, sh;
    rect_of(span, &sx, &sy, &sw, &sh);
    CHECK(sx == fx && sw >= fw - 20, "a spanning row takes the form's width (%d of %d)", sw, fw);
    CHECK(sy > cy, "the spanning row comes after the labelled rows");
}

static int emoji_index = -1;
static void emoji_chosen(fdk_widget *w, int item, void *user)
{
    (void)w;
    (void)user;
    emoji_index = item;
}

static void test_emoji(fdk_window *win)
{
    fdk_theme t;
    fdk_theme_default(&t);
    int total = fdk_widget_emoji_count();
    CHECK(total >= 100 && *fdk_widget_emoji_text(0) && *fdk_widget_emoji_name(0),
          "the build ships %d emoji", total);
    fdk_widget *chooser = fdk_emoji_chooser_popup(win, 50, 50);
    CHECK(chooser && fdk_widget_visible(chooser), "the chooser pops up");
    if (!chooser)
        return;
    fdk_widget_handlers h = { 0 };
    h.on_menu = emoji_chosen;
    fdk_widget_set_handlers(chooser, &h, NULL);
    CHECK(fdk_widget_emoji_chooser_count(chooser) == total, "every emoji shows (%d)",
          fdk_widget_emoji_chooser_count(chooser));
    frame(win);
    int x, y, w, hh, panel = 0;
    fdk_widget_rect(chooser, &x, &y, &w, &hh);
    int cw = fdk_canvas_width(cv), chh = fdk_canvas_height(cv);
    for (int j = y; j < y + hh && j < chh; j++)
        for (int i = x; i < x + w && i < cw; i++)
            if (px_cell(i, j, t.widget_bg))
                panel++;
    CHECK(panel > 1000, "the chooser paints its panel (%d px)", panel);
    fdk_widget_emoji_chooser_set_filter(chooser, "heart");
    CHECK(fdk_widget_emoji_chooser_count(chooser) == 5, "five names hold 'heart' (%d)",
          fdk_widget_emoji_chooser_count(chooser));
    CHECK(!strcmp(fdk_widget_emoji_name(2), "smiling face with heart eyes")
              && !strcmp(fdk_widget_emoji_text(7), fdk_widget_emoji_chooser_emoji(7)),
          "a name and a text read back");
    fdk_widget_emoji_chooser_set_filter(chooser, NULL);
    fdk_widget_emoji_chooser_set_group(chooser, FDK_EMOJI_ANIMALS);
    CHECK(fdk_widget_emoji_chooser_count(chooser) == 16, "sixteen animals (%d)",
          fdk_widget_emoji_chooser_count(chooser));
    fdk_widget_emoji_chooser_set_group(chooser, -1);
    /* a click on the second cell of the first row chooses that emoji */
    frame(win);
    fdk_widget_rect(chooser, &x, &y, &w, &hh);
    int size = t.font_size * 2 + 8;
    emoji_index = -1;
    {
        fdk_event press = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
        press.as.button.x = x + t.pad + size + 4;
        press.as.button.y = y + t.pad + 4;
        press.as.button.button = 1;
        press.as.button.down = true;
        fdk_widget_dispatch(win, &press);
        fdk_event motion = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
        motion.as.motion.x = press.as.button.x;
        motion.as.motion.y = press.as.button.y;
        fdk_widget_dispatch(win, &motion);
        press.as.button.down = false;
        fdk_widget_dispatch(win, &press);
    }
    CHECK(emoji_index == 1 && !fdk_widget_visible(chooser), "a click chooses emoji 1 (%d) and closes",
          emoji_index);
    /* the keyboard: Right moves, Enter chooses, Escape closes */
    chooser = fdk_emoji_chooser_popup(win, 50, 50);
    fdk_widget_set_handlers(chooser, &h, NULL);
    CHECK(fdk_widget_has_focus(chooser), "the popup takes the focus");
    emoji_index = -1;
    fdk_event key = { .type = FDK_EVENT_KEY, .window = win };
    key.as.key.down = true;
    key.as.key.sym = FDK_KEY_RIGHT;
    fdk_widget_dispatch(win, &key);
    key.as.key.sym = FDK_KEY_ENTER;
    fdk_widget_dispatch(win, &key);
    CHECK(emoji_index == 1 && !fdk_widget_visible(chooser), "Right and Enter choose emoji 1 (%d)",
          emoji_index);
    chooser = fdk_emoji_chooser_popup(win, 50, 50);
    key.as.key.sym = FDK_KEY_ESCAPE;
    fdk_widget_dispatch(win, &key);
    CHECK(!fdk_widget_visible(chooser), "Escape closes the chooser");
    CHECK(!fdk_widget_emoji_chooser_choose(chooser, total), "a bad index is refused");
    CHECK(fdk_widget_emoji_chooser_choose(chooser, 7) && !strcmp(fdk_widget_emoji_chooser_emoji(7),
                                                               fdk_widget_emoji_text(7)),
          "choose fires with the index and gives its text");
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("containers_test: FDK did not start: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc desc = { .title = "Containers", .width = 420, .height = 420,
                             .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    CHECK(win, "the window");
    if (!win || !(root = fdk_widget_create(win))) {
        fdk_shutdown();
        return 1;
    }
    frame(win);
    test_stack(win);
    test_revealer(win);
    test_form(win);
    test_emoji(win);
    fdk_window_destroy(win);
    fdk_shutdown();
    printf(fails ? "containers_test: %d failure(s)\n" : "containers_test: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}
