/* XDND v5 copy operations and X11 XDS (XdndDirectSave0) file promises.
   Coordinates in XdndPosition are packed root coordinates. Drag data
   travels on XdndSelection independently of CLIPBOARD. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

static struct {
    xcb_atom_t aware, enter, leave, position, status, drop, finished;
    xcb_atom_t copy, move, link, actionlist, types;
    xcb_atom_t directsave, directsave_action, textplain, octet;
    xcb_window_t source, destination, peer;
    xcb_atom_t offered[16], incoming[16], chosen;
    unsigned action; /* B9: the negotiated DnD action */
    int count, x, y;
    bool active;
    bool xds;        /* source drag carrying XdndDirectSave0 */
    char xds_result; /* S/F/E reply sent to the target */
    xcb_atom_t payload_mime; /* source mime rendered for XDS */
    bool xds_drop;   /* target accepted XdndDirectSave0 */
    fdk_drag_end_cb end;
} xd;

static char *xd_name(xcb_atom_t id);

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
    xd.directsave=atom("XdndDirectSave0");
    xd.directsave_action=atom("XdndActionDirectSave");
    xd.textplain=atom("text/plain");
    xd.octet=atom("application/octet-stream");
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

/* ------------------------------------------------------------- XDS --- */

static bool xds_dir_ok(const char *dir)
{
    struct stat st;
    if (!dir || !*dir || stat(dir,&st)!=0 || !S_ISDIR(st.st_mode))
        return false;
    return access(dir,W_OK|X_OK)==0;
}

static bool xds_uri_safe(unsigned char c)
{
    return (c>='A'&&c<='Z') || (c>='a'&&c<='z') || (c>='0'&&c<='9')
        || c=='-' || c=='.' || c=='_' || c=='~' || c=='/';
}

/* file:// + percent-encoded absolute path (the path separators stay
 * literal, every other byte outside the unreserved set is %XX) */
static bool xds_encode_uri(const char *path,char **out)
{
    static const char hex[]="0123456789ABCDEF";
    size_t n=strlen(path);
    char *buf=malloc(7+n*3+1);
    if (!buf) return false;
    memcpy(buf,"file://",7);
    size_t j=7;
    for (size_t i=0;i<n;i++) {
        unsigned char c=(unsigned char)path[i];
        if (xds_uri_safe(c)) buf[j++]=(char)c;
        else {
            buf[j++]='%';
            buf[j++]=hex[c>>4];
            buf[j++]=hex[c&15];
        }
    }
    buf[j]=0;
    *out=buf;
    return true;
}

static int xds_hex(char c)
{
    if (c>='0'&&c<='9') return c-'0';
    if (c>='a'&&c<='f') return c-'a'+10;
    if (c>='A'&&c<='F') return c-'A'+10;
    return -1;
}

static bool xds_path_has_dot_component(const char *p)
{
    while (*p) {
        while (*p=='/') p++;
        const char *start=p;
        while (*p && *p!='/') p++;
        size_t n=(size_t)(p-start);
        if ((n==1 && start[0]=='.')
            || (n==2 && start[0]=='.' && start[1]=='.'))
            return true;
    }
    return false;
}

/* Decode a local file:// URI strictly: no remote host, no embedded NUL
 * and no percent-encoded path separator or dot component. */
static bool xds_decode_uri(const char *uri,char **out)
{
    if (!uri || strncmp(uri,"file://",7)!=0) return false;
    const char *p=uri+7;
    const char *path;
    if (*p=='/') path=p;
    else {
        const char *slash=strchr(p,'/');
        if (!slash || (size_t)(slash-p)!=9 || strncmp(p,"localhost",9)!=0)
            return false;
        path=slash;
    }
    if (*path!='/') return false;
    char *buf=malloc(strlen(path)+1);
    if (!buf) return false;
    size_t j=0;
    for (size_t i=0;path[i];i++) {
        unsigned char c=(unsigned char)path[i];
        if (c=='%') {
            int hi=xds_hex(path[i+1]);
            int lo=hi<0 ? -1 : xds_hex(path[i+2]);
            if (hi<0 || lo<0) { free(buf); return false; }
            unsigned char v=(unsigned char)((hi<<4)|lo);
            if (v==0 || v=='/' || v=='\\') { free(buf); return false; }
            buf[j++]=(char)v;
            i+=2;
        } else {
            if (c==0 || c=='\\') { free(buf); return false; }
            buf[j++]=(char)c;
        }
    }
    buf[j]=0;
    if (buf[0]!='/' || xds_path_has_dot_component(buf)) {
        free(buf);
        return false;
    }
    *out=buf;
    return true;
}

/* Write atomically: a temp file in the destination's own directory is
 * renamed over the destination only after every byte landed. A failed
 * save removes the temp file and leaves an existing destination
 * untouched (rename never truncates its target first). */
static bool xds_atomic_write(const char *path,const unsigned char *data,
                             size_t n)
{
    if (!path || path[0]!='/' || !data || !n) return false;
    const char *slash=strrchr(path,'/');
    if (!slash) return false;
    static const char suffix[]="/.fdk-xds-XXXXXX";
    size_t dirlen=slash==path ? 1 : (size_t)(slash-path);
    char *tmp=malloc(dirlen+sizeof suffix);
    if (!tmp) return false;
    memcpy(tmp,path,dirlen);
    memcpy(tmp+dirlen,suffix,sizeof suffix);
    int fd=mkstemp(tmp);
    if (fd<0) { free(tmp); return false; }
    bool ok=true;
    size_t off=0;
    while (off<n) {
        ssize_t w=write(fd,data+off,n-off);
        if (w<0) {
            if (errno==EINTR) continue;
            ok=false;
            break;
        }
        if (w==0) { ok=false; break; }
        off+=(size_t)w;
    }
    /* Retain mkstemp’s private permissions, including for replacements. */
    if (ok) {
        if (close(fd)!=0) ok=false;
    } else {
        close(fd);
    }
    if (ok && rename(tmp,path)!=0) ok=false;
    if (!ok) unlink(tmp);
    free(tmp);
    return ok;
}

static bool xds_is_text_type(xcb_atom_t type)
{
    if (type==xd.textplain) return true;
    char *name=xd_name(type);
    bool ok=name && strncmp(name,"text/plain;",11)==0;
    free(name);
    return ok;
}

static bool xds_property_nonempty(xcb_window_t win)
{
    xcb_get_property_reply_t *r=xcb_get_property_reply(server.c,
        xcb_get_property(server.c,0,win,xd.directsave,XCB_ATOM_ANY,0,1024),
        NULL);
    bool ok=r && r->format==8 && r->value_len>0;
    free(r);
    return ok;
}

#include "xcb_preview.inc"

/* End of a drag (cancelled, finished or replaced): remove the XDS
 * property from the source window and release XdndSelection. The
 * selection owner must go away with the drag; a provider is not
 * cleared here because the caller owns the callback order. */
static void xd_source_cleanup(void)
{
    preview_close();
    if (server.c) {
        if (xd.source && xd.directsave && xd.xds)
            xcb_delete_property(server.c,xd.source,xd.directsave);
        if (selection.drag)
            xcb_set_selection_owner(server.c,XCB_NONE,selection.drag,
                                    XCB_CURRENT_TIME);
        xcb_flush(server.c);
    }
    xd.xds=false;
    xd.xds_result=0;
    xd.payload_mime=0;
    xd.xds_drop=false;
    xd.source=0;
}

/* Source half of XDS: on a SelectionRequest for XdndDirectSave0, read
 * the destination URI the target wrote back into our property, render
 * the payload, save it atomically and answer the requestor property
 * with STRING/8 one byte S (success), F (write failure) or E (refusal). */
static bool xds_serve_xcb(xcb_selection_request_event_t *r)
{
    if (!xd.directsave || r->selection!=selection.drag
        || r->target!=xd.directsave)
        return false;
    xcb_atom_t key=r->property ? r->property : r->target;
    char result='E';
    if (xd.xds && !xd.xds_result) {
        unsigned char *pdata=NULL;
        size_t plen=0;
        char *uri=NULL,*path=NULL;
        xcb_get_property_reply_t *pr=xcb_get_property_reply(server.c,
            xcb_get_property(server.c,0,xd.source,xd.directsave,
                             XCB_ATOM_ANY,0,1024),NULL);
        if (pr && pr->format==8 && pr->bytes_after==0) {
            plen=pr->value_len;
            if (plen>0 && plen<=4096) {
                pdata=xcb_get_property_value(pr);
                size_t len=plen;
                if (pdata[len-1]==0) len--;
                bool clean=len>0;
                for (size_t i=0;i<len;i++)
                    if (pdata[i]==0) clean=false;
                if (clean) {
                    uri=malloc(len+1);
                    if (uri) {
                        memcpy(uri,pdata,len);
                        uri[len]=0;
                    }
                }
            }
        }
        free(pr);
        if (uri && xds_decode_uri(uri,&path)) {
            unsigned char *data=NULL;
            size_t n=0;
            char *mime=xd.payload_mime ? xd_name(xd.payload_mime) : NULL;
            if (mime && selection.provider)
                n=selection.provider(mime,selection.user,&data);
            free(mime);
            if (data && n>0)
                result=xds_atomic_write(path,data,n) ? 'S' : 'F';
            else
                result='E';
            free(data);
        }
        free(uri);
        free(path);
        xd.xds_result=result;
    } else if (xd.xds && xd.xds_result) {
        result=xd.xds_result;
    }
    set_property(r->requestor,key,XCB_ATOM_STRING,8,1,&result);
    xcb_selection_notify_event_t reply={.response_type=XCB_SELECTION_NOTIFY,
        .requestor=r->requestor,.time=r->time,.target=r->target,
        .selection=r->selection,.property=key};
    unsigned char packet[32]={0};
    memcpy(packet,&reply,sizeof reply);
    xcb_send_event(server.c,0,r->requestor,0,(char *)packet);
    xcb_flush(server.c);
    return true;
}

/* Read and validate the suggested basename from the source window's
 * XdndDirectSave0 property. Returns a newly allocated single safe
 * component, or NULL when the property is missing, malformed, not
 * text/plain (optionally with charset) or unsafe. */
static char *xds_read_source_name(xcb_window_t peer)
{
    xcb_get_property_reply_t *pr=xcb_get_property_reply(server.c,
        xcb_get_property(server.c,0,peer,xd.directsave,XCB_ATOM_ANY,
                         0,1024),NULL);
    char *name=NULL;
    if (pr && pr->format==8 && xds_is_text_type(pr->type)
        && pr->bytes_after==0 && pr->value_len>0
        && pr->value_len<=255) {
        const char *val=xcb_get_property_value(pr);
        size_t len=pr->value_len;
        if (fdk__dnd_xds_name_ok(val,len)) {
            name=malloc(len+1);
            if (name) {
                memcpy(name,val,len);
                name[len]=0;
            }
        }
    }
    free(pr);
    return name;
}

/* Target half of XDS: validate the source basename, write the resolved
 * file:// URI back to the source property, request XdndDirectSave0 on
 * XdndSelection and handle the one-byte S/F/E reply. */
static void xds_direct_save_drop(fdk_window *win,xcb_window_t peer)
{
    bool ok=false;
    char *path=NULL,*uri=NULL;
    const char *dir=fdk__dnd_save_dir_path();
    char resolved[PATH_MAX];
    bool dir_ok=dir && xds_dir_ok(dir) && realpath(dir,resolved)
                && strcmp(resolved,dir)==0;
    if (dir_ok) {
        char *name=xds_read_source_name(peer);
        if (name) {
            size_t dlen=strlen(dir);
            bool root=dlen==1 && dir[0]=='/';
            size_t plen=dlen+(root?0:1)+strlen(name)+1;
            path=malloc(plen);
            if (path)
                snprintf(path,plen,"%s%s%s",dir,root ? "" : "/",name);
            free(name);
        }
        if (path && xds_encode_uri(path,&uri)) {
            set_property(peer,xd.directsave,xd.textplain,8,strlen(uri),uri);
            xcb_flush(server.c);
            selection.answer=false;
            selection.accepted=false;
            xcb_delete_property(server.c,server.clipboard,selection.property);
            xcb_convert_selection(server.c,server.clipboard,selection.drag,
                                  xd.directsave,selection.property,
                                  XCB_CURRENT_TIME);
            xcb_flush(server.c);
            char result=0;
            if (wait_xcb(&selection.answer,fdk_time_ms()+2000)
                && selection.accepted) {
                xcb_get_property_reply_t *rp=xcb_get_property_reply(server.c,
                    xcb_get_property(server.c,0,server.clipboard,
                                     selection.property,XCB_ATOM_ANY,0,8),
                    NULL);
                if (rp && rp->format==8 && rp->type==XCB_ATOM_STRING
                    && rp->value_len==1 && rp->bytes_after==0) {
                    const unsigned char *rv=xcb_get_property_value(rp);
                    result=(char)rv[0];
                }
                free(rp);
            }
            xcb_delete_property(server.c,server.clipboard,selection.property);
            xcb_flush(server.c);
            if (result=='S') {
                ok=true;
            } else if (result=='F') {
                bool offered=false;
                for (int i=0;i<xd.count;i++)
                    if (xd.incoming[i]==xd.octet) offered=true;
                if (offered) {
                    size_t fn=0;
                    unsigned char *fdata=read_xcb(selection.drag,xd.octet,
                                                  &fn,2000);
                    if (fdata && fn>0 && xds_atomic_write(path,fdata,fn))
                        ok=true;
                    free(fdata);
                }
                if (!ok) {
                    set_property(peer,xd.directsave,xd.textplain,8,0,"");
                    xcb_flush(server.c);
                }
            } else if (result!='E') {
                set_property(peer,xd.directsave,xd.textplain,8,0,"");
                xcb_flush(server.c);
            }
        }
    }
    xd_send(peer,xd.finished,xid(win),ok ? 1u : 0u,ok ? xd.copy : 0u,
            0,0);
    fdk__dnd_set_last_action(ok ? FDK_DND_COPY : 0);
    free(uri);
    free(path);
}

int fdk__xcb_drag(fdk_window *win,const char *const *mimes,int n,
                  fdk_clipboard_provider provider,void *user,fdk_drag_end_cb end)
{
    if (!win || n<1 || n>16 || !provider) return -1;
    const char *filename=fdk__dnd_filename();
    if (filename && n>=16) {
        fdk__set_error("dnd: too many mime types for an XDS drag");
        return -1;
    }
    xd_source_cleanup();
    memset(xd.offered,0,sizeof xd.offered);
    for (int i=0;i<n;i++) xd.offered[i]=atom(mimes[i]);
    int count=n;
    xd.payload_mime=0;
    for (int i=0;i<n;i++) {
        if (mimes[i] && strcmp(mimes[i],"XdndDirectSave0")!=0) {
            xd.payload_mime=xd.offered[i];
            break;
        }
    }
    xd.xds=false;
    xd.xds_result=0;
    xd.xds_drop=false;
    if (filename) {
        xd.offered[count++]=xd.directsave;
        xd.xds=true;
    }
    xd.source=xid(win);
    xd.active=true;
    preview_open();
    xd.destination=0;
    xd.end=end;
    selection.provider=provider;
    selection.user=user;
    memcpy(selection.drag_types,xd.offered,sizeof xd.offered);
    if (count>3) set_property(xd.source,xd.types,XCB_ATOM_ATOM,32,count,xd.offered);
    if (filename)
        set_property(xd.source,xd.directsave,xd.textplain,8,
                     strlen(filename),filename);
    if (filename) fdk_drag_set_filename(NULL);
    xcb_set_selection_owner(server.c,xd.source,selection.drag,0);
    xcb_flush(server.c);
    return 0;
}

static void xd_move(int x,int y,uint32_t time)
{
    preview_move(x,y);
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
    xcb_atom_t act=xd.xds ? xd.directsave_action
                          : xd_action_atom(fdk__dnd_preferred);
    xd_send(target,xd.position,xd.source,0,((uint32_t)x<<16)|(uint16_t)y,
             time,act);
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
        bool was_xds=xd.xds;
        char xres=xd.xds_result;
        bool prop_ok=true;
        if (was_xds) {
            if (xres=='S' || xres=='F')
                prop_ok=xds_property_nonempty(xd.source);
            else
                prop_ok=false;
        }
        fdk_drag_end_cb end=xd.end;
        xd.end=NULL;
        xd.destination=0;
        selection.provider=NULL;
        xd_source_cleanup();
        /* B9: the action the target performed (v5 carries it in the
         * third word); 0 when it refused. A target action outside the
         * declared set is reported as 0, not substituted */
        bool accepted=(v[1]&1)!=0;
        unsigned done=xd_action_bits(v[2]);
        if (was_xds) {
            bool ok=accepted && prop_ok;
            fdk__dnd_set_last_action(ok ? FDK_DND_COPY : 0);
            if (end) end(win,!ok);
        } else {
            fdk__dnd_set_last_action((accepted && (done & fdk__dnd_allowed))
                                         ? done : 0);
            if (end) end(win,!accepted);
        }
    } else if (ev->type==xd.enter) {
        xd.peer=v[0];
        xd.chosen=0;
        xd.xds_drop=false;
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
        if (ev->type==xd.leave) {
            xd.peer=0;
            xd.xds_drop=false;
        }
        if (ev->type==xd.position) {
            int x=0,y=0;
            x11_get_pos(win,&x,&y);
            xd.x=(int16_t)(v[2]>>16)-x;
            xd.y=(int16_t)v[2]-y;
            bool direct_action=(v[4]==xd.directsave_action);
            bool xds_offer=false;
            for (int i=0;i<xd.count;i++)
                if (xd.incoming[i]==xd.directsave) xds_offer=true;
            const char *save_dir=fdk__dnd_save_dir_path();
            xd.chosen=0;
            xd.xds_drop=false;
            if (direct_action) {
                /* XDS is its own negotiation: never silently fall back
                 * to a normal copy when the target has no save dir,
                 * and refuse an unsafe/missing suggested name up front */
                xd.action=0;
                if (xds_offer && save_dir && xds_dir_ok(save_dir)) {
                    char *name=xds_read_source_name(xd.peer);
                    if (name) {
                        xd.chosen=xd.directsave;
                        xd.action=FDK_DND_COPY; /* targets report a copy */
                        xd.xds_drop=true;
                    }
                    free(name);
                }
            } else {
                /* B9: the action the source offers with this position;
                 * the answer echoes it when accepting — no substitution */
                xd.action=xd_action_bits(v[4]);
                if (xd.action && !(xd.action & fdk__dnd_allowed))
                    xd.action=0; /* not on our list: refuse, don't swap */
                fdk_widget *hit=fdk__widget_at(win,xd.x,xd.y);
                for (int i=0;hit && i<xd.count && !xd.chosen;i++) {
                    if (!xd.incoming[i] || xd.incoming[i]==xd.directsave)
                        continue;
                    char *name=xd_name(xd.incoming[i]);
                    if (name && fdk__dnd_accepts(hit,name))
                        xd.chosen=xd.incoming[i];
                    free(name);
                }
            }
            xcb_atom_t status_action=xd.chosen
                ? (xd.xds_drop ? xd.copy : xd_action_atom(xd.action)) : 0;
            xd_send(xd.peer,xd.status,xid(win),
                     xd.chosen && xd.action ? 3 : 2,0,0,status_action);
        }
        if (ev->type==xd.drop) {
            xcb_window_t peer=xd.peer;
            xd.peer=0;
            if (xd.xds_drop && xd.chosen==xd.directsave) {
                xd.xds_drop=false;
                xd.chosen=0;
                xds_direct_save_drop(win,peer);
                return;
            }
            xd.xds_drop=false;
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
