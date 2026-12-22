/*
 * custom_layout_regression — Phase 1's public custom-layout APIs,
 * checked headless (the same fake-window pattern as the model
 * regression):
 *
 *  1. fdk_layout_custom_new / unref: NULL vtable refused, missing
 *     assign refused, a full vtable accepted; unref(NULL) is a no-op.
 *  2. fdk_widget_set_layout_manager: non-containers refused; on a
 *     container the manager's measure sizes the natural size (padding
 *     added by the built-in convention) and assign places children
 *     through fdk_layout_child, honoring fixed sizes, margin and
 *     min/max exactly like the built-in layouts; detaching restores
 *     the built-in stack layout.
 *  3. fdk_layout_child / fdk_layout_measure_child outside a hook:
 *     honest failure (error set, measure answers 0).
 *  4. The custom widget's assign hook: fires with the assigned rect
 *     on every relayout triggered by a setter.
 *  5. Reentrancy: assigning a widget outside the hook's running
 *     subtree fails.
 */
#include "widget_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* --------------------------------------------------------------- hooks ---
 * measure: a fixed 120x90 content; assign: lay children in a row at
 * their measured width, half the inner height each, 4px apart, and
 * prove the reentrancy guard with an outside widget.
 */
static int lm_assign_calls;

static void lm_measure(fdk_widget *owner, const fdk_theme *t, int *width,
                       int *height, void *user)
{
    (void)owner; (void)t; (void)user;
    *width = 120;
    *height = 90;
}

static fdk_widget *g_outside;

static void lm_assign(fdk_widget *owner, int ix, int iy, int iw, int ih,
                      void *user)
{
    (void)iw; (void)user;
    lm_assign_calls++;
    int x = ix;
    for (int i = 0; i < fdk_widget_child_count(owner); i++) {
        fdk_widget *c = fdk_widget_child_at(owner, i);
        int cw = 0, ch = 0;
        fdk_layout_measure_child(c, &cw, &ch);
        fdk_layout_child(c, x, iy, cw, ih / 2);
        x += cw + 4;
    }
    /* 5: a widget outside this hook's subtree must refuse */
    assert(g_outside);
    assert(fdk_layout_child(g_outside, 0, 0, 10, 10) == -1);
    assert(fdk_last_error());
}

static int cw_assign_calls;
static int cw_last_x, cw_last_y, cw_last_w, cw_last_h;

static void cw_assign(fdk_widget *w, int x, int y, int width, int height,
                      void *user)
{
    (void)w; (void)user;
    cw_assign_calls++;
    cw_last_x = x;
    cw_last_y = y;
    cw_last_w = width;
    cw_last_h = height;
}

static void cw_measure(fdk_widget *w, int *width, int *height, void *user)
{
    (void)w; (void)user;
    *width = 80;
    *height = 40;
}

int main(void)
{
    /* 1. construction */
    assert(!fdk_layout_custom_new(NULL, NULL));
    fdk_layout_vtable half = { lm_measure, NULL };
    assert(!fdk_layout_custom_new(&half, NULL));
    fdk_layout_vtable full = { lm_measure, lm_assign };
    fdk_layout_manager *m = fdk_layout_custom_new(&full, NULL);
    assert(m);
    fdk_layout_manager_unref(NULL); /* no-op */

    /* 2. installation + behavior — the fake-window pattern (widgets
     * work with no backend; wstate keys off win->widgets) */
    fdk_window win = {0};
    fdk_widget *root = fdk_widget_create(&win);
    assert(root);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    g_outside = fdk_widget_add(root, FDK_W_LABEL);
    assert(g_outside);
    fdk_widget_set_text(g_outside, "outside");

    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    assert(row);
    /* non-container: refused */
    assert(fdk_widget_set_layout_manager(g_outside, m) == -1);
    assert(fdk_last_error());
    assert(fdk_widget_set_layout_manager(row, m) == 0);

    fdk_widget *a = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(a, "A");
    fdk_widget *b = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(b, "B");
    /* b exercises the child-assign clamps: fixed width, margin */
    fdk_widget_set_size(b, 50, 0);
    fdk_widget_set_margin(b, 5);

    /* outside any hook: honest failures */
    assert(fdk_layout_child(a, 1, 2, 3, 4) == -1);
    assert(fdk_last_error());
    int mw = 99, mh = 99;
    fdk_layout_measure_child(a, &mw, &mh);
    assert(mw == 0 && mh == 0);
    assert(fdk_last_error());

    /* the relayout a setter triggers runs the manager */
    fdk_widget_set_min_size(row, 200, 100); /* triggers layout_root */
    assert(lm_assign_calls > 0);

    int ax, ay, aw, ah, bx, by, bw, bh;
    fdk_widget_rect(a, &ax, &ay, &aw, &ah);
    fdk_widget_rect(b, &bx, &by, &bw, &bh);
    /* Contract, matching the built-in stack's fixed+margin rule
     * (verified against the built-in on the same fake window):
     *  - a sits at the row's inner origin, half the inner height
     *    (row inner = 90: the manager's measure + the row's own pad)
     *  - b follows a with the hook's 4px gap; its margin insets the
     *    cell start by 5 on both axes
     *  - b's fixed width WINS over the margin shrink (the built-ins
     *    keep a fixed size too); its height shrinks by 2x5
     * Asserted as deltas from a's rect: the outside label above the
     * row shifts absolute positions with the font, the deltas do not. */
    int rx, ry, rw, rh;
    fdk_widget_rect(row, &rx, &ry, &rw, &rh);
    assert(ay == ry + 8);          /* the row's pad insets content */
    assert(ah == 45);              /* inner 90 / 2 */
    assert(bx == ax + aw + 4 + 5); /* gap then margin inset */
    assert(by == ay + 5);          /* margin insets the cell start */
    assert(bw == 50);              /* fixed size wins over margin */
    assert(bh == ah - 10);         /* margin shrinks the free axis */

    /* 4. the custom assign hook */
    fdk_widget *custom = fdk_widget_add(root, FDK_W_CUSTOM);
    assert(custom);
    fdk_custom_hooks hooks = { .measure = cw_measure,
                               .assign = cw_assign };
    fdk_widget_set_custom(custom, &hooks, NULL);
    assert(cw_assign_calls > 0); /* set_custom relayouts */
    /* a further relayout moves the hook's answer */
    fdk_widget_set_size(custom, 90, 45);
    assert(cw_assign_calls > 0);
    assert(cw_last_w == 90 && cw_last_h == 45);

    /* 2b. detach: the built-in stack layout takes over again */
    assert(fdk_widget_set_layout_manager(row, NULL) == 0);
    fdk_layout_manager_unref(m);
    int calls_before = lm_assign_calls;
    fdk_widget_set_min_size(row, 201, 100);
    assert(lm_assign_calls == calls_before);

    /* teardown */
    fdk_widget_destroy(root);
    printf("custom_layout_regression: ok (%d manager assigns, %d hook assigns)\n",
           lm_assign_calls, cw_assign_calls);
    return 0;
}
