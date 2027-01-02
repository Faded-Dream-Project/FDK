/*
 * perf_scene — a retained scene graph under load: N nodes (rectangles,
 * circles and stroked paths) moving in a window, presented for a number
 * of frames through the canvas, or through GL when the window has a
 * context (FDK_RENDER=gpu). Reports the frames per second, the time the
 * drawing of one frame takes on average (apart from the pacing, with
 * the rate that drawing alone would reach), the pixels presented per
 * frame on average (a changed node presents only its two places) and
 * which path drew the frames; with GL it also names the renderer, so a
 * software renderer (llvmpipe under Xvfb) is reported as what it is.
 * The numbers say nothing about a hardware GPU.
 *
 * The window's frame clock drives the animation, as it drives any
 * animation in FDK: the nodes move once per frame, before the frame is
 * drawn, and the loop presents on the tick that follows. Under Wayland
 * a frame runs right after the compositor answered the frame before
 * (pacing=frame-callback), so the rate reported is the rate the
 * compositor shows frames at, the output's refresh at most; under X11
 * and Windows the clock runs on a timer at the estimated refresh
 * (pacing=timer). The drawing time is what the pacing leaves out: a
 * frame rate held down by the compositor says nothing about the drawing,
 * and a drawing time above the refresh interval would show as a rate
 * below it. The first frame is special on Wayland — nothing is
 * committed before the compositor's configure — and its time, from the
 * present to the compositor's answer, is reported on its own.
 */
#include "args.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NODES 400
#define BG 0xff14141eu

static const fdk_color colours[] = { 0xffe0533fu, 0xff3fd068u, 0xff4f9deau, 0xffc8a44du,
                                     0xffb06adbu, 0xff6ad4c8u };

static fdk_node *nodes[NODES];
static double px[NODES], py[NODES], vx[NODES], vy[NODES];
static int area_w, area_h, moving = NODES;

/* one step of the moving nodes: a changed node marks its two places */
static void move_nodes(void)
{
    for (int i = 0; i < moving; i++) {
        px[i] += vx[i];
        py[i] += vy[i];
        if (px[i] < 20 || px[i] > area_w - 20)
            vx[i] = -vx[i];
        if (py[i] < 20 || py[i] > area_h - 20)
            vy[i] = -vy[i];
        if (i % 3 == 1)
            fdk_node_set_rect(nodes[i], px[i] - 20, py[i] - 14, 40, 28, 8, colours[i % 6]);
        else if (i % 3 == 2)
            fdk_node_set_circle(nodes[i], px[i], py[i], 16, colours[i % 6]);
    }
}

/* the frame clock's callback: the nodes move before the frame is drawn */
static bool frame_due; /* the clock's callback ran: the frame is to be drawn */

static bool on_frame(fdk_window *win, const fdk_frame_times *times, void *user)
{
    (void)win;
    (void)times;
    (void)user;
    move_nodes();
    frame_due = true;
    return true;
}

/* the first frame on its way to the compositor: on Wayland the present
 * made before the configure is kept and committed on it, and the
 * compositor's answer to that frame ends the wait; on X11 nothing is
 * ever pending and this returns at once */
static double settle_first(fdk_window *win)
{
    double start = fdk_time_ms();
    fdk_event ev;
    int waited = 0;
    while (fdk_window_frame_pending(win) && waited < 2000) {
        fdk_wait_event(&ev, 5);
        waited += 5;
    }
    return fdk_time_ms() - start;
}

int main(int argc, char **argv)
{
    fdk_example_args args;
    if (!fdk_example_parse(&args, argc, argv))
        return 1;
    int frames = args.frames > 0 ? args.frames : 120;
    if (fdk_init(args.platform) != 0) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        return 1;
    }
    fdk_window_desc desc = { .title = "FDK scene benchmark", .width = 800, .height = 600,
                             .csd = FDK_CSD_OFF };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    int x, y;
    fdk_window_content_rect(win, &x, &y, &area_w, &area_h);
    fdk_scene *sc = fdk_scene_create();
    fdk_scene_set_background(sc, BG);
    srand(7);
    for (int i = 0; i < NODES; i++) {
        px[i] = 20 + (rand() % (area_w - 40));
        py[i] = 20 + (rand() % (area_h - 40));
        vx[i] = ((rand() % 7) - 3) * 0.75;
        vy[i] = ((rand() % 7) - 3) * 0.75;
        if (vx[i] == 0)
            vx[i] = 0.75;
        fdk_node_kind kind = i % 3 == 0 ? FDK_NODE_PATH : i % 3 == 1 ? FDK_NODE_RECT : FDK_NODE_CIRCLE;
        nodes[i] = fdk_node_create(sc, kind);
        fdk_color c = colours[i % 6];
        if (kind == FDK_NODE_RECT) {
            fdk_node_set_rect(nodes[i], px[i], py[i], 40, 28, 8, c);
        } else if (kind == FDK_NODE_CIRCLE) {
            fdk_node_set_circle(nodes[i], px[i], py[i], 16, c);
        } else {
            fdk_path *p = fdk_path_create();
            fdk_path_move_to(p, px[i], py[i] - 14);
            fdk_path_line_to(p, px[i] + 16, py[i] + 10);
            fdk_path_line_to(p, px[i] - 16, py[i] + 10);
            fdk_path_close(p);
            fdk_node_set_path(nodes[i], p, c, 0, 0);
            fdk_path_destroy(p);
        }
    }
    /* one layer of 20 nodes composed as a unit at half opacity, and
     * one group with a blend mode of its own */
    fdk_node *layer = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_layer(layer, true);
    fdk_node_set_opacity(layer, 0.6);
    for (int i = 0; i < 20; i++)
        fdk_node_add(layer, nodes[i]);
    fdk_node *blended = fdk_node_create(sc, FDK_NODE_GROUP);
    fdk_node_set_blend(blended, FDK_BLEND_PLUS);
    for (int i = 20; i < 40; i++)
        fdk_node_add(blended, nodes[i]);
    fdk_window_set_scene(win, sc);

    const char *renderer = "none";
    const unsigned char *(*get_string)(unsigned) =
        (const unsigned char *(*)(unsigned))fdk_window_gl_proc(win, "glGetString");
    if (get_string && fdk_gpu_active(win)) {
        const unsigned char *r = get_string(0x1F01 /* GL_RENDERER */);
        if (r)
            renderer = (const char *)r;
    }
    const char *pacing = strcmp(fdk_backend_name(), "wayland") == 0 ? "frame-callback" : "timer";
    fdk_event ev;
    /* every node moving: more changed places than the damage list holds,
     * so every frame is whole; then 20 moving nodes: partial frames */
    for (int pass = 0; pass < 2; pass++) {
        moving = pass == 0 ? NODES : 20;
        unsigned long presented = 0;
        double start = fdk_time_ms();
        fdk_window_present(win); /* the first, whole frame */
        double first = settle_first(win);
        uint64_t clock = fdk_window_add_frame_callback(win, on_frame, NULL);
        double draw_ms = 0;
        int shown = 0, missed = 0;
        for (int f = 0; f < frames; f++) {
            /* the clock wakes the loop with a tick once the frame's
             * callback ran; a compositor that answers nothing for two
             * seconds is counted as a missed frame and the clock goes on
             * at the refresh rate by itself. A tick of another timer (or
             * an input or platform event) is not a frame: the frame is
             * still due */
            if (!fdk_wait_event(&ev, 2000)) {
                missed++;
                continue;
            }
            if (ev.type != FDK_EVENT_TICK || !frame_due) {
                f--;
                continue;
            }
            frame_due = false;
            double t0 = fdk_time_us() / 1000.0;
            fdk_window_present(win);
            draw_ms += fdk_time_us() / 1000.0 - t0;
            presented += fdk_window_last_present_pixels(win);
            shown++;
        }
        fdk_window_remove_frame_callback(win, clock);
        double ms = fdk_time_ms() - start - first;
        fdk_frame_times times;
        int have_times = fdk_window_frame_times(win, &times);
        double draw_avg = shown ? draw_ms / shown : 0;
        printf("perf: scene nodes=%d moving=%d frames=%d fps=%.1f "
               "draw_ms=%.3f draw_fps=%.1f first_frame_ms=%.1f "
               "avg_present_pixels=%lu path=%s renderer=%s pacing=%s refresh_hz=",
               NODES, moving, frames, ms > 0 ? shown * 1000.0 / ms : 0.0, draw_avg,
               draw_avg > 0 ? 1000.0 / draw_avg : 0.0, first,
               shown ? presented / (unsigned long)shown : 0,
               fdk_scene_last_path(sc) == FDK_SCENE_GPU ? "gpu" : "cpu", renderer, pacing);
        if (have_times == 1 && times.refresh_interval_us > 0)
            printf("%.2f", 1e6 / (double)times.refresh_interval_us);
        else
            printf("unknown");
        if (missed)
            printf(" missed=%d", missed);
        printf("\n");
    }
    fdk_window_destroy(win);
    fdk_scene_destroy(sc);
    fdk_shutdown();
    return 0;
}
