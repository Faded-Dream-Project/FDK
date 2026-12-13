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

    printf("RESULT: %s\n", fails ? "FAIL" : "PASS");
    fdk_window_destroy(child);
    fdk_window_destroy(win);
    fdk_shutdown();
    return fails != 0;
}
