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

static void frame(fdk_window *win)
{
    fdk_widget_frame(win);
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
    fdk_window_destroy(win);
    fdk_shutdown();
    printf(fails ? "containers_test: %d failure(s)\n" : "containers_test: all checks passed\n",
           fails);
    return fails ? 1 : 0;
}
