#include "fdk/fdk.h"
#include <math.h>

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
