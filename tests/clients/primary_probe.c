/*
 * B9 primary-selection E2E, X11 side — two processes. "hold" takes
 * BOTH selections with distinct texts; "peer" (a separate process)
 * reads both cross-process, then replaces ONLY the primary and
 * re-reads: the clipboard must still be the holder's while the
 * primary is the peer's.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 2 || fdk_init(FDK_PLATFORM_X11) != 0)
        return 2;
    fdk_window_desc d = { .width = 90, .height = 50, .title = "primary" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;

    if (strcmp(argv[1], "hold") == 0) {
        if (fdk_clipboard_set_text("holder clip text") != 0
            || fdk_primary_set_text("holder primary text") != 0) {
            printf("hold set FAILED\n");
            return 1;
        }
        printf("holding\n");
        fflush(stdout);
        /* stay alive owning both selections: the peer needs a live
         * owner to read from (and to replace the primary of) */
        fdk_event ev;
        uint64_t until = fdk_time_ms() + 6000;
        for (;;) {
            int64_t left = (int64_t)(until - fdk_time_ms());
            if (left <= 0)
                break;
            if (fdk_wait_event(&ev, (int)left)
                && ev.type == FDK_EVENT_WINDOW_CLOSE)
                break;
        }
    } else {
        char clip[256], prim[256];
        int failures = 0;
        /* cross-process reads: the other process owns both */
        if (fdk_clipboard_get_text(clip, sizeof clip, 3000) <= 0
            || strcmp(clip, "holder clip text") != 0) {
            printf("peer clip WRONG: '%s'\n", clip);
            failures++;
        } else {
            printf("peer clip: %s\n", clip);
        }
        if (fdk_primary_get_text(prim, sizeof prim, 3000) <= 0
            || strcmp(prim, "holder primary text") != 0) {
            printf("peer primary WRONG: '%s'\n", prim);
            failures++;
        } else {
            printf("peer primary: %s\n", prim);
        }
        /* replace ONLY the primary; the clipboard must not move */
        if (fdk_primary_set_text("peer primary text") != 0) {
            printf("peer primary set FAILED\n");
            failures++;
        }
        char clip2[256], prim2[256];
        if (fdk_clipboard_get_text(clip2, sizeof clip2, 3000) <= 0
            || strcmp(clip2, "holder clip text") != 0) {
            printf("after: clip WRONG (primary set touched it): '%s'\n",
                   clip2);
            failures++;
        }
        if (fdk_primary_get_text(prim2, sizeof prim2, 3000) <= 0
            || strcmp(prim2, "peer primary text") != 0) {
            printf("after: primary WRONG: '%s'\n", prim2);
            failures++;
        }
        printf("after: clip '%s' primary '%s'\n", clip2, prim2);
        printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
        fdk_window_destroy(win);
        fdk_shutdown();
        return failures ? 1 : 0;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
