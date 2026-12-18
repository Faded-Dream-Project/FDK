/* notify.c — Phase 7: desktop notifications, exactly as fdk.h
 * declares: org.freedesktop.Notifications.Notify over the session bus
 * when a daemon owns it (a D-Bus client written in raw C — connect,
 * EXTERNAL auth, Hello, one marshalled method call, no libdbus), and
 * otherwise a self-drawn toast window that times out like the daemon
 * would. */

#include "fdk/fdk.h"
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include "dbus.h"

static int dbus_notify(int fd, const char *summary, const char *body,
                       int timeout_ms)
{
    char name[256];
    int result = bus_hello(fd, name, sizeof name);
    if (result != BUS_OK)
        return result;

    /* susssasa{sv}i: empty actions and hints. Even an empty dict
     * needs padding to its element alignment after the length. */
    wbuf b = { 0 }, m = { 0 };
    bool ok = wb_string(&b, "fdk") && wb_align(&b, 4) && wb_u32(&b, 0)
              && wb_string(&b, "") && wb_string(&b, summary)
              && wb_string(&b, body) && wb_align(&b, 4)
              && wb_u32(&b, 0) && wb_u32(&b, 0) && wb_align(&b, 8)
              && wb_u32(&b, (uint32_t)timeout_ms)
              && dbus_call(&m, 2, "org.freedesktop.Notifications",
                           "/org/freedesktop/Notifications",
                           "org.freedesktop.Notifications", "Notify",
                           "susssasa{sv}i", b.p, b.n)
              && write_all_fd(fd, m.p, m.n);
    free(b.p);
    free(m.p);
    return ok ? bus_reply(fd, 2, "u", NULL, 0) : BUS_INVALID;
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
        int sent = dbus_notify(fd, summary ? summary : "",
                                body ? body : "", timeout_ms);
        close(fd);
        if (sent == BUS_OK)
            return 0;
        if (sent == BUS_INVALID) {
            fdk__set_error("notify: invalid or missing bus reply");
            return -1;
        }
    }
#endif
    toast_run(summary, body, timeout_ms);
    return 0;
}
