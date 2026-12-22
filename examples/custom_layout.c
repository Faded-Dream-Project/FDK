/*
 * custom_layout — Phase 1's custom layout APIs in one runnable app:
 *
 *  1. fdk_layout_custom_new + fdk_widget_set_layout_manager: a
 *     "shelf" layout — children keep their natural size and share the
 *     row's height, laid out left to right with even gaps, and the
 *     LAST child expands to fill the remaining width (the built-ins
 *     cannot express "the last one stretches" in one rule).
 *
 *  2. The custom widget's assign hook: a "plus panel" that derives two
 *     painted sub-rectangles (not child widgets) from its assigned
 *     rectangle — the hook recomputes them on every relayout, so a
 *     resize moves the derived content too.
 *
 * --frames 1 prints the resulting rectangles for the selftest; run it
 * plain to click around (the panel grows on click, Space too).
 */
#include "fdk/fdk.h"
#include "args.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------- shelf layout ---
 * natural size: one row of the children's natural sizes plus gaps;
 * assign: last child stretches to the right edge. */
typedef struct {
    int gap;
} shelf;

static void shelf_measure(fdk_widget *owner, const fdk_theme *t,
                         int *width, int *height, void *user)
{
    shelf *sh = user;
    (void)t;
    int w = 0, h = 0, n = 0;
    for (int i = 0; i < fdk_widget_child_count(owner); i++) {
        fdk_widget *c = fdk_widget_child_at(owner, i);
        int cw = 0, ch = 0;
        fdk_layout_measure_child(c, &cw, &ch);
        w += cw;
        if (ch > h)
            h = ch;
        n++;
    }
    if (n > 1)
        w += sh->gap * (n - 1);
    *width = w;
    *height = h;
}

static void shelf_assign(fdk_widget *owner, int ix, int iy, int iw,
                        int ih, void *user)
{
    shelf *sh = user;
    int n = fdk_widget_child_count(owner);
    int x = ix;
    for (int i = 0; i < n; i++) {
        fdk_widget *c = fdk_widget_child_at(owner, i);
        int cw = 0, ch = 0;
        fdk_layout_measure_child(c, &cw, &ch);
        fdk_layout_child(c, x, iy, cw, ih);
        x += cw + sh->gap;
    }
    if (n > 0) {
        int right = x - sh->gap;   /* right edge of the last child */
        int extra = ix + iw - right; /* space to the inner right edge */
        fdk_widget *last = fdk_widget_child_at(owner, n - 1);
        int lw = 0, lh = 0;
        fdk_layout_measure_child(last, &lw, &lh);
        if (extra > 0)
            /* stretch the last child to the row's right edge */
            fdk_layout_child(last, right - lw, iy, lw + extra, ih);
    }
}

/* ------------------------------------------------------- plus panel ---
 * a custom widget whose painted sub-rectangles derive from the
 * assigned rect — the assign hook recomputes them on every relayout
 * (without it a resize left the derived rects behind). */
typedef struct {
    int level;            /* grows on click, 0..100 */
    int lx, ly, lw, lh;   /* derived: the left half */
    int rx, ry, rw, rh;   /* derived: the right half */
} plus_panel;

static void plus_measure(fdk_widget *w, int *width, int *height, void *user)
{
    (void)w; (void)user;
    *width = 200;
    *height = 64;
}

static void plus_assign(fdk_widget *w, int x, int y, int width, int height,
                        void *user)
{
    (void)w;
    plus_panel *p = user;
    p->lx = x;
    p->ly = y;
    p->lw = width / 2;
    p->lh = height;
    p->rx = x + width / 2;
    p->ry = y;
    p->rw = width - width / 2;
    p->rh = height;
}

static void plus_draw(fdk_widget *w, fdk_canvas *cv, bool focused, void *user)
{
    (void)w;
    plus_panel *p = user;
    fdk_canvas_fill_rect(cv, p->lx, p->ly, p->lw, p->lh,
                         FDK_RGB(30, 36, 48));
    fdk_canvas_fill_rect(cv, p->rx, p->ry, p->rw, p->rh,
                         FDK_RGB(40, 48, 64));
    /* the level fills the left half */
    fdk_canvas_fill_rect(cv, p->lx, p->ly, p->lw * p->level / 100, p->lh,
                         FDK_RGB(25, 175, 145));
    if (focused)
        fdk_canvas_draw_rect(cv, p->rx, p->ry, p->rw, p->rh,
                             FDK_RGB(255, 215, 95));
}

static bool plus_input(fdk_widget *w, const fdk_event *e, void *user)
{
    plus_panel *p = user;
    if ((e->type == FDK_EVENT_POINTER_BUTTON && e->as.button.down)
        || (e->type == FDK_EVENT_KEY && e->as.key.down
            && e->as.key.codepoint == ' ')) {
        p->level = p->level + 25 > 100 ? 0 : p->level + 25;
        fdk_widget_invalidate(w);
        return true;
    }
    return false;
}

static void plus_describe(fdk_widget *w, fdk_a11y_node *node, void *user)
{
    (void)w;
    snprintf(node->name, sizeof node->name, "Plus panel %d%%",
             ((plus_panel *)user)->level);
}

static void rect_of(fdk_widget *w, const char *name)
{
    int x, y, wd, h;
    fdk_widget_rect(w, &x, &y, &wd, &h);
    printf("%s: %d,%d %dx%d\n", name, x, y, wd, h);
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    if (fdk_init(args.platform))
        return 1;
    fdk_window_desc desc = { .width = 480, .height = 260,
                             .title = "Custom layout",
                             .csd = args.csd < 0 ? FDK_CSD_DEFAULT
                                                 : (args.csd ? FDK_CSD_ON
                                                             : FDK_CSD_OFF) };
    fdk_window *win = fdk_window_create(&desc);
    if (!win)
        return 1;
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 8, 8);

    /* the shelf container takes over its own children's placement */
    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_expand(row, true);
    shelf sh = { .gap = 10 };
    fdk_layout_vtable vt = { shelf_measure, shelf_assign };
    fdk_layout_manager *mgr = fdk_layout_custom_new(&vt, &sh);
    if (!mgr || fdk_widget_set_layout_manager(row, mgr) != 0) {
        fdk_layout_manager_unref(mgr);
        fprintf(stderr, "layout: %s\n", fdk_last_error());
        return 1;
    }

    fdk_widget *a = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(a, "A");
    fdk_widget *b = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(b, "B");
    /* the plus panel is the stretching child */
    plus_panel panel = { .level = 40 };
    fdk_widget *plus = fdk_widget_add(row, FDK_W_CUSTOM);
    fdk_custom_hooks hooks = { .measure = plus_measure,
                               .draw = plus_draw, .input = plus_input,
                               .describe = plus_describe,
                               .assign = plus_assign };
    fdk_widget_set_custom(plus, &hooks, &panel);

    fdk_widget *status = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(status, "Click the panel: it grows");

    fdk_widget_focus(plus);
    fdk_widget_frame(win);

    int rc = 0;
    if (args.frames > 0) {
        rect_of(a, "A");
        rect_of(b, "B");
        rect_of(plus, "plus (stretches)");
        printf("derived: left %d,%d %dx%d right %d,%d %dx%d\n",
               panel.lx, panel.ly, panel.lw, panel.lh, panel.rx,
               panel.ry, panel.rw, panel.rh);
        /* the click path: hit the derived right half */
        fdk_event e = { .window = win, .type = FDK_EVENT_POINTER_BUTTON };
        e.as.button.x = panel.rx + 2;
        e.as.button.y = panel.ry + 2;
        e.as.button.button = 1;
        e.as.button.down = true;
        e.as.button.count = 1;
        fdk_widget_dispatch(win, &e);
        fdk_widget_frame(win);
        printf("level after click: %d\n", panel.level);
        fdk_a11y_node node;
        if (fdk_a11y_get(win, 4, &node))
            printf("a11y: %s focused=%d\n", node.name, node.focused);
        else
            rc = 1;
        /* a relayout moves the derived rects: widen the shelf's row */
        fdk_widget_set_size(row, 0, 150);
        fdk_widget_frame(win);
        printf("after relayout: left %d,%d %dx%d right %d,%d %dx%d\n",
               panel.lx, panel.ly, panel.lw, panel.lh, panel.rx,
               panel.ry, panel.rw, panel.rh);
        if (args.frames == 1)
            rc |= 0;
        if (args.dump
            && fdk_canvas_write_ppm(fdk_window_canvas(win),
                                    args.dump) != 0) {
            fprintf(stderr, "fdk: %s\n", fdk_last_error());
            rc = 1;
        }
    }
    while (args.frames <= 0 && !args.wait_close
           && !fdk_window_should_close(win)) {
        /* interactive: run the real loop */
        fdk_event e;
        while (!fdk_window_should_close(win) && fdk_wait_event(&e, -1)) {
            fdk_widget_dispatch(win, &e);
            fdk_widget_frame(win);
        }
        break;
    }
    fdk_widget_set_layout_manager(row, NULL);
    fdk_window_destroy(win);
    fdk_shutdown();
    return rc;
}
