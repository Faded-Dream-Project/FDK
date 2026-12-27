/*
 * B11: multiple seats. The mock advertises two wl_seat globals and
 * drives both pointers; the client reports the seat count and each
 * event's seat tag exactly.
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
    fdk_window_desc d = { .width = 140, .height = 90,
                          .title = "seats" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;
    printf("seats: %d\n", fdk_input_seat_count());
    fflush(stdout);

    int failures = 0, seen = 0;
    /* seat 0: enter(800) + motion(1200); seat 1: enter(810) +
     * motion(1201) + button(811/1202) */
    for (int i = 0; i < 400 && seen < 5; i++) {
        fdk_event ev;
        if (!fdk_wait_event(&ev, 25))
            continue;
        switch (ev.type) {
        case FDK_EVENT_POINTER_MOTION:
            printf("motion %u seat %u\n", ev.time, ev.seat);
            seen++;
            break;
        case FDK_EVENT_POINTER_BUTTON:
            printf("button %u seat %u\n", ev.time, ev.seat);
            seen++;
            break;
        default:
            break;
        }
    }
    if (seen < 5) {
        printf("events MISSING (%d seen)\n", seen);
        failures++;
    }
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
