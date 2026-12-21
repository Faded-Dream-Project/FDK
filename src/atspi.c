/* Opt-in AT-SPI Accessible tree on the desktop accessibility bus. */
#include "widget_internal.h"
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include "dbus.h"
#include "fdk/fdk_unicode.h"
#define ACTION "org.a11y.atspi.Action"
#define TEXT_IFACE "org.a11y.atspi.Text"
#include <fcntl.h>
#define ROOT "/org/a11y/atspi/accessible/root"
#define PREFIX "/org/a11y/atspi/accessible/"
#define REG "org.a11y.atspi.Registry"
#define ACCESS "org.a11y.atspi.Accessible"

static struct {
    fdk_window *win;
    char name[128];
    int fd;
    unsigned serial, next;
    size_t used;
    unsigned char frame[16+DBUS_FIELDS_MAX+DBUS_BODY_MAX];
} bridge = { .fd=-1 };

void fdk__atspi_close(fdk_window *win)
{
    if (!win || win != bridge.win) return;
    close(bridge.fd);
    bridge.fd = -1;
    bridge.win = NULL;
    bridge.used = 0;
}

static bool reference(wbuf *b, fdk_widget *w)
{
    char path[80] = ROOT;
    if (w) {
        if (!w->accessible_id) w->accessible_id = ++bridge.next;
        snprintf(path,sizeof path,PREFIX "%u",w->accessible_id);
    }
    return wb_align(b,8) && wb_string(b,bridge.name) && wb_string(b,path);
}

const char *fdk_atspi_export(fdk_window *win, const char *address)
{
    if (!win || !win->widgets || bridge.win || !address) return NULL;
    int fd = bus_connect_address(address);
    if (fd < 0) return NULL;
    bridge.serial = 2;
    wbuf body={0}, msg={0};
    bool ok = fcntl(fd,F_SETFD,FD_CLOEXEC)==0 &&
        bus_hello(fd,bridge.name,sizeof bridge.name)==BUS_OK &&
        reference(&body,NULL) &&
        dbus_call(&msg,2,REG,ROOT,"org.a11y.atspi.Socket","Embed","(so)",body.p,body.n)
        && write_all_fd(fd,msg.p,msg.n);
    free(body.p);
    free(msg.p);
    if (!ok) { close(fd); return NULL; }
    bridge.fd=fd;
    bridge.win=win;
    return bridge.name;
}

static fdk_widget *find_node(fdk_widget *w, unsigned id)
{
    if (!w || !w->visible) return NULL;
    if (w->accessible_id == id) return w;
    for (int i=0;i<w->n_children;i++) {
        fdk_widget *child=find_node(w->children[i],id);
        if (child) return child;
    }
    return NULL;
}

static unsigned role(fdk_widget *w)
{
    if (!w) return 75;
    if (!w->parent) return 23;
    switch (w->type) {
    case FDK_W_BUTTON: return 43;
    case FDK_W_RADIO: return 44;
    case FDK_W_CHECKBOX: return 7;
    case FDK_W_LABEL: return 29;
    case FDK_W_ENTRY: return w->password ? 40 : 79;
    case FDK_W_TEXTEDIT: case FDK_W_TEXTVIEW: return 61;
    case FDK_W_TREE: return 65;
    case FDK_W_LIST: return 31;
    case FDK_W_TABLE: return 55;
    case FDK_W_SLIDER: return 51;
    default: return 39;
    }
}

static const char *property(const dbus_hdr *m,const char **iface)
{
    size_t pos=m->total-m->body_len;
    const char *s=NULL;
    for (int i=0;i<2;i++) {
        pos=(pos+3)&~(size_t)3;
        if (pos+4>m->total) return NULL;
        unsigned n=rd_u32(m,pos);
        pos+=4;
        if (n>=m->total-pos || m->p[pos+n] || memchr(m->p+pos,0,n)) return NULL;
        s=(const char *)m->p+pos;
        if (!i) *iface=s;
        pos+=n+1;
    }
    return s;
}

static bool actionable(const fdk_widget *w)
{
    return w && (w->type==FDK_W_BUTTON || w->type==FDK_W_CHECKBOX ||
                 w->type==FDK_W_RADIO || w->type==FDK_W_SWITCH);
}

static bool enabled(const fdk_widget *w)
{
    for (;w;w=w->parent) if (!w->enabled || !w->visible) return false;
    return true;
}

/* Defer application callbacks until this message has been answered. An
   action can remove the object, destroy the window or start a modal loop. */
static void activate(void *id)
{
    if (!bridge.win) return;
    widget_win *ws=fdk__w_wstate(bridge.win);
    fdk_widget *w=ws ? find_node(ws->root,(unsigned)(uintptr_t)id) : NULL;
    if (!actionable(w) || !enabled(w)) return;
    fdk_widget_focus(w);
    if (w->type==FDK_W_BUTTON) {
        if (w->handlers.on_click) w->handlers.on_click(w,w->user);
    } else fdk_widget_set_checked(w,w->type==FDK_W_RADIO || !w->checked);
}

static bool action_reply(const dbus_hdr *m,wbuf *b,const char **type,fdk_widget *w,
                         const char *method,const char *sig)
{
    const char *name=w->type==FDK_W_BUTTON ? "click" : "toggle";
    if (!strcmp(method,"GetActions")) {
        *type="a(sss)";
        if (!wb_u32(b,0) || !wb_align(b,8) || !wb_string(b,name) ||
            !wb_string(b,"") || !wb_string(b,"")) return false;
        uint32_t length=(uint32_t)b->n-8;
        memcpy(b->p,&length,4);
        return true;
    }
    if (strcmp(sig,"i") || m->body_len!=4) return false;
    bool valid=rd_u32(m,m->total-4)==0;
    if (!strcmp(method,"DoAction")) {
        *type="b";
        return wb_u32(b,valid && enabled(w) &&
                      fdk_post(activate,(void *)(uintptr_t)w->accessible_id));
    }
    *type="s";
    if (!strcmp(method,"GetName") || !strcmp(method,"GetLocalizedName"))
        return wb_string(b,valid ? name : "");
    if (!strcmp(method,"GetDescription") || !strcmp(method,"GetKeyBinding"))
        return wb_string(b,"");
    return false;
}

static const char *readable(fdk_widget *w)
{
    if (!w || w->password) return NULL;
    if (w->type==FDK_W_TEXTEDIT) return fdk_widget_textedit_text(w);
    if (w->type==FDK_W_ENTRY || w->type==FDK_W_TEXTVIEW || w->type==FDK_W_LABEL)
        return w->text;
    return NULL;
}

static unsigned characters(const char *text,size_t bytes)
{
    size_t i=0;
    unsigned count=0;
    while (i<bytes && text[i]) { fdk_utf8_next(text,&i); count++; }
    return count;
}

static bool text_reply(const dbus_hdr *m,wbuf *b,const char **type,const char *text,
                       const char *method,const char *sig)
{
    if (strcmp(method,"GetText") || strcmp(sig,"ii") || m->body_len!=8) return false;
    int32_t first=(int32_t)rd_u32(m,m->total-8),last=(int32_t)rd_u32(m,m->total-4);
    if (first<0 || (last!=-1 && last<first)) return false;
    size_t i=0;
    for (int j=0;j<first && text[i];j++) fdk_utf8_next(text,&i);
    size_t start=i;
    for (size_t j=(size_t)first;text[i] && (last==-1 || j<(size_t)last);j++)
        fdk_utf8_next(text,&i);
    size_t n=i-start;
    *type="s";
    return n<DBUS_BODY_MAX-4 && wb_u32(b,n) && wb_put(b,text+start,n) && wb_put(b,"",1);
}

static bool answer(const dbus_hdr *m, wbuf *b, const char **type, const char **fields,
                   const char *sig)
{
    widget_win *ws=fdk__w_wstate(bridge.win);
    if (!ws || !ws->root || !fields[1] || !fields[2] || !fields[3]) return false;
    fdk_widget *w=NULL;
    if (strcmp(fields[1],ROOT)) {
        if (strncmp(fields[1],PREFIX,strlen(PREFIX))) return false;
        char *end;
        unsigned long id=strtoul(fields[1]+strlen(PREFIX),&end,10);
        if (!id || id>UINT32_MAX || *end || !(w=find_node(ws->root,(unsigned)id))) return false;
    }
    const char *method=fields[3];
    int n=w ? w->n_children : 1, visible=0;
    fdk_widget **children=w ? w->children : &ws->root;
    for (int i=0;i<n;i++) visible+=children[i]->visible;
    if (!strcmp(fields[2],"org.freedesktop.DBus.Properties") &&
        !strcmp(method,"Get") && !strcmp(sig,"ss")) {
        const char *iface=NULL;
        const char *key=property(m,&iface);
        if (!key) return false;
        *type="v";
        if (actionable(w) && !strcmp(iface,ACTION) && !strcmp(key,"NActions"))
            return wb_signature(b,"i") && wb_align(b,4) && wb_u32(b,1);
        if (!strcmp(iface,TEXT_IFACE) && readable(w)) {
            if (!strcmp(key,"CharacterCount") || !strcmp(key,"CaretOffset")) {
                size_t limit=!strcmp(key,"CharacterCount") ? SIZE_MAX : (size_t)w->caret;
                return wb_signature(b,"i") && wb_align(b,4) && wb_u32(b,characters(readable(w),limit));
            }
        }
        if (strcmp(iface,ACCESS)) return false;
        if (!strcmp(key,"Name")) {
            const char *name=w && w->parent ? w->text : bridge.win->title;
            fdk_a11y_node node={0};
            if (w && w->custom.describe) {
                w->custom.describe(w,&node,w->custom_user);
                node.name[sizeof node.name-1]=0;
                name=node.name;
            }
            if (w && w->password) name="";
            return wb_signature(b,"s") && wb_string(b,name ? name : "");
        }
        if (!strcmp(key,"ChildCount"))
            return wb_signature(b,"i") && wb_align(b,4) && wb_u32(b,visible);
        if (!strcmp(key,"Parent")) {
            if (!wb_signature(b,"(so)")) return false;
            if (w) return reference(b,w->parent);
            return wb_align(b,8) && wb_string(b,REG) && wb_string(b,ROOT);
        }
        if (!strcmp(key,"Description") || !strcmp(key,"AccessibleId"))
            return wb_signature(b,"s") && wb_string(b,"");
        return false;
    }
    if (!strcmp(fields[2],ACTION) && actionable(w))
        return action_reply(m,b,type,w,method,sig);
    if (!strcmp(fields[2],TEXT_IFACE) && readable(w))
        return text_reply(m,b,type,readable(w),method,sig);
    if (strcmp(fields[2],ACCESS)) return false;
    if (!strcmp(method,"GetRole")) {
        *type="u";
        return wb_u32(b,role(w));
    }
    if (!strcmp(method,"GetApplication")) {
        *type="(so)";
        return reference(b,NULL);
    }
    if (!strcmp(method,"GetState")) {
        *type="au";
        unsigned state=(1u<<30)|(1u<<25);
        if (!w || w->enabled) state|=(1u<<8)|(1u<<24);
        if (w && w->checked) state|=1u<<4;
        if (w && ws->focus==w) state|=(1u<<11)|(1u<<12);
        return wb_u32(b,8) && wb_u32(b,state) && wb_u32(b,0);
    }
    if (!strcmp(method,"GetChildAtIndex") && !strcmp(sig,"i") && m->body_len==4) {
        unsigned idx=rd_u32(m,m->total-4);
        *type="(so)";
        for (int i=0;i<n;i++)
            if (children[i]->visible && idx--==0) return reference(b,children[i]);
        return false;
    }
    if (!strcmp(method,"GetChildren") || !strcmp(method,"GetInterfaces")) {
        bool list=!strcmp(method,"GetChildren");
        *type=list ? "a(so)" : "as";
        if (!wb_u32(b,0) || !wb_align(b,list ? 8 : 4)) return false;
        size_t start=b->n;
        if (list) {
            for (int i=0;i<n;i++)
                if (children[i]->visible && !reference(b,children[i])) return false;
        } else {
            if (!wb_string(b,ACCESS)) return false;
            if (actionable(w) && !wb_string(b,ACTION)) return false;
            if (readable(w) && !wb_string(b,TEXT_IFACE)) return false;
        }
        uint32_t length=(uint32_t)(b->n-start);
        memcpy(b->p,&length,4);
        return true;
    }
    return false;
}

static bool respond(const dbus_hdr *m)
{
    const char *fields[10]={0}, *sig, *type="";
    uint32_t reply;
    if (!message_fields(m,&reply,&sig,fields) || !fields[7]) return false;
    wbuf f={0}, body={0}, msg={0};
    bool success=answer(m,&body,&type,fields,sig);
    if (!success) { body.n=0; type=""; }
    bool ok=wb_field_u32(&f,5,m->serial) && wb_field_str(&f,6,fields[7]) &&
        (success || wb_field_str(&f,4,"org.freedesktop.DBus.Error.UnknownMethod")) &&
        (!*type || wb_field_sig(&f,8,type)) &&
        wb_put(&msg,success ? "l\002\0\001" : "l\003\0\001",4) &&
        wb_u32(&msg,body.n) && wb_u32(&msg,++bridge.serial) && wb_u32(&msg,f.n) &&
        wb_put(&msg,f.p,f.n) && wb_align(&msg,8) &&
        (!body.n || wb_put(&msg,body.p,body.n)) && write_all_fd(bridge.fd,msg.p,msg.n);
    free(f.p); free(body.p); free(msg.p);
    return ok;
}

void fdk__atspi_pump(void)
{
    if (!bridge.win) return;
    for (int i=0;i<64;i++) {
        dbus_hdr m;
        size_t need=16;
        if (bridge.used>=16) {
            if (!dbus_header(&m,bridge.frame,bridge.used)) goto disconnected;
            need=m.total;
            if (bridge.used==need) {
                if (m.type==1 && !(m.p[2]&1) && !respond(&m)) goto disconnected;
                bridge.used=0;
                continue;
            }
        }
        ssize_t got=recv(bridge.fd,bridge.frame+bridge.used,need-bridge.used,MSG_DONTWAIT);
        if (got<0 && (errno==EAGAIN || errno==EINTR)) return;
        if (got<=0) goto disconnected;
        bridge.used+=(size_t)got;
    }
    return;
disconnected:
    fdk__atspi_close(bridge.win);
}
#else
void fdk__atspi_pump(void) {}
void fdk__atspi_close(fdk_window *win) { (void)win; }
const char *fdk_atspi_export(fdk_window *win,const char *address)
{
    (void)win; (void)address;
    return NULL;
}
#endif
