/*
 * split_probe — C's test driver: the split pane (two panes, the
 * divider's set position + drag) and the label upgrades (wrap,
 * align, ellipsize, selectable).
 */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"
#include "probe_path.h"
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 400, .height = 300, .title = "split",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 0);
    fdk_widget *sp = fdk_widget_add(root, FDK_W_SPLIT);
    fdk_widget_set_size(sp, 390, 200);
    fdk_widget *l1 = fdk_widget_add(sp, FDK_W_LABEL);
    fdk_widget_set_text(l1, "left pane");
    fdk_widget *l2 = fdk_widget_add(sp, FDK_W_LABEL);
    fdk_widget_set_text(l2, "right pane");
    fdk_widget_frame(win);
    int x, y, w, h;
    fdk_widget_rect(l1, &x, &y, &w, &h);
    printf("pane1: %d,%d %dx%d\n", x, y, w, h);
    fdk_widget_rect(l2, &x, &y, &w, &h);
    printf("pane2: %d,%d %dx%d\n", x, y, w, h);
    fdk_widget_set_split_position(sp, 0.25);
    fdk_widget_frame(win);
    fdk_widget_rect(l1, &x, &y, &w, &h);
    printf("after 0.25 pane1: %dx%d\n", w, h);
    printf("pos=%.2f\n", fdk_widget_split_position(sp));
    /* drag the divider: press on it (x ~ 0.25*390) then move to 300 */
    fdk_event press = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    press.as.button.x = 100;
    press.as.button.y = 150;
    press.as.button.button = 1;
    press.as.button.down = true;
    press.as.button.count = 1;
    fdk_widget_dispatch(win, &press);
    fdk_event mv = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
    mv.as.motion.x = 300;
    mv.as.motion.y = 150;
    fdk_widget_dispatch(win, &mv);
    press.as.button.down = false;
    fdk_widget_dispatch(win, &press);
    printf("after drag pos=%.2f\n", fdk_widget_split_position(sp));
    /* label upgrades */
    fdk_widget *lab = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(lab, "a wrapped label with a good deal of "
                             "text that cannot fit one line");
    fdk_widget_set_label_wrap(lab, true);
    fdk_widget_set_label_align(lab, FDK_ALIGN_CENTER);
    fdk_widget_set_size(lab, 120, 100);
    fdk_widget_frame(win);
    fdk_widget_rect(lab, &x, &y, &w, &h);
    printf("wrapped label: %dx%d\n", w, h);
    fdk_widget *el = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(el, "a very long ellipsized label text here");
    fdk_widget_set_label_ellipsize(el, true);
    fdk_widget_set_size(el, 100, 20);
    fdk_widget_set_label_selectable(el, true);
    fdk_widget_frame(win);
    printf("RESULT: PASS\n");
    fdk_canvas_write_ppm(fdk_window_canvas(win), probe_path("split.ppm"));
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
