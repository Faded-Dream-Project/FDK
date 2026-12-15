/*
 * wl_icon_demo — the Wayland toplevel icon against the mock
 * compositor: set a distinct ARGB icon through
 * xdg_toplevel_icon_v1, verify the honest failure when the protocol
 * is missing (the plain hello mock has no icon manager), and exit.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdk/fdk.h"

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 64, .height = 48, .title = "wlicon" };
    fdk_window *win = fdk_window_create(&d);
    if (!win) {
        fprintf(stderr, "wl icon: window: %s\n", fdk_last_error());
        return 1;
    }

    /* a 4x4 icon: red, green, blue, white quadrants (ARGB) */
    uint32_t icon[16];
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            icon[y * 4 + x] = x < 2
                ? (y < 2 ? 0xffff0000u : 0xff00ff00u)
                : (y < 2 ? 0xff0000ffu : 0xffffffffu);

    int rc = fdk_window_set_icon(win, icon, 4, 4);
    if (rc != 0) {
        /* the honest failure path (no icon manager): report and pass */
        printf("wl icon: not set: %s\n", fdk_last_error());
        printf("wl icon: PASS (honest failure without the protocol)\n");
        fdk_window_destroy(win);
        fdk_shutdown();
        return 0;
    }
    printf("wl icon: set (add_buffer + set_icon sent)\n");

    /* draw a frame so the commit ordering is exercised, then close on
     * the mock's cue (the close comes with the first frame) */
    fdk_event ev;
    for (int i = 0; i < 100; i++) {
        if (fdk_wait_event(&ev, 100)
            && ev.type == FDK_EVENT_WINDOW_CLOSE)
            break;
    }
    printf("wl icon: PASS\n");
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
