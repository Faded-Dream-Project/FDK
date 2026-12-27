/* Native shell popups. Positioner coordinates are relative to the parent
 * window geometry, independent of the surface buffer scale. */
static void popup_configure(void *data,struct wl_proxy *popup,
                            int x,int y,int width,int height)
{
    (void)popup; (void)x; (void)y;
    wl_window *st=wl_state(data);
    st->pending_w=width;
    st->pending_h=height;
}

static void popup_done(void *data,struct wl_proxy *popup)
{
    (void)popup;
    push_event(data,FDK_EVENT_WINDOW_CLOSE);
}

static void *popup_listener[]={popup_configure,popup_done};

static void drop_proxy(struct wl_proxy *p)
{
    if (!p) return;
    fdk__wl_proxy_marshal(p,0u);
    fdk__wl_proxy_destroy(p);
}

static bool assign_popup(fdk_window *win,const fdk_window_desc *d)
{
    wl_window *st=wl_state(win), *parent=wl_state(d->popup_parent);
    struct wl_proxy *pos=fdk__wl_proxy_marshal_constructor(
        (struct wl_proxy *)wl.wm_base,1,&xdg_positioner_interface,NULL);
    if (!pos) return false;
    fdk__wl_proxy_marshal(pos,1,d->width,d->height);
    fdk__wl_proxy_marshal(pos,2,d->anchor_x,d->anchor_y,
                          d->anchor_width>0 ? d->anchor_width : 1,
                          d->anchor_height>0 ? d->anchor_height : 1);
    fdk__wl_proxy_marshal(pos,3,6u); /* bottom left */
    fdk__wl_proxy_marshal(pos,4,8u); /* bottom right */
    fdk__wl_proxy_marshal(pos,5,15u); /* flip and slide on both axes */
    st->popup=fdk__wl_proxy_marshal_constructor((struct wl_proxy *)st->xdg_surface,
                       2,&popup_iface,NULL,parent->xdg_surface,pos);
    drop_proxy(pos);
    if (!st->popup) return false;
    fdk__wl_proxy_add_listener(st->popup,(void (**)(void))popup_listener,win);
    return true;
}

/* ext-background-effect-v1. Capabilities may change with compositor policy. */
static const struct wl_interface *blur_region_types[]={&wl_region_interface};
static const struct wl_message blur_requests[]={
    {"destroy","",NULL},{"set_blur_region","?o",blur_region_types}
};
static const struct wl_interface blur_iface={
    "ext_background_effect_surface_v1",1,2,blur_requests,0,NULL
};
static const struct wl_interface *blur_get_types[]={&blur_iface,&wl_surface_interface};
static const struct wl_message effects_requests[]={
    {"destroy","",NULL},{"get_background_effect","no",blur_get_types}
};
static const struct wl_message effects_events[]={{"capabilities","u",NULL}};
static const struct wl_interface effects_iface={
    "ext_background_effect_manager_v1",1,2,effects_requests,1,effects_events
};

static void effects_caps(void *data,struct wl_proxy *manager,uint32_t flags)
{
    (void)data; (void)manager;
    wl.can_blur=(flags & 1)!=0;
}
static void *effects_listener[]={effects_caps};

int fdk__wl_blur(fdk_window *win,int x,int y,int width,int height)
{
    wl_window *st=wl_state(win);
    if (!wl.effects || (!wl.can_blur && width)) {
        fdk__set_error("Wayland compositor does not advertise blur");
        return -1;
    }
    if (!st->blur)
        st->blur=fdk__wl_proxy_marshal_constructor(wl.effects,1,&blur_iface,NULL,st->surface);
    if (!st->blur) return -1;
    struct wl_proxy *region=NULL;
    if (width) {
        region=fdk__wl_proxy_marshal_constructor((struct wl_proxy *)wl.compositor,
                                                 1,&wl_region_interface,NULL);
        if (!region) return -1;
        fdk__wl_proxy_marshal(region,1,x,y,width,height);
    }
    fdk__wl_proxy_marshal(st->blur,1,region);
    drop_proxy(region);
    /* The next surface commit applies the double-buffered effect. */
    wl__flush_requests();
    return 0;
}
