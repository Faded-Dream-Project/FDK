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

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* ------------------------------------------------------------ marshal ---
 * A growable little-endian byte buffer (notify.c's wbuf, restated
 * here so tray.c stays a self-contained unit). */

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

/* write the whole buffer: loop over partial writes and EINTR — a
 * signal can interrupt the call mid-write and a slow reader can split
 * even a short greeting. False only on a hard error (the peer is
 * gone); the caller decides what that means for the connection. */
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
    if (!write_all_fd(fd, auth, (size_t)n)) {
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
    if (write_all_fd(fd, "NEGOTIATE_UNIX_FD\r\n",
                     sizeof("NEGOTIATE_UNIX_FD\r\n") - 1)) {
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
    if (!write_all_fd(fd, "BEGIN\r\n", sizeof("BEGIN\r\n") - 1)) {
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

/* send one whole marshalled message, looping over partial writes and
 * EINTR (write_all_fd). A hard failure means the bus is gone: close
 * the socket and mark the icon dead (fd -1) — the pump then skips it,
 * set_icon refuses, and destroy() sees the same state a lost socket
 * produces. */
static void tray_send(fdk_tray_icon *t, const wbuf *m)
{
    if (m->n == 0)
        return;
    if (!write_all_fd(t->fd, m->p, m->n)) {
        close(t->fd);
        t->fd = -1;
    }
}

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
    if (ok) {
        tray_send(t, &m);
        ok = t->fd >= 0;
    }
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
    if (ok) {
        tray_send(t, &m);
        ok = t->fd >= 0;
    }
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
    if (ok) {
        tray_send(t, &m);
        ok = t->fd >= 0;
    }
    free(m.p);
    return ok;
}

/* One property the shell can ask about: the SNI set FDK serves. A
 * string property marshals as variant 's'; the pixmap is the struct
 * array a(iiay). */
static const char *tray_prop_string(fdk_tray_icon *t, const char *key)
{
    if (strcmp(key, "Category") == 0)
        return "ApplicationStatus";
    if (strcmp(key, "Id") == 0)
        return "fdk-tray";
    if (strcmp(key, "Title") == 0)
        return t->tooltip[0] ? t->tooltip : "fdk";
    if (strcmp(key, "ToolTip") == 0)
        return t->tooltip;    /* the spec's (s(ii)ay) rich form degrades
                               * to the plain string; shells accept both */
    if (strcmp(key, "Status") == 0)
        return "Active";
    if (strcmp(key, "IconName") == 0)
        return "";            /* we serve the pixmap instead */
    if (strcmp(key, "AttentionIconName") == 0 ||
        strcmp(key, "OverlayIconName") == 0)
        return "";
    return NULL;
}

/* a variant holding one STRING: 'g' sig "s" + the padded string.
 * This MUST be appended to the caller's buffer directly (the entries
 * array), never built detached: the string's u32 alignment counts
 * from the message start, and a detached buffer would silently
 * rebase it — the daemon kills the connection over the resulting
 * misaligned length field. */
static bool wb_variant_s(wbuf *b, const char *s)
{
    return wb_signature(b, "s") && wb_string(b, s);
}

/* a variant holding the pixmap: sig "a(iiay)", value = the array of
 * ONE struct { i32 w, i32 h, array-of-byte }. Everything appends to
 * the caller's buffer (the entries array) so every alignment is
 * measured from the message start — a detached build would misplace
 * the inner u32s the same way the string variant did. The inner byte
 * array's content is marshalled into a scratch buffer only because its
 * length must be known before the u32, and it holds no alignment-
 * sensitive fields (bytes only). */
static bool wb_variant_pixmap(wbuf *b, const fdk_tray_icon *t)
{
    if (!(t->pw > 0 && t->ph > 0 && t->pixels))
        return false;
    bool ok = wb_signature(b, "a(iiay)");
    /* the array value aligns 8 */
    ok = ok && wb_align(b, 8);
    /* the array content (one struct) length must be known first:
     * struct = i32 w + i32 h + (ay: u32 len + w*h*4 bytes) */
    size_t nbytes = (size_t)t->pw * t->ph * 4;
    uint32_t content_len = (uint32_t)(8 + 4 + nbytes);
    ok = ok && wb_u32(b, content_len);
    /* the array content begins right after the u32 — 8-aligned
     * because the array aligned 8 and the u32 is 4 bytes: pad 4 */
    ok = ok && wb_align(b, 4);
    /* the struct (w, h, ay) — starts 8-aligned */
    ok = ok && wb_align(b, 8);
    ok = ok && wb_put(b, &t->pw, 4) && wb_put(b, &t->ph, 4);
    ok = ok && wb_u32(b, (uint32_t)nbytes);
    for (int y = 0; ok && y < t->ph; y++) {
        for (int x = 0; ok && x < t->pw; x++) {
            uint32_t px = t->pixels[(size_t)y * t->pw + x];
            /* SNI pixmaps are big-endian ARGB */
            unsigned char argb[4] = {
                (unsigned char)(px >> 16), (unsigned char)(px >> 8),
                (unsigned char)px, (unsigned char)(px >> 24)
            };
            ok = wb_put(b, argb, 4);
        }
    }
    return ok;
}

/* append one dict entry { key : variant-string } to an a{sv} body
 * being built: the entry is a struct (aligns 8) and the variant is
 * written inline so its string u32 lands 4-aligned from the message
 * start (the whole point — see wb_variant_s) */
static bool wb_dict_entry_s(wbuf *entries, const char *key,
                             const char *value)
{
    return wb_align(entries, 8) && wb_string(entries, key)
           && wb_variant_s(entries, value);
}

/* the whole a{sv} body FDK answers GetAll with (and the same entry
 * set serves the single-property Get). Layout verified against a
 * gdbus/DBus daemon capture: u32 content length, pad 4 to the array's
 * 8-alignment, then the entries. */
static bool tray_props_body(wbuf *out, fdk_tray_icon *t)
{
    static const char *keys[] = {
        "Category", "Id", "Title", "ToolTip", "Status", "IconName"
    };
    wbuf entries = { 0 };
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof(keys) / sizeof(keys[0]); i++) {
        const char *v = tray_prop_string(t, keys[i]);
        ok = wb_dict_entry_s(&entries, keys[i], v ? v : "");
    }
    /* the pixmap entry — the shells read it on first paint */
    if (ok && t->pw > 0 && t->ph > 0 && t->pixels) {
        ok = wb_align(&entries, 8) && wb_string(&entries, "IconPixmap")
             && wb_variant_pixmap(&entries, t);
    }
    if (!ok) {
        free(entries.p);
        return false;
    }
    /* the array content starts 8-aligned (the elements are structs):
     * u32 length, then pad 4 — NOT 0 — to the 8 boundary */
    ok = wb_align(out, 4) && wb_u32(out, (uint32_t)entries.n)
         && wb_align(out, 8) && wb_put(out, entries.p, entries.n);
    free(entries.p);
    return ok;
}

/* one property as a Get reply: a variant (the same marshalling the
 * dict entry carries, without the key). */
static bool tray_prop_variant(wbuf *out, fdk_tray_icon *t, const char *key)
{
    if (strcmp(key, "IconPixmap") == 0 && t->pw > 0 && t->ph > 0
        && t->pixels)
        return wb_variant_pixmap(out, t);
    const char *v = tray_prop_string(t, key);
    return wb_variant_s(out, v ? v : "");
}

/* ------------------------------------------------------------ parsing ---
 * Incoming messages are UNTRUSTED (any client on the bus can reach
 * this socket once the watcher has our name), so the header is parsed
 * structurally — endianness byte, message type, then the typed fields
 * — never with substring scans over the raw bytes: a signal whose
 * body merely contained the text "GetAll" was once answered as a
 * property call, and any "Activate" inside "SecondaryActivate" fired
 * the click. Strings are handed out only as pointers whose in-place
 * NUL terminator has been verified, and every length field is checked
 * against the received bytes (and capped) before it is walked. */

/* caps on the fixed header's length fields: every message this client
 * legitimately receives (property calls, gestures, bus signals) is a
 * few hundred bytes; anything past these is junk, not a message */
#define DBUS_FIELDS_MAX 4096u
#define DBUS_BODY_MAX (64u * 1024u)

typedef struct {
    const unsigned char *p; /* the message bytes */
    size_t len;             /* received bytes, the message included */
    int be;                 /* endianness byte 'B' or 'l' */
    unsigned type;          /* message type from byte 1 */
    uint32_t serial;        /* fixed header, offset 8 */
    uint32_t body_len;      /* fixed header, offset 4 */
    uint32_t fields_len;    /* fixed header, offset 12 */
    size_t total;           /* 8-aligned header + body */
} dbus_hdr;

/* a u32 at `off`, in the message's own byte order */
static uint32_t rd_u32(const dbus_hdr *m, size_t off)
{
    const unsigned char *p = m->p + off;
    if (m->be)
        return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16
               | (uint32_t)p[2] << 8 | (uint32_t)p[3];
    return (uint32_t)p[0] | (uint32_t)p[1] << 8
           | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* validate the fixed header; false when malformed, truncated past
 * the caps, or claiming more bytes than were received */
static bool dbus_msg_parse(dbus_hdr *m, const unsigned char *p,
                           size_t len)
{
    m->p = p;
    m->len = len;
    if (len < 16)
        return false;
    if (p[0] == 'B') {
        m->be = 1; /* big-endian senders exist: byte-swap, don't
                    * misparse their lengths as little-endian */
    } else if (p[0] == 'l') {
        m->be = 0;
    } else {
        return false;
    }
    m->type = p[1];
    m->body_len = rd_u32(m, 4);
    m->serial = rd_u32(m, 8);
    m->fields_len = rd_u32(m, 12);
    if (m->fields_len > DBUS_FIELDS_MAX || m->body_len > DBUS_BODY_MAX)
        return false;
    if (16 + (size_t)m->fields_len > len)
        return false;
    size_t head = 16 + (size_t)m->fields_len;
    m->total = head + ((8 - head % 8) % 8) + (size_t)m->body_len;
    if (m->total > len)
        return false;
    return true;
}

/* One header field's STRING value ('s' or 'o' signature). The fields
 * array is a chain of 8-aligned (code, 'g' signature, value)
 * structs; the value is skipped with its own alignment so the walk
 * stays on real field boundaries. On a match *out points into the
 * message at a VERIFIED NUL-terminated string. */
static bool dbus_field_str(const dbus_hdr *m, unsigned code,
                           const char **out)
{
    size_t end = 16 + (size_t)m->fields_len;
    size_t i = 16;
    while (i + 2 <= end) {
        i = (i + 7) & ~(size_t)7; /* every field starts 8-aligned */
        if (i + 2 > end || i + 2 > m->len)
            break;
        unsigned fcode = m->p[i];
        size_t slen = m->p[i + 1];
        if (i + 2 + slen + 1 > end || i + 2 + slen + 1 > m->len)
            break;
        size_t after = i + 2 + slen + 1; /* past the signature + NUL */
        const unsigned char *sig = m->p + i + 2;
        if (slen == 1 && (sig[0] == 's' || sig[0] == 'o')) {
            /* a string value: align 4, u32 length, bytes, NUL */
            size_t at = (after + 3) & ~(size_t)3;
            if (at + 4 > m->len)
                return false;
            uint32_t n = rd_u32(m, at);
            /* the string must fit INSIDE the fields array and end
             * with its real NUL before an in-place pointer is legal */
            if ((size_t)n > m->fields_len
                || at + 4 + (size_t)n + 1 > end
                || m->p[at + 4 + n] != 0)
                return false;
            if (fcode == code) {
                *out = (const char *)(m->p + at + 4);
                return true;
            }
            i = at + 4 + (size_t)n + 1;
        } else if (slen == 1 && sig[0] == 'u') {
            size_t at = (after + 3) & ~(size_t)3;
            if (at + 4 > m->len)
                return false;
            i = at + 4;
        } else {
            /* 'g' signature values (and anything else) are 1-aligned
             * length-prefixed byte strings */
            i = after;
        }
    }
    return false;
}

/* the SECOND string in a Get call's body is the property name (the
 * first is the interface). Body strings are u32-length + bytes + NUL,
 * each 4-aligned from the message start. Verified NUL or NULL. */
static bool second_body_string(const dbus_hdr *m, const char **out)
{
    size_t head = 16 + (size_t)m->fields_len;
    size_t p = head + ((8 - head % 8) % 8);
    for (int str = 0; str < 2; str++) {
        if (p + 4 > m->len)
            return false;
        uint32_t n = rd_u32(m, p);
        if ((size_t)n > m->body_len || p + 4 + (size_t)n + 1 > m->len)
            return false;
        if (str == 1) {
            if (m->p[p + 4 + n] != 0)
                return false; /* the NUL must really be there */
            *out = (const char *)(m->p + p + 4);
            return true;
        }
        p += 4 + (size_t)n + 1;
        p = (p + 3) & ~(size_t)3;
    }
    return false;
}

/* the SENDER field (code 7, 's') of an incoming call: the caller's
 * unique bus name, needed to route our reply — this dbus-daemon does
 * not auto-route a reply from reply_serial alone (verified against a
 * live daemon: the same reply with an explicit DESTINATION field is
 * delivered, without it is dropped silently). */
static const char *call_sender(const dbus_hdr *m)
{
    const char *sender = NULL;
    dbus_field_str(m, 7, &sender);
    return sender;
}

/* answer the shell's method calls:
 *   org.kde.StatusNotifierItem Activate(x,y) — the click gesture
 *   org.freedesktop.DBus.Properties Get / GetAll on /StatusNotifierItem
 *     — the property service the shells poll before trusting the
 *       New* signals (some shells ask once at registration and never
 *       again: without these answers the icon shows up blank).
 *
 * Dispatch reads INTERFACE, MEMBER and PATH from the typed header
 * fields and compares the EXACT names — a signal carrying the text
 * "GetAll" in its body, or a SecondaryActivate, is not a property
 * call and must not be answered.
 *
 * One read() can deliver SEVERAL queued messages at once (the New*
 * signals we emitted plus the shell's call). Each is handled on its
 * own boundaries — reading the caller's serial from the first bytes
 * of the buffer would echo the WRONG serial (ours, not the caller's),
 * and the daemon silently discards such a reply; found by watching a
 * live daemon drop the reply while the bytes were individually valid.
 */
static void tray_answer_call(fdk_tray_icon *t, const dbus_hdr *m)
{
    if (m->type != 1) /* METHOD_CALL only */
        return;
    if (!m->serial)
        return; /* the daemon requires an echoable serial */

    const char *iface = NULL, *member = NULL, *path = NULL;
    dbus_field_str(m, 2, &iface);  /* INTERFACE */
    dbus_field_str(m, 3, &member); /* MEMBER */
    dbus_field_str(m, 1, &path);   /* PATH */

    bool is_getall = iface && member && path
                     && strcmp(iface, "org.freedesktop.DBus.Properties") == 0
                     && strcmp(member, "GetAll") == 0
                     && strcmp(path, "/StatusNotifierItem") == 0;
    bool is_get = !is_getall && iface && member && path
                  && strcmp(iface, "org.freedesktop.DBus.Properties") == 0
                  && strcmp(member, "Get") == 0
                  && strcmp(path, "/StatusNotifierItem") == 0;
    if (!is_getall && !is_get)
        return; /* not a property call on our item — nothing to answer */

    wbuf body = { 0 };
    bool ok;
    if (is_getall) {
        /* GetAll: the a{sv} body */
        ok = tray_props_body(&body, t);
    } else {
        /* Get: find the property name (the SECOND string in the body)
         * and answer with its variant */
        const char *key = NULL;
        ok = second_body_string(m, &key) && key
             && tray_prop_variant(&body, t, key);
    }
    if (!ok) {
        free(body.p);
        return;
    }

    /* the METHOD_RETURN: REPLY_SERIAL(5,'u') echoes the call's serial,
     * DESTINATION(6,'s') names the caller (this daemon drops a reply
     * without it), and the signature names the reply body's shape */
    const char *caller = call_sender(m);
    wbuf f = { 0 };
    ok = wb_field_u32(&f, 5, m->serial);
    if (ok && caller)
        ok = wb_field_str(&f, 6, caller);
    if (ok)
        ok = wb_field_sig(&f, 8, is_getall ? "a{sv}" : "v");
    wbuf m2 = { 0 };
    if (ok) {
        ok = wb_put(&m2, "l", 1) && wb_put(&m2, "\x02", 1)
             && wb_put(&m2, "\x00", 1) && wb_put(&m2, "\x01", 1)
             && wb_u32(&m2, (uint32_t)body.n)
             && wb_u32(&m2, ++t->serial)
             && wb_u32(&m2, (uint32_t)f.n) && wb_put(&m2, f.p, f.n);
        if (ok) {
            static const char zero[8] = { 0 };
            size_t pad = (8 - (m2.n & 7)) & 7;
            ok = wb_put(&m2, zero, pad) && wb_put(&m2, body.p, body.n);
        }
    }
    free(body.p);
    free(f.p);
    if (ok)
        tray_send(t, &m2);
    free(m2.p);
}

static void tray_handle_read(fdk_tray_icon *t)
{
    unsigned char buf[4096];
    ssize_t got = read(t->fd, buf, sizeof(buf) - 1);
    if (got < 0) {
        if (errno != EINTR) {
            /* a read error other than a stray signal means the bus is
             * gone — the same dead state a lost socket produces */
            close(t->fd);
            t->fd = -1;
        }
        return;
    }
    if (got == 0) { /* EOF: the daemon closed the connection */
        close(t->fd);
        t->fd = -1;
        return;
    }

    /* walk the queued messages on their real boundaries: every header
     * is validated first (endianness byte, bounded fields/body
     * lengths against the received bytes) and only the complete
     * messages are dispatched; a malformed or truncated one stops the
     * walk — its bytes are never re-interpreted mid-stream */
    size_t pos = 0;
    while (pos + 16 <= (size_t)got) {
        dbus_hdr m;
        if (!dbus_msg_parse(&m, buf + pos, (size_t)got - pos))
            break;
        if (m.type == 1 /* METHOD_CALL */) {
            const char *iface = NULL, *member = NULL;
            dbus_field_str(&m, 2, &iface);
            dbus_field_str(&m, 3, &member);
            if (iface && member
                && strcmp(iface, "org.kde.StatusNotifierItem") == 0
                && strcmp(member, "Activate") == 0) {
                if (t->on_activate)
                    t->on_activate(t->user);
            } else {
                tray_answer_call(t, &m);
            }
        }
        pos += m.total;
    }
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
    tray->pixels = fdk__mem_alloc((size_t)icon->w * (size_t)icon->h, 4);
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

#else /* _WIN32: the Shell_NotifyIcon bridge (the native tray) */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

struct fdk_tray_icon {
    NOTIFYICONDATAW nid;
    HWND sink;            /* the hidden callback window */
    void (*on_activate)(void *user);
    void *user;
    HICON icon;
};

static unsigned tray_ids; /* one callback message id per icon */

static LRESULT CALLBACK tray_proc(HWND hwnd, UINT msg, WPARAM wp,
                                  LPARAM lp)
{
    if (msg == WM_APP) {
        /* the Shell_NotifyIcon convention: wp = the id, lp = the
         * mouse message the shell reports over the icon */
        fdk_tray_icon *t = (fdk_tray_icon *)GetWindowLongPtrW(
            hwnd, GWLP_USERDATA);
        if (t && wp == t->nid.uID) {
            if (lp == WM_LBUTTONUP && t->on_activate)
                t->on_activate(t->user);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void tray_to_wide(const char *utf8, wchar_t *out, int cap)
{
    int n = 0;
    if (utf8 && *utf8)
        n = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)strlen(utf8),
                                out, cap - 1);
    out[n > 0 ? n : 0] = 0;
}

static HICON tray_icon_from_canvas(const fdk_canvas *icon)
{
    if (!icon || !icon->w || !icon->h)
        return NULL;
    /* ARGB straight into a 32-bpp bitmap: the same HICON route as
     * fdk__win32_set_icon in platform_win32.c (the icon owns its
     * copies of the planes) */
    int w = icon->w > 64 ? 64 : icon->w; /* the shell's largest slot */
    int h = icon->h > 64 ? 64 : icon->h;
    /* row-major RGBA source, scaled nearest-neighbour to w x h if the
     * canvas exceeded the slot */
    uint32_t *scaled = malloc((size_t)w * h * 4);
    if (!scaled)
        return NULL;
    for (int y = 0; y < h; y++) {
        int sy = (int)((int64_t)y * icon->h / h);
        for (int x = 0; x < w; x++) {
            int sx = (int)((int64_t)x * icon->w / w);
            uint32_t px = icon->pixels[sy * icon->w + sx];
            scaled[y * w + x] = px;
        }
    }
    HBITMAP color = CreateBitmap(w, h, 1, 32, scaled);
    free(scaled);
    HBITMAP mask = CreateBitmap(w, h, 1, 1, NULL);
    if (!color || !mask) {
        if (color)
            DeleteObject(color);
        if (mask)
            DeleteObject(mask);
        return NULL;
    }
    ICONINFO ii = { 0 };
    ii.fIcon = TRUE;
    ii.hbmColor = color;
    ii.hbmMask = mask;
    HICON hicon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return hicon;
}

fdk_tray_icon *fdk_tray_icon_create(const fdk_canvas *icon,
                                     const char *tooltip,
                                     void (*on_activate)(void *user),
                                     void *user)
{
    /* the sink window: the class is registered by the win32 backend's
     * init (a tray without a window is fine — the class is ours) */
    static const wchar_t cls[] = L"FDKTraySink";
    static bool registered;
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = tray_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls;
        if (!RegisterClassW(&wc)) {
            fdk__set_error("tray: RegisterClass failed (%lu)",
                           (unsigned long)GetLastError());
            return NULL;
        }
        registered = true;
    }
    fdk_tray_icon *t = calloc(1, sizeof(*t));
    if (!t) {
        fdk__set_error("tray: out of memory");
        return NULL;
    }
    t->sink = CreateWindowExW(0, cls, L"", WS_OVERLAPPED, 0, 0, 0, 0,
                               HWND_MESSAGE, NULL,
                               GetModuleHandleW(NULL), NULL);
    if (!t->sink) {
        fdk__set_error("tray: no sink window (%lu)",
                       (unsigned long)GetLastError());
        free(t);
        return NULL;
    }
    SetWindowLongPtrW(t->sink, GWLP_USERDATA, (LONG_PTR)t);
    t->on_activate = on_activate;
    t->user = user;
    t->icon = tray_icon_from_canvas(icon);
    memset(&t->nid, 0, sizeof(t->nid));
    t->nid.cbSize = sizeof(t->nid);
    t->nid.hWnd = t->sink;
    t->nid.uID = ++tray_ids;
    t->nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    t->nid.uCallbackMessage = WM_APP;
    t->nid.hIcon = t->icon;
    tray_to_wide(tooltip, t->nid.szTip, (int)(sizeof(t->nid.szTip)
                                              / sizeof(wchar_t)));
    if (!Shell_NotifyIconW(NIM_ADD, &t->nid)) {
        fdk__set_error("tray: Shell_NotifyIcon failed (%lu)",
                       (unsigned long)GetLastError());
        if (t->icon)
            DestroyIcon(t->icon);
        DestroyWindow(t->sink);
        free(t);
        return NULL;
    }
    return t;
}

void fdk_tray_icon_set_icon(fdk_tray_icon *tray, const fdk_canvas *icon)
{
    if (!tray)
        return;
    HICON ni = tray_icon_from_canvas(icon);
    if (!ni)
        return;
    if (tray->icon)
        DestroyIcon(tray->icon);
    tray->icon = ni;
    tray->nid.hIcon = ni;
    Shell_NotifyIconW(NIM_MODIFY, &tray->nid);
}

void fdk_tray_icon_destroy(fdk_tray_icon *tray)
{
    if (!tray)
        return;
    Shell_NotifyIconW(NIM_DELETE, &tray->nid);
    if (tray->icon)
        DestroyIcon(tray->icon);
    if (tray->sink)
        DestroyWindow(tray->sink);
    free(tray);
}

/* The pump core.c's event loop calls every iteration. On Windows the
 * tray needs no polling: Shell_NotifyIcon delivers the click callback
 * as the WM_APP message to the sink window above, and the win32
 * backend's message loop (platform_win32.c) already dispatches it on
 * the app's main thread — the same thread discipline the D-Bus pump
 * keeps on Linux. */
void fdk__tray_pump(void)
{
}

#endif
