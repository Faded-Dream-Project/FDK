#ifndef FDK_DBUS_H
#define FDK_DBUS_H

#include <errno.h>
#include <stdio.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

/* ------------------------------------------------------------ marshal ---
 * A growable little-endian byte buffer. */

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

static inline bool wb_field_u32(wbuf *b, unsigned code, uint32_t v)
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

static bool bus_socket_path(char *out, size_t cap, const char *env)
{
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
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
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

/* Read exactly one frame at a time. Leave any coalesced successor in
 * the socket for the next call or the tray pump. Signals and unrelated
 * replies share a single deadline with the expected reply. */
static bool read_exact(int fd, unsigned char *p, size_t n, uint64_t deadline)
{
    while (n) {
        uint64_t now = fdk_time_ms();
        if (now >= deadline)
            return false;
        struct pollfd pollfd = { .fd = fd, .events = POLLIN };
        int rc = poll(&pollfd, 1, (int)(deadline - now));
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc <= 0)
            return false;
        ssize_t got = recv(fd, p, n, MSG_DONTWAIT);
        if (got < 0 && (errno == EINTR || errno == EAGAIN))
            continue;
        if (got <= 0)
            return false;
        p += got;
        n -= (size_t)got;
    }
    return true;
}

static bool auth_line(int fd, char *line, size_t cap)
{
    uint64_t deadline = fdk_time_ms() + 2000;
    for (size_t i = 0; i + 1 < cap; i++) {
        if (!read_exact(fd, (unsigned char *)&line[i], 1, deadline))
            return false;
        if (i && line[i-1] == '\r' && line[i] == '\n') {
            line[i+1] = 0;
            return true;
        }
    }
    return false;
}

static int bus_connect_address(const char *address)
{
    char path[108];
    if (!bus_socket_path(path, sizeof(path), address))
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un addr = { 0 };
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    struct timeval limit = { .tv_sec = 2 };
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit) < 0
        || setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit) < 0
        || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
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
    char line[256];
    if (!auth_line(fd, line, sizeof line) || strncmp(line, "OK ", 3)
        || !write_all_fd(fd, "NEGOTIATE_UNIX_FD\r\n", sizeof("NEGOTIATE_UNIX_FD\r\n") - 1)
        || !auth_line(fd, line, sizeof line)
        || !write_all_fd(fd, "BEGIN\r\n", 7)) {
        close(fd);
        return -1;
    }
    return fd;
}

static inline int bus_connect(void)
{
    return bus_connect_address(getenv("DBUS_SESSION_BUS_ADDRESS"));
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

/* Parse only the fixed header. The caller must obtain total bytes. */
static bool dbus_header(dbus_hdr *m, const unsigned char *p,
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
    if (p[3] != 1 || !m->serial || m->type < 1 || m->type > 4)
        return false;
    size_t head = 16 + (size_t)m->fields_len;
    m->total = head + ((8 - head % 8) % 8) + (size_t)m->body_len;
    return true;
}

/* Standard bus fields have one basic type per variant. Walk the full
 * array before trusting either REPLY_SERIAL or SIGNATURE. */
static bool message_fields(const dbus_hdr *m, uint32_t *serial, const char **sig,
                           const char **strings)
{
    size_t end = 16 + m->fields_len;
    unsigned seen = 0;
    *sig = "";
    *serial = 0;
    for (size_t i = 16; i < end;) {
        i = (i + 7) & ~(size_t)7;
        if (i + 4 > end || m->p[i+1] != 1 || m->p[i+3])
            return false;
        unsigned code = m->p[i], type = m->p[i+2];
        if (!code || code > 9 || (seen & (1u << code))
            || type != (unsigned char)" osssussgu"[code])
            return false;
        seen |= 1u << code;
        i += 4;
        if (type == 'u') {
            if (i + 4 > end)
                return false;
            if (code == 5)
                *serial = rd_u32(m, i);
            i += 4;
            continue;
        }
        size_t n;
        if (type == 'g' && i < end) {
            n = m->p[i++];
            if (code == 8)
                *sig = (const char *)m->p + i;
        } else if ((type == 's' || type == 'o') && i + 4 <= end) {
            n = rd_u32(m, i);
            i += 4;
        } else {
            return false;
        }
        if (n >= end - i || m->p[i+n] || memchr(m->p + i, 0, n))
            return false;
        if (strings)
            strings[code] = (const char *)m->p + i;
        i += n + 1;
    }
    return true;
}

static bool reply_fields(const dbus_hdr *m, uint32_t *serial, const char **sig)
{
    return message_fields(m, serial, sig, NULL) && *serial != 0;
}

enum bus_result { BUS_INVALID = -1, BUS_ERROR, BUS_OK };

static int bus_reply(int fd, uint32_t serial, const char *expected,
                     char *name, size_t cap)
{
    unsigned char frame[16 + DBUS_FIELDS_MAX + DBUS_BODY_MAX];
    uint64_t deadline = fdk_time_ms() + 2000;
    for (;;) {
        dbus_hdr m;
        if (!read_exact(fd, frame, 16, deadline)
            || !dbus_header(&m, frame, 16)
            || !read_exact(fd, frame + 16, m.total - 16, deadline))
            return BUS_INVALID;
        m.len = m.total;
        if (m.type != 2 && m.type != 3)
            continue;
        uint32_t reply;
        const char *sig;
        if (!reply_fields(&m, &reply, &sig))
            return BUS_INVALID;
        if (reply != serial)
            continue;
        if (m.type == 3)
            return BUS_ERROR;
        if (strcmp(sig, expected))
            return BUS_INVALID;
        if (!name)
            return m.body_len == (*expected ? 4u : 0u) ? BUS_OK : BUS_INVALID;
        size_t off = m.total - m.body_len;
        if (m.body_len < 7)
            return BUS_INVALID;
        size_t n = rd_u32(&m, off);
        const unsigned char *str = frame + off + 4;
        if (n != m.body_len - 5 || n >= cap || str[0] != ':' || str[n]
            || memchr(str, 0, n))
            return BUS_INVALID;
        memcpy(name, str, n + 1);
        return BUS_OK;
    }
}

static int bus_hello(int fd, char *name, size_t cap)
{
    wbuf m = { 0 };
    bool ok = dbus_call(&m, 1, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                        "org.freedesktop.DBus", "Hello", "", NULL, 0)
              && write_all_fd(fd, m.p, m.n);
    free(m.p);
    return ok ? bus_reply(fd, 1, "s", name, cap) : BUS_INVALID;
}

#endif
