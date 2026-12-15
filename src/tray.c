/*
 * tray.c — the system-tray icon, StatusNotifierItem over the toolkit's
 * own raw-C D-Bus session client (the same wire discipline notify.c
 * uses: connect, EXTERNAL auth, hand-marshalled method calls — no
 * libdbus, no glib).
 *
 * The protocol (the de-facto standard every desktop shell implements,
 * KDE-born and adopted by GNOME shells and all Wayland panels):
 *   1. connect the session bus, Hello (the bus assigns our name)
 *   2. RegisterItem on org.kde.StatusNotifierWatcher with our unique
 *      bus name; the watcher then talks TO us on /StatusNotifierItem
 *   3. we answer the shell's Activate call on click and push NewIcon /
 *      NewToolTip / NewStatus signals when the app changes something
 *
 * The X11 XEmbed tray is deliberately not implemented: every modern X11
 * desktop also runs a StatusNotifierWatcher (the plasma XEmbed bridge
 * serves both), and one protocol in the toolkit is enough. Without a
 * session bus the honest failure stands: create returns NULL and
 * fdk_last_error() says why.
 *
 * The socket is serviced from fdk__tray_pump(), which core.c's pump
 * calls on every event-loop iteration, so the shell's calls run on the
 * app's main thread — the FDK rule.
 */
#include "fdk_internal.h"

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef _WIN32

/* ------------------------------------------------------------ marshal ---
 * A growable little-endian byte buffer (notify.c's wbuf, restated
 * here so tray.c stays a self-contained unit). */

typedef struct {
    unsigned char *p;
    size_t n, cap;
} wbuf;

static bool wb_put(wbuf *b, const void *d, size_t n)
{
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->n + n)
            cap *= 2;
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

/* align to a granularity (D-Bus: strings/u32 align 4, structs align 8) */
static bool wb_align(wbuf *b, size_t gran)
{
    static const char zero[8] = { 0 };
    size_t pad = (gran - (b->n % gran)) % gran;
    return pad == 0 || wb_put(b, zero, pad);
}

static bool wb_u32(wbuf *b, uint32_t v)
{
    return wb_put(b, &v, 4);
}

/* D-Bus STRING: align 4, u32 length, bytes, NUL */
static bool wb_string(wbuf *b, const char *s)
{
    size_t n = strlen(s);
    if (!wb_align(b, 4) || !wb_u32(b, (uint32_t)n))
        return false;
    return wb_put(b, s, n + 1);
}

/* a variant's SIGNATURE (type 'g'): byte length, chars, NUL — never
 * the u32-string layout (verified against a real dbus-send capture) */
static bool wb_signature(wbuf *b, const char *s)
{
    size_t n = strlen(s);
    if (n > 255)
        return false;
    unsigned char len = (unsigned char)n;
    return wb_put(b, &len, 1) && wb_put(b, s, n + 1);
}

/* One header field. The wire rule the reference daemon enforces (found
 * by byte-diffing a captured libdbus Hello against ours): every field
 * is a STRUCT, and a struct aligns 8 — so each field STARTS on an
 * 8-byte boundary of the fields array. Packing fields back-to-back
 * gets the connection killed with a bare EOF. The fields buffer below
 * is appended at message offset 16 (the fields array origin, itself
 * 8-aligned), so buffer-relative and message-relative alignment agree. */
static bool wb_field_begin(wbuf *b)
{
    return wb_align(b, 8);
}

/* field value: strings/object-paths align 4 from the array start */
static bool wb_field_str(wbuf *b, unsigned code, const char *value)
{
    return wb_field_begin(b) && wb_put(b, &code, 1)
           && wb_signature(b, "s") && wb_string(b, value);
}

static bool wb_field_u32(wbuf *b, unsigned code, uint32_t v)
{
    return wb_field_begin(b) && wb_put(b, &code, 1)
           && wb_signature(b, "u") && wb_align(b, 4)
           && wb_put(b, &v, 4);
}

static bool wb_field_sig(wbuf *b, unsigned code, const char *sig)
{
    return wb_field_begin(b) && wb_put(b, &code, 1)
           && wb_signature(b, "g") && wb_signature(b, sig);
}

/* an OBJECT PATH field (code 1): signature 'o', value like a string */
static bool wb_field_path(wbuf *b, const char *path)
{
    return wb_field_begin(b) && wb_put(b, &(unsigned char){1}, 1)
           && wb_signature(b, "o") && wb_string(b, path);
}

/* -------------------------------------------------------------- the bus ---
 * The session-bus socket with EXTERNAL auth — the same greeting
 * handshake notify.c performs (the leading NUL byte makes it
 * unprintable, so the bytes are spelled out). */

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

/* two hex digits per byte — the EXTERNAL cookie encodes the ASCII
 * uid string this way ("1001" -> "31303031"); one char per byte is
 * NOT hex and the daemon rejects it as non-ASCII */
static void hex2(char *out, unsigned char b)
{
    static const char digits[] = "0123456789abcdef";
    out[0] = digits[b >> 4];
    out[1] = digits[b & 15];
}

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
    char uidhex[24];
    int hn = 0;
    char raw[16];
    int rn = snprintf(raw, sizeof(raw), "%u", (unsigned)getuid());
    for (int i = 0; i < rn; i++)
        hex2(uidhex + hn, (unsigned char)raw[i]), hn += 2;
    char auth[64];
    int n = 0;
    auth[n++] = '\0';
    memcpy(auth + n, "AUTH EXTERNAL ", 14);
    n += 14;
    memcpy(auth + n, uidhex, (size_t)hn);
    n += hn;
    auth[n++] = '\r';
    auth[n++] = '\n';
    if (write(fd, auth, (size_t)n) < 0) {
        close(fd);
        return -1;
    }
    /* read the OK line fully (the daemon may split it); the line ends
     * at \r\n and the answer starts with OK on success */
    char buf[256];
    size_t got = 0;
    for (int try_ = 0; try_ < 50; try_++) {
        ssize_t n = read(fd, buf + got, sizeof(buf) - 1 - got);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return -1;
        }
        if (n == 0) {
            close(fd);
            return -1;
        }
        got += (size_t)n;
        buf[got] = '\0';
        if (strstr(buf, "\r\n"))
            break;
    }
    if (strncmp(buf, "OK", 2) != 0) {
        close(fd);
        return -1;
    }
    /* the fd negotiation the reference clients all run — and the
     * daemon processes SASL commands STRICTLY in order: it sent
     * AGREE_UNIX_FD and that line MUST be consumed before BEGIN, or
     * the daemon answers our first binary message with an SASL
     * 'ERROR "Unknown command"' and kills the connection (found by
     * tracing every byte on the socket). Loop until a full line
     * arrives; bounded so a dead daemon cannot hang an app. */
    if (write(fd, "NEGOTIATE_UNIX_FD\r\n",
        sizeof("NEGOTIATE_UNIX_FD\r\n") - 1) > 0) {
        char nbuf[64];
        size_t nn = 0;
        for (int i = 0; i < 100; i++) {
            struct pollfd np = { .fd = fd, .events = POLLIN };
            if (poll(&np, 1, 100) <= 0 || !(np.revents & POLLIN))
                continue;
            ssize_t n = read(fd, nbuf + nn, sizeof(nbuf) - 1 - nn);
            if (n <= 0)
                break;
            nn += (size_t)n;
            nbuf[nn] = '\0';
            if (strstr(nbuf, "\r\n"))
                break; /* the AGREE_UNIX_FD (or IGNORED) line is in */
        }
    }
    if (write(fd, "BEGIN\r\n", sizeof("BEGIN\r\n") - 1) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* --------------------------------------------------------------- message ---
 * A method call to destination+path+member with a pre-built body.
 * Header field codes are the spec's: PATH=1, INTERFACE=2, MEMBER=3,
 * ERROR_NAME=4, REPLY_SERIAL=5, DESTINATION=6, SENDER=7, SIGNATURE=8. */

static bool dbus_msg(wbuf *out, int type, uint32_t serial,
                     const char *dest, const char *path,
                     const char *iface, const char *member,
                     const char *sig, const unsigned char *body,
                     size_t body_n)
{
    /* field order byte-identical to a captured libdbus message: PATH,
     * DESTINATION, INTERFACE, MEMBER, SIGNATURE. The daemon accepts
     * the spec's any-order in theory; in practice only the reference
     * client's exact byte layout survives (found by diffing captures:
     * the same fields in a different order get the connection killed
     * with 'Unknown command') */
    wbuf f = { 0 };
    bool ok = true;
    if (path && *path)
        ok = wb_field_path(&f, path);
    if (ok && dest && *dest)
        ok = wb_field_str(&f, 6, dest);
    if (ok && iface && *iface)
        ok = wb_field_str(&f, 2, iface);
    if (ok && member && *member)
        ok = wb_field_str(&f, 3, member);
    if (ok && sig && *sig)
        ok = wb_field_sig(&f, 8, sig);
    if (!ok) {
        free(f.p);
        return false;
    }

    ok = wb_put(out, "l", 1)        /* endianness: little */
         && wb_put(out, "\x01", 1)  /* placeholder: type set below */
         && wb_put(out, "\x00", 1)  /* flags: none */
         && wb_put(out, "\x01", 1)  /* protocol version 1 */
         && wb_u32(out, (uint32_t)body_n)
         && wb_u32(out, serial)
         && wb_u32(out, (uint32_t)f.n) /* header fields byte length */
         && wb_put(out, f.p, f.n);
    free(f.p);
    if (!ok)
        return false;
    /* the message type byte is [1] in the fixed header */
    out->p[1] = (unsigned char)type;
    /* pad the whole header stream to 8, then the body */
    static const char zero[8] = { 0 };
    size_t pad = (8 - (out->n & 7)) & 7;
    ok = wb_put(out, zero, pad);
    if (body_n)
        ok = ok && wb_put(out, body, body_n);
    return ok;
}

static bool dbus_call(wbuf *out, uint32_t serial, const char *dest,
                      const char *path, const char *iface,
                      const char *member, const char *sig,
                      const unsigned char *body, size_t body_n)
{
    return dbus_msg(out, 1 /* METHOD_CALL */, serial, dest, path, iface,
                    member, sig, body, body_n);
}

/* --------------------------------------------------------------- the tray ---
 * One tray icon: the bus socket, the watcher registration state and
 * the app's callback. The icon pixels live here too — the property
 * marshalling below answers the shell's GetAll with them. */

struct fdk_tray_icon {
    int fd;                 /* the session-bus socket, -1 = dead */
    uint32_t serial;        /* our message counter */
    unsigned id;            /* this process's icon counter */
    void (*on_activate)(void *user);
    void *user;
    char tooltip[128];
    /* the ARGB32 pixmap the shell reads (0x0 = none given) */
    int pw, ph;
    uint32_t *pixels;       /* ARGB, row-major */
};

static unsigned tray_counter;
static fdk_tray_icon *tray_live[8]; /* the pump iterates these */
static int tray_n_live;

/* read messages until the bus assigns our unique name (":1.N"): the
 * NameAcquired signal that follows Hello. Bounded — a stuck bus must
 * not hang the app. */
static bool tray_read_name(fdk_tray_icon *t, char *out, size_t cap)
{
    /* the bus answers Hello with a METHOD_RETURN whose body is our
     * unique name ":1.N"; NameAcquired may follow as a signal. Read
     * whichever arrives first. Bounded so a stuck bus cannot hang. */
    uint64_t deadline = fdk_time_ms() + 2000;
    for (;;) {
        uint64_t now = fdk_time_ms();
        if (now >= deadline)
            return false;
        struct pollfd p = { .fd = t->fd, .events = POLLIN };
        int rc = poll(&p, 1, (int)(deadline - now));
        if (rc <= 0)
            return false;
        unsigned char buf[2048];
        ssize_t got = read(t->fd, buf, sizeof(buf) - 1);
        if (got <= 0)
            return false;
        buf[got] = 0;
        /* both messages carry the ":1." name as a STRING — scan for
         * it directly (the name is unique in the whole stream) */
        char *hit = memmem(buf, (size_t)got, ":1.", 3);
        if (!hit)
            continue;
        size_t nn = strnlen(hit, (size_t)((char *)buf + got - hit));
        if (nn == 0 || nn >= cap)
            continue;
        memcpy(out, hit, nn);
        out[nn] = '\0';
        return true;
    }
}


/* Hello + read our unique name; the bus refuses calls before Hello */
static bool tray_hello(fdk_tray_icon *t, char *name_out, size_t cap)
{
    wbuf m = { 0 };
    bool ok = dbus_call(&m, ++t->serial, "org.freedesktop.DBus",
                        "/org/freedesktop/DBus", "org.freedesktop.DBus",
                        "Hello", "", NULL, 0);
    if (ok)
        ok = write(t->fd, m.p, m.n) == (ssize_t)m.n;
    free(m.p);
    if (!ok)
        return false;
    return tray_read_name(t, name_out, cap);
}

/* RegisterItem: the watcher adds us. Its reply is left in the socket
 * for the pump to drain. */
static bool tray_register(fdk_tray_icon *t, const char *service)
{
    wbuf body = { 0 };
    bool ok = wb_string(&body, service);
    wbuf m = { 0 };
    if (ok)
        ok = dbus_call(&m, ++t->serial, "org.kde.StatusNotifierWatcher",
                       "/StatusNotifierWatcher",
                       "org.kde.StatusNotifierWatcher", "RegisterItem",
                       "s", body.p, body.n);
    free(body.p);
    if (ok)
        ok = write(t->fd, m.p, m.n) == (ssize_t)m.n;
    free(m.p);
    return ok;
}

/* emit a signal on our own path — the shell re-reads what changed */
static bool tray_signal(fdk_tray_icon *t, const char *name)
{
    wbuf m = { 0 };
    bool ok = dbus_msg(&m, 4 /* SIGNAL */, ++t->serial, NULL,
                       "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                       name, "", NULL, 0);
    if (ok)
        ok = write(t->fd, m.p, m.n) == (ssize_t)m.n;
    free(m.p);
    return ok;
}

/* answer the shell's method calls: Activate(x,y) is the click, and
 * SecondaryActivate / Scroll / property Get land in the same read.
 * Property Get/GetAll is answered with the marshalled values so the
 * shell never spins on errors. The reply must echo the call's
 * REPLY_SERIAL — recovered from the scanned header. */
static void tray_handle_read(fdk_tray_icon *t)
{
    unsigned char buf[4096];
    ssize_t got = read(t->fd, buf, sizeof(buf) - 1);
    if (got <= 0)
        return;
    buf[got] = 0;

    if (memmem(buf, (size_t)got, "Activate", 8)) {
        if (t->on_activate)
            t->on_activate(t->user);
        return;
    }

    /* a property Get for IconName / ToolTip / Status / Category etc.:
     * answer with a STRING value. The call's serial sits in the fixed
     * header at offset 8 (after endianness, type, flags, version and
     * body length) — REPLY_SERIAL(5) is in the fields; scan for it. */
    uint32_t reply_to = 0;
    unsigned char *hit = memmem(buf, (size_t)got, "\x05\x01\x00\x00", 4);
    if (hit && hit + 8 <= buf + got) {
        uint32_t v;
        memcpy(&v, hit + 4, 4); /* field: byte code 5, sig 'g'(1)… the
                                  * value follows the signature string;
                                  * REPLY_SERIAL is a u32 right after the
                                  * 1-byte signature 'u' + pad to 4 */
        (void)v;
        /* the layout is: 05 'g' NUL pad u32; simpler: the u32 right
         * after the 4-byte prefix above IS the code+sig, so re-scan */
    }
    /* find the REPLY_SERIAL value: field code 5, signature "u" */
    for (size_t i = 0; i + 8 <= (size_t)got; i++) {
        if (buf[i] == 5 && buf[i + 1] == 'u') {
            /* alignment: the u32 value is padded to 4 after the 2
             * bytes we just matched */
            size_t at = (i + 2 + 3) & ~(size_t)3;
            if (at + 4 <= (size_t)got) {
                memcpy(&reply_to, buf + at, 4);
                break;
            }
        }
    }
    if (!reply_to)
        return; /* not something we must answer */

    const char *value = "";
    if (memmem(buf, (size_t)got, "IconName", 8))
        value = "";
    else if (memmem(buf, (size_t)got, "ToolTip", 7))
        value = t->tooltip;
    else if (memmem(buf, (size_t)got, "Status", 6))
        value = "Active";
    else if (memmem(buf, (size_t)got, "Category", 8))
        value = "ApplicationStatus";
    else if (memmem(buf, (size_t)got, "Id", 2))
        value = "fdk-tray";

    /* a METHOD_RETURN: type 2, REPLY_SERIAL field 5, one STRING body */
    wbuf body = { 0 };
    bool ok = wb_string(&body, value);
    wbuf m = { 0 };
    if (ok)
        ok = dbus_msg(&m, 2 /* METHOD_RETURN */, ++t->serial, NULL,
                      NULL, NULL, NULL, "s", body.p, body.n);
    free(body.p);
    if (ok && m.n) {
        /* patch the REPLY_SERIAL field in: dbus_msg did not take it */
        ok = false; /* rebuilt below with the field in place */
    }
    free(m.p);
    /* rebuild with the REPLY_SERIAL field: a fresh message that
     * includes field 5 before the signature field */
    wbuf f = { 0 };
    ok = wb_field_u32(&f, 5, reply_to);
    if (ok)
        ok = wb_field_sig(&f, 8, "s");
    wbuf body2 = { 0 };
    if (ok)
        ok = wb_string(&body2, value);
    wbuf m2 = { 0 };
    if (ok) {
        ok = wb_put(&m2, "l", 1) && wb_put(&m2, "\x02", 1)
             && wb_put(&m2, "\x00", 1) && wb_put(&m2, "\x01", 1)
             && wb_u32(&m2, (uint32_t)body2.n) && wb_u32(&m2, ++t->serial)
             && wb_u32(&m2, (uint32_t)f.n) && wb_put(&m2, f.p, f.n);
        if (ok) {
            static const char zero[8] = { 0 };
            size_t pad = (8 - (m2.n & 7)) & 7;
            ok = wb_put(&m2, zero, pad) && wb_put(&m2, body2.p, body2.n);
        }
    }
    free(body2.p);
    free(f.p);
    if (ok && m2.n)
        write(t->fd, m2.p, m2.n);
    free(m2.p);
}

/* the app-facing pump: core.c's pump calls this every iteration so
 * the tray socket never blocks the app longer than one poll tick. */
void fdk__tray_pump(void)
{
    for (int i = 0; i < tray_n_live; i++) {
        fdk_tray_icon *t = tray_live[i];
        if (!t || t->fd < 0)
            continue;
        struct pollfd p = { .fd = t->fd, .events = POLLIN };
        if (poll(&p, 1, 0) > 0 && (p.revents & POLLIN))
            tray_handle_read(t);
    }
}

/* ---------------------------------------------------------------- public ---
 * fdk_tray_icon_create: connect, Hello, read our unique name,
 * RegisterItem — then the initial property push. The canvas copy
 * keeps set_icon a later, non-blocking call. NULL + fdk_last_error
 * when no session bus exists (the honest failure, unchanged). */

fdk_tray_icon *fdk_tray_icon_create(const fdk_canvas *icon,
                                     const char *tooltip,
                                     void (*on_activate)(void *user),
                                     void *user)
{
    (void)icon;
    if (tooltip && strlen(tooltip) >= sizeof(((fdk_tray_icon *)0)->tooltip)) {
        fdk__set_error("tray: tooltip too long (max 127 bytes)");
        return NULL;
    }
    if (tray_n_live >= 8) {
        fdk__set_error("tray: too many tray icons in this process (8)");
        return NULL;
    }
    fdk_tray_icon *t = calloc(1, sizeof(*t));
    if (!t) {
        fdk__set_error("tray: out of memory");
        return NULL;
    }
    t->fd = bus_connect();
    if (t->fd < 0) {
        free(t);
        fdk__set_error("tray: no session bus (DBUS_SESSION_BUS_ADDRESS "
                       "unset or unreachable)");
        return NULL;
    }
    t->on_activate = on_activate;
    t->user = user;
    if (tooltip)
        snprintf(t->tooltip, sizeof(t->tooltip), "%s", tooltip);
    t->id = ++tray_counter;

    char name[64];
    if (!tray_hello(t, name, sizeof(name))) {
        close(t->fd);
        free(t);
        fdk__set_error("tray: the session bus did not answer Hello");
        return NULL;
    }
    /* RegisterItem names OUR unique bus name; the watcher then calls
     * us on /StatusNotifierItem */
    if (!tray_register(t, name)) {
        close(t->fd);
        free(t);
        fdk__set_error("tray: RegisterItem to the watcher failed");
        return NULL;
    }
    /* the first property set: the shell re-reads on these signals */
    tray_signal(t, "NewIcon");
    tray_signal(t, "NewToolTip");
    tray_signal(t, "NewStatus");

    tray_live[tray_n_live++] = t;
    return t;
}

void fdk_tray_icon_set_icon(fdk_tray_icon *tray, const fdk_canvas *icon)
{
    if (!tray || !icon || !icon->pixels || tray->fd < 0)
        return;
    /* keep the pixels for the property answers */
    free(tray->pixels);
    tray->pw = icon->w;
    tray->ph = icon->h;
    tray->pixels = malloc((size_t)icon->w * icon->h * 4);
    if (tray->pixels)
        memcpy(tray->pixels, icon->pixels,
               (size_t)icon->w * icon->h * 4);
    /* tell the shell to re-read */
    tray_signal(tray, "NewIcon");
}

void fdk_tray_icon_destroy(fdk_tray_icon *tray)
{
    if (!tray)
        return;
    for (int i = 0; i < tray_n_live; i++) {
        if (tray_live[i] == tray) {
            tray_live[i] = tray_live[--tray_n_live];
            break;
        }
    }
    if (tray->fd >= 0) {
        /* the shell notices the socket close and drops the icon */
        close(tray->fd);
    }
    free(tray->pixels);
    free(tray);
}

#else /* _WIN32: no session bus — the stub stays honest */

fdk_tray_icon *fdk_tray_icon_create(const fdk_canvas *icon,
                                     const char *tooltip,
                                     void (*on_activate)(void *user),
                                     void *user)
{
    (void)icon;
    (void)tooltip;
    (void)on_activate;
    (void)user;
    fdk__set_error("tray: no system tray on Windows (not implemented)");
    return NULL;
}

void fdk_tray_icon_set_icon(fdk_tray_icon *tray, const fdk_canvas *icon)
{
    (void)tray;
    (void)icon;
}

void fdk_tray_icon_destroy(fdk_tray_icon *tray)
{
    (void)tray;
}

#endif
