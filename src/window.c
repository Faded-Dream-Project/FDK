/*
 * FDK — window lifecycle: the backend-independent half. The active backend
 * owns the platform half via fdk_backend (see fdk_internal.h).
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>

static char *fdk_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy)
        memcpy(copy, s, n);
    return copy;
}

fdk_window *fdk_window_create(const fdk_window_desc *desc)
{
    if (!fdk__backend) {
        fdk__set_error("fdk_window_create: fdk_init() was not called or failed");
        return NULL;
    }

    fdk_window_desc d = *desc;
    if (d.width <= 0)
        d.width = 640;
    if (d.height <= 0)
        d.height = 480;
    if (!d.title)
        d.title = "FDK";
    if (d.width < 1 || d.height < 1 || d.width > 32768 || d.height > 32768) {
        fdk__set_error("fdk_window_create: bad size %dx%d", d.width, d.height);
        return NULL;
    }

    fdk_window *win = calloc(1, sizeof(*win));
    if (!win) {
        fdk__set_error("fdk_window_create: out of memory");
        return NULL;
    }
    win->title = fdk_strdup(d.title);
    if (!win->title) {
        free(win);
        fdk__set_error("fdk_window_create: out of memory");
        return NULL;
    }
    win->resizable = d.resizable;
    win->min_w = d.min_width;
    win->min_h = d.min_height;

    if (fdk__canvas_alloc(&win->canvas, d.width, d.height) != 0) {
        free(win->title);
        free(win);
        return NULL; /* fdk__set_error already set */
    }

    if (fdk__backend->window_create(win, &d) != 0) {
        fdk__canvas_free(&win->canvas);
        free(win->title);
        free(win);
        return NULL; /* backend error, already recorded */
    }

    /* link into the global list */
    win->prev = NULL;
    win->next = fdk__window_list;
    if (fdk__window_list)
        fdk__window_list->prev = win;
    fdk__window_list = win;
    return win;
}

void fdk_window_destroy(fdk_window *win)
{
    if (!win)
        return;

    /* unlink first so backend events for this window are ignored */
    if (win->prev)
        win->prev->next = win->next;
    else
        fdk__window_list = win->next;
    if (win->next)
        win->next->prev = win->prev;

    fdk__backend->window_destroy(win);
    fdk__canvas_free(&win->canvas);
    free(win->title);
    free(win);
}

int fdk_window_set_cursor(fdk_window *win, fdk_cursor cursor)
{
    if (!win || !fdk__backend || !fdk__backend->window_set_cursor)
        return -1;
    if (cursor < 0 || cursor >= FDK_CURSOR_COUNT)
        return -1;
    fdk__backend->window_set_cursor(win, cursor);
    return 0;
}

void fdk_window_set_title(fdk_window *win, const char *title)
{
    if (!win || !title || !*title)
        return;
    char *copy = fdk_strdup(title);
    if (!copy)
        return;
    free(win->title);
    win->title = copy;
    if (fdk__backend->window_set_title)
        fdk__backend->window_set_title(win, copy);
}

void fdk_window_get_size(fdk_window *win, int *width, int *height)
{
    if (width)
        *width = win ? win->canvas.w : 0;
    if (height)
        *height = win ? win->canvas.h : 0;
}

bool fdk_window_should_close(fdk_window *win)
{
    return win ? win->should_close : true;
}

void fdk_window_request_close(fdk_window *win)
{
    if (!win)
        return;
    win->should_close = true;
    fdk_event ev = { .type = FDK_EVENT_WINDOW_CLOSE, .window = win };
    fdk__push_event(&ev);
}

fdk_canvas *fdk_window_canvas(fdk_window *win)
{
    return win ? &win->canvas : NULL;
}

void fdk_window_present(fdk_window *win)
{
    if (win && fdk__backend->present)
        fdk__backend->present(win);
}

int fdk__window_resized(fdk_window *win, int new_w, int new_h)
{
    if (!win || new_w < 1 || new_h < 1)
        return -1;
    if (new_w == win->canvas.w && new_h == win->canvas.h)
        return 0;
    if (fdk__canvas_alloc(&win->canvas, new_w, new_h) != 0)
        return -1;
    fdk_event ev = { .type = FDK_EVENT_WINDOW_RESIZE, .window = win };
    ev.as.resize.width = new_w;
    ev.as.resize.height = new_h;
    fdk__push_event(&ev);
    return 0;
}
