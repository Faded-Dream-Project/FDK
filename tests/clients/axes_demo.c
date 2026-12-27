/*
 * B11: scroll axes — the source (wheel/finger/fling) and the stop
 * that ends a smooth-scroll sequence. The mock sends a finger drag,
 * a fling and an axis_stop; the demo reports each.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc d = { .width = 140, .height = 90,
                          .title = "axes" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;
    printf("axes up\n");
    fflush(stdout);

    int failures = 0, scroll = 0, stopped = 0;
    for (int i = 0; i < 400 && (scroll < 2 || !stopped); i++) {
        fdk_event ev;
        if (!fdk_wait_event(&ev, 25))
            continue;
        if (ev.type == FDK_EVENT_SCROLL) {
            if (ev.as.scroll.stopped) {
                printf("stopped (src %u)\n", ev.as.scroll.source);
                stopped++;
            } else {
                printf("dy=%+.2f src=%u\n",
                       (double)ev.as.scroll.dy, ev.as.scroll.source);
                scroll++;
            }
        }
    }
    if (scroll < 2 || !stopped) {
        printf("events MISSING (%d scroll, %d stopped)\n", scroll,
               stopped);
        failures++;
    }
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
