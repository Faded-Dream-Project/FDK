/*
 * B8 display-reconnect E2E. The suite kills the X server under this
 * probe: it must report display-lost, then display-regained once the
 * next server generation answers, and redraw through the EXPOSE that
 * follows. Exits cleanly after the regained frame.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    fdk_platform platform = FDK_PLATFORM_X11;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--backend") && i + 1 < argc
            && !strcmp(argv[i + 1], "wayland"))
            platform = FDK_PLATFORM_WAYLAND;
    }
    if (fdk_init(platform) != 0) {
        printf("FAIL: init %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc d = { .width = 160, .height = 90,
                          .title = "reconnect probe" };
    fdk_window *win = fdk_window_create(&d);
    if (!win) {
        printf("FAIL: no window\n");
        return 1;
    }
    fdk_canvas *cv = fdk_window_canvas(win);
    if (cv)
        fdk_canvas_clear(cv, FDK_RGB(52, 52, 64));
    fdk_window_present(win);

    bool lost = false, regained = false, drew = false;
    fdk_event ev;
    for (int waited = 0; waited < 20000; waited += 100) {
        if (!fdk_wait_event(&ev, 100))
            continue;
        if (ev.type == FDK_EVENT_DISPLAY_LOST) {
            printf("display-lost\n");
            fflush(stdout);
            lost = true;
        } else if (ev.type == FDK_EVENT_DISPLAY_REGAINED) {
            printf("display-regained\n");
            fflush(stdout);
            regained = true;
        } else if (ev.type == FDK_EVENT_WINDOW_EXPOSE) {
            cv = fdk_window_canvas(win);
            if (cv)
                fdk_canvas_clear(cv, FDK_RGB(52, 52, 64));
            fdk_window_present(win);
            if (regained) {
                drew = true;
                break;
            }
        } else if (ev.type == FDK_EVENT_WINDOW_CLOSE) {
            break;
        }
    }
    printf("RESULT: %s\n",
           (lost && regained && drew) ? "PASS" : "FAIL");
    fdk_window_destroy(win);
    fdk_shutdown();
    return (lost && regained && drew) ? 0 : 1;
}
