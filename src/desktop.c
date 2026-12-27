#include "fdk_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

unsigned fdk_window_state(const fdk_window *w)
{
    return w ? w->state_flags : 0;
}

void fdk__state(fdk_window *w,unsigned mask,unsigned value)
{
    unsigned next=(w->state_flags & ~mask) | (value & mask);
    if (next==w->state_flags) return;
    fdk_event e={.window=w,.type=FDK_EVENT_WINDOW_STATE};
    e.as.state.changed=w->state_flags ^ next;
    e.as.state.flags=w->state_flags=next;
    if (mask & FDK_STATE_MAXIMIZED) w->maximized=!!(next & FDK_STATE_MAXIMIZED);
    fdk__push_event(&e);
}

int fdk_window_set_modal(fdk_window *dialog,fdk_window *parent)
{
    if (!dialog || dialog->popup_parent) return -1;
    for (fdk_window *it=parent;it;it=it->modal_parent)
        if (it==dialog) return -1;
    if (fdk_window_set_transient_for(dialog,parent)) return -1;
    dialog->modal_parent=parent;
    return 0;
}

int fdk_window_set_blur(fdk_window *w,int x,int y,int width,int height)
{
    if (!w || width<0 || height<0 || (!width != !height)) return -1;
#ifdef FDK_HAVE_WAYLAND
    extern int fdk__wl_blur(fdk_window *,int,int,int,int);
    if (!strcmp(w->backend_name,"wayland")) return fdk__wl_blur(w,x,y,width,height);
#endif
#ifdef FDK_HAVE_XCB
    extern int fdk__xcb_blur(fdk_window *,int,int,int,int);
    if (!strcmp(w->backend_name,"x11")) return fdk__xcb_blur(w,x,y,width,height);
#endif
    (void)x; (void)y;
    fdk__set_error("background blur unavailable");
    return -1;
}

typedef struct cursor_frames {
    fdk_cursor_image image;
    int index, count;
    fdk_timer timer;
    uint32_t pixels[];
} cursor_frames;

bool fdk__cursor_animated(const fdk_window *win)
{
    return win->cursor_frames && win->cursor_frames->count>1;
}

const fdk_cursor_image *fdk__cursor_frame(fdk_window *w)
{
    return w && w->cursor_frames ? &w->cursor_frames->image : NULL;
}

void fdk__cursor_stop(fdk_window *w)
{
    if (!w->cursor_frames) return;
    if (w->cursor_frames->timer) fdk_timer_cancel(w->cursor_frames->timer);
    free(w->cursor_frames);
    w->cursor_frames=NULL;
}

static void cursor_tick(void *user)
{
    fdk_window *w=user;
    cursor_frames *c=w->cursor_frames;
    c->index=(c->index+1)%c->count;
    c->image.argb=c->pixels+c->index*c->image.width*c->image.height;
    fdk__backend->window_set_cursor(w,FDK_CURSOR_DEFAULT);
}

int fdk_window_set_cursor_frames(fdk_window *w,const uint32_t *pixels,
    int width,int height,int hx,int hy,int count,int ms)
{
    if (!w || !pixels || width<1 || height<1 || width>256 || height>256 ||
        hx<0 || hy<0 || hx>=width || hy>=height || count<1 || count>256 ||
        (count>1 && ms<1) || (strcmp(w->backend_name,"x11") &&
        strcmp(w->backend_name,"wayland"))) return -1;
    size_t bytes=(size_t)width*height*count*sizeof *pixels;
    cursor_frames *c=calloc(1,sizeof *c+bytes);
    if (!c) return -1;
    c->image=(fdk_cursor_image){width,height,hx,hy,c->pixels};
    c->count=count;
    c->index=-1;
    memcpy(c->pixels,pixels,bytes);
    if (count>1 && !(c->timer=fdk_timer_every(ms,cursor_tick,w))) {
        free(c);
        return -1;
    }
    fdk__cursor_stop(w);
    w->cursor_frames=c;
    cursor_tick(w);
    return 0;
}

int fdk_window_session_save(fdk_app *app,fdk_window *win)
{
    if (!win) return -1;
    int width,height,x=0,y=0;
    fdk_window_get_size(win,&width,&height);
    int top,edge;
    fdk__deco_metrics(win,&top,&edge);
    width-=2*edge;
    height-=top+edge;
    double scale=fdk_window_scale(win);
    int has_pos=!strcmp(win->backend_name,"x11") && !fdk_window_get_position(win,&x,&y);
    char state[160];
    snprintf(state,sizeof state,"FDK1 %d %d %d %d %d %d",
        (int)(width/scale+.5),(int)(height/scale+.5),has_pos,x,y,win->maximized);
    int rc=fdk_app_session_save(app,state);
#ifdef FDK_HAVE_XCB
    if (!rc && !strcmp(win->backend_name,"x11")) {
        extern void fdk__xcb_session_ack(fdk_window *);
        fdk__xcb_session_ack(win);
    }
#endif
    return rc;
}

fdk_window *fdk_window_session_restore(fdk_app *app,const fdk_window_desc *fallback)
{
    if (!fallback) return NULL;
    fdk_window_desc desc=*fallback;
    char *s=fdk_app_session_load(app);
    int width,height,placed,x,y,max;
    bool valid=s && sscanf(s,"FDK1 %6d %6d %1d %8d %8d %1d",
        &width,&height,&placed,&x,&y,&max)==6 && width>0 && height>0 &&
        width<=32768 && height<=32768;
    free(s);
    if (valid) { desc.width=width; desc.height=height; }
    fdk_window *w=fdk_window_create(&desc);
    if (w && valid) {
        if (placed && !strcmp(w->backend_name,"x11")) fdk_window_set_position(w,x,y);
        if (max) fdk_window_set_maximized(w,true);
    }
    return w;
}
