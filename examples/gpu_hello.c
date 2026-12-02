/*
 * gpu_hello — hello_window through the Phase 6 OpenGL present path.
 *
 * The draw code is byte-identical to hello_window's: FDK's canvas API
 * does not change on the GPU — the window presents through GLX/EGL
 * (canvas uploaded damage-aware into a texture, composited, swapped)
 * and falls back to the CPU path automatically when no context can be
 * created. fdk_set_gpu(1) before window creation is the whole switch;
 * FDK_GPU=1 in the environment does the same thing. The example prints
 * whether the GL path actually came up.
 */
#include "args.h"

#define COLOR_BG      FDK_RGB(0x14, 0x14, 0x1E)
#define COLOR_RED    FDK_RGB(0xE0, 0x53, 0x3F)
#define COLOR_BLUE   FDK_RGB(0x4F, 0x9D, 0xEA)
#define COLOR_GREEN  FDK_RGB(0x3F, 0xD0, 0x68)
#define COLOR_OUTLINE FDK_RGB(0x8A, 0x8A, 0x9A)
#define GRADIENT_RGB FDK_RGB(0x7A, 0x5A, 0xE0)

static void draw(fdk_canvas *cv)
{
    int w = fdk_canvas_width(cv);
    int h = fdk_canvas_height(cv);

    fdk_canvas_clear(cv, COLOR_BG);

    fdk_canvas_fill_rect(cv, 40, 40, 120, 120, COLOR_RED);
    fdk_canvas_fill_rect(cv, 200, 40, 120, 120, COLOR_BLUE);
    fdk_canvas_fill_circle(cv, w / 2, h / 2 + 60, 80, COLOR_GREEN);
    fdk_canvas_draw_rect(cv, 12, 12, w - 24, h - 24, COLOR_OUTLINE);

    int bars = 16;
    int bar_w = (w - 80) / bars;
    for (int i = 0; i < bars; i++) {
        int x = 40 + i * bar_w;
        int wi = (i == bars - 1) ? (w - 40) - x : bar_w;
        int alpha = 16 * (i + 1);
        if (alpha > 255)
            alpha = 255;
        fdk_canvas_fill_rect(cv, x, h - 60, wi, 20,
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

    fdk_set_gpu(1); /* the whole switch: GLX on X11, EGL on Wayland */

    fdk_window_desc desc = {
        .width = 640,
        .height = 480,
        .title = "Hello, FDK (GPU)",
        .app_id = "org.fadeddream.fdk.gpu_hello",
        .resizable = true,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    printf("gpu: %s\n",
           fdk_gpu_active(win) ? "active (GLX/EGL present path)"
                               : "unavailable — CPU present path");

    int presented = 0;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        draw(fdk_window_canvas(win));
        fdk_window_present(win);
        presented++;

        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;

        int timeout = (args.frames > 0 && !args.wait_close) ? 16 : -1;
        if (!fdk_wait_event(&ev, timeout))
            continue;

        if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
            ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }

    if (args.dump &&
        fdk_canvas_write_ppm(fdk_window_canvas(win), args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }

    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
