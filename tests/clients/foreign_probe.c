/*
 * B8 foreign-handles E2E. The suite spawns a foreign X window through
 * x11_helper --spawn-foreign and passes its id: this probe must wrap
 * it (render one frame into the adopted window), report its own
 * native id, and embed/unembed the foreign window; the suite then
 * asks the helper who the foreign window's parent is and compares.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("FAIL: init %s\n", fdk_last_error());
        return 1;
    }
    uintptr_t foreign_id = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--foreign") && i + 1 < argc)
            foreign_id = (uintptr_t)strtoull(argv[++i], NULL, 0);
    }
    if (!foreign_id) {
        printf("FAIL: no --foreign id\n");
        return 1;
    }
    fdk_window *wrapped = fdk_window_wrap_native(foreign_id);
    printf("wrap rc=%d\n", wrapped ? 0 : -1);
    fflush(stdout);
    if (!wrapped)
        return 1;
    fdk_canvas *cv = fdk_window_canvas(wrapped);
    if (cv)
        fdk_canvas_clear(cv, FDK_RGB(64, 72, 64));
    fdk_window_present(wrapped);
    printf("present ok\n");

    fdk_window_desc d = { .width = 150, .height = 80,
                         .title = "foreign probe host" };
    fdk_window *host = fdk_window_create(&d);
    if (!host) {
        printf("FAIL: no host window\n");
        return 1;
    }
    uintptr_t own_id = fdk_window_native_id(host);
    printf("native_id=%lu\n", (unsigned long)own_id);
    fflush(stdout);
    int rc = fdk_window_embed(host, foreign_id);
    printf("embed rc=%d\n", rc);
    fflush(stdout);
    /* the suite checks the parent while we are alive; hold until the
     * close event, then unembed cleanly before exit */
    /* hold for five real seconds: events would rush the loop and the
     * suite's parent query must see the embed while it is in force */
    fdk_event ev;
    uint64_t hold_until = fdk_time_ms() + 5000;
    for (;;) {
        int64_t left = (int64_t)(hold_until - fdk_time_ms());
        if (left <= 0)
            break;
        if (fdk_wait_event(&ev, (int)left)
            && ev.type == FDK_EVENT_WINDOW_CLOSE)
            break;
    }
    rc = fdk_window_unembed(host, foreign_id);
    printf("unembed rc=%d\n", rc);
    printf("RESULT: PASS\n");
    fdk_window_destroy(wrapped);
    fdk_window_destroy(host);
    fdk_shutdown();
    return 0;
}
