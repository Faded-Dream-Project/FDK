/*
 * FDK — unified event queue. Backends call fdk__push_event(); applications
 * pull with fdk_next_event / fdk_wait_event.
 */
#include <string.h>
#include "fdk_internal.h"

#include <stdio.h>
#include <time.h>
#include <stdlib.h>

#ifdef __linux__
#include <dirent.h>
static void device_field(const char *node, const char *field, char *out, size_t size)
{
    char path[384];
    snprintf(path,sizeof path,"/sys/class/input/%s/device/%s",node,field);
    FILE *f = fopen(path,"r");
    out[0] = 0;
    if (f) {
        if (fgets(out,(int)size,f)) out[strcspn(out,"\n")] = 0;
        fclose(f);
    }
}
#endif

int fdk_input_devices(fdk_input_device *out, int capacity)
{
    if (capacity < 0 || (capacity && !out)) return -1;
#ifdef __linux__
    DIR *dir = opendir("/sys/class/input");
    if (!dir) return -1;
    int count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *node = entry->d_name;
        if (strncmp(node,"event",5) || !node[5] ||
            node[5+strspn(node+5,"0123456789")]) continue;
        if (count < capacity) {
            fdk_input_device *d = out + count;
            char id[32];
            snprintf(d->node,sizeof d->node,"/dev/input/%.20s",node);
            device_field(node,"name",d->name,sizeof d->name);
            device_field(node,"id/vendor",id,sizeof id);
            d->vendor = (unsigned)strtoul(id,NULL,16);
            device_field(node,"id/product",id,sizeof id);
            d->product = (unsigned)strtoul(id,NULL,16);
        }
        count++;
    }
    closedir(dir);
    return count;
#else
    fdk__set_error("input device enumeration requires Linux sysfs");
    return -1;
#endif
}

#define FDK_EVENT_QUEUE 256

static fdk_event initial[FDK_EVENT_QUEUE];
static fdk_event *queue=initial;
static size_t head,count,capacity=FDK_EVENT_QUEUE;

void fdk__events_forget(fdk_window *win)
{
    if (!win) {
        if (queue!=initial) free(queue);
        queue=initial;
        capacity=FDK_EVENT_QUEUE;
        head=count=0;
        return;
    }
    size_t kept=0;
    for (size_t i=0;i<count;i++) {
        fdk_event *e=&queue[(head+i)%capacity];
        if (e->window!=win) queue[(head+kept++)%capacity]=*e;
    }
    count=kept;
}

/* the platform input-method hook behind fdk_ime_enable/disable: the
 * X11 backend speaks native XIM, Wayland uses zwp_text_input_v3,
 * Windows is a documented no-op */
/* the backend hooks; the weak defaults cover builds without the
 * backend in question (the Windows cross-build compiles neither
 * platform_xcb.c nor platform_wayland.c) */
__attribute__((weak)) void fdk__xcb_ime_notify(fdk_window *win, bool enable)
{
    (void)win;
    (void)enable;
}

__attribute__((weak)) void fdk__wl_ime_notify(fdk_window *win, bool enable)
{
    (void)win;
    (void)enable;
}

void fdk__ime_notify(fdk_window *win, bool enable)
{
    const char *b = win && win->backend_name ? win->backend_name : "";
    if (!strcmp(b, "x11"))
        fdk__xcb_ime_notify(win, enable);
    else if (!strcmp(b, "wayland"))
        fdk__wl_ime_notify(win, enable);
}

/* the focused window's input-method state: the purpose and the text
 * around the caret the backends send (or, for privacy purposes,
 * pointedly do not). One window at a time — the input method follows
 * the focus. */
static fdk_ime_purpose ime_purpose = FDK_IME_NORMAL;
static char ime_surrounding[256] = "";
static unsigned ime_cursor, ime_anchor;

/* the Wayland hook picks up new state while the text input is on */
__attribute__((weak)) void fdk__wl_ime_update(fdk_ime_purpose purpose,
                                              const char *text,
                                              unsigned cursor,
                                              unsigned anchor)
{
    (void)purpose;
    (void)text;
    (void)cursor;
    (void)anchor;
}

/* privacy: a password field never leaks its text to an input method */
static const char *ime_text_for_backend(void)
{
    return ime_purpose == FDK_IME_PASSWORD
                   || ime_purpose == FDK_IME_PIN
               ? "" : ime_surrounding;
}

void fdk_ime_set_hint(fdk_window *win, fdk_ime_purpose purpose)
{
    if (!win)
        return;
    if ((unsigned)purpose > FDK_IME_TERMINAL)
        purpose = FDK_IME_NORMAL;
    ime_purpose = purpose;
    if (purpose == FDK_IME_PASSWORD || purpose == FDK_IME_PIN) {
        memset(ime_surrounding,0,sizeof ime_surrounding);
        ime_cursor = ime_anchor = 0;
    }
    fdk__wl_ime_update(ime_purpose, ime_text_for_backend(), ime_cursor, ime_anchor);
}

bool fdk__ime_private(void)
{
    return ime_purpose == FDK_IME_PASSWORD || ime_purpose == FDK_IME_PIN;
}

void fdk_ime_set_surrounding(fdk_window *win, const char *text,
                             unsigned cursor, unsigned anchor)
{
    if (!win || !text) return;
    if (fdk__ime_private()) {
        text = "";
        cursor = anchor = 0;
    }
    size_t len = strlen(text);
    if (cursor > len) cursor = (unsigned)len;
    if (anchor > len) anchor = (unsigned)len;
    while (cursor && (text[cursor]&0xc0)==0x80) cursor--;
    while (anchor && (text[anchor]&0xc0)==0x80) anchor--;
    size_t cap = sizeof ime_surrounding - 1;
    size_t lo = cursor < anchor ? cursor : anchor;
    size_t hi = cursor > anchor ? cursor : anchor;
    size_t start = hi > cap ? hi-cap : 0;
    if (start > lo) {
        anchor = cursor;
        start = cursor > cap ? cursor-cap : 0;
    }
    while ((text[start]&0xc0)==0x80) start++;
    size_t end = len-start > cap ? start+cap : len;
    while (end>start && (text[end]&0xc0)==0x80) end--;
    memcpy(ime_surrounding,text+start,end-start);
    ime_surrounding[end-start] = 0;
    ime_cursor = cursor-start;
    ime_anchor = anchor-start;
    fdk__wl_ime_update(ime_purpose,ime_surrounding,ime_cursor,ime_anchor);
}

void fdk_ime_set_cursor_rect(fdk_window *win,int x,int y,int w,int h)
{
    if (!win || !win->backend_name || w<1 || h<1) return;
    if (win->ime_x==x && win->ime_y==y && win->ime_w==w && win->ime_h==h &&
        win->ime_scale==fdk_window_scale(win)) return;
    win->ime_x=x; win->ime_y=y; win->ime_w=w; win->ime_h=h;
    win->ime_scale=fdk_window_scale(win);
#ifdef FDK_HAVE_WAYLAND
    if (!strcmp(win->backend_name,"wayland")) fdk__wl_ime_rect(win);
#endif
#ifdef FDK_HAVE_XCB
    if (!strcmp(win->backend_name,"x11")) fdk__xcb_ime_rect(win);
#endif
}

void fdk_ime_enable(fdk_window *win)
{
    if (win)
        fdk__ime_notify(win, true);
}

void fdk_ime_disable(fdk_window *win)
{
    if (win)
        fdk__ime_notify(win, false);
}

void fdk__push_event(const fdk_event *ev)
{
    if (!ev)
        return;
    if (ev->window && (ev->type==FDK_EVENT_WINDOW_FOCUS_IN ||
                       ev->type==FDK_EVENT_WINDOW_FOCUS_OUT))
        fdk__state(ev->window,FDK_STATE_FOCUSED,
                   ev->type==FDK_EVENT_WINDOW_FOCUS_IN ? FDK_STATE_FOCUSED : 0);
    if (ev->window) {
        switch (ev->type) {
        case FDK_EVENT_POINTER_MOTION: case FDK_EVENT_POINTER_BUTTON:
        case FDK_EVENT_POINTER_WHEEL: case FDK_EVENT_KEY: case FDK_EVENT_IME:
        case FDK_EVENT_SCROLL: case FDK_EVENT_TOUCH: case FDK_EVENT_TABLET:
        case FDK_EVENT_GESTURE: case FDK_EVENT_TABLET_PAD:
        case FDK_EVENT_POINTER_RELATIVE:
            for (fdk_window *it=fdk__window_list;it;it=it->next)
                if (it->modal_parent==ev->window) return;
            break;
        default: break;
        }
    }
    if (count==capacity) {
        fdk_event *next=capacity<=SIZE_MAX/2/sizeof *next ?
            malloc(2*capacity*sizeof *next) : NULL;
        if (!next) {
            fdk__set_error("event queue: out of memory");
            return;
        }
        for (size_t i=0;i<count;i++) next[i]=queue[(head+i)%capacity];
        if (queue!=initial) free(queue);
        head=0;
        queue=next;
        capacity*=2;
    }
    size_t tail=(head+count)%capacity;
    queue[tail] = *ev;
    count++;
}

/* Whether anything is queued: core's pump asks before it reports what its
 * callbacks did (see FDK_EVENT_TICK). */
bool fdk__events_pending(void)
{
    return count > 0;
}

static bool pop(fdk_event *out)
{
    if (count == 0)
        return false;
    *out = queue[head];
    head = (head + 1) % capacity;
    count--;
    /* a close request takes effect when the app actually receives the
     * event, so events queued ahead of it are still delivered (backends
     * batch deliveries: a burst of input can arrive together with the
     * close request) */
    if (out->type == FDK_EVENT_WINDOW_CLOSE && out->window)
        out->window->should_close = true;
    return true;
}

bool fdk_next_event(fdk_event *out)
{
    if (!out)
        return false;
    if (count == 0 && fdk__backend && fdk__backend->pump)
        fdk__backend->pump(0); /* drain pending platform events, non-blocking */
    return pop(out);
}

bool fdk_wait_event(fdk_event *out, int timeout_ms)
{
    if (!out)
        return false;
    if (count == 0) {
        if (!fdk__backend || !fdk__backend->pump)
            return false;
        uint64_t deadline;
        if (timeout_ms >= 0) {
            deadline = fdk_time_ms() + (uint64_t)timeout_ms;
        } else {
            deadline = UINT64_MAX;
        }
        while (count == 0) {
            int remaining = -1;
            if (deadline != UINT64_MAX) {
                uint64_t now = fdk_time_ms();
                if (now >= deadline)
                    return false;
                uint64_t left = deadline - now;
                remaining = (left > INT32_MAX) ? INT32_MAX : (int)left;
            }
            fdk__backend->pump(remaining);
        }
    }
    return pop(out);
}
