/*
 * xim.c — the native XIM client for the XCB backend, in raw C17.
 *
 * No Xlib and no xcb-imdkit: the XIM wire protocol (X Consortium
 * standard, "X Input Method Protocol") is spoken directly over the
 * X connection — discovery through the XIM_SERVERS root property and
 * the selection named after the server, transport negotiation through
 * the TRANSPORT target, then packets framed per libX11's X transport:
 *
 *   connect: ClientMessage type _XIM_XCONNECT, format 32,
 *     l[0]=our comm window, l[1]=major, l[2]=minor; the reply carries
 *     the server's comm window (and the boundary for 0/2 and 2/1)
 *   packets <= the negotiated boundary: ClientMessage format 8, up
 *     to 20 bytes each — _XIM_MOREDATA for continuation chunks,
 *     _XIM_PROTOCOL marks the final chunk of a packet
 *   packets above the boundary: the bytes in a property on the
 *     receiver's window, announced by a format-32 _XIM_PROTOCOL
 *     message with l[0]=length, l[1]=the property atom
 *
 * The client uses its OWN XCB connection: the synchronous setup
 * requests (XIM_CONNECT, XIM_OPEN, XIM_CREATE_IC) and the per-key
 * round trips block on it, so the application's event queue is never
 * drained behind its back, and the main loop only needs to poll this
 * module's fd alongside its own.
 *
 * Preedit arrives as XIM_PREEDIT_START/DRAW/DONE deltas and is
 * applied into one string; every draw pushes FDK_EVENT_IME
 * (PREEDIT) for the window that enabled the input method, commits
 * push FDK_EVENT_IME (COMMIT) — the same events the Wayland
 * text-input path emits, so the entry renders preedit inline either
 * way. Candidate positioning: the IC carries XNSpotLocation from the
 * entry's caret (XIM_SET_IC_VALUES), which is where a server hangs
 * its candidate window.
 */
#include "fdk_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef FDK_HAVE_XCB
#include <xcb/xcb.h>

/* protocol numbers (the XIM spec, Appendix C) */
enum {
    XIM_CONNECT = 1, XIM_CONNECT_REPLY = 2, XIM_DISCONNECT = 3,
    XIM_DISCONNECT_REPLY = 4, XIM_ERROR = 20, XIM_OPEN = 30,
    XIM_OPEN_REPLY = 31, XIM_CLOSE = 32, XIM_CLOSE_REPLY = 33,
    XIM_SET_EVENT_MASK = 37, XIM_CREATE_IC = 50,
    XIM_CREATE_IC_REPLY = 51, XIM_DESTROY_IC = 52,
    XIM_DESTROY_IC_REPLY = 53, XIM_SET_IC_VALUES = 54,
    XIM_SET_IC_VALUES_REPLY = 55, XIM_SET_IC_FOCUS = 58,
    XIM_UNSET_IC_FOCUS = 59, XIM_FORWARD_EVENT = 60, XIM_SYNC = 61,
    XIM_SYNC_REPLY = 62, XIM_COMMIT = 63, XIM_RESET_IC = 64,
    XIM_RESET_IC_REPLY = 65, XIM_PREEDIT_START = 73,
    XIM_PREEDIT_START_REPLY = 74, XIM_PREEDIT_DRAW = 75,
    XIM_PREEDIT_CARET = 76, XIM_PREEDIT_CARET_REPLY = 77,
    XIM_PREEDIT_DONE = 78,
};

/* input style bits (Xlib.h values) */
#define XIM_PREEDIT_CALLBACKS 0x0002u
#define XIM_STATUS_NOTHING    0x0400u

/* the attribute ids we use, out of the OPEN_REPLY lists */
typedef struct {
    uint16_t input_style, client_window, focus_window, preedit_attrs,
        spot_location, separator;
} xim_attr_ids;

struct fdk_xim {
    xcb_connection_t *c;       /* our own connection */
    xcb_window_t root, lib_win, ims_win;
    xcb_atom_t server_atom, proto, xconnect, moredata;
    uint16_t im_id, ic_id, major, minor;
    int boundary;              /* inline-chunk limit; -1 = unset */
    bool connected, has_ic, preedit_on, pending_forward, key_consumed;
    xim_attr_ids ids_cached;   /* attribute ids from the OPEN_REPLY */
    char preedit[256];
    int preedit_caret;
    uint32_t feedback[256];
    fdk_window *win;           /* events are pushed for this window */
    /* stashed ClientMessage chunks of an in-flight inline packet */
    uint8_t chunk[20 * 16];
    size_t chunk_len;
};

/* ------------------------------------------------------ little helpers -- */

static void put16(uint8_t *b, size_t o, uint16_t v)
{
    b[o] = (uint8_t)v;
    b[o + 1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *b, size_t o, uint32_t v)
{
    b[o] = (uint8_t)v;
    b[o + 1] = (uint8_t)(v >> 8);
    b[o + 2] = (uint8_t)(v >> 16);
    b[o + 3] = (uint8_t)(v >> 24);
}

static uint16_t get16(const uint8_t *b, size_t o)
{
    return (uint16_t)(b[o] | b[o + 1] << 8);
}

static uint32_t get32(const uint8_t *b, size_t o)
{
    return (uint32_t)b[o] | (uint32_t)b[o + 1] << 8
           | (uint32_t)b[o + 2] << 16 | (uint32_t)b[o + 3] << 24;
}

static size_t pad4(size_t n)
{
    return (4 - n % 4) % 4;
}

static xcb_atom_t intern(xcb_connection_t *c, const char *name)
{
    xcb_intern_atom_cookie_t ck = xcb_intern_atom(c, 0,
                                                  (uint16_t)strlen(name),
                                                  name);
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, ck, NULL);
    xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    free(r);
    return a;
}

/* push an IME event for the window that owns the context */
static void push_ime(fdk_xim *xim, uint8_t kind, const char *utf8)
{
    if (!xim || !xim->win)
        return;
    fdk_event e = { .type = FDK_EVENT_IME, .window = xim->win };
    e.as.ime.kind = kind;
    snprintf(e.as.ime.utf8, sizeof e.as.ime.utf8, "%s", utf8);
    if (kind == FDK_IME_PREEDIT && utf8[0])
        memcpy(e.as.ime.feedback,xim->feedback,sizeof e.as.ime.feedback);
    fdk__push_event(&e);
}

/* ------------------------------------------------------------ sending -- */

/* frame and send one packet to the server's comm window */
static bool xim_send(fdk_xim *xim, const uint8_t *pkt, size_t len)
{
    if (!xim->ims_win || !len)
        return false;
    int boundary = xim->boundary > 0 ? xim->boundary : 20;
    if (xim->major == 0 && xim->minor == 1)
        boundary = (int)len; /* mode 0/1 keeps everything inline */
    if ((int)len > boundary) {
        /* the packet travels in a fresh property on the server's
         * window, announced by a format-32 _XIM_PROTOCOL message */
        char name[32];
        static int seq;
        snprintf(name, sizeof(name), "_client%d", seq++ % 20);
        xcb_atom_t prop = intern(xim->c, name);
        xcb_change_property(xim->c, XCB_PROP_MODE_REPLACE, xim->ims_win,
                            prop, XCB_ATOM_STRING, 8, (uint32_t)len,
                            pkt);
        xcb_client_message_event_t m;
        memset(&m, 0, sizeof m);
        m.response_type = XCB_CLIENT_MESSAGE;
        m.format = 32;
        m.window = xim->ims_win;
        m.type = xim->proto;
        m.data.data32[0] = (uint32_t)len;
        m.data.data32[1] = prop;
        xcb_send_event(xim->c, 0, xim->ims_win, 0, (const char *)&m);
    } else {
        for (size_t off = 0; off < len; off += 20) {
            size_t n = len - off > 20 ? 20 : len - off;
            xcb_client_message_event_t m;
            memset(&m, 0, sizeof m);
            m.response_type = XCB_CLIENT_MESSAGE;
            m.format = 8;
            m.window = xim->ims_win;
            m.type = (off + n >= len) ? xim->proto : xim->moredata;
            memcpy(m.data.data8, pkt + off, n);
            xcb_send_event(xim->c, 0, xim->ims_win, 0, (const char *)&m);
        }
    }
    xcb_flush(xim->c);
    return true;
}

/* the packet builder: header + fields, sent with xim_send */
static bool xim_send_pkt(fdk_xim *xim, uint8_t major_op,
                         const uint8_t *body, size_t body_len)
{
    /* the packet length is a count of 4-byte elements: pad the body
     * up so the whole packet is a multiple of 4 */
    size_t len = (4 + body_len + 3) & ~(size_t)3;
    uint8_t *pkt = calloc(1, len);
    if (!pkt)
        return false;
    pkt[0] = major_op;
    pkt[1] = 0;
    put16(pkt, 2, (uint16_t)(len / 4 - 1));
    if (body_len)
        memcpy(pkt + 4, body, body_len);
    bool ok = xim_send(xim, pkt, len);
    free(pkt);
    return ok;
}

/* ------------------------------------------------------------ parsing -- */

/* one XICATTRIBUTE {id, len, value} into body at *o */
static void attr_put(uint8_t *body, size_t *o, uint16_t id,
                     const void *value, size_t len)
{
    put16(body, *o, id);
    put16(body, *o + 2, (uint16_t)len);
    if (len)
        memcpy(body + *o + 4, value, len);
    *o += 4 + len + pad4(len);
}

/* walk an attribute list from OPEN_REPLY; stores the ids we use */
static void parse_attr_list(const uint8_t *list, size_t n,
                            xim_attr_ids *ids)
{
    size_t i = 0;
    while (i + 6 <= n) {
        uint16_t id = get16(list, i);
        size_t name_len = get16(list, i + 4);
        const char *name = (const char *)list + i + 6;
        if (i + 6 + name_len > n)
            return;
        if (name_len == 10 && !memcmp(name, "inputStyle", 10))
            ids->input_style = id;
        else if (name_len == 12 && !memcmp(name, "clientWindow", 12))
            ids->client_window = id;
        else if (name_len == 11 && !memcmp(name, "focusWindow", 11))
            ids->focus_window = id;
        else if (name_len == 17 && !memcmp(name, "preeditAttributes", 17))
            ids->preedit_attrs = id;
        else if (name_len == 12 && !memcmp(name, "spotLocation", 12))
            ids->spot_location = id;
        else if (name_len == 20
                 && !memcmp(name, "separatorofNestedList", 20))
            ids->separator = id;
        i += 6 + name_len + pad4(6 + name_len);
    }
}

/* XIM ranges and feedback use characters, while UTF-8 uses bytes. */
static size_t xim_offset(const char *s, size_t count)
{
    size_t i = 0;
    while (s[i] && count) {
        i++;
        while ((s[i] & 0xc0) == 0x80) i++;
        count--;
    }
    return i;
}

static void preedit_apply(fdk_xim *xim, int32_t caret, uint32_t first,
                          uint32_t removed, const char *str, size_t bytes,
                          const uint8_t *feedback, size_t nfeedback)
{
    size_t chars = 0, added = 0;
    for (size_t i=0; xim->preedit[i]; i++)
        chars += (xim->preedit[i] & 0xc0) != 0x80;
    for (size_t i=0; i<bytes; i++) added += (str[i] & 0xc0) != 0x80;
    if (first > chars || removed > chars-first) return;
    size_t begin = xim_offset(xim->preedit,first);
    size_t end = xim_offset(xim->preedit,first+removed);
    size_t tail = strlen(xim->preedit+end);
    if (begin+bytes+tail >= sizeof xim->preedit) return;
    memmove(xim->preedit+begin+bytes,xim->preedit+end,tail+1);
    memcpy(xim->preedit+begin,str,bytes);
    uint32_t *flags = xim->feedback+first;
    memmove(flags+added,flags+removed,(chars-first-removed)*sizeof *flags);
    for (size_t i=0; i<added; i++)
        flags[i] = i<nfeedback ? get32(feedback,4*i) : 0;
    memset(flags+added+chars-first-removed,0,
           (256-(chars-removed+added))*sizeof *flags);
    xim->preedit_caret = caret >= 0 ? caret : 0;
    push_ime(xim, FDK_IME_PREEDIT, xim->preedit);
}

/* handle one decoded packet; `key_done` reports whether a forwarded
 * key was answered (consumed or bounced back) */
static void xim_packet(fdk_xim *xim, const uint8_t *pkt, size_t len)
{
    if (len < 4)
        return;
    uint8_t op = pkt[0];
    const uint8_t *b = pkt + 4;
    size_t n = len - 4;
    switch (op) {
    case XIM_CONNECT_REPLY:
        xim->connected = true;
        xim->im_id = n >= 4 ? get16(b, 0) : 0;
        break;
    case XIM_OPEN_REPLY: {
        /* im(2), im-attr len(2), im attrs, ic-attr len(2), unused(2),
         * ic attrs */
        if (n < 4)
            break;
        xim->im_id = get16(b, 0);
        size_t im_n = get16(b, 2);
        if (4 + im_n + 4 > n)
            break;
        parse_attr_list(b + 4, im_n, &xim->ids_cached);
        size_t ic_n = get16(b, 4 + im_n);
        parse_attr_list(b + 4 + im_n + 4,
                        n - (4 + im_n + 4) < ic_n ? n - (4 + im_n + 4)
                                                  : ic_n,
                        &xim->ids_cached);
        break;
    }
    case XIM_CREATE_IC_REPLY:
        if (n >= 4) {
            xim->im_id = get16(b, 0);
            xim->ic_id = get16(b, 2);
            xim->has_ic = true;
        }
        break;
    case XIM_SET_IC_VALUES_REPLY:
    case XIM_DESTROY_IC_REPLY:
    case XIM_CLOSE_REPLY:
    case XIM_DISCONNECT_REPLY:
        break;
    case XIM_ERROR:
        break;
    case XIM_SET_EVENT_MASK:
        if (n >= 12) {
            /* im(2), ic(2), forward(4), sync(4) */
        }
        break;
    case XIM_PREEDIT_START:
        xim->key_consumed = true;
        xim->preedit_on = true;
        xim->preedit[0] = '\0';
        xim->preedit_caret = 0;
        {
            uint8_t r[8];
            put16(r, 0, xim->im_id);
            put16(r, 2, xim->ic_id);
            put32(r, 4, 1024); /* generous preedit ceiling */
            xim_send_pkt(xim, XIM_PREEDIT_START_REPLY, r, 8);
        }
        break;
    case XIM_PREEDIT_DRAW: {
        xim->key_consumed = true;
        if (n < 22)
            break;
        uint32_t status = get32(b, 16);
        const char *str = "";
        size_t str_len = 0;
        if (!(status & 1)) { /* no-string bit unset */
            uint16_t sn = get16(b, 20);
            if ((size_t)22 + sn <= n && sn < 512) {
                str = (const char *)b + 22;
                str_len = sn;
            }
        }
        size_t pos = 22 + str_len + pad4(2 + str_len);
        size_t nf = 0;
        const uint8_t *feedback = NULL;
        if (!(status & 2) && pos+4 <= n) {
            size_t bytes = get16(b,pos);
            if (bytes % 4 || bytes > n-pos-4) break;
            feedback = b+pos+4;
            nf = bytes/4;
        }
        preedit_apply(xim,(int32_t)get32(b,4),get32(b,8),get32(b,12),
                      str,str_len,feedback,nf);
        break;
    }
    case XIM_PREEDIT_CARET: {
        uint8_t r[8];
        put16(r, 0, xim->im_id);
        put16(r, 2, xim->ic_id);
        put32(r, 4, (uint32_t)xim->preedit_caret);
        xim_send_pkt(xim, XIM_PREEDIT_CARET_REPLY, r, 8);
        break;
    }
    case XIM_PREEDIT_DONE:
        xim->key_consumed = true;
        xim->preedit_on = false;
        xim->preedit[0] = '\0';
        push_ime(xim, FDK_IME_PREEDIT, "");
        break;
    case XIM_COMMIT: {
        xim->key_consumed = true;
        if (n < 6)
            break;
        uint16_t flag = get16(b, 4);
        if (flag & 0x0002) { /* XLookupChars (or Both) */
            uint16_t m = n >= 8 ? get16(b, 6) : 0;
            if ((size_t)8 + m <= n && m < 512) {
                char commit[513];
                memcpy(commit, b + 8, m);
                commit[m] = '\0';
                push_ime(xim, FDK_IME_COMMIT, commit);
            }
        }
        xim->preedit_on = false;
        break;
    }
    case XIM_FORWARD_EVENT:
        /* the server bounced the key back: not consumed */
        xim->pending_forward = true;
        break;
    case XIM_SYNC_REPLY:
        xim->pending_forward = true; /* round trip finished */
        break;
    default:
        break;
    }
}

/* decode one event off our connection into a packet; returns false
 * when the event was nothing we care about */
static bool xim_deliver_event(fdk_xim *xim, xcb_generic_event_t *ev)
{
    if (!ev || (ev->response_type & 127) != XCB_CLIENT_MESSAGE)
        return false;
    xcb_client_message_event_t *m = (void *)ev;
    if (m->type == xim->xconnect) {
        /* the connection handshake answer: the server's window */
        if (m->format == 32) {
            xim->ims_win = m->data.data32[0];
            xim->major = (uint16_t)m->data.data32[1];
            xim->minor = (uint16_t)m->data.data32[2];
            if ((xim->major == 0 && xim->minor == 2)
                || (xim->major == 2 && xim->minor == 1))
                xim->boundary = (int)m->data.data32[3];
            else if (xim->major == 0 && xim->minor <= 1)
                xim->boundary = 20;
            xim->connected = true;
        }
        return true;
    }
    if (m->type == xim->proto && m->format == 32) {
        /* the packet waits in the property l[1] on our window */
        xcb_get_property_cookie_t ck = xcb_get_property(
            xim->c, 1, xim->lib_win, m->data.data32[1],
            XCB_GET_PROPERTY_TYPE_ANY, 0, 64 * 1024);
        xcb_get_property_reply_t *r =
            xcb_get_property_reply(xim->c, ck, NULL);
        if (r) {
            if (r->value_len)
                xim_packet(xim, xcb_get_property_value(r),
                           xcb_get_property_value_length(r));
            free(r);
        }
        return true;
    }
    if (m->type == xim->proto && m->format == 8) {
        if (xim->chunk_len + 20 <= sizeof xim->chunk)
            memcpy(xim->chunk + xim->chunk_len, m->data.data8, 20);
        xim->chunk_len += 20;
        /* the packet's own length header trims the chunk's padding */
        if (xim->chunk_len >= 4) {
            size_t real = 4u + 4u * get16(xim->chunk, 2);
            if (real >= xim->chunk_len)
                real = xim->chunk_len;
            xim_packet(xim, xim->chunk, real);
        }
        xim->chunk_len = 0;
        return true;
    }
    if (m->type == xim->moredata && m->format == 8) {
        if (xim->chunk_len + 20 <= sizeof xim->chunk)
            memcpy(xim->chunk + xim->chunk_len, m->data.data8, 20);
        xim->chunk_len += 20;
        return true;
    }
    return false;
}

/* wait for one of our packets/answers; ms < 0 = forever */
static bool xim_wait(fdk_xim *xim, int ms)
{
    uint64_t deadline = (uint64_t)ms * 1000u;
    uint64_t spent = 0;
    for (;;) {
        xcb_generic_event_t *ev = xcb_poll_for_event(xim->c);
        if (ev) {
            bool ours = xim_deliver_event(xim, ev);
            free(ev);
            if (ours)
                return true;
            continue;
        }
        if (xcb_connection_has_error(xim->c))
            return false;
        if (ms >= 0 && spent >= deadline)
            return false;
        struct pollfd p = { xcb_get_file_descriptor(xim->c), POLLIN, 0 };
        int timeout = ms < 0 ? 100 : (int)(deadline - spent);
        if (timeout > 100)
            timeout = 100;
        int rc = poll(&p, 1, timeout);
        if (rc < 0 && errno != EINTR)
            return false;
        spent += (uint64_t)timeout * 1000u;
    }
}

/* ------------------------------------------------------ the public API -- */

static bool xim_read_selection(xcb_connection_t *c, xcb_window_t requestor,
                               xcb_atom_t selection, xcb_atom_t target,
                               xcb_atom_t prop, char *out, size_t cap)
{
    xcb_convert_selection(c, requestor, selection, target, prop,
                          XCB_CURRENT_TIME);
    xcb_flush(c);
    for (;;) {
        xcb_generic_event_t *ev = xcb_wait_for_event(c);
        if (!ev)
            return false;
        bool done = false;
        if ((ev->response_type & 127) == XCB_SELECTION_NOTIFY) {
            xcb_selection_notify_event_t *s = (void *)ev;
            done = s->requestor == requestor && s->selection == selection
                   && s->target == target;
        }
        free(ev);
        if (done)
            break;
    }
    xcb_get_property_cookie_t ck = xcb_get_property(
        c, 1, requestor, prop, XCB_GET_PROPERTY_TYPE_ANY, 0, 4096);
    xcb_get_property_reply_t *r = xcb_get_property_reply(c, ck, NULL);
    bool ok = false;
    if (r && r->value_len) {
        size_t n = xcb_get_property_value_length(r);
        if (n >= cap)
            n = cap - 1;
        memcpy(out, xcb_get_property_value(r), n);
        out[n] = '\0';
        ok = true;
    }
    free(r);
    return ok;
}

fdk_xim *fdk__xim_open(fdk_window *win, uint32_t focus_xid,
                       uint32_t root_xid, int spot_x, int spot_y)
{
    xcb_window_t root = root_xid;
    if (!win || !focus_xid)
        return NULL;
    fdk_xim *xim = calloc(1, sizeof(*xim));
    if (!xim)
        return NULL;
    xim->win = win;
    xim->root = root;
    int screen_no;
    xim->c = xcb_connect(NULL, &screen_no);
    if (!xim->c || xcb_connection_has_error(xim->c)) {
        free(xim);
        return NULL;
    }
    /* pick our screen's root */
    const xcb_setup_t *setup = xcb_get_setup(xim->c);
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(setup);
    for (int i = 0; i < screen_no && it.rem; i++)
        xcb_screen_next(&it);
    if (!it.rem) goto fail;
    if (!root) xim->root=it.data->root;
    xim->proto = intern(xim->c, "_XIM_PROTOCOL");
    xim->xconnect = intern(xim->c, "_XIM_XCONNECT");
    xim->moredata = intern(xim->c, "_XIM_MOREDATA");
    if (!xim->proto || !xim->xconnect || !xim->moredata)
        goto fail;

    /* 1. discover the server: the XIM_SERVERS property on the root
     * lists one atom per server; the selection with that atom has
     * the server's window as its owner */
    xcb_atom_t servers = intern(xim->c, "XIM_SERVERS");
    xcb_get_property_cookie_t ck = xcb_get_property(
        xim->c, 0, xim->root, servers, XCB_ATOM_ATOM, 0, 16);
    xcb_get_property_reply_t *r = xcb_get_property_reply(xim->c, ck, NULL);
    if (!r || !r->value_len) {
        free(r);
        goto fail;
    }
    xcb_atom_t server_atoms[16];
    uint32_t n_servers = r->value_len;
    if (n_servers > 16)
        n_servers = 16;
    memcpy(server_atoms, xcb_get_property_value(r),
           n_servers * sizeof(xcb_atom_t));
    free(r);
    const char *mods=getenv("XMODIFIERS");
    const char *im=mods ? strstr(mods,"@im=") : NULL;
    xcb_atom_t preferred=0;
    if (im && im[4]) {
        char name[256];
        snprintf(name,sizeof name,"@server=%.*s",(int)strcspn(im+4,"@"),im+4);
        preferred=intern(xim->c,name);
        for (uint32_t j=0;j<n_servers;j++) {
            if (server_atoms[j]!=preferred) continue;
            server_atoms[j]=server_atoms[0];
            server_atoms[0]=preferred;
            break;
        }
    }
    for (uint32_t i = 0; i < n_servers; i++) {
        xcb_get_selection_owner_cookie_t so =
            xcb_get_selection_owner(xim->c, server_atoms[i]);
        xcb_get_selection_owner_reply_t *own =
            xcb_get_selection_owner_reply(xim->c, so, NULL);
        if (own && own->owner != XCB_WINDOW_NONE) {
            xim->server_atom = server_atoms[i];
            xim->ims_win = own->owner;
            free(own);
            break;
        }
        free(own);
    }
    if (!xim->server_atom)
        goto fail; /* no IM server: honest failure */

    /* 2. our comm window + the transport address */
    xim->lib_win = xcb_generate_id(xim->c);
    xcb_create_window(xim->c, XCB_COPY_FROM_PARENT, xim->lib_win,
                      xim->root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      XCB_COPY_FROM_PARENT, 0, NULL);
    char transport[128];
    xcb_atom_t prop = intern(xim->c, "TRANSPORT");
    if (!xim_read_selection(xim->c, xim->lib_win, xim->server_atom,
                            intern(xim->c, "TRANSPORT"), prop,
                            transport, sizeof transport))
        goto fail;
    xim->major = 0;
    xim->minor = 0; /* the classic X transport, 20-byte boundary */
    {
        int maj = 0, min = 0;
        const char *x = strstr(transport, "X/");
        if (x && sscanf(x, "X/%d/%d", &maj, &min) == 2) {
            xim->major = (uint16_t)maj;
            xim->minor = (uint16_t)min;
        }
    }
    xim->boundary = 20;

    /* 3. the connect handshake: announce ourselves on the server's
     * window; the answer names the server's comm window */
    {
        xcb_client_message_event_t m;
        memset(&m, 0, sizeof m);
        m.response_type = XCB_CLIENT_MESSAGE;
        m.format = 32;
        m.window = xim->ims_win;
        m.type = xim->xconnect;
        m.data.data32[0] = xim->lib_win;
        m.data.data32[1] = xim->major;
        m.data.data32[2] = xim->minor;
        xcb_send_event(xim->c, 0, xim->ims_win, 0, (const char *)&m);
        xcb_flush(xim->c);
    }
    if (!xim_wait(xim, 2000) || !xim->ims_win)
        goto fail;

    /* 4. XIM_CONNECT: byte order, protocol version, no auth */
    {
        uint8_t body[8];
        body[0] = 0x6C; /* LSB first */
        body[1] = 0;
        put16(body, 2, 1); /* major */
        put16(body, 4, 0); /* minor */
        put16(body, 6, 0); /* no auth names */
        if (!xim_send_pkt(xim, XIM_CONNECT, body, 8))
            goto fail;
        if (!xim_wait(xim, 2000))
            goto fail;
    }

    /* 5. XIM_OPEN: the locale from the environment */
    {
        const char *locale = getenv("LC_ALL");
        if (!locale || !*locale)
            locale = getenv("LC_CTYPE");
        if (!locale || !*locale)
            locale = getenv("LANG");
        if (!locale || !*locale)
            locale = "C";
        size_t n = strlen(locale);
        size_t len = 1 + n + pad4(1 + n);
        uint8_t *body = calloc(1, len);
        if (!body)
            goto fail;
        body[0] = (uint8_t)n;
        memcpy(body + 1, locale, n);
        xim_send_pkt(xim, XIM_OPEN, body, len);
        free(body);
        if (!xim_wait(xim, 2000))
            goto fail;
    }
    /* drain the SET_EVENT_MASK / REGISTER_TRIGGERKEYS that follow */
    xim_wait(xim, 200);

    /* 6. create the input context: callbacks preedit, no status
     * area, the FDK window as client and focus window, and the
     * entry's caret as the spot a candidate window hangs on */
    {
        xim_attr_ids ids = { 0 };
        /* re-read the attribute ids out of the OPEN_REPLY: we need a
         * fresh OPEN_REPLY trace, so parse it from the last packet we
         * saw — simplest is to issue XIM_GET_IM_VALUES for the
         * attribute list we need.  Instead of a second round trip we
         * stash the ids during xim_packet(). */
        ids = xim->ids_cached;
        if (!ids.input_style || !ids.client_window || !ids.focus_window
            || !ids.preedit_attrs || !ids.spot_location)
            goto fail; /* the server lacks what we need */
        uint8_t body[128];
        size_t o = 0;
        put16(body, o, xim->im_id);
        o += 4; /* input method ID and attribute byte count */
        uint32_t style = XIM_PREEDIT_CALLBACKS | XIM_STATUS_NOTHING;
        attr_put(body, &o, ids.input_style, &style, 4);
        uint32_t xid = focus_xid;
        attr_put(body, &o, ids.client_window, &xid, 4);
        attr_put(body, &o, ids.focus_window, &xid, 4);
        /* preeditAttributes: the nested spotLocation value */
        {
            uint8_t nested[16];
            size_t no = 0;
            int16_t spot[2] = { (int16_t)spot_x, (int16_t)spot_y };
            attr_put(nested, &no, ids.spot_location, spot, 4);
            attr_put(body, &o, ids.preedit_attrs, nested, no);
        }
        put16(body,2,(uint16_t)(o-4));
        xim_send_pkt(xim, XIM_CREATE_IC, body, o);
        if (!xim_wait(xim, 2000) || !xim->has_ic)
            goto fail;
    }
    xim_wait(xim, 200); /* the SET_EVENT_MASK after the IC */
    return xim;

fail:
    xcb_disconnect(xim->c);
    free(xim);
    return NULL;
}

void fdk__xim_close(fdk_xim *xim)
{
    if (!xim)
        return;
    if (xim->has_ic && xim->ims_win) {
        uint8_t b[4];
        put16(b, 0, xim->im_id);
        put16(b, 2, xim->ic_id);
        xim_send_pkt(xim, XIM_DESTROY_IC, b, 4);
        xim_wait(xim, 200);
        xim_send_pkt(xim, XIM_CLOSE, b, 2);
        xim_wait(xim, 200);
        xim_send_pkt(xim, XIM_DISCONNECT, NULL, 0);
        xim_wait(xim, 200);
    }
    if (xim->lib_win)
        xcb_destroy_window(xim->c, xim->lib_win);
    xcb_disconnect(xim->c);
    free(xim);
}

void fdk__xim_focus(fdk_xim *xim, bool in)
{
    if (!xim || !xim->has_ic)
        return;
    uint8_t b[4];
    put16(b, 0, xim->im_id);
    put16(b, 2, xim->ic_id);
    xim_send_pkt(xim, in ? XIM_SET_IC_FOCUS : XIM_UNSET_IC_FOCUS, b, 4);
    xim_wait(xim, in ? 300 : 100);
}

void fdk__xim_set_spot(fdk_xim *xim, int x, int y)
{
    if (!xim || !xim->has_ic || !xim->ims_win)
        return;
    uint8_t body[32];
    size_t o = 0;
    put16(body, o, xim->im_id);
    o += 2;
    put16(body, o, xim->ic_id);
    o += 2;
    put16(body, o, 8); /* attr bytes follow */
    put16(body, o + 2, 0);
    o += 4;
    int16_t spot[2] = { (int16_t)x, (int16_t)y };
    attr_put(body, &o, xim->ids_cached.spot_location, spot, 4);
    xim_send_pkt(xim, XIM_SET_IC_VALUES, body, o);
    xim_wait(xim, 200);
}

/* forward one raw 32-byte X key event; true when the input method
 * consumed it (preedit/commit events were pushed, the key must not
 * reach the app) */
bool fdk__xim_filter_key(fdk_xim *xim, const uint8_t raw[32])
{
    if (!xim || !xim->has_ic || !xim->ims_win)
        return false;
    uint8_t body[40];
    put16(body, 0, xim->im_id);
    put16(body, 2, xim->ic_id);
    put16(body, 4, 0x0001); /* synchronous + filter */
    put16(body, 6, (uint16_t)(raw[2] | raw[3] << 8)); /* sequence */
    memcpy(body + 8, raw, 32);
    xim->pending_forward = false;
    xim->key_consumed = false;
    if (!xim_send_pkt(xim, XIM_FORWARD_EVENT, body, 40))
        return false;
    /* wait for the round trip to finish: a bounced XIM_FORWARD_EVENT
     * (not consumed) or the SYNC_REPLY after the server's answer */
    for (int i = 0; i < 40 && !xim->pending_forward; i++)
        xim_wait(xim, 20);
    xim->pending_forward = false;
    return xim->key_consumed;
}

/* poll the IM connection for server-initiated packets (SET_EVENT_MASK
 * re-sends, PREEDITSTATE, ...). Called from the main pump. */
void fdk__xim_pump(fdk_xim *xim)
{
    if (!xim)
        return;
    xcb_generic_event_t *ev;
    while ((ev = xcb_poll_for_event(xim->c))) {
        xim_deliver_event(xim, ev);
        free(ev);
    }
}

int fdk__xim_fd(const fdk_xim *xim)
{
    return xim ? xcb_get_file_descriptor(xim->c) : -1;
}

bool fdk__xim_active(const fdk_xim *xim)
{
    return xim && xim->has_ic;
}
#endif /* FDK_HAVE_XCB */
