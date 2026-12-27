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

/* B9: the freedesktop clipboard-manager handshake. If a manager
 * owns the CLIPBOARD_MANAGER selection, tell it to save our targets
 * (it then requests them through the ordinary selection machinery
 * and takes the CLIPBOARD ownership itself). */
static int offer_manager(int timeout_ms)
{
    xcb_atom_t mgr_atom = atom("CLIPBOARD_MANAGER");
    xcb_get_selection_owner_reply_t *owner_r =
        xcb_get_selection_owner_reply(server.c,
            xcb_get_selection_owner(server.c, mgr_atom), NULL);
    xcb_window_t mgr = owner_r ? owner_r->owner : XCB_NONE;
    free(owner_r);
    if (!mgr || mgr == server.clipboard)
        return -1; /* no manager running */
    xcb_client_message_event_t msg = {
        .response_type = XCB_CLIENT_MESSAGE, .format = 32,
        .window = server.clipboard, .type = mgr_atom,
        .data = { .data32 = { atom("SAVE_TARGETS"),
                             XCB_CURRENT_TIME } },
    };
    xcb_send_event(server.c, 0, mgr, XCB_EVENT_MASK_NO_EVENT,
                   (const char *)&msg);
    xcb_flush(server.c);
    /* the manager answers by taking the CLIPBOARD ownership: wait for
     * the SelectionClear (the B9 takeover event) */
    uint64_t deadline = fdk_time_ms() + (uint64_t)(timeout_ms < 0
                                                       ? 1000 : timeout_ms);
    while (fdk_time_ms() < deadline) {
        if (!selection.text && !selection.count)
            return 0; /* the clear arrived: it took the clipboard */
        pump_xcb(50);
    }
    return -1;
}

static void clear_selection(void)
{
    /* the dynamic state goes; the atoms (clip, primary, targets,
     * incr, property) STAY: they name the display's selections, not
     * this client's ownership — zeroing them would break every
     * clipboard call after a takeover (B9) */
    free(selection.bytes);
    free(selection.text);
    free(selection.selection);
    selection.bytes=NULL;
    selection.text=NULL;
    selection.selection=NULL;
    selection.size=0;
    selection.offset=0;
    selection.count=0;
    selection.answer=false;
    selection.accepted=false;
    selection.ready=false;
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

#include <stdlib.h>
static bool xds_serve_xcb(xcb_selection_request_event_t *r);
static void serve_xcb(xcb_selection_request_event_t *r)
{
    xcb_atom_t key=r->property ? r->property : r->target;
    xcb_selection_notify_event_t reply={.response_type=XCB_SELECTION_NOTIFY,
        .requestor=r->requestor,.time=r->time,.target=r->target,.selection=r->selection};
    if (r->selection==selection.drag && xds_serve_xcb(r))
        return;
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
        if (fdk__clip_cancel) return false; /* B9: aborted */
        if (now>=deadline || xcb_connection_has_error(server.c)) return false;
        /* bounded slices: a cancel from another thread must be seen
         * within one slice, not after the whole timeout */
        uint64_t left=deadline-now;
        pump_xcb((int)(left>200?200:left));
    }
    return true;
}

/* B9: what the current owner offers. One TARGETS round-trip, then a
 * name per atom; the standard text atoms keep their wire names. */
static int formats_xcb(char *buf,size_t cap,int ms)
{
    uint64_t deadline=fdk_time_ms()+(uint64_t)(ms<0?1000:ms);
    free(selection.bytes);
    selection.bytes=NULL; selection.size=0;
    selection.answer=false; selection.accepted=false;
    selection.ready=false;
    xcb_delete_property(server.c,server.clipboard,selection.property);
    xcb_convert_selection(server.c,server.clipboard,selection.clip,
                          selection.targets,selection.property,0);
    xcb_flush(server.c);
    if (!wait_xcb(&selection.answer,deadline) || !selection.accepted) {
        fdk__set_error("clipboard formats: the owner did not answer "
                       "the TARGETS request in time");
        return -1;
    }
    selection.ready=false;
    xcb_get_property_reply_t *r=xcb_get_property_reply(server.c,
        xcb_get_property(server.c,1,server.clipboard,selection.property,
                         XCB_ATOM_ANY,0,0x1000),NULL);
    if (!r || r->type!=XCB_ATOM_ATOM || r->format!=32) { free(r); return -1; }
    xcb_atom_t *atoms=xcb_get_property_value(r);
    size_t used=0; int n=0;
    int count=(int)(r->value_len);
    if (count>16) count=16;
    for (int i=0;i<count;i++) {
        char name[64];
        xcb_atom_t a=atoms[i];
        if (a==server.utf8) strcpy(name,"UTF8_STRING");
        else if (a==XCB_ATOM_PRIMARY) continue;
        else {
            xcb_get_atom_name_reply_t *ar=xcb_get_atom_name_reply(server.c,
                xcb_get_atom_name(server.c,a),NULL);
            if (!ar) continue;
            int len=xcb_get_atom_name_name_length(ar);
            if (len<0 || (size_t)len>=sizeof name) { free(ar); continue; }
            memcpy(name,xcb_get_atom_name_name(ar),(size_t)len);
            name[len]=0;
            free(ar);
        }
        size_t len=strlen(name)+1;
        if (used+len+1>cap) break;
        memcpy(buf+used,name,len);
        used+=len; n++;
    }
    free(r);
    buf[used]=0;
    return n;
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

static struct {
    xcb_window_t window;
    xcb_atom_t target;
    bool ready,incr,failed;
    unsigned sequence;
} async_read;

void fdk__xcb_async_reset(void)
{
    if (async_read.window && server.c) {
        if (async_read.sequence) xcb_discard_reply(server.c,async_read.sequence);
        if (selection.peer==async_read.window) {
            free(selection.bytes);
            selection.bytes=NULL;
            selection.peer=0;
        }
        xcb_destroy_window(server.c,async_read.window);
        xcb_flush(server.c);
    }
    memset(&async_read,0,sizeof async_read);
}

int fdk__xcb_async_step(bool start,const char *mime)
{
    if (!x11_ready()) return -1;
    if (start) {
        async_read.window=xcb_generate_id(server.c);
        async_read.target=atom(mime);
        uint32_t events=XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_create_window(server.c,0,async_read.window,server.screen->root,0,0,1,1,0,
                          XCB_WINDOW_CLASS_INPUT_ONLY,0,XCB_CW_EVENT_MASK,&events);
        xcb_convert_selection(server.c,async_read.window,selection.clip,
                              async_read.target,selection.property,0);
        xcb_flush(server.c);
        return 0;
    }
    if (!async_read.window || async_read.failed) return -1;
    if (async_read.ready && !async_read.sequence) {
        async_read.ready=false;
        async_read.sequence=xcb_get_property(server.c,1,async_read.window,
            selection.property,XCB_ATOM_ANY,0,0x1fffffff).sequence;
        xcb_flush(server.c);
    }
    void *reply=NULL;
    if (!async_read.sequence ||
        !xcb_poll_for_reply(server.c,async_read.sequence,&reply,NULL)) return 0;
    async_read.sequence=0;
    xcb_get_property_reply_t *r=reply;
    if (!r) return -1;
    int result=-1;
    if (!async_read.incr && r->type==selection.incr && r->format==32) {
        async_read.incr=true;
        result=0;
    } else if (!r->bytes_after && r->format==8 && r->type==async_read.target &&
               !fdk__clip_append(xcb_get_property_value(r),r->value_len))
        result=!async_read.incr || !r->value_len;
    free(r);
    return result;
}
