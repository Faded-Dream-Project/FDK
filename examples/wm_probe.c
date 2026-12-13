/*
 * wm_probe — D2's Wayland driver: creates the window, requests
 * fullscreen, min/max size and a transient parent, presents a frame
 * and closes — the mock compositor asserts the requests landed on the
 * wire. Also verifies the honest failures: position and always-on-top
 * return -1 with fdk_last_error() on Wayland.
 */
#include <stdio.h>
#include <string.h>

#include "fdk/fdk.h"

int main(void)
{
    fdk_init(FDK_PLATFORM_WAYLAND);
    fdk_window_desc d = { .width = 200, .height = 150, .title = "D2 wl",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    if (!win) {
        printf("FAIL: no window\n");
        return 1;
    }
    int fails = 0;

    /* fullscreen + min/max through xdg_toplevel */
    if (fdk_window_fullscreen(win, true) != 0)
        fails++;
    if (fdk_window_set_min_size(win, 120, 80) != 0)
        fails++;
    if (fdk_window_set_max_size(win, 400, 300) != 0)
        fails++;
    if (fdk_window_set_transient_for(child, win) != 0)
        fails++;
    printf("wl requests sent: %d fails\n", fails);

    /* the compositor-owns-it calls fail honestly */
    int rc = fdk_window_set_position(win, 10, 10);
    const char *e1 = fdk_last_error();
    printf("set_position rc=%d err=[%s]\n", rc, e1);
    fails += (rc != -1);
    rc = fdk_window_set_always_on_top(win, true);
    const char *e2 = fdk_last_error();
    printf("always_on_top rc=%d err=[%s]\n", rc, e2);
    fails += (rc != -1);

    /* outputs: the mock's single output */
    int n = fdk_window_output_count(win);
    printf("outputs=%d (1 wanted)\n", n);
    fdk_output out;
    if (fdk_window_output_at(win, 0, &out) == 0)
        printf("output0 %dx%d scale=%d\n", out.width, out.height,
               out.scale);
    else
        fails++;

    /* the main window's first frame completes the configure/ack
     * handshake; the child is created after it (a real app's pattern
     * — a dialog opens after its parent is on screen) */
    fdk_canvas *cv = fdk_window_canvas(win);
    if (cv)
        fdk_canvas_clear(cv, FDK_RGB(40, 40, 48));
    fdk_widget_frame(win);

    fdk_window_desc c = { .width = 100, .height = 50, .title = "child",
                          .csd = FDK_CSD_OFF };
    fdk_window *child = fdk_window_create(&c);
    if (!child) {
        printf("FAIL: no child window\n");
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    if (fdk_window_set_transient_for(child, win) != 0)
        fails++;
    printf("RESULT: %s\n", fails ? "FAIL" : "PASS");
    fdk_window_destroy(child);
    fdk_window_destroy(win);
    fdk_shutdown();
    return fails != 0;
}
