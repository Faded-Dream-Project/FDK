/*
 * anim_bounce — animation, double buffering and frame timing.
 *
 * Three balls bounce around the window. Physics advances by a fixed step
 * per presented frame, so `--frames N --dump out.ppm` is exactly
 * reproducible — the self-test simulates the same 60 steps in Python and
 * checks the ball pixels.
 */
#include "args.h"

#define BG        FDK_RGB(0x0E, 0x0E, 0x14)
#define BALL_RED  FDK_RGB(0xE0, 0x53, 0x3F)
#define BALL_GRN  FDK_RGB(0x3F, 0xD0, 0x68)
#define BALL_BLU  FDK_RGB(0x4F, 0x9D, 0xEA)
#define TRAIL     FDK_RGB(0x1E, 0x1E, 0x28)

typedef struct {
    int x, y;
    int vx, vy;
    int r;
    fdk_color color;
} ball;

static void step(ball *b, int w, int h)
{
    b->x += b->vx;
    b->y += b->vy;
    if (b->x < b->r) {
        b->x = b->r;
        b->vx = -b->vx;
    }
    if (b->x > w - b->r) {
        b->x = w - b->r;
        b->vx = -b->vx;
    }
    if (b->y < b->r) {
        b->y = b->r;
        b->vy = -b->vy;
    }
    if (b->y > h - b->r) {
        b->y = h - b->r;
        b->vy = -b->vy;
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
        .title = "FDK animation",
        .app_id = "org.fadeddream.fdk.anim",
        .resizable = true,
        .min_width = 320,
        .min_height = 240,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }

    ball balls[3] = {
        { .x = 100, .y = 120, .vx = 5, .vy = 7, .r = 30, .color = BALL_RED },
        { .x = 500, .y = 90, .vx = -6, .vy = 4, .r = 24, .color = BALL_GRN },
        { .x = 300, .y = 300, .vx = 4, .vy = -5, .r = 36, .color = BALL_BLU },
    };

    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        fdk_canvas *cv = fdk_window_canvas(win);
        int x, y, w, h;
        fdk_window_content_rect(win, &x, &y, &w, &h);

        for (int i = 0; i < 3; i++)
            step(&balls[i], w, h);

        fdk_canvas_clear(cv, BG);
        for (int i = 0; i < 3; i++)
            fdk_canvas_fill_circle(cv, x + balls[i].x, y + balls[i].y, balls[i].r,
                                   balls[i].color);
        fdk_window_present(win);

        if (args.frames > 0 && !args.wait_close) {
            if (--args.frames == 0)
                break;
            /* fixed 16 ms steps in selftest mode */
            if (!fdk_wait_event(&ev, 16))
                continue;
        } else if (!fdk_wait_event(&ev, -1)) {
            break;
        }

        if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
            ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
        if (ev.type == FDK_EVENT_WINDOW_RESIZE)
            continue; /* canvas already resized; keep animating */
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
