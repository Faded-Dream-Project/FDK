/*
 * perf_scene — a retained scene graph under load: N nodes (rectangles,
 * circles and stroked paths) moving in a window, presented for a number
 * of frames through the canvas, or through GL when the window has a
 * context (FDK_RENDER=gpu). Reports the frames per second, the pixels
 * presented per frame on average (a changed node presents only its two
 * places) and which path drew the frames; with GL it also names the
 * renderer, so a software renderer (llvmpipe under Xvfb) is reported as
 * what it is. The numbers say nothing about a hardware GPU.
 *
 * On Wayland a compositor shows a window only after its first
 * configure and answers every frame with a callback; the backend keeps
 * a frame presented before the configure and queues one presented
 * while a callback is owed. A loop that never processes an event would
 * present into the void: nothing drawn, the path left the CPU's and
 * the timings zero. So after every present the benchmark waits, without
 * presenting again, until nothing is pending: on Wayland the rate it
 * reports is the rate the compositor shows frames at (its refresh, at
 * most; pacing=frame-callback), on X11 nothing is ever pending and the
 * loop measures the drawing alone (pacing=none).
 */
#include "args.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NODES 400
#define BG 0xff14141eu

/* let the frame just presented be shown before the next one: the
 * events of the wayland backend are processed here (the configure, the
 * frame callbacks), nothing else is drawn */
static int settle(fdk_window *win)
{
    fdk_event ev;
    int waited = 0;
    while (fdk_window_frame_pending(win) && waited < 2000) {
        fdk_wait_event(&ev, 16);
        waited += 16;
    }
    return waited;
}

static const fdk_color colours[] = { 0xffe0533fu, 0xff3fd068u, 0xff4f9deau, 0xffc8a44du,
                                     0xffb06adbu, 0xff6ad4c8u };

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
    int x, y, w, h;
    fdk_window_content_rect(win, &x, &y, &w, &h);
    fdk_scene *sc = fdk_scene_create();
    fdk_scene_set_background(sc, BG);
    fdk_node *nodes[NODES];
    double px[NODES], py[NODES], vx[NODES], vy[NODES];
    srand(7);
    for (int i = 0; i < NODES; i++) {
        px[i] = 20 + (rand() % (w - 40));
        py[i] = 20 + (rand() % (h - 40));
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
    /* every node moving: more changed places than the damage list holds,
     * so every frame is whole; then 20 moving nodes: partial frames */
    bool paced = fdk_window_frame_pending(win) || strcmp(fdk_backend_name(), "wayland") == 0;
    for (int pass = 0; pass < 2; pass++) {
        int moving = pass == 0 ? NODES : 20;
        unsigned long presented = 0;
        double start = fdk_time_ms();
        fdk_window_present(win); /* the first, whole frame */
        settle(win);             /* shown: the configure answered, the callback back */
        double first = fdk_time_ms() - start;
        for (int f = 0; f < frames; f++) {
            for (int i = 0; i < moving; i++) {
                px[i] += vx[i];
                py[i] += vy[i];
                if (px[i] < 20 || px[i] > w - 20)
                    vx[i] = -vx[i];
                if (py[i] < 20 || py[i] > h - 20)
                    vy[i] = -vy[i];
                if (i % 3 == 1)
                    fdk_node_set_rect(nodes[i], px[i] - 20, py[i] - 14, 40, 28, 8, colours[i % 6]);
                else if (i % 3 == 2)
                    fdk_node_set_circle(nodes[i], px[i], py[i], 16, colours[i % 6]);
            }
            fdk_window_present(win);
            settle(win);
            presented += fdk_window_last_present_pixels(win);
        }
        double ms = fdk_time_ms() - start - first;
        printf("perf: scene nodes=%d moving=%d frames=%d fps=%.1f first_frame_ms=%.1f "
               "avg_present_pixels=%lu path=%s renderer=%s pacing=%s\n",
               NODES, moving, frames, ms > 0 ? frames * 1000.0 / ms : 0.0, first,
               frames ? presented / (unsigned long)frames : 0,
               fdk_scene_last_path(sc) == FDK_SCENE_GPU ? "gpu" : "cpu", renderer,
               paced ? "frame-callback" : "none");
    }
    fdk_window_destroy(win);
    fdk_scene_destroy(sc);
    fdk_shutdown();
    return 0;
}
