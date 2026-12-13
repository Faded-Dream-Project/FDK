/*
 * tray.c — the system-tray icon, honest until the D-Bus session-bus
 * work (item E) lands. The header declares fdk_tray_icon_create/
 * set_icon/destroy; these stubs keep every program linking while
 * stating plainly, through fdk_last_error(), that no tray exists yet:
 * the XEmbed tray needs an X11 system tray manager (and a manager
 * owner to embed into), the Wayland one is StatusNotifierItem over
 * the session bus — neither is implemented today. When E lands this
 * file gains the real implementations and the stubs go away.
 */
#include "fdk_internal.h"

#include <string.h>

typedef struct fdk_tray_icon {
    char tooltip[128]; /* kept so set_icon/destroy validate the handle */
} fdk_tray_icon;

fdk_tray_icon *fdk_tray_icon_create(const fdk_canvas *icon,
                                     const char *tooltip,
                                     void (*on_activate)(void *user),
                                     void *user)
{
    (void)icon;
    (void)tooltip;
    (void)on_activate;
    (void)user;
    fdk__set_error("tray: no system tray available — the XEmbed tray "
                   "and StatusNotifierItem are not implemented yet");
    return NULL;
}

void fdk_tray_icon_set_icon(fdk_tray_icon *tray, const fdk_canvas *icon)
{
    (void)tray;
    (void)icon;
    /* unreachable today: create returns NULL */
}

void fdk_tray_icon_destroy(fdk_tray_icon *tray)
{
    (void)tray;
    /* unreachable today: create returns NULL */
}
