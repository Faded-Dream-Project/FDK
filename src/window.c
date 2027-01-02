/*
 * FDK — window lifecycle: the backend-independent half. The active backend
 * owns the platform half via fdk_backend (see fdk_internal.h).
 */
#include "fdk_internal.h"
#include "gl_backend.h"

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

static bool csd_from_desc(fdk_csd_mode mode)
{
    if (mode == FDK_CSD_ON)
        return true;
    if (mode == FDK_CSD_OFF)
        return false;
#ifdef _WIN32
    /* the native Windows caption cannot be themed, so the default is
     * always FDK's own chrome; only an explicit FDK_CSD_OFF opts out */
    return true;
#else
    /* FDK_CSD_DEFAULT: CSD is on unless FDK_CSD is "0" */
    const char *e = getenv("FDK_CSD");
    return !(e && strcmp(e, "0") == 0);
#endif
}

/* ---------------------------------------------------- render backend ---
 * One rule for which present path a new window gets (the fdk.h block
 * above fdk_set_render_backend documents it): the backend knob says
 * auto / cpu / gpu; auto tries the GPU and silently keeps the CPU
 * path when no context comes up. fdk_set_render_backend() is the
 * full API; fdk_set_gpu(1/0) is the legacy alias for
 * FDK_RENDER_GPU/FDK_RENDER_CPU. Environment precedence:
 * FDK_RENDER=auto|cpu|gpu wins over FDK_GPU=1 (both set), and an
 * env override disables the API's later calls until it is cleared —
 * the tests pin a backend through the environment.
 */
static int fdk__render_backend = 0; /* FDK_RENDER_AUTO */
static bool fdk__render_env_checked;
static bool fdk__render_env_override;

static void read_render_env(void)
{
    if (fdk__render_env_checked) return;
    fdk__render_env_checked = true;
    const char *r = getenv("FDK_RENDER");
    if (r && !strcmp(r,"cpu")) fdk__render_backend = FDK_RENDER_CPU;
    else if (r && !strcmp(r,"gpu")) fdk__render_backend = FDK_RENDER_GPU;
    else if (r && !strcmp(r,"auto")) fdk__render_backend = FDK_RENDER_AUTO;
    else {
        const char *legacy = getenv("FDK_GPU");
        if (!legacy || !*legacy) return;
        fdk__render_backend = !strcmp(legacy,"0") ? FDK_RENDER_CPU : FDK_RENDER_GPU;
    }
    fdk__render_env_override = true;
}

int fdk_set_render_backend(fdk_render_backend backend)
{
    if (backend < FDK_RENDER_AUTO || backend > FDK_RENDER_GPU)
        return -1;
    read_render_env();
    if (!fdk__render_env_override) fdk__render_backend = backend;
    return 0;
}

const char *fdk_render_backend_name(void)
{
    return fdk__gpu_requested() ? "gpu" : "cpu";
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
    win->popup_parent=d.popup_parent;
    win->csd = !d.popup_parent && csd_from_desc(d.csd);
    win->buffer_scale = 1;
    win->pixel_scale = 1;
    win->scene_path = -1;
    if (!strcmp(fdk__backend->name,"x11")) {
        fdk_design design;
        fdk_design_current(&design);
        if (design.desktop_scale >= 1 && design.desktop_scale <= 4) {
            win->pixel_scale = design.desktop_scale;
            win->buffer_scale = (int)(design.desktop_scale + .5);
            d.width = (int)(d.width * design.desktop_scale + .5);
            d.height = (int)(d.height * design.desktop_scale + .5);
        }
    }

    /* the canvas holds the whole window: the app's content plus FDK's
     * chrome around it (desc width/height are content pixels; the
     * Wayland backend re-fits the canvas when its scale is known) */
    int title_h, edge_w;
    fdk__deco_metrics(win, &title_h, &edge_w);
    /* a canvas in a colour space the compositor shows (fdk_window_desc):
     * 16-bit samples in that space from the start; fdk__canvas_alloc
     * keeps the kind through resizes */
    if (d.color_space > FDK_COLOR_SRGB && d.color_space < FDK_COLOR_COUNT &&
        fdk__backend->color_space_supported &&
        fdk__backend->color_space_supported(d.color_space)) {
        win->canvas.deep16 = true;
        win->canvas.cspace = (int)d.color_space;
    }
    if (fdk__canvas_alloc(&win->canvas, d.width + 2 * edge_w,
                          d.height + title_h + edge_w) != 0) {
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
    win->backend_name = fdk__backend->name;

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

    /* the scene's GPU resources go while the context is still there */
    if (win->scene)
        fdk_window_set_scene(win, NULL);
    fdk__cursor_stop(win);
    for (;;) {
        fdk_window *child=NULL;
        for (fdk_window *it=fdk__window_list; it; it=it->next) {
            if (it->modal_parent==win) it->modal_parent=NULL;
            if (it->popup_parent==win) { child=it; break; }
        }
        if (!child) break;
        fdk_window_destroy(child);
    }
    /* unlink first so backend events for this window are ignored */
    if (win->prev)
        win->prev->next = win->next;
    else
        fdk__window_list = win->next;
    if (win->next)
        win->next->prev = win->prev;

    fdk__atspi_close(win);
    fdk__widgets_destroy(win);
    fdk__frameclock_destroy(win);
    fdk__backend->window_destroy(win);
    fdk__events_forget(win);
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
    fdk__cursor_stop(win);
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

void fdk_window_set_csd(fdk_window *win, bool csd)
{
    if (!win || win->csd == csd)
        return;
    /* keep the content size; the canvas grows or shrinks by the chrome */
    int old_th, old_ew;
    fdk__deco_metrics(win, &old_th, &old_ew);
    int cw = win->canvas.w - 2 * old_ew;
    int ch = win->canvas.h - old_th - old_ew;
    if (cw < 1)
        cw = 1;
    if (ch < 1)
        ch = 1;
    win->csd = csd;
    int th, ew;
    fdk__deco_metrics(win, &th, &ew);
    if (fdk__window_resized(win, cw + 2 * ew, ch + th + ew) != 0)
        return;
    /* the server's idea of the window size follows (X11: a real resize
     * request; Wayland: the compositor's next configure) */
    if (fdk__backend->window_resize)
        fdk__backend->window_resize(win, win->canvas.w, win->canvas.h);
    if (win->widgets)
        fdk__widgets_relayout(win);
}

bool fdk_window_csd(const fdk_window *win)
{
    return win ? win->csd : false;
}

void fdk_window_content_rect(const fdk_window *win, int *x, int *y, int *w,
                             int *h)
{
    if (!win) {
        if (x)
            *x = 0;
        if (y)
            *y = 0;
        if (w)
            *w = 0;
        if (h)
            *h = 0;
        return;
    }
    fdk__deco_content_rect(win, x, y, w, h);
}

bool fdk_window_should_close(fdk_window *win)
{
    return win ? win->should_close : true;
}

void fdk_window_set_should_close(fdk_window *win)
{
    if (win)
        win->should_close = true;
}

void fdk_window_request_close(fdk_window *win)
{
    if (!win)
        return;
    win->should_close = true;
    fdk_event ev = { .type = FDK_EVENT_WINDOW_CLOSE, .window = win };
    fdk__push_event(&ev);
}

void fdk_window_minimize(fdk_window *win)
{
    if (!win || !fdk__backend || !fdk__backend->window_minimize)
        return;
    fdk__backend->window_minimize(win);
}

void fdk_window_set_maximized(fdk_window *win, bool maximize)
{
    if (!win || !fdk__backend || !fdk__backend->window_maximize)
        return;
    fdk__backend->window_maximize(win, maximize);
}

bool fdk_window_maximized(const fdk_window *win)
{
    return win ? win->maximized : false;
}

fdk_canvas *fdk_window_canvas(fdk_window *win)
{
    return win ? &win->canvas : NULL;
}

void fdk_window_present(fdk_window *win)
{
    if (!win || !fdk__backend)
        return;
    /* damage-driven present: only the rectangles the primitives marked
     * go to the server; an app that drew nothing sends nothing. The
     * chrome (CSD) is repainted only when its look changed or the app
     * drew over it — an idle title bar costs nothing. */
    /* a window with a scene draws the scene's changes first (into the
     * canvas, or through GL in the backend's present) */
    if (win->scene)
        fdk__scene_present(win, win->scene);
    fdk_rect dmg[128];
    int n = fdk__canvas_take_damage(&win->canvas, dmg, 64);
    if (win->csd) {
        bool chrome_stale = fdk__deco_signature(win) != win->deco_sig;
        if (chrome_stale || fdk__deco_hits_chrome(win, dmg, n)) {
            fdk__deco_paint(win); /* marks the chrome rectangles */
            n += fdk__canvas_take_damage(&win->canvas, dmg + n, 64);
        }
    }
    if (n == 0)
        return;
    unsigned long px = 0;
    for (int i = 0; i < n; i++)
        px += (unsigned long)dmg[i].w * (unsigned long)dmg[i].h;
    win->last_present_pixels = px;
    if (fdk__backend->present_damage)
        fdk__backend->present_damage(win, dmg, n);
    else if (fdk__backend->present)
        fdk__backend->present(win);
}

unsigned long fdk_window_last_present_pixels(fdk_window *win)
{
    return win ? win->last_present_pixels : 0;
}

bool fdk_window_frame_pending(fdk_window *win)
{
    if (!win || !fdk__backend)
        return false;
    return fdk__backend->frame_pending ? fdk__backend->frame_pending(win)
                                       : false;
}

/* ---------------------------------------------------------------- threads */

static int g_render_threads;

int fdk_set_render_threads(int threads)
{
    int prev = g_render_threads;
    if (threads < 0)
        threads = 0;
    if (threads > 16)
        threads = 16;
    g_render_threads = threads;
    return prev;
}

int fdk__render_threads(void)
{
    return g_render_threads;
}

void fdk_set_gpu(int enable)
{
    fdk_set_render_backend(enable ? FDK_RENDER_GPU : FDK_RENDER_CPU);
}

bool fdk_gpu_active(const fdk_window *win)
{
    return win ? win->gpu : false;
}

bool fdk__gpu_requested(void)
{
    read_render_env();
    if (fdk__render_backend != FDK_RENDER_AUTO)
        return fdk__render_backend == FDK_RENDER_GPU;
#ifdef FDK_HAVE_XCB
    if (fdk__backend && !strcmp(fdk__backend->name,"x11"))
        return fdk__xcb_direct_rendering();
#endif
    return false;
}

fdk_color_space fdk_window_color_space(const fdk_window *win)
{
    return win ? fdk_canvas_get_color_space(&win->canvas) : FDK_COLOR_SRGB;
}

int fdk__window_resized(fdk_window *win, int new_w, int new_h)
{
    if (!win || new_w < 1 || new_h < 1)
        return -1;
    if (new_w == win->canvas.w && new_h == win->canvas.h)
        return 0;
    if (fdk__canvas_alloc(&win->canvas, new_w, new_h) != 0)
        return -1;
    if (win->scene)
        fdk_scene_invalidate_all(win->scene); /* the new canvas is blank */
    if (win->gl_ctx)
        fdk_gl_resized(win); /* the texture follows the canvas */
    fdk_event ev = { .type = FDK_EVENT_WINDOW_RESIZE, .window = win };
    ev.as.resize.width = new_w;
    ev.as.resize.height = new_h;
    fdk__push_event(&ev);
    return 0;
}

double fdk_window_scale(const fdk_window *win)
{
    if (!win) return 1;
    if (win->pixel_scale > 0) return win->pixel_scale;
    return win->buffer_scale > 0 ? win->buffer_scale : 1;
}

void fdk_window_cancel_close(fdk_window *win)
{
    if (win) win->should_close = false;
}
