/*
 * B8 occlusion E2E. Wayland: the mock compositor holds the first
 * frame callback; the client must report occlusion=1 after the
 * silence window, then occlusion=0 when its next present is answered.
 * X11: the suite unmaps and remaps the window through x11_helper and
 * the same lines must appear.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    fdk_platform platform = FDK_PLATFORM_X11;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--backend") && i + 1 < argc
            && !strcmp(argv[i + 1], "wayland"))
            platform = FDK_PLATFORM_WAYLAND;
        /* --wait-close / --dump: accepted, unused here */
    }
    if (fdk_init(platform) != 0) {
        printf("FAIL: init %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 200, .height = 100,
                          .title = "occlusion probe" };
    fdk_window *win = fdk_window_create(&d);
    if (!win) {
        printf("FAIL: no window\n");
        return 1;
    }
    fdk_canvas *cv = fdk_window_canvas(win);
    if (cv)
        fdk_canvas_clear(cv, FDK_RGB(48, 48, 56));
    fdk_window_present(win);

    bool saw_occluded = false, saw_recovered = false;
    fdk_event ev;
    for (int waited = 0; waited < 6000; waited += 100) {
        if (!fdk_wait_event(&ev, 100))
            continue;
        if (ev.type == FDK_EVENT_WINDOW_CLOSE)
            break;
        if (ev.type == FDK_EVENT_WINDOW_EXPOSE) {
            /* the first configure arrives this way: redraw */
            cv = fdk_window_canvas(win);
            if (cv)
                fdk_canvas_clear(cv, FDK_RGB(48, 48, 56));
            fdk_window_present(win);
        }
        if (ev.type == FDK_EVENT_WINDOW_OCCLUSION) {
            printf("occlusion=%d\n", ev.as.occlusion.occluded ? 1 : 0);
            fflush(stdout);
            if (ev.as.occlusion.occluded) {
                saw_occluded = true;
                /* a real app re-presents after a stall; on the mock
                 * this commit is what ends the hold */
                fdk_window_present(win);
            } else if (saw_occluded) {
                /* the map at creation also reports occlusion=0;
                 * only a recovery after a real occlusion counts */
                saw_recovered = true;
                break;
            }
        }
    }
    printf("RESULT: %s\n",
           (saw_occluded && saw_recovered) ? "PASS" : "FAIL");
    fdk_window_destroy(win);
    fdk_shutdown();
    return (saw_occluded && saw_recovered) ? 0 : 1;
}
