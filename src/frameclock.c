/* frameclock.c — the frame clock of a window (fdk.h, "frame clock").
 *
 * A frame runs when its timer fires and the platform owes no present:
 * under Wayland a present is outstanding until the compositor's frame
 * callback answers, so a frame that falls due meanwhile waits for that
 * answer and runs right after it — the frame is drawn just after the
 * previous one reached the screen and never queues a second one. A
 * compositor that does not answer for a quarter of a second (occluded
 * or very slow) gets frames at the refresh rate again. Under X11 and
 * Windows nothing answers, and the frames follow the refresh interval
 * from the last frame's start, so a slow frame delays the next one but
 * never produces a burst.
 *
 * The refresh interval is estimated from the intervals between the
 * presentations the platform timestamps (Wayland): the shortest one
 * seen is the refresh, since a slow frame spans two of them. Without
 * timestamps 60 Hz is assumed. */
#include "fdk_internal.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define FC_DEFAULT_REFRESH_US 16667  /* 60 Hz when nothing is known */
#define FC_MIN_REFRESH_US 4000       /* 250 Hz: below this a gap is noise */
#define FC_MAX_REFRESH_US 100000     /* 10 Hz */
#define FC_PRESENT_WAIT_US 250000    /* a present the compositor never acked */

typedef struct fc_cb {
    uint64_t id;
    fdk_frame_fn fn;
    void *user;
    bool removed;         /* taken out during its own frame */
    struct fc_cb *next;
} fc_cb;

typedef struct {
    fdk_window *win;
    fc_cb *cbs;            /* registration order */
    uint64_t next_id;
    fdk_timer timer;       /* the armed frame timer */
    bool armed;
    bool in_frame;
    bool occluded;
    int64_t due_us;        /* when the armed timer is due */
    int64_t last_fire_us;  /* when the last frame ran (0: none) */
    int64_t pending_since_us; /* since when a present is outstanding (0: none) */
    int64_t presentation_us;  /* the last presentation (0: the platform
                               * cannot tell, or none yet) */
    int64_t refresh_us;    /* 0: unknown */
    uint64_t presented;    /* presentations the platform reported */
    uint64_t frames;
    fdk_frame_times last;  /* the last frame's times */
} fc;

static void fire(void *user);

static void arm(fc *c, int64_t due_us)
{
    if (c->armed) {
        fdk_timer_cancel(c->timer);
        c->armed = false;
    }
    int64_t now = (int64_t)fdk_time_us();
    int64_t ms = (due_us - now + 999) / 1000;
    if (ms < 0)
        ms = 0;
    if (ms > INT32_MAX)
        ms = INT32_MAX;
    c->due_us = due_us;
    c->timer = fdk_timer_after((int)ms, fire, c->win);
    c->armed = c->timer != FDK_TIMER_NONE;
}

static void unlink_removed(fc *c)
{
    fc_cb **p = &c->cbs;
    while (*p) {
        fc_cb *cb = *p;
        if (cb->removed) {
            *p = cb->next;
            free(cb);
        } else {
            p = &cb->next;
        }
    }
}

static fc *clock_of(fdk_window *win)
{
    if (!win->frameclock) {
        fc *c = calloc(1, sizeof *c);
        if (!c)
            return NULL;
        c->win = win;
        win->frameclock = c;
    }
    return win->frameclock;
}

static void run_frame(fc *c, int64_t now)
{
    fdk_window *win = c->win;
    c->frames++;
    fdk_frame_times t = {
        .frame_counter = c->frames,
        .frame_time_us = now,
        .presentation_time_us = c->presentation_us,
        .refresh_interval_us = c->refresh_us,
    };
    c->last = t;
    c->last_fire_us = now;
    c->in_frame = true;
    for (fc_cb *cb = c->cbs; cb; cb = cb->next) {
        if (cb->removed)
            continue;
        if (!cb->fn(win, &t, cb->user))
            cb->removed = true;
    }
    c->in_frame = false;
    unlink_removed(c);
    if (!c->cbs)
        return; /* the clock stops with its last callback */
    int64_t refresh = c->refresh_us ? c->refresh_us : FC_DEFAULT_REFRESH_US;
    int64_t next = c->last_fire_us + refresh;
    if (next <= now)
        next = now + refresh; /* a late frame delays the next, no burst */
    arm(c, next);
}

static void fire(void *user)
{
    fdk_window *win = user;
    fc *c = win->frameclock;
    if (!c)
        return;
    c->armed = false;
    c->timer = FDK_TIMER_NONE;
    if (!c->cbs || c->occluded)
        return;
    int64_t now = (int64_t)fdk_time_us();
    if (fdk_window_frame_pending(win)) {
        /* The compositor's answer runs the frame (fdk__frameclock_presented
         * re-arms the clock for it), so this fire only leaves one timer
         * behind: the way out when no answer comes — a present that was
         * never committed, or a compositor that withholds its frames.
         * It is not a poll: a timer that fired and ran no frame would
         * still be reported to the loop as a tick, and a loop drawing on
         * every tick would present frames the compositor has not asked
         * for (a slow frame — one drawn for longer than the refresh
         * interval — made that happen on every second frame). */
        if (!c->pending_since_us)
            c->pending_since_us = now ? now : 1;
        if (now - c->pending_since_us < FC_PRESENT_WAIT_US) {
            arm(c, c->pending_since_us + FC_PRESENT_WAIT_US);
            return;
        }
        /* nobody answers: frames at the refresh rate from now on, until
         * a presentation is reported (that starts the wait anew) */
    } else {
        c->pending_since_us = 0;
    }
    run_frame(c, now);
}

uint64_t fdk_window_add_frame_callback(fdk_window *win, fdk_frame_fn fn,
                                       void *user)
{
    if (!win || !fn) {
        fdk__set_error("fdk_window_add_frame_callback: bad argument");
        return 0;
    }
    fc *c = clock_of(win);
    fc_cb *cb = calloc(1, sizeof *cb);
    if (!c || !cb) {
        free(cb);
        fdk__set_error("fdk_window_add_frame_callback: out of memory");
        return 0;
    }
    cb->fn = fn;
    cb->user = user;
    cb->id = c->next_id + 1;
    c->next_id = cb->id;
    fc_cb **p = &c->cbs;
    while (*p)
        p = &(*p)->next;
    *p = cb;
    if (!c->armed && !c->occluded && !c->in_frame)
        arm(c, (int64_t)fdk_time_us()); /* the first frame on the next poll */
    return cb->id;
}

void fdk_window_remove_frame_callback(fdk_window *win, uint64_t id)
{
    if (!win || !win->frameclock)
        return;
    fc *c = win->frameclock;
    for (fc_cb *cb = c->cbs; cb; cb = cb->next) {
        if (cb->id != id || cb->removed)
            continue;
        cb->removed = true;
        if (!c->in_frame)
            unlink_removed(c);
        break;
    }
    if (!c->cbs && c->armed) {
        fdk_timer_cancel(c->timer);
        c->armed = false;
        c->timer = FDK_TIMER_NONE;
    }
}

int fdk_window_frame_times(const fdk_window *win, fdk_frame_times *out)
{
    if (!win || !out) {
        fdk__set_error("fdk_window_frame_times: bad argument");
        return -1;
    }
    memset(out, 0, sizeof *out);
    if (!win->frameclock || !((fc *)win->frameclock)->frames)
        return 0;
    *out = ((fc *)win->frameclock)->last;
    return 1;
}

void fdk__frameclock_presented(fdk_window *win, int64_t monotonic_us)
{
    if (!win || !win->frameclock)
        return;
    fc *c = win->frameclock;
    int64_t now = (int64_t)fdk_time_us();
    c->presented++;
    c->pending_since_us = 0;
    if (monotonic_us > 0) {
        if (c->presentation_us > 0 && monotonic_us > c->presentation_us) {
            int64_t gap = monotonic_us - c->presentation_us;
            if (gap >= FC_MIN_REFRESH_US && gap <= FC_MAX_REFRESH_US &&
                (!c->refresh_us || gap < c->refresh_us))
                c->refresh_us = gap;
        }
        c->presentation_us = monotonic_us;
    }
    /* a frame waiting for this answer runs now, unless the last frame
     * ran just before the present (then the scheduled one is kept) */
    if (c->cbs && c->armed && !c->occluded) {
        int64_t refresh = c->refresh_us ? c->refresh_us : FC_DEFAULT_REFRESH_US;
        if (!c->last_fire_us || now - c->last_fire_us >= refresh / 2)
            arm(c, now);
    }
}

void fdk__frameclock_occluded(fdk_window *win, bool occluded)
{
    if (!win || !win->frameclock)
        return;
    fc *c = win->frameclock;
    if (c->occluded == occluded)
        return;
    c->occluded = occluded;
    if (occluded) {
        if (c->armed) {
            fdk_timer_cancel(c->timer);
            c->armed = false;
            c->timer = FDK_TIMER_NONE;
        }
        c->pending_since_us = 0;
    } else if (c->cbs && !c->armed) {
        arm(c, (int64_t)fdk_time_us());
    }
}

void fdk__frameclock_destroy(fdk_window *win)
{
    if (!win || !win->frameclock)
        return;
    fc *c = win->frameclock;
    if (c->armed)
        fdk_timer_cancel(c->timer);
    unlink_removed(c);
    fc_cb *cb = c->cbs;
    while (cb) {
        fc_cb *next = cb->next;
        free(cb);
        cb = next;
    }
    free(c);
    win->frameclock = NULL;
}
