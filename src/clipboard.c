/*
 * FDK — clipboard glue: dispatches to the active backend. The X11
 * implementation lives in platform_x11.c (selections), the Wayland one in
 * platform_wayland.c (wl_data_device).
 */
#include "fdk_internal.h"

#include <string.h>

int fdk_clipboard_set_text(const char *utf8)
{
    if (!utf8 || !*utf8) {
        fdk__set_error("clipboard: empty text");
        return -1;
    }
    size_t len = strlen(utf8);
    if (len > FDK_CLIPBOARD_MAX) {
        fdk__set_error("clipboard: text longer than FDK_CLIPBOARD_MAX");
        return -1;
    }
    if (!fdk__backend || !fdk__backend->clipboard_set) {
        fdk__set_error("clipboard: the %s backend has no clipboard",
                       fdk_backend_name());
        return -1;
    }
    return fdk__backend->clipboard_set(utf8, len);
}

int fdk_clipboard_get_text(char *buf, size_t cap, int timeout_ms)
{
    if (!buf || cap == 0)
        return 0;
    buf[0] = '\0';
    if (!fdk__backend || !fdk__backend->clipboard_get) {
        fdk__set_error("clipboard: the %s backend has no clipboard",
                       fdk_backend_name());
        return 0;
    }
    int n = fdk__backend->clipboard_get(buf, cap, timeout_ms);
    if (n < 0)
        return 0;
    if ((size_t)n >= cap)
        n = (int)cap - 1;
    buf[n] = '\0';
    return n;
}
