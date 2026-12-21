/* Selection ownership and INCR handshakes. Handling continues through
 * the ordinary pump while a synchronous read waits for a reply. */
static void pump_xcb(int ms);
static struct {
    xcb_atom_t drag, drag_types[16];
    fdk_clipboard_provider provider;
    void *user;
    xcb_atom_t clip, primary, targets, incr, property;
    char *text, *selection;
    xcb_atom_t formats[16];
    int count;
    bool answer, ready, accepted;
    xcb_window_t peer;
    xcb_atom_t key, target;
    unsigned char *bytes;
    size_t size, offset;
} selection;

static void init_selection(void)
{
    server.clipboard=xcb_generate_id(server.c);
    uint32_t events=XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_create_window(server.c,0,server.clipboard,server.screen->root,0,0,1,1,0,
                      XCB_WINDOW_CLASS_INPUT_ONLY,0,XCB_CW_EVENT_MASK,&events);
    selection.clip=atom("CLIPBOARD");
    selection.primary=XCB_ATOM_PRIMARY;
    selection.targets=atom("TARGETS");
    selection.incr=atom("INCR");
    selection.property=atom("FDK_SELECTION");
}

static void clear_selection(void)
{
    free(selection.bytes);
    free(selection.text);
    free(selection.selection);
    memset(&selection,0,sizeof selection);
}

static int own_selection(xcb_atom_t which)
{
    xcb_set_selection_owner(server.c,server.clipboard,which,XCB_CURRENT_TIME);
    xcb_flush(server.c);
    return 0;
}

static int set_text(const char *text,size_t n)
{
    char *copy=strndup(text,n);
    if (!copy) return -1;
    free(selection.text);
    selection.text=copy;
    selection.count=0;
    return own_selection(selection.clip);
}

static int set_primary(const char *text,size_t n)
{
    char *copy=strndup(text,n);
    if (!copy) return -1;
    free(selection.selection);
    selection.selection=copy;
    return own_selection(selection.primary);
}

static int set_formats(const char *const *mimes,int n)
{
    if (!mimes || n<1 || n>16) return -1;
    free(selection.text);
    selection.text=NULL;
    selection.count=n;
    for (int i=0;i<n;i++) selection.formats[i]=atom(mimes[i]);
    return own_selection(selection.clip);
}

static void serve_xcb(xcb_selection_request_event_t *r)
{
    xcb_atom_t key=r->property ? r->property : r->target;
    xcb_selection_notify_event_t reply={.response_type=XCB_SELECTION_NOTIFY,
        .requestor=r->requestor,.time=r->time,.target=r->target,.selection=r->selection};
    if (r->target==selection.targets) {
        xcb_atom_t targets[19]={selection.targets,server.utf8,XCB_ATOM_STRING};
        memcpy(targets+3,selection.formats,selection.count*sizeof *targets);
        set_property(r->requestor,key,XCB_ATOM_ATOM,32,3+selection.count,targets);
        reply.property=key;
    } else {
        unsigned char *data=NULL;
        size_t n=0;
        if (r->selection==selection.drag) {
            for (int i=0;selection.provider && i<16 && selection.drag_types[i];i++) {
                if (selection.drag_types[i]!=r->target) continue;
                xcb_get_atom_name_reply_t *name=xcb_get_atom_name_reply(server.c,
                    xcb_get_atom_name(server.c,r->target),NULL);
                if (name) {
                    char *s=strndup(xcb_get_atom_name_name(name),name->name_len);
                    if (s) n=selection.provider(s,selection.user,&data);
                    free(s); free(name);
                }
                break;
            }
        } else if (r->target==server.utf8 || r->target==XCB_ATOM_STRING) {
            const char *s=r->selection==selection.primary ? selection.selection : selection.text;
            if (s) { n=strlen(s); data=(unsigned char *)strdup(s); }
            else n=fdk__clipboard_provide("text/plain;charset=utf-8",&data);
        } else {
            xcb_get_atom_name_reply_t *name=xcb_get_atom_name_reply(server.c,
                xcb_get_atom_name(server.c,r->target),NULL);
            if (name) {
                char *s=strndup(xcb_get_atom_name_name(name),name->name_len);
                if (s && fdk__clipboard_mime_offered(s)) n=fdk__clipboard_provide(s,&data);
                free(s); free(name);
            }
        }
        if (data && n<=65536) {
            set_property(r->requestor,key,r->target,8,n,data);
            reply.property=key;
        } else if (data && n<=UINT32_MAX && !selection.bytes) {
            selection.bytes=data;
            data=NULL;
            selection.size=n;
            selection.offset=0;
            selection.peer=r->requestor;
            selection.key=key;
            selection.target=r->target;
            uint32_t mask=XCB_EVENT_MASK_PROPERTY_CHANGE, hint=n;
            xcb_change_window_attributes(server.c,r->requestor,XCB_CW_EVENT_MASK,&mask);
            set_property(r->requestor,key,selection.incr,32,1,&hint);
            reply.property=key;
        }
        free(data);
    }
    /* SendEvent reads 32 bytes, even for shorter event structures. */
    unsigned char packet[32]={0};
    memcpy(packet,&reply,sizeof reply);
    xcb_send_event(server.c,0,r->requestor,0,(char *)packet);
    xcb_flush(server.c);
}

static void selection_property(xcb_property_notify_event_t *p)
{
    if (p->window==server.clipboard && p->atom==selection.property &&
        p->state==XCB_PROPERTY_NEW_VALUE) selection.ready=true;
    if (selection.bytes && p->window==selection.peer && p->atom==selection.key &&
        p->state==XCB_PROPERTY_DELETE) {
        size_t n=selection.size-selection.offset;
        if (n>65536) n=65536;
        set_property(p->window,p->atom,selection.target,8,n,selection.bytes+selection.offset);
        selection.offset+=n;
        if (!n) {
            free(selection.bytes);
            selection.bytes=NULL;
            if (p->window!=server.clipboard) {
                uint32_t mask=0;
                xcb_change_window_attributes(server.c,p->window,XCB_CW_EVENT_MASK,&mask);
            }
        }
        xcb_flush(server.c);
    }
}

static bool wait_xcb(bool *flag,uint64_t deadline)
{
    while (!*flag) {
        uint64_t now=fdk_time_ms();
        if (now>=deadline || xcb_connection_has_error(server.c)) return false;
        pump_xcb((int)(deadline-now));
    }
    return true;
}

static unsigned char *read_xcb(xcb_atom_t which,xcb_atom_t target,size_t *len,int ms)
{
    *len=0;
    uint64_t deadline=fdk_time_ms()+(ms<0 ? 1000 : ms);
    selection.answer=false;
    xcb_convert_selection(server.c,server.clipboard,which,target,selection.property,0);
    if (!wait_xcb(&selection.answer,deadline) || !selection.accepted) return NULL;
    unsigned char *data=NULL;
    size_t used=0;
    bool incr=false;
    do {
        selection.ready=false;
        xcb_get_property_reply_t *r=xcb_get_property_reply(server.c,
            xcb_get_property(server.c,1,server.clipboard,selection.property,XCB_ATOM_ANY,
                             0,0x1fffffff),NULL);
        if (!r || r->bytes_after) { free(r); break; }
        if (!incr && r->type==selection.incr && r->format==32) incr=true;
        else {
            size_t n=r->value_len;
            if (r->type!=target || r->format!=8 || n>SIZE_MAX-used-1) { free(r); break; }
            unsigned char *next=realloc(data,used+n+1);
            if (!next) { free(r); break; }
            data=next;
            memcpy(data+used,xcb_get_property_value(r),n);
            used+=n;
            if (!incr || !n) {
                free(r);
                data[used]=0;
                *len=used;
                return data;
            }
        }
        free(r);
    } while (wait_xcb(&selection.ready,deadline));
    free(data);
    return NULL;
}

static unsigned char *get_format(const char *mime,size_t *len,int ms)
{
    return read_xcb(selection.clip,atom(mime),len,ms);
}

static int read_text(xcb_atom_t which,char *out,size_t cap,int ms)
{
    size_t n=0;
    unsigned char *data=read_xcb(which,server.utf8,&n,ms);
    if (!data || !cap) { free(data); return 0; }
    if (n>=cap) n=cap-1;
    if (n>INT32_MAX) n=INT32_MAX;
    memcpy(out,data,n);
    out[n]=0;
    free(data);
    return (int)n;
}
static int get_text(char *out,size_t cap,int ms) { return read_text(selection.clip,out,cap,ms); }
static int get_primary(char *out,size_t cap,int ms) { return read_text(selection.primary,out,cap,ms); }
