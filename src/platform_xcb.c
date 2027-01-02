/* Native xcb backend, selected with X11=xcb. No Xlib connection. */
#include "widget_internal.h"
#include "xcb_ext.h"
#include "gl_backend.h"
#include "fdk/fdk_compose.h"
#include "fdk/fdk_unicode.h"
#include <xcb/xcb.h>
#include <time.h> /* clock_gettime: the reconnect backoff clock */
extern volatile int fdk__clip_cancel; /* src/clipboard_formats.c */
#ifdef FDK_HAVE_XCB_SHAPE
#include <xcb/shape.h>   /* input regions; the Makefile probes for it */
#endif
#include <xcb/xcbext.h>
#include <sys/uio.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct {
    xcb_window_t id;
    uint32_t *upload;
    size_t upload_pixels;
    xcb_gcontext_t gc;
    uint32_t hints[18], restore[4];
    fdk__drag drag;
    uint32_t sync_id,sync_lo,sync_hi;
    bool sync_pending,sync_ready;
    bool chrome_dirty;
    bool press_real; /* the CSD press came from real input (not
                     * XSendEvent): only real-press drags can be
                     * cancelled by a real motion with the button up */
    bool pressed[256];
    uint32_t release, click_time;
    int key, button, clicks, x, y;
    double desktop_scale;
    bool foreign;          /* adopted id: destroy skips it */
} native;

static struct {
    xcb_connection_t *c;
    xcb_screen_t *screen;
    int index, wake;
    xcb_atom_t sync,counter;
    xcb_atom_t protocols, close, utf8, state, save, hidden, max_h, max_v, full, tiled;
    xcb_get_keyboard_mapping_reply_t *map;
    fdk_compose *compose;
    fdk_keymap *groups;
    uint8_t xkb_event,group;
    bool detectable, direct_rendering;
    xcb_window_t clipboard;
    xcb_cursor_t cursors[FDK_CURSOR_COUNT];
} server;

int fdk__entry_caret_x(fdk_widget *, fdk_font *);
static fdk_xim *xim;          /* native XIM (src/xim.c) */
static fdk_window *xim_win;   /* the window that enabled it */

static xcb_atom_t atom(const char *s)
{
    if (!s || strlen(s)>65535) return XCB_NONE;
    xcb_intern_atom_reply_t *r=xcb_intern_atom_reply(server.c,
        xcb_intern_atom(server.c,0,strlen(s),s),NULL);
    xcb_atom_t id=r ? r->atom : XCB_NONE;
    free(r);
    return id;
}

static native *state(const fdk_window *win) { return win->backend; }
static xcb_window_t xid(const fdk_window *win) { return state(win)->id; }
/* B8: display reconnects. When the X server dies the connection drops;
 * the backend reports the loss, then keeps trying (with a backoff) and
 * re-creates every window on the next live server. */
static bool server_lost;
static int64_t reconnect_at_us;
static int64_t pump_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
bool x11_ready(void) { return server.c != NULL && !server_lost; }



static xcb_get_property_reply_t *property(xcb_window_t id, xcb_atom_t key)
{
    return xcb_get_property_reply(server.c,
        xcb_get_property(server.c,0,id,key,XCB_ATOM_ANY,0,262144),NULL);
}

static void set_property(xcb_window_t id, xcb_atom_t key, xcb_atom_t type,
                         unsigned bits, unsigned count, const void *data)
{
    xcb_change_property(server.c,XCB_PROP_MODE_REPLACE,id,key,type,bits,count,data);
}

static void resize_xcb(fdk_window *,int,int);
#include "xcb_resize.inc"
#include "xcb_devices.inc"
#include "xcb_monitors.inc"
#include "xcb_desktop.inc"
#include "xcb_clipboard.inc"
#include "xcb_dnd.inc"

/* Only base libxcb is required. The server and client use the same
 * byte order, as negotiated during xcb_connect. */
static xcb_extension_t xkb={"XKEYBOARD",0};

static unsigned xkb_request(uint8_t opcode,bool no_reply,void *data,size_t bytes)
{
    xcb_protocol_request_t request={1,&xkb,opcode,no_reply};
    struct iovec vec[3]={{0},{0},{data,bytes}};
    return xcb_send_request(server.c,XCB_REQUEST_CHECKED,vec+2,&request);
}

static void enable_xkb(void)
{
    const xcb_query_extension_reply_t *ext=xcb_get_extension_data(server.c,&xkb);
    if (!ext || !ext->present) return;
    uint16_t version[]={0,0,1,0};
    unsigned seq=xkb_request(0,false,version,sizeof version);
    unsigned char *reply=xcb_wait_for_reply(server.c,seq,NULL);
    bool ok=reply && reply[1];
    free(reply);
    if (!ok) return;
    uint16_t events[]={0,0,0x100,7,0,7,0xff,0xff};
    xcb_void_cookie_t cookie={xkb_request(1,true,events,sizeof events)};
    xcb_generic_error_t *err=xcb_request_check(server.c,cookie);
    if (!err) {
        server.xkb_event=ext->first_event;
        uint32_t flags[]={0,0x100,1,1,0,0,0};
        seq=xkb_request(21,false,flags,sizeof flags);
        uint32_t *options=xcb_wait_for_reply(server.c,seq,NULL);
        server.detectable=options && (options[2]&options[3]&1);
        free(options);
        uint16_t state_request[]={0,0,0x100,0};
        seq=xkb_request(4,false,state_request,sizeof state_request);
        reply=xcb_wait_for_reply(server.c,seq,NULL);
        if (reply) server.group=reply[12]&3;
        free(reply);
    }
    free(err);
}

static void refresh_xkb(void)
{
    if (!server.xkb_event) return;
    uint16_t map[14]={0,0,0x100,3}; /* KeyTypes and KeySyms */
    unsigned seq=xkb_request(8,false,map,sizeof map);
    unsigned char *reply=xcb_wait_for_reply(server.c,seq,NULL);
    fdk__keymap_free(server.groups);
    server.groups=NULL;
    if (!reply) return;
    uint32_t units;
    memcpy(&units,reply+4,4);
    if (units>=2 && units<1048576)
        server.groups=fdk__keymap_xkb_map(reply+40,(units-2)*4,reply[15],reply[17],reply[20]);
    free(reply);
}

static void keyboard_map(void)
{
    refresh_xkb();
    const xcb_setup_t *s=xcb_get_setup(server.c);
    free(server.map);
    server.map=xcb_get_keyboard_mapping_reply(server.c,
        xcb_get_keyboard_mapping(server.c,s->min_keycode,s->max_keycode-s->min_keycode+1),NULL);
}

unsigned long fdk__x11_xid(const fdk_window *win); /* below */

static int button_map_xcb(unsigned char *buttons, int cap)
{
    if (!server.c)
        return 0;
    xcb_get_pointer_mapping_cookie_t c =
        xcb_get_pointer_mapping(server.c);
    xcb_get_pointer_mapping_reply_t *r =
        xcb_get_pointer_mapping_reply(server.c, c, NULL);
    if (!r)
        return 0;
    /* the reply's length field counts 4-byte units — the map's own
     * length helper is the button count (10 on Xvfb's pointer) */
    int n = (int)xcb_get_pointer_mapping_map_length(r);
    if (n > cap)
        n = cap;
    uint8_t *map = xcb_get_pointer_mapping_map(r);
    for (int i = 0; i < n; i++)
        buttons[i] = map[i];
    free(r);
    return n;
}

static int button_map_set_xcb(const unsigned char *buttons, int n)
{
    if (!server.c)
        return -1;
    /* the server may refuse while buttons are physically held; the
     * reply's status says which */
    xcb_generic_error_t *xerr = NULL;
    xcb_set_pointer_mapping_reply_t *r =
        xcb_set_pointer_mapping_reply(server.c,
            xcb_set_pointer_mapping(server.c, (uint8_t)n,
                                   (const uint8_t *)buttons), &xerr);
    if (!r) {
        fdk__set_error("button map: X error %u", xerr ? xerr->error_code : 0);
        free(xerr);
        return -1;
    }
    int rc = r->status; /* 0 = success, 1 = busy */
    free(r);
    if (rc) {
        fdk__set_error("button map: a button is held, the server "
                       "refused");
        return -1;
    }
    return 0;
}

static int grab_xcb(fdk_window *win, bool grab)
{
    if (!server.c || !win)
        return -1;
    /* the full grab: every pointer event goes to this window, and
     * the confine keeps the cursor inside it — the E2E pair proves
     * the server really handed the pointer over */
    if (grab) {
        xcb_grab_pointer_reply_t *r = xcb_grab_pointer_reply(server.c,
            xcb_grab_pointer(server.c, 0, fdk__x11_xid(win),
                             XCB_EVENT_MASK_BUTTON_PRESS,
                             XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC,
                             XCB_NONE, XCB_NONE,
                             XCB_CURRENT_TIME), NULL);
        if (!r || r->status != XCB_GRAB_STATUS_SUCCESS) {
            free(r);
            fdk__set_error("grab: the server refused the pointer");
            return -1;
        }
        free(r);
    } else {
        xcb_ungrab_pointer(server.c, XCB_CURRENT_TIME);
        xcb_flush(server.c);
    }
    return 0;
}

static bool supports_xcb(int cap)
{
    /* the audited matrix: what the xcb code implements and tests */
    switch (cap) {
    case FDK_CAP_NATIVE_WRAP:
    case FDK_CAP_NATIVE_EMBED:
    case FDK_CAP_ACTIVATION:
    case FDK_CAP_PRIMARY_SELECTION:
    case FDK_CAP_DND:
    case FDK_CAP_DND_ACTIONS:
    case FDK_CAP_FILE_PROMISES:
    case FDK_CAP_CLIPBOARD_MANAGER:
    case FDK_CAP_OCCLUSION_EVENTS:
    case FDK_CAP_DISPLAY_RECONNECT:
    case FDK_CAP_STACKING:
    case FDK_CAP_WINDOW_GROUPING:
#ifdef FDK_HAVE_RANDR
    case FDK_CAP_PER_MONITOR_SCALE: return monitors.event!=0;
#endif
    case FDK_CAP_DRAG_PREVIEW:
    case FDK_CAP_WORK_AREAS:
        return true;
    default:
        return false;
    }
}

static void disconnect_xcb(void)
{
    /* B9: leave the clipboard with a running manager so the content
     * survives this process (the freedesktop SaveTargets handshake) */
    if ((selection.text || selection.count) && server.c)
        offer_manager(800);
    preview_close();
    fdk__xcb_async_reset();
    clear_selection();
    if (server.c) xcb_disconnect(server.c);
    free(server.map);
    fdk__keymap_free(server.groups);
    fdk_compose_close(server.compose);
    memset(&server,0,sizeof server);
}

bool fdk__xcb_direct_rendering(void)
{
    return server.direct_rendering;
}

static int init_xcb(void)
{
    server.wake=-1;
    server.c=xcb_connect(NULL,&server.index);
    if (!server.c || xcb_connection_has_error(server.c)) goto fail;
    const xcb_setup_t *setup=xcb_get_setup(server.c);
    xcb_screen_iterator_t screens=xcb_setup_roots_iterator(setup);
    for (int i=0;i<server.index && screens.rem;i++) xcb_screen_next(&screens);
    if (!screens.rem) goto fail;
    server.screen=screens.data;
    /* Avoid starting software EGL on servers without a direct render path. */
    static xcb_extension_t dri3={"DRI3",0}, nvglx={"NV-GLX",0};
    const xcb_query_extension_reply_t *dri=xcb_get_extension_data(server.c,&dri3);
    const xcb_query_extension_reply_t *nv=xcb_get_extension_data(server.c,&nvglx);
    server.direct_rendering=(dri && dri->present) || (nv && nv->present);
    xcb_format_iterator_t fmt=xcb_setup_pixmap_formats_iterator(setup);
    while (fmt.rem && fmt.data->depth!=server.screen->root_depth) xcb_format_next(&fmt);
    if (!fmt.rem || fmt.data->bits_per_pixel!=32 ||
        setup->image_byte_order!=XCB_IMAGE_ORDER_LSB_FIRST) goto fail;
    server.protocols=atom("WM_PROTOCOLS");
    server.close=atom("WM_DELETE_WINDOW");
    server.utf8=atom("UTF8_STRING");
    server.state=atom("_NET_WM_STATE");
    server.hidden=atom("_NET_WM_STATE_HIDDEN");
    server.max_h=atom("_NET_WM_STATE_MAXIMIZED_HORZ");
    server.max_v=atom("_NET_WM_STATE_MAXIMIZED_VERT");
    server.full=atom("_NET_WM_STATE_FULLSCREEN");
    server.tiled=atom("_NET_WM_STATE_TILED");
    server.save=atom("WM_SAVE_YOURSELF");
    sync_init();
    monitor_start();
    xi_start();
    init_selection();
    xd_init();
    server.compose=fdk_compose_open(fdk__keymap_resolve);
    enable_xkb();
    keyboard_map();
    return 0;
fail:
    fdk__set_error("xcb: display unavailable or unsupported pixel format");
    disconnect_xcb();
    return -1;
}

static void title_xcb(fdk_window *win, const char *title)
{
    set_property(xid(win),XCB_ATOM_WM_NAME,XCB_ATOM_STRING,8,strlen(title),title);
    set_property(xid(win),atom("_NET_WM_NAME"),server.utf8,8,strlen(title),title);
    xcb_flush(server.c);
}

int x11_size_hints(fdk_window *win,int minw,int minh,int maxw,int maxh)
{
    if (!win) return -1;
    uint32_t *h=state(win)->hints;
    if (minw || minh) { h[0]|=16; h[5]=minw; h[6]=minh; }
    if (maxw || maxh) { h[0]|=32; h[7]=maxw; h[8]=maxh; }
    set_property(xid(win),XCB_ATOM_WM_NORMAL_HINTS,XCB_ATOM_WM_SIZE_HINTS,32,18,h);
    xcb_flush(server.c);
    return 0;
}

static void initial_size_hints(fdk_window *win)
{
    if (!win->resizable) {
        x11_size_hints(win,win->canvas.w,win->canvas.h,win->canvas.w,win->canvas.h);
        return;
    }
    int th,edge;
    fdk__deco_metrics(win,&th,&edge);
    int w=win->min_w+2*edge, h=win->min_h+th+edge;
    if (win->csd) {
        /* Leave a draggable title beside the buttons and reachable edges. */
        int bar=(int)((3*FDK_DECO_BTN_W_PX+32)*fdk_window_scale(win));
        if (w<bar) w=bar;
        if (h<th+3*edge) h=th+3*edge;
        if (w>win->canvas.w) w=win->canvas.w;
        if (h>win->canvas.h) h=win->canvas.h;
    }
    x11_size_hints(win,w,h,0,0);
}

static void set_window_protocols(fdk_window *win)
{
    native *st=state(win);
    uint32_t protocols[]={server.close,server.save,server.sync};
    bool paced=server.sync && server.counter && win->resizable && !win->popup_parent;
    if (paced) sync_create(st);
    set_property(st->id,server.protocols,XCB_ATOM_ATOM,32,paced ? 3 : 2,protocols);
    if (win->csd) {
        uint32_t motif[]={3,1,0,0,0};
        xcb_atom_t hints=atom("_MOTIF_WM_HINTS");
        set_property(st->id,hints,hints,32,5,motif);
    }
}

static int create_xcb(fdk_window *win,const fdk_window_desc *desc)
{
    native *st=calloc(1,sizeof *st);
    if (!st) return -1;
    st->id=xcb_generate_id(server.c);
    st->gc=xcb_generate_id(server.c);
    /* Keep the previous frame at the top left while the app redraws.
     * ForgetGravity plus a black background clears every resize. */
    uint32_t values[]={XCB_GRAVITY_NORTH_WEST,XCB_EVENT_MASK_EXPOSURE|
        XCB_EVENT_MASK_STRUCTURE_NOTIFY|XCB_EVENT_MASK_POINTER_MOTION|
        XCB_EVENT_MASK_KEY_PRESS|XCB_EVENT_MASK_KEY_RELEASE|XCB_EVENT_MASK_BUTTON_PRESS|
        XCB_EVENT_MASK_BUTTON_RELEASE|XCB_EVENT_MASK_FOCUS_CHANGE|XCB_EVENT_MASK_ENTER_WINDOW|
        XCB_EVENT_MASK_LEAVE_WINDOW|XCB_EVENT_MASK_PROPERTY_CHANGE};
    xcb_generic_error_t *err=xcb_request_check(server.c,xcb_create_window_checked(
        server.c,XCB_COPY_FROM_PARENT,st->id,server.screen->root,0,0,
        win->canvas.w,win->canvas.h,0,XCB_WINDOW_CLASS_INPUT_OUTPUT,
        server.screen->root_visual,XCB_CW_BIT_GRAVITY|XCB_CW_EVENT_MASK,values));
    if (err) {
        fdk__set_error("xcb: create window error %u",err->error_code);
        free(err); free(st); return -1;
    }
    win->backend=st;
    st->desktop_scale=win->pixel_scale;
    xi_select(st->id);
    if (desc->popup_parent) position_popup(win,desc);
    set_property(st->id,xd.aware,XCB_ATOM_ATOM,32,1,(uint32_t[]){5});
    xcb_create_gc(server.c,st->gc,st->id,0,NULL);
    set_window_protocols(win);
    char cls[256];
    int n=snprintf(cls,sizeof cls,"%s%cFDK",desc->app_id ? desc->app_id : "fdk",0);
    if (n>0 && n<(int)sizeof cls)
        set_property(st->id,XCB_ATOM_WM_CLASS,XCB_ATOM_STRING,8,n+1,cls);
    title_xcb(win,win->title);
    initial_size_hints(win);
    xcb_map_window(server.c,st->id);
    if (fdk__gpu_requested()) {
        /* EGL may use a separate connection. Complete creation first. */
        free(xcb_get_input_focus_reply(server.c,xcb_get_input_focus(server.c),NULL));
        fdk_gl_init_xcb(win,server.c,&st->id);
    }
    xcb_flush(server.c);
    return 0;
}

/* a GL area on a CPU-presented window: EGL's own context (pbuffer) */
static bool gl_reinit_xcb(fdk_window *win)
{
    return fdk_gl_init_xcb(win,server.c,&state(win)->id);
}

static bool gl_area_init_xcb(fdk_window *win)
{
    native *st=state(win);
    uint32_t id=st->id;
    free(xcb_get_input_focus_reply(server.c,xcb_get_input_focus(server.c),NULL));
    return fdk_gl_area_init_xcb(win,server.c,&id);
}

static void destroy_xcb(fdk_window *win)
{
    xi_forget(win);
    if (xd.source==xid(win)) xd_source_cleanup();
    if (xim && xim_win==win) {
        fdk__xim_close(xim);   /* reset, destroy the IC, disconnect */
        xim=NULL; xim_win=NULL;
    }
    native *st=state(win);
    fdk_gl_teardown(win);
    sync_destroy(st);
    xcb_free_gc(server.c,st->gc);
    if (!st->foreign) xcb_destroy_window(server.c,st->id); /* adopted
        windows belong to their creator and stay alive */
    xcb_flush(server.c);
    free(st->upload);
    free(st);
    win->backend=NULL;
}

void fdk__xcb_frame_swapped(fdk_window *win)
{
    sync_presented(state(win));
}

static void damage_xcb(fdk_window *win,const fdk_rect *rects,int n)
{
    if (fdk__gl_recover(win)) {
        /* a scene draws itself through GL, or into the canvas when the
         * frame needs the CPU, and is presented from the canvas then */
        if (win->scene && fdk__scene_gl_present(win,rects,n)) {
            sync_presented(state(win));
            fdk__frameclock_presented(win, 0);
            return;
        }
        if (win->scene && fdk__scene_cpu_draw(win,win->scene,rects,n)) {
            /* the canvas was drawn whole: it is presented whole */
            fdk_rect whole = { 0, 0, win->canvas.w, win->canvas.h };
            fdk_gl_present(win,&whole,1);
        } else {
            fdk_gl_present(win,rects,n);
        }
        sync_presented(state(win));
        fdk__frameclock_presented(win, 0);
        return;
    }
    fdk_canvas *cv=&win->canvas;
    native *st=state(win);
    size_t max=xcb_get_maximum_request_length(server.c)-16;
    win->last_present_pixels=0;
    for (int i=0;i<n;i++) {
        fdk_rect r=rects[i];
        if (r.w<=0 || r.h<=0 || (size_t)r.w>max) continue;
        int rows=(int)(max/r.w);
        if (rows>r.h) rows=r.h;
        /* Reuse packing space for partial rows. Bound retained memory
         * to 256 KiB per window, even with BIG-REQUESTS enabled. */
        uint32_t *tmp=NULL;
        if (r.w!=cv->w && rows>1) {
            int limit=65536/r.w;
            if (rows>limit) rows=limit ? limit : 1;
            size_t needed=(size_t)rows*r.w;
            if (rows>1 && needed>st->upload_pixels) {
                uint32_t *buf=realloc(st->upload,needed*sizeof *buf);
                if (buf) {
                    st->upload=buf;
                    st->upload_pixels=needed;
                } else {
                    rows=1; /* Send rows directly under memory pressure. */
                }
            }
            if (rows>1) tmp=st->upload;
        }
        for (int y=0;y<r.h;y+=rows) {
            int height=r.h-y<rows ? r.h-y : rows;
            const uint32_t *src=cv->pixels+(size_t)(r.y+y)*cv->w+r.x;
            if (tmp) {
                for (int j=0;j<height;j++)
                    memcpy(tmp+(size_t)j*r.w,src+(size_t)j*cv->w,(size_t)r.w*4);
                src=tmp;
            }
            xcb_put_image(server.c,XCB_IMAGE_FORMAT_Z_PIXMAP,xid(win),state(win)->gc,
                r.w,height,r.x,r.y+y,0,server.screen->root_depth,
                (uint32_t)height*r.w*4,(const uint8_t *)src);
        }
        win->last_present_pixels+=(unsigned long)r.w*r.h;
    }
    sync_presented(st);
    fdk__frameclock_presented(win, 0);
    xcb_flush(server.c);
}

static void present_xcb(fdk_window *win)
{
    fdk_rect r={0,0,win->canvas.w,win->canvas.h};
    damage_xcb(win,&r,1);
}

static void resize_xcb(fdk_window *win,int w,int h)
{
    uint32_t values[]={w,h};
    xcb_configure_window(server.c,xid(win),XCB_CONFIG_WINDOW_WIDTH|XCB_CONFIG_WINDOW_HEIGHT,values);
    xcb_flush(server.c);
}

int x11_set_pos(fdk_window *win,int x,int y)
{
    if (!win) return -1;
    uint32_t values[]={x,y};
    xcb_configure_window(server.c,xid(win),XCB_CONFIG_WINDOW_X|XCB_CONFIG_WINDOW_Y,values);
    xcb_flush(server.c);
    return 0;
}

int x11_get_pos(const fdk_window *win,int *x,int *y)
{
    if (!win || !x || !y) return -1;
    xcb_translate_coordinates_reply_t *r=xcb_translate_coordinates_reply(server.c,
        xcb_translate_coordinates(server.c,xid(win),server.screen->root,0,0),NULL);
    if (!r) return -1;
    *x=r->dst_x; *y=r->dst_y;
    free(r);
    return 0;
}

static int send_wm(fdk_window *win,xcb_atom_t type,uint32_t a,uint32_t b,uint32_t c)
{
    if (!win) return -1;
    xcb_client_message_event_t msg={.response_type=XCB_CLIENT_MESSAGE,.format=32,
        .window=xid(win),.type=type,.data.data32={a,b,c,1,0}};
    xcb_send_event(server.c,0,server.screen->root,
        XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT|XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,(char *)&msg);
    xcb_flush(server.c);
    return 0;
}

static int change_state(fdk_window *win,bool on,const char *name)
{
    xcb_get_property_reply_t *r=property(server.screen->root,atom("_NET_SUPPORTED"));
    bool supported=false;
    if (r && r->format==32) {
        uint32_t *atoms=xcb_get_property_value(r);
        for (uint32_t i=0;i<r->value_len;i++) supported|=atoms[i]==server.state;
    }
    free(r);
    if (!supported) { fdk__set_error("%s: no EWMH window manager is running",strstr(name,"ABOVE") ? "always_on_top" : "fullscreen"); return -1; }
    return send_wm(win,server.state,on,atom(name),0);
}

int x11_fullscreen(fdk_window *win,bool on)
{
    return change_state(win,on,"_NET_WM_STATE_FULLSCREEN");
}
int x11_on_top(fdk_window *win,bool on)
{
    return change_state(win,on,"_NET_WM_STATE_ABOVE");
}
static void maximize_xcb(fdk_window *win,bool on)
{
    xcb_get_property_reply_t *r=property(server.screen->root,atom("_NET_SUPPORTING_WM_CHECK"));
    if (r && r->value_len) {
        send_wm(win,server.state,on,atom("_NET_WM_STATE_MAXIMIZED_VERT"),atom("_NET_WM_STATE_MAXIMIZED_HORZ"));
    } else {
        native *st=state(win);
        int x=0,y=0;
        if (on) {
            x11_get_pos(win,&x,&y);
            st->restore[0]=x; st->restore[1]=y;
            st->restore[2]=win->canvas.w; st->restore[3]=win->canvas.h;
        }
        uint32_t full[]={0,0,server.screen->width_in_pixels,server.screen->height_in_pixels};
        if (on || st->restore[2]) xcb_configure_window(server.c,st->id,15,on ? full : st->restore);
        xcb_flush(server.c);
    }
    free(r);
    win->maximized=on;
}
static void minimize_xcb(fdk_window *win)
{
    send_wm(win,atom("WM_CHANGE_STATE"),3,0,0);
}

int x11_transient(fdk_window *win,fdk_window *parent)
{
    if (!win) return -1;
    uint32_t id=parent ? xid(parent) : server.screen->root;
    set_property(xid(win),XCB_ATOM_WM_TRANSIENT_FOR,XCB_ATOM_WINDOW,32,1,&id);
    xcb_flush(server.c);
    return 0;
}
/* is an EWMH window manager answering? (shared by the operations
 * that need one to cooperate) */
static bool ewmh_ok(void)
{
    xcb_get_property_reply_t *r=property(server.screen->root,atom("_NET_SUPPORTED"));
    bool supported=false;
    if (r && r->format==32) {
        uint32_t *atoms=xcb_get_property_value(r);
        for (uint32_t i=0;i<r->value_len;i++) supported|=atoms[i]==server.state;
    }
    free(r);
    return supported;
}

int x11_lower(fdk_window *win)
{
    if (!win) return -1;
    uint32_t below=XCB_STACK_MODE_BELOW;
    if (!xcb_request_check(server.c,xcb_configure_window_checked(server.c,xid(win),
            XCB_CONFIG_WINDOW_STACK_MODE,&below)))
        return 0;
    fdk__set_error("lower: the X server rejected the restack");
    return -1;
}

int x11_restack(fdk_window *win,fdk_window *sibling,bool above)
{
    if (!win || !sibling || sibling==win) {
        fdk__set_error("restack: needs two different windows");
        return -1;
    }
    uint32_t values[2]={xid(sibling),above?XCB_STACK_MODE_ABOVE:XCB_STACK_MODE_BELOW};
    if (!xcb_request_check(server.c,xcb_configure_window_checked(server.c,xid(win),
            XCB_CONFIG_WINDOW_SIBLING|XCB_CONFIG_WINDOW_STACK_MODE,values)))
        return 0;
    fdk__set_error("restack: the X server rejected the restack");
    return -1;
}

int x11_input_region(fdk_window *win,const int *rects,unsigned n)
{
#ifndef FDK_HAVE_XCB_SHAPE
    (void)win;(void)rects;(void)n;
    fdk__set_error("set_input_region: built without libxcb-shape "
                   "(the Wayland backend implements input regions)");
    return -1;
#else
    if (!win || (n && !rects)) return -1;
    if (n > 4096) {
        fdk__set_error("set_input_region: too many rectangles");
        return -1;
    }
    xcb_void_cookie_t ck;
    if (rects) {
        xcb_rectangle_t *r=calloc(n?n:1,sizeof *r);
        if (!r) return -1;
        for (unsigned i=0;i<n;i++)
            r[i]=(xcb_rectangle_t){(int16_t)rects[i*4],(int16_t)rects[i*4+1],
                (uint16_t)rects[i*4+2],(uint16_t)rects[i*4+3]};
        ck=xcb_shape_rectangles_checked(server.c,XCB_SHAPE_SO_SET,
            XCB_SHAPE_SK_INPUT,XCB_CLIP_ORDERING_UNSORTED,xid(win),0,0,n,r);
        free(r);
    } else if (n==0) {
        /* the empty region: a zero-size rectangle contributes nothing
         * to the input shape, so every click falls through */
        xcb_rectangle_t none={0,0,0,0};
        ck=xcb_shape_rectangles_checked(server.c,XCB_SHAPE_SO_SET,
            XCB_SHAPE_SK_INPUT,XCB_CLIP_ORDERING_UNSORTED,xid(win),0,0,1,&none);
    } else {
        ck=xcb_shape_combine_checked(server.c,
            XCB_SHAPE_SO_SET,XCB_SHAPE_SK_INPUT,XCB_SHAPE_SK_BOUNDING,0,0,
            xid(win),XCB_WINDOW_NONE);
    }
    xcb_generic_error_t *e=xcb_request_check(server.c,ck);
    if (e) {
        free(e);
        fdk__set_error("set_input_region: the SHAPE request failed");
        return -1;
    }
    xcb_flush(server.c);
    return 0;
#endif
}

int x11_reset_input_region(fdk_window *win)
{
#ifndef FDK_HAVE_XCB_SHAPE
    (void)win;
    fdk__set_error("reset_input_region: built without libxcb-shape "
                   "(the Wayland backend implements input regions)");
    return -1;
#else
    if (!win) return -1;
    /* an input shape with no source pixmap destroys the shape: the
     * whole window takes input again (the GDK reset path) */
    xcb_void_cookie_t ck=xcb_shape_mask_checked(server.c,
        XCB_SHAPE_SO_SET,XCB_SHAPE_SK_INPUT,xid(win),0,0,XCB_PIXMAP_NONE);
    xcb_generic_error_t *e=xcb_request_check(server.c,ck);
    if (e) {
        free(e);
        fdk__set_error("reset_input_region: the SHAPE request failed");
        return -1;
    }
    xcb_flush(server.c);
    return 0;
#endif
}

/* _NET_WM_MOVERESIZE directions, clockwise from size top-left */
static const uint8_t moveresize_dir[8]={0,2,3,4,5,6,7,1};

static int moveresize(fdk_window *win,int direction)
{
    if (!win) return -1;
    if (!ewmh_ok()) {
        fdk__set_error("system move/resize: no EWMH window manager is running");
        return -1;
    }
    xcb_query_pointer_reply_t *p=xcb_query_pointer_reply(server.c,
        xcb_query_pointer(server.c,server.screen->root),NULL);
    if (!p) return -1;
    int rc=send_wm(win,atom("_NET_WM_MOVERESIZE"),p->root_x,p->root_y,
                   (uint32_t)direction);
    free(p);
    return rc;
}

int x11_system_move(fdk_window *win)
{
    return moveresize(win,8 /* _NET_WM_MOVERESIZE_MOVE */);
}

int x11_system_resize(fdk_window *win,int edge)
{
    if (edge<0 || edge>7) {
        fdk__set_error("system_resize: bad edge");
        return -1;
    }
    return moveresize(win,moveresize_dir[edge]);
}

int x11_work_area(const fdk_output *out,int *x,int *y,int *w,int *h)
{
    if (!out || !x || !y || !w || !h) return -1;
    *x=out->x; *y=out->y; *w=out->width; *h=out->height;
    /* _NET_WORKAREA is four cardinals per desktop; clamp it to this
     * monitor so panels on other monitors do not shrink ours */
    xcb_get_property_reply_t *d=property(server.screen->root,
        atom("_NET_CURRENT_DESKTOP"));
    unsigned desktop=0;
    if (d && d->value_len)
        desktop=((uint32_t *)xcb_get_property_value(d))[0];
    free(d);
    xcb_get_property_reply_t *r=property(server.screen->root,atom("_NET_WORKAREA"));
    if (r && r->format==32 && r->value_len>=4u*(desktop+1u)) {
        uint32_t *v=xcb_get_property_value(r)+4*desktop;
        int wx=(int)v[0],wy=(int)v[1],ww=(int)v[2],wh=(int)v[3];
        int x1=wx>out->x?wx:out->x, y1=wy>out->y?wy:out->y;
        int x2=wx+ww<out->x+out->width?wx+ww:out->x+out->width;
        int y2=wy+wh<out->y+out->height?wy+wh:out->y+out->height;
        if (x2>x1 && y2>y1) { *x=x1; *y=y1; *w=x2-x1; *h=y2-y1; }
    }
    free(r);
    return 0;
}

int x11_fullscreen_on(fdk_window *win,const fdk_output *out)
{
    if (!win || !out) return -1;
    if (!ewmh_ok()) {
        fdk__set_error("fullscreen_on: no EWMH window manager is running");
        return -1;
    }
    /* the window manager fullscreens onto the monitor holding the
     * window, so park it on the chosen output first */
    if (x11_set_pos(win,out->x,out->y)!=0) return -1;
    return change_state(win,true,"_NET_WM_STATE_FULLSCREEN");
}

int x11_set_group(fdk_window *win,fdk_window *leader)
{
    if (!win || !leader) return -1;
    xcb_window_t lx=xid(leader);
    set_property(xid(win),atom("WM_CLIENT_LEADER"),XCB_ATOM_WINDOW,32,1,&lx);
    /* WM_HINTS: read-modify-write so the other hints survive */
    uint32_t hints[9]={0,0,0,0,0,0,0,0,0};
    xcb_get_property_reply_t *r=property(xid(win),XCB_ATOM_WM_HINTS);
    if (r && r->format==32 && r->value_len>=1) {
        uint32_t *v=xcb_get_property_value(r);
        for (uint32_t i=0;i<r->value_len && i<9;i++) hints[i]=v[i];
    }
    free(r);
    hints[0]|=1u<<6; /* WindowGroupHint */
    hints[8]=lx;
    set_property(xid(win),XCB_ATOM_WM_HINTS,XCB_ATOM_WM_SIZE_HINTS,32,9,hints);
    xcb_flush(server.c);
    return 0;
}

int x11_activate(fdk_window *win)
{
    if (!win) return -1;
    if (!ewmh_ok()) {
        fdk__set_error("activate: no EWMH window manager is running");
        return -1;
    }
    return send_wm(win,atom("_NET_ACTIVE_WINDOW"),1,0,0);
}

int x11_opacity(fdk_window *win,double alpha)
{
    if (!win || !(alpha>=0 && alpha<=1)) return -1;
    uint32_t v=(uint32_t)(alpha*UINT32_MAX);
    set_property(xid(win),atom("_NET_WM_WINDOW_OPACITY"),XCB_ATOM_CARDINAL,32,1,&v);
    xcb_flush(server.c);
    return 0;
}
int x11_set_icon(fdk_window *win,const uint32_t *pixels,int w,int h)
{
    if (!win || !pixels || w<=0 || h<=0 ||
        (uint64_t)w*h+16>xcb_get_maximum_request_length(server.c)) return -1;
    size_t count=(size_t)w*h;
    uint32_t *data=malloc((count+2)*4);
    if (!data) return -1;
    data[0]=w; data[1]=h;
    memcpy(data+2,pixels,count*4);
    set_property(xid(win),atom("_NET_WM_ICON"),XCB_ATOM_CARDINAL,32,count+2,data);
    free(data);
    xcb_flush(server.c);
    return 0;
}
int x11_output_count(const fdk_window *win)
{
#ifdef FDK_HAVE_RANDR
    if (win && monitors.count) return monitors.count;
#endif
    return win ? 1 : -1;
}
int x11_output_at(const fdk_window *win,int index,fdk_output *out)
{
#ifdef FDK_HAVE_RANDR
    if (win && out && monitors.count) {
        if (index<0 || index>=monitors.count) return -1;
        *out=monitors.outputs[index];
        return 0;
    }
#endif
    if (!win || index || !out) return -1;
    *out=(fdk_output){.width=server.screen->width_in_pixels,
        .height=server.screen->height_in_pixels,.scale=win->buffer_scale};
    return 0;
}

void fdk__xcb_preferences(fdk_preferences *prefs)
{
    if (!server.c) return;
    char name[64];
    snprintf(name,sizeof name,"_XSETTINGS_S%d",server.index);
    xcb_get_selection_owner_reply_t *owner=xcb_get_selection_owner_reply(server.c,
        xcb_get_selection_owner(server.c,atom(name)),NULL);
    if (owner && owner->owner) {
        xcb_get_property_reply_t *r=property(owner->owner,atom("_XSETTINGS_SETTINGS"));
        if (r && r->format==8 && !r->bytes_after)
            fdk__xsettings(prefs,xcb_get_property_value(r),r->value_len);
        free(r);
    }
    free(owner);
    xcb_get_property_reply_t *r=property(server.screen->root,atom("_NET_WM_COLOR_SCHEME"));
    if (r && r->format==8) {
        const char *v=xcb_get_property_value(r);
        if (r->value_len==11 && !memcmp(v,"prefer-dark",11)) prefs->scheme=FDK_THEME_DARK;
        if (r->value_len==12 && !memcmp(v,"prefer-light",12)) prefs->scheme=FDK_THEME_LIGHT;
    }
    free(r);
}

static void key_xcb(fdk_event *e,xcb_key_press_event_t *key,bool down)
{
    native *st=state(e->window);
    e->type=FDK_EVENT_KEY;
    e->as.key.down=down;
    e->as.key.repeat=down && (server.detectable ? st->pressed[key->detail] :
        st->key==key->detail && key->time==st->release);
    st->pressed[key->detail]=down;
    if (!down) { st->key=key->detail; st->release=key->time; }
    uint16_t mods=key->state;
    e->as.key.mods=(mods&1 ? FDK_MOD_SHIFT : 0)|(mods&4 ? FDK_MOD_CTRL : 0)|
        (mods&8 ? FDK_MOD_ALT : 0)|(mods&64 ? FDK_MOD_LOGO : 0);
    const xcb_setup_t *setup=xcb_get_setup(server.c);
    if (!server.map || key->detail<setup->min_keycode || key->detail>setup->max_keycode) return;
    unsigned n=server.map->keysyms_per_keycode;
    if (!n) return;
    xcb_keysym_t *syms=xcb_get_keyboard_mapping_keysyms(server.map)+
        (key->detail-setup->min_keycode)*n;
    unsigned at=(mods&128) && n>4 && syms[4] ? 4 : 0;
    unsigned sym=syms[at];
    bool shifted=mods&1;
    if ((mods&2) && sym>='a' && sym<='z') shifted=!shifted;
    if (shifted && at+1<n && syms[at+1]) sym=syms[at+1];
    if (server.groups && key->detail>=8) {
        uint32_t mapped=fdk__keymap_group(server.groups,key->detail-8,mods,server.group);
        if (mapped) sym=mapped;
    }
    e->as.key.sym=fdk__keysym_key(sym);
    e->as.key.codepoint=fdk__keysym_unicode(sym);
    if (down && sym && !(sym>=0xffe1 && sym<=0xffee)) {
        char result[8];
        int rc=fdk_compose_feed(server.compose,sym,result,sizeof result);
        if (rc==FDK_COMPOSE_PARTIAL) e->type=FDK_EVENT_NONE;
        if (rc==FDK_COMPOSE_RESULT) {
            size_t pos=0;
            e->as.key.codepoint=fdk_utf8_next(result,&pos);
        }
    }
}

static bool wm_drag(fdk_window *win, fdk__deco_action action)
{
    xcb_atom_t mover=atom("_NET_WM_MOVERESIZE");
    xcb_get_property_reply_t *r=property(server.screen->root,atom("_NET_SUPPORTED"));
    bool supported=false;
    if (r && r->format==32 && r->type==XCB_ATOM_ATOM) {
        xcb_atom_t *list=xcb_get_property_value(r);
        for (unsigned i=0;i<r->value_len;i++) if (list[i]==mover) supported=true;
    }
    free(r);
    if (!supported) return false;

    /* Only transfer a live button grab. A queued release must not leave
     * the WM waiting for a button that is already up. */
    xcb_query_pointer_reply_t *ptr=xcb_query_pointer_reply(server.c,
        xcb_query_pointer(server.c,server.screen->root),NULL);
    bool held=ptr && (ptr->mask & XCB_BUTTON_MASK_1);
    free(ptr);
    if (!held) return false;
    unsigned direction=action==FDK__DECO_ACT_MOVE ? 8 :
                       (unsigned)(action-FDK__DECO_ACT_RESIZE_NW);
    xcb_ungrab_pointer(server.c,XCB_CURRENT_TIME);
    send_wm(win,mover,win->deco_press_root_x,win->deco_press_root_y,direction);
    return true;
}

static void start_drag(fdk_window *win,fdk__deco_action action)
{
    if (action==FDK__DECO_ACT_NONE) return;
    native *st=state(win);
    win->deco_last_click=0;
    if ((action==FDK__DECO_ACT_MOVE || st->sync_id) && wm_drag(win,action)) {
        /* The manager receives the release, so finish local tracking now. */
        fdk__deco_drag_done(win);
        return;
    }
    fdk__drag_begin(&st->drag,win,action);
    if ((int)st->hints[5]>st->drag.min_w) st->drag.min_w=st->hints[5];
    if ((int)st->hints[6]>st->drag.min_h) st->drag.min_h=st->hints[6];
    x11_get_pos(win,&st->drag.base_x,&st->drag.base_y);
}

static void configure_xcb(const xcb_configure_notify_event_t *cfg,bool exposed)
{
    fdk_window *win=fdk__window_list;
    while (win && (!win->backend || xid(win)!=cfg->window)) win=win->next;
    if (!win) return;
    native *st=state(win);
    if (st->sync_pending) {
        st->sync_pending=false;
        st->sync_ready=true;
    }
    bool resized=win->canvas.w!=cfg->width || win->canvas.h!=cfg->height;
    if (resized && fdk__window_resized(win,cfg->width,cfg->height)) {
        sync_presented(st);
        return;
    }
    if (resized && win->csd) {
        /* The old button locations no longer describe the visible frame. */
        fdk__deco_leave(win);
        win->deco_pressed_btn=0;
    }
    monitor_fit(win);
    if (resized || exposed) {
        if (!resized) fdk_canvas_invalidate(&win->canvas,0,0,0,0);
        fdk__push_event(&(fdk_event){.type=FDK_EVENT_WINDOW_EXPOSE,.window=win});
    } else if (!win->canvas.dmg_all) {
        /* No new frame is required for a position-only change. */
        sync_presented(st);
    }
}

static void dispatch_xcb(xcb_generic_event_t *raw)
{
    unsigned kind=raw->response_type&127;
    if (monitor_event(kind)) return;
    if (kind==XCB_GE_GENERIC) { xi_event((void *)raw); return; }
    if (server.xkb_event && kind==server.xkb_event) {
        if (((uint8_t *)raw)[1]<=1) keyboard_map();
        else if (((uint8_t *)raw)[1]==2) server.group=((uint8_t *)raw)[13]&3;
        return;
    }
    /* the input method answers on its own connection first */
    if (xim) fdk__xim_pump(xim);
    xcb_window_t id;
    xcb_key_press_event_t *input=(void *)raw;
    xcb_client_message_event_t *client=(void *)raw;
    switch (kind) {
    case XCB_SELECTION_REQUEST: serve_xcb((void *)raw); return;
    case XCB_SELECTION_CLEAR: {
        /* B9: another client owns a selection — but only THE ONE the
         * event names: losing PRIMARY must not drop the clipboard
         * text we still serve (and vice versa) */
        xcb_selection_clear_event_t *sc=(void *)raw;
        if (sc->selection==selection.clip) {
            free(selection.text);
            selection.text=NULL;
            selection.count=0;
            fdk_event ev={.type=FDK_EVENT_CLIPBOARD_LOST};
            fdk__push_event(&ev);
        } else if (sc->selection==selection.primary) {
            free(selection.selection);
            selection.selection=NULL;
        }
        return;
    }
    case XCB_SELECTION_NOTIFY:
        if (async_read.window && ((xcb_selection_notify_event_t *)raw)->requestor==async_read.window) {
            async_read.failed=((xcb_selection_notify_event_t *)raw)->property!=selection.property;
            async_read.ready=true;
            return;
        }
        selection.answer=true;
        selection.accepted=((xcb_selection_notify_event_t *)raw)->property==selection.property;
        return;
    case XCB_PROPERTY_NOTIFY: {
        xcb_property_notify_event_t *p=(void *)raw;
        if ((async_read.incr || async_read.sequence) && p->window==async_read.window &&
            p->atom==selection.property && p->state==XCB_PROPERTY_NEW_VALUE)
            async_read.ready=true;
        selection_property(p);
        if (p->atom!=server.state) return;
        id=p->window;
        break;
    }
    case XCB_MAPPING_NOTIFY: keyboard_map(); return;
    case XCB_EXPOSE: id=((xcb_expose_event_t *)raw)->window; break;
    case XCB_CLIENT_MESSAGE: id=client->window; break;
    case XCB_FOCUS_IN: case XCB_FOCUS_OUT: id=((xcb_focus_in_event_t *)raw)->event; break;
    case XCB_KEY_PRESS: case XCB_KEY_RELEASE:
    case XCB_BUTTON_PRESS: case XCB_BUTTON_RELEASE:
    case XCB_ENTER_NOTIFY: case XCB_LEAVE_NOTIFY:
    case XCB_MOTION_NOTIFY: id=input->event; break;
    case XCB_UNMAP_NOTIFY: id=((xcb_unmap_notify_event_t *)raw)->window; break;
    case XCB_MAP_NOTIFY: id=((xcb_map_notify_event_t *)raw)->window; break;
    default: return;
    }
    fdk_window *win=fdk__window_list;
    while (win && xid(win)!=id) win=win->next;
    if (!win) return;
    native *st=state(win);
    fdk_event e={.window=win};
    fdk__deco_action act=FDK__DECO_ACT_NONE;
    switch (kind) {
    case XCB_PROPERTY_NOTIFY: x11_window_state(win); return;
    case XCB_CLIENT_MESSAGE:
        if (st->sync_id && client->type==server.protocols && client->format==32 &&
            client->data.data32[0]==server.sync) {
            st->sync_lo=client->data.data32[2];
            st->sync_hi=client->data.data32[3];
            st->sync_pending=true;
            st->sync_ready=false;
            return;
        }
        if (client->type==server.protocols && client->data.data32[0]==server.save)
            e.type=FDK_EVENT_SESSION_SAVE;
        else if (client->type==server.protocols && client->data.data32[0]==server.close)
            e.type=FDK_EVENT_WINDOW_CLOSE;
        else xd_receive(win,client);
        break;
    case XCB_EXPOSE: {
        xcb_expose_event_t *area=(void *)raw;
        fdk__canvas_damage(&win->canvas,area->x,area->y,area->width,area->height);
        if (!area->count) e.type=FDK_EVENT_WINDOW_EXPOSE;
        break;
    }
    case XCB_UNMAP_NOTIFY:
        e.type=FDK_EVENT_WINDOW_OCCLUSION;
        e.as.occlusion.occluded=true;
        break;
    case XCB_MAP_NOTIFY:
        monitor_fit(win);
        e.type=FDK_EVENT_WINDOW_OCCLUSION;
        e.as.occlusion.occluded=false;
        break;
    case XCB_FOCUS_IN: e.type=FDK_EVENT_WINDOW_FOCUS_IN; break;
    case XCB_FOCUS_OUT:
        memset(st->pressed,0,sizeof st->pressed);
        e.type=FDK_EVENT_WINDOW_FOCUS_OUT;
        break;
    case XCB_ENTER_NOTIFY: case XCB_LEAVE_NOTIFY:
        if (kind==XCB_LEAVE_NOTIFY) fdk__deco_leave(win);
        else if (!win->deco_press)
            fdk__deco_motion(win,input->event_x,input->event_y,NULL);
        st->chrome_dirty=win->csd;
        e.type=kind==XCB_ENTER_NOTIFY ? FDK_EVENT_POINTER_ENTER : FDK_EVENT_POINTER_LEAVE;
        e.as.motion.x=input->event_x; e.as.motion.y=input->event_y;
        e.time=input->time; /* B11: the server's clock */
        break;
    case XCB_KEY_PRESS: case XCB_KEY_RELEASE:
        /* a press goes through the input method first; consumed
         * presses come back as preedit/commit events, not as keys */
        if (kind==XCB_KEY_PRESS && xim && fdk__xim_active(xim)
            && fdk__xim_filter_key(xim,(const uint8_t *)raw))
            return;
        e.time=input->time; /* B11 */
        key_xcb(&e,input,kind==XCB_KEY_PRESS);
        break;
    case XCB_MOTION_NOTIFY:
        st->chrome_dirty=win->csd;
        /* The Openbox release-outside case: real drags end when a real
         * motion arrives with the button already up. A synthetic press
         * (test drivers, accessibility tools) never sets the server's
         * button state, so its warp motions carry no button — they must
         * not cancel what the synthetic events are driving. */
        if (!(input->state & XCB_BUTTON_MASK_1) && st->press_real
            && (win->deco_press || st->drag.act)) {
            st->drag.act=FDK__DECO_ACT_NONE;
            fdk__deco_drag_done(win);
        }
        if (xd.active) xd_move(input->root_x,input->root_y,input->time);
        if (!st->drag.act && fdk__deco_motion(win,input->event_x,input->event_y,&act)) {
            start_drag(win,act);
            if (!st->drag.act) return;
        }
        if (st->drag.act) {
            int x,y,w,h;
            fdk__drag_rect(&st->drag,input->root_x,input->root_y,&x,&y,&w,&h);
            uint32_t values[]={x,y,w,h};
            xcb_configure_window(server.c,id,st->drag.act==FDK__DECO_ACT_MOVE ? 3 : 15,values);
            xcb_flush(server.c);
            return;
        }
        e.type=FDK_EVENT_POINTER_MOTION;
        e.time=input->time; /* B11 */
        e.as.motion.x=input->event_x;
        e.as.motion.y=input->event_y;
        break;
    case XCB_BUTTON_PRESS: case XCB_BUTTON_RELEASE: {
        e.time=input->time; /* B11: buttons and the wheel alike */
        if (xd.active && kind==XCB_BUTTON_RELEASE) {
            xd.active=false;
            preview_close();
            xd_send(xd.destination,xd.drop,xd.source,0,input->time,0,0);
            if (!xd.destination) {
                fdk_drag_end_cb end=xd.end;
                xd.end=NULL;
                selection.provider=NULL;
                xd_source_cleanup();
                if (end) end(win,true);
            }
            return;
        }
        int button=input->detail;
        bool down=kind==XCB_BUTTON_PRESS;
        if (button>=4 && button<=7) {
            if (!down) return;
            e.type=FDK_EVENT_POINTER_WHEEL;
            e.as.wheel.dx=(button==7)-(button==6);
            e.as.wheel.dy=(button==4)-(button==5);
            break;
        }
        if (down) {
            win->deco_press_root_x=input->root_x;
            win->deco_press_root_y=input->root_y;
        } else if (st->drag.act) {
            st->drag.act=FDK__DECO_ACT_NONE;
            fdk__deco_drag_done(win);
            return;
        }
        st->press_real = kind != XCB_BUTTON_RELEASE
                       && !(raw->response_type & 0x80);
        if (fdk__deco_pointer(win,input->event_x,input->event_y,down,button,&act)) {
            start_drag(win,act);
            st->chrome_dirty=true;
            return;
        }
        if (down) {
            bool again=button==st->button && input->time-st->click_time<400 &&
                abs(st->x-input->event_x)<=4 && abs(st->y-input->event_y)<=4;
            st->clicks=again && st->clicks<3 ? st->clicks+1 : 1;
            st->click_time=input->time; st->button=button;
            st->x=input->event_x; st->y=input->event_y;
        }
        e.type=FDK_EVENT_POINTER_BUTTON;
        e.as.button.button=button;
        e.as.button.down=down;
        e.as.button.x=input->event_x; e.as.button.y=input->event_y;
        e.as.button.count=st->clicks;
        break;
    }
    }
    if (e.type) fdk__push_event(&e);
}

static void wake_fd(int fd) { server.wake=fd; }

/* re-create one window's X resources on the (re)connected server; the
 * canvas is client-side memory, so an EXPOSE redraws it */
static void remap_window_xcb(fdk_window *win)
{
    native *st = state(win);
    if (!st)
        return;
    st->id = xcb_generate_id(server.c);
    uint32_t values[] = { XCB_GRAVITY_NORTH_WEST,
                         XCB_EVENT_MASK_EXPOSURE
                         | XCB_EVENT_MASK_STRUCTURE_NOTIFY
                         | XCB_EVENT_MASK_KEY_PRESS
                         | XCB_EVENT_MASK_KEY_RELEASE
                         | XCB_EVENT_MASK_BUTTON_PRESS
                         | XCB_EVENT_MASK_BUTTON_RELEASE
                         | XCB_EVENT_MASK_POINTER_MOTION
                         | XCB_EVENT_MASK_ENTER_WINDOW
                         | XCB_EVENT_MASK_LEAVE_WINDOW
                         | XCB_EVENT_MASK_PROPERTY_CHANGE };
    xcb_create_window(server.c, XCB_COPY_FROM_PARENT, st->id,
                      server.screen->root, 0, 0, win->canvas.w,
                      win->canvas.h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      server.screen->root_visual,
                      XCB_CW_BIT_GRAVITY | XCB_CW_EVENT_MASK, values);
    xi_select(st->id);
    st->gc = xcb_generate_id(server.c);
    xcb_create_gc(server.c, st->gc, st->id, 0, NULL);
    set_window_protocols(win);
    title_xcb(win, win->title);
    initial_size_hints(win);
    xcb_map_window(server.c, st->id);
    xcb_flush(server.c);
    fdk_event ev = { .type = FDK_EVENT_WINDOW_EXPOSE, .window = win };
    fdk__push_event(&ev);
}

static void remap_all_xcb(void)
{
    for (fdk_window *w = fdk__window_list; w; w = w->next)
        remap_window_xcb(w);
}

/* B8: adopt a foreign window — the FDK side owns nothing but a GC and
 * the event mask (EXPOSE lets the host render cooperatively through
 * our canvas); the geometry is reported back for the canvas alloc */
int x11_wrap_native(fdk_window *win, uintptr_t native_id, int *w, int *h)
{
    native *st = calloc(1, sizeof *st);
    if (!st)
        return -1;
    st->id = (xcb_window_t)native_id;
    st->foreign = true;
    uint32_t mask = XCB_EVENT_MASK_EXPOSURE
                  | XCB_EVENT_MASK_STRUCTURE_NOTIFY
                  | XCB_EVENT_MASK_POINTER_MOTION
                  | XCB_EVENT_MASK_BUTTON_PRESS
                  | XCB_EVENT_MASK_BUTTON_RELEASE
                  | XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE;
    xcb_change_window_attributes(server.c, st->id, XCB_CW_EVENT_MASK, &mask);
    st->gc = xcb_generate_id(server.c);
    xcb_create_gc(server.c, st->gc, st->id, 0, NULL);
    xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(server.c,
        xcb_get_geometry(server.c, st->id), NULL);
    if (!g) {
        xcb_free_gc(server.c, st->gc);
        free(st);
        fdk__set_error("wrap_native: no such window on this display");
        return -1;
    }
    *w = (int)g->width;
    *h = (int)g->height;
    free(g);
    win->backend = st;
    return 0;
}

static int embed_xcb(fdk_window *parent, uintptr_t native_id, bool out)
{
    if (!parent || !native_id)
        return -1;
    xcb_window_t target = out ? server.screen->root : xid(parent);
    if (!xcb_request_check(server.c, xcb_reparent_window_checked(server.c,
            (xcb_window_t)native_id, target, 0, 0))) {
        if (!out)
            xcb_map_window(server.c, (xcb_window_t)native_id);
        xcb_flush(server.c);
        return 0;
    }
    fdk__set_error("embed: the reparent was rejected");
    return -1;
}

int x11_embed(fdk_window *parent, uintptr_t native_id, bool out)
{
    if (!x11_ready())
        return -1;
    return embed_xcb(parent, native_id, out);
}

uintptr_t x11_native_id(fdk_window *win)
{
    return win && win->backend ? (uintptr_t)xid(win) : 0;
}

static void pump_xcb(int ms)
{
    if (server_lost) {
        if (pump_us() < reconnect_at_us)
            return;
        if (init_xcb() == 0) {
            server_lost = false;
            remap_all_xcb();
            fdk_event ev = { .type = FDK_EVENT_DISPLAY_REGAINED };
            fdk__push_event(&ev);
        } else {
            reconnect_at_us = pump_us() + 500000; /* retry twice a second */
        }
        return;
    }
    xcb_flush(server.c);
    if (xim) fdk__xim_pump(xim);
    xcb_generic_event_t *ev=xcb_poll_for_event(server.c);
    if (!ev) {
        struct pollfd fds[]={{xcb_get_file_descriptor(server.c),POLLIN,0},
                             {server.wake,POLLIN,0},
                             {xim ? fdk__xim_fd(xim) : -1,POLLIN,0}};
        if (poll(fds,3,ms)<=0) return;
        if (fds[1].revents&POLLIN) fdk__wake_drain(server.wake);
        if (xim) fdk__xim_pump(xim);
        ev=xcb_poll_for_event(server.c);
    }
    /* A WM sends ConfigureNotify interleaved with Expose while dragging.
     * Allocate and lay out only the last size in each queued burst. Keep
     * input ordered and never discard damage when returning to an old size. */
    xcb_configure_notify_event_t pending={0};
    bool exposed=false;
    while (ev || pending.window) {
        unsigned kind=ev ? ev->response_type&127 : 0;
        xcb_configure_notify_event_t *cfg=(void *)ev;
        xcb_expose_event_t *area=(void *)ev;
        if (pending.window && kind==XCB_EXPOSE && area->window==pending.window) {
            exposed=true;
        } else if (kind==XCB_CONFIGURE_NOTIFY &&
                   (!pending.window || cfg->window==pending.window)) {
            pending=*cfg;
        } else {
            if (pending.window) {
                configure_xcb(&pending,exposed);
                pending.window=0;
                exposed=false;
                continue;
            }
            dispatch_xcb(ev);
        }
        free(ev);
        ev=xcb_poll_for_event(server.c);
    }
    /* Process every motion and button in order, but swap at most once
     * per batch. A vsync wait per crossed button backs up real mice.
     * Leave a newly allocated canvas to the application's resize frame. */
    for (fdk_window *w=fdk__window_list;w;w=w->next) {
        if (!w->backend || !state(w)->chrome_dirty) continue;
        state(w)->chrome_dirty=false;
        if (!w->canvas.dmg_all && fdk__deco_signature(w)!=w->deco_sig)
            fdk_window_present(w);
    }
    if (xcb_connection_has_error(server.c)) {
        server_lost = true;
        disconnect_xcb(); /* also drops the compose table and XIM */
        xim = NULL;
        xim_win = NULL;
        fdk_event ev = { .type = FDK_EVENT_DISPLAY_LOST };
        fdk__push_event(&ev);
        reconnect_at_us = pump_us() + 300000;
        return; /* the pump's tail would touch the dead connection */
    }
}

/* the fdk_ime_enable/disable hook for the X11 backend: native XIM.
 * The spot starts at the focused entry's caret — the position a
 * server hangs its candidate window on. */
void fdk__xcb_ime_rect(fdk_window *win)
{
    if (xim && xim_win==win)
        fdk__xim_set_spot(xim,win->ime_x,win->ime_y+win->ime_h/2);
}

void fdk__xcb_ime_notify(fdk_window *win, bool enable)
{
    if (enable) {
        if (!xim && (xim=fdk__xim_open(win,xid(win),server.screen->root,
                                       0,0))) {
            xim_win=win;
            int sx=0,sy=0;
            widget_win *ws=fdk__w_wstate(win);
            fdk_widget *f=ws ? ws->focus : NULL;
            if (f && (f->type==FDK_W_ENTRY||f->type==FDK_W_TEXTEDIT)) {
                fdk_theme t=fdk__w_theme_of(ws);
                fdk_font *font=fdk__w_default_font(t.font_size);
                if (font) {
                    sx=f->x+fdk__entry_caret_x(f,font)+2;
                    sy=f->y+f->h/2;
                }
            }
            fdk__xim_set_spot(xim,sx,sy);
            fdk__xim_focus(xim,true);
        }
    } else if (xim) {
        fdk__xim_focus(xim,false);
    }
}

static fdk_subpixel subpixel_xcb(void)
{
    xcb_get_property_reply_t *r=property(server.screen->root,XCB_ATOM_RESOURCE_MANAGER);
    int order=-1;
    if (r && r->format==8) {
        char *data=strndup(xcb_get_property_value(r),r->value_len);
        char *save=NULL;
        for (char *line=data ? strtok_r(data,"\n",&save) : NULL;line;line=strtok_r(NULL,"\n",&save)) {
            char value[32];
            if (sscanf(line," Xft.rgba : %31s",value)==1 ||
                sscanf(line," Xft*rgba : %31s",value)==1)
                order=fdk__parse_rgba(value);
        }
        free(data);
    }
    free(r);
    return order<0 ? FDK_SUBPIXEL_NONE : (fdk_subpixel)order;
}

static void cursor_xcb(fdk_window *win,fdk_cursor shape)
{
    if ((unsigned)shape>=FDK_CURSOR_COUNT) return;
    xcb_cursor_t temp=0;
    const fdk_cursor_image *custom=fdk__cursor_frame(win);
    xcb_cursor_t *cursor=custom ? &temp : &server.cursors[shape];
    if (!*cursor) {
        const fdk_cursor_image *img=custom ? custom : shape==FDK_CURSOR_NONE ? NULL : fdk__cursor_load(shape);
        if (!img && shape!=FDK_CURSOR_NONE) {
            xcb_font_t font=xcb_generate_id(server.c);
            xcb_open_font(server.c,font,6,"cursor");
            *cursor=xcb_generate_id(server.c);
            unsigned glyph=shape==FDK_CURSOR_TEXT ? 152 : shape==FDK_CURSOR_WAIT ? 150 : 68;
            xcb_create_glyph_cursor(server.c,*cursor,font,font,glyph,glyph+1,0,0,0,65535,65535,65535);
            xcb_close_font(server.c,font);
        } else {
            int w=img ? img->width : 1,h=img ? img->height : 1;
            xcb_pixmap_t planes[2];
            xcb_gcontext_t gc=xcb_generate_id(server.c);
            for (int p=0;p<2;p++) {
                planes[p]=xcb_generate_id(server.c);
                xcb_create_pixmap(server.c,1,planes[p],xid(win),w,h);
                if (!p) xcb_create_gc(server.c,gc,planes[p],0,NULL);
                xcb_change_gc(server.c,gc,XCB_GC_FOREGROUND,(uint32_t[]){0});
                xcb_poly_fill_rectangle(server.c,planes[p],gc,1,(xcb_rectangle_t[]){{0,0,w,h}});
                xcb_change_gc(server.c,gc,XCB_GC_FOREGROUND,(uint32_t[]){1});
                for (int y=0;img && y<h;y++) {
                    xcb_point_t points[256];
                    int n=0;
                    for (int x=0;x<w;x++) {
                        uint32_t a=img->argb[y*w+x];
                        if ((a>>24)>=128 && (p || ((a>>16)&255)*299+((a>>8)&255)*587+(a&255)*114<128000))
                            points[n++]=(xcb_point_t){x,y};
                        if (n==256 || (n && x==w-1)) {
                            xcb_poly_point(server.c,XCB_COORD_MODE_ORIGIN,planes[p],gc,n,points);
                            n=0;
                        }
                    }
                }
            }
            xcb_free_gc(server.c,gc);
            *cursor=xcb_generate_id(server.c);
            xcb_create_cursor(server.c,*cursor,planes[0],planes[1],0,0,0,65535,65535,65535,
                              img ? img->xhot : 0,img ? img->yhot : 0);
            for (int p=0;p<2;p++) xcb_free_pixmap(server.c,planes[p]);
        }
    }
    xcb_change_window_attributes(server.c,xid(win),XCB_CW_CURSOR,cursor);
    if (temp) xcb_free_cursor(server.c,temp);
    xcb_flush(server.c);
}

static const fdk_backend backend={
    .window_set_cursor=cursor_xcb, .subpixel=subpixel_xcb,
    .name="x11", .init=init_xcb, .shutdown=disconnect_xcb,
    .window_create=create_xcb, .window_destroy=destroy_xcb,
    .window_set_title=title_xcb, .window_resize=resize_xcb,
    .window_minimize=minimize_xcb, .window_maximize=maximize_xcb,
    .present=present_xcb, .present_damage=damage_xcb,
    .clipboard_set=set_text, .clipboard_get=get_text,
    .clipboard_set_formats=set_formats, .clipboard_get_format=get_format,
    .clipboard_formats=formats_xcb,
    .clipboard_offer_manager=offer_manager,
    .supports=supports_xcb,
    .input_seat_count=NULL,
    .pointer_grab=grab_xcb,
    .button_map=button_map_xcb,
    .button_map_set=button_map_set_xcb,
    .primary_set=set_primary, .primary_get=get_primary,
    .pump=pump_xcb, .set_wake_fd=wake_fd, .gl_area_init=gl_area_init_xcb, .gl_reinit=gl_reinit_xcb
};
const fdk_backend *fdk__x11_backend(void) { return &backend; }

/* Independent X11 readback tests use a second connection. */
unsigned long fdk__x11_xid(const fdk_window *win)
{
    xcb_get_input_focus_reply_t *sync=xcb_get_input_focus_reply(server.c,
        xcb_get_input_focus(server.c),NULL);
    free(sync);
    return xid(win);
}
