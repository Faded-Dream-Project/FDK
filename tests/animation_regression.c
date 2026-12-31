/* animation_regression — curves, the timer animation, springs, tracks,
 * players and groups, the frame clock of a (fake) window, property
 * tweens and animated state machines. Runs without a display: the
 * timers run from fdk_async_poll(). */
#include "fdk_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>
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

/* --------------------------------------------------------------- tweens ---
 * A knob object with one property of every numeric type, a string and a
 * read-only one; `count` is clamped by its validator to 0..100. */
typedef struct { fdk_object object; } knob_obj;

static bool clamp_count(fdk_value *v, void *user)
{
    (void)user;
    if (v->v.i < 0) v->v.i = 0;
    if (v->v.i > 100) v->v.i = 100;
    return true;
}

static fdk_type_id knob_type(void)
{
    static fdk_type_id id = FDK_TYPE_INVALID;
    if (id == FDK_TYPE_INVALID) {
        id = fdk_type_register(&(fdk_type_info){
            .abi_version = FDK_TYPE_INFO_VERSION, .name = "anim_knob",
            .parent = FDK_TYPE_OBJECT, .instance_size = sizeof(knob_obj) });
        if (id == FDK_TYPE_INVALID)
            return id;
        fdk_type_install_property(id, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION, .name = "x", .type = FDK_VALUE_DOUBLE,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE });
        fdk_type_install_property(id, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION, .name = "count", .type = FDK_VALUE_INT,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE, .validate = clamp_count });
        fdk_type_install_property(id, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION, .name = "on", .type = FDK_VALUE_BOOL,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE });
        fdk_type_install_property(id, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION, .name = "label", .type = FDK_VALUE_STRING,
            .flags = FDK_PROP_READ | FDK_PROP_WRITE });
        fdk_type_install_property(id, &(fdk_property_info){
            .abi_version = FDK_PROPERTY_VERSION, .name = "ro", .type = FDK_VALUE_INT,
            .flags = FDK_PROP_READ });
    }
    return id;
}

static double knob_double(fdk_object *o, const char *name)
{
    fdk_value v;
    if (fdk_object_get_property(o, name, &v) != 0)
        return -1e9;
    double d = fdk_value_as_double(&v);
    fdk_value_clear(&v);
    return d;
}

static int64_t knob_int(fdk_object *o, const char *name)
{
    fdk_value v;
    if (fdk_object_get_property(o, name, &v) != 0)
        return -1;
    int64_t i = fdk_value_as_int(&v);
    fdk_value_clear(&v);
    return i;
}

static void knob_set(fdk_object *o, const char *name, double d)
{
    fdk_value v;
    fdk_value_set_double(&v, d);
    fdk_object_set_property(o, name, &v); /* converts to the property's type */
}

static int notifies;
static int64_t last_count;
static void on_notify(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)user;
    const fdk_property_event *ev = event;
    if (strcmp(ev->name, "count") == 0) {
        notifies++;
        last_count = knob_int(sender, "count");
    }
}

static int dones;
static fdk_tween *done_tween;
static bool done_finished;
static void on_done(fdk_tween *t, void *user)
{
    (void)user;
    dones++;
    done_tween = t;
    done_finished = fdk_tween_finished(t);
}

static void free_in_done(fdk_tween *t, void *user)
{
    (void)user;
    dones++;
    fdk_tween_free(t); /* from its own callback */
}

static int reruns;
static fdk_curve linear_curve;
static void rerun_in_done(fdk_tween *t, void *user)
{
    (void)user;
    if (reruns++ == 0)
        fdk_tween_run(t, .05, linear_curve); /* again, from where it is */
}

static int tweens(void)
{
    fdk_type_id type = knob_type();
    CHECK(type != FDK_TYPE_INVALID);
    knob_obj *k = (knob_obj *)fdk_object_new(type);
    CHECK(k != NULL);
    fdk_object *o = &k->object;
    fdk_value v;
    fdk_value_set_string(&v, "knob");
    CHECK(fdk_object_set_property(o, "label", &v) == 0);
    fdk_value_clear(&v);
    CHECK(fdk_signal_connect(o, "notify", on_notify, NULL) != 0);
    linear_curve = (fdk_curve){0, 0, 1, 1};

    /* destinations: the property must exist, be writable and be a number */
    fdk_tween *t = fdk_tween_new(NULL);
    CHECK(t != NULL);
    CHECK(fdk_tween_to(t, o, "nope", 1) == -1);
    CHECK(fdk_tween_to(t, o, "ro", 1) == -1);
    CHECK(fdk_tween_to(t, o, "label", 1) == -1);
    CHECK(fdk_tween_to(NULL, o, "x", 1) == -1);
    CHECK(fdk_tween_to(t, o, "x", NAN) == -1);
    CHECK(fdk_tween_count(t) == 0);
    CHECK(fdk_tween_run(t, .1, linear_curve) == -1); /* nothing to animate */
    CHECK(fdk_tween_to(t, o, "x", 10) == 0);
    CHECK(fdk_tween_to(t, o, "x", 12) == 0); /* the same property again: replaced */
    CHECK(fdk_tween_count(t) == 1);
    CHECK(fdk_tween_to(t, o, "count", 7) == 0);
    CHECK(fdk_tween_to(t, o, "on", 1) == 0);
    CHECK(fdk_tween_count(t) == 3);
    CHECK(fdk_tween_run(t, -1, linear_curve) == -1);
    CHECK(fdk_tween_run(NULL, 1, linear_curve) == -1);

    /* a run: every step is a write the notify handlers see, the last
     * one the destination; INT rounds, BOOL turns from half the way */
    notifies = dones = 0;
    fdk_tween_on_done(t, on_done, NULL);
    CHECK(fdk_tween_run(t, 2, linear_curve) == 0);
    CHECK(fdk_tween_playing(t));
    pump(150);
    double mid = knob_double(o, "x");
    CHECK(mid > 0 && mid < 12);
    CHECK(knob_int(o, "count") == (int64_t)(mid / 12 * 7 + .5) ||
          knob_int(o, "count") == (int64_t)(mid / 12 * 7));
    CHECK(notifies >= 1 && last_count >= 0 && last_count <= 7);
    pump(2100);
    CHECK(!fdk_tween_playing(t) && fdk_tween_finished(t));
    CHECK(knob_double(o, "x") == 12 && knob_int(o, "count") == 7 && knob_int(o, "on") == 1);
    CHECK(dones == 1 && done_tween == t && done_finished);
    pump(50);
    CHECK(dones == 1); /* once */

    /* a retarget continues from the value now */
    knob_set(o, "x", 0);
    CHECK(fdk_tween_run(t, 2, linear_curve) == 0);
    pump(300);
    double in_flight = knob_double(o, "x");
    CHECK(in_flight > 0 && in_flight < 12);
    CHECK(fdk_tween_to(t, o, "x", 0) == 0);
    CHECK(fdk_tween_to(t, o, "count", 3) == 0);
    CHECK(fdk_tween_to(t, o, "on", 0) == 0);
    CHECK(fdk_tween_run(t, 2, linear_curve) == 0);
    CHECK(knob_double(o, "x") == in_flight); /* nothing jumped */
    pump(2100);
    CHECK(knob_double(o, "x") == 0 && knob_int(o, "count") == 3 && knob_int(o, "on") == 0);
    CHECK(dones == 2);

    /* a validator takes part: the destination is clamped like any write */
    CHECK(fdk_tween_to(t, o, "count", 500) == 0);
    CHECK(fdk_tween_run(t, .05, linear_curve) == 0);
    pump(150);
    CHECK(knob_int(o, "count") == 100);

    /* cancel keeps the value in flight */
    CHECK(fdk_tween_to(t, o, "count", 0) == 0);
    CHECK(fdk_tween_run(t, 2, linear_curve) == 0);
    pump(200);
    int64_t held = knob_int(o, "count");
    CHECK(held > 0 && held < 100);
    fdk_tween_cancel(t);
    CHECK(!fdk_tween_playing(t));
    pump(100);
    CHECK(knob_int(o, "count") == held && dones == 3);

    /* reduced motion: the destinations at once, finished, done once */
    setenv("FDK_REDUCE_MOTION", "1", 1);
    dones = 0;
    CHECK(fdk_tween_to(t, o, "x", 40) == 0);
    CHECK(fdk_tween_to(t, o, "count", 9) == 0);
    CHECK(fdk_tween_run(t, 2, linear_curve) == 0);
    CHECK(!fdk_tween_playing(t) && fdk_tween_finished(t) && dones == 1);
    CHECK(knob_double(o, "x") == 40 && knob_int(o, "count") == 9);
    unsetenv("FDK_REDUCE_MOTION");
    CHECK(dones == 1);

    /* freed from its own callback, and run again from it */
    fdk_tween *f = fdk_tween_new(NULL);
    CHECK(fdk_tween_to(f, o, "x", 1) == 0);
    fdk_tween_on_done(f, free_in_done, NULL);
    CHECK(fdk_tween_run(f, .05, linear_curve) == 0);
    pump(150);
    CHECK(dones == 2);
    fdk_tween *r = fdk_tween_new(NULL);
    CHECK(fdk_tween_to(r, o, "x", 50) == 0);
    fdk_tween_on_done(r, rerun_in_done, NULL);
    CHECK(fdk_tween_run(r, .05, linear_curve) == 0);
    pump(300);
    CHECK(reruns >= 1 && fdk_tween_finished(r) && knob_double(o, "x") == 50);
    fdk_tween_free(r);
    fdk_tween_free(t);
    CHECK(knob_double(o, "x") == 50);
    fdk_object_unref(o);
    pump(20);
    return 0;
}

/* ----------------------------------------------------- animated machines --- */
static int transitions;
static void on_transition(fdk_object *sender, void *event, void *user)
{
    (void)sender; (void)event; (void)user;
    transitions++;
}

static int machines(void)
{
    fdk_type_id type = knob_type();
    fdk_object *o = fdk_object_new(type);
    CHECK(o != NULL);
    fdk_value text;
    fdk_state_machine *m = fdk_state_machine_new("low");
    CHECK(m != NULL);
    CHECK(fdk_signal_connect((fdk_object *)m, "transition", on_transition, NULL) != 0);
    CHECK(fdk_state_machine_add(m, "low", "up", "high") == 0);
    CHECK(fdk_state_machine_add(m, "high", "down", "low") == 0);
    CHECK(fdk_state_machine_add(m, "mid", "up", "high") == 0);
    CHECK(fdk_state_machine_assign(NULL, "low", o, "x", NULL) == -1);
    CHECK(fdk_state_machine_assign(m, "low", o, "nope", &(fdk_value){0}) == -1);
    CHECK(fdk_state_machine_assign(m, "low", o, "ro", &(fdk_value){0}) == -1);
    /* low: x 0, count 1, label "low"; high: x 100, count 7, label "high";
     * mid: x 50 */
    CHECK(fdk_state_machine_assign(m, "low", o, "x", &(fdk_value){.type = FDK_VALUE_DOUBLE, .v.d = 0}) == 0);
    CHECK(fdk_state_machine_assign(m, "low", o, "count", &(fdk_value){.type = FDK_VALUE_INT, .v.i = 1}) == 0);
    fdk_value_set_string(&text, "low");
    CHECK(fdk_state_machine_assign(m, "low", o, "label", &text) == 0);
    CHECK(fdk_state_machine_assign(m, "high", o, "x", &(fdk_value){.type = FDK_VALUE_DOUBLE, .v.d = 100}) == 0);
    CHECK(fdk_state_machine_assign(m, "high", o, "count", &(fdk_value){.type = FDK_VALUE_INT, .v.i = 7}) == 0);
    fdk_value_set_string(&text, "high");
    CHECK(fdk_state_machine_assign(m, "high", o, "label", &text) == 0);
    fdk_value_clear(&text);
    CHECK(fdk_state_machine_assign(m, "mid", o, "x", &(fdk_value){.type = FDK_VALUE_DOUBLE, .v.d = 50}) == 0);
    /* assigned while in the state: written now */
    CHECK(knob_int(o, "count") == 1);

    /* without an animation the values jump with the state */
    transitions = 0;
    CHECK(fdk_state_machine_send(m, "up") == 0 && transitions == 1);
    CHECK(!strcmp(fdk_state_machine_state(m), "high"));
    CHECK(knob_double(o, "x") == 100 && knob_int(o, "count") == 7);
    CHECK(fdk_object_get_property(o, "label", &text) == 0 && !strcmp(text.v.s, "high"));
    fdk_value_clear(&text);
    CHECK(!fdk_state_machine_animating(m));
    CHECK(fdk_state_machine_send(m, "down") == 0);
    CHECK(knob_double(o, "x") == 0 && knob_int(o, "count") == 1);

    /* the machine's animation: the numbers tween, the rest is written */
    CHECK(fdk_state_machine_set_animation(m, 2, (fdk_curve){0, 0, 1, 1}, NULL) == 0);
    CHECK(fdk_state_machine_set_animation(m, -1, (fdk_curve){0}, NULL) == -1);
    CHECK(fdk_state_machine_send(m, "up") == 0);
    CHECK(fdk_state_machine_animating(m));
    CHECK(knob_double(o, "x") == 0); /* still at the start */
    CHECK(fdk_object_get_property(o, "label", &text) == 0 && !strcmp(text.v.s, "high"));
    fdk_value_clear(&text);
    pump(400);
    double mid = knob_double(o, "x");
    CHECK(mid > 0 && mid < 100);
    CHECK(knob_int(o, "count") >= 1 && knob_int(o, "count") <= 7);
    pump(2000);
    CHECK(!fdk_state_machine_animating(m));
    CHECK(knob_double(o, "x") == 100 && knob_int(o, "count") == 7);
    /* return animates with the machine's animation too */
    CHECK(fdk_state_machine_return(m) == 0);
    CHECK(fdk_state_machine_animating(m) && knob_double(o, "x") == 100);
    pump(2400);
    CHECK(knob_double(o, "x") == 0 && knob_int(o, "count") == 1);

    /* a rule for one transition in place of the machine's: here the
     * transition out of "mid" snaps, the one out of "low" animates */
    CHECK(fdk_state_machine_set_animation(m, 0, (fdk_curve){0}, NULL) == 0);
    CHECK(fdk_state_machine_animate(m, "low", "up", 2, (fdk_curve){0, 0, 1, 1}, NULL) == 0);
    CHECK(fdk_state_machine_animate(m, "mid", "up", 0, (fdk_curve){0}, NULL) == 0); /* snaps */
    CHECK(fdk_state_machine_animate(m, "mid", "up", -1, (fdk_curve){0}, NULL) == -1);
    CHECK(fdk_state_machine_send(m, "up") == 0);
    CHECK(fdk_state_machine_animating(m));
    CHECK(fdk_state_machine_send(m, "down") == 0); /* no animation on this one */
    pump(50);
    CHECK(knob_double(o, "x") == 0 && !fdk_state_machine_animating(m));
    /* a rule for every transition of an event */
    CHECK(fdk_state_machine_animate(m, "*", "down", .05, (fdk_curve){0, 0, 1, 1}, NULL) == 0);
    CHECK(fdk_state_machine_send(m, "up") == 0 && fdk_state_machine_animating(m));
    CHECK(fdk_state_machine_send(m, "down") == 0);
    CHECK(fdk_state_machine_animating(m)); /* from the value in flight */
    pump(200);
    CHECK(knob_double(o, "x") == 0 && !fdk_state_machine_animating(m));

    /* reduced motion: every value at once */
    CHECK(fdk_state_machine_set_animation(m, 2, (fdk_curve){0, 0, 1, 1}, NULL) == 0);
    setenv("FDK_REDUCE_MOTION", "1", 1);
    CHECK(fdk_state_machine_send(m, "up") == 0);
    CHECK(!fdk_state_machine_animating(m) && knob_double(o, "x") == 100);
    unsetenv("FDK_REDUCE_MOTION");
    /* a value the next state does not assign keeps what it reached */
    fdk_state_machine *n = fdk_state_machine_new("a");
    CHECK(fdk_state_machine_add(n, "a", "go", "b") == 0);
    CHECK(fdk_state_machine_assign(n, "a", o, "x", &(fdk_value){.type = FDK_VALUE_DOUBLE, .v.d = 10}) == 0);
    CHECK(knob_double(o, "x") == 10);
    CHECK(fdk_state_machine_send(n, "go") == 0);
    CHECK(knob_double(o, "x") == 10);
    fdk_object_unref((fdk_object *)n); /* with its assignments */
    fdk_object_unref((fdk_object *)m); /* while an animation could run */
    fdk_object_unref(o);
    pump(20);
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
    if (springs() || tracks() || players() || groups() || frame_clock() || tweens() ||
        machines()) {
        fprintf(stderr, "animation_regression: FAILED\n");
        return 1;
    }
    printf("animation_regression: OK\n");
    return 0;
}
