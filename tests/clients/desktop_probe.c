#include "fdk/fdk.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <xcb/xcb.h>
#define SIZE 2097171
static int completed, ticks;
static const char mime[]="application/x-fdk-binary";
static size_t provide(const char *type,void *user,unsigned char **out)
{
    (void)user;
    if (strcmp(type,mime)) return 0;
    *out=malloc(SIZE);
    assert(*out);
    for (int i=0;i<SIZE;i++) (*out)[i]=(unsigned char)i;
    return SIZE;
}

static void done(const unsigned char *data,size_t n,void *user)
{
    if (!user) {
        assert(!data && !n);
    } else {
        assert(data && n==SIZE);
        for (int i=0;i<SIZE;i++) assert(data[i]==(unsigned char)i);
    }
    completed++;
}

static void tick(void *unused) { (void)unused; ticks++; }

static xcb_atom_t atom(xcb_connection_t *c,const char *name)
{
    xcb_intern_atom_reply_t *r=xcb_intern_atom_reply(c,xcb_intern_atom(c,0,strlen(name),name),NULL);
    assert(r);
    xcb_atom_t id=r->atom;
    free(r);
    return id;
}

static void pump(int ms)
{
    fdk_event e;
    uint64_t deadline=fdk_time_ms()+ms;
    while (fdk_time_ms()<deadline)
        if (fdk_wait_event(&e,5)) assert(e.type!=FDK_EVENT_DISPLAY_LOST);
}

int main(int argc,char **argv)
{
    bool wl=argc>1 && !strcmp(argv[1],"wayland");
    assert(fdk_init(wl ? FDK_PLATFORM_WAYLAND : FDK_PLATFORM_X11)==0);
    fdk_window_desc desc={.title="desktop probe",.width=240,.height=140,.csd=FDK_CSD_OFF};
    fdk_window *a=fdk_window_create(&desc);
    assert(a);
    pump(100);
    fdk_canvas_clear(fdk_window_canvas(a),FDK_RGB(12,30,40));
    fdk_window_present(a);
    pump(100);
    fdk_output screen={0};
    if (!wl) {
        assert(!fdk_window_output_at(a,0,&screen));
        assert(!fdk_window_set_position(a,screen.width-240,screen.height-140));
    }
    fdk_window_desc popup={.popup_parent=a,.width=100,.height=80,.anchor_x=220,.anchor_y=130,
                           .anchor_width=10,.anchor_height=5,.csd=FDK_CSD_OFF};
    fdk_window *p=fdk_window_create(&popup);
    assert(p);
    pump(80);
    fdk_canvas_clear(fdk_window_canvas(p),FDK_RGB(110,40,20));
    fdk_window_present(p);
    pump(80);
    int pw,ph;
    fdk_window_get_size(p,&pw,&ph);
    assert(pw>=100 && ph>=80);
    if (!wl) {
        int x,y;
        assert(!fdk_window_get_position(p,&x,&y));
        assert(x==screen.width-110 && y==screen.height-90);
    }
    assert(fdk_window_set_blur(a,0,0,10,10)==-1);
    fdk_window_destroy(p);
    fdk_window *b=fdk_window_create(&desc);
    assert(b && fdk_window_set_modal(b,a)==0);
    assert(fdk_window_set_modal(a,b)==-1);
    assert(!fdk_window_set_modal(b,NULL));
    fdk_window_destroy(b);
    uint32_t pixels[]={0xffffffff,0xff000000,0xff000000,0xffffffff};
    assert(fdk_window_set_cursor_frames(a,pixels,2,1,1,0,2,20)==0);
    pump(65);
    assert(!fdk_window_set_cursor(a,FDK_CURSOR_TEXT));
    if (wl) {
        assert(!fdk_window_should_close(a));
        fdk_window_destroy(a);
        fdk_shutdown();
        puts("Wayland native popup and transient: PASS");
        return 0;
    }
    xcb_connection_t *c=xcb_connect(NULL,NULL);
    xcb_window_t id=fdk_window_native_id(a);
    xcb_window_t root=xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
    xcb_atom_t support=atom(c,"_NET_SUPPORTED");
    xcb_atom_t blur=atom(c,"_KDE_NET_WM_BLUR_BEHIND_REGION");
    xcb_generic_error_t *err=xcb_request_check(c,xcb_change_property_checked(c,
        XCB_PROP_MODE_REPLACE,root,support,XCB_ATOM_ATOM,32,1,&blur));
    assert(!err);
    assert(!fdk_window_set_blur(a,1,2,30,40));
    pump(20);
    xcb_get_property_reply_t *r=xcb_get_property_reply(c,
        xcb_get_property(c,0,id,blur,XCB_ATOM_CARDINAL,0,4),NULL);
    uint32_t expected[]={1,2,30,40};
    assert(r && r->format==32 && r->value_len==4 &&
           !memcmp(xcb_get_property_value(r),expected,sizeof expected));
    free(r);
    assert(!fdk_window_set_blur(a,0,0,0,0));
    xcb_delete_property(c,root,support);
    xcb_atom_t state=atom(c,"_NET_WM_STATE");
    xcb_atom_t flags[]={atom(c,"_NET_WM_STATE_HIDDEN"),atom(c,"_NET_WM_STATE_MAXIMIZED_VERT")};
    xcb_change_property(c,XCB_PROP_MODE_REPLACE,id,state,XCB_ATOM_ATOM,32,2,flags);
    xcb_client_message_event_t msg={.response_type=XCB_CLIENT_MESSAGE,.format=32,.window=id,
        .type=atom(c,"WM_PROTOCOLS"),.data.data32={atom(c,"WM_SAVE_YOURSELF")}};
    xcb_send_event(c,0,id,0,(const char *)&msg);
    xcb_flush(c);
    bool saved=false,changed=false;
    for (int i=0;i<50 && !(saved && changed);i++) {
        fdk_event e;
        if (!fdk_wait_event(&e,20)) continue;
        if (e.type==FDK_EVENT_SESSION_SAVE) saved=true;
        if (e.type==FDK_EVENT_WINDOW_STATE && (e.as.state.flags&6)==6) changed=true;
    }
    assert(saved && changed);
    xcb_delete_property(c,id,state);
    xcb_flush(c);
    pump(50);
    assert(!(fdk_window_state(a)&6));
    fdk_app *app=fdk_app_new("org.fdk.sessionprobe");
    assert(app && !fdk_window_session_save(app,a));
    fdk_window_desc fallback={.width=42,.height=42,.csd=FDK_CSD_OFF};
    b=fdk_window_session_restore(app,&fallback);
    assert(b);
    fdk_window_get_size(b,&pw,&ph);
    assert(pw==240 && ph==140);
    fdk_window_destroy(b);
    fdk_app_session_save(app,NULL);
    fdk_object_unref((fdk_object *)app);
    xcb_disconnect(c);
    const char *types[]={mime};
    assert(!fdk_clipboard_set_formats(types,1,provide,NULL));
    fdk_timer timer=fdk_timer_every(2,tick,NULL);
    assert(!fdk_clipboard_get_async(mime,4000,done,a));
    assert(!completed);
    uint64_t until=fdk_time_ms()+5000;
    while (!completed && fdk_time_ms()<until) pump(10);
    assert(completed==1 && ticks>2);
    assert(!fdk_clipboard_get_async(mime,500,done,NULL));
    fdk_clipboard_cancel();
    pump(50);
    assert(completed==2);
    fdk_timer_cancel(timer);
    fdk_window_destroy(a);
    fdk_shutdown();
    puts("desktop integration: PASS");
    return 0;
}
#else
int main(void) { return 77; }
#endif
