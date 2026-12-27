/*
 * B12: fractional scale. The mock prefers 1.5 (scale120 = 180), the
 * window's canvas must grow to exactly logical x 1.5 with the
 * viewport mapping it back; then the mock prefers 2.0 live and the
 * canvas must re-buffer to 2x. A red rectangle at content (10..30)
 * must land at the buffer position the scale dictates — the
 * sharpness check, not just the dimensions.
 */
#include "../../include/fdk/fdk.h"
#include <stdio.h>

int main(void)
{
    if (fdk_init(FDK_PLATFORM_WAYLAND) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 2;
    }
    fdk_window_desc d = { .width = 100, .height = 80,
                          .title = "fractional" };
    fdk_window *win = fdk_window_create(&d);
    if (!win)
        return 2;
    fdk_ime_enable(win);
    fdk_ime_set_surrounding(win,"aéz",3,1);
    fdk_ime_set_cursor_rect(win,60,30,3,18);
    printf("fractional up\n");
    fflush(stdout);

    int failures = 0, printed = 0;
    bool tiled=false,untiled=false,monitor=false,removed=false;
    int last_w = 0, step = 0;
    int seen[3] = {0};
    for (int i = 0; i < 600; i++) {
        fdk_event ev;
        bool got = fdk_wait_event(&ev, 25);
        if (got && ev.type==FDK_EVENT_WINDOW_STATE) {
            if (ev.as.state.flags&FDK_STATE_TILED) tiled=true;
            else if (tiled) untiled=true;
        }
        if (got && ev.type==FDK_EVENT_MONITORS_CHANGED) {
            if (fdk_window_output_count(win)==2) monitor=true;
            if (fdk_window_output_count(win)==1 && fdk_window_on_output(win,0))
                removed=true;
        }
        int mask = fdk_window_on_output(win,0) + 2*fdk_window_on_output(win,1);
        if (step < 3 && mask > 0 && (!step || seen[step-1] != mask))
            seen[step++] = mask;
        if (!got) {
            if (printed >= 2)
                break;
            /* keep frames flowing: the mock counts commits before it
             * changes the preferred scale, and the wl backend only
             * re-exposes on the resize the change triggers */
            fdk_canvas_fill_rect(fdk_window_canvas(win),0,0,1,1,FDK_RGB(240,240,240));
            fdk_window_present(win);
            continue;
        }
        if (ev.type != FDK_EVENT_WINDOW_EXPOSE)
            continue;
        /* the canvas size follows the preferred fractional scale:
         * 100x80 logical -> 150x120 at 1.5, 200x160 at 2.0 */
        fdk_canvas *cv = fdk_window_canvas(win);
        int w = fdk_canvas_width(cv), h = fdk_canvas_height(cv);
        bool changed = w != last_w;
        if (changed) {
            last_w = w;
            printed++;
        }
        if (changed && fdk_window_set_blur(win,1,2,printed==1 ? 30 : 0,
                                            printed==1 ? 20 : 0)) failures++;
        fdk_canvas_clear(cv, FDK_RGB(240, 240, 240));
        /* the pattern: red at CONTENT (10..30) x (10..30) — the
         * buffer position it lands at is the scale's own doing */
        int pos = w / 10;
        fdk_canvas_fill_rect(cv, pos, pos, 2*pos, 2*pos, FDK_RGB(220, 30, 30));
        fdk_window_present(win);
        if (changed) {
            printf("scale: %.3f canvas: %dx%d\n",
                   fdk_window_scale(win), w, h);
            fflush(stdout);
        }
    }
    if (!tiled || !untiled || !monitor || !removed) failures++;
    printf("membership: %d %d %d\n", seen[0], seen[1], seen[2]);
    if (printed < 2) {
        printf("scale changes MISSING (%d)\n", printed);
        failures++;
    }
    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    fdk_window_destroy(win);
    fdk_shutdown();
    return failures ? 1 : 0;
}
