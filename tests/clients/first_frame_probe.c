/*
 * first_frame_probe — a frame presented before the compositor's first
 * configure must not be lost. The Wayland backend may commit nothing
 * before the configure (an xdg_surface must not carry a buffer until it
 * has one), so it keeps the frame and commits it on the configure; the
 * mock compositor (tests/mock_compositor.py --scenario firstframe)
 * checks the colour of the buffer that arrives.
 *
 * The probe draws one frame and presents it at once, before it has
 * processed a single event, then only waits — it never presents again —
 * until nothing is pending. On Wayland the frame must be pending right
 * after the present and shown without another one; on X11 the present
 * itself shows the frame and nothing is ever pending. Prints RESULT
 * lines.
 */
#include <fdk/fdk.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

static void check(const char *what, int ok)
{
    printf("RESULT: %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        fails++;
}

int main(int argc, char **argv)
{
    fdk_platform platform = FDK_PLATFORM_AUTO;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--backend") && i + 1 < argc) {
            if (!strcmp(argv[i + 1], "wayland"))
                platform = FDK_PLATFORM_WAYLAND;
            else if (!strcmp(argv[i + 1], "x11"))
                platform = FDK_PLATFORM_X11;
            i++;
        }
    if (fdk_init(platform) != 0) {
        printf("RESULT: FAIL: init: %s\n", fdk_last_error());
        return 1;
    }
    bool wayland = strcmp(fdk_backend_name(), "wayland") == 0;
    fdk_window_desc d = { .width = 120, .height = 80, .title = "first frame probe",
                          .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&d);
    if (!win) {
        printf("RESULT: FAIL: no window: %s\n", fdk_last_error());
        return 1;
    }
    fdk_canvas *cv = fdk_window_canvas(win);
    fdk_canvas_clear(cv, 0xFFDC1E1Eu);
    fdk_canvas_fill_rect(cv, 10, 10, 20, 20, 0xFF2020FFu);
    printf("backend: %s\n", fdk_backend_name());
    fdk_window_present(win);
    bool pending = fdk_window_frame_pending(win);
    check("the present sent the whole canvas",
          fdk_window_last_present_pixels(win) == 120u * 80u);
    if (wayland) {
        /* nothing can be committed before the configure: the frame
         * must still be pending, kept for it */
        check("the frame presented before the configure is pending", pending);
    } else {
        printf("RESULT: SKIPPED: the pending frame is a Wayland property\n");
    }
    /* wait for the kept frame to go out and be answered, without
     * presenting again */
    fdk_event ev;
    int waited = 0;
    while (fdk_window_frame_pending(win) && waited < 5000) {
        fdk_wait_event(&ev, 50);
        waited += 50;
    }
    check("the kept frame was shown without another present",
          !fdk_window_frame_pending(win));
    fdk_window_destroy(win);
    fdk_shutdown();
    printf("RESULT: %s (%d failure(s))\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
