/*
 * dnd.c — the widget-level drag-and-drop glue: the drop-target state
 * lives on the widget, the gesture itself in the backends (X11 XDND
 * v5 in platform_x11.c, wl_data_device in platform_wayland.c). This
 * file owns the public entry points and the hooks the widget layer
 * calls when data lands.
 */
#include "fdk_internal.h"
#include "widget_internal.h"

#include <stdio.h>
#include <string.h>

void fdk_widget_set_drop_mimes(fdk_widget *w, const char *const *mimes,
                                int n_mimes, fdk_drop_cb on_drop,
                                void *user)
{
    if (!w || !mimes || n_mimes <= 0 || !on_drop) {
        fdk__set_error("dnd: no widget, mimes or callback given");
        return;
    }
    w->n_drop_mimes = 0;
    for (int i = 0; i < n_mimes && i < 8; i++) {
        if (!mimes[i] || !*mimes[i])
            continue;
        snprintf(w->drop_mimes[w->n_drop_mimes],
                 sizeof w->drop_mimes[0], "%s", mimes[i]);
        w->n_drop_mimes++;
    }
    w->on_drop = on_drop;
    w->drop_user = user;
}

/* the backends call this when the gesture delivered bytes onto the
 * widget at window coordinates */
void fdk__dnd_deliver(fdk_widget *w, const char *mime,
                      const unsigned char *data, size_t len, int x, int y)
{
    if (!w || !w->on_drop)
        return;
    w->on_drop(w, mime, data, len, x, y);
}

/* does this widget accept the mime? the backends' target search */
bool fdk__dnd_accepts(fdk_widget *w, const char *mime)
{
    if (!w || !mime)
        return false;
    for (int i = 0; i < w->n_drop_mimes; i++)
        if (strcmp(w->drop_mimes[i], mime) == 0)
            return true;
    return false;
}

int fdk_drag_start(fdk_window *win, fdk_widget *source,
                   const char *const *mimes, int n_mimes,
                   fdk_clipboard_provider provider, void *user,
                   fdk_drag_end_cb on_end)
{
    (void)source;
    (void)provider;
    (void)user;
    (void)on_end;
    if (!win) {
        fdk__set_error("dnd: no window to drag from");
        return -1;
    }
    if (!mimes || n_mimes <= 0 || !provider) {
        fdk__set_error("dnd: no mimes or provider given");
        return -1;
    }
    if (!fdk__backend || !fdk__backend->drag_start) {
        fdk__set_error("dnd: the %s backend has no drag support",
                       fdk_backend_name());
        return -1;
    }
    return fdk__backend->drag_start(win, mimes, n_mimes);
}
