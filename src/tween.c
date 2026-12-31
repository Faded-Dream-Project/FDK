/*
 * fdk_tween — property animation on the object system, built on the
 * tracks and players (animation.c).
 *
 * A tween holds a list of destinations: a numeric property (INT, DOUBLE
 * or BOOL) of an fdk_object and the value it should reach. fdk_tween_run
 * samples a tween track from the properties' current values to their
 * destinations on a clock (a window's frame clock, or the core timers)
 * and writes every sampled value with fdk_object_set_property, so the
 * validators, the "notify" signals and the bindings of the properties
 * see the animation as a series of ordinary writes. The last write is
 * the exact destination.
 *
 * Interruption: running again (or towards other destinations) starts
 * from the values the properties hold now, so a retargeted tween
 * continues from where it is. Reduced motion writes the destinations at
 * once and finishes. The objects are referenced for the tween's
 * lifetime; freeing a tween stops it where it is (fdk_tween_cancel does
 * the same and keeps the tween).
 */
#include "fdk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    fdk_object *obj;    /* referenced */
    char *name;
    fdk_value_type type;
    double to;
} tween_target;

struct fdk_tween {
    fdk_window *win;    /* the clock; NULL: the core timers */
    tween_target *targets;
    int n, cap;
    fdk_player *player; /* the running animation */
    fdk_tween_fn done;
    void *user;
    bool finished;
    bool in_cb, dead;
};

static void tween_free_now(fdk_tween *t)
{
    for (int i = 0; i < t->n; i++) {
        if (t->targets[i].obj)
            fdk_object_unref(t->targets[i].obj);
        free(t->targets[i].name);
    }
    free(t->targets);
    free(t);
}

/* the property's own type decides the write: an integer property gets
 * the nearest integer, a bool one the half of the way */
static void write_target(const tween_target *tg, double value)
{
    fdk_value v;
    switch (tg->type) {
    case FDK_VALUE_INT:
        fdk_value_set_int(&v, (int64_t)llround(value));
        break;
    case FDK_VALUE_BOOL:
        fdk_value_set_bool(&v, value >= 0.5);
        break;
    default:
        fdk_value_set_double(&v, value);
        break;
    }
    fdk_object_set_property(tg->obj, tg->name, &v);
}

static double read_target(const tween_target *tg)
{
    fdk_value v;
    if (fdk_object_get_property(tg->obj, tg->name, &v) != 0)
        return 0;
    double d = fdk_value_as_double(&v);
    fdk_value_clear(&v);
    return d;
}

static void tween_step(const double *values, int n, bool finished, void *user)
{
    fdk_tween *t = user;
    t->in_cb = true;
    for (int i = 0; i < n && i < t->n && !t->dead; i++)
        write_target(&t->targets[i], values[i]);
    if (finished && !t->dead) {
        t->finished = true;
        if (t->done)
            t->done(t, t->user);
    }
    t->in_cb = false;
    if (t->dead)
        tween_free_now(t); /* freed from its own callback: when it returned */
}

fdk_tween *fdk_tween_new(fdk_window *clock)
{
    fdk_tween *t = calloc(1, sizeof *t);
    if (!t)
        fdk__set_error("fdk_tween_new: out of memory");
    t->win = clock;
    return t;
}

static tween_target *tween_find(fdk_tween *t, fdk_object *obj, const char *name)
{
    for (int i = 0; i < t->n; i++)
        if (t->targets[i].obj == obj && strcmp(t->targets[i].name, name) == 0)
            return &t->targets[i];
    return NULL;
}

int fdk_tween_to(fdk_tween *t, fdk_object *obj, const char *property, double to)
{
    if (!t || !obj || !property || !isfinite(to)) {
        fdk__set_error("fdk_tween_to: bad argument");
        return -1;
    }
    int index = fdk_type_find_property(fdk_object_type(obj), property);
    const fdk_property_info *info =
        index >= 0 ? fdk_type_property(fdk_object_type(obj), index) : NULL;
    if (!info) {
        fdk__set_error("fdk_tween_to: %s has no property %s", fdk_type_name(fdk_object_type(obj)),
                       property);
        return -1;
    }
    if (!(info->flags & FDK_PROP_WRITE)) {
        fdk__set_error("fdk_tween_to: %s.%s is read-only", fdk_type_name(fdk_object_type(obj)),
                       property);
        return -1;
    }
    if (info->type != FDK_VALUE_INT && info->type != FDK_VALUE_DOUBLE &&
        info->type != FDK_VALUE_BOOL) {
        fdk__set_error("fdk_tween_to: %s.%s is not a number (only INT, DOUBLE and BOOL "
                       "properties tween)",
                       fdk_type_name(fdk_object_type(obj)), property);
        return -1;
    }
    tween_target *tg = tween_find(t, obj, property);
    if (tg) {
        tg->to = to;
        return 0;
    }
    if (t->n == t->cap) {
        int cap = t->cap ? t->cap * 2 : 4;
        tween_target *grown = realloc(t->targets, sizeof *grown * (size_t)cap);
        if (!grown) {
            fdk__set_error("fdk_tween_to: out of memory");
            return -1;
        }
        t->targets = grown;
        t->cap = cap;
    }
    tg = &t->targets[t->n];
    tg->name = strdup(property);
    if (!tg->name) {
        fdk__set_error("fdk_tween_to: out of memory");
        return -1;
    }
    tg->obj = fdk_object_ref(obj);
    tg->type = info->type;
    tg->to = to;
    t->n++;
    return 0;
}

/* the destinations written at once (the end of a reduced-motion run) */
static void tween_snap(fdk_tween *t)
{
    t->in_cb = true;
    for (int i = 0; i < t->n && !t->dead; i++)
        write_target(&t->targets[i], t->targets[i].to);
    t->finished = true;
    if (!t->dead && t->done)
        t->done(t, t->user);
    t->in_cb = false;
    if (t->dead)
        tween_free_now(t);
}

int fdk_tween_run(fdk_tween *t, double duration_s, fdk_curve curve)
{
    if (!t || t->n < 1 || !isfinite(duration_s) || duration_s < 0) {
        fdk__set_error("fdk_tween_run: bad argument (a tween needs a destination)");
        return -1;
    }
    fdk_tween_cancel(t);
    t->finished = false;
    fdk_design d;
    fdk_design_current(&d);
    if (d.reduce_motion) {
        tween_snap(t);
        return 0;
    }
    double *from = malloc((size_t)t->n * sizeof *from);
    double *to = malloc((size_t)t->n * sizeof *to);
    if (!from || !to) {
        free(from);
        free(to);
        fdk__set_error("fdk_tween_run: out of memory");
        return -1;
    }
    for (int i = 0; i < t->n; i++) {
        from[i] = read_target(&t->targets[i]);
        to[i] = t->targets[i].to;
    }
    fdk_track *track = fdk_track_tween(from, to, t->n, duration_s, curve);
    free(from);
    free(to);
    if (!track)
        return -1;
    t->player = fdk_player_new(track, t->win, tween_step, t);
    fdk_track_free(track);
    if (!t->player)
        return -1;
    fdk_player_play(t->player);
    return 0;
}

void fdk_tween_cancel(fdk_tween *t)
{
    if (!t)
        return;
    if (t->player) {
        fdk_player_free(t->player); /* stops where it is: no final write */
        t->player = NULL;
    }
}

bool fdk_tween_playing(const fdk_tween *t)
{
    return t && t->player && fdk_player_playing(t->player);
}

bool fdk_tween_finished(const fdk_tween *t)
{
    return t && t->finished;
}

int fdk_tween_count(const fdk_tween *t)
{
    return t ? t->n : 0;
}

void fdk_tween_on_done(fdk_tween *t, fdk_tween_fn done, void *user)
{
    if (!t)
        return;
    t->done = done;
    t->user = user;
}

void fdk_tween_free(fdk_tween *t)
{
    if (!t)
        return;
    if (t->in_cb) { /* freed when its own callback returned */
        t->dead = true;
        if (t->player)
            fdk_player_free(t->player);
        return;
    }
    if (t->player)
        fdk_player_free(t->player);
    tween_free_now(t);
}
