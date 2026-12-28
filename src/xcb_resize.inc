/* _NET_WM_SYNC_REQUEST lets the WM pace interactive resizes against
 * completed frames. Use the same raw XCB extension transport as XKB.
 * SYNC counters store the high word first. WM_PROTOCOLS sends low first. */
static xcb_extension_t sync_ext={"SYNC",0};
enum { SYNC_INIT=0, SYNC_CREATE=2, SYNC_SET=3, SYNC_DESTROY=6 };

static unsigned sync_request(uint8_t opcode,void *data,size_t bytes)
{
    xcb_protocol_request_t request={1,&sync_ext,opcode,opcode!=SYNC_INIT};
    struct iovec vec[3]={{0},{0},{data,bytes}};
    return xcb_send_request(server.c,opcode==SYNC_INIT ? XCB_REQUEST_CHECKED : 0,
                            vec+2,&request);
}

static void sync_init(void)
{
    const xcb_query_extension_reply_t *ext=xcb_get_extension_data(server.c,&sync_ext);
    if (!ext || !ext->present) return;
    uint8_t version[8]={0,0,0,0,3,0,0,0};
    unsigned seq=sync_request(SYNC_INIT,version,sizeof version);
    uint8_t *reply=xcb_wait_for_reply(server.c,seq,NULL);
    if (reply && reply[8]>=3) {
        server.sync=atom("_NET_WM_SYNC_REQUEST");
        server.counter=atom("_NET_WM_SYNC_REQUEST_COUNTER");
    }
    free(reply);
}

static void sync_create(native *st)
{
    st->sync_id=xcb_generate_id(server.c);
    st->sync_pending=false;
    st->sync_ready=false;
    uint32_t req[]={0,st->sync_id,0,0};
    sync_request(SYNC_CREATE,req,sizeof req);
    set_property(st->id,server.counter,XCB_ATOM_CARDINAL,32,1,&st->sync_id);
}

static void sync_presented(native *st)
{
    if (!st->sync_ready) return;
    uint32_t req[]={0,st->sync_id,st->sync_hi,st->sync_lo};
    sync_request(SYNC_SET,req,sizeof req);
    st->sync_ready=false;
    xcb_flush(server.c);
}

static void sync_destroy(native *st)
{
    if (!st->sync_id) return;
    uint32_t req[]={0,st->sync_id};
    sync_request(SYNC_DESTROY,req,sizeof req);
}
