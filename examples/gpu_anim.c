/*
 * gpu_anim — perf_anim through the Phase 6 OpenGL present path.
 *
 * Same three bouncing balls, same damage-driven draw code, same
 * reports — the only difference is fdk_set_gpu(1): the canvas is
 * uploaded (damage-aware) into a GL texture each frame and composited
 * by GLX/EGL. Run it next to perf_anim with FDK_SIMD/fdk_set_render_threads
 * unchanged to compare the two present paths on the same machine.
 */
#include "args.h"

#include <stdio.h>

typedef struct {
    int x, y, vx, vy, r;
    fdk_color c;
} ball;

static ball balls[3] = {
    { 100, 120, 5, 7, 30, FDK_RGB(0xE0, 0x53, 0x3F) },
    { 500, 90, -6, 4, 24, FDK_RGB(0x3F, 0xD0, 0x68) },
    { 300, 300, 4, -5, 36, FDK_RGB(0x4F, 0x9D, 0xEA) },
};

#define BG FDK_RGB(0x14, 0x14, 0x1E)

static void draw_frame(fdk_canvas *cv, bool full)
{
    int w = fdk_canvas_width(cv), h = fdk_canvas_height(cv);
    if (full) {
        fdk_canvas_clear(cv, BG);
    } else {
        for (size_t i = 0; i < sizeof(balls) / sizeof(balls[0]); i++) {
            ball *b = &balls[i];
            fdk_canvas_fill_rect(cv, b->x - b->r - 2, b->y - b->r - 2,
                                 2 * b->r + 4, 2 * b->r + 4, BG);
        }
    }
    for (size_t i = 0; i < sizeof(balls) / sizeof(balls[0]); i++) {
        ball *b = &balls[i];
        b->x += b->vx;
        b->y += b->vy;
        if (b->x - b->r < 0 || b->x + b->r > w)
            b->vx = -b->vx;
        if (b->y - b->r < 0 || b->y + b->r > h)
            b->vy = -b->vy;
        fdk_canvas_fill_circle(cv, b->x, b->y, b->r, b->c);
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

    fdk_set_gpu(1); /* GLX on X11, EGL on Wayland; CPU stays the fallback */

    fdk_window_desc desc = {
        .width = 800,
        .height = 600,
        .title = "FDK perf anim (GPU)",
        .app_id = "org.fadeddream.fdk.gpu_anim",
        .resizable = false,
        .csd = fdk_example_csd(&args),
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

    fdk_canvas *cv = fdk_window_canvas(win);
    int w = fdk_canvas_width(cv), h = fdk_canvas_height(cv);
    unsigned long full = (unsigned long)w * (unsigned long)h;

    fdk_event ev;
    int frames = 0;
    unsigned long sent_sum = 0, sent_max = 0;
    int deferred = 0;
    int cw = fdk_canvas_width(cv), ch = fdk_canvas_height(cv);
    double t0 = (double)fdk_time_ms() / 1000.0;
    /* --frames is the benchmark/self-test limit; with no limit the
     * window stays open and animates until the user closes it */
    bool limited = args.frames > 0 && !args.wait_close;
    draw_frame(cv, true); /* first frame paints everything */
    while ((!limited || frames < args.frames) && !fdk_window_should_close(win)) {
        fdk_window_present(win);
        frames++;
        unsigned long sent = fdk_window_last_present_pixels(win);
        sent_sum += sent;
        if (sent > sent_max)
            sent_max = sent;
        if (fdk_window_frame_pending(win))
            deferred++; /* this present waited for a shown frame */

        int nw = fdk_canvas_width(cv), nh = fdk_canvas_height(cv);
        bool resized = nw != cw || nh != ch;
        cw = nw;
        ch = nh;
        draw_frame(cv, resized);
        int timeout = limited ? 0 : 16;
        if (!fdk_wait_event(&ev, timeout))
            continue;
        if (ev.type == FDK_EVENT_KEY && ev.as.key.down &&
            ev.as.key.sym == FDK_KEY_ESCAPE)
            break;
    }
    double dt = (double)fdk_time_ms() / 1000.0 - t0;

    printf("perf: anim frames=%d in %.2fs (%.1f fps)\n", frames, dt,
           frames / dt);
    printf("perf: anim avg_sent=%lu px of %lu (%.1f%%), max_sent=%lu\n",
           sent_sum / (frames ? frames : 1), full,
           100.0 * (double)(sent_sum / (frames ? frames : 1)) / (double)full,
           sent_max);
    printf("perf: anim deferred_presents=%d\n", deferred);
    fflush(stdout);

    if (args.dump && fdk_canvas_write_ppm(cv, args.dump) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
