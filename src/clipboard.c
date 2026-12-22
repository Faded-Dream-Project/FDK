/*
 * FDK — clipboard glue: dispatches to the active backend. The X11
 * implementation lives in platform_xcb.c (selections), the Wayland one in
 * platform_wayland.c (wl_data_device).
 */
#include "fdk_internal.h"

#include <string.h>
#include <limits.h>

int fdk_clipboard_set_text(const char *utf8)
{
    if (!utf8 || !*utf8) {
        fdk__set_error("clipboard: empty text");
        return -1;
    }
    size_t len = strlen(utf8);
    if (len > INT_MAX) {
        fdk__set_error("clipboard: text exceeds the int byte count");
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

#include <stdlib.h>

char *fdk_clipboard_read_text(int timeout_ms)
{
    if (!fdk__backend) return NULL;
    if (fdk__backend->clipboard_read) return fdk__backend->clipboard_read(timeout_ms);
    if (!strcmp(fdk_backend_name(),"x11") && fdk__backend->clipboard_get_format) {
        size_t n=0;
        unsigned char *data=fdk__backend->clipboard_get_format("UTF8_STRING",&n,timeout_ms);
        if (!data || n>=INT_MAX) { free(data); return NULL; }
        char *text=realloc(data,n+1);
        if (!text) { free(data); return NULL; }
        text[n]=0;
        return text;
    }
    /* Legacy text backends report bytes copied. Retry a full buffer to
       distinguish exact fits from truncated results. */
    size_t cap=65536;
    for (;;) {
        char *text=malloc(cap);
        if (!text) return NULL;
        int n=fdk_clipboard_get_text(text,cap,timeout_ms);
        if (n>0 && (size_t)n<cap-1) return text;
        free(text);
        if (!n || cap==INT_MAX) return NULL;
        cap=cap>INT_MAX/2 ? INT_MAX : cap*2;
    }
}
