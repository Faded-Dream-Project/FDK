/* Wheel detents keep their existing per-widget step. A touchpad sends
 * fractional distances followed by a stop. Decay velocity in real time. */
static void scroll_stop(fdk_widget *w)
{
    if (w->inertia) fdk_timer_cancel(w->inertia);
    w->inertia=0;
    w->velocity=0;
}

static bool scroll_distance(fdk_widget *w,double delta)
{
    double distance=w->fraction+delta;
    int whole=(int)distance;
    w->fraction=distance-whole;
    int before=w->scroll;
    if (whole) fdk_widget_set_scroll(w,before+whole);
    return !whole || w->scroll!=before;
}

static void scroll_step(void *user)
{
    fdk_widget *w=user;
    uint64_t now=fdk_time_ms();
    double dt=(double)(now-w->inertia_time);
    w->inertia_time=now;
    double decay=exp(-dt/240.);
    double distance=w->velocity*240.*(1.-decay);
    w->velocity*=decay;
    if (!scroll_distance(w,distance) || fabs(w->velocity)<.01)
        scroll_stop(w);
}

static bool scroll_smooth(fdk_widget *w,const fdk_event *e)
{
    if (e->as.scroll.source!=FDK_SCROLL_FINGER &&
        e->as.scroll.source!=FDK_SCROLL_CONTINUOUS) return false;
    while (w && !w->scrolled && w->type!=FDK_W_LIST &&
           w->type!=FDK_W_TEXTEDIT && w->type!=FDK_W_TEXTVIEW) w=w->parent;
    if (!w) return false;
    unsigned dt=e->time-w->scroll_time;
    if (e->as.scroll.stopped) {
        if (e->as.scroll.source==FDK_SCROLL_FINGER && dt<100 &&
            fabs(w->velocity)>.03 && !w->inertia) {
            w->inertia_time=fdk_time_ms();
            w->inertia=fdk_timer_every(16,scroll_step,w);
        }
        return true;
    }
    if (!e->as.scroll.dy) return false;
    if (w->inertia || dt>100) scroll_stop(w);
    double dy=-e->as.scroll.dy*10.*fdk_window_scale(w->win);
    if (dt && dt<=100) w->velocity=.35*w->velocity+.65*dy/dt;
    w->scroll_time=e->time;
    if (!scroll_distance(w,dy)) scroll_stop(w);
    return true;
}
