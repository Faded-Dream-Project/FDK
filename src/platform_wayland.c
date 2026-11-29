/*
 * FDK — Wayland backend, raw wire protocol. No libwayland-client, no
 * wayland-scanner, no generated code: FDK encodes and decodes every message
 * itself over a UNIX socket. This is the "zero dependencies" half of the
 * toolkit — on Wayland, FDK needs nothing but libc.
 *
 * Wire format (verified against the reference implementation with
 * tools/wire_check.py): every message starts with two u32 words — the
 * object id, then (message size << 16) | opcode — followed by the arguments
 * in declaration order: u32/i32, fixed (i32 = value * 256), counted strings
 * (u32 length incl. NUL, bytes, NUL, zero-pad to 4), arrays (u32 length,
 * bytes, pad), and fds, which travel as SCM_RIGHTS ancillary data attached
 * to the byte position of the message that carries them. Because of that
 * position rule, a message that carries an fd is always flushed as its own
 * sendmsg() (see wl_flush / wl_send).
 *
 * Objects used (Phase 1): wl_display, wl_registry, wl_compositor (v4 cap),
 * wl_shm + pools/buffers, xdg_wm_base / xdg_surface / xdg_toplevel, wl_seat
 * with pointer + keyboard. Buffers are double-buffered ARGB8888 in a shared
 * memfd pool; presentation follows the xdg-shell rules: initial commit with
 * no buffer, wait for configure, ack_configure, then attach/damage/commit.
 */
#include "fdk_internal.h"

#ifdef FDK_HAVE_WAYLAND

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* ------------------------------------------------------------- opcodes --- */

enum {
    WL_DISPLAY_SYNC = 0,
    WL_DISPLAY_GET_REGISTRY = 1,
};
enum {
    WL_DISPLAY_ERROR = 0,
    WL_DISPLAY_DELETE_ID = 1,
};
enum { WL_REGISTRY_BIND = 0 };
enum {
    WL_REGISTRY_GLOBAL = 0,
    WL_REGISTRY_GLOBAL_REMOVE = 1,
};
enum { WL_COMPOSITOR_CREATE_SURFACE = 0 };
enum { WL_SHM_CREATE_POOL = 0 };
enum {
    WL_SHM_POOL_CREATE_BUFFER = 0,
    WL_SHM_POOL_DESTROY = 1,
};
enum {
    WL_BUFFER_DESTROY = 0,
    WL_BUFFER_RELEASE = 0,
};
enum {
    WL_SURFACE_DESTROY = 0,
    WL_SURFACE_ATTACH = 1,
    WL_SURFACE_DAMAGE = 2,
    WL_SURFACE_FRAME = 4,
    WL_SURFACE_COMMIT = 7,
};
enum {
    WL_SEAT_GET_POINTER = 0,
    WL_SEAT_GET_KEYBOARD = 1,
};
enum {
    WL_SEAT_NAME = 0,
    WL_SEAT_CAPABILITIES = 1,
};
enum {
    WL_POINTER_ENTER = 0,
    WL_POINTER_LEAVE = 1,
    WL_POINTER_MOTION = 2,
    WL_POINTER_BUTTON = 3,
};
enum {
    WL_KEYBOARD_KEYMAP = 0,
    WL_KEYBOARD_ENTER = 1,
    WL_KEYBOARD_LEAVE = 2,
    WL_KEYBOARD_KEY = 3,
};
enum { WL_CALLBACK_DONE = 0 };
enum {
    XDG_WM_BASE_GET_XDG_SURFACE = 2,
    XDG_WM_BASE_PING = 3,
    XDG_WM_BASE_PONG = 4,
};
enum { XDG_WM_BASE_EVENT_PING = 0 };
enum {
    XDG_SURFACE_DESTROY = 0,
    XDG_SURFACE_GET_TOPLEVEL = 1,
    XDG_SURFACE_ACK_CONFIGURE = 4,
};
enum { XDG_SURFACE_EVENT_CONFIGURE = 0 };
enum {
    XDG_TOPLEVEL_DESTROY = 0,
    XDG_TOPLEVEL_SET_TITLE = 2,
    XDG_TOPLEVEL_SET_APP_ID = 3,
    XDG_TOPLEVEL_SET_MIN_SIZE = 8,
};
enum {
    XDG_TOPLEVEL_EVENT_CONFIGURE = 0,
    XDG_TOPLEVEL_EVENT_CLOSE = 1,
};

#define WL_SHM_ARGB8888 0
#define WL_BTN_LEFT 0x110u
#define WL_BTN_RIGHT 0x111u
#define WL_BTN_MIDDLE 0x112u

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001u
#endif

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define WL_HOST_LE 1
#endif

/* ----------------------------------------------------------- connection --- */

#define WL_WBUF_CAP 16384
#define WL_MSG_CAP 1024 /* single-request scratch, strings are capped */
#define WL_FDS_IN_MAX 8

typedef struct {
    int fd;
    uint32_t next_id; /* client-allocated ids, monotonic from 2 */
    uint8_t *rbuf;   /* received bytes awaiting parse */
    size_t rlen, rcap;
    uint8_t wbuf[WL_WBUF_CAP];
    size_t wlen;
    int pending_fd; /* fd that must ride with the first bytes of wbuf */
    int fds_in[WL_FDS_IN_MAX];
    int nfds_in;
} wl_conn;

typedef struct wl_window wl_window; /* defined below */

static struct {
    wl_conn conn;
    uint32_t registry, compositor, shm, wm_base, seat, pointer, keyboard;
    bool have_compositor, have_shm, have_wm_base, have_seat;
    uint32_t sync_cb; /* id of the sync callback we are waiting on */
    bool sync_done;
    bool fatal;
    fdk_window *ptr_focus, *kbd_focus;
    int ptr_x, ptr_y; /* last known pointer position (surface-relative) */
} wl;

static uint32_t new_id(void)
{
    return wl.conn.next_id++;
}

/* ------------------------------------------------------ message writing --- */

typedef struct {
    uint8_t buf[WL_MSG_CAP];
    size_t len; /* includes the 8-byte header */
    uint32_t opcode;
} wl_msg;

static void msg_begin(wl_msg *m, uint32_t id, uint32_t opcode)
{
    m->len = 0;
    m->opcode = opcode;
    uint32_t zero = 0;
    memcpy(m->buf + m->len, &id, 4);
    m->len += 4;
    memcpy(m->buf + m->len, &zero, 4); /* size word patched by msg_send */
    m->len += 4;
}

static void msg_u32(wl_msg *m, uint32_t v)
{
    memcpy(m->buf + m->len, &v, 4);
    m->len += 4;
}

static void msg_i32(wl_msg *m, int32_t v)
{
    memcpy(m->buf + m->len, &v, 4);
    m->len += 4;
}

static void msg_string(wl_msg *m, const char *s)
{
    /* cap: keep every request well below WL_MSG_CAP */
    size_t n = strlen(s);
    if (n > 255)
        n = 255;
    msg_u32(m, (uint32_t)(n + 1)); /* length includes the NUL */
    memcpy(m->buf + m->len, s, n);
    m->len += n;
    m->buf[m->len++] = '\0';
    while (m->len & 3u)
        m->buf[m->len++] = '\0';
}

static void wl_fatal(const char *fmt, ...)
{
    if (wl.fatal)
        return;
    wl.fatal = true;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    for (fdk_window *w = fdk__window_list; w; w = w->next) {
        w->should_close = true;
        fdk_event ev = { .type = FDK_EVENT_WINDOW_CLOSE, .window = w };
        fdk__push_event(&ev);
    }
}

static void wl_flush(wl_conn *c)
{
    while (c->wlen > 0) {
        struct iovec iov = { c->wbuf, c->wlen };
        char cbuf[CMSG_SPACE(sizeof(int))] = { 0 };
        struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
        if (c->pending_fd >= 0) {
            msg.msg_control = cbuf;
            msg.msg_controllen = sizeof(cbuf);
            struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
            cm->cmsg_level = SOL_SOCKET;
            cm->cmsg_type = SCM_RIGHTS;
            cm->cmsg_len = CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(cm), &c->pending_fd, sizeof(int));
        }
        ssize_t n = sendmsg(c->fd, &msg, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return; /* POLLOUT will wake us */
            wl_fatal("wayland: sendmsg failed: %s", strerror(errno));
            return;
        }
        c->pending_fd = -1;
        c->wlen -= (size_t)n;
        if (c->wlen > 0)
            memmove(c->wbuf, c->wbuf + n, c->wlen);
    }
}

static void wl_send(const uint8_t *data, size_t len, int fd)
{
    wl_conn *c = &wl.conn;
    if (fd >= 0) {
        /* Ancillary fds attach to the first byte of the next sendmsg, so an
         * fd-carrying message must start a sendmsg of its own: flush first. */
        wl_flush(c);
        if (c->wlen > 0) {
            wl_fatal("wayland: socket congested, dropping fd message");
            close(fd);
            return;
        }
    }
    if (c->wlen + len > sizeof(c->wbuf)) {
        wl_flush(c);
        if (c->wlen + len > sizeof(c->wbuf)) {
            wl_fatal("wayland: request too large (%zu bytes)", len);
            return;
        }
    }
    memcpy(c->wbuf + c->wlen, data, len);
    c->wlen += len;
    if (fd >= 0)
        c->pending_fd = fd;
}

static void msg_send(wl_msg *m, int fd)
{
    uint32_t w2 = ((uint32_t)m->len << 16) | m->opcode;
    memcpy(m->buf + 4, &w2, 4);
    wl_send(m->buf, m->len, fd);
}

/* ---------------------------------------------------------- arg reading --- */

typedef struct {
    const uint8_t *p;
    size_t len;
    size_t off;
} wl_args;

static bool args_u32(wl_args *a, uint32_t *out)
{
    if (a->off + 4 > a->len)
        return false;
    memcpy(out, a->p + a->off, 4);
    a->off += 4;
    return true;
}

static bool args_i32(wl_args *a, int32_t *out)
{
    return args_u32(a, (uint32_t *)out);
}

static bool args_fixed(wl_args *a, double *out)
{
    int32_t raw;
    if (!args_i32(a, &raw))
        return false;
    *out = (double)raw / 256.0;
    return true;
}

static bool args_string(wl_args *a, char *out, size_t out_cap)
{
    uint32_t n;
    if (!args_u32(a, &n) || n == 0 || a->off + n > a->len)
        return false;
    size_t copy = n - 1 < out_cap - 1 ? n - 1 : out_cap - 1;
    memcpy(out, a->p + a->off, copy);
    out[copy] = '\0';
    a->off += (n + 3u) & ~3u;
    return true;
}

static int take_fd(void)
{
    if (wl.conn.nfds_in == 0)
        return -1;
    int fd = wl.conn.fds_in[0];
    memmove(wl.conn.fds_in, wl.conn.fds_in + 1,
            (size_t)(wl.conn.nfds_in - 1) * sizeof(int));
    wl.conn.nfds_in--;
    return fd;
}

/* ------------------------------------------------------------- windows ---- */

#define WL_BUFFERS 2
#define WL_RETIRED_MAX 16

struct wl_window {
    uint32_t surface, xdg_surface, toplevel;
    bool configured;          /* first xdg_surface.configure received */
    int pending_w, pending_h; /* from xdg_toplevel.configure */
    uint32_t pool_id;
    int pool_fd;
    void *pool_mem;
    size_t pool_size;
    struct {
        uint32_t id;
        bool busy;
    } bufs[WL_BUFFERS];
    uint32_t frame_cb; /* 0 = none pending */
    uint32_t retired[WL_RETIRED_MAX]; /* destroyed on release */
    int nretired;
};

static wl_window *wl_state(fdk_window *win)
{
    return win->backend;
}

static fdk_window *find_by_surface(uint32_t surface)
{
    for (fdk_window *w = fdk__window_list; w; w = w->next)
        if (wl_state(w)->surface == surface)
            return w;
    return NULL;
}

static void push_event(fdk_window *win, fdk_event_type type)
{
    fdk_event ev = { .type = type, .window = win };
    fdk__push_event(&ev);
}

static void retire_buffer(wl_window *st, uint32_t id)
{
    if (st->nretired == WL_RETIRED_MAX)
        return; /* leak the id rather than the protocol; ids never reused */
    st->retired[st->nretired++] = id;
}

static void destroy_buffer(uint32_t id)
{
    wl_msg m;
    msg_begin(&m, id, WL_BUFFER_DESTROY);
    msg_send(&m, -1);
}

static void create_pool(fdk_window *win, int w, int h)
{
    wl_window *st = wl_state(win);
    size_t bufbytes = (size_t)w * 4u * (size_t)h;
    size_t pool_size = bufbytes * WL_BUFFERS;

    int fd = memfd_create("fdk-shm", MFD_CLOEXEC);
    if (fd < 0) {
        wl_fatal("wayland: memfd_create failed: %s", strerror(errno));
        return;
    }
    if (ftruncate(fd, (off_t)pool_size) != 0) {
        wl_fatal("wayland: ftruncate failed: %s", strerror(errno));
        close(fd);
        return;
    }
    void *mem = mmap(NULL, pool_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        wl_fatal("wayland: mmap failed: %s", strerror(errno));
        close(fd);
        return;
    }

    st->pool_id = new_id();
    st->pool_fd = fd;
    st->pool_mem = mem;
    st->pool_size = pool_size;

    wl_msg m;
    msg_begin(&m, wl.shm, WL_SHM_CREATE_POOL);
    msg_u32(&m, st->pool_id); /* new_id */
    msg_i32(&m, (int32_t)pool_size);
    msg_send(&m, fd);

    for (int i = 0; i < WL_BUFFERS; i++) {
        st->bufs[i].id = new_id();
        st->bufs[i].busy = false;
        msg_begin(&m, st->pool_id, WL_SHM_POOL_CREATE_BUFFER);
        msg_u32(&m, st->bufs[i].id); /* new_id */
        msg_i32(&m, (int32_t)(bufbytes * (size_t)i)); /* offset */
        msg_i32(&m, w);
        msg_i32(&m, h);
        msg_i32(&m, (int32_t)(w * 4)); /* stride */
        msg_u32(&m, WL_SHM_ARGB8888);
        msg_send(&m, -1);
    }
}

static void destroy_pool(wl_window *st)
{
    if (!st->pool_mem)
        return;
    for (int i = 0; i < WL_BUFFERS; i++) {
        if (st->bufs[i].id == 0)
            continue;
        if (st->bufs[i].busy)
            retire_buffer(st, st->bufs[i].id);
        else
            destroy_buffer(st->bufs[i].id);
        st->bufs[i].id = 0;
        st->bufs[i].busy = false;
    }
    wl_msg m;
    msg_begin(&m, st->pool_id, WL_SHM_POOL_DESTROY);
    msg_send(&m, -1);
    st->pool_id = 0;
    munmap(st->pool_mem, st->pool_size);
    close(st->pool_fd);
    st->pool_mem = NULL;
    st->pool_fd = -1;
    st->pool_size = 0;
}

static void apply_configure(fdk_window *win, uint32_t serial)
{
    wl_window *st = wl_state(win);

    /* ack before the next commit, per xdg_surface rules */
    wl_msg m;
    msg_begin(&m, st->xdg_surface, XDG_SURFACE_ACK_CONFIGURE);
    msg_u32(&m, serial);
    msg_send(&m, -1);

    int nw = st->pending_w > 0 ? st->pending_w : win->canvas.w;
    int nh = st->pending_h > 0 ? st->pending_h : win->canvas.h;
    st->pending_w = st->pending_h = 0;

    bool size_changed = (nw != win->canvas.w || nh != win->canvas.h);
    bool first = !st->configured;
    st->configured = true;

    if (first || size_changed || !st->pool_mem) {
        destroy_pool(st);
        /* fdk__window_resized pushes FDK_EVENT_WINDOW_RESIZE itself when
         * the size actually changes */
        if (fdk__window_resized(win, nw, nh) != 0) {
            wl_fatal("wayland: canvas resize failed: %s", fdk_last_error());
            return;
        }
        create_pool(win, nw, nh);
    }
    push_event(win, FDK_EVENT_WINDOW_EXPOSE);
    wl_flush(&wl.conn);
}

/* ----------------------------------------------------------- key table ----
 * wl_keyboard.key delivers raw Linux evdev keycodes (the +8 offset is an
 * xkb convention applied client-side, not on the wire). Until Phase 2 ships
 * a real keymap compiler, this is the base US layout, unshifted.
 */
typedef struct {
    uint16_t code;
    uint32_t sym;
    uint32_t cp;
} wl_key_entry;

static const wl_key_entry wl_keys[] = {
    { 1, FDK_KEY_ESCAPE, 0 },        { 2, FDK_KEY_NONE, '1' },
    { 3, FDK_KEY_NONE, '2' },       { 4, FDK_KEY_NONE, '3' },
    { 5, FDK_KEY_NONE, '4' },       { 6, FDK_KEY_NONE, '5' },
    { 7, FDK_KEY_NONE, '6' },       { 8, FDK_KEY_NONE, '7' },
    { 9, FDK_KEY_NONE, '8' },       { 10, FDK_KEY_NONE, '9' },
    { 11, FDK_KEY_NONE, '0' },      { 12, FDK_KEY_NONE, '-' },
    { 13, FDK_KEY_NONE, '=' },      { 14, FDK_KEY_BACKSPACE, 0 },
    { 15, FDK_KEY_TAB, 0 },         { 16, FDK_KEY_NONE, 'q' },
    { 17, FDK_KEY_NONE, 'w' },      { 18, FDK_KEY_NONE, 'e' },
    { 19, FDK_KEY_NONE, 'r' },      { 20, FDK_KEY_NONE, 't' },
    { 21, FDK_KEY_NONE, 'y' },      { 22, FDK_KEY_NONE, 'u' },
    { 23, FDK_KEY_NONE, 'i' },      { 24, FDK_KEY_NONE, 'o' },
    { 25, FDK_KEY_NONE, 'p' },      { 26, FDK_KEY_NONE, '[' },
    { 27, FDK_KEY_NONE, ']' },      { 28, FDK_KEY_ENTER, 0 },
    { 29, FDK_KEY_NONE, 0 },        { 30, FDK_KEY_NONE, 'a' },
    { 31, FDK_KEY_NONE, 's' },      { 32, FDK_KEY_NONE, 'd' },
    { 33, FDK_KEY_NONE, 'f' },      { 34, FDK_KEY_NONE, 'g' },
    { 35, FDK_KEY_NONE, 'h' },      { 36, FDK_KEY_NONE, 'j' },
    { 37, FDK_KEY_NONE, 'k' },      { 38, FDK_KEY_NONE, 'l' },
    { 39, FDK_KEY_NONE, ';' },      { 40, FDK_KEY_NONE, '\'' },
    { 41, FDK_KEY_NONE, '`' },      { 43, FDK_KEY_NONE, '\\' },
    { 44, FDK_KEY_NONE, 'z' },      { 45, FDK_KEY_NONE, 'x' },
    { 46, FDK_KEY_NONE, 'c' },      { 47, FDK_KEY_NONE, 'v' },
    { 48, FDK_KEY_NONE, 'b' },      { 49, FDK_KEY_NONE, 'n' },
    { 50, FDK_KEY_NONE, 'm' },      { 51, FDK_KEY_NONE, ',' },
    { 52, FDK_KEY_NONE, '.' },      { 53, FDK_KEY_NONE, '/' },
    { 57, FDK_KEY_SPACE, ' ' },     { 59, FDK_KEY_F1, 0 },
    { 60, FDK_KEY_F2, 0 },          { 61, FDK_KEY_F3, 0 },
    { 62, FDK_KEY_F4, 0 },          { 63, FDK_KEY_F5, 0 },
    { 64, FDK_KEY_F6, 0 },          { 65, FDK_KEY_F7, 0 },
    { 66, FDK_KEY_F8, 0 },          { 67, FDK_KEY_F9, 0 },
    { 68, FDK_KEY_F10, 0 },         { 87, FDK_KEY_F11, 0 },
    { 88, FDK_KEY_F12, 0 },         { 102, FDK_KEY_HOME, 0 },
    { 103, FDK_KEY_UP, 0 },         { 104, FDK_KEY_PAGE_UP, 0 },
    { 105, FDK_KEY_LEFT, 0 },       { 106, FDK_KEY_RIGHT, 0 },
    { 107, FDK_KEY_END, 0 },        { 108, FDK_KEY_DOWN, 0 },
    { 109, FDK_KEY_PAGE_DOWN, 0 },  { 110, FDK_KEY_DELETE, 0 },
};

static void handle_key(fdk_window *win, uint32_t key, uint32_t state)
{
    fdk_event ev = { .type = FDK_EVENT_KEY, .window = win };
    ev.as.key.sym = FDK_KEY_NONE;
    ev.as.key.codepoint = 0;
    ev.as.key.down = (state == 1);
    for (size_t i = 0; i < sizeof(wl_keys) / sizeof(wl_keys[0]); i++) {
        if (wl_keys[i].code == key) {
            ev.as.key.sym = wl_keys[i].sym;
            ev.as.key.codepoint = wl_keys[i].cp;
            break;
        }
    }
    fdk__push_event(&ev);
}

static int normalize_button(uint32_t wl_button)
{
    if (wl_button == WL_BTN_LEFT)
        return FDK_BUTTON_LEFT;
    if (wl_button == WL_BTN_MIDDLE)
        return FDK_BUTTON_MIDDLE;
    if (wl_button == WL_BTN_RIGHT)
        return FDK_BUTTON_RIGHT;
    return (int)wl_button; /* pass exotic codes through */
}

/* ------------------------------------------------------- event dispatch --- */

static void handle_event(uint32_t id, uint32_t opcode, const uint8_t *p,
                         size_t len)
{
    wl_args a = { p, len, 0 };

    if (id == 1) { /* wl_display */
        if (opcode == WL_DISPLAY_ERROR) {
            char msg[256] = "?";
            uint32_t obj = 0;
            args_u32(&a, &obj);
            (void)args_string(&a, msg, sizeof(msg));
            wl_fatal("wayland: protocol error on object %u: %s", obj, msg);
        }
        /* delete_id: our ids are never reused, nothing to do */
        return;
    }
    if (id == wl.registry) {
        if (opcode == WL_REGISTRY_GLOBAL) {
            uint32_t name, version;
            char iface[64];
            if (!args_u32(&a, &name) || !args_string(&a, iface, sizeof(iface)) ||
                !args_u32(&a, &version))
                return;
            uint32_t bind_id = 0, bind_version = 0;
            if (strcmp(iface, "wl_compositor") == 0 && !wl.compositor) {
                bind_id = wl.compositor = new_id();
                bind_version = version < 4 ? version : 4;
                wl.have_compositor = true;
            } else if (strcmp(iface, "wl_shm") == 0 && !wl.shm) {
                bind_id = wl.shm = new_id();
                bind_version = 1;
                wl.have_shm = true;
            } else if (strcmp(iface, "xdg_wm_base") == 0 && !wl.wm_base) {
                bind_id = wl.wm_base = new_id();
                bind_version = 1;
                wl.have_wm_base = true;
            } else if (strcmp(iface, "wl_seat") == 0 && !wl.seat) {
                bind_id = wl.seat = new_id();
                bind_version = 1;
                wl.have_seat = true;
            }
            if (bind_id) {
                wl_msg m;
                msg_begin(&m, wl.registry, WL_REGISTRY_BIND);
                msg_u32(&m, name);
                msg_string(&m, iface);
                msg_u32(&m, bind_version);
                msg_u32(&m, bind_id);
                msg_send(&m, -1);
            }
        }
        return;
    }
    if (id == wl.seat) {
        if (opcode == WL_SEAT_CAPABILITIES) {
            uint32_t caps = 0;
            args_u32(&a, &caps);
            if ((caps & 1u) && !wl.pointer) {
                wl.pointer = new_id();
                wl_msg m;
                msg_begin(&m, wl.seat, WL_SEAT_GET_POINTER);
                msg_u32(&m, wl.pointer);
                msg_send(&m, -1);
            }
            if ((caps & 2u) && !wl.keyboard) {
                wl.keyboard = new_id();
                wl_msg m;
                msg_begin(&m, wl.seat, WL_SEAT_GET_KEYBOARD);
                msg_u32(&m, wl.keyboard);
                msg_send(&m, -1);
            }
            wl_flush(&wl.conn);
        }
        return;
    }
    if (id == wl.pointer) {
        if (opcode == WL_POINTER_ENTER) {
            uint32_t serial = 0, surface = 0;
            double sx = 0.0, sy = 0.0;
            args_u32(&a, &serial);
            args_u32(&a, &surface);
            args_fixed(&a, &sx);
            args_fixed(&a, &sy);
            fdk_window *win = find_by_surface(surface);
            wl.ptr_focus = win;
            if (win) {
                wl.ptr_x = (int)sx;
                wl.ptr_y = (int)sy;
                fdk_event ev = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
                ev.as.motion.x = wl.ptr_x;
                ev.as.motion.y = wl.ptr_y;
                fdk__push_event(&ev);
            }
        } else if (opcode == WL_POINTER_LEAVE) {
            wl.ptr_focus = NULL;
        } else if (opcode == WL_POINTER_MOTION) {
            double sx = 0.0, sy = 0.0;
            (void)args_u32(&a, &(uint32_t){ 0 }); /* time */
            args_fixed(&a, &sx);
            args_fixed(&a, &sy);
            if (wl.ptr_focus) {
                wl.ptr_x = (int)sx;
                wl.ptr_y = (int)sy;
                fdk_event ev = { .type = FDK_EVENT_POINTER_MOTION,
                                 .window = wl.ptr_focus };
                ev.as.motion.x = wl.ptr_x;
                ev.as.motion.y = wl.ptr_y;
                fdk__push_event(&ev);
            }
        } else if (opcode == WL_POINTER_BUTTON) {
            uint32_t serial = 0, time = 0, button = 0, state = 0;
            args_u32(&a, &serial);
            args_u32(&a, &time);
            args_u32(&a, &button);
            args_u32(&a, &state);
            if (wl.ptr_focus) {
                fdk_event ev = { .type = FDK_EVENT_POINTER_BUTTON,
                                 .window = wl.ptr_focus };
                ev.as.button.button = normalize_button(button);
                ev.as.button.down = (state == 1);
                ev.as.button.x = wl.ptr_x; /* last known position */
                ev.as.button.y = wl.ptr_y;
                fdk__push_event(&ev);
            }
        }
        return;
    }
    if (id == wl.keyboard) {
        if (opcode == WL_KEYBOARD_KEYMAP) {
            /* fd arrives via SCM_RIGHTS; Phase 1 uses the built-in base
             * table, so close it. Real keymaps land in Phase 2. */
            int fd = take_fd();
            if (fd >= 0)
                close(fd);
        } else if (opcode == WL_KEYBOARD_ENTER) {
            uint32_t serial = 0, surface = 0;
            args_u32(&a, &serial);
            args_u32(&a, &surface);
            wl.kbd_focus = find_by_surface(surface);
        } else if (opcode == WL_KEYBOARD_LEAVE) {
            wl.kbd_focus = NULL;
        } else if (opcode == WL_KEYBOARD_KEY) {
            uint32_t serial = 0, time = 0, key = 0, state = 0;
            args_u32(&a, &serial);
            args_u32(&a, &time);
            args_u32(&a, &key);
            args_u32(&a, &state);
            if (wl.kbd_focus)
                handle_key(wl.kbd_focus, key, state);
        }
        return;
    }
    if (id == wl.sync_cb && wl.sync_cb) {
        if (opcode == WL_CALLBACK_DONE)
            wl.sync_done = true;
        return;
    }
    if (id == wl.wm_base) {
        if (opcode == XDG_WM_BASE_EVENT_PING) {
            uint32_t serial = 0;
            args_u32(&a, &serial);
            wl_msg m;
            msg_begin(&m, wl.wm_base, XDG_WM_BASE_PONG);
            msg_u32(&m, serial);
            msg_send(&m, -1);
            wl_flush(&wl.conn);
        }
        return;
    }

    /* per-window objects */
    for (fdk_window *win = fdk__window_list; win; win = win->next) {
        wl_window *st = wl_state(win);
        if (id == st->surface || id == st->xdg_surface ||
            id == st->toplevel) {
            if (id == st->xdg_surface && opcode == XDG_SURFACE_EVENT_CONFIGURE) {
                uint32_t serial = 0;
                args_u32(&a, &serial);
                apply_configure(win, serial);
            } else if (id == st->toplevel &&
                       opcode == XDG_TOPLEVEL_EVENT_CONFIGURE) {
                int32_t w = 0, h = 0;
                args_i32(&a, &w);
                args_i32(&a, &h);
                if (w > 0)
                    st->pending_w = w;
                if (h > 0)
                    st->pending_h = h;
            } else if (id == st->toplevel &&
                       opcode == XDG_TOPLEVEL_EVENT_CLOSE) {
                win->should_close = true;
                push_event(win, FDK_EVENT_WINDOW_CLOSE);
            }
            return;
        }
        if (id == st->frame_cb) {
            st->frame_cb = 0;
            return;
        }
        for (int i = 0; i < WL_BUFFERS; i++) {
            if (st->bufs[i].id && id == st->bufs[i].id) {
                if (opcode == WL_BUFFER_RELEASE)
                    st->bufs[i].busy = false;
                return;
            }
        }
        for (int i = 0; i < st->nretired; i++) {
            if (st->retired[i] == id) {
                if (opcode == WL_BUFFER_RELEASE) {
                    destroy_buffer(id);
                    memmove(&st->retired[i], &st->retired[i + 1],
                            (size_t)(st->nretired - i - 1) * sizeof(uint32_t));
                    st->nretired--;
                }
                return;
            }
        }
    }
}

/* ----------------------------------------------------------- socket read --- */

static bool conn_parse(void)
{
    bool handled = false;
    for (;;) {
        if (wl.conn.rlen < 8)
            break;
        uint32_t id, w2;
        memcpy(&id, wl.conn.rbuf, 4);
        memcpy(&w2, wl.conn.rbuf + 4, 4);
        uint32_t size = w2 >> 16;
        if (size < 8) {
            wl_fatal("wayland: malformed message size %u", size);
            break;
        }
        if (wl.conn.rlen < size)
            break; /* need more bytes */
        handle_event(id, w2 & 0xffffu, wl.conn.rbuf + 8, size - 8);
        memmove(wl.conn.rbuf, wl.conn.rbuf + size, wl.conn.rlen - size);
        wl.conn.rlen -= size;
        handled = true;
        if (wl.fatal)
            break;
    }
    return handled;
}

static int conn_read(void)
{
    if (wl.conn.rlen + 4096 > wl.conn.rcap) {
        size_t cap = wl.conn.rcap ? wl.conn.rcap * 2 : 16384;
        while (cap < wl.conn.rlen + 4096)
            cap *= 2;
        uint8_t *buf = realloc(wl.conn.rbuf, cap);
        if (!buf) {
            wl_fatal("wayland: out of memory");
            return -1;
        }
        wl.conn.rbuf = buf;
        wl.conn.rcap = cap;
    }
    struct iovec iov = { wl.conn.rbuf + wl.conn.rlen,
                         wl.conn.rcap - wl.conn.rlen };
    char cbuf[CMSG_SPACE(sizeof(int) * WL_FDS_IN_MAX)] = { 0 };
    struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
    msg.msg_control = cbuf;
    msg.msg_controllen = sizeof(cbuf);

    ssize_t n = recvmsg(wl.conn.fd, &msg, MSG_CMSG_CLOEXEC);
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
            return 0;
        wl_fatal("wayland: recvmsg failed: %s", strerror(errno));
        return -1;
    }
    if (n == 0) {
        wl_fatal("wayland: compositor closed the connection");
        return -1;
    }
    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm;
         cm = CMSG_NXTHDR(&msg, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
            int nfds = (int)((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            int *fds = (int *)CMSG_DATA(cm);
            for (int i = 0; i < nfds; i++) {
                if (wl.conn.nfds_in < WL_FDS_IN_MAX)
                    wl.conn.fds_in[wl.conn.nfds_in++] = fds[i];
                else
                    close(fds[i]);
            }
        }
    }
    wl.conn.rlen += (size_t)n;
    return (int)n;
}

static void wl_pump(int timeout_ms)
{
    if (wl.fatal)
        return;
    if (conn_parse())
        return;
    wl_flush(&wl.conn);

    struct pollfd pfd = { .fd = wl.conn.fd, .events = POLLIN };
    if (wl.conn.wlen > 0)
        pfd.events |= POLLOUT;
    int rc = poll(&pfd, 1, timeout_ms < 0 ? -1 : timeout_ms);
    if (rc < 0) {
        if (errno != EINTR)
            wl_fatal("wayland: poll failed: %s", strerror(errno));
        return;
    }
    if (rc == 0)
        return; /* timeout */
    if (pfd.revents & (POLLIN | POLLHUP | POLLERR)) {
        if (conn_read() < 0)
            return;
        conn_parse();
    }
    if (pfd.revents & POLLOUT)
        wl_flush(&wl.conn);
}

/* ------------------------------------------------------------ roundtrip --- */

static int sync_roundtrip(void)
{
    if (wl.fatal)
        return -1;
    wl.sync_cb = new_id();
    wl_msg m;
    msg_begin(&m, 1, WL_DISPLAY_SYNC);
    msg_u32(&m, wl.sync_cb);
    msg_send(&m, -1);
    wl_flush(&wl.conn);
    while (!wl.sync_done && !wl.fatal)
        wl_pump(-1);
    wl.sync_cb = 0;
    wl.sync_done = false;
    return wl.fatal ? -1 : 0;
}

/* ------------------------------------------------------- backend surface --- */

static int wl_backend_init(void)
{
    memset(&wl, 0, sizeof(wl));
    wl.conn.fd = -1;
    wl.conn.pending_fd = -1;

    const char *name = getenv("WAYLAND_DISPLAY");
    if (!name || !*name)
        name = "wayland-0";
    char path[256];
    if (name[0] == '/') {
        if ((size_t)snprintf(path, sizeof(path), "%s", name) >= sizeof(path)) {
            fdk__set_error("wayland: socket path too long");
            return -1;
        }
    } else {
        const char *dir = getenv("XDG_RUNTIME_DIR");
        if (!dir || !*dir) {
            fdk__set_error("wayland: XDG_RUNTIME_DIR is not set");
            return -1;
        }
        if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, name) >=
            sizeof(path)) {
            fdk__set_error("wayland: socket path too long");
            return -1;
        }
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        fdk__set_error("wayland: socket path too long");
        return -1;
    }
    memcpy(addr.sun_path, path, strlen(path) + 1);

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        fdk__set_error("wayland: socket failed: %s", strerror(errno));
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fdk__set_error("wayland: cannot connect to %s: %s", path,
                       strerror(errno));
        close(fd);
        return -1;
    }
    wl.conn.fd = fd;
    wl.conn.next_id = 2; /* 1 is wl_display */

    wl.registry = new_id();
    wl_msg m;
    msg_begin(&m, 1, WL_DISPLAY_GET_REGISTRY);
    msg_u32(&m, wl.registry);
    msg_send(&m, -1);

    if (sync_roundtrip() != 0) {
        fdk__set_error("wayland: handshake failed");
        return -1;
    }
    /* a second roundtrip: globals sometimes arrive in waves */
    if (!(wl.have_compositor && wl.have_shm && wl.have_wm_base)) {
        if (sync_roundtrip() != 0 ||
            !(wl.have_compositor && wl.have_shm && wl.have_wm_base)) {
            fdk__set_error("wayland: compositor is missing wl_compositor, "
                           "wl_shm or xdg_wm_base");
            return -1;
        }
    }
    return 0;
}

static void wl_backend_shutdown(void)
{
    if (wl.conn.fd >= 0) {
        close(wl.conn.fd);
        wl.conn.fd = -1;
    }
    free(wl.conn.rbuf);
    wl.conn.rbuf = NULL;
    wl.conn.rlen = wl.conn.rcap = 0;
    memset(&wl, 0, sizeof(wl));
    wl.conn.fd = -1;
    wl.conn.pending_fd = -1;
}

static int wl_window_create(fdk_window *win, const fdk_window_desc *desc)
{
    wl_window *st = calloc(1, sizeof(*st));
    if (!st) {
        fdk__set_error("wayland: out of memory");
        return -1;
    }
    st->pool_fd = -1;
    win->backend = st;

    st->surface = new_id();
    wl_msg m;
    msg_begin(&m, wl.compositor, WL_COMPOSITOR_CREATE_SURFACE);
    msg_u32(&m, st->surface);
    msg_send(&m, -1);

    st->xdg_surface = new_id();
    msg_begin(&m, wl.wm_base, XDG_WM_BASE_GET_XDG_SURFACE);
    msg_u32(&m, st->xdg_surface);
    msg_u32(&m, st->surface);
    msg_send(&m, -1);

    st->toplevel = new_id();
    msg_begin(&m, st->xdg_surface, XDG_SURFACE_GET_TOPLEVEL);
    msg_u32(&m, st->toplevel);
    msg_send(&m, -1);

    msg_begin(&m, st->toplevel, XDG_TOPLEVEL_SET_TITLE);
    msg_string(&m, win->title);
    msg_send(&m, -1);

    if (desc->app_id && *desc->app_id) {
        msg_begin(&m, st->toplevel, XDG_TOPLEVEL_SET_APP_ID);
        msg_string(&m, desc->app_id);
        msg_send(&m, -1);
    }
    if (win->min_w > 0 && win->min_h > 0) {
        msg_begin(&m, st->toplevel, XDG_TOPLEVEL_SET_MIN_SIZE);
        msg_i32(&m, win->min_w);
        msg_i32(&m, win->min_h);
        msg_send(&m, -1);
    }

    /* initial commit with no buffer; the surface maps after configure + ack
     * + the first real present() */
    msg_begin(&m, st->surface, WL_SURFACE_COMMIT);
    msg_send(&m, -1);
    wl_flush(&wl.conn);
    return 0;
}

static void wl_window_destroy(fdk_window *win)
{
    wl_window *st = wl_state(win);
    if (!st)
        return;
    /* reap releases quickly so retirement can complete */
    if (wl.conn.fd >= 0)
        wl_pump(0);
    destroy_pool(st);
    for (int i = 0; i < st->nretired; i++)
        destroy_buffer(st->retired[i]);
    if (wl.conn.fd >= 0) {
        wl_msg m;
        msg_begin(&m, st->toplevel, XDG_TOPLEVEL_DESTROY);
        msg_send(&m, -1);
        msg_begin(&m, st->xdg_surface, XDG_SURFACE_DESTROY);
        msg_send(&m, -1);
        msg_begin(&m, st->surface, WL_SURFACE_DESTROY);
        msg_send(&m, -1);
        wl_flush(&wl.conn);
    }
    free(st);
    win->backend = NULL;
}

static void wl_window_set_title(fdk_window *win, const char *title)
{
    wl_window *st = wl_state(win);
    wl_msg m;
    msg_begin(&m, st->toplevel, XDG_TOPLEVEL_SET_TITLE);
    msg_string(&m, title);
    msg_send(&m, -1);
    wl_flush(&wl.conn);
}

static void wl_present(fdk_window *win)
{
    wl_window *st = wl_state(win);
    if (!st->configured || !st->pool_mem || wl.fatal)
        return;

    int idx = st->bufs[0].busy ? 1 : 0;
    if (st->bufs[idx].busy) {
        /* both busy: reap releases, then reuse buffer 0 as a fallback */
        wl_pump(0);
        if (!st->bufs[0].busy)
            idx = 0;
        else if (!st->bufs[1].busy)
            idx = 1;
    }

    fdk_canvas *cv = &win->canvas;
    size_t bufbytes = cv->stride * (size_t)cv->h;
    uint8_t *dst = (uint8_t *)st->pool_mem + (size_t)idx * bufbytes;
#ifdef WL_HOST_LE
    memcpy(dst, cv->pixels, bufbytes);
#else
    for (size_t i = 0; i < bufbytes / 4; i++)
        ((uint32_t *)dst)[i] = __builtin_bswap32(cv->pixels[i]);
#endif

    wl_msg m;
    msg_begin(&m, st->surface, WL_SURFACE_ATTACH);
    msg_u32(&m, st->bufs[idx].id);
    msg_i32(&m, 0);
    msg_i32(&m, 0);
    msg_send(&m, -1);

    msg_begin(&m, st->surface, WL_SURFACE_DAMAGE);
    msg_i32(&m, 0);
    msg_i32(&m, 0);
    msg_i32(&m, cv->w);
    msg_i32(&m, cv->h);
    msg_send(&m, -1);

    if (!st->frame_cb) {
        st->frame_cb = new_id();
        msg_begin(&m, st->surface, WL_SURFACE_FRAME);
        msg_u32(&m, st->frame_cb);
        msg_send(&m, -1);
    }

    msg_begin(&m, st->surface, WL_SURFACE_COMMIT);
    msg_send(&m, -1);

    st->bufs[idx].busy = true;
    wl_flush(&wl.conn);
}

static const fdk_backend wayland_backend = {
    .name = "wayland",
    .init = wl_backend_init,
    .shutdown = wl_backend_shutdown,
    .window_create = wl_window_create,
    .window_destroy = wl_window_destroy,
    .window_set_title = wl_window_set_title,
    .present = wl_present,
    .pump = wl_pump,
};

const fdk_backend *fdk__wayland_backend(void)
{
    return &wayland_backend;
}

#else
typedef int fdk_wayland_backend_disabled; /* backend compiled out */
#endif /* FDK_HAVE_WAYLAND */
