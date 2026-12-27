/*
 * xim_fake_server.c — a real XIM server for the XIM self-test.
 *
 * It speaks the actual XIM protocol over XCB, exactly the way a
 * desktop IM server does: it registers "@server=FDKTest" in the
 * XIM_SERVERS property on the root window, owns that selection,
 * answers the TRANSPORT target ("X/0/1"), performs the
 * _XIM_XCONNECT ClientMessage handshake, and then exchanges XIM
 * packets with the client (inline format-8 chunks and format-32
 * property announcements, whichever the framing needs).
 *
 * The input behaviour is scripted by keysym so the E2E is
 * deterministic:
 *   a      -> preedit "ni"      (PREEDIT_START, DRAW, CARET)
 *   h      -> preedit "nihao"   (DRAW replacing the whole string)
 *   Return -> cancellation of the preedit + commit "nihao"
 *             (PREEDIT_DONE, COMMIT, then SYNC_REPLY closes the
 *             synchronous round trip)
 *   Escape -> preedit cancelled, nothing committed
 *   other  -> the key bounces back through XIM_FORWARD_EVENT
 *
 * It prints one line per observable — "server: <what>" — which the
 * self-test asserts, including the spotLocation the client set
 * (candidate positioning).
 */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

static xcb_connection_t *c;
static xcb_window_t root, comm;
static xcb_atom_t server_atom, proto, xconnect, moredata;
static uint16_t im_id = 1, ic_id = 1;
static xcb_window_t client_win;

/* the client's keycode -> keysym (the same server keymap the client
 * translates with, so the script is layout-independent) */
static xcb_get_keyboard_mapping_reply_t *keymap;
static const xcb_setup_t *setup;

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

static xcb_atom_t intern(const char *name)
{
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(
        c, xcb_intern_atom(c, 0, (uint16_t)strlen(name), name), NULL);
    xcb_atom_t a = r ? r->atom : 0;
    free(r);
    return a;
}

/* send one packet to the client: small ones inline, larger ones via
 * a property on the client's comm window */
static void xim_send(const uint8_t *pkt, size_t len)
{
    if (!client_win || !len)
        return;
    if (len <= 20) {
        xcb_client_message_event_t m;
        memset(&m, 0, sizeof m);
        m.response_type = XCB_CLIENT_MESSAGE;
        m.format = 8;
        m.window = client_win;
        m.type = proto;
        memcpy(m.data.data8, pkt, len);
        xcb_send_event(c, 0, client_win, 0, (const char *)&m);
    } else {
        static int seq;
        char name[32];
        snprintf(name, sizeof name, "_server%d", seq++ % 20);
        xcb_atom_t prop = intern(name);
        xcb_change_property(c, XCB_PROP_MODE_REPLACE, client_win, prop,
                            XCB_ATOM_STRING, 8, (uint32_t)len, pkt);
        xcb_client_message_event_t m;
        memset(&m, 0, sizeof m);
        m.response_type = XCB_CLIENT_MESSAGE;
        m.format = 32;
        m.window = client_win;
        m.type = proto;
        m.data.data32[0] = (uint32_t)len;
        m.data.data32[1] = prop;
        xcb_send_event(c, 0, client_win, 0, (const char *)&m);
    }
    xcb_flush(c);
}

static void reply(uint8_t op, const uint8_t *body, size_t body_len)
{
    size_t len = (4 + body_len + 3) & ~(size_t)3;
    uint8_t *pkt = calloc(1, len);
    pkt[0] = op;
    put16(pkt, 2, (uint16_t)(len / 4 - 1));
    if (body_len)
        memcpy(pkt + 4, body, body_len);
    xim_send(pkt, len);
    free(pkt);
}

/* a preedit draw with the given change (chg_first..+chg_length
 * replaced by str); the feedback array is omitted (no-feedback bit) */
static void preedit_draw(int caret, int chg_first, int chg_length,
                         const char *str)
{
    size_t n = strlen(str);
    size_t feedback = 4 + 20 + 2 + n + pad4(2 + n);
    size_t len = feedback + 4 + n*4;
    uint8_t *pkt = calloc(1, len);
    pkt[0] = XIM_PREEDIT_DRAW;
    put16(pkt, 2, (uint16_t)(len / 4 - 1));
    put16(pkt, 4, im_id);
    put16(pkt, 6, ic_id);
    put32(pkt, 8, (uint32_t)caret);
    put32(pkt, 12, (uint32_t)chg_first);
    put32(pkt, 16, (uint32_t)chg_length);
    put16(pkt,feedback,(uint16_t)(n*4));
    for (size_t i=0;i<n;i++) put32(pkt,feedback+4+i*4,i ? 2 : 1);
    put16(pkt, 24, (uint16_t)n);
    memcpy(pkt + 26, str, n);
    xim_send(pkt, len);
    free(pkt);
}

static void sync_reply(void)
{
    uint8_t b[4];
    put16(b, 0, im_id);
    put16(b, 2, ic_id);
    reply(XIM_SYNC_REPLY, b, 4);
}

static uint32_t keysym_of(const uint8_t *key_event)
{
    uint8_t keycode = key_event[1];
    uint16_t state = get16(key_event, 26); /* the xEvent state word */
    if (!keymap || keycode < setup->min_keycode
        || keycode > setup->max_keycode)
        return 0;
    unsigned kpk = keymap->keysyms_per_keycode;
    if (!kpk)
        return 0;
    xcb_keysym_t *syms = xcb_get_keyboard_mapping_keysyms(keymap)
        + (keycode - setup->min_keycode) * kpk;
    unsigned at = (state & 1) && kpk > 1 && syms[1] ? 1 : 0;
    return syms[at];
}

static void handle_forward(const uint8_t *body, size_t n)
{
    if (n < 8 + 32)
        return;
    uint32_t sym = keysym_of(body + 8);
    if (sym == 'a') {
        uint8_t b[4];
        put16(b, 0, im_id);
        put16(b, 2, ic_id);
        reply(XIM_PREEDIT_START, b, 4);
        preedit_draw(2, 0, 0, "ni");
        /* caret: im, ic, position, direction(10 absolute), style(1) */
        {
            uint8_t c[16];
            put16(c, 0, im_id);
            put16(c, 2, ic_id);
            put32(c, 4, 2);
            put32(c, 8, 10);
            put32(c, 12, 1);
            reply(XIM_PREEDIT_CARET, c, 16);
        }
        sync_reply();
        printf("server: preedit 'ni'\n");
        fflush(stdout);
    } else if (sym == 'h') {
        preedit_draw(5, 0, 2, "nihao");
        sync_reply();
        printf("server: preedit 'nihao'\n");
        fflush(stdout);
    } else if (sym == 0xff0d) { /* Return: cancel preedit, commit */
        uint8_t b[4];
        put16(b, 0, im_id);
        put16(b, 2, ic_id);
        reply(XIM_PREEDIT_DONE, b, 4);
        {
            const char *commit = "nihao";
            size_t m = strlen(commit);
            /* hdr(4) + im(2) + ic(2) + flag(2) + m(2) + string */
            size_t len = (12 + m + 3) & ~(size_t)3;
            uint8_t *pkt = calloc(1, len);
            pkt[0] = XIM_COMMIT;
            put16(pkt, 2, (uint16_t)(len / 4 - 1));
            put16(pkt, 4, im_id);
            put16(pkt, 6, ic_id);
            put16(pkt, 8, 0x0002); /* XLookupChars */
            put16(pkt, 10, (uint16_t)m);
            memcpy(pkt + 12, commit, m);
            xim_send(pkt, len);
            free(pkt);
        }
        sync_reply();
        printf("server: commit 'nihao'\n");
        fflush(stdout);
    } else if (sym == 0xff1b) { /* Escape: cancel, commit nothing */
        uint8_t b[4];
        put16(b, 0, im_id);
        put16(b, 2, ic_id);
        reply(XIM_PREEDIT_DONE, b, 4);
        sync_reply();
        printf("server: cancel\n");
        fflush(stdout);
    } else {
        /* not ours: bounce the key back to the client */
        uint8_t out[40];
        put16(out, 0, im_id);
        put16(out, 2, ic_id);
        put16(out, 4, 0);
        put16(out, 6, get16(body, 6));
        memcpy(out + 8, body + 8, 32);
        reply(XIM_FORWARD_EVENT, out, 40);
        printf("server: pass keysym %u\n", sym);
        fflush(stdout);
    }
}

static void packet(const uint8_t *pkt, size_t len)
{
    if (len < 4)
        return;
    uint8_t op = pkt[0];
    const uint8_t *b = pkt + 4;
    size_t n = len - 4;
    switch (op) {
    case XIM_CONNECT: {
        uint8_t r[4];
        put16(r, 0, 1); /* server protocol version 1.0 */
        put16(r, 2, 0);
        reply(XIM_CONNECT_REPLY, r, 4);
        printf("server: connected\n");
        fflush(stdout);
        break;
    }
    case XIM_OPEN: {
        /* the IC attributes we accept (ids 1..6) */
        struct { const char *name; uint16_t id; } attrs[] = {
            { "inputStyle", 1 }, { "clientWindow", 2 },
            { "focusWindow", 3 }, { "preeditAttributes", 4 },
            { "spotLocation", 5 }, { "separatorofNestedList", 6 },
        };
        uint8_t list[256];
        size_t o = 0;
        for (size_t i = 0; i < sizeof attrs / sizeof attrs[0]; i++) {
            size_t nl = strlen(attrs[i].name);
            put16(list, o, attrs[i].id);
            put16(list, o + 2, 0);
            put16(list, o + 4, (uint16_t)nl);
            memcpy(list + o + 6, attrs[i].name, nl);
            o += 6 + nl + pad4(6 + nl);
        }
        uint8_t r[8 + 256];
        put16(r, 0, im_id);
        put16(r, 2, 0); /* no IM attributes */
        put16(r, 4, (uint16_t)o);
        put16(r, 6, 0);
        memcpy(r + 8, list, o);
        reply(XIM_OPEN_REPLY, r, 8 + o);
        /* the events we want forwarded */
        {
            uint8_t m[12];
            put16(m, 0, im_id);
            put16(m, 2, 0);
            put32(m, 4, 1); /* KeyPressMask */
            put32(m, 8, 0);
            reply(XIM_SET_EVENT_MASK, m, 12);
        }
        printf("server: open\n");
        fflush(stdout);
        break;
    }
    case XIM_CREATE_IC: {
        /* record the client/focus windows and the initial spot from
         * the nested preeditAttributes */
        uint32_t client = 0, focus = 0;
        int spot_x = -1, spot_y = -1;
        if (n<4 || get16(b,2)!=n-4) break;
        size_t o = 4;
        while (o + 4 <= n) {
            uint16_t id = get16(b, o);
            uint16_t vlen = get16(b, o + 2);
            if (o + 4 + vlen > n)
                break;
            if (id == 2 && vlen == 4)
                client = get32(b, o + 4);
            if (id == 3 && vlen == 4)
                focus = get32(b, o + 4);
            if (id == 4 && vlen >= 8) {
                /* the nested spotLocation */
                if (get16(b, o + 4) == 5) {
                    spot_x = (int16_t)get16(b, o + 8);
                    spot_y = (int16_t)get16(b, o + 10);
                }
            }
            o += 4 + vlen + pad4(vlen);
        }
        printf("server: create_ic client=0x%x focus=0x%x spot=%d,%d "
               "len=%zu\n", client, focus, spot_x, spot_y, n);
        fflush(stdout);
        uint8_t r[4];
        put16(r, 0, im_id);
        put16(r, 2, ic_id);
        reply(XIM_CREATE_IC_REPLY, r, 4);
        break;
    }
    case XIM_SET_IC_VALUES: {
        /* im(2), ic(2), len(2), unused(2), attributes */
        size_t o = 8;
        while (o + 4 <= n) {
            uint16_t id = get16(b, o);
            uint16_t vlen = get16(b, o + 2);
            if (o + 4 + vlen > n)
                break;
            if (id == 5 && vlen == 4) {
                printf("server: spot %d,%d\n", (int16_t)get16(b, o + 4),
                       (int16_t)get16(b, o + 6));
                fflush(stdout);
            }
            o += 4 + vlen + pad4(vlen);
        }
        uint8_t r[4];
        put16(r, 0, im_id);
        put16(r, 2, ic_id);
        reply(XIM_SET_IC_VALUES_REPLY, r, 4);
        break;
    }
    case XIM_SET_IC_FOCUS:
        printf("server: focus\n");
        fflush(stdout);
        break;
    case XIM_UNSET_IC_FOCUS:
        printf("server: unfocus\n");
        fflush(stdout);
        break;
    case XIM_RESET_IC: {
        uint8_t r[8];
        put16(r, 0, im_id);
        put16(r, 2, ic_id);
        put16(r, 4, 0);
        reply(XIM_RESET_IC_REPLY, r, 8);
        break;
    }
    case XIM_FORWARD_EVENT:
        handle_forward(b, n);
        break;
    case XIM_PREEDIT_START_REPLY:
    case XIM_PREEDIT_CARET_REPLY:
    case XIM_SYNC:
        break; /* the client's answers: absorbed */
    case XIM_DESTROY_IC: {
        uint8_t r[4];
        put16(r, 0, im_id);
        put16(r, 2, ic_id);
        reply(XIM_DESTROY_IC_REPLY, r, 4);
        printf("server: destroy_ic\n");
        fflush(stdout);
        break;
    }
    case XIM_CLOSE: {
        uint8_t r[4];
        put16(r, 0, im_id);
        reply(XIM_CLOSE_REPLY, r, 4);
        printf("server: close\n");
        fflush(stdout);
        break;
    }
    case XIM_DISCONNECT: {
        reply(XIM_DISCONNECT_REPLY, NULL, 0);
        printf("server: disconnected\n");
        fflush(stdout);
        exit(0);
    }
    default:
        break;
    }
}

/* the inline-chunk reassembly of client packets */
static uint8_t chunk[20 * 16];
static size_t chunk_len;

static void deliver(xcb_generic_event_t *ev)
{
    if (!ev)
        return;
    unsigned kind = ev->response_type & 127;
    if (kind == XCB_SELECTION_REQUEST) {
        xcb_selection_request_event_t *s = (void *)ev;
            if (s->selection == server_atom && s->target == intern("TRANSPORT")) {
            const char *t = "@transport=X/0/1";
            xcb_change_property(c, XCB_PROP_MODE_REPLACE, s->requestor,
                                s->property, XCB_ATOM_STRING, 8,
                                (uint32_t)strlen(t), t);
        }
        xcb_selection_notify_event_t notify;
        memset(&notify, 0, sizeof notify);
        notify.response_type = XCB_SELECTION_NOTIFY;
        notify.requestor = s->requestor;
        notify.selection = s->selection;
        notify.target = s->target;
        notify.property = s->property;
        notify.time = s->time;
        xcb_send_event(c, 0, s->requestor, 0, (const char *)&notify);
        xcb_flush(c);
        return;
    }
    if (kind != XCB_CLIENT_MESSAGE)
        return;
    xcb_client_message_event_t *m = (void *)ev;
    if (m->type == xconnect && m->format == 32) {
        /* the _XIM_XCONNECT handshake: answer with our comm window;
         * l[0] is the client's comm window — remember it now, the
         * CONNECT_REPLY already goes there */
        client_win = m->data.data32[0];
        xcb_client_message_event_t out;
        memset(&out, 0, sizeof out);
        out.response_type = XCB_CLIENT_MESSAGE;
        out.format = 32;
        out.window = m->data.data32[0]; /* the client's window */
        out.type = xconnect;
        out.data.data32[0] = comm;
        out.data.data32[1] = 0; /* major 0, minor 1: all inline */
        out.data.data32[2] = 1;
        xcb_send_event(c, 0, m->data.data32[0], 0, (const char *)&out);
        xcb_flush(c);
        return;
    }
    if (m->type == proto && m->format == 32) {
        xcb_get_property_cookie_t ck = xcb_get_property(
            c, 1, comm, m->data.data32[1], XCB_GET_PROPERTY_TYPE_ANY, 0,
            64 * 1024);
        xcb_get_property_reply_t *r =
            xcb_get_property_reply(c, ck, NULL);
        if (r) {
            if (r->value_len)
                packet(xcb_get_property_value(r),
                       xcb_get_property_value_length(r));
            free(r);
        }
        return;
    }
    if (m->type == proto && m->format == 8) {
        if (chunk_len + 20 <= sizeof chunk)
            memcpy(chunk + chunk_len, m->data.data8, 20);
        chunk_len += 20;
        if (chunk_len >= 4) {
            size_t real = 4u + 4u * get16(chunk, 2);
            if (real > chunk_len)
                real = chunk_len;
            packet(chunk, real);
        }
        chunk_len = 0;
        return;
    }
    if (m->type == moredata && m->format == 8) {
        if (chunk_len + 20 <= sizeof chunk)
            memcpy(chunk + chunk_len, m->data.data8, 20);
        chunk_len += 20;
    }
}

int main(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 60;
    c = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(c))
        return 2;
    setup = xcb_get_setup(c);
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(setup);
    root = it.data->root;
    {
        xcb_get_keyboard_mapping_cookie_t ck =
            xcb_get_keyboard_mapping(c, setup->min_keycode,
                                     setup->max_keycode
                                         - setup->min_keycode + 1);
        keymap = xcb_get_keyboard_mapping_reply(c, ck, NULL);
    }
    proto = intern("_XIM_PROTOCOL");
    xconnect = intern("_XIM_XCONNECT");
    moredata = intern("_XIM_MOREDATA");
    server_atom = intern("@server=FDKTest");
    xcb_atom_t servers = intern("XIM_SERVERS");
    comm = xcb_generate_id(c);
    xcb_create_window(c, XCB_COPY_FROM_PARENT, comm, root, 0, 0, 1, 1, 0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT,
                      0, NULL);
    /* register in the server directory and own the selection */
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, root, servers,
                        XCB_ATOM_ATOM, 32, 1, &server_atom);
    xcb_set_selection_owner(c, comm, server_atom, XCB_CURRENT_TIME);
    xcb_flush(c);
    printf("server: ready\n");
    fflush(stdout);

    time_t deadline = time(NULL) + seconds;
    while (time(NULL) < deadline) {
        xcb_generic_event_t *ev;
        while ((ev = xcb_poll_for_event(c))) {
            deliver(ev);
            free(ev);
        }
        struct pollfd p = { xcb_get_file_descriptor(c), POLLIN, 0 };
        poll(&p, 1, 200);
    }
    return 0;
}
