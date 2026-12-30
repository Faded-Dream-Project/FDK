/*
 * animation.c — the frame clock, a spring, a timeline and a vector
 * animation on one window. The frame clock drives everything: the
 * spring follows the pointer while you drag the ball (release it and
 * it settles; click elsewhere to send it there), the timeline moves a
 * dot along its keys and reverses when you click its lane, and the
 * vector player morphs a quadrilateral between two shapes. The status
 * line shows the frame counter, when the frame before reached the
 * screen and the estimated refresh interval.
 *
 *   --frames N     draw N frames and exit        --dump FILE.ppm
 */
#include <fdk/fdk.h>

#include "args.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 760
#define H 480

static fdk_font *label;
static fdk_spring spring;
static bool dragging;
static fdk_player *dot, *shape;
static double dot_pos[2], quad[8];
static bool dirty;
static fdk_frame_times last;
static int frames;

/* the spring ball's lane */
#define BALL_X 40
#define BALL_Y 60
#define BALL_W 300
#define BALL_H 200

/* the timeline lane */
#define DOT_X 380
#define DOT_Y 60
#define DOT_W 320
#define DOT_H 120

/* the vector lane */
#define QUAD_X 380
#define QUAD_Y 210
#define QUAD_W 320
#define QUAD_H 200

static void dot_step(const double *values, int n, bool finished, void *user)
{
    (void)user;
    if (n == 2) {
        dot_pos[0] = values[0];
        dot_pos[1] = values[1];
        dirty = true;
    }
    if (finished) /* back and forth */
        fdk_player_reverse(dot);
}

static void quad_step(const double *values, int n, bool finished, void *user)
{
    (void)user;
    if (n == 8) {
        memcpy(quad, values, sizeof quad);
        dirty = true;
    }
    if (finished)
        fdk_player_reverse(shape);
}

static bool on_frame(fdk_window *win, const fdk_frame_times *times, void *user)
{
    (void)win;
    (void)user;
    static int64_t last_us;
    double dt = last_us ? (double)(times->frame_time_us - last_us) / 1e6 : 0;
    last_us = times->frame_time_us;
    if (dt < 0)
        dt = 0;
    fdk_design d;
    fdk_design_current(&d);
    if (d.reduce_motion) { /* no motion: the ball sits at its target */
        spring.value = spring.target;
        spring.velocity = 0;
    } else if (dt > 0) {
        fdk_spring_step(&spring, dt);
    }
    if (!fdk_spring_settled(&spring, .01))
        dirty = true;
    last = *times;
    frames++;
    return true;
}

static fdk_window *cv_window;

static void redraw(fdk_canvas *cv)
{
    fdk_design d;
    fdk_design_current(&d);
    fdk_canvas_clear(cv, d.theme.window_bg);
    int left, top, cw, ch;
    fdk_window_content_rect(cv_window, &left, &top, &cw, &ch);
#define Y(y) ((y) + top)
    char line[160];
    char presented[48];
    if (last.presentation_time_us)
        snprintf(presented, sizeof presented, "%lld us ago",
                 (long long)(fdk_time_us() - last.presentation_time_us));
    else
        snprintf(presented, sizeof presented, "unknown");
    char refresh[32];
    if (last.refresh_interval_us)
        snprintf(refresh, sizeof refresh, "%lld us", (long long)last.refresh_interval_us);
    else
        snprintf(refresh, sizeof refresh, "unknown");
    snprintf(line, sizeof line, "frame %llu   presented %s   refresh %s",
             (unsigned long long)last.frame_counter, presented, refresh);
    fdk_canvas_draw_text(cv, label, 16, Y(22), line, -1, d.theme.text);

    /* the spring ball: its target is a ring, the ball the value */
    fdk_canvas_stroke_line(cv, BALL_X, Y(BALL_Y + BALL_H), BALL_X + BALL_W, Y(BALL_Y + BALL_H), 1,
                           d.theme.text);
    double tx = BALL_X + spring.target * BALL_W, x = BALL_X + spring.value * BALL_W;
    fdk_canvas_stroke_line(cv, tx, Y(BALL_Y + BALL_H) - 40, tx, Y(BALL_Y + BALL_H), 2, d.theme.text);
    fdk_canvas_fill_disc(cv, x, Y(BALL_Y + BALL_H) - 20, 14, d.theme.accent);
    snprintf(line, sizeof line, "spring  value %.3f  velocity %.2f  %s", spring.value,
             spring.velocity, dragging ? "(dragging)" : "");
    fdk_canvas_draw_text(cv, label, BALL_X, Y(BALL_Y + BALL_H) + 18, line, -1, d.theme.text);

    /* the timeline: the dot on its path */
    fdk_canvas_stroke_line(cv, DOT_X, Y(DOT_Y + DOT_H), DOT_X + DOT_W, Y(DOT_Y + DOT_H), 1, d.theme.text);
    for (int i = 0; i <= 10; i++)
        fdk_canvas_stroke_line(cv, DOT_X + i * DOT_W / 10.0, Y(DOT_Y + DOT_H) - 4,
                               DOT_X + i * DOT_W / 10.0, Y(DOT_Y + DOT_H), 1, d.theme.text);
    fdk_canvas_fill_disc(cv, DOT_X + dot_pos[0] * DOT_W, Y(DOT_Y + DOT_H) - dot_pos[1] * DOT_H, 8,
                         d.theme.accent);
    fdk_canvas_draw_text(cv, label, DOT_X, Y(DOT_Y + DOT_H) + 18, "timeline (click to reverse)", -1,
                         d.theme.text);

    /* the quadrilateral */
    fdk_path *p = fdk_path_create();
    fdk_path_move_to(p, QUAD_X + quad[0] * QUAD_W, Y(QUAD_Y) + quad[1] * QUAD_H);
    for (int i = 1; i < 4; i++)
        fdk_path_line_to(p, QUAD_X + quad[2 * i] * QUAD_W, Y(QUAD_Y) + quad[2 * i + 1] * QUAD_H);
    fdk_path_close(p);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, FDK_RGB(0x60, 0xc0, 0xff));
    fdk_path_destroy(p);
    fdk_canvas_draw_text(cv, label, QUAD_X, Y(QUAD_Y) + QUAD_H + 18, "vector animation", -1, d.theme.text);
#undef Y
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
        .title = "FDK animation",
        .width = W,
        .height = H,
        .app_id = "org.fadeddream.fdk.animation",
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        fprintf(stderr, "fdk: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    label = fdk_font_load_default_px(13);
    fdk_curve linear = {0, 0, 1, 1}, ease_out = {0, 0, .58, 1}, ease_in = {.42, 0, 1, 1};

    /* the spring: a bouncy response of half a second */
    fdk_spring_init(&spring, .5);
    fdk_spring_set_response(&spring, .5, .55);
    fdk_spring_target(&spring, .5);

    /* the timeline: across the lane with an ease, a hop, and back */
    double k0[2] = {0, 0}, k1[2] = {.45, 0}, k2[2] = {.5, .8}, k3[2] = {.55, 0}, k4[2] = {1, 0};
    fdk_keyframe keys[5] = {
        {0, k0, ease_out}, {.9, k1, ease_in}, {1.0, k2, ease_in}, {1.1, k3, linear}, {2.0, k4, linear},
    };
    fdk_track *track = fdk_track_timeline(keys, 5, 2);
    dot_pos[0] = 0;
    dot_pos[1] = 0;
    dot = fdk_player_new(track, win, dot_step, NULL);
    fdk_track_free(track);

    /* the quadrilateral: a kite becomes a square */
    double square[8] = {.1, .1, .9, .1, .9, .9, .1, .9};
    double kite[8] = {.5, 0, .8, .5, .5, 1, .2, .5};
    memcpy(quad, square, sizeof quad);
    track = fdk_track_tween(square, kite, 8, 1.6, ease_out);
    shape = fdk_player_new(track, win, quad_step, NULL);
    fdk_track_free(track);

    fdk_window_add_frame_callback(win, on_frame, NULL);
    fdk_player_play(dot);
    fdk_player_play(shape);

    fdk_canvas *cv = fdk_window_canvas(win);
    cv_window = win;
    redraw(cv);
    fdk_window_present(win);
    int presented = 1;
    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        if (args.frames > 0 && !args.wait_close && presented >= args.frames)
            break;
        if (!fdk_wait_event(&ev, -1)) /* the frame clock wakes the loop */
            continue;
        if (ev.type == FDK_EVENT_POINTER_BUTTON && ev.as.button.button == 1) {
            int x = ev.as.button.x, y = ev.as.button.y;
            if (ev.as.button.down) {
                if (x >= BALL_X - 20 && x <= BALL_X + BALL_W + 20 && y >= BALL_Y && y <= BALL_Y + BALL_H) {
                    dragging = true;
                    fdk_spring_target(&spring, (x - BALL_X) / (double)BALL_W);
                } else if (x >= DOT_X && x <= DOT_X + DOT_W && y >= DOT_Y && y <= DOT_Y + DOT_H) {
                    fdk_player_reverse(dot);
                } else if (x >= QUAD_X && x <= QUAD_X + QUAD_W && y >= QUAD_Y && y <= QUAD_Y + QUAD_H) {
                    fdk_player_reverse(shape);
                } else {
                    /* a click elsewhere sends the ball there */
                    fdk_spring_target(&spring, (x - BALL_X) / (double)BALL_W);
                }
            } else {
                dragging = false;
            }
            dirty = true;
        } else if (ev.type == FDK_EVENT_POINTER_MOTION && dragging) {
            fdk_spring_target(&spring, (ev.as.motion.x - BALL_X) / (double)BALL_W);
            dirty = true;
        }
        if (dirty) {
            dirty = false;
            redraw(cv);
            fdk_window_present(win);
            presented++;
        }
    }
    if (args.dump && fdk_canvas_write_ppm(cv, args.dump) != 0)
        fprintf(stderr, "fdk: could not write %s: %s\n", args.dump, fdk_last_error());
    printf("animation: %d frames, frame counter %llu, presentation %lld us, refresh %lld us\n",
           presented, (unsigned long long)last.frame_counter,
           (long long)last.presentation_time_us, (long long)last.refresh_interval_us);
    fdk_player_free(dot);
    fdk_player_free(shape);
    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
