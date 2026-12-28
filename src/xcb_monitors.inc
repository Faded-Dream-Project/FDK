#ifdef FDK_HAVE_RANDR
#include <xcb/randr.h>
static struct {
    unsigned event;
    fdk_output outputs[32];
    int count;
} monitors;

static void read_monitors(void)
{
    xcb_randr_get_monitors_reply_t *r=xcb_randr_get_monitors_reply(server.c,
        xcb_randr_get_monitors(server.c,server.screen->root,1),NULL);
    if (!r) return;
    monitors.count=0;
    for (xcb_randr_monitor_info_iterator_t it=xcb_randr_get_monitors_monitors_iterator(r);
         it.rem && monitors.count<32;xcb_randr_monitor_info_next(&it)) {
        xcb_randr_monitor_info_t *m=it.data;
        double dpi=m->width_in_millimeters ? 25.4*m->width/m->width_in_millimeters : 96;
        int scale=dpi>=144 && dpi<=480 ? (int)(dpi/96+.5) : 1;
        monitors.outputs[monitors.count++]=(fdk_output){
            m->x,m->y,m->width,m->height,scale>4 ? 4 : scale};
    }
    free(r);
}

static void monitor_start(void)
{
    memset(&monitors,0,sizeof monitors);
    const xcb_query_extension_reply_t *ext=xcb_get_extension_data(server.c,&xcb_randr_id);
    if (!ext || !ext->present) return;
    xcb_randr_query_version_reply_t *v=xcb_randr_query_version_reply(server.c,
        xcb_randr_query_version(server.c,1,5),NULL);
    if (v && v->major_version==1 && v->minor_version>=5) {
        monitors.event=ext->first_event;
        xcb_randr_select_input(server.c,server.screen->root,
            XCB_RANDR_NOTIFY_MASK_SCREEN_CHANGE|XCB_RANDR_NOTIFY_MASK_CRTC_CHANGE|
            XCB_RANDR_NOTIFY_MASK_OUTPUT_CHANGE|XCB_RANDR_NOTIFY_MASK_RESOURCE_CHANGE);
        read_monitors();
    }
    free(v);
}

static void monitor_fit(fdk_window *w)
{
    if (!monitors.count || w->popup_parent || state(w)->foreign || getenv("FDK_SCALE")) return;
    /* Moving within a single output cannot change the window scale. */
    if (monitors.count==1) {
        double scale=monitors.outputs[0].scale>1 ? monitors.outputs[0].scale :
                                                    state(w)->desktop_scale;
        if (scale==fdk_window_scale(w)) return;
    }
    int x,y;
    if (x11_get_pos(w,&x,&y)) return;
    x+=w->canvas.w/2;
    y+=w->canvas.h/2;
    for (int i=0;i<monitors.count;i++) {
        fdk_output o=monitors.outputs[i];
        if (x<o.x || y<o.y || x>=o.x+o.width || y>=o.y+o.height) continue;
        double scale=o.scale>1 ? o.scale : state(w)->desktop_scale;
        double old=fdk_window_scale(w);
        if (scale<1 || scale==old) return;
        w->pixel_scale=scale;
        w->buffer_scale=(int)(scale+.5);
        if (w->widgets) fdk_widget_set_scale(w,scale);
        if (!w->maximized) {
            int width=(int)(w->canvas.w*scale/old+.5);
            int height=(int)(w->canvas.h*scale/old+.5);
            if (width>=1 && height>=1 && width<=32768 && height<=32768)
                resize_xcb(w,width,height);
        }
        fdk__push_event(&(fdk_event){.type=FDK_EVENT_WINDOW_EXPOSE,.window=w});
        return;
    }
}
static bool monitor_event(unsigned kind)
{
    if (!monitors.event || (kind!=monitors.event && kind!=monitors.event+1)) return false;
    read_monitors();
    fdk__push_event(&(fdk_event){.type=FDK_EVENT_MONITORS_CHANGED});
    for (fdk_window *w=fdk__window_list;w;w=w->next) monitor_fit(w);
    return true;
}
#else
#define monitor_event(kind) false
#define monitor_start() ((void)0)
#define monitor_fit(win) ((void)0)
#endif
