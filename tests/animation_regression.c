/* animation_regression — curves, the timer animation, springs, tracks,
 * players and groups, and the frame clock of a (fake) window. Runs
 * without a display: the timers run from fdk_async_poll(). */
#include "fdk_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <time.h>

static int calls;
static void complete(double value, bool done, void *user)
{
    assert(done && value == 12 && user == &calls);
    calls++;
}

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

/* ------------------------------------------------------------- springs --- */
static int springs(void)
{
    fdk_spring s;
    fdk_spring_init(&s, 5);
    CHECK(s.value == 5 && s.target == 5 && s.velocity == 0);
    CHECK(fdk_spring_settled(&s, 1e-3));
    CHECK(!fdk_spring_set_physical(&s, -1, 100, 10));
    CHECK(!fdk_spring_set_physical(&s, 1, 0, 10));
    CHECK(!fdk_spring_set_physical(&s, 1, 100, -1));
    CHECK(fdk_spring_set_physical(&s, 1, 100, 10));
    CHECK(!fdk_spring_set_response(&s, 0, 1));
    CHECK(!fdk_spring_set_response(&s, .5, -1));
    CHECK(fdk_spring_set_response(&s, .5, 1));
    double w = 2 * 3.14159265358979323846 / .5;
    CHECK(fabs(s.stiffness - w * w) < 1e-9 && fabs(s.damping - 2 * w) < 1e-9);

    /* a step of any length equals many small ones: underdamped,
     * critically damped and overdamped */
    for (int k = 0; k < 3; k++) {
        fdk_spring a, b;
        fdk_spring_init(&a, 0);
        fdk_spring_init(&b, 0);
        fdk_spring_set_response(&a, .4, k == 0 ? .5 : k == 1 ? 1 : 1.5);
        fdk_spring_set_response(&b, .4, k == 0 ? .5 : k == 1 ? 1 : 1.5);
        fdk_spring_target(&a, 10);
        fdk_spring_target(&b, 10);
        fdk_spring_step(&a, 2);
        for (int i = 0; i < 200; i++)
            fdk_spring_step(&b, .01);
        CHECK(fabs(a.value - b.value) < 1e-9 && fabs(a.velocity - b.velocity) < 1e-9);
        CHECK(fabs(a.value - 10) < 1e-3); /* settled within two seconds */
        CHECK(fdk_spring_settled(&a, 1e-3));
    }
    /* the underdamped spring bounces over the target, the critically
     * damped one never does */
    fdk_spring u, c;
    fdk_spring_init(&u, 0);
    fdk_spring_init(&c, 0);
    fdk_spring_set_response(&u, .5, .4);
    fdk_spring_set_response(&c, .5, 1);
    fdk_spring_target(&u, 1);
    fdk_spring_target(&c, 1);
    bool over_u = false, over_c = false;
    for (int i = 0; i < 100; i++) {
        CHECK(fdk_spring_step(&u, .005) == u.value);
        fdk_spring_step(&c, .005);
        over_u |= u.value > 1 + 1e-6;
        over_c |= c.value > 1 + 1e-9;
    }
    CHECK(over_u && !over_c);
    /* half a second on: the critically damped spring is within 2 % (it
     * approaches as (1 + ω0·t)·e^-ω0·t), the bouncing one within 10 % */
    CHECK(fabs(c.value - 1) < .02 && fabs(u.value - 1) < .1);
    for (int i = 0; i < 300; i++) {
        fdk_spring_step(&u, .01);
        fdk_spring_step(&c, .01);
    }
    CHECK(fabs(u.value - 1) < 1e-3 && fdk_spring_settled(&u, 1e-3));
    CHECK(fabs(c.value - 1) < 1e-3 && fdk_spring_settled(&c, 1e-3));
    /* a bad step changes nothing */
    double v = u.value;
    fdk_spring_step(&u, -1);
    fdk_spring_step(&u, NAN);
    CHECK(u.value == v);
    /* interruption: a new target keeps the state in flight, and the
     * motion continues from it (a tiny step moves by velocity·dt) */
    fdk_spring_init(&u, 0);
    fdk_spring_set_response(&u, .5, .8);
    fdk_spring_target(&u, 1);
    fdk_spring_step(&u, .1);
    double value = u.value, vel = u.velocity;
    CHECK(value > 0 && value < 1 && vel > 0);
    fdk_spring_target(&u, -1);
    CHECK(u.value == value && u.velocity == vel);
    fdk_spring_step(&u, 1e-9);
    CHECK(fabs(u.value - value - vel * 1e-9) < 1e-12);
    /* and it comes to rest at the new target */
    for (int i = 0; i < 200; i++)
        fdk_spring_step(&u, .01);
    CHECK(fabs(u.value + 1) < 1e-6 && fdk_spring_settled(&u, 1e-4));
    return 0;
}

/* -------------------------------------------------------------- tracks --- */
static int tracks(void)
{
    fdk_curve linear = {0, 0, 1, 1};
    double from[3] = {0, 10, -5}, to[3] = {6, -10, 5};
    fdk_track *t = fdk_track_tween(from, to, 3, 2, linear);
    CHECK(t && fdk_track_n_values(t) == 3 && fdk_track_duration(t) == 2);
    double v[3];
    CHECK(fdk_track_sample(t, 0, v) == 3 && v[0] == 0 && v[1] == 10 && v[2] == -5);
    CHECK(fdk_track_sample(t, 1, v) == 3 && fabs(v[0] - 3) < 1e-9 && fabs(v[1]) < 1e-9 && fabs(v[2]) < 1e-9);
    CHECK(fdk_track_sample(t, 2, v) == 3 && v[0] == 6 && v[1] == -10 && v[2] == 5);
    CHECK(fdk_track_sample(t, 7, v) == 3 && v[0] == 6); /* holds the end */
    CHECK(fdk_track_sample(t, -1, v) == 3 && v[0] == 0); /* and the start */
    fdk_track_free(t);
    /* an eased tween: the value follows the curve exactly */
    fdk_curve ease = {0, 0, .58, 1}; /* ease-out: ahead of halfway */
    double a = 0, b = 100;
    t = fdk_track_tween(&a, &b, 1, 1, ease);
    CHECK(fdk_track_sample(t, .5, v) == 1 && v[0] > 60 && v[0] < 95);
    CHECK(fabs(v[0] - 100 * fdk_curve_sample(ease, .5)) < 1e-9);
    fdk_track_free(t);
    /* a timeline of keys with a step (two keys at one time) */
    double k0[1] = {0}, k1[1] = {10}, k2[1] = {20}, k3[1] = {30};
    fdk_keyframe keys[4] = {
        {0, k0, linear}, {1, k1, linear}, {1, k2, linear}, {2, k3, linear},
    };
    t = fdk_track_timeline(keys, 4, 1);
    CHECK(t && fdk_track_duration(t) == 2);
    CHECK(fdk_track_sample(t, .5, v) == 1 && fabs(v[0] - 5) < 1e-9);
    CHECK(fdk_track_sample(t, 1, v) == 1 && v[0] == 20); /* the later key wins */
    CHECK(fdk_track_sample(t, 1.5, v) == 1 && fabs(v[0] - 25) < 1e-9);
    fdk_track_free(t);
    /* bad timelines */
    fdk_keyframe bad[2] = {{1, k0, linear}, {0, k1, linear}};
    CHECK(!fdk_track_timeline(bad, 2, 1));
    fdk_keyframe neg[1] = {{-1, k0, linear}};
    CHECK(!fdk_track_timeline(neg, 1, 1));
    double inf = INFINITY;
    fdk_keyframe nan[1] = {{0, &inf, linear}};
    CHECK(!fdk_track_timeline(nan, 1, 1));
    CHECK(!fdk_track_timeline(NULL, 1, 1) && !fdk_track_timeline(keys, 0, 1));
    CHECK(!fdk_track_tween(&a, &b, 0, 1, linear) && !fdk_track_tween(&a, &b, 1, -1, linear));
    return 0;
}

/* ------------------------------------------------------------- players --- */
typedef struct {
    int steps, finished;
    double first, last, prev;
    bool monotonic;
    double value_at[32];  /* the first steps' values */
} steplog;

typedef struct {
    int steps, finished, n_max;
    double last[3], ratio;
    bool together;
} veclog;

/* three values on one clock: 1 : 2 : 3 at every step */
static void vec_record(const double *values, int n, bool finished, void *user)
{
    veclog *v = user;
    if (n > v->n_max)
        v->n_max = n;
    for (int i = 0; i < n && i < 3; i++)
        v->last[i] = values[i];
    if (values[0] > 0) {
        double ratio = values[1] / values[0];
        if (v->ratio && fabs(ratio - v->ratio) > 1e-6)
            v->together = false;
        v->ratio = ratio;
    }
    v->steps++;
    v->finished += finished;
}

static void record(const double *values, int n, bool finished, void *user)
{
    steplog *l = user;
    assert(n == 1);
    if (!l->steps)
        l->first = values[0];
    if (values[0] < l->prev - 1e-9)
        l->monotonic = false;
    l->prev = l->last = values[0];
    if (l->steps < 32)
        l->value_at[l->steps] = values[0];
    l->steps++;
    l->finished += finished;
}

/* pump the core timers for about ms milliseconds */
static void pump(unsigned ms)
{
    uint64_t end = fdk_time_ms() + ms;
    while (fdk_time_ms() < end) {
        fdk_async_poll();
        struct timespec ts = {0, 2 * 1000 * 1000};
        nanosleep(&ts, NULL);
    }
    fdk_async_poll();
}

static void restart(steplog *l)
{
    *l = (steplog){0};
    l->monotonic = true;
}

static int players(void)
{
    fdk_curve linear = {0, 0, 1, 1};
    double from = 0, to = 100;
    fdk_track *t = fdk_track_tween(&from, &to, 1, .12, linear);
    CHECK(t);
    steplog l;
    restart(&l);
    fdk_player *p = fdk_player_new(t, NULL, record, &l);
    CHECK(p && fdk_player_time(p) == 0 && !fdk_player_playing(p) && !fdk_player_finished(p));
    fdk_track_free(t); /* the player keeps its own copy */
    fdk_player_play(p);
    CHECK(fdk_player_playing(p));
    pump(200);
    CHECK(l.finished == 1 && l.steps >= 3 && l.first >= 0 && l.first < 20);
    CHECK(l.last == 100 && l.monotonic && !fdk_player_playing(p) && fdk_player_finished(p));
    CHECK(fabs(fdk_player_time(p) - .12) < 1e-9);
    /* playing again restarts from the beginning (the first step is near
     * the start value: time runs from the play) */
    restart(&l);
    fdk_player_play(p);
    pump(200);
    CHECK(l.finished == 1 && l.first < 20 && l.last == 100);
    /* pause: no more steps; play restarts */
    restart(&l);
    fdk_player_play(p);
    pump(40);
    CHECK(l.steps >= 1 && !l.finished);
    fdk_player_pause(p);
    int paused_steps = l.steps;
    double paused_at = l.last;
    pump(60);
    CHECK(l.steps == paused_steps && !fdk_player_playing(p) && l.last == paused_at);
    fdk_player_play(p);
    pump(200);
    CHECK(l.finished == 1 && l.last == 100);

    /* reversal in flight: back to the start value */
    restart(&l);
    fdk_player_play(p);
    pump(50);
    CHECK(!l.finished && l.last > 20 && l.last < 90);
    CHECK(fdk_player_reverse(p) == 0);
    pump(300);
    CHECK(l.finished == 1 && l.last == 0 && fdk_player_time(p) == 0);
    CHECK(fdk_player_reverse(p) == 1); /* nothing runs: nothing to reverse */
    /* reversing a paused player resumes it */
    restart(&l);
    fdk_player_play(p);
    pump(40);
    fdk_player_pause(p);
    CHECK(fdk_player_reverse(p) == 0 && fdk_player_playing(p));
    pump(300);
    CHECK(l.finished == 1 && l.last == 0);

    /* interruption: a retarget continues from the value in flight */
    restart(&l);
    fdk_player_play(p);
    pump(60);
    double in_flight = l.last;
    CHECK(in_flight > 30 && in_flight < 80);
    double new_to = 200;
    int before_retarget = l.steps;
    CHECK(fdk_player_retarget(p, &new_to, 1, .1, linear) == 0);
    CHECK(!fdk_player_finished(p) && fdk_player_playing(p));
    for (int i = 0; i < 20 && l.steps == before_retarget; i++)
        pump(4);
    /* the first step continues from the value in flight (within one
     * step's motion of the new tween, never from the old start) */
    CHECK(l.steps > before_retarget && l.value_at[before_retarget] >= in_flight - 1e-6);
    CHECK(l.value_at[before_retarget] < in_flight + 40);
    pump(200);
    CHECK(l.finished == 1 && l.last == 200 && l.monotonic);
    /* a retarget of another size is refused and keeps the player */
    double two[2] = {0, 0};
    CHECK(fdk_player_retarget(p, two, 2, .1, linear) == -1);
    /* cancel delivers finished once */
    restart(&l);
    fdk_player_play(p);
    pump(30);
    fdk_player_cancel(p);
    CHECK(l.finished == 1 && !fdk_player_playing(p));
    int before = l.steps;
    pump(50);
    CHECK(l.steps == before);

    /* a vector player on one clock: three values step together */
    double v0[3] = {0, 0, 0}, v1[3] = {1, 2, 3};
    t = fdk_track_tween(v0, v1, 3, .1, linear);
    veclog vl = {0};
    vl.together = true;
    fdk_player *vp = fdk_player_new(t, NULL, vec_record, &vl);
    CHECK(vp);
    fdk_player_play(vp);
    pump(200);
    CHECK(vl.finished == 1 && vl.n_max == 3 && vl.steps >= 2);
    CHECK(vl.together && vl.last[0] == 1 && vl.last[1] == 2 && vl.last[2] == 3);
    fdk_player_free(vp);
    fdk_track_free(t);

    /* reduced motion: the first step is the end */
    double r0 = 0, r1 = 3;
    fdk_track *rt = fdk_track_tween(&r0, &r1, 1, .1, linear);
    steplog r;
    restart(&r);
    fdk_player *rm = fdk_player_new(rt, NULL, record, &r);
    setenv("FDK_REDUCE_MOTION", "1", 1);
    fdk_player_play(rm);
    pump(30);
    unsetenv("FDK_REDUCE_MOTION");
    CHECK(r.finished == 1 && r.steps == 1 && r.last == 3);
    fdk_player_free(rm);
    fdk_track_free(rt);
    fdk_player_free(p);

    /* a timeline player runs through its segments */
    double k0[1] = {0}, k1[1] = {10}, k2[1] = {20};
    fdk_keyframe keys[3] = {{0, k0, linear}, {1, k1, linear}, {2, k2, linear}};
    t = fdk_track_timeline(keys, 3, 1);
    steplog tl;
    restart(&tl);
    fdk_player *tp = fdk_player_new(t, NULL, record, &tl);
    fdk_player_play(tp);
    pump(40);
    CHECK(!tl.finished && tl.last < 10 && tl.last > 0); /* in the first segment */
    fdk_player_cancel(tp);
    fdk_player_free(tp);
    fdk_track_free(t);
    return 0;
}

/* -------------------------------------------------------------- groups --- */
typedef struct {
    double start_ms, end_ms;
    int finished, steps;
} when;

static void timed(const double *values, int n, bool finished, void *user)
{
    (void)values;
    (void)n;
    when *w = user;
    if (!w->start_ms)
        w->start_ms = (double)fdk_time_ms();
    w->steps++;
    if (finished) {
        w->finished++;
        w->end_ms = (double)fdk_time_ms();
    }
}

static int groups(void)
{
    fdk_curve linear = {0, 0, 1, 1};
    double a0 = 0, a1 = 1, b0 = 10, b1 = 20;
    fdk_track *ta = fdk_track_tween(&a0, &a1, 1, .06, linear);
    fdk_track *tb = fdk_track_tween(&b0, &b1, 1, .06, linear);
    when wa = {0}, wb = {0};
    fdk_player *pa = fdk_player_new(ta, NULL, timed, &wa);
    fdk_player *pb = fdk_player_new(tb, NULL, timed, &wb);
    CHECK(pa && pb);
    /* sequential: the second starts when the first finished */
    fdk_group *seq = fdk_group_new(NULL, true);
    CHECK(seq && fdk_group_add(seq, pa) == 0 && fdk_group_add(seq, pb) == 0);
    CHECK(fdk_group_add(seq, pa) == -1); /* a player belongs to one group */
    fdk_group_play(seq);
    pump(300);
    CHECK(wa.finished == 1 && wb.finished == 1 && fdk_group_finished(seq));
    CHECK(wb.start_ms >= wa.end_ms - 1 && wb.steps >= 1);
    fdk_group_free(seq);

    /* parallel: both start together */
    wa = (when){0};
    wb = (when){0};
    fdk_player *pa2 = fdk_player_new(ta, NULL, timed, &wa);
    fdk_player *pb2 = fdk_player_new(tb, NULL, timed, &wb);
    fdk_group *par = fdk_group_new(NULL, false);
    CHECK(fdk_group_add(par, pa2) == 0 && fdk_group_add(par, pb2) == 0);
    fdk_group_play(par);
    pump(200);
    CHECK(wa.finished == 1 && wb.finished == 1 && fdk_group_finished(par));
    CHECK(fabs(wa.start_ms - wb.start_ms) < 2);
    /* a group cancel stops every player */
    fdk_group_play(par);
    pump(20);
    CHECK(!fdk_group_finished(par));
    fdk_group_cancel(par);
    CHECK(!fdk_player_playing(pa2) && !fdk_player_playing(pb2));
    CHECK(fdk_group_finished(par));
    fdk_group_free(par);
    fdk_player_free(pa2);
    fdk_player_free(pb2);
    fdk_player_free(pa);
    fdk_player_free(pb);
    fdk_track_free(ta);
    fdk_track_free(tb);
    return 0;
}

/* --------------------------------------------------------- frame clock --- */
typedef struct {
    int frames;
    int stop_after;
    uint64_t last_counter;
    int64_t last_time;
    bool ordered;
    fdk_frame_times seen;
} frames;

static bool on_frame(fdk_window *win, const fdk_frame_times *times, void *user)
{
    frames *f = user;
    (void)win;
    f->frames++;
    if (times->frame_counter <= f->last_counter || times->frame_time_us < f->last_time)
        f->ordered = false;
    f->last_counter = times->frame_counter;
    f->last_time = times->frame_time_us;
    f->seen = *times;
    return f->frames < f->stop_after;
}

static int frame_clock(void)
{
    fdk_window win = {0}; /* the fake-window pattern: no backend, timers only */
    fdk_frame_times times;
    CHECK(fdk_window_frame_times(&win, &times) == 0 && times.frame_counter == 0);
    CHECK(fdk_window_frame_times(NULL, &times) == -1 && fdk_window_frame_times(&win, NULL) == -1);
    CHECK(fdk_window_add_frame_callback(NULL, on_frame, NULL) == 0);
    CHECK(fdk_window_add_frame_callback(&win, NULL, NULL) == 0);
    fdk_window_remove_frame_callback(&win, 42); /* unknown: ignored */
    frames f = {0};
    f.ordered = true;
    f.stop_after = 1000;
    uint64_t id = fdk_window_add_frame_callback(&win, on_frame, &f);
    CHECK(id);
    pump(120);
    CHECK(f.frames >= 3 && f.frames <= 12); /* about 60 Hz on the timer */
    CHECK(f.ordered && f.seen.frame_counter == (uint64_t)f.frames);
    CHECK(f.seen.frame_time_us > 0 && f.seen.presentation_time_us == 0);
    CHECK(f.seen.refresh_interval_us == 0); /* nothing told the clock */
    CHECK(fdk_window_frame_times(&win, &times) == 1 && times.frame_counter == f.seen.frame_counter);
    /* the callback that returns false removes itself */
    frames g = {0};
    g.ordered = true;
    g.stop_after = 3;
    CHECK(fdk_window_add_frame_callback(&win, on_frame, &g));
    pump(100);
    CHECK(g.frames == 3);
    int total = f.frames;
    fdk_window_remove_frame_callback(&win, id);
    pump(60);
    CHECK(f.frames == total && g.frames == 3); /* the clock stopped */
    /* a frame-clocked player on the same window */
    fdk_curve linear = {0, 0, 1, 1};
    double from = 0, to = 1;
    fdk_track *t = fdk_track_tween(&from, &to, 1, .1, linear);
    steplog l;
    restart(&l);
    fdk_player *p = fdk_player_new(t, &win, record, &l);
    fdk_player_play(p);
    pump(300);
    CHECK(l.finished == 1 && l.last == 1 && l.steps >= 2);
    fdk_player_free(p);
    fdk_track_free(t);
    pump(40);
    fdk_window_remove_frame_callback(&win, id); /* twice: ignored */
    fdk__frameclock_destroy(&win);
    CHECK(!win.frameclock);
    return 0;
}

int main(void)
{
    fdk_curve curve = {0,0,1,1};
    assert(fabs(fdk_curve_sample(curve,.3)-.3)<1e-10);
    assert(fdk_curve_sample(curve,-1)==0 && fdk_curve_sample(curve,1.3)==1);
    fdk_animation a = {0};
    setenv("FDK_REDUCE_MOTION","1",1);
    assert(fdk_animation_start(&a,0,10,500,curve,complete,&calls));
    fdk_animation_cancel(&a);
    fdk_async_poll();
    assert(!calls);
    assert(fdk_animation_start(&a,0,11,500,curve,complete,&calls));
    assert(fdk_animation_start(&a,0,12,500,curve,complete,&calls));
    fdk_async_poll();
    assert(calls==1 && !a.timer);
    unsetenv("FDK_REDUCE_MOTION");
    CHECK(fdk_time_us() / 1000 - fdk_time_ms() < 2); /* one clock */
    if (springs() || tracks() || players() || groups() || frame_clock()) {
        fprintf(stderr, "animation_regression: FAILED\n");
        return 1;
    }
    printf("animation_regression: OK\n");
    return 0;
}
