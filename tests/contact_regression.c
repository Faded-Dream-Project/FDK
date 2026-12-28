#include "../src/platform_wayland.c"
#include <assert.h>

#include <stdarg.h>

static struct wl_surface *origin;
static int sent;
static struct wl_proxy *new_source(struct wl_proxy *p, uint32_t op,
                                   const struct wl_interface *iface, ...)
{
    assert(op==DDM_CREATE_DATA_SOURCE && iface==&wl_data_source_interface);
    return p;
}
static int listen_source(struct wl_proxy *p, void (**fn)(void), void *data)
{
    (void)p; (void)fn; (void)data;
    return 0;
}
static int flush_source(struct wl_display *d) { (void)d; return 0; }
static void capture(struct wl_proxy *p, uint32_t op, ...)
{
    if (p!=(struct wl_proxy *)wl.data_device) return;
    assert(op==0);
    va_list ap;
    va_start(ap,op);
    assert(va_arg(ap,struct wl_data_source *)==wl.drag_source);
    assert(va_arg(ap,struct wl_surface *)==origin);
    assert(!va_arg(ap,struct wl_surface *));
    assert(va_arg(ap,uint32_t)==42);
    va_end(ap);
    sent++;
}

static void *identity(struct wl_proxy *p) { return p; }

static fdk_event next(fdk_event_type type)
{
    fdk_event e;
    assert(fdk_next_event(&e) && e.type == type);
    return e;
}

int main(void)
{
    /* A receiver may abandon a paste at any point. */
    int peer[2];
    assert(pipe(peer)==0);
    close(peer[0]);
    wl.clip_text=strdup("cancelled");
    data_source_send(NULL,NULL,"text/plain;charset=utf-8",peer[1]);
    free(wl.clip_text);
    wl.clip_text=NULL;
    fdk_window w = { .buffer_scale = 2 };
    wl.ptr_focus = &w;
    pointer_axis(NULL,NULL,0,0,640);
    assert(next(FDK_EVENT_SCROLL).as.scroll.dy == -0.25f);
    assert(!fdk__events_pending());
    pointer_axis(NULL,NULL,0,0,1920);
    next(FDK_EVENT_SCROLL);
    assert(next(FDK_EVENT_POINTER_WHEEL).as.wheel.dy == -1);
    fdk__wl_proxy_get_user_data = identity;
    touch_down(NULL,NULL,1,0,(void *)&w,10,0,0);
    assert(next(FDK_EVENT_TOUCH).as.touch.phase == FDK_CONTACT_BEGIN);
    touch_down(NULL,NULL,2,0,(void *)&w,11,256,0);
    assert(next(FDK_EVENT_TOUCH).as.touch.x == 2);
    touch_motion(NULL,NULL,0,11,512,0);
    assert(next(FDK_EVENT_GESTURE).as.gesture.scale == 2);
    assert(next(FDK_EVENT_TOUCH).as.touch.x == 4);
    touch_up(NULL,NULL,3,0,11);
    assert(next(FDK_EVENT_TOUCH).as.touch.phase == FDK_CONTACT_END);
    touch_cancel(NULL,NULL);
    assert(next(FDK_EVENT_TOUCH).as.touch.phase == FDK_CONTACT_CANCEL);
    tablet_device tool = { .event.type = FDK_EVENT_TABLET };
    union input_arg args[3] = { { .u=42 }, { .u=0 }, { .object=(void *)&w } };
#define SEND(i) tablet_dispatch(&zwp_tablet_tool_v2_interface,&tool,i,zwp_tablet_tool_v2_events+i,args)
    SEND(6);
    SEND(8);
    args[0].i=384; args[1].i=256;
    SEND(10);
    args[0].u=65535;
    SEND(11);
    SEND(18);
    fdk_event e = next(FDK_EVENT_TABLET);
    assert(e.window == &w && e.as.tablet.x==3 && e.as.tablet.y==2 &&
           e.as.tablet.down && e.as.tablet.pressure==1);
    args[0].u=FDK_TOOL_ERASER; SEND(0);
    args[0].i=-256; args[1].i=512; SEND(13);
    args[0].u=300; SEND(18);
    e=next(FDK_EVENT_TABLET);
    assert(e.time==300 && e.as.tablet.tool==FDK_TOOL_ERASER &&
           e.as.tablet.tilt_x==-1 && e.as.tablet.tilt_y==2);
    tablet_device pad={.event.type=FDK_EVENT_TABLET_PAD};
    pad.pad=&pad;
#define PAD(i) tablet_dispatch(&zwp_tablet_pad_v2_interface,&pad,i,zwp_tablet_pad_v2_events+i,args)
    PAD(5);
    args[0].u=77; args[1].u=3; args[2].u=1; PAD(4);
    e=next(FDK_EVENT_TABLET_PAD);
    assert(e.window==&w && e.time==77 && e.as.pad.index==3 && e.as.pad.value==1);
    tablet_device ring={.pad=&pad,.event.type=FDK_EVENT_TABLET_PAD};
#define RING(i) tablet_dispatch(&zwp_tablet_pad_ring_v2_interface,&ring,i,zwp_tablet_pad_ring_v2_events+i,args)
    args[0].i=90*256; RING(1); RING(3);
    e=next(FDK_EVENT_TABLET_PAD);
    assert(e.as.pad.kind==FDK_PAD_RING && e.as.pad.value==90);
    RING(2); RING(3);
    assert(next(FDK_EVENT_TABLET_PAD).as.pad.stopped);
    tablet_device strip={.pad=&pad,.event.type=FDK_EVENT_TABLET_PAD};
#define STRIP(i) tablet_dispatch(&zwp_tablet_pad_strip_v2_interface,&strip,i,zwp_tablet_pad_strip_v2_events+i,args)
    args[0].u=65535; STRIP(1); STRIP(3);
    e=next(FDK_EVENT_TABLET_PAD);
    assert(e.as.pad.kind==FDK_PAD_STRIP && e.as.pad.value==1);
    tablet_device group={.pad=&pad,.event.type=FDK_EVENT_TABLET_PAD};
    args[0].u=33; args[1].u=67; args[2].u=2;
    tablet_dispatch(&zwp_tablet_pad_group_v2_interface,&group,5,
                    zwp_tablet_pad_group_v2_events+5,args);
    e=next(FDK_EVENT_TABLET_PAD);
    assert(e.as.pad.kind==FDK_PAD_MODE && e.as.pad.mode==2 && e.serial==67);
    PAD(6); PAD(4);
    assert(!fdk__events_pending());
    fdk_input_device dev;
    assert(fdk_input_devices(NULL,1)==-1);
    if (fdk_input_devices(&dev,1)>0) assert(!strncmp(dev.node,"/dev/input/event",16));
    wl.n_outputs=2;
    wl.outputs[0].scale=1; wl.outputs[1].scale=2;
    wl_window surface = { .entered = 1 };
    assert(preferred_scale(&surface)==120);
    surface.entered=3;
    assert(preferred_scale(&surface)==240);
    surface.preferred=150;
    assert(preferred_scale(&surface)==150 && scaled_extent(101,150)==126);
    w.backend=&surface;
    surface.surface=origin=(struct wl_surface *)&w;
    wl.ddm=(struct wl_data_device_manager *)&surface;
    wl.seat=(struct wl_seat *)&w;
    wl.data_device=(struct wl_data_device *)&wl;
    wl.last_serial=42;
    fdk__wl_proxy_marshal_constructor=new_source;
    fdk__wl_proxy_marshal=capture;
    fdk__wl_proxy_add_listener=listen_source;
    fdk__wl_display_flush=flush_source;
    /* Wire values from xdg-decoration. Server mode suppresses our bar
     * only at the surface configure boundary, and client mode restores it. */
    w.csd=true;
    surface.configured=true;
    surface.pool=(void *)&surface;
    surface.scale120=120;
    surface.logical_w=w.canvas.w=640;
    surface.logical_h=w.canvas.h=480;
    decoration_configure(&w,NULL,2);
    assert(w.csd);
    apply_configure(&w,1);
    assert(!w.csd);
    next(FDK_EVENT_WINDOW_EXPOSE);
    decoration_configure(&w,NULL,1);
    assert(!w.csd);
    apply_configure(&w,2);
    assert(w.csd);
    next(FDK_EVENT_WINDOW_EXPOSE);
    surface.pool=NULL;
    assert(wl_drag_start(&w,(const char *[]){"text/plain"},1)==0 && sent==1);
    /* A timer must skip a frame if both buffers still belong to the
     * compositor. No dispatch function is installed on this fake display. */
    fdk__backend=&wayland_backend;
    w.backend_name="wayland";
    wl.ptr_focus=&w;
    wl.pointer=(struct wl_pointer *)&w;
    wl.cursor_ready=true;
    wl.cursor_w=wl.cursor_h=1;
    wl.cursor_inflight[0]=wl.cursor_inflight[1]=true;
    uint32_t frames[]={0xff010203,0xff040506};
    assert(!fdk_window_set_cursor_frames(&w,frames,1,1,0,0,2,20));
    frames[0]=0;
    assert(fdk__cursor_frame(&w)->argb[0]==0xff010203);
    fdk__cursor_stop(&w);
    fdk__async_shutdown();
    return 0;
}
