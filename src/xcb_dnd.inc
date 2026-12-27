/* XDND v5 copy operations. Coordinates in XdndPosition are packed root
   coordinates. Drag data travels on XdndSelection independently of CLIPBOARD. */
static struct {
    xcb_atom_t aware, enter, leave, position, status, drop, finished;
    xcb_atom_t copy, move, link, actionlist, types;
    xcb_window_t source, destination, peer;
    xcb_atom_t offered[16], incoming[16], chosen;
    unsigned action; /* B9: the negotiated DnD action */
    int count, x, y;
    bool active;
    fdk_drag_end_cb end;
} xd;

static void xd_init(void)
{
    memset(&xd,0,sizeof xd);
    xd.aware=atom("XdndAware");
    xd.enter=atom("XdndEnter");
    xd.leave=atom("XdndLeave");
    xd.position=atom("XdndPosition");
    xd.status=atom("XdndStatus");
    xd.drop=atom("XdndDrop");
    xd.finished=atom("XdndFinished");
    xd.copy=atom("XdndActionCopy");
    xd.move=atom("XdndActionMove");
    xd.link=atom("XdndActionLink");
    xd.actionlist=atom("XdndActionList");
    xd.types=atom("XdndTypeList");
    selection.drag=atom("XdndSelection");
}

/* B9: the declared actions <-> XDND atoms. The source positions
 * carry its preferred action; the target answers with what IT chose
 * from the source's list — a different action is never substituted
 * silently, and one outside the allowed set aborts the drag. */
static xcb_atom_t xd_action_atom(unsigned bits)
{
    if (bits & FDK_DND_MOVE) return xd.move;
    if (bits & FDK_DND_LINK) return xd.link;
    return xd.copy;
}

static unsigned xd_action_bits(xcb_atom_t a)
{
    if (a==xd.move) return FDK_DND_MOVE;
    if (a==xd.link) return FDK_DND_LINK;
    if (a==xd.copy) return FDK_DND_COPY;
    return 0;
}

static void xd_send(xcb_window_t dest,xcb_atom_t type,uint32_t a,uint32_t b,
                    uint32_t c,uint32_t d,uint32_t e)
{
    if (!dest) return;
    xcb_client_message_event_t msg={.response_type=XCB_CLIENT_MESSAGE,.format=32,
        .window=dest,.type=type,.data.data32={a,b,c,d,e}};
    xcb_send_event(server.c,0,dest,0,(const char *)&msg);
    xcb_flush(server.c);
}

int fdk__xcb_drag(fdk_window *win,const char *const *mimes,int n,
                  fdk_clipboard_provider provider,void *user,fdk_drag_end_cb end)
{
    if (!win || n<1 || n>16 || !provider) return -1;
    memset(xd.offered,0,sizeof xd.offered);
    for (int i=0;i<n;i++) xd.offered[i]=atom(mimes[i]);
    xd.source=xid(win);
    xd.active=true;
    xd.destination=0;
    xd.end=end;
    selection.provider=provider;
    selection.user=user;
    memcpy(selection.drag_types,xd.offered,sizeof xd.offered);
    if (n>3) set_property(xd.source,xd.types,XCB_ATOM_ATOM,32,n,xd.offered);
    xcb_set_selection_owner(server.c,xd.source,selection.drag,0);
    xcb_flush(server.c);
    return 0;
}

static void xd_move(int x,int y,uint32_t time)
{
    xcb_window_t parent=server.screen->root,target=0;
    for (int i=0;i<32;i++) {
        xcb_translate_coordinates_reply_t *r=xcb_translate_coordinates_reply(server.c,
            xcb_translate_coordinates(server.c,server.screen->root,parent,x,y),NULL);
        if (!r) break;
        parent=r->child;
        free(r);
        if (!parent) break;
        xcb_get_property_reply_t *p=property(parent,xd.aware);
        if (p && p->format==32 && p->value_len) target=parent;
        free(p);
        if (target) break;
    }
    if (xd.destination!=target) {
        xd_send(xd.destination,xd.leave,xd.source,0,0,0,0);
        xd.destination=target;
        xd_send(target,xd.enter,xd.source,(5u<<24)|(xd.offered[3]!=0),
                xd.offered[0],xd.offered[1],xd.offered[2]);
    }
    xd_send(target,xd.position,xd.source,0,((uint32_t)x<<16)|(uint16_t)y,
             time,xd_action_atom(fdk__dnd_preferred));
}

static char *xd_name(xcb_atom_t id)
{
    xcb_get_atom_name_reply_t *r=xcb_get_atom_name_reply(server.c,
        xcb_get_atom_name(server.c,id),NULL);
    char *s=r ? strndup(xcb_get_atom_name_name(r),r->name_len) : NULL;
    free(r);
    return s;
}

static void xd_receive(fdk_window *win,xcb_client_message_event_t *ev)
{
    uint32_t *v=ev->data.data32;
    if (ev->format!=32) return;
    if (ev->type==xd.finished && v[0]==xd.destination && xid(win)==xd.source) {
        fdk_drag_end_cb end=xd.end;
        xd.end=NULL;
        xd.destination=0;
        selection.provider=NULL;
        /* B9: the action the target performed (v5 carries it in the
         * third word); 0 when it refused. A target action outside the
         * declared set is reported as 0, not substituted */
        unsigned done=xd_action_bits(v[2]);
        fdk__dnd_set_last_action((v[1]&1) && (done & fdk__dnd_allowed)
                                     ? done : 0);
        if (end) end(win,!(v[1]&1));
    } else if (ev->type==xd.enter) {
        xd.peer=v[0];
        xd.chosen=0;
        xd.count=3;
        memcpy(xd.incoming,v+2,3*sizeof *v);
        if (v[1]&1) {
            xcb_get_property_reply_t *r=property(xd.peer,xd.types);
            if (r && r->format==32) {
                xd.count=r->value_len<16 ? r->value_len : 16;
                memcpy(xd.incoming,xcb_get_property_value(r),xd.count*sizeof *v);
            }
            free(r);
        }
    } else if (xd.peer && xd.peer==v[0]) {
        if (ev->type==xd.leave) xd.peer=0;
        if (ev->type==xd.position) {
            int x=0,y=0;
            x11_get_pos(win,&x,&y);
            xd.x=(int16_t)(v[2]>>16)-x;
            xd.y=(int16_t)v[2]-y;
            /* B9: the action the source offers with this position;
             * the answer echoes it when accepting — no substitution */
            xd.action=xd_action_bits(v[4]);
            if (xd.action && !(xd.action & fdk__dnd_allowed))
                xd.action=0; /* not on our list: refuse, don't swap */
            fdk_widget *hit=fdk__widget_at(win,xd.x,xd.y);
            xd.chosen=0;
            for (int i=0;hit && i<xd.count && !xd.chosen;i++) {
                if (!xd.incoming[i]) continue;
                char *name=xd_name(xd.incoming[i]);
                if (name && fdk__dnd_accepts(hit,name)) xd.chosen=xd.incoming[i];
                free(name);
            }
            xd_send(xd.peer,xd.status,xid(win),
                     xd.chosen && xd.action ? 3 : 2,0,0,
                     xd.chosen && xd.action ? xd_action_atom(xd.action) : 0);
        }
        if (ev->type==xd.drop) {
            xcb_window_t peer=xd.peer;
            xd.peer=0;
            size_t n=0;
            char *name=xd.chosen ? xd_name(xd.chosen) : NULL;
            unsigned char *data=name ? read_xcb(selection.drag,xd.chosen,&n,2000) : NULL;
            fdk_widget *hit=fdk__widget_at(win,xd.x,xd.y);
            bool ok=hit && data && n && fdk__dnd_accepts(hit,name);
            xd_send(peer,xd.finished,xid(win),ok,
                     ok ? xd_action_atom(xd.action) : 0,0,0);
            if (ok) {
                fdk__dnd_set_last_action(xd.action);
                fdk__dnd_deliver(hit,name,data,n,xd.x,xd.y);
            }
            free(data);
            free(name);
        }
    }
}
