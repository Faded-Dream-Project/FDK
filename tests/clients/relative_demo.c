/*
 * B11: relative pointer motion. The client opts in; the mock sends
 * a deterministic 120.8-fixed delta and the demo reports the
 * window-pixel result.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc d = { .width = 120, .height = 80,
                          .title = "relative" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;

    int failures = 0, got = 0;
    /* the mock needs the pointer to exist over the window: its
     * script runs when the relative pointer is requested */
    if (fdk_pointer_relative(win, true) != 0) {
        printf("relative opt-in FAILED: %s\n", fdk_last_error());
        failures++;
    }
    for (int i = 0; i < 200 && !got; i++) {
        fdk_event ev;
        if (!fdk_wait_event(&ev, 25))
            continue;
        if (ev.type == FDK_EVENT_POINTER_RELATIVE) {
            printf("rel %d %d\n", ev.as.motion.x, ev.as.motion.y);
            got++;
        }
    }
    if (!got) {
        printf("delta MISSING\n");
        failures++;
    }
    if (fdk_pointer_relative(win, false) != 0) {
        printf("relative release FAILED\n");
        failures++;
    }
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
