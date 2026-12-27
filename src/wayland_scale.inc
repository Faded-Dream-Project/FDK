/* wp_fractional_scale_v1 supplies a preferred numerator over 120.
 * wp_viewport maps a buffer rounded to whole pixels to its logical size. */
static const struct wl_message scale_event[] = {{"preferred_scale","u",NULL}};
static const struct wl_message scale_destroy[] = {{"destroy","",NULL}};
static const struct wl_interface scale_iface = {
    "wp_fractional_scale_v1",1,1,scale_destroy,1,scale_event
};
static const struct wl_message viewport_requests[] = {
    {"destroy","",NULL},{"set_source","ffff",NULL},{"set_destination","ii",NULL}
};
static const struct wl_interface viewport_iface = {
    "wp_viewport",1,3,viewport_requests,0,NULL
};
static const struct wl_interface *scale_types[] = {&scale_iface,&wl_surface_interface};
static const struct wl_interface *viewport_types[] = {&viewport_iface,&wl_surface_interface};
static const struct wl_message scale_manager_requests[] = {
    {"destroy","",NULL},{"get_fractional_scale","no",scale_types}
};
static const struct wl_message viewporter_requests[] = {
    {"destroy","",NULL},{"get_viewport","no",viewport_types}
};
static const struct wl_interface scale_manager_iface = {
    "wp_fractional_scale_manager_v1",1,2,scale_manager_requests,0,NULL
};
static const struct wl_interface viewporter_iface = {
    "wp_viewporter",1,2,viewporter_requests,0,NULL
};

static unsigned preferred_scale(wl_window *st)
{
    if (st->forced_scale) return st->forced_scale * 120;
    if (st->preferred) return st->preferred;
    int factor = 1;
    for (int i = 0; i < wl.n_outputs; i++)
        if ((!st->entered || (st->entered & (1u << i))) && wl.outputs[i].scale > factor)
            factor = wl.outputs[i].scale;
    return (unsigned)factor * 120;
}

static int scaled_extent(int logical, unsigned numerator)
{
    int64_t n = ((int64_t)logical * numerator + 60) / 120;
    return n > 0 && n <= INT32_MAX ? (int)n : 0;
}

static void update_scale(fdk_window *win)
{
    wl_window *st = wl_state(win);
    unsigned scale = preferred_scale(st);
    if (scale == st->scale120) return;
    if (st->configured) copy_retire();
    st->scale120 = scale;
    st->scale = st->preferred ? 1 : (int)(scale / 120);
    win->buffer_scale = (int)((scale + 60) / 120);
    win->pixel_scale = scale / 120.0;
    fdk__wl_proxy_marshal((struct wl_proxy *)st->surface, WL_SURFACE_SET_BUFFER_SCALE,
                          st->scale);
    if (win->widgets) fdk_widget_set_scale(win,win->pixel_scale);
    if (st->configured) fit_surface(win);
    fdk__wl_ime_rect(win);
}

static void scale_preferred(void *data, struct wl_proxy *proxy, uint32_t scale)
{
    (void)proxy;
    wl_window *st = wl_state(data);
    if (!st->viewport || st->forced_scale || scale < 120 || scale > 480) return;
    st->preferred = scale;
    update_scale(data);
}

static void monitor_enter(void *data, struct wl_surface *surface, struct wl_output *out)
{
    (void)surface;
    for (int i = 0; i < wl.n_outputs; i++)
        if (wl.outputs[i].proxy == out) wl_state(data)->entered |= 1u << i;
    update_scale(data);
}

static void monitor_leave(void *data, struct wl_surface *surface, struct wl_output *out)
{
    (void)surface;
    for (int i = 0; i < wl.n_outputs; i++)
        if (wl.outputs[i].proxy == out) wl_state(data)->entered &= ~(1u << i);
    update_scale(data);
}

static void (*monitor_listener[])(void) = {
    (void (*)(void))monitor_enter, (void (*)(void))monitor_leave
};
static void (*preferred_listener[])(void) = { (void (*)(void))scale_preferred };

static void scale_destroy_window(wl_window *st)
{
    if (st->fractional) {
        fdk__wl_proxy_marshal(st->fractional,0);
        fdk__wl_proxy_destroy(st->fractional);
    }
    if (st->viewport) {
        fdk__wl_proxy_marshal(st->viewport,0);
        fdk__wl_proxy_destroy(st->viewport);
    }
}
