/* Included by platform_wayland.c after the seat state and protocol tables. */
#include <math.h>
#include "tablet_protocol.inc"

static float input_coord(fdk_window *win, int32_t fixed)
{
    return (float)fixed / 256 * fdk_window_scale(win);
}

static void touch_emit(fdk_event *e, fdk_contact_phase phase)
{
    e->as.touch.phase = phase;
    fdk__push_event(e);
    if (phase == FDK_CONTACT_END || phase == FDK_CONTACT_CANCEL)
        e->window = NULL;
}

static void touch_cancel(void *data, struct wl_proxy *proxy)
{
    (void)data; (void)proxy;
    /* a cancelled pinch ends the gesture cleanly: the recognizers
     * get a zeroed GESTURE with cancelled set instead of silence */
    int active = 0;
    fdk_window *gwin = NULL;
    for (int i = 0; i < 32; i++)
        if (wl.contacts[i].window) {
            if (!gwin)
                gwin = wl.contacts[i].window;
            active++;
        }
    if (active >= 2 && gwin) {
        fdk_event g = { .type = FDK_EVENT_GESTURE, .window = gwin };
        g.as.gesture.cancelled = true;
        fdk__push_event(&g);
    }
    for (int i = 0; i < 32; i++)
        if (wl.contacts[i].window) touch_emit(&wl.contacts[i], FDK_CONTACT_CANCEL);
}

static void touch_down(void *data, struct wl_proxy *proxy, uint32_t serial,
                       uint32_t time, struct wl_surface *surface, int32_t id,
                       int32_t x, int32_t y)
{
    (void)data; (void)proxy; (void)time;
    if (!surface) return;
    fdk_window *win = fdk__wl_proxy_get_user_data((struct wl_proxy *)surface);
    if (!win) return;
    wl.last_serial = serial;
    for (int i = 0; i < 32; i++) {
        fdk_event *e = &wl.contacts[i];
        if (e->window) continue;
        e->type = FDK_EVENT_TOUCH;
        e->window = win;
        e->time = time;
        e->serial = serial;
        e->as.touch.id = id;
        e->as.touch.x = input_coord(win,x);
        e->as.touch.y = input_coord(win,y);
        touch_emit(e, FDK_CONTACT_BEGIN);
        return;
    }
}

static void touch_up(void *data, struct wl_proxy *proxy, uint32_t serial,
                     uint32_t time, int32_t id)
{
    (void)data; (void)proxy; (void)time;
    wl.last_serial = serial;
    for (int i = 0; i < 32; i++)
        if (wl.contacts[i].window && wl.contacts[i].as.touch.id == id) {
            wl.contacts[i].time = time;
            touch_emit(&wl.contacts[i], FDK_CONTACT_END);
        }
}

static void touch_motion(void *data, struct wl_proxy *proxy, uint32_t time,
                         int32_t id, int32_t x, int32_t y)
{
    (void)data; (void)proxy; (void)time;
    fdk_event *e = NULL;
    for (int i = 0; i < 32; i++)
        if (wl.contacts[i].window && wl.contacts[i].as.touch.id == id)
            e = &wl.contacts[i];
    if (!e) return;
    float nx = input_coord(e->window,x), ny = input_coord(e->window,y);
    fdk_event *other = NULL;
    for (int i = 0; i < 32; i++) {
        fdk_event *p = &wl.contacts[i];
        if (p != e && p->window == e->window) {
            if (other) { other = NULL; break; }
            other = p;
        }
    }
    if (other) {
        float ax = e->as.touch.x - other->as.touch.x;
        float ay = e->as.touch.y - other->as.touch.y;
        float bx = nx - other->as.touch.x, by = ny - other->as.touch.y;
        float length = hypotf(ax,ay);
        fdk_event g = { .type = FDK_EVENT_GESTURE, .window = e->window,
                        .time = time };
        g.as.gesture.dx = (bx - ax) / 2;
        g.as.gesture.dy = (by - ay) / 2;
        g.as.gesture.scale = length ? hypotf(bx,by) / length : 1;
        g.as.gesture.rotation = atan2f(ax*by-ay*bx, ax*bx+ay*by);
        fdk__push_event(&g);
    }
    e->as.touch.x = nx;
    e->as.touch.y = ny;
    e->time = time;
    touch_emit(e, FDK_CONTACT_UPDATE);
}

static void touch_frame(void *data, struct wl_proxy *proxy)
{
    (void)data; (void)proxy;
}

static void (*touch_listener[])(void) = {
    (void (*)(void))touch_down, (void (*)(void))touch_up,
    (void (*)(void))touch_motion, (void (*)(void))touch_frame,
    (void (*)(void))touch_cancel
};

/* Each server-created proxy has its own state. The same dispatcher
 * follows the protocol's new_id events for pads, groups and tools. */
typedef struct tablet_device {
    struct tablet_device *next, *pad;
    unsigned rings, strips, groups;
    struct wl_proxy *proxy;
    fdk_event event;
} tablet_device;
static tablet_device *devices;

static int tablet_dispatch(const void *impl, void *target, uint32_t opcode,
                           const struct wl_message *msg, union input_arg *args)
{
    (void)opcode;
    const struct wl_interface *iface = impl;
    if (msg->signature[0] == 'n') {
        tablet_device *child = calloc(1,sizeof *child);
        if (!child) return -1;
        child->next = devices;
        devices = child;
        child->proxy = args[0].object;
        child->event.type = FDK_EVENT_TABLET;
        if (msg->types[0] == &zwp_tablet_pad_v2_interface) {
            child->pad = child;
        } else if (iface == &zwp_tablet_pad_v2_interface ||
                   iface == &zwp_tablet_pad_group_v2_interface) {
            tablet_device *parent = fdk__wl_proxy_get_user_data(target);
            child->pad = parent->pad;
            if (child->pad) {
                if (!strcmp(msg->name,"ring"))
                    child->event.as.pad.index = child->pad->rings++;
                else if (!strcmp(msg->name,"strip"))
                    child->event.as.pad.index = child->pad->strips++;
                else child->event.as.pad.index = child->pad->groups++;
            }
        }
        if (child->pad) child->event.type = FDK_EVENT_TABLET_PAD;
        return add_dispatcher(child->proxy, tablet_dispatch, msg->types[0], child);
    }
    tablet_device *device = fdk__wl_proxy_get_user_data(target);
    if (!device) return 0;
    fdk_event *e = &device->event;
    const char *name = msg->name;
    if (!strcmp(name,"removed")) {
        if (device->pad == device)
            for (tablet_device *d = devices; d; d = d->next)
                if (d->pad == device) d->pad = NULL;
        tablet_device **p = &devices;
        while (*p && *p != device) p = &(*p)->next;
        if (*p) *p = device->next;
        fdk__wl_proxy_marshal(target, iface == &zwp_tablet_v2_interface ? 0u : 1u);
        fdk__wl_proxy_destroy(target);
        free(device);
        return 0;
    }
    if (device->pad) {
        fdk_event *pad = &device->pad->event;
        if (!strcmp(name,"enter")) {
            pad->window = fdk__wl_proxy_get_user_data(args[2].object);
            pad->serial = args[0].u;
        } else if (!strcmp(name,"leave")) {
            pad->window = NULL;
        } else if (!strcmp(name,"button")) {
            pad->time = args[0].u;
            pad->as.pad.kind = FDK_PAD_BUTTON;
            pad->as.pad.index = args[1].u;
            pad->as.pad.value = args[2].u != 0;
            if (pad->window) fdk__push_event(pad);
        } else if (!strcmp(name,"mode_switch")) {
            e->time = args[0].u;
            e->serial = args[1].u;
            e->as.pad.kind = FDK_PAD_MODE;
            e->as.pad.mode = args[2].u;
            e->window = pad->window;
            if (e->window) fdk__push_event(e);
        } else if (!strcmp(name,"angle")) {
            e->as.pad.value = args[0].i / 256.f;
        } else if (!strcmp(name,"position")) {
            e->as.pad.value = args[0].u / 65535.f;
        } else if (!strcmp(name,"stop")) {
            e->as.pad.stopped = true;
        } else if (!strcmp(name,"frame")) {
            e->as.pad.kind = iface == &zwp_tablet_pad_ring_v2_interface ?
                             FDK_PAD_RING : FDK_PAD_STRIP;
            e->window = pad->window;
            e->time = args[0].u;
            if (e->window) fdk__push_event(e);
            e->as.pad.stopped = false;
        }
        return 0;
    }
    if (iface != &zwp_tablet_tool_v2_interface) return 0;
    if (!strcmp(name,"type")) e->as.tablet.tool = args[0].u;
    if (!strcmp(name,"proximity_in")) {
        e->serial = wl.last_serial = args[0].u;
        e->window = args[2].object ? fdk__wl_proxy_get_user_data(args[2].object) : NULL;
        e->as.tablet.proximity = true;
    }
    if (!e->window) return 0;
    if (!strcmp(name,"motion")) {
        e->as.tablet.x = input_coord(e->window,args[0].i);
        e->as.tablet.y = input_coord(e->window,args[1].i);
    } else if (!strcmp(name,"pressure")) e->as.tablet.pressure = args[0].u / 65535.f;
    else if (!strcmp(name,"tilt")) {
        e->as.tablet.tilt_x = args[0].i / 256.f;
        e->as.tablet.tilt_y = args[1].i / 256.f;
    } else if (!strcmp(name,"button")) {
        e->as.tablet.button = args[1].u;
        e->as.tablet.button_down = args[2].u != 0;
    } else if (!strcmp(name,"down")) e->as.tablet.down = true;
    else if (!strcmp(name,"up")) e->as.tablet.down = false;
    else if (!strcmp(name,"proximity_out")) {
        e->as.tablet.proximity = false;
        e->as.tablet.down = false;
    } else if (!strcmp(name,"frame")) {
        e->time = args[0].u;
        fdk__push_event(e);
        e->as.tablet.button = 0;
        if (!e->as.tablet.proximity) e->window = NULL;
    }
    return 0;
}
