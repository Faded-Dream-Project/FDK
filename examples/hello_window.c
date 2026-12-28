/*
 * hello_window — the complete minimal FDK application.
 *
 * Opens a 640x480 window and draws the Phase 1 "it works" picture: two
 * squares, a circle, an outline and a translucent gradient strip — all with
 * the built-in CPU renderer, on X11 or Wayland. ESC or the window close
 * button quits.
 *
 * Self-tests rely on this layout being deterministic.
 */
#include "args.h"

#define COLOR_BG      FDK_RGB(0x14, 0x14, 0x1E)
#define COLOR_RED    FDK_RGB(0xE0, 0x53, 0x3F)
#define COLOR_BLUE   FDK_RGB(0x4F, 0x9D, 0xEA)
#define COLOR_GREEN  FDK_RGB(0x3F, 0xD0, 0x68)
#define COLOR_OUTLINE FDK_RGB(0x8A, 0x8A, 0x9A)
#define GRADIENT_RGB FDK_RGB(0x7A, 0x5A, 0xE0)

static void draw(fdk_window *win)
{
    fdk_canvas *cv = fdk_window_canvas(win);
    int left, top, w, h;
    fdk_window_content_rect(win, &left, &top, &w, &h);

    fdk_canvas_clear(cv, COLOR_BG);

    /* two squares */
    fdk_canvas_fill_rect(cv, left + 40, top + 40, 120, 120, COLOR_RED);
    fdk_canvas_fill_rect(cv, left + 200, top + 40, 120, 120, COLOR_BLUE);

    /* a circle */
    fdk_canvas_fill_circle(cv, left + w / 2, top + h / 2 + 60, 80, COLOR_GREEN);

    /* outline around everything */
    fdk_canvas_draw_rect(cv, left + 12, top + 12, w - 24, h - 24, COLOR_OUTLINE);

    /* translucent gradient strip along the bottom: alpha blend in action */
    int bars = 16;
    int bar_w = (w - 80) / bars;
    for (int i = 0; i < bars; i++) {
        int x = 40 + i * bar_w;
        int wi = (i == bars - 1) ? (w - 40) - x : bar_w;
        int alpha = 16 * (i + 1);
        if (alpha > 255)
            alpha = 255;
        fdk_canvas_fill_rect(cv, left + x, top + h - 60, wi, 20,
                             FDK_RGBA(0x7A, 0x5A, 0xE0, alpha));
    }
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;

    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }

    fdk_window_desc desc = {
        .width = 640,
        .height = 480,
        .title = "Hello, FDK",
        .app_id = "org.fadeddream.fdk.hello",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    if (getenv("FDK_GPU"))
        printf("gpu: %s\n", fdk_gpu_active(win) ? "active (GLX/EGL present path)"
                                                : "unavailable — CPU present path");

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        draw(win);
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        /* animate at ~60 fps when frame-limited; otherwise block for input */
        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;

        /* Drain input before drawing again, even with a high-rate mouse. */
        do {
            if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
                ev.as.key.sym == FDK_KEY_ESCAPE) {
                fdk_window_request_close(win);
                break;
            }
        } while (fdk_next_event(&ev));
    }

    if (args.dump && fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }

    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
