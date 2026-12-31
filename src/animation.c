#include "fdk_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static double cubic(double a, double b, double t)
{
    double s = 1 - t;
    return 3*s*t*(s*a + t*b) + t*t*t;
}

double fdk_curve_sample(fdk_curve c, double x)
{
    if (!(x > 0)) return 0;
    if (x >= 1) return 1;
    if (!(c.x1 >= 0 && c.x1 <= 1 && c.x2 >= 0 && c.x2 <= 1) ||
        !isfinite(c.y1) || !isfinite(c.y2)) return x;
    double lo = 0, hi = 1;
    for (int i = 0; i < 40; i++) {
        double t = (lo + hi) / 2;
        if (cubic(c.x1,c.x2,t) < x) lo = t;
        else hi = t;
    }
    return cubic(c.y1,c.y2,(lo + hi) / 2);
}

void fdk_animation_cancel(fdk_animation *a)
{
    if (a && a->timer) {
        fdk_timer_cancel(a->timer);
        a->timer = FDK_TIMER_NONE;
    }
}

static void tick(void *user)
{
    fdk_animation *a = user;
    uint64_t elapsed = fdk_time_ms() - a->start;
    fdk_design d;
    fdk_design_current(&d);
    bool done = d.reduce_motion || elapsed >= a->duration;
    double value = a->to;
    if (done) fdk_animation_cancel(a);
    else {
        double t = fdk_curve_sample(a->curve, (double)elapsed / a->duration);
        value = (1-t)*a->from + t*a->to;
    }
    a->update(value,done,a->user);
}

bool fdk_animation_start(fdk_animation *a, double from, double to,
                         unsigned duration, fdk_curve curve,
                         void (*update)(double, bool, void *), void *user)
{
    if (!a || !update || !isfinite(from) || !isfinite(to)) return false;
    fdk_animation_cancel(a);
    fdk_design d;
    fdk_design_current(&d);
    *a = (fdk_animation){ .start=fdk_time_ms(), .from=from, .to=to,
        .duration=d.reduce_motion ? 0 : duration, .curve=curve,
        .update=update, .user=user };
    a->timer = a->duration ? fdk_timer_every(16,tick,a) : fdk_timer_after(0,tick,a);
    return a->timer != FDK_TIMER_NONE;
}

/* ---------------------------------------------------------- springs ---
 * The damped harmonic oscillator m·x'' + c·x' + k·x = 0 around the
 * target, solved in closed form: the position and velocity at any
 * later time follow from the ones now, so a step of any length is as
 * exact as many small ones and a retarget (a new target, the same
 * state) continues the motion without a jump. */

void fdk_spring_init(fdk_spring *s, double value)
{
    if (!s) return;
    *s = (fdk_spring){ .value = value, .velocity = 0, .target = value,
                       .mass = 1, .stiffness = 170, .damping = 26 };
}

void fdk_spring_target(fdk_spring *s, double target)
{
    if (s && isfinite(target))
        s->target = target;
}

bool fdk_spring_set_physical(fdk_spring *s, double mass, double stiffness,
                             double damping)
{
    if (!s || !(mass > 0) || !(stiffness > 0) || !(damping >= 0) ||
        !isfinite(mass) || !isfinite(stiffness) || !isfinite(damping))
        return false;
    s->mass = mass;
    s->stiffness = stiffness;
    s->damping = damping;
    return true;
}

bool fdk_spring_set_response(fdk_spring *s, double response_s,
                             double damping_fraction)
{
    if (!s || !(response_s > 0) || !isfinite(response_s) ||
        !isfinite(damping_fraction) || damping_fraction < 0)
        return false;
    double w = 2 * 3.14159265358979323846 / response_s;
    s->stiffness = w * w * s->mass;
    s->damping = 2 * s->mass * w * damping_fraction;
    return true;
}

double fdk_spring_step(fdk_spring *s, double dt_s)
{
    if (!s || !(dt_s > 0) || !isfinite(dt_s))
        return s ? s->value : 0;
    if (!(s->mass > 0) || !(s->stiffness > 0) || !isfinite(s->damping))
        return s->value;
    double x0 = s->value - s->target, v0 = s->velocity;
    double w0 = sqrt(s->stiffness / s->mass);
    double zeta = s->damping / (2 * sqrt(s->stiffness * s->mass));
    double x, v;
    if (zeta < 1) {
        /* underdamped: a decaying oscillation */
        double wd = w0 * sqrt(1 - zeta * zeta);
        double e = exp(-zeta * w0 * dt_s), c = cos(wd * dt_s), sn = sin(wd * dt_s);
        double b = (v0 + zeta * w0 * x0) / wd;
        x = e * (x0 * c + b * sn);
        /* d/dt of e·(x0 cos + b sin) */
        v = e * (-zeta * w0 * (x0 * c + b * sn) + wd * (b * c - x0 * sn));
    } else if (zeta == 1) {
        /* critically damped */
        double e = exp(-w0 * dt_s);
        double b = v0 + w0 * x0;
        x = e * (x0 + b * dt_s);
        v = e * (b - w0 * (x0 + b * dt_s));
    } else {
        /* overdamped: two decaying exponentials */
        double q = w0 * sqrt(zeta * zeta - 1);
        double r1 = -zeta * w0 + q, r2 = -zeta * w0 - q;
        double a = (v0 - r2 * x0) / (r1 - r2), b = x0 - a;
        double e1 = exp(r1 * dt_s), e2 = exp(r2 * dt_s);
        x = a * e1 + b * e2;
        v = a * r1 * e1 + b * r2 * e2;
    }
    s->value = s->target + x;
    s->velocity = v;
    return s->value;
}

bool fdk_spring_settled(const fdk_spring *s, double epsilon)
{
    if (!s || !(epsilon > 0))
        return false;
    if (fabs(s->value - s->target) > epsilon)
        return false;
    double w0 = sqrt(s->stiffness / s->mass);
    /* the velocity that would carry the value epsilon further within
     * 1/ω0 seconds (about a sixth of the spring's period) */
    return fabs(s->velocity) <= epsilon * w0;
}

/* ------------------------------------------------- tracks and players ---
 * A track is a list of keys (time, n values, the curve into the next
 * key); sampling finds the last key at or before the time and eases
 * from it to the next one. A player steps a track on a clock — the
 * frame clock of its window, or a core timer every 16 ms — and hands
 * every step's values to its callback. */

typedef struct {
    double time_s;
    fdk_curve curve;
    double values[];      /* n */
} track_key;

struct fdk_track {
    int n, n_keys;
    track_key *keys[];      /* sorted by time */
};

static fdk_track *track_alloc(int n_keys, int n_values)
{
    size_t size = sizeof(fdk_track) + (size_t)n_keys * sizeof(track_key *);
    fdk_track *t = malloc(size);
    if (!t)
        return NULL;
    t->n = n_values;
    t->n_keys = n_keys;
    memset(t->keys, 0, (size_t)n_keys * sizeof(track_key *));
    for (int i = 0; i < n_keys; i++) {
        t->keys[i] = malloc(sizeof(track_key) + (size_t)n_values * sizeof(double));
        if (!t->keys[i]) {
            fdk_track_free(t);
            return NULL;
        }
    }
    return t;
}

static bool finite_values(const double *v, int n)
{
    for (int i = 0; i < n; i++)
        if (!isfinite(v[i]))
            return false;
    return true;
}

fdk_track *fdk_track_timeline(const fdk_keyframe *keys, int n_keys,
                              int n_values)
{
    if (!keys || n_keys < 1 || n_values < 1) {
        fdk__set_error("fdk_track_timeline: bad argument");
        return NULL;
    }
    for (int i = 0; i < n_keys; i++) {
        if (!keys[i].values || !isfinite(keys[i].time_s) || keys[i].time_s < 0 ||
            (i && keys[i].time_s < keys[i - 1].time_s) ||
            !finite_values(keys[i].values, n_values)) {
            fdk__set_error("fdk_track_timeline: keys must be finite, ordered and non-negative");
            return NULL;
        }
    }
    fdk_track *t = track_alloc(n_keys, n_values);
    if (!t) {
        fdk__set_error("fdk_track_timeline: out of memory");
        return NULL;
    }
    for (int i = 0; i < n_keys; i++) {
        t->keys[i]->time_s = keys[i].time_s;
        t->keys[i]->curve = keys[i].curve;
        memcpy(t->keys[i]->values, keys[i].values, (size_t)n_values * sizeof(double));
    }
    return t;
}

fdk_track *fdk_track_tween(const double *from, const double *to, int n_values,
                           double duration_s, fdk_curve curve)
{
    if (!from || !to || n_values < 1 || !isfinite(duration_s) || duration_s < 0 ||
        !finite_values(from, n_values) || !finite_values(to, n_values)) {
        fdk__set_error("fdk_track_tween: bad argument");
        return NULL;
    }
    fdk_keyframe keys[2] = {
        { 0, from, curve },
        { duration_s, to, curve },
    };
    return fdk_track_timeline(keys, 2, n_values);
}

void fdk_track_free(fdk_track *track)
{
    if (!track)
        return;
    for (int i = 0; i < track->n_keys; i++)
        free(track->keys[i]);
    free(track);
}

int fdk_track_n_values(const fdk_track *track)
{
    return track ? track->n : 0;
}

double fdk_track_duration(const fdk_track *track)
{
    return track && track->n_keys ? track->keys[track->n_keys - 1]->time_s : 0;
}

int fdk_track_sample(const fdk_track *track, double time_s, double *out)
{
    if (!track || !out || !isfinite(time_s))
        return -1;
    int last = 0;
    while (last + 1 < track->n_keys && track->keys[last + 1]->time_s <= time_s)
        last++;
    const track_key *k = track->keys[last];
    if (last + 1 == track->n_keys) {
        memcpy(out, k->values, (size_t)track->n * sizeof(double));
        return track->n;
    }
    const track_key *next = track->keys[last + 1];
    double span = next->time_s - k->time_s;
    double u = span > 0 ? (time_s - k->time_s) / span : 1;
    if (u < 0) u = 0;
    if (u > 1) u = 1;
    u = fdk_curve_sample(k->curve, u);
    for (int i = 0; i < track->n; i++)
        out[i] = k->values[i] + (next->values[i] - k->values[i]) * u;
    return track->n;
}

struct fdk_group;

struct fdk_player {
    fdk_track *track;      /* owned */
    int n;
    double *values;        /* the last sampled values */
    fdk_window *win;       /* NULL: a core timer steps the player */
    fdk_player_fn fn;
    void *user;
    uint64_t frame_id;     /* the frame callback on win */
    fdk_timer timer;
    bool armed;
    bool playing, paused, finished, reverse, jump;
    double speed;
    double t;              /* the position along the track, seconds */
    int64_t last_us;       /* the last step's clock */
    struct fdk_group *group;
    struct fdk_player *next, *prev;
    bool in_cb, dead;
    unsigned gen;         /* changes on every start, reset, reverse */
};

struct fdk_group {
    fdk_window *win;
    bool sequential;
    fdk_player *head;
    fdk_player *current;   /* sequential: the player running now */
};

static void player_deliver(fdk_player *p, bool finished)
{
    p->in_cb = true;
    p->fn(p->values, p->n, finished, p->user);
    p->in_cb = false;
}

static void player_disarm(fdk_player *p)
{
    if (p->win) {
        if (p->frame_id) {
            fdk_window_remove_frame_callback(p->win, p->frame_id);
            p->frame_id = 0;
        }
    } else if (p->armed) {
        fdk_timer_cancel(p->timer);
        p->armed = false;
        p->timer = FDK_TIMER_NONE;
    }
}

static void player_arm(fdk_player *p);
static void player_release(fdk_player *p);

static void group_advance(struct fdk_group *g, fdk_player *done);

/* one step: advances by the time since the last one (or none), samples
 * the track, delivers; disarms at the end of the track */
static void player_step(fdk_player *p, int64_t now)
{
    if (!p->playing || !p->track)
        return;
    fdk_design d;
    fdk_design_current(&d);
    double dt = (double)(now - p->last_us) / 1e6;
    if (dt < 0)
        dt = 0;
    p->last_us = now;
    double duration = fdk_track_duration(p->track);
    if (p->jump) {
        p->jump = false;
        if (d.reduce_motion || duration <= 0)
            dt = duration * (p->reverse ? -1 : 1);
    }
    p->t += dt * p->speed * (p->reverse ? -1 : 1);
    bool end = false;
    if (p->reverse ? p->t <= 0 : p->t >= duration) {
        p->t = p->reverse ? 0 : duration;
        end = true;
    }
    fdk_track_sample(p->track, p->t, p->values);
    if (end) {
        p->playing = false;
        p->finished = true;
    }
    unsigned gen = p->gen;
    player_deliver(p, end);
    if (p->dead || p->gen != gen)
        return; /* the callback restarted, retargeted, reversed or reset it */
    if (end) {
        player_disarm(p);
        if (p->group)
            group_advance(p->group, p);
    } else if (!p->armed) {
        player_arm(p);
    }
}

static bool player_frame(fdk_window *win, const fdk_frame_times *times,
                         void *user)
{
    fdk_player *p = user;
    (void)win;
    player_step(p, times->frame_time_us);
    bool keep = !p->dead && p->playing;
    if (!keep)
        p->frame_id = 0; /* the clock removes it after this frame */
    if (p->dead)
        player_release(p); /* freed by its own callback: now that it returned */
    return keep;
}

static void player_tick(void *user)
{
    fdk_player *p = user;
    p->armed = false;
    p->timer = FDK_TIMER_NONE;
    player_step(p, (int64_t)fdk_time_us());
    if (p->dead) { /* freed by its own callback: now that it returned */
        player_release(p);
        return;
    }
    if (p->playing && !p->armed)
        player_arm(p);
}

static void player_arm(fdk_player *p)
{
    if (p->win) {
        if (!p->frame_id)
            p->frame_id = fdk_window_add_frame_callback(p->win, player_frame, p);
    } else if (!p->armed) {
        p->timer = fdk_timer_after(16, player_tick, p);
        p->armed = p->timer != FDK_TIMER_NONE;
    }
}

/* back to the start of the track, paused (the values of time 0) */
static void player_reset(fdk_player *p)
{
    player_disarm(p);
    p->t = 0;
    p->reverse = false;
    p->jump = true;
    p->last_us = (int64_t)fdk_time_us(); /* time runs from here */
    p->playing = false;
    p->paused = true;
    p->finished = false;
    p->gen++;
    fdk_track_sample(p->track, 0, p->values);
}

static void player_start(fdk_player *p)
{
    player_reset(p);
    p->playing = true;
    p->paused = false;
    player_arm(p);
}

fdk_player *fdk_player_new(const fdk_track *track, fdk_window *win,
                           fdk_player_fn fn, void *user)
{
    if (!track || !fn) {
        fdk__set_error("fdk_player_new: bad argument");
        return NULL;
    }
    /* a private copy: the caller's track may go away */
    size_t size = sizeof(fdk_track) + (size_t)track->n_keys * sizeof(track_key *);
    fdk_track *copy = malloc(size);
    if (!copy) {
        fdk__set_error("fdk_player_new: out of memory");
        return NULL;
    }
    copy->n = track->n;
    copy->n_keys = track->n_keys;
    for (int i = 0; i < track->n_keys; i++) {
        copy->keys[i] = malloc(sizeof(track_key) + (size_t)track->n * sizeof(double));
        if (!copy->keys[i]) {
            copy->n_keys = i;
            fdk_track_free(copy);
            fdk__set_error("fdk_player_new: out of memory");
            return NULL;
        }
        *copy->keys[i] = *track->keys[i];
        memcpy(copy->keys[i]->values, track->keys[i]->values,
               (size_t)track->n * sizeof(double));
    }
    fdk_player *p = calloc(1, sizeof *p);
    if (!p) {
        fdk_track_free(copy);
        fdk__set_error("fdk_player_new: out of memory");
        return NULL;
    }
    p->values = malloc((size_t)track->n * sizeof(double));
    if (!p->values) {
        free(p);
        fdk_track_free(copy);
        fdk__set_error("fdk_player_new: out of memory");
        return NULL;
    }
    p->track = copy;
    p->n = track->n;
    p->win = win;
    p->fn = fn;
    p->user = user;
    p->speed = 1;
    fdk_track_sample(copy, 0, p->values);
    return p;
}

void fdk_player_play(fdk_player *p)
{
    if (p)
        player_start(p);
}

void fdk_player_pause(fdk_player *p)
{
    if (!p || !p->playing)
        return;
    p->playing = false;
    p->paused = true;
    player_disarm(p);
}

void fdk_player_cancel(fdk_player *p)
{
    if (!p)
        return;
    bool deliver = p->playing || p->paused;
    p->playing = false;
    p->paused = false;
    p->finished = true;
    player_disarm(p);
    if (deliver)
        player_deliver(p, true);
}

int fdk_player_retarget(fdk_player *p, const double *to, int n_values,
                        double duration_s, fdk_curve curve)
{
    if (!p || !to || n_values != p->n || !isfinite(duration_s) ||
        duration_s < 0 || !finite_values(to, n_values)) {
        fdk__set_error("fdk_player_retarget: bad argument");
        return -1;
    }
    double from[16];
    double *f = n_values <= 16 ? from : malloc((size_t)n_values * sizeof(double));
    if (!f) {
        fdk__set_error("fdk_player_retarget: out of memory");
        return -1;
    }
    memcpy(f, p->values, (size_t)n_values * sizeof(double));
    fdk_track *t = fdk_track_tween(f, to, n_values, duration_s, curve);
    if (f != from)
        free(f);
    if (!t)
        return -1;
    fdk_track_free(p->track);
    p->track = t;
    player_start(p);
    return 0;
}

int fdk_player_reverse(fdk_player *p)
{
    if (!p) {
        fdk__set_error("fdk_player_reverse: bad argument");
        return -1;
    }
    if (!p->playing && !p->paused)
        return 1;
    p->reverse = !p->reverse;
    p->last_us = (int64_t)fdk_time_us(); /* measured from the turn */
    p->gen++;
    if (p->paused) {
        p->paused = false;
        p->playing = true;
    }
    if (!p->armed)
        player_arm(p);
    return 0;
}

bool fdk_player_playing(const fdk_player *p)
{
    return p && p->playing;
}

bool fdk_player_finished(const fdk_player *p)
{
    return p && p->finished;
}

double fdk_player_time(const fdk_player *p)
{
    return p ? p->t : 0;
}

/* the actual free: out of its group, the track and the values */
static void player_release(fdk_player *p)
{
    if (p->group) { /* unlink from the group */
        if (p->prev) p->prev->next = p->next;
        else p->group->head = p->next;
        if (p->next) p->next->prev = p->prev;
        if (p->group->current == p)
            p->group->current = NULL;
    }
    fdk_track_free(p->track);
    free(p->values);
    free(p);
}

void fdk_player_free(fdk_player *p)
{
    if (!p)
        return;
    player_disarm(p);
    if (p->in_cb) { /* freed when its own callback returned */
        p->dead = true;
        return;
    }
    player_release(p);
}

/* ------------------------------------------------------------- groups --- */

fdk_group *fdk_group_new(fdk_window *win, bool sequential)
{
    fdk_group *g = calloc(1, sizeof *g);
    if (!g)
        fdk__set_error("fdk_group_new: out of memory");
    g->win = win;
    g->sequential = sequential;
    return g;
}

int fdk_group_add(fdk_group *g, fdk_player *p)
{
    if (!g || !p || p->group) {
        fdk__set_error("fdk_group_add: bad argument");
        return -1;
    }
    if (p->win != g->win) {
        player_disarm(p);
        p->win = g->win;
        if (p->playing)
            player_arm(p);
    }
    p->group = g;
    p->next = g->head;
    if (g->head)
        g->head->prev = p;
    g->head = p;
    return 0;
}

/* the player that finished advanced a sequential group */
static void group_advance(struct fdk_group *g, fdk_player *done)
{
    if (!g->sequential || g->current != done)
        return;
    /* the next player in registration order: the list is newest first */
    fdk_player *next = NULL;
    for (fdk_player *p = g->head; p && p != done; p = p->next)
        next = p;
    g->current = next;
    if (next)
        player_start(next);
}

void fdk_group_play(fdk_group *g)
{
    if (!g)
        return;
    if (!g->sequential) {
        for (fdk_player *p = g->head; p; p = p->next)
            player_start(p);
        return;
    }
    fdk_player *first = g->head;
    if (!first)
        return;
    while (first->next)
        first = first->next;
    for (fdk_player *p = g->head; p; p = p->next)
        if (p != first)
            player_reset(p);
    g->current = first;
    player_start(first);
}

void fdk_group_cancel(fdk_group *g)
{
    if (!g)
        return;
    g->current = NULL;
    for (fdk_player *p = g->head; p; p = p->next)
        fdk_player_cancel(p);
}

bool fdk_group_finished(const fdk_group *g)
{
    if (!g)
        return false;
    if (!g->head)
        return true;
    for (fdk_player *p = g->head; p; p = p->next)
        if (!p->finished)
            return false;
    return true;
}

void fdk_group_free(fdk_group *g)
{
    if (!g)
        return;
    for (fdk_player *p = g->head; p; p = p->next)
        p->group = NULL;
    free(g);
}
