/*
 * B11: pointer constraints. The client locks (the cursor pinned),
 * reads the compositor's answer, releases, confines (the cursor
 * kept inside), reads it again, and releases — every state change
 * must be the compositor's own word, not the request's echo.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>

static const char *state_name(int s)
{
    return s == FDK_CONSTRAINT_LOCK ? "1 (locked)"
         : s == FDK_CONSTRAINT_CONFINE ? "2 (confined)"
                                       : "0";
}

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc d = { .width = 120, .height = 80,
                          .title = "constraint" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;

    int failures = 0;
    /* lock; the activation event must land before the state reads 1 */
    if (fdk_pointer_constraint(win, FDK_CONSTRAINT_LOCK) != 0) {
        printf("lock request FAILED\n");
        failures++;
    }
    int state = 0;
    for (int i = 0; i < 100; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 20); /* pump the activation */
        state = fdk_pointer_constraint_state(win);
        if (state)
            break;
    }
    printf("state: %s\n", state_name(state));
    if (state != FDK_CONSTRAINT_LOCK)
        failures++;
    fflush(stdout);

    /* release, then confine */
    fdk_pointer_constraint(win, FDK_CONSTRAINT_NONE);
    for (int i = 0; i < 50; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 20);
        if (!fdk_pointer_constraint_state(win))
            break;
    }
    if (fdk_pointer_constraint(win, FDK_CONSTRAINT_CONFINE) != 0) {
        printf("confine request FAILED\n");
        failures++;
    }
    state = 0;
    for (int i = 0; i < 100; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 20);
        state = fdk_pointer_constraint_state(win);
        if (state == FDK_CONSTRAINT_CONFINE)
            break;
    }
    printf("state: %s\n", state_name(state));
    if (state != FDK_CONSTRAINT_CONFINE)
        failures++;
    fflush(stdout);

    /* release: back to none */
    fdk_pointer_constraint(win, FDK_CONSTRAINT_NONE);
    for (int i = 0; i < 50; i++) {
        fdk_event ev;
        fdk_wait_event(&ev, 20);
        if (!fdk_pointer_constraint_state(win))
            break;
    }
    printf("state: %s\n", state_name(
        fdk_pointer_constraint_state(win)));
    if (fdk_pointer_constraint_state(win) != FDK_CONSTRAINT_NONE)
        failures++;

    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
