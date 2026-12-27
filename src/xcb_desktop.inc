static void x11_window_state(fdk_window *w)
{
    xcb_get_property_reply_t *r=property(xid(w),server.state);
    unsigned flags=0;
    if (r && r->format==32 && r->type==XCB_ATOM_ATOM) {
        uint32_t *a=xcb_get_property_value(r);
        for (unsigned j=0;j<r->value_len;j++) {
            if (a[j]==server.hidden) flags|=FDK_STATE_MINIMIZED;
            if (a[j]==server.max_h || a[j]==server.max_v) flags|=FDK_STATE_MAXIMIZED;
            if (a[j]==server.full) flags|=FDK_STATE_FULLSCREEN;
            if (a[j]==server.tiled) flags|=FDK_STATE_TILED;
        }
    }
    free(r);
    fdk__state(w,FDK_STATE_MINIMIZED|FDK_STATE_MAXIMIZED|FDK_STATE_FULLSCREEN|
                 FDK_STATE_TILED,flags);
}

int fdk__xcb_blur(fdk_window *win,int x,int y,int width,int height)
{
    xcb_atom_t blur=atom("_KDE_NET_WM_BLUR_BEHIND_REGION");
    xcb_get_property_reply_t *r=property(server.screen->root,atom("_NET_SUPPORTED"));
    bool supported=false;
    if (r && r->format==32) {
        uint32_t *atoms=xcb_get_property_value(r);
        for (unsigned i=0;i<r->value_len;i++) if (atoms[i]==blur) supported=true;
    }
    free(r);
    if (!supported && width) {
        fdk__set_error("X11 compositor does not advertise blur");
        return -1;
    }
    if (width) {
        double s=fdk_window_scale(win);
        int32_t rect[]={(int)(x*s),(int)(y*s),(int)(width*s),(int)(height*s)};
        set_property(xid(win),blur,XCB_ATOM_CARDINAL,32,4,rect);
    } else xcb_delete_property(server.c,xid(win),blur);
    xcb_flush(server.c);
    return 0;
}

static void position_popup(fdk_window *win,const fdk_window_desc *d)
{
    fdk_window *parent=d->popup_parent;
    int x=0,y=0;
    x11_get_pos(parent,&x,&y);
    double scale=fdk_window_scale(parent);
    x+=(int)(d->anchor_x*scale);
    y+=(int)(d->anchor_y*scale);
    int w=win->canvas.w,h=win->canvas.h;
    int bottom=y+(int)(d->anchor_height*scale);
    fdk_output o={0,0,server.screen->width_in_pixels,server.screen->height_in_pixels,1};
    for (int i=0;i<x11_output_count(parent);i++) {
        fdk_output m;
        if (!x11_output_at(parent,i,&m) && x>=m.x && x<m.x+m.width &&
            y>=m.y && y<m.y+m.height) { o=m; break; }
    }
    if (x+w>o.x+o.width) x+=(int)(d->anchor_width*scale)-w;
    y=bottom+h>o.y+o.height ? y-h : bottom;
    if (x+w>o.x+o.width) x=o.x+o.width-w;
    if (y+h>o.y+o.height) y=o.y+o.height-h;
    x11_set_pos(win,x<o.x ? o.x : x,y<o.y ? o.y : y);
    xcb_change_window_attributes(server.c,xid(win),XCB_CW_OVERRIDE_REDIRECT,(uint32_t[]){1});
    set_property(xid(win),XCB_ATOM_WM_TRANSIENT_FOR,XCB_ATOM_WINDOW,32,1,
                 (uint32_t[]){xid(parent)});
    set_property(xid(win),atom("_NET_WM_WINDOW_TYPE"),XCB_ATOM_ATOM,32,1,
                 (uint32_t[]){atom("_NET_WM_WINDOW_TYPE_POPUP_MENU")});
}

/* ICCCM WM_SAVE_YOURSELF completion. Publish only the executable name. */
void fdk__xcb_session_ack(fdk_window *win)
{
#ifdef __linux__
    FILE *f=fopen("/proc/self/cmdline","rb");
    if (!f) return;
    char args[4096];
    size_t n=0;
    int c;
    while (n<sizeof args && (c=fgetc(f))!=EOF) {
        args[n++]=(char)c;
        if (!c) break;
    }
    fclose(f);
    if (n && n<sizeof args && !args[n-1]) {
        set_property(xid(win),XCB_ATOM_WM_COMMAND,XCB_ATOM_STRING,8,n,args);
        xcb_flush(server.c);
    }
#else
    (void)win;
#endif
}
