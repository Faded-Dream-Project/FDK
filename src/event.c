/*
 * FDK — unified event queue. Backends call fdk__push_event(); applications
 * pull with fdk_next_event / fdk_wait_event.
 */
#include <string.h>
#include "fdk_internal.h"

#include <time.h>
#include <stdlib.h>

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
