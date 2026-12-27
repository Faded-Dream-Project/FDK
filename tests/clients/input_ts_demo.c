/*
 * B11: input timestamps + serials. The mock sends deterministic
 * times and serials; the demo reports each input event's time and
 * serial exactly as it observed them.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <string.h>

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc d = { .width = 120, .height = 80,
                          .title = "inputts" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;
    printf("inputts up\n");
    fflush(stdout);

    int failures = 0;
    int seen = 0;
    /* the mock's script: enter(777) motion(t1111) down(778/1112)
     * up(779/1113) then the keyboard: key(781/1114) */
    for (int i = 0; i < 400 && seen < 5; i++) {
        fdk_event ev;
        if (!fdk_wait_event(&ev, 25))
            continue;
        switch (ev.type) {
        case FDK_EVENT_POINTER_MOTION:
            printf("motion %u %u\n", ev.time, ev.serial);
            seen++;
            break;
        case FDK_EVENT_POINTER_BUTTON:
            printf("button %u %u\n", ev.time, ev.serial);
            seen++;
            break;
        case FDK_EVENT_KEY:
            printf("key %u %u\n", ev.time, ev.serial);
            seen++;
            break;
        default:
            break;
        }
    }
    /* five events expected: the enter's synthetic motion, the real
     * motion, two buttons, one key */
    if (seen < 5) {
        printf("events MISSING (%d seen)\n", seen);
        failures++;
    }
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
