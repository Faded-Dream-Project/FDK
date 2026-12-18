/*
 * controls_probe — C's test driver: slider (range, drag, keys),
 * progress (determinate + indeterminate), spin (steppers), combo
 * (open signal), switch, separator, group box, status bar, toolbar,
 * expander, link, tooltip.
 */
#include <stdio.h>
#include <string.h>
#include "fdk/fdk.h"
#include "probe_path.h"
static int slider_changes, combo_menu, activated, switch_changes;
static void on_sl(fdk_widget *w, void *u)
{
    (void)u;
    slider_changes++;
    (void)w;
}
static void on_cb(fdk_widget *w, int item, void *u)
{
    (void)w; (void)u;
    combo_menu = item;
}
static void on_act(fdk_widget *w, void *u)
{
    (void)w; (void)u;
    activated++;
}
static void on_sw(fdk_widget *w, void *u)
{
    (void)w; (void)u;
    switch_changes++;
}
int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 500, .height = 400, .title = "C",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 0, 4);

    /* slider */
    fdk_widget *sl = fdk_widget_add(root, FDK_W_SLIDER);
    fdk_widget_slider_set_range(sl, 0, 100);
    fdk_widget_set_value(sl, 25);
    fdk_widget_handlers hs = { .on_change = on_sl };
    fdk_widget_set_handlers(sl, &hs, NULL);
    fdk_widget_frame(win); /* layout before the interactions */
    printf("slider value=%.0f\n", fdk_widget_value(sl));
    /* drag: press at 50% then motion */
    fdk_event press = { .type = FDK_EVENT_POINTER_BUTTON, .window = win };
    press.as.button.x = 250;
    press.as.button.y = 12;
    press.as.button.button = 1;
    press.as.button.down = true;
    fdk_widget_dispatch(win, &press);
    { int qx, qy, qw, qh;
      fdk_widget_rect(sl, &qx, &qy, &qw, &qh);
      (void)qw; (void)qh; }
    fdk_event mv = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
    mv.as.motion.x = 450;
    mv.as.motion.y = 12;
    fdk_widget_dispatch(win, &mv);
    printf("slider after drag=%.0f changes=%d\n", fdk_widget_value(sl),
           slider_changes);
    press.as.button.down = false;
    fdk_widget_dispatch(win, &press);

    /* progress */
    fdk_widget *pg = fdk_widget_add(root, FDK_W_PROGRESS);
    fdk_widget_set_progress(pg, 0.5);
    printf("progress=%.2f\n", fdk_widget_value(pg));
    fdk_widget_set_indeterminate(pg, true);

    /* spin */
    fdk_widget *sp = fdk_widget_add(root, FDK_W_SPIN);
    fdk_widget_spin_set_range(sp, 0, 10);
    fdk_widget_set_value(sp, 5);
    fdk_widget_handlers hp = { .on_change = on_sl };
    fdk_widget_set_handlers(sp, &hp, NULL);
    /* click the + stepper (right column, top half) */
    int sx, sy, sw, sh;
    fdk_widget_rect(sp, &sx, &sy, &sw, &sh);
    press.as.button.x = sx + sw - 10;
    press.as.button.y = sy + 4;
    press.as.button.down = true;
    fdk_widget_dispatch(win, &press);
    press.as.button.down = false;
    fdk_widget_dispatch(win, &press);
    printf("spin after +=%.0f changes=%d\n", fdk_widget_value(sp),
           slider_changes);

    /* combo */
    fdk_widget *cb = fdk_widget_add(root, FDK_W_COMBO);
    fdk_widget_handlers hc = { .on_menu = on_cb, .on_activate = on_act };
    fdk_widget_set_handlers(cb, &hc, NULL);
    fdk_widget_set_text(cb, "Choose...");
    /* click opens */
    int cx, cy, cw2, ch2;
    fdk_widget_rect(cb, &cx, &cy, &cw2, &ch2);
    press.as.button.x = cx + 10;
    press.as.button.y = cy + 10;
    press.as.button.down = true;
    fdk_widget_dispatch(win, &press);
    printf("combo opened signal item=%d\n", combo_menu);
    press.as.button.down = false;
    fdk_widget_dispatch(win, &press);

    /* switch */
    fdk_widget_frame(win); /* relayout with everything added */
    fdk_widget *sw2 = fdk_widget_add(root, FDK_W_SWITCH);
    fdk_widget_frame(win);
    fdk_widget_handlers hw = { .on_change = on_sw };
    fdk_widget_set_handlers(sw2, &hw, NULL);
    press.as.button.x = 20;
    press.as.button.y = 300;
    press.as.button.down = true;
    int x, y, w3, h3;
    fdk_widget_rect(sw2, &x, &y, &w3, &h3);
    press.as.button.x = x + 10;
    press.as.button.y = y + 10;
    fdk_widget_dispatch(win, &press);
    printf("switch=%d changes=%d\n", fdk_widget_checked(sw2),
           switch_changes);

    /* separator, groupbox+child, statusbar, toolbar, expander, link */
    fdk_widget *sep = fdk_widget_add(root, FDK_W_SEPARATOR);
    (void)sep;
    fdk_widget *gb = fdk_widget_add(root, FDK_W_GROUPBOX);
    fdk_widget_set_text(gb, "Options");
    fdk_widget_set_size(gb, 200, 60);
    fdk_widget *gb_label = fdk_widget_add(gb, FDK_W_LABEL);
    fdk_widget_set_text(gb_label, "inside the box");
    fdk_widget *st = fdk_widget_add(root, FDK_W_STATUSBAR);
    fdk_widget_set_text(st, "Ready");
    fdk_widget *tb = fdk_widget_add(root, FDK_W_TOOLBAR);
    (void)fdk_widget_toolbar_item_add(tb, "New");
    (void)fdk_widget_toolbar_item_add(tb, "Open");
    fdk_widget *ex = fdk_widget_add(root, FDK_W_EXPANDER);
    fdk_widget_set_text(ex, "Details");
    fdk_widget *ex_child = fdk_widget_add(ex, FDK_W_LABEL);
    fdk_widget_set_text(ex_child, "hidden until expanded");
    fdk_widget *lk = fdk_widget_add(root, FDK_W_LINK);
    fdk_widget_set_text(lk, "fdk.example");
    fdk_widget_set_tooltip(sl, "volume");
    printf("tooltip set\n");

    /* expander toggle */
    press.as.button.x = 5;
    fdk_widget_rect(ex, &x, &y, &w3, &h3);
    press.as.button.y = y + 5;
    press.as.button.down = true;
    fdk_widget_dispatch(win, &press);
    printf("expander=%d child visible=%d\n", fdk_widget_expanded(ex),
           fdk_widget_visible(ex_child));

    fdk_widget_frame(win);
    fdk_widget_frame(win);
    fdk_canvas_write_ppm(fdk_window_canvas(win), probe_path("controls.ppm"));
    printf("RESULT: PASS\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
