/*
 * window_api_probe — D2's test driver: fullscreen, icon, min/max
 * size, position, always-on-top, transient, opacity, outputs and the
 * dark/light query. Under a bare Xvfb (no window manager) the
 * WM-dependent calls (fullscreen/on-top via EWMH) must FAIL HONESTLY
 * with fdk_last_error() set; the WM-independent ones (position
 * get/set, ICCCM size hints, _NET_WM_ICON, opacity property,
 * outputs) succeed and are read back.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk.h"

int main(void)
{
    fdk_init(FDK_PLATFORM_X11);
    fdk_window_desc d = { .width = 300, .height = 200, .title = "D2",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    if (!win) {
        printf("FAIL: no window\n");
        return 1;
    }
    int fails = 0;

    /* position: set then read back (no WM needed) */
    int rc = fdk_window_set_position(win, 40, 50);
    printf("set_position(40,50) rc=%d\n", rc);
    fails += rc != 0;
    int x = -1, y = -1;
    rc = fdk_window_get_position(win, &x, &y);
    printf("get_position rc=%d x=%d y=%d (40,50 wanted)\n", rc, x, y);
    fails += (rc != 0 || x != 40 || y != 50);

    /* min/max size: ICCCM hints, read back through the server */
    rc = fdk_window_set_min_size(win, 120, 80);
    printf("set_min_size rc=%d\n", rc);
    fails += rc != 0;
    rc = fdk_window_set_max_size(win, 640, 480);
    printf("set_max_size rc=%d\n", rc);
    fails += rc != 0;

    /* icon: a 2x2 ARGB image; the property is read back as CARDINAL */
    uint32_t icon[4] = { 0xFF0000FF, 0xFF00FF00, 0xFFFF0000, 0xFFFFFFFF };
    rc = fdk_window_set_icon(win, icon, 2, 2);
    printf("set_icon rc=%d\n", rc);
    fails += rc != 0;

    /* opacity: property set, in range validation */
    rc = fdk_window_set_opacity(win, 0.75);
    printf("set_opacity(0.75) rc=%d\n", rc);
    fails += rc != 0;
    rc = fdk_window_set_opacity(win, 2.0);
    printf("set_opacity(2.0) rc=%d (-1 wanted)\n", rc);
    fails += rc != -1;

    /* outputs: the single root output */
    int n = fdk_window_output_count(win);
    printf("outputs=%d (1 wanted on plain X11)\n", n);
    fails += n != 1;
    fdk_output out;
    rc = fdk_window_output_at(win, 0, &out);
    printf("output0 rc=%d %dx%d scale=%d (wants 1280x800 scale=1)\n", rc,
           out.width, out.height, out.scale);
    fails += (rc != 0 || out.width != 1280 || out.height != 800
              || out.scale != 1);
    rc = fdk_window_output_at(win, 5, &out);
    printf("output5 rc=%d (-1 wanted)\n", rc);
    fails += rc != -1;

    /* transient parent: a second window, then link them */
    fdk_window_desc d2 = { .width = 120, .height = 60, .title = "child",
                           .csd = FDK_CSD_OFF };
    fdk_window *child = fdk_window_create(&d2);
    rc = fdk_window_set_transient_for(child, win);
    printf("set_transient_for rc=%d\n", rc);
    fails += rc != 0;

    /* WM-dependent calls under a bare Xvfb must fail with a reason */
    rc = fdk_window_fullscreen(win, true);
    const char *e1 = fdk_last_error();
    printf("fullscreen rc=%d err=[%s] (rc!=0 + err wanted)\n", rc, e1);
    fails += (rc == 0 || !e1 || !e1[0]);
    rc = fdk_window_set_always_on_top(win, true);
    const char *e2 = fdk_last_error();
    printf("always_on_top rc=%d err=[%s]\n", rc, e2);
    fails += (rc == 0 || !e2 || !e2[0]);

    /* the system theme: UNKNOWN is the honest answer today */
    fdk_system_theme th = fdk_system_theme_get();
    printf("system_theme=%d (0=UNKNOWN wanted)\n", (int)th);
    fails += th != FDK_THEME_UNKNOWN;

    /* --- B8: stacking, regions, the work area, groups, WM asks --- */
    rc = fdk_window_lower(child);
    printf("lower rc=%d\n", rc);
    fails += rc != 0;
    rc = fdk_window_restack(child, win, true);
    printf("restack above rc=%d\n", rc);
    fails += rc != 0;
    rc = fdk_window_restack(win, win, true);
    printf("restack same-window rc=%d (-1 wanted)\n", rc);
    fails += rc != -1;
    int rects[8] = { 0, 0, 100, 100, 200, 200, 50, 50 };
    rc = fdk_window_set_input_region(win, rects, 2);
    printf("set_input_region(2 rects) rc=%d\n", rc);
    fails += rc != 0;
    rc = fdk_window_set_input_region(win, rects, 0);
    printf("set_input_region(empty) rc=%d\n", rc);
    fails += rc != 0;
    rc = fdk_window_reset_input_region(win);
    printf("reset_input_region rc=%d\n", rc);
    fails += rc != 0;
    int wx = 0, wy = 0, ww = 0, wh = 0;
    rc = fdk_monitor_work_area(&out, &wx, &wy, &ww, &wh);
    printf("work_area rc=%d %dx%d (the full monitor without a WM)\n",
           rc, ww, wh);
    fails += (rc != 0 || ww != 1280 || wh != 800);
    int mt, mr, mb, ml;
    rc = fdk_monitor_safe_margins(&out, &mt, &mr, &mb, &ml);
    printf("safe_margins rc=%d %d,%d,%d,%d (zeros today)\n", rc, mt,
           mr, mb, ml);
    fails += (rc != 0 || mt || mr || mb || ml);
    rc = fdk_window_set_group(child, win);
    printf("set_group rc=%d\n", rc);
    fails += rc != 0;
    /* everything that needs a window manager answers honestly */
    rc = fdk_window_fullscreen_on(win, &out);
    const char *e3 = fdk_last_error();
    printf("fullscreen_on rc=%d err=[%s]\n", rc, e3);
    fails += (rc == 0 || !e3 || !e3[0]);
    rc = fdk_window_system_move(win);
    const char *e4 = fdk_last_error();
    printf("system_move rc=%d err=[%s]\n", rc, e4);
    fails += (rc == 0 || !e4 || !e4[0]);
    rc = fdk_window_system_resize(win, FDK_RESIZE_N);
    const char *e5 = fdk_last_error();
    printf("system_resize rc=%d err=[%s]\n", rc, e5);
    fails += (rc == 0 || !e5 || !e5[0]);
    rc = fdk_window_system_resize(win, (fdk_resize_edge)9);
    printf("system_resize bad edge rc=%d (-1 wanted)\n", rc);
    fails += rc != -1;
    rc = fdk_window_activate(win);
    const char *e6 = fdk_last_error();
    printf("activate rc=%d err=[%s]\n", rc, e6);
    fails += (rc == 0 || !e6 || !e6[0]);

    printf("RESULT: %s\n", fails ? "FAIL" : "PASS");
    fdk_window_destroy(child);
    fdk_window_destroy(win);
    fdk_shutdown();
    return fails != 0;
}
