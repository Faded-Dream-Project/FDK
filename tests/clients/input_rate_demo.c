/*
 * B11: high-rate input and gesture cancellation. The mock sends a
 * 100-motion burst in one batch (none may be dropped or coalesced),
 * then a two-finger pinch that is CANCELLED mid-gesture — the
 * contacts report FDK_CONTACT_CANCEL and the gesture recognizer
 * gets a zeroed GESTURE with cancelled set.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc d = { .width = 160, .height = 80,
                          .title = "inputrate" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;
    printf("inputrate up\n");
    fflush(stdout);

    int motions = 0, begins = 0, updates = 0, cancels = 0;
    bool gesture_cancelled = false, gesture_moved = false;
    /* the burst + the touch phases; the loop ends when the last
     * cancel lands */
    for (int i = 0; i < 600; i++) {
        fdk_event ev;
        if (!fdk_wait_event(&ev, 25)) {
            if (cancels)
                break; /* the flow finished */
            continue;
        }
        switch (ev.type) {
        case FDK_EVENT_POINTER_MOTION:
            motions++;
            break;
        case FDK_EVENT_TOUCH:
            if (ev.as.touch.phase == FDK_CONTACT_BEGIN)
                begins++;
            else if (ev.as.touch.phase == FDK_CONTACT_UPDATE)
                updates++;
            else if (ev.as.touch.phase == FDK_CONTACT_CANCEL)
                cancels++;
            break;
        case FDK_EVENT_GESTURE:
            if (ev.as.gesture.cancelled)
                gesture_cancelled = true;
            else
                gesture_moved = true;
            break;
        default:
            break;
        }
    }
    printf("motions: %d\n", motions);
    printf("touches: %d begin, %d update\n", begins, updates);
    printf("cancels: %d\n", cancels);
    printf("gesture %s%s\n", gesture_moved ? "moved " : "",
           gesture_cancelled ? "cancelled" : "");

    int failures = 0;
    failures += motions != 101; /* 100 burst + the enter's */
    failures += !(begins == 2 && updates == 2);
    failures += cancels != 2;
    failures += !(gesture_moved && gesture_cancelled);
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
