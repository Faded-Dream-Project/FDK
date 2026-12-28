/* XInput 2.2 touch and tablet frames. Keep ordinary pointer events
 * on the core path used by widgets, decorations and drag and drop. */
#ifdef FDK_HAVE_XI2
#include <xcb/xinput.h>
#include <math.h>

typedef struct {
    unsigned id, tool;
    int axis[3];
    double min[3], span[3];
    fdk_event sample;
} pen_source;
static struct {
    unsigned opcode, count;
    pen_source pens[64];
    fdk_event contacts[32];
} xi;

static double fixed32(xcb_input_fp3232_t v)
{
    return v.integral + v.frac/4294967296.;
}

static void xi_devices(void)
{
    xi.count=0;
    xcb_atom_t labels[]={atom("Abs Pressure"),atom("Abs Tilt X"),atom("Abs Tilt Y")};
    xcb_input_xi_query_device_reply_t *r=xcb_input_xi_query_device_reply(server.c,
        xcb_input_xi_query_device(server.c,XCB_INPUT_DEVICE_ALL),NULL);
    if (!r) return;
    for (xcb_input_xi_device_info_iterator_t it=xcb_input_xi_query_device_infos_iterator(r);
         it.rem && xi.count<64; xcb_input_xi_device_info_next(&it)) {
        xcb_input_xi_device_info_t *info=it.data;
        if (info->type==XCB_INPUT_DEVICE_TYPE_MASTER_POINTER) continue;
        pen_source p={.id=info->deviceid,.axis={-1,-1,-1},.tool=FDK_TOOL_PEN};
        char *name=strndup(xcb_input_xi_device_info_name(info),info->name_len);
        if (name && strcasestr(name,"eraser")) p.tool=FDK_TOOL_ERASER;
        free(name);
        bool touch=false;
        for (xcb_input_device_class_iterator_t c=xcb_input_xi_device_info_classes_iterator(info);
             c.rem; xcb_input_device_class_next(&c)) {
            if (c.data->type==XCB_INPUT_DEVICE_CLASS_TYPE_TOUCH) touch=true;
            if (c.data->type!=XCB_INPUT_DEVICE_CLASS_TYPE_VALUATOR) continue;
            xcb_input_valuator_class_t *v=(void *)c.data;
            for (int j=0;j<3;j++) if (v->label==labels[j]) {
                p.axis[j]=v->number;
                p.min[j]=fixed32(v->min);
                p.span[j]=fixed32(v->max)-p.min[j];
            }
        }
        if (!touch && p.axis[0]>=0) xi.pens[xi.count++]=p;
    }
    free(r);
}

static void xi_start(void)
{
    memset(&xi,0,sizeof xi);
    const xcb_query_extension_reply_t *ext=xcb_get_extension_data(server.c,&xcb_input_id);
    if (!ext || !ext->present) return;
    xcb_input_xi_query_version_reply_t *v=xcb_input_xi_query_version_reply(server.c,
        xcb_input_xi_query_version(server.c,2,2),NULL);
    if (v && v->major_version==2 && v->minor_version>=2) {
        xi.opcode=ext->major_opcode;
        xi_devices();
    }
    free(v);
}

static void xi_select(xcb_window_t id)
{
    if (!xi.opcode) return;
    /* Selecting XI2 motion/buttons on all masters suppresses core
     * MotionNotify/ButtonPress/ButtonRelease for the same client. */
    struct { xcb_input_event_mask_t header; uint32_t bits; } mask={
        {XCB_INPUT_DEVICE_ALL_MASTER,1},
        XCB_INPUT_XI_EVENT_MASK_TOUCH_BEGIN | XCB_INPUT_XI_EVENT_MASK_TOUCH_UPDATE |
        XCB_INPUT_XI_EVENT_MASK_TOUCH_END | XCB_INPUT_XI_EVENT_MASK_DEVICE_CHANGED
    };
    xcb_input_xi_select_events(server.c,id,1,&mask.header);
    mask.bits=XCB_INPUT_XI_EVENT_MASK_MOTION | XCB_INPUT_XI_EVENT_MASK_BUTTON_PRESS |
              XCB_INPUT_XI_EVENT_MASK_BUTTON_RELEASE;
    for (unsigned i=0;i<xi.count;i++) {
        mask.header.deviceid=xi.pens[i].id;
        xcb_input_xi_select_events(server.c,id,1,&mask.header);
    }
}

static void xi_touch(fdk_window *w,unsigned type,unsigned id,uint32_t time,float x,float y)
{
    fdk_event *slot=NULL,*other=NULL;
    int peers=0;
    for (int i=0;i<32;i++) {
        fdk_event *c=&xi.contacts[i];
        if (!c->window && !slot && type==XCB_INPUT_TOUCH_BEGIN) slot=c;
        if (c->window!=w) continue;
        if ((unsigned)c->as.touch.id==id) slot=c;
        else { other=c; peers++; }
    }
    if (!slot) return;
    if (type==XCB_INPUT_TOUCH_UPDATE && peers==1) {
        float a=slot->as.touch.x-other->as.touch.x,b=slot->as.touch.y-other->as.touch.y;
        float c=x-other->as.touch.x,d=y-other->as.touch.y;
        float length=hypotf(a,b);
        fdk_event g={.type=FDK_EVENT_GESTURE,.window=w,.time=time};
        g.as.gesture.dx=(c-a)/2;
        g.as.gesture.dy=(d-b)/2;
        g.as.gesture.scale=length>0 ? hypotf(c,d)/length : 1;
        g.as.gesture.rotation=atan2f(a*d-b*c,a*c+b*d);
        fdk__push_event(&g);
    }
    *slot=(fdk_event){.type=FDK_EVENT_TOUCH,.window=w,.time=time};
    slot->as.touch.id=(int)id;
    slot->as.touch.x=x;
    slot->as.touch.y=y;
    slot->as.touch.phase=type==XCB_INPUT_TOUCH_BEGIN ? FDK_CONTACT_BEGIN :
                          type==XCB_INPUT_TOUCH_END ? FDK_CONTACT_END : FDK_CONTACT_UPDATE;
    fdk__push_event(slot);
    if (type==XCB_INPUT_TOUCH_END) slot->window=NULL;
}

static void xi_event(xcb_input_motion_event_t *ev)
{
    unsigned type=ev->event_type;
    if (!xi.opcode || ev->extension!=xi.opcode) return;
    if (type==XCB_INPUT_DEVICE_CHANGED) {
        xi_devices();
        for (fdk_window *w=fdk__window_list;w;w=w->next)
            if (w->backend && !state(w)->foreign) xi_select(xid(w));
        return;
    }
    if (type!=XCB_INPUT_MOTION && type!=XCB_INPUT_BUTTON_PRESS &&
        type!=XCB_INPUT_BUTTON_RELEASE && (type<18 || type>20)) return;
    if (ev->length < (sizeof *ev-36)/4) return;
    fdk_window *w=fdk__window_list;
    while (w && (!w->backend || xid(w)!=ev->event)) w=w->next;
    if (!w) return;
    float x=ev->event_x/65536.f,y=ev->event_y/65536.f;
    if (type>=18) { xi_touch(w,type,ev->detail,ev->time,x,y); return; }
    for (unsigned j=0;j<xi.count;j++) {
        pen_source *p=&xi.pens[j];
        if (p->id!=ev->sourceid) continue;
        fdk_event *e=&p->sample;
        e->type=FDK_EVENT_TABLET;
        e->window=w;
        e->time=ev->time;
        e->as.tablet.tool=p->tool;
        e->as.tablet.proximity=true;
        e->as.tablet.x=x;
        e->as.tablet.y=y;
        e->as.tablet.button=0;
        if (type!=XCB_INPUT_MOTION) {
            e->as.tablet.button=ev->detail;
            e->as.tablet.button_down=type==XCB_INPUT_BUTTON_PRESS;
            if (ev->detail==1) e->as.tablet.down=e->as.tablet.button_down;
        }
        size_t words=ev->length-(sizeof *ev-36)/4;
        size_t masks=(size_t)ev->buttons_len+ev->valuators_len;
        if (masks>words) return;
        const uint32_t *mask=xcb_input_button_press_valuator_mask(ev);
        size_t values=0;
        for (unsigned i=0;i<ev->valuators_len;i++)
            for (uint32_t bits=mask[i];bits;bits&=bits-1) values++;
        if (values>(words-masks)/2) return;
        const xcb_input_fp3232_t *v=xcb_input_button_press_axisvalues(ev);
        for (int k=0;k<ev->valuators_len*32;k++) {
            if (!(mask[k/32] & (1u<<(k%32)))) continue;
            double value=fixed32(*v++);
            if (k==p->axis[0] && p->span[0]>0)
                e->as.tablet.pressure=fmin(1,fmax(0,(value-p->min[0])/p->span[0]));
            if (k==p->axis[1]) e->as.tablet.tilt_x=value;
            if (k==p->axis[2]) e->as.tablet.tilt_y=value;
        }
        fdk__push_event(e);
        break;
    }
}
static void xi_forget(fdk_window *w)
{
    for (int i=0;i<32;i++) if (xi.contacts[i].window==w) xi.contacts[i].window=NULL;
    for (unsigned i=0;i<xi.count;i++) if (xi.pens[i].sample.window==w)
        xi.pens[i].sample=(fdk_event){0};
}
#else
#define xi_start() ((void)0)
#define xi_select(id) ((void)0)
#define xi_event(ev) ((void)0)
#define xi_forget(w) ((void)0)
#endif
