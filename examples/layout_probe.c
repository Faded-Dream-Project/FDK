/*
 * layout_probe — A3's test driver: per-child margin, max size, expand
 * weights, the overlay (stack) container, the flow (wrap) container
 * and the ScrolledContainer (viewport + wheel scroll). Prints rects
 * and the scroll range for the selftest to assert.
 */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"
#include "probe_path.h"
static void rect_of(fdk_widget *w, const char *name)
{
    int x, y, wd, h;
    fdk_widget_rect(w, &x, &y, &wd, &h);
    printf("%s: %d,%d %dx%d\n", name, x, y, wd, h);
}
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 400, .height = 300, .title = "A3",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);

    /* 1. V-stack: margin + max clamp + expand weight */
    fdk_widget *row = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_layout(row, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget_set_expand(row, true);
    fdk_widget *a = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(a, "margined");
    fdk_widget_set_margin(a, 10);
    fdk_widget_set_expand_weight(a, 3);
    fdk_widget_set_max_size(a, 200, 0);
    fdk_widget *b = fdk_widget_add(row, FDK_W_BUTTON);
    fdk_widget_set_text(b, "plain");
    fdk_widget_set_expand_weight(b, 1);
    fdk_widget_frame(win);
    rect_of(a, "a (margin 10, weight 3, max 200)");
    rect_of(b, "b (weight 1)");

    /* 2. overlay: two children stacked */
    fdk_widget *ov = fdk_widget_add(root, FDK_W_OVERLAY);
    fdk_widget_set_size(ov, 200, 60);
    fdk_widget *o1 = fdk_widget_add(ov, FDK_W_LABEL);
    fdk_widget_set_text(o1, "bottom");
    fdk_widget *o2 = fdk_widget_add(ov, FDK_W_BUTTON);
    fdk_widget_set_text(o2, "top");
    fdk_widget_set_size(o2, 60, 20);
    fdk_widget_frame(win);
    rect_of(o1, "o1 full");
    rect_of(o2, "o2 centered 60x20");

    /* 3. flow: 5 buttons wrap in a 150-wide box */
    fdk_widget *fl = fdk_widget_add(root, FDK_W_FLOW);
    fdk_widget_set_size(fl, 150, 200);
    fdk_widget *fws[5];
    for (int i = 0; i < 5; i++) {
        fws[i] = fdk_widget_add(fl, FDK_W_BUTTON);
        char t[16];
        snprintf(t, sizeof t, "F%d", i);
        fdk_widget_set_text(fws[i], t);
        fdk_widget_set_size(fws[i], 40, 20);
    }
    fdk_widget_frame(win);
    rect_of(fws[0], "F0");
    rect_of(fws[3], "F3 (wrapped row 2)");

    /* 4. scrolled container with a tall child */
    fdk_widget *sc = fdk_widget_add(root, FDK_W_CONTAINER);
    fdk_widget_set_scrolled(sc, true);
    fdk_widget_set_size(sc, 200, 50);
    fdk_widget *tall = fdk_widget_add(sc, FDK_W_TEXTVIEW);
    fdk_widget_set_text(tall, "one\ntwo\nthree\nfour\nfive\nsix");
    fdk_widget_frame(win);
    rect_of(sc, "scrolled viewport");
    rect_of(tall, "tall content");
    printf("scroll_max=%d\n", fdk_widget_scroll_max(sc));
    /* wheel scrolling actually moves the content */
    fdk_event mv = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
    mv.as.motion.x = 100;
    mv.as.motion.y = 350;
    fdk_widget_dispatch(win, &mv);
    fdk_event wv = { .type = FDK_EVENT_POINTER_WHEEL, .window = win };
    wv.as.wheel.dy = 2;
    fdk_widget_dispatch(win, &wv);
    fdk_widget_set_scroll(sc, 40); /* public; clamped to [0, max] */
    printf("set_scroll(40) accepted\n");
    fdk_canvas_write_ppm(fdk_window_canvas(win), probe_path("layout_probe.ppm"));
    /* More bytes need not mean more pixels. In the fixture C is
     * wider than y, and the widest line is the second one. */
    fdk_widget_set_text(tall, "yyyy\nCCC");
    fdk_widget_frame(win);
    rect_of(tall, "variable advances");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
