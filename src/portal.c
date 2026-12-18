/* Desktop settings over the session bus. Only authentication and the
 * initial writes can block, so they run in a one-shot worker. */
#include "fdk_internal.h"
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <fcntl.h>
#include <math.h>
#include "dbus.h"

#define PORTAL "org.freedesktop.portal.Desktop"
#define PATH_DESKTOP "/org/freedesktop/portal/desktop"
#define SETTINGS "org.freedesktop.portal.Settings"
#define APPEARANCE "org.freedesktop.appearance"
#define BUS "org.freedesktop.DBus"

static const char *const keys[] = {"color-scheme", "accent-color", "reduced-motion"};
static int connection = -1, pending = -1;
static bool started;
static fdk_preferences current;
static unsigned char buffer[16 + DBUS_FIELDS_MAX + DBUS_BODY_MAX];
static size_t used;
static unsigned outstanding;

static bool request(int fd, unsigned serial, const char *name)
{
    wbuf body = {0}, message = {0};
    bool match = serial == 2;
    bool ok = (match || wb_string(&body, APPEARANCE))
              && wb_string(&body, name)
              && dbus_call(&message, serial, match ? BUS : PORTAL,
                           match ? "/org/freedesktop/DBus" : PATH_DESKTOP,
                           match ? BUS : SETTINGS, match ? "AddMatch" : "ReadOne",
                           match ? "s" : "ss", body.p, body.n)
              && write_all_fd(fd, message.p, message.n);
    free(body.p);
    free(message.p);
    return ok;
}

static void connect_portal(void *unused)
{
    (void)unused;
    int fd = bus_connect();
    if (fd < 0)
        return;
    char name[256];
    bool ok = fcntl(fd, F_SETFD, FD_CLOEXEC) == 0
              && bus_hello(fd, name, sizeof name) == BUS_OK
              && request(fd, 2, "type='signal',sender='" PORTAL "',path='"
                         PATH_DESKTOP "',interface='" SETTINGS "',member='SettingChanged'");
    for (unsigned i = 0; ok && i < 3; i++)
        ok = request(fd, i + 3, keys[i]);
    if (ok)
        pending = fd;
    else
        close(fd);
}

static void connected(void *unused)
{
    (void)unused;
    connection = pending;
    pending = -1;
    outstanding = 7;
}

static const char *string_at(const dbus_hdr *m, size_t *at)
{
    size_t i = (*at + 3) & ~(size_t)3;
    if (i + 4 > m->total)
        return NULL;
    size_t n = rd_u32(m, i);
    i += 4;
    if (n >= m->total - i || m->p[i+n] || memchr(m->p+i, 0, n))
        return NULL;
    *at = i + n + 1;
    return (const char *)m->p + i;
}

void fdk__portal_parse(fdk_preferences *prefs, unsigned *requests,
                       const unsigned char *data, size_t size)
{
    dbus_hdr header;
    if (!dbus_header(&header, data, size) || header.total != size)
        return;
    const dbus_hdr *m = &header;
    const char *fields[10] = {0}, *sig;
    uint32_t reply;
    if (!message_fields(m, &reply, &sig, fields))
        return;
    size_t at = m->total - m->body_len;
    unsigned key;
    if (m->type == 4 && !strcmp(sig, "ssv") && fields[1] && fields[2]
        && fields[3] && !strcmp(fields[1], PATH_DESKTOP)
        && !strcmp(fields[2], SETTINGS) && !strcmp(fields[3], "SettingChanged")) {
        const char *ns = string_at(m, &at);
        const char *name = string_at(m, &at);
        if (!ns || strcmp(ns, APPEARANCE) || !name)
            return;
        for (key = 0; key < 3 && strcmp(name, keys[key]); key++) {}
        if (key == 3)
            return;
    } else if (m->type == 2 && !strcmp(sig, "v") && reply >= 3 && reply <= 5) {
        key = reply - 3;
        if (!((*requests) & (1u << key)))
            return;
    } else {
        return;
    }
    const unsigned char *p = m->p;
    if (key == 1) {
        if (at + 7 > m->total || memcmp(p+at, "\005(ddd)\0", 7))
            return;
        at = (at + 14) & ~(size_t)7;
        if (at + 24 != m->total)
            return;
        int rgb[3];
        for (int c = 0; c < 3; c++, at += 8) {
            uint64_t bits = 0;
            for (int j = 0; j < 8; j++)
                bits = (bits << 8) | p[at + (m->be ? j : 7-j)];
            double value;
            memcpy(&value, &bits, sizeof value);
            if (!isfinite(value) || value < 0 || value > 1)
                return;
            rgb[c] = (int)(value * 255 + .5);
        }
        prefs->accent = FDK_RGB(rgb[0], rgb[1], rgb[2]);
    } else {
        if (at + 3 > m->total || memcmp(p+at, "\001u\0", 3))
            return;
        at = (at + 6) & ~(size_t)3;
        if (at + 4 != m->total)
            return;
        unsigned v = rd_u32(m, at);
        if (v > 2)
            return;
        if (key == 0)
            prefs->scheme = v == 1 ? FDK_THEME_DARK :
                             v == 2 ? FDK_THEME_LIGHT : FDK_THEME_UNKNOWN;
        else
            prefs->motion = (int)v;
    }
    (*requests) &= ~(1u << key);
}

static void receive_updates(void)
{
    for (unsigned turn = 0; turn < 32; turn++) {
        dbus_hdr m;
        if (used >= 16) {
            if (!dbus_header(&m, buffer, used))
                goto disconnected;
            if (used >= m.total) {
                fdk__portal_parse(&current, &outstanding, buffer, m.total);
                used -= m.total;
                memmove(buffer, buffer + m.total, used);
                continue;
            }
        }
        ssize_t got = recv(connection, buffer + used, sizeof buffer - used, MSG_DONTWAIT);
        if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            return;
        if (got <= 0)
            goto disconnected;
        used += (size_t)got;
    }
    return;
disconnected:
    close(connection);
    connection = -1;
    used = 0;
    current = (fdk_preferences){0};
}

void fdk__portal_read(fdk_preferences *prefs)
{
    if (!started && fdk__backend && getenv("DBUS_SESSION_BUS_ADDRESS")) {
        started = true;
        fdk_job_run(connect_portal, connected, NULL);
    }
    if (connection >= 0)
        receive_updates();
    if (current.scheme)
        prefs->scheme = current.scheme;
    if (current.accent)
        prefs->accent = current.accent;
    if (current.motion)
        prefs->motion = current.motion;
}

/* Called after all worker threads have joined. */
void fdk__portal_close(void)
{
    if (pending >= 0)
        close(pending);
    if (connection >= 0)
        close(connection);
    connection = pending = -1;
    started = false;
    used = 0;
    current = (fdk_preferences){0};
}
#else
void fdk__portal_read(fdk_preferences *prefs) { (void)prefs; }
void fdk__portal_close(void) {}
#endif
