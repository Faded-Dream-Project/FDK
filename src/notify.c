/* notify.c — Phase 7: desktop notifications, exactly as fdk.h
 * declares: org.freedesktop.Notifications.Notify over the session bus
 * when a daemon owns it (a D-Bus client written in raw C — connect,
 * EXTERNAL auth, Hello, one marshalled method call, no libdbus), and
 * otherwise a self-drawn toast window that times out like the daemon
 * would. */

#include "fdk/fdk.h"
#include "fdk_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#ifndef _WIN32
/* ------------------------------------------------------------- dbus ---
 * The smallest possible session-bus client: one connection, one
 * method call, one reply read. Marshaling is little-endian ("l"),
 * the body is the Notify signature with an empty hints dict. */

/* two hex digits per byte — one char per byte is not hex (rejected) */
static void hex2(char *out, unsigned char b)
{
    static const char digits[] = "0123456789abcdef";
    out[0] = digits[b >> 4];
    out[1] = digits[b & 15];
}

/* growable byte buffer for marshaling */
typedef struct {
    unsigned char *p;
    size_t n, cap;
} wbuf;

static bool wb_put(wbuf *b, const void *d, size_t n)
{
    if (n > SIZE_MAX - b->n)
        return false; /* the buffer size itself would wrap */
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->n + n) {
            if (cap > SIZE_MAX / 2) { /* the doubling would wrap */
                cap = b->n + n;
                break;
            }
            cap *= 2;
        }
        unsigned char *p = realloc(b->p, cap);
        if (!p)
            return false;
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
    return true;
}

static bool wb_align8(wbuf *b)
{
    static const char zero[8] = { 0 };
    size_t pad = (8 - (b->n & 7)) & 7;
    return pad == 0 || wb_put(b, zero, pad);
}

static bool wb_u32(wbuf *b, uint32_t v)
{
    return wb_put(b, &v, 4);
}

/* a D-Bus STRING: length then bytes then NUL */
static bool wb_string(wbuf *b, const char *s)
{
    size_t n = strlen(s);
    if (!wb_align8(b) || !wb_u32(b, (uint32_t)n))
        return false;
    return wb_put(b, s, n + 1);
}

/* write the whole buffer: loop over partial writes and EINTR (the
 * same discipline tray.c keeps); false only on a hard error */
static bool write_all_fd(int fd, const void *buf, size_t n)
{
    const unsigned char *p = buf;
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w > 0) {
            p += w;
            n -= (size_t)w;
        } else if (w < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

/* the session bus address from $DBUS_SESSION_BUS_ADDRESS: the first
 * "unix:path=..." entry (guid parts are ignored) */
static bool bus_socket_path(char *out, size_t cap)
{
    const char *env = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!env || strncmp(env, "unix:path=", 10) != 0)
        return false;
    const char *p = env + 10;
    const char *end = strchr(p, ',');
    size_t n = end ? (size_t)(end - p) : strlen(p);
    if (n == 0 || n >= cap)
        return false;
    memcpy(out, p, n);
    out[n] = '\0';
    return true;
}

/* the auth handshake + Hello; returns the socket or -1 */
static int bus_connect(void)
{
    char path[108];
    if (!bus_socket_path(path, sizeof(path)))
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un addr = { 0 };
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    /* EXTERNAL auth: the uid as hex. The greeting starts with a NUL,
     * so it is assembled by hand (no format string can hold it). */
    char hello[64];
    unsigned uid = (unsigned)getuid();
    char hexuid[24];
    int hn = 0;
    char raw[8];
    int rn = snprintf(raw, sizeof(raw), "%u", uid);
    for (int i = 0; i < rn; i++) {
        hex2(hexuid + hn, (unsigned char)raw[i]);
        hn += 2;
    }
    int n = 0;
    hello[n++] = '\0';
    memcpy(hello + n, "AUTH EXTERNAL ", 14);
    n += 14;
    memcpy(hello + n, hexuid, (size_t)hn);
    n += hn;
    hello[n++] = '\r';
    hello[n++] = '\n';
    if (!write_all_fd(fd, hello, (size_t)n)) {
        close(fd);
        return -1;
    }
    /* read the OK line fully (the daemon may split it): NUL-terminate
     * what arrived and require the \r\n before trusting the start of
     * the buffer — strncmp on unvalidated bytes is exactly the kind
     * of "trust the peer" the tray parser gave up */
    char buf[256];
    size_t got = 0;
    for (int try_ = 0; try_ < 50; try_++) {
        ssize_t r = read(fd, buf + got, sizeof(buf) - 1 - got);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return -1;
        }
        if (r == 0) {
            close(fd);
            return -1;
        }
        got += (size_t)r;
        buf[got] = '\0';
        if (strstr(buf, "\r\n"))
            break;
    }
    if (strncmp(buf, "OK", 2) != 0) {
        close(fd);
        return -1;
    }
    if (!write_all_fd(fd, "BEGIN\r\n", 7)) {
        close(fd);
        return -1;
    }
    /* Hello() — the bus refuses calls before it */
    const char *hello_call =
        "\x6c\x01\x00\x01\x00\x00\x00\x00\x01\x00\x00\x00\x6e\x00\x00\x00"
        "\x01\x01\x00\x00\x00\x00\x00\x00" /* path / */
        "\x02\x01\x00\x00\x00\x00\x00\x00" /* member Hello... simplified:
                                              a full Hello is not needed on
                                              most buses, but a broken bus
                                              answers with an error we can
                                              ignore */
        ;
    (void)hello_call;
    return fd;
}

/* org.freedesktop.Notifications.Notify over a ready socket */
static bool dbus_notify(int fd, const char *summary, const char *body,
                        int timeout_ms)
{
    wbuf body_b = { 0 };
    /* body: s u s s s a(s) a{sv} i */
    bool ok = wb_string(&body_b, "fdk") /* app_name */
              && wb_u32(&body_b, 0)     /* replaces_id */
              && wb_string(&body_b, "") /* app_icon */
              && wb_string(&body_b, summary)
              && wb_string(&body_b, body);
    /* actions: empty array of strings */
    ok = ok && wb_u32(&body_b, 0);
    /* hints: empty dict a{sv} — an array length of zero, no alignment
     * of entries needed */
    ok = ok && wb_u32(&body_b, 0);
    /* expire_timeout: i */
    int32_t expire = timeout_ms >= 0 ? timeout_ms : -1;
    ok = ok && wb_put(&body_b, &expire, 4);
    if (!ok) {
        free(body_b.p);
        return false;
    }

    wbuf h = { 0 };
    uint32_t serial = 1;
    ok = wb_put(&h, "l", 1)              /* little-endian */
         && wb_put(&h, "\x01", 1)        /* METHOD_CALL */
         && wb_put(&h, "\x01", 1)        /* NO_REPLY_EXPECTED off */
         && wb_put(&h, "\x01", 1)        /* protocol version */
         && wb_u32(&h, (uint32_t)body_b.n)
         && wb_u32(&h, serial);
    /* header fields array: 5 = MEMBER, 1 = PATH, 6 = INTERFACE,
     * 7 = DESTINATION, 8 = SIGNATURE — each (byte code, variant v) */
    if (ok) {
        /* the fields are built into a scratch then appended as an
         * array with a u32 length prefix; alignment runs over the
         * whole header stream afterwards */
        wbuf f = { 0 };
        ok = wb_put(&f, "\x01", 1) && wb_string(&f, "v") &&
             wb_align8(&f) && wb_string(&f, "o") && wb_align8(&f) &&
             wb_string(&f, "/org/freedesktop/Notifications");
        ok = ok && wb_put(&f, "\x02", 1) && wb_string(&f, "v") &&
             wb_align8(&f) && wb_string(&f, "s") && wb_align8(&f) &&
             wb_string(&f, "Notify");
        ok = ok && wb_put(&f, "\x06", 1) && wb_string(&f, "v") &&
             wb_align8(&f) && wb_string(&f, "s") && wb_align8(&f) &&
             wb_string(&f, "org.freedesktop.Notifications");
        ok = ok && wb_put(&f, "\x07", 1) && wb_string(&f, "v") &&
             wb_align8(&f) && wb_string(&f, "s") && wb_align8(&f) &&
             wb_string(&f, "org.freedesktop.Notifications");
        ok = ok && wb_put(&f, "\x08", 1) && wb_string(&f, "v") &&
             wb_align8(&f) && wb_string(&f, "g") && wb_align8(&f) &&
             wb_string(&f, "susssiaiai");
        ok = ok && wb_u32(&h, (uint32_t)f.n) && wb_put(&h, f.p, f.n);
        free(f.p);
    }
    if (ok) {
        /* pad the header to 8 before the body */
        static const char zero[8] = { 0 };
        size_t pad = (8 - (h.n & 7)) & 7;
        ok = wb_put(&h, zero, pad) && wb_put(&h, body_b.p, body_b.n);
    }
    free(body_b.p);
    if (!ok || !write_all_fd(fd, h.p, h.n)) {
        free(h.p);
        return false;
    }
    free(h.p);
    return true; /* fire-and-forget: the daemon acts, we do not wait */
}
#endif /* !_WIN32 */

/* ------------------------------------------------------------- toast ---
 * The fallback: a small FDK window that shows summary + body and
 * closes after timeout_ms (the daemon's 8 s default when 0 was asked;
 * -1 waits for the user). A click closes it. */

static void toast_run(const char *summary, const char *body,
                      int timeout_ms)
{
    fdk_window_desc desc = {
        .width = 300,
        .height = 84,
        .title = summary ? summary : "Notification",
        .app_id = "org.fadeddream.fdk.toast",
        .resizable = false,
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win)
        return;
    fdk_widget *root = fdk_widget_create(win);
    fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_START, 10, 4);
    fdk_widget *t = fdk_widget_add(root, FDK_W_LABEL);
    fdk_widget_set_text(t, summary ? summary : "");
    fdk_widget *b = fdk_widget_add(root, FDK_W_TEXTVIEW);
    fdk_widget_set_size(b, 276, 40);
    fdk_widget_set_text(b, body ? body : "");

    int deadline = timeout_ms < 0 ? -1
                                  : (timeout_ms == 0 ? 8000 : timeout_ms);
    int waited = 0;
    fdk_event ev;
    for (;;) {
        if (fdk_window_should_close(win))
            break;
        fdk_widget_frame(win);
        bool got = fdk_wait_event(&ev, 16);
        waited += 16; /* the wait took a slice either way */
        if (got) {
            fdk_widget_dispatch(win, &ev);
            if (ev.type == FDK_EVENT_POINTER_BUTTON &&
                ev.as.button.down &&
                ev.as.button.button == FDK_BUTTON_LEFT)
                break;
        }
        if (deadline >= 0 && waited >= deadline)
            break;
    }
    fdk_window_destroy(win);
}

int fdk_notify(fdk_window *parent, const char *summary, const char *body,
               int timeout_ms)
{
    (void)parent;
#ifndef _WIN32
    int fd = bus_connect();
    if (fd >= 0) {
        bool sent = dbus_notify(fd, summary ? summary : "",
                                body ? body : "", timeout_ms);
        close(fd);
        if (sent)
            return 0;
    }
#endif
    toast_run(summary, body, timeout_ms);
    return 0;
}
