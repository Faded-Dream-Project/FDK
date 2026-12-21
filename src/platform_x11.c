/*
 * FDK — X11 backend. The only dependency beyond libc is libX11, the
 * display-server client library.
 *
 * Rendering: the canvas is an ARGB8888 buffer; it is wrapped directly in an
 * XImage (zero copy) whenever the visual layout matches, otherwise a
 * per-window scratch buffer converts on present. Input: keyboard text comes
 * from XLookupString (Latin-1), keysyms are mapped to FDK symbols.
 */
#include "fdk_internal.h"
#include "gl_backend.h"
#include "fdk/fdk_compose.h"
#include "fdk/fdk_unicode.h"

#ifdef FDK_HAVE_X11

#include <stdio.h>
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/Xlocale.h>
#include <poll.h>
#include <unistd.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Window xid;
    GC gc;
    XImage *img;        /* points at canvas memory (shared path) */
    uint32_t *convert;  /* scratch for visuals that need conversion */
    char *preedit;
    XIC ic;             /* input context (IME via XIM; NULL = built-in) */
    int last_key_released;   /* D1: keycode of the last KeyRelease */
    Time last_release_time;  /* D1: for auto-repeat detection */
    /* the geometry to restore to when a manual maximize un-maximizes
     * (no EWMH window manager: Xvfb, plain twm, ...) */
    bool have_restore;
    int rx, ry;
    unsigned rw, rh;
} x11_window;

/* the Motif hints property that asks the window manager not to
 * decorate: MWM_HINTS_DECORATIONS with decorations = 0 removes the
 * chrome — but a decorations-only request makes Openbox derive the
 * window *functions* from the decorations too: no titlebar means no
 * MWM_FUNC_MOVE, no border means no MWM_FUNC_RESIZE, and the WM then
 * silently ignores our _NET_WM_MOVERESIZE client messages (the drag
 * and the resize do nothing at all). So the request also declares
 * MWM_HINTS_FUNCTIONS with MWM_FUNC_ALL — the same combination GTK
 * sends for its CSD windows: all functions kept, zero chrome */
typedef struct {
    unsigned long flags, functions, decorations;
    long input_mode;
    unsigned long status;
} x11_motif_hints;
#define X11_MWM_HINTS_FUNCTIONS   1u
#define X11_MWM_FUNC_ALL          1u
#define X11_MWM_HINTS_DECORATIONS 2u

static Display *dpy;
static XIM im;                /* the input method, when one is reachable */
static struct fdk_compose *compose_engine; /* built-in dead keys */
static int scr;
static Visual *vis;
static int vis_depth;
static uint32_t vis_red, vis_green, vis_blue; /* masks of the chosen visual */
static bool vis_default; /* vis is the screen default visual */
static bool layout_shared; /* canvas pixels can back the XImage directly */
static Atom atom_wm_protocols, atom_wm_delete;
static Atom atom_clipboard, atom_utf8, atom_targets, atom_string, atom_text,
    atom_sel_prop, atom_incr, atom_image_png, atom_uri_list,
    atom_xdnd_aware, atom_xdnd_enter, atom_xdnd_position,
    atom_xdnd_status, atom_xdnd_leave, atom_xdnd_drop, atom_xdnd_finished;
/* EWMH + Motif: CSD window management */
static Atom atom_motif_hints, atom_netwm_state, atom_netwm_maxvert,
    atom_netwm_maxhorz, atom_netwm_moveresize, atom_net_supported,
    atom_net_wm_check, atom_netwm_fullscreen, atom_netwm_above,
    atom_netwm_opacity, atom_netwm_icon;

/* clipboard state: owned text + a hidden window that owns the selection */
static char *clip_text;
/* ---- XDND v5 (drag and drop): source side (we drag) + target side
 * (an XdndAware window receives). The drag itself is driven by the
 * pointer motion/release events the app already pumps. */
#define XDND_VERSION 5
static bool xdnd_source_active;
static Window xdnd_target_win;
static Atom xdnd_source_types[3];
static int xdnd_n_source_types;
static bool xdnd_drop_pending;
static Window xdnd_drop_win;
static int xdnd_drop_x, xdnd_drop_y; /* the LAST Position's root point */
static Atom clip_target_atoms[16]; /* TARGETS we advertise to peers */
static int clip_n_target_atoms;
static char *primary_text; /* our PRIMARY selection, when set through
                            * fdk_primary_set_text */
/* an INCR transfer we are serving (the provider's big bytes) */
#define INCR_CHUNK (64 * 1024)
static unsigned char *incr_data;
static size_t incr_len, incr_off;
static Window incr_requestor;
static Atom incr_property, incr_target;

static void incr_stash_free(void)
{
    free(incr_data);
    incr_data = NULL;
    incr_len = incr_off = 0;
    incr_requestor = None;
    incr_property = incr_target = None;
}

/* XGetAtomName into a fixed buffer (no leak on truncation) */
static void XGetAtomNameBuf(Atom a, char *buf, size_t cap)
{
    char *name = XGetAtomName(dpy, a);
    if (!name) {
        buf[0] = '\0';
        return;
    }
    snprintf(buf, cap, "%s", name);
    XFree(name);
}
static Window clip_win = None;
static bool chunk_ready;
static bool clip_got; /* SelectionNotify for our convert arrived */

/* core's wake pipe (async jobs): polled next to the X connection so a
 * finished job interrupts fdk_wait_event; -1 = none */
static int x11_wake_fd = -1;

static void x11_set_wake_fd(int fd)
{
    x11_wake_fd = fd;
}

/* --------------------------------------------------------------------- init */

/* keysym-name resolver for the compose engine: KeySym is unsigned
 * long on LP64, the engine works in uint32_t */
static uint32_t x11_resolve_keysym(const char *name)
{
    KeySym ks = XStringToKeysym(name);
    return (ks != NoSymbol && ks <= 0xFFFFFFFFu) ? (uint32_t)ks : 0;
}

static int x11_init(void)
{
    dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fdk__set_error("x11: cannot open display (DISPLAY=%s)",
                       getenv("DISPLAY") ? getenv("DISPLAY") : "");
        return -1;
    }
    /* IME (XIM): the locale decides the input method; without a
     * server the local method (Compose processing) is what most
     * Xlib builds provide. The built-in engine below is the
     * self-sufficient path when even that is missing. */
    setlocale(LC_CTYPE, "");
    if (XSetLocaleModifiers(""))
        im = XOpenIM(dpy, NULL, NULL, NULL);
    compose_engine = fdk_compose_open(x11_resolve_keysym);
    scr = DefaultScreen(dpy);
    vis = DefaultVisual(dpy, scr);
    vis_depth = DefaultDepth(dpy, scr);
    vis_default = true;

    /* We render into 32bpp images; we need a TrueColor visual at depth 24/32.
     * Default first, else search for one (and pay for a private colormap). */
    if (vis->class != TrueColor || (vis_depth != 24 && vis_depth != 32)) {
        XVisualInfo want;
        if (XMatchVisualInfo(dpy, scr, 24, TrueColor, &want) ||
            XMatchVisualInfo(dpy, scr, 32, TrueColor, &want)) {
            vis = want.visual;
            vis_depth = want.depth;
            vis_default = false;
        } else {
            fdk__set_error("x11: no TrueColor visual at depth 24/32");
            XCloseDisplay(dpy);
            dpy = NULL;
            return -1;
        }
    }
    vis_red = (uint32_t)vis->red_mask;
    vis_green = (uint32_t)vis->green_mask;
    vis_blue = (uint32_t)vis->blue_mask;

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (ImageByteOrder(dpy) != LSBFirst) {
#else
    if (ImageByteOrder(dpy) != MSBFirst) {
#endif
        fdk__set_error("x11: display byte order differs from host byte order");
        XCloseDisplay(dpy);
        dpy = NULL;
        return -1;
    }

    /* Zero-copy path when the visual is the classic 8:8:8 TrueColor layout. */
    layout_shared = vis_red == 0x00FF0000u && vis_green == 0x0000FF00u &&
                    vis_blue == 0x000000FFu;

    atom_wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    atom_wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    atom_clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    atom_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    atom_targets = XInternAtom(dpy, "TARGETS", False);
    atom_string = XInternAtom(dpy, "STRING", False);
    atom_text = XInternAtom(dpy, "TEXT", False);
    atom_sel_prop = XInternAtom(dpy, "FDK_SELECTION", False);
    atom_xdnd_aware = XInternAtom(dpy, "XdndAware", False);
    atom_xdnd_enter = XInternAtom(dpy, "XdndEnter", False);
    atom_xdnd_position = XInternAtom(dpy, "XdndPosition", False);
    atom_xdnd_status = XInternAtom(dpy, "XdndStatus", False);
    atom_xdnd_leave = XInternAtom(dpy, "XdndLeave", False);
    atom_xdnd_drop = XInternAtom(dpy, "XdndDrop", False);
    atom_xdnd_finished = XInternAtom(dpy, "XdndFinished", False);
    atom_incr = XInternAtom(dpy, "INCR", False);
    atom_image_png = XInternAtom(dpy, "image/png", False);
    atom_uri_list = XInternAtom(dpy, "text/uri-list", False);
    atom_motif_hints = XInternAtom(dpy, "_MOTIF_WM_HINTS", False);
    atom_netwm_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    atom_netwm_maxvert = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    atom_netwm_maxhorz = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    atom_netwm_moveresize = XInternAtom(dpy, "_NET_WM_MOVERESIZE", False);
    atom_net_supported = XInternAtom(dpy, "_NET_SUPPORTED", False);
    atom_netwm_fullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    atom_netwm_above = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
    atom_netwm_opacity = XInternAtom(dpy, "_NET_WM_WINDOW_OPACITY", False);
    atom_netwm_icon = XInternAtom(dpy, "_NET_WM_ICON", False);
    atom_net_wm_check = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False);
    return 0;
}

static Cursor x11_cursors[FDK_CURSOR_COUNT]; /* 0 = not created yet */

static void x11_shutdown(void)
{
    fdk_compose_close(compose_engine);
    compose_engine = NULL;
    if (im) XCloseIM(im);
    im = NULL;
    if (dpy) {
        for (int i = 0; i < FDK_CURSOR_COUNT; i++) {
            if (x11_cursors[i])
                XFreeCursor(dpy, x11_cursors[i]);
            x11_cursors[i] = None;
        }
        free(clip_text);
        clip_text = NULL;
        free(primary_text);
        primary_text = NULL;
        incr_stash_free();
        if (clip_win != None) {
            XDestroyWindow(dpy, clip_win);
            clip_win = None;
        }
        XCloseDisplay(dpy);
        dpy = NULL;
    }
    x11_wake_fd = -1; /* core closed the pipe */
}

/* ------------------------------------------------------------------ windows */

/* XIM edits are indexed in characters. Keep the whole composition even
 * when only its UTF-8 prefix fits in one public preedit event. */
static size_t xim_offset(const char *s, int chars)
{
    size_t i = 0;
    while (chars-- > 0 && s[i]) fdk_utf8_next(s, &i);
    return i;
}

static size_t xim_emit(fdk_window *win, int kind, const char *s, size_t n)
{
    fdk_event e = { .type = FDK_EVENT_IME, .window = win };
    e.as.ime.kind = kind;
    if (n >= sizeof e.as.ime.utf8) {
        n = sizeof e.as.ime.utf8 - 1;
        while (n && ((unsigned char)s[n] & 0xc0) == 0x80) n--;
    }
    memcpy(e.as.ime.utf8, s, n);
    fdk__push_event(&e);
    return n;
}

static void xim_done(XIM imethod, XPointer client, XPointer call)
{
    (void)imethod;
    (void)call;
    fdk_window *win = (void *)client;
    x11_window *st = win->backend;
    free(st->preedit);
    st->preedit = NULL;
    xim_emit(win, FDK_IME_PREEDIT, "", 0);
}

static int xim_start(XIC context, XPointer client, XPointer call)
{
    (void)context;
    xim_done(NULL, client, call);
    return -1;
}

static void xim_caret(XIM method, XPointer client, XPointer call)
{
    (void)method;
    (void)client;
    (void)call;
}

static void xim_draw(XIM method, XPointer client, XPointer call)
{
    (void)method;
    fdk_window *win = (void *)client;
    x11_window *st = win->backend;
    XIMPreeditDrawCallbackStruct *edit = (void *)call;
    if (!edit || edit->chg_first < 0 || edit->chg_length < 0) return;
    const char *old = st->preedit ? st->preedit : "";
    size_t first = xim_offset(old, edit->chg_first);
    const char *tail = old + first;
    tail += xim_offset(tail, edit->chg_length);
    XIMText *text = edit->text;
    size_t capacity = text ? (size_t)text->length * MB_CUR_MAX : 0;
    char *next = malloc(first + capacity + strlen(tail) + 1);
    if (!next) return;
    memcpy(next, old, first);
    size_t pos = first;
    if (text && text->encoding_is_wchar && text->string.wide_char) {
        mbstate_t state = {0};
        for (unsigned i = 0; i < text->length; i++) {
            size_t n = wcrtomb(next + pos, text->string.wide_char[i], &state);
            if (n == (size_t)-1) { free(next); return; }
            pos += n;
        }
    } else if (text && text->string.multi_byte) {
        size_t n = xim_offset(text->string.multi_byte, text->length);
        if (n > capacity) { free(next); return; }
        memcpy(next + pos, text->string.multi_byte, n);
        pos += n;
    }
    strcpy(next + pos, tail);
    free(st->preedit);
    st->preedit = next;
    xim_emit(win, FDK_IME_PREEDIT, next, strlen(next));
}

static XIC xim_create(fdk_window *win, Window xid)
{
    union { XICProc start; XIMProc callback; } fn = { .start = xim_start };
    XIMCallback start = { (XPointer)win, fn.callback };
    XIMCallback done = { (XPointer)win, xim_done };
    XIMCallback draw = { (XPointer)win, xim_draw };
    XIMCallback caret = { (XPointer)win, xim_caret };
    XVaNestedList attrs = XVaCreateNestedList(0, XNPreeditStartCallback, &start,
        XNPreeditDoneCallback, &done, XNPreeditDrawCallback, &draw,
        XNPreeditCaretCallback, &caret, NULL);
    XIC ic = NULL;
    if (attrs) {
        ic = XCreateIC(im, XNInputStyle, XIMPreeditCallbacks | XIMStatusNothing,
                       XNClientWindow, xid, XNFocusWindow, xid,
                       XNPreeditAttributes, attrs, NULL);
        XFree(attrs);
    }
    if (!ic)
        ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                       XNClientWindow, xid, XNFocusWindow, xid, NULL);
    return ic;
}

/* Whether an EWMH window manager is alive: the root advertises
 * _NET_SUPPORTING_WM_CHECK (pointing at a client window that points
 * back) and _NET_SUPPORTED contains the atom. Evaluated per drag, not
 * cached: a WM can start after FDK did (Xvfb runs with none). */
static bool x11_ewmh_has(Atom atom)
{
    Window root = RootWindow(dpy, scr);
    Atom type;
    int fmt;
    unsigned long n, left;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, root, atom_net_wm_check, 0, 1, False, XA_WINDOW,
                           &type, &fmt, &n, &left, &data) != Success ||
        !data || type != XA_WINDOW || n < 1) {
        if (data)
            XFree(data);
        return false;
    }
    Window check = *(Window *)data;
    XFree(data);
    /* the advertised window must point back (a stale property from a
     * dead WM would otherwise survive) */
    if (XGetWindowProperty(dpy, check, atom_net_wm_check, 0, 1, False,
                           XA_WINDOW, &type, &fmt, &n, &left,
                           &data) != Success || !data || type != XA_WINDOW ||
        n < 1 || *(Window *)data != check) {
        if (data)
            XFree(data);
        return false;
    }
    XFree(data);
    if (XGetWindowProperty(dpy, root, atom_net_supported, 0, 1024, False,
                           XA_ATOM, &type, &fmt, &n, &left, &data) != Success)
        return false;
    bool found = false;
    if (data && type == XA_ATOM) {
        Atom *atoms = (Atom *)data;
        for (unsigned long i = 0; i < n; i++)
            if (atoms[i] == atom)
                found = true;
    }
    if (data)
        XFree(data);
    return found;
}

/* _NET_WM_STATE of the window: the maximized flag follows the WM's
 * word (PropertyNotify drives this) */
static void x11_sync_maximized(fdk_window *win)
{
    x11_window *st = win->backend;
    Atom type;
    int fmt;
    unsigned long n, left;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, st->xid, atom_netwm_state, 0, 64, False,
                           XA_ATOM, &type, &fmt, &n, &left, &data) != Success)
        return;
    bool vert = false, horz = false;
    if (data && type == XA_ATOM) {
        Atom *atoms = (Atom *)data;
        for (unsigned long i = 0; i < n; i++) {
            if (atoms[i] == atom_netwm_maxvert)
                vert = true;
            if (atoms[i] == atom_netwm_maxhorz)
                horz = true;
        }
    }
    if (data)
        XFree(data);
    win->maximized = vert && horz;
}

static int x11_window_create(fdk_window *win, const fdk_window_desc *desc)
{
    x11_window *st = calloc(1, sizeof(*st));
    if (!st) {
        fdk__set_error("x11: out of memory");
        return -1;
    }
    win->backend = st;

    Window root = RootWindow(dpy, scr);
    XSetWindowAttributes attrs;
    attrs.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask |
                       KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | PropertyChangeMask |
                       EnterWindowMask | LeaveWindowMask |
                       FocusChangeMask;
    attrs.bit_gravity = NorthWestGravity; /* keep top-left on resize */
    /* The server fills newly exposed areas (the first map, and every
     * pixel a resize adds) with this before the app's next present.
     * Without it the X background is undefined and the flash is white
     * until FDK repaints; the dark theme colour is what the canvas and
     * the chrome start from. */
    attrs.background_pixel = BlackPixel(dpy, scr);

    void *gl_state = NULL;
    Visual *gl_vis = NULL;
    int gl_depth = 0;
    Colormap gl_cmap = 0;
    bool gpu_win = fdk__gpu_requested() &&
                   fdk_gl_choose_visual_x11(dpy, &gl_vis, &gl_depth,
                                            &gl_cmap, &gl_state);
    if (gpu_win) {
        /* Phase 6: the window lives on the GL visual so the context is
         * direct; the CPU path stays available as the fallback */
        attrs.colormap = gl_cmap;
        st->xid = XCreateWindow(dpy, root, 0, 0, (unsigned)win->canvas.w,
                                (unsigned)win->canvas.h, 0, gl_depth,
                                InputOutput, gl_vis,
                                CWEventMask | CWBitGravity | CWBackPixel |
                                    CWColormap,
                                &attrs);
    } else if (vis_default) {
        st->xid = XCreateWindow(dpy, root, 0, 0, (unsigned)win->canvas.w,
                                (unsigned)win->canvas.h, 0, CopyFromParent,
                                InputOutput, CopyFromParent,
                                CWEventMask | CWBitGravity | CWBackPixel,
                                &attrs);
    } else {
        attrs.colormap = XCreateColormap(dpy, root, vis, AllocNone);
        st->xid = XCreateWindow(dpy, root, 0, 0, (unsigned)win->canvas.w,
                                (unsigned)win->canvas.h, 0, vis_depth, InputOutput,
                                vis, CWEventMask | CWBitGravity | CWBackPixel |
                                         CWColormap,
                                &attrs);
    }
    if (!st->xid) {
        fdk__set_error("x11: XCreateWindow failed");
        free(st);
        return -1;
    }

    if (gpu_win)
        fdk_gl_init_x11(win, dpy, st->xid, gl_state);
    st->gc = XCreateGC(dpy, st->xid, 0, NULL);

    if (im) st->ic = xim_create(win, st->xid);

    XStoreName(dpy, st->xid, win->title);
    /* XdndAware (XDND v5): peers may drag onto this window */
    {
        long v = XDND_VERSION;
        XChangeProperty(dpy, st->xid, atom_xdnd_aware, XA_ATOM, 32,
                        PropModeReplace, (unsigned char *)&v, 1);
    }
    XClassHint class;
    class.res_name = (char *)(desc->app_id ? desc->app_id : "fdk");
    class.res_class = (char *)"FDK";
    XSetClassHint(dpy, st->xid, &class);
    XSetWMProtocols(dpy, st->xid, &atom_wm_delete, 1);

    /* CSD: no WM chrome, FDK draws its own */
    if (win->csd) {
        x11_motif_hints mwh;
        memset(&mwh, 0, sizeof(mwh));
        mwh.flags = X11_MWM_HINTS_FUNCTIONS | X11_MWM_HINTS_DECORATIONS;
        mwh.functions = X11_MWM_FUNC_ALL; /* movable, resizable, closable */
        mwh.decorations = 0; /* nothing: not even a border */
        XChangeProperty(dpy, st->xid, atom_motif_hints, atom_motif_hints, 32,
                        PropModeReplace, (unsigned char *)&mwh,
                        (int)(sizeof(mwh) / sizeof(long)));
    }

    XSizeHints hints;
    memset(&hints, 0, sizeof(hints));
    if (!win->resizable || win->min_w > 0 || win->min_h > 0) {
        hints.flags |= PMinSize;
        /* the app's minimum is in content pixels; the chrome adds to it */
        int dth, dew;
        fdk__deco_metrics(win, &dth, &dew);
        if (win->resizable) {
            hints.min_width = win->min_w + 2 * dew;
            hints.min_height = win->min_h + dth + dew;
        } else {
            hints.min_width = win->canvas.w;
            hints.min_height = win->canvas.h;
            hints.flags |= PMaxSize;
            hints.max_width = win->canvas.w;
            hints.max_height = win->canvas.h;
        }
    }
    if (hints.flags)
        XSetWMNormalHints(dpy, st->xid, &hints);

    XMapWindow(dpy, st->xid);
    XFlush(dpy);
    return 0;
}

static void x11_window_destroy(fdk_window *win)
{
    if (win->gl_ctx)
        fdk_gl_teardown(win);
    x11_window *st = win->backend;
    if (!st)
        return;
    if (st->img) {
        st->img->data = NULL; /* canvas memory is ours, not Xlib's */
        XDestroyImage(st->img);
    }
    free(st->convert);
    if (dpy) {
        if (st->ic) XDestroyIC(st->ic);
        free(st->preedit);
        XFreeGC(dpy, st->gc);
        XDestroyWindow(dpy, st->xid);
        XFlush(dpy);
    }
    free(st);
    win->backend = NULL;
}

static void x11_window_set_title(fdk_window *win, const char *title)
{
    x11_window *st = win->backend;
    XStoreName(dpy, st->xid, title);
    XFlush(dpy);
}

/* ------------------------------------------------------------------ present */

/* Rebuild the XImage whenever the canvas changed size. */
static int ensure_image(fdk_window *win)
{
    x11_window *st = win->backend;
    fdk_canvas *cv = &win->canvas;

    if (st->img &&
        (st->img->width != cv->w || st->img->height != cv->h)) {
        st->img->data = NULL;
        XDestroyImage(st->img);
        st->img = NULL;
        free(st->convert);
        st->convert = NULL;
    }
    if (st->img)
        return 0;

    size_t bytes = cv->stride * (size_t)cv->h;
    uint8_t *data = (uint8_t *)cv->pixels;
    if (!layout_shared) {
        st->convert = malloc(bytes);
        if (!st->convert) {
            fdk__set_error("x11: out of memory for conversion buffer");
            return -1;
        }
        data = (uint8_t *)st->convert;
    }

    XImage *img = calloc(1, sizeof(XImage));
    if (!img) {
        free(st->convert);
        st->convert = NULL;
        fdk__set_error("x11: out of memory");
        return -1;
    }
    img->width = cv->w;
    img->height = cv->h;
    img->xoffset = 0;
    img->format = ZPixmap;
    img->data = (char *)data;
    img->byte_order = ImageByteOrder(dpy);
    img->bitmap_unit = BitmapUnit(dpy);
    img->bitmap_bit_order = BitmapBitOrder(dpy);
    img->bitmap_pad = 32;
    img->depth = vis_depth;
    img->bytes_per_line = (int)cv->stride;
    img->bits_per_pixel = 32;
    img->red_mask = vis_red;
    img->green_mask = vis_green;
    img->blue_mask = vis_blue;
    if (XInitImage(img) == 0) {
        fdk__set_error("x11: XInitImage rejected the image");
        free(img);
        free(st->convert);
        st->convert = NULL;
        return -1;
    }
    st->img = img;
    return 0;
}

static void convert_pixels(fdk_window *win)
{
    x11_window *st = win->backend;
    fdk_canvas *cv = &win->canvas;
    size_t row = cv->stride / 4;

    /* channel -> visual mask mapping */
    uint32_t masks[3] = { vis_red, vis_green, vis_blue };
    int shifts[3], widths[3];
    for (int i = 0; i < 3; i++) {
        shifts[i] = 0;
        while ((masks[i] >> shifts[i] & 1u) == 0)
            shifts[i]++;
        widths[i] = 0;
        for (uint32_t m = masks[i] >> shifts[i]; m; m >>= 1)
            widths[i]++;
    }
    const uint8_t channels[3] = { 16, 8, 0 }; /* r, g, b bit positions */
    size_t n = row * (size_t)cv->h;
    for (size_t i = 0; i < n; i++) {
        fdk_color c = cv->pixels[i];
        uint32_t px = 0;
        for (int k = 0; k < 3; k++) {
            uint32_t v = (c >> channels[k]) & 0xFFu;
            if (widths[k] != 8)
                v = (v * ((1u << widths[k]) - 1u) + 127u) / 255u;
            px |= v << shifts[k];
        }
        st->convert[i] = px;
    }
}

static void x11_present(fdk_window *win)
{
    x11_window *st = win->backend;
    if (!dpy || !st || !st->xid)
        return;
    if (win->gl_ctx) {
        fdk_gl_present(win, NULL, 0); /* stale texture: full upload */
        return;
    }
    if (ensure_image(win) != 0)
        return;
    if (st->convert)
        convert_pixels(win);
    fdk_canvas *cv = &win->canvas;
    XPutImage(dpy, st->xid, st->gc, st->img, 0, 0, 0, 0, (unsigned)cv->w,
              (unsigned)cv->h);
    XFlush(dpy);
}

/* damage-driven present: one XPutImage per damaged rectangle. The
 * shared-memory XImage points at the canvas, so the source offsets are
 * the rectangle itself; the conversion path converts the whole canvas
 * into the scratch and puts the rectangles from there. */
static void x11_present_damage(fdk_window *win, const fdk_rect *rects,
                               int n)
{
    x11_window *st = win->backend;
    if (!dpy || !st || !st->xid || n <= 0)
        return;
    if (win->gl_ctx) {
        fdk_gl_present(win, rects, n); /* upload the damage only */
        return;
    }
    if (ensure_image(win) != 0)
        return;
    if (st->convert)
        convert_pixels(win);
    for (int i = 0; i < n; i++) {
        XPutImage(dpy, st->xid, st->gc, st->img, rects[i].x, rects[i].y,
                  rects[i].x, rects[i].y, (unsigned)rects[i].w,
                  (unsigned)rects[i].h);
    }
    XFlush(dpy);
}

/* -------------------------------------------------------------------- input */

static fdk_window *find_by_xid(Window xid)
{
    for (fdk_window *w = fdk__window_list; w; w = w->next)
        if (((x11_window *)w->backend)->xid == xid)
            return w;
    return NULL;
}

static uint32_t keysym_to_fdk(KeySym k)
{
    switch (k) {
    case XK_Escape: return FDK_KEY_ESCAPE;
    case XK_Return: return FDK_KEY_ENTER;
    case XK_BackSpace: return FDK_KEY_BACKSPACE;
    case XK_Tab: return FDK_KEY_TAB;
    case XK_Left: return FDK_KEY_LEFT;
    case XK_Up: return FDK_KEY_UP;
    case XK_Right: return FDK_KEY_RIGHT;
    case XK_Down: return FDK_KEY_DOWN;
    case XK_Home: return FDK_KEY_HOME;
    case XK_End: return FDK_KEY_END;
    case XK_Prior: return FDK_KEY_PAGE_UP;
    case XK_Next: return FDK_KEY_PAGE_DOWN;
    case XK_Delete: return FDK_KEY_DELETE;
    case XK_F1: return FDK_KEY_F1;
    case XK_F2: return FDK_KEY_F2;
    case XK_F3: return FDK_KEY_F3;
    case XK_F4: return FDK_KEY_F4;
    case XK_F5: return FDK_KEY_F5;
    case XK_F6: return FDK_KEY_F6;
    case XK_F7: return FDK_KEY_F7;
    case XK_F8: return FDK_KEY_F8;
    case XK_F9: return FDK_KEY_F9;
    case XK_F10: return FDK_KEY_F10;
    case XK_F11: return FDK_KEY_F11;
    case XK_F12: return FDK_KEY_F12;
    default: return FDK_KEY_NONE;
    }
}

static void push_close(fdk_window *win)
{
    /* should_close takes effect when the app pops the event (src/event.c),
     * so input queued ahead of the close is still delivered */
    fdk_event ev = { .type = FDK_EVENT_WINDOW_CLOSE, .window = win };
    fdk__push_event(&ev);
}

/* ------------------------------------------------------------ csd drags ---
 * The chrome's move/resize: an EWMH window manager (Openbox, mutter,
 * kwin, labwc's X11 mode...) is told _NET_WM_MOVERESIZE and drives the
 * drag itself — the same message GTK sends for its CSD. Without a WM
 * (Xvfb, a bare X server) FDK grabs the pointer and moves/resizes
 * directly, so CSD works everywhere.
 */


/* ------------------------------------------------------------- XDND v5 ---
 * send an XDND ClientMessage */
static Window clip_window(void);

static void xdnd_send(Window w, Atom type, long l0, long l1, long l2,
                      long l3, long l4)
{
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.xclient.type = ClientMessage;
    ev.xclient.window = w;
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = l0;
    ev.xclient.data.l[1] = l1;
    ev.xclient.data.l[2] = l2;
    ev.xclient.data.l[3] = l3;
    ev.xclient.data.l[4] = l4;
    XSendEvent(dpy, w, False, NoEventMask, &ev);
    XFlush(dpy);
}

/* the deepest visible child of 'w' containing the parent-relative
 * point (recursively — the drop target under the drag's position);
 * a manual tree walk because a synthetic gesture has no real
 * pointer for XQueryPointer */
static Window xdnd_window_at(Window w, int px, int py)
{
    Window root_ret, parent, *kids = NULL;
    unsigned nkids = 0;
    if (!XQueryTree(dpy, w, &root_ret, &parent, &kids, &nkids))
        return w;
    /* the children list is bottom-to-top in stacking order: scan from
     * the END so the topmost window at the point wins */
    for (int i = (int)nkids - 1; i >= 0; i--) {
        Window child = kids[i];
        Window cret;
        int cx, cy;
        unsigned int cw, ch, bw, depth;
        if (XGetGeometry(dpy, child, &cret, &cx, &cy, &cw, &ch, &bw,
                         &depth) == False)
            continue;
        if (px >= cx && py >= cy && px < cx + (int)cw && py < cy + (int)ch) {
            Window deep = xdnd_window_at(child, px - cx, py - cy);
            if (kids)
                XFree(kids);
            return deep;
        }
    }
    if (kids)
        XFree(kids);
    return w;
}

static void xdnd_source_motion(fdk_window *win, int root_x, int root_y)
{
    Window root = RootWindow(dpy, scr);
    Window target = xdnd_window_at(root, root_x, root_y);
    if (target == root)
        target = None; /* nobody under the pointer */
    if (target != xdnd_target_win) {
        if (xdnd_target_win != None)
            xdnd_send(xdnd_target_win, atom_xdnd_leave,
                      (long)((x11_window *)win->backend)->xid, 0, 0, 0, 0);
        xdnd_target_win = target;
        if (target != None)
            /* l1 bit 0: three types follow in l2..l4; else ONE in
             * l2 and the rest are zero (the target must not read them) */
            xdnd_send(target, atom_xdnd_enter,
                      (long)((x11_window *)win->backend)->xid,
                      ((long)XDND_VERSION << 24)
                          | (xdnd_n_source_types >= 3 ? 1 : 0),
                      (long)xdnd_source_types[0],
                      xdnd_n_source_types > 1
                          ? (long)xdnd_source_types[1] : 0,
                      xdnd_n_source_types > 2
                          ? (long)xdnd_source_types[2] : 0);
    }
    if (target != None)
        xdnd_send(target, atom_xdnd_position,
                  (long)((x11_window *)win->backend)->xid, 0,
                  root_x, root_y, CurrentTime);
}

/* the release: tell the target the data is coming (XdndDrop) and
 * mark the gesture done; the target answers Finished after reading
 * the selection */
static void xdnd_source_drop(fdk_window *win)
{
    if (xdnd_target_win != None) {
        xdnd_send(xdnd_target_win, atom_xdnd_drop,
                  (long)((x11_window *)win->backend)->xid, 0, CurrentTime,
                  0, 0);
    }
    xdnd_source_active = false;
    xdnd_target_win = None;
}

/* the backend hook: fdk_drag_start registered the mimes; the motion
 * events of the gesture then drive enter/position, the release drops */
static int x11_drag_start(fdk_window *win, const char *const *mimes,
                          int n_mimes)
{
    if (!win || !win->backend || n_mimes <= 0)
        return -1;
    xdnd_n_source_types = 0;
    for (int i = 0; i < n_mimes && i < 3; i++)
        xdnd_source_types[xdnd_n_source_types++] =
            XInternAtom(dpy, mimes[i], False);
    xdnd_source_active = true;
    xdnd_target_win = None;
    return 0;
}

/* the TARGET side: our XdndAware window under a foreign drag */
static void xdnd_target_status(Window source, fdk_window *win,
                                bool accepts)
{
    xdnd_send(source, atom_xdnd_status,
              (long)((x11_window *)win->backend)->xid,
              (accepts ? 1 : 0) | 2, 0, 0, 0);
}

static void handle_event(XEvent *ev);

static void x11_apply_drag_rect(x11_window *st, const fdk__drag *drag,
                                int ptr_root_x, int ptr_root_y)
{
    int nx, ny, nw, nh;
    fdk__drag_rect(drag, ptr_root_x, ptr_root_y, &nx, &ny, &nw, &nh);
    if (drag->act == FDK__DECO_ACT_MOVE) {
        XMoveWindow(dpy, st->xid, (int)nx, (int)ny);
    } else {
        XMoveResizeWindow(dpy, st->xid, (int)nx, (int)ny, (unsigned)nw,
                          (unsigned)nh);
        /* the configure the resize triggers is dispatched by the drag
         * loop's own event pass (handle_event -> fdk__window_resized);
         * the live repaint comes on that pass */
    }
    XFlush(dpy);
}

/* A drag that began on a motion (the threshold path): the motion that
 * crossed the threshold is the first position to apply — without this,
 * a drag with a single motion (a fast flick, or the WM replaying the
 * pointer history at grab time) resizes nothing at all. */
static void x11_manual_drag(fdk_window *win, fdk__deco_action act,
                            int start_root_x, int start_root_y,
                            bool already_grabbed)
{
    x11_window *st = win->backend;
    Window root = RootWindow(dpy, scr);

    /* the window's geometry at the moment the drag begins: the shared
     * drag math (drag.c) computes every later rect from it and the
     * press's root position, which the ButtonPress handler recorded.
     * The coordinates must be root-relative: XGetGeometry reports the
     * client's offset inside its WM frame (usually 0,0), and feeding
     * that back to XMoveResizeWindow teleports the window to the
     * root's top-left corner on every resize. */
    Window wret;
    int gx, gy;
    unsigned int bw, depth;
    unsigned int rw, rh;
    XGetGeometry(dpy, st->xid, &wret, &gx, &gy, &rw, &rh, &bw, &depth);
    Window child;
    if (XTranslateCoordinates(dpy, st->xid, root, 0, 0, &gx, &gy,
                              &child) == False) {
        gx = gy = 0;
    }
    fdk__drag drag;
    fdk__drag_begin(&drag, win, act);
    drag.base_x = gx;
    drag.base_y = gy;
    /* an X11 CSD window has no WM frame: the canvas clamps are the
     * server-side clamps as they are */
    if (drag.press_root_x == 0 && drag.press_root_y == 0) {
        /* a drag that started without a recorded press (the threshold
         * path can begin on motion): the pointer's current root
         * position is the reference */
        Window rr, cr;
        int px, py;
        unsigned int mask;
        if (XQueryPointer(dpy, root, &rr, &cr, &drag.press_root_x,
                          &drag.press_root_y, &px, &py, &mask) == False) {
            fdk__deco_drag_done(win);
            return;
        }
    }
    if (start_root_x || start_root_y) {
        x11_apply_drag_rect(st, &drag, start_root_x, start_root_y);
    }

    if (!already_grabbed) {
        XGrabPointer(dpy, st->xid, True,
                     PointerMotionMask | ButtonReleaseMask | ButtonPressMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
    }
    XEvent ev;
    XNextEvent(dpy, &ev);
    for (;;) {
        int last_x = 0, last_y = 0;
        bool have_motion = false, have_cfg = false, released = false;
        XEvent cfg;
        memset(&cfg, 0, sizeof cfg);

        /* Drain the events already queued as one batch. Only the last
         * pointer position and the last window size in the batch
         * matter: applying every intermediate motion made a fast drag
         * replay hundreds of old sizes after the pointer had stopped,
         * reallocating and presenting the whole canvas for each one.
         * That backlog was the X11-only resize lag. XEventsQueued
         * (QueuedAlready) bounds the batch to events already in hand,
         * so a pointer that keeps moving cannot starve the resize. */
        for (;;) {
            if (ev.type == MotionNotify) {
                if (!released) {
                    last_x = ev.xmotion.x_root;
                    last_y = ev.xmotion.y_root;
                    have_motion = true;
                }
            } else if (ev.type == ButtonRelease) {
                released = true;
            } else if (ev.type == ConfigureNotify &&
                       find_by_xid(ev.xconfigure.window) == win) {
                cfg = ev; /* the newest configure wins */
                have_cfg = true;
            } else {
                /* everything else keeps flowing (exposes, property
                 * notify, other windows) while the pointer is ours */
                if (!im || !XFilterEvent(&ev, None))
                    handle_event(&ev);
            }
            if (XEventsQueued(dpy, QueuedAlready) <= 0)
                break;
            XNextEvent(dpy, &ev);
        }

        if (have_motion)
            x11_apply_drag_rect(st, &drag, last_x, last_y);
        if (have_cfg) {
            handle_event(&cfg);
            fdk__drag_reconfigured(win); /* the window follows the frame
                                          * live while it is resized */
        }
        if (released)
            break;
        /* The app loop is blocked inside this drag. Exposes handled
         * above (a move that took the window off-screen and back) have
         * marked damage; upload it now so the restored content appears
         * while the pointer is still held, not when the loop resumes. */
        fdk_window_present(win);
        XNextEvent(dpy, &ev);
    }
    /* the grab belongs to this drag whichever function took it: drop
     * it now or the pointer stays frozen to this window */
    XUngrabPointer(dpy, CurrentTime);
    XFlush(dpy);
    fdk__deco_drag_done(win);
}

static void x11_deco_start(fdk_window *win, fdk__deco_action act, int x_root,
                           int y_root)
{
    if (getenv("FDK_CSD_DEBUG"))
        fprintf(stderr, "csd: start act=%d at (%d,%d)\n", (int)act, x_root,
                y_root);
    if (x11_ewmh_has(atom_netwm_moveresize)) {
        /* _NET_WM_MOVERESIZE directions: NW N NE E SE S SW W MOVE */
        static const long dirs[] = { 0, 1, 2, 3, 4, 5, 6, 7 };
        long dir = act == FDK__DECO_ACT_MOVE
                       ? 8
                       : dirs[act - FDK__DECO_ACT_RESIZE_NW];
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage;
        ev.xclient.window = ((x11_window *)win->backend)->xid;
        ev.xclient.message_type = atom_netwm_moveresize;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = x_root;
        ev.xclient.data.l[1] = y_root;
        ev.xclient.data.l[2] = dir;
        ev.xclient.data.l[3] = 1; /* the button the drag started with */
        ev.xclient.data.l[4] = 1; /* source: application */
        XSendEvent(dpy, RootWindow(dpy, scr), False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        XFlush(dpy);
        if (getenv("FDK_CSD_DEBUG"))
            fprintf(stderr, "csd: EWMH _NET_WM_MOVERESIZE dir=%ld sent\n",
                    dir);
        /* Some window managers advertise _NET_WM_MOVERESIZE and then
         * ignore it (Openbox did exactly that on the user's desktop).
         * Racing the WM for the pointer settles it without a fixed
         * sleep: if our grab wins we drive the drag immediately; if the
         * WM already grabbed, the grab fails and it drives instead.
         * The old code waited up to 240 ms for motion before deciding,
         * which was exactly the lag felt at the start of every CSD
         * move/resize. */
        XSync(dpy, False);
        int grab = XGrabPointer(
            dpy, ((x11_window *)win->backend)->xid, True,
            PointerMotionMask | ButtonReleaseMask | ButtonPressMask,
            GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        if (grab == GrabSuccess) {
            if (getenv("FDK_CSD_DEBUG"))
                fprintf(stderr, "csd: EWMH ignored — manual drag takes "
                                "over immediately\n");
            x11_manual_drag(win, act, x_root, y_root, true);
            return;
        }
        if (getenv("FDK_CSD_DEBUG"))
            fprintf(stderr, "csd: WM grabbed the pointer (%d), drag is "
                            "WM-driven\n", grab);
        fdk__deco_drag_done(win); /* the WM owns the pointer now */
        return;
    }
    if (getenv("FDK_CSD_DEBUG"))
        fprintf(stderr, "csd: no EWMH moveresize: manual drag\n");
    x11_manual_drag(win, act, x_root, y_root, false);
}

static void x11_minimize(fdk_window *win)
{
    x11_window *st = win->backend;
    XIconifyWindow(dpy, st->xid, scr);
    XFlush(dpy);
}

static void x11_maximize(fdk_window *win, bool maximize)
{
    x11_window *st = win->backend;
    if (win->maximized == maximize)
        return;
    if (x11_ewmh_has(atom_netwm_state)) {
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage;
        ev.xclient.window = st->xid;
        ev.xclient.message_type = atom_netwm_state;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = maximize ? 1 : 0; /* _NET_WM_STATE_ADD/REMOVE */
        ev.xclient.data.l[1] = (long)atom_netwm_maxvert;
        ev.xclient.data.l[2] = (long)atom_netwm_maxhorz;
        ev.xclient.data.l[3] = 1; /* source: application */
        XSendEvent(dpy, RootWindow(dpy, scr), False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &ev);
        XFlush(dpy);
        return; /* PropertyNotify confirms the state */
    }
    /* no WM: resize to the root ourselves, restore on un-maximize */
    if (maximize) {
        Window wret;
        int gx, gy;
        unsigned int bw, depth;
        XTranslateCoordinates(dpy, st->xid, RootWindow(dpy, scr), 0, 0, &gx,
                              &gy, &wret);
        XGetGeometry(dpy, st->xid, &wret, &gx, &gy, &st->rw, &st->rh, &bw,
                     &depth);
        st->rx = gx;
        st->ry = gy;
        st->have_restore = true;
        XMoveResizeWindow(dpy, st->xid, 0, 0,
                          (unsigned)XDisplayWidth(dpy, scr),
                          (unsigned)XDisplayHeight(dpy, scr));
        win->maximized = true;
    } else {
        if (st->have_restore)
            XMoveResizeWindow(dpy, st->xid, st->rx, st->ry, st->rw, st->rh);
        win->maximized = false;
    }
    XFlush(dpy);
}

static void x11_resize_window(fdk_window *win, int w, int h)
{
    XResizeWindow(dpy, ((x11_window *)win->backend)->xid, (unsigned)w,
                  (unsigned)h);
    XFlush(dpy);
}

/* Each deletion acknowledges exactly one chunk, including the initial
 * size hint. Do not overwrite another requestor's in-flight transfer. */
static bool selection_send(XSelectionRequestEvent const *req, Atom property,
                           const void *data, size_t n)
{
    if (n <= INCR_CHUNK) {
        XChangeProperty(dpy, req->requestor, property, req->target, 8,
                        PropModeReplace, data, (int)n);
        return true;
    }
    if (incr_data || n > UINT32_MAX) return false;
    incr_data = malloc(n);
    if (!incr_data) return false;
    memcpy(incr_data, data, n);
    incr_len = n;
    incr_off = 0;
    incr_target = req->target;
    incr_requestor = req->requestor;
    incr_property = property;
    XSelectInput(dpy, req->requestor, PropertyChangeMask);
    unsigned long hint = n;
    XChangeProperty(dpy, req->requestor, property, atom_incr, 32,
                    PropModeReplace, (unsigned char *)&hint, 1);
    return true;
}

static void handle_event(XEvent *ev)
{
    fdk_window *win;
    switch (ev->type) {
    case Expose:
        win = find_by_xid(ev->xexpose.window);
        if (win) {
            /* The server dropped these pixels (the window moved partly
             * off-screen and back, something covering it moved away, a
             * resize uncovered a strip). The retained canvas still has
             * the right pixels, so mark the rectangle damaged and let
             * the next present upload it instead of leaving the area
             * blank until the app happens to draw there again. */
            fdk__canvas_damage(&win->canvas, ev->xexpose.x,
                               ev->xexpose.y, ev->xexpose.width,
                               ev->xexpose.height);
            if (ev->xexpose.count == 0) {
                fdk_event e = { .type = FDK_EVENT_WINDOW_EXPOSE,
                                .window = win };
                fdk__push_event(&e);
            }
        }
        break;
    case ConfigureNotify:
        win = find_by_xid(ev->xconfigure.window);
        if (win &&
            (ev->xconfigure.width != win->canvas.w ||
             ev->xconfigure.height != win->canvas.h)) {
            fdk__window_resized(win, ev->xconfigure.width,
                                ev->xconfigure.height);
            fdk_event e = { .type = FDK_EVENT_WINDOW_EXPOSE, .window = win };
            fdk__push_event(&e);
        }
        break;
    case PropertyNotify:
        win = find_by_xid(ev->xproperty.window);
        if (win && ev->xproperty.atom == atom_netwm_state)
            x11_sync_maximized(win); /* the WM's maximize word */
        /* the INCR chunk loop: a requestor deleting the INCR property
         * asks for the next chunk */
        if (ev->xproperty.window == clip_win && ev->xproperty.atom == atom_sel_prop &&
            ev->xproperty.state == PropertyNewValue)
            chunk_ready = true;
        if (incr_data && ev->xproperty.window == incr_requestor &&
            ev->xproperty.atom == incr_property &&
            ev->xproperty.state == PropertyDelete) {
            size_t take = incr_len - incr_off;
            if (take > INCR_CHUNK) take = INCR_CHUNK;
            XChangeProperty(dpy, incr_requestor, incr_property, incr_target,
                            8, PropModeReplace, incr_data + incr_off, (int)take);
            incr_off += take;
            if (!take) {
                if (incr_requestor != clip_win)
                    XSelectInput(dpy, incr_requestor, NoEventMask);
                incr_stash_free();
            }
            XFlush(dpy);
        }
        break;
    case ClientMessage:
        win = find_by_xid(ev->xclient.window);
        if (win && ev->xclient.message_type == atom_wm_protocols &&
            (Atom)ev->xclient.data.l[0] == atom_wm_delete)
            push_close(win);
        if (getenv("FDK_DEBUG_XDND") && ev->xclient.message_type
            != atom_wm_protocols) {
            char *nm = XGetAtomName(dpy, ev->xclient.message_type);
            fprintf(stderr, "[xdnd] %s win=%lu l0=%lx l2=%lx l3=%lx\n",
                    nm ? nm : "?", (unsigned long)ev->xclient.window,
                    ev->xclient.data.l[0], ev->xclient.data.l[2],
                    ev->xclient.data.l[3]);
            if (nm)
                XFree(nm);
        }
        if (ev->xclient.message_type == atom_xdnd_enter && win) {
            long flags = ev->xclient.data.l[1];
            xdnd_source_types[0] = (Atom)ev->xclient.data.l[2];
            if (flags & 1) {
                xdnd_source_types[1] = (Atom)ev->xclient.data.l[3];
                xdnd_source_types[2] = (Atom)ev->xclient.data.l[4];
                xdnd_n_source_types = 3;
            } else {
                xdnd_n_source_types = 1;
            }
            break;
        }
        if (ev->xclient.message_type == atom_xdnd_position && win) {
            /* l2/l3 are ROOT coordinates (XDND v5): remember the
             * point (the Drop message carries none) and translate into
             * the window's local coordinates for the widget search */
            xdnd_drop_x = (int)ev->xclient.data.l[2];
            xdnd_drop_y = (int)ev->xclient.data.l[3];
            int wx = 0, wy = 0;
            {
                Window child;
                XTranslateCoordinates(
                    dpy, RootWindow(dpy, scr),
                    ((x11_window *)win->backend)->xid,
                    (int)ev->xclient.data.l[2], (int)ev->xclient.data.l[3],
                    &wx, &wy, &child);
            }
            fdk_widget *hit = fdk__widget_at(win, wx, wy);
            bool accepts = false;
            for (int i = 0; i < xdnd_n_source_types && i < 3; i++) {
                if (xdnd_source_types[i] == None)
                    continue;
                char *nm = XGetAtomName(dpy, xdnd_source_types[i]);
                if (nm) {
                    accepts = accepts || fdk__dnd_accepts(hit, nm);
                    XFree(nm);
                }
            }
            xdnd_target_status((Window)ev->xclient.data.l[0], win, accepts);
            break;
        }
        if (ev->xclient.message_type == atom_xdnd_drop && win) {
            /* the drop: request the source's selection in the first
             * type it offered (Enter's list); the answer arrives as
             * SelectionNotify and delivers below */
            xdnd_drop_pending = true;
            xdnd_drop_win = ((x11_window *)win->backend)->xid;
            {
                Window child;
                int lx = 0, ly = 0;
                XTranslateCoordinates(
                    dpy, RootWindow(dpy, scr),
                    ((x11_window *)win->backend)->xid,
                    xdnd_drop_x, xdnd_drop_y, &lx, &ly, &child);
                xdnd_drop_x = lx;
                xdnd_drop_y = ly;
            }
            clip_got = false;
            Atom drop_target = xdnd_source_types[0] != None
                                   ? xdnd_source_types[0]
                                   : atom_utf8;
            XConvertSelection(dpy, atom_clipboard, drop_target,
                              atom_sel_prop, clip_window(), CurrentTime);
            XFlush(dpy);
            xdnd_send((Window)ev->xclient.data.l[0], atom_xdnd_finished,
                      (long)((x11_window *)win->backend)->xid, 0, 0, 0, 0);
            break;
        }
        if (ev->xclient.message_type == atom_xdnd_leave && win)
            break; /* the drag left our window */
        break;
    case SelectionRequest: {
        /* someone pastes from us: answer TARGETS, the text targets and
         * any format we offered (the provider renders it), with INCR
         * for sizes that do not fit one property reply */
        const XSelectionRequestEvent *req = &ev->xselectionrequest;
        if (getenv("FDK_DEBUG_XDND"))
            fprintf(stderr,
                    "[xdnd] SelectionRequest req=%lu sel=%lu target=%lu "
                    "prop=%lu\n",
                    (unsigned long)req->requestor,
                    (unsigned long)req->selection,
                    (unsigned long)req->target,
                    (unsigned long)req->property);
        XEvent reply;
        memset(&reply, 0, sizeof(reply));
        reply.xselection.type = SelectionNotify;
        reply.xselection.requestor = req->requestor;
        reply.xselection.selection = req->selection;
        reply.xselection.target = req->target;
        reply.xselection.time = req->time;
        reply.xselection.property = req->property;
        if (req->property == None)
            reply.xselection.property = req->target; /* per ICCCM */
        bool served = false;
        if (req->selection == XA_PRIMARY && primary_text &&
            (req->target == atom_utf8 || req->target == atom_string ||
             req->target == atom_text)) {
            /* the PRIMARY answer comes from the primary text, before
             * any clipboard-format fallback can shadow it */
            XChangeProperty(dpy, req->requestor,
                             reply.xselection.property, req->target, 8,
                             PropModeReplace,
                             (unsigned char *)primary_text,
                             (int)strlen(primary_text));
            served = true;
        } else if (req->target == atom_targets) {
            Atom targets[8 + 16];
            int n = 0;
            targets[n++] = atom_targets;
            targets[n++] = atom_utf8;
            targets[n++] = atom_string;
            targets[n++] = atom_text;
            for (int i = 0; i < clip_n_target_atoms && n < 8 + 16; i++)
                targets[n++] = clip_target_atoms[i];
            XChangeProperty(dpy, req->requestor, reply.xselection.property,
                            XA_ATOM, 32, PropModeReplace,
                            (unsigned char *)targets, n);
            served = true;
        } else if (req->target == atom_utf8 || req->target == atom_string ||
                   req->target == atom_text) {
            /* plain text: our own or the text the formats provider
             * renders (the provider's text/plain;charset=utf-8) */
            const char *text = clip_text;
            unsigned char *freeme = NULL;
            size_t text_len = clip_text ? strlen(clip_text) : 0;
            if (!text && fdk__clipboard_mime_offered(
                             "text/plain;charset=utf-8")) {
                text_len = fdk__clipboard_provide(
                    "text/plain;charset=utf-8",
                    (unsigned char **)&freeme);
                text = (const char *)freeme;
            }
            served = selection_send(req, reply.xselection.property, text, text_len);
            free(freeme);
        } else {
            /* a format target: the provider renders the mime bytes.
             * Anything above the server's largest single property
             * answer goes the INCR way (ICCCM 2.6.2): reply with the
             * INCR atom and the total size; the requestor then deletes
             * the property and reads the chunks we append. */
            char mime[64];
            XGetAtomNameBuf(req->target, mime, sizeof mime);
            if (fdk__clipboard_mime_offered(mime)) {
                unsigned char *data = NULL;
                size_t n = fdk__clipboard_provide(mime, &data);
                served = n && selection_send(req, reply.xselection.property, data, n);
                free(data);
            } else {
                reply.xselection.property = None;
            }
        }
        if (!served) reply.xselection.property = None;
        XSendEvent(dpy, req->requestor, False, NoEventMask, &reply);
        XFlush(dpy);
        break;
    }
    case SelectionNotify:
        /* the answer to our own paste request (clipboard or primary) */
        if (ev->xselection.selection == atom_clipboard
            || ev->xselection.selection == XA_PRIMARY)
            clip_got = true;
        if (getenv("FDK_DEBUG_XDND"))
            fprintf(stderr, "[xdnd] SelectionNotify sel=%lu target=%lu\n",
                    (unsigned long)ev->xselection.selection,
                    (unsigned long)ev->xselection.target);
        if (xdnd_drop_pending
            && ev->xselection.selection == atom_clipboard) {
            /* the dropped data: deliver to the widget under the drop */
            xdnd_drop_pending = false;
            fdk_window *dwin = find_by_xid(xdnd_drop_win);
            if (getenv("FDK_DEBUG_XDND"))
                fprintf(stderr, "[xdnd] drop pending: dwin=%s\n",
                        dwin ? "found" : "NULL");
            if (dwin) {
                Atom type;
                int fmt;
                unsigned long nitems, left;
                unsigned char *data = NULL;
                if (XGetWindowProperty(dpy, clip_window(), atom_sel_prop, 0,
                                       FDK_CLIPBOARD_MAX / 4, True,
                                       AnyPropertyType, &type, &fmt,
                                       &nitems, &left, &data)
                    == Success && data) {
                    if (getenv("FDK_DEBUG_XDND"))
                        fprintf(stderr,
                                "[xdnd] drop property: %lu bytes type=%lu\n",
                                nitems, (unsigned long)type);
                    char *nm = type ? XGetAtomName(dpy, type) : NULL;
                    fdk_widget *hit = fdk__widget_at(dwin, xdnd_drop_x,
                                                     xdnd_drop_y);
                    if (nm && hit) {
                        fdk__dnd_deliver(hit, nm, data, (size_t)nitems,
                                         xdnd_drop_x, xdnd_drop_y);
                        XFree(nm);
                    }
                    XFree(data);
                }
            }
        }
        break;
    case DestroyNotify: /* window manager or X client killed the window */
        win = find_by_xid(ev->xdestroywindow.window);
        if (win)
            push_close(win);
        break;
    case LeaveNotify:
        /* normal leave only: the grab/ungrab transitions a drag
         * generates must not clear the hover state mid-press */
        if (ev->xcrossing.mode == NotifyNormal) {
            win = find_by_xid(ev->xcrossing.window);
            if (win) {
                fdk_event e = { .type = FDK_EVENT_POINTER_LEAVE,
                                .window = win };
                e.as.motion.x = ev->xcrossing.x;
                e.as.motion.y = ev->xcrossing.y;
                fdk__push_event(&e);
                fdk__deco_leave(win);
                fdk_window_present(win);
            }
        }
        break;
    case EnterNotify:
        if (ev->xcrossing.mode == NotifyNormal) {
            win = find_by_xid(ev->xcrossing.window);
            if (win) {
                fdk_event e = { .type = FDK_EVENT_POINTER_ENTER,
                                .window = win };
                e.as.motion.x = ev->xcrossing.x;
                e.as.motion.y = ev->xcrossing.y;
                fdk__push_event(&e);
            }
        }
        break;
    case ButtonPress:
    case ButtonRelease:
        win = find_by_xid(ev->xbutton.window);
        if (xdnd_source_active && ev->type == ButtonRelease) {
            /* the drag's release: the drop lands on the target window
             * under the pointer, our own or foreign */
            xdnd_source_drop(win);
            fdk_event e = { .type = FDK_EVENT_DRAG_END, .window = win };
            e.as.drag.cancelled = false;
            fdk__push_event(&e);
            break;
        }
        if (win) {
            unsigned btn = ev->xbutton.button;
            if (btn >= 4 && btn <= 7) {
                /* wheel: press only (the paired release is noise);
                 * delivered as plain button clicks once, wheeling over
                 * a list selected rows */
                if (ev->type == ButtonRelease)
                    break;
                fdk_event e = {
                    .type = FDK_EVENT_POINTER_WHEEL, .window = win
                };
                e.as.wheel.dx = btn == 6 ? -1 : btn == 7 ? 1 : 0;
                e.as.wheel.dy = btn == 4 ? 1 : btn == 5 ? -1 : 0;
                fdk__push_event(&e);
                break;
            }
            /* the chrome takes its events first: title bar drags,
             * buttons, edge resizes (deco.c) */
            if (ev->type == ButtonPress) {
                /* the press's root position is a manual drag's
                 * reference point (where the user grabbed, not where
                 * the pointer is when the drag starts) */
                win->deco_press_root_x = ev->xbutton.x_root;
                win->deco_press_root_y = ev->xbutton.y_root;
            }
            fdk__deco_action act = FDK__DECO_ACT_NONE;
            if (fdk__deco_pointer(win, ev->xbutton.x, ev->xbutton.y,
                                  ev->type == ButtonPress, (int)btn, &act)) {
                /* the chrome owns the button, so no app present will
                 * draw its hover/pressed pill: do it now */
                fdk_window_present(win);
                if (act != FDK__DECO_ACT_NONE)
                    x11_deco_start(win, act, ev->xbutton.x_root,
                                   ev->xbutton.y_root);
                break;
            }
            fdk_event e = { .type = FDK_EVENT_POINTER_BUTTON,
                            .window = win };
            e.as.button.x = ev->xbutton.x;
            e.as.button.y = ev->xbutton.y;
            e.as.button.button = btn;
            e.as.button.down = (ev->type == ButtonPress);
            fdk__push_event(&e);
        }
        break;
    case MotionNotify:
        win = find_by_xid(ev->xmotion.window);
        if (getenv("FDK_DEBUG_XDND"))
            fprintf(stderr, "[xdnd] motion win=%lu root=%d,%d active=%d\n",
                    (unsigned long)ev->xmotion.window, ev->xmotion.x_root,
                    ev->xmotion.y_root, xdnd_source_active);
        if (xdnd_source_active && win)
            xdnd_source_motion(win, ev->xmotion.x_root, ev->xmotion.y_root);
        if (win) {
            fdk__deco_action act = FDK__DECO_ACT_NONE;
            if (fdk__deco_motion(win, ev->xmotion.x, ev->xmotion.y, &act)) {
                /* hover changes are chrome-only: an app blocked in
                 * fdk_wait_event(-1) would never present them */
                fdk_window_present(win);
                if (act != FDK__DECO_ACT_NONE)
                    x11_deco_start(win, act, ev->xmotion.x_root,
                                   ev->xmotion.y_root);
                break;
            }
            fdk_event e = { .type = FDK_EVENT_POINTER_MOTION, .window = win };
            e.as.motion.x = ev->xmotion.x;
            e.as.motion.y = ev->xmotion.y;
            fdk__push_event(&e);
        }
        break;
    case FocusIn:
    case FocusOut: {
        win = find_by_xid(ev->xfocus.window);
        if (win) {
            XIC ic = ((x11_window *)win->backend)->ic;
            if (ic && ev->type == FocusIn) XSetICFocus(ic);
            if (ic && ev->type == FocusOut) XUnsetICFocus(ic);
            fdk_event e = { .type = ev->type == FocusIn
                                   ? FDK_EVENT_WINDOW_FOCUS_IN
                                   : FDK_EVENT_WINDOW_FOCUS_OUT,
                            .window = win };
            fdk__push_event(&e);
        }
        return;
    }
    case KeyPress:
    case KeyRelease:
        win = find_by_xid(ev->xkey.window);
        if (win) {
            x11_window *xw = (x11_window *)win->backend;
            char buf[16];
            KeySym sym = 0;
            int n = 0;
            bool have_cp = false;
            fdk_event e = { .type = FDK_EVENT_KEY, .window = win };
            if (ev->type == KeyPress && xw->ic) {
                /* IME (XIM): the composed UTF-8 arrives here —
                 * dead keys, Multi_key, and an IM server's commits */
                int status = 0;
                n = Xutf8LookupString(xw->ic, &ev->xkey, buf, sizeof buf - 1,
                                      &sym, &status);
                char *text = buf;
                int cap = sizeof buf - 1;
                if (status == XBufferOverflow && n > 0) {
                    cap = n;
                    text = malloc((size_t)cap + 1);
                    if (!text) return;
                    n = Xutf8LookupString(xw->ic, &ev->xkey, text, cap, &sym, &status);
                }
                if (n > 0 && n <= cap && (status == XLookupChars || status == XLookupBoth)) {
                    text[n] = 0;
                    size_t k = 0;
                    e.as.key.codepoint = fdk_utf8_next(text, &k);
                    if (k < (size_t)n) {
                        for (size_t pos = 0; pos < (size_t)n;) {
                            size_t sent = xim_emit(win, FDK_IME_COMMIT, text + pos, n - pos);
                            if (!sent) break;
                            pos += sent;
                        }
                        if (text != buf) free(text);
                        return;
                    }
                    have_cp = true;
                }
                if (text != buf) free(text);
            } else if (ev->type == KeyPress) {
                n = XLookupString(&ev->xkey, buf, sizeof(buf) - 1, &sym, NULL);
            } else {
                sym = XLookupKeysym(&ev->xkey, 0);
            }
            /* built-in compose engine (no IM, or the IC could not
             * produce text): dead keys / Multi_key sequences on the
             * keysym stream, exactly like XIM's local method */
            if (ev->type == KeyPress && !have_cp && compose_engine) {
                char res[8];
                int cr = fdk_compose_feed(compose_engine, sym, res, sizeof res);
                if (cr == FDK_COMPOSE_RESULT) {
                    size_t k = 0;
                    e.as.key.codepoint = fdk_utf8_next(res, &k);
                    have_cp = true;
                } else if (cr == FDK_COMPOSE_PARTIAL) {
                    break; /* a dead key in flight: consume silently */
                }
            }
            if (!have_cp)
                n = ev->type == KeyPress && !xw->ic ? n : 0;
            e.as.key.sym = keysym_to_fdk(sym);
            e.as.key.codepoint = have_cp ? e.as.key.codepoint : 0;
            e.as.key.down = (ev->type == KeyPress);
            /* D1: auto-repeat — a press right after the release of the
             * same key within 30ms (X11 sends no repeat flag) */
            e.as.key.repeat = false;
            if (ev->type == KeyPress && xw->last_key_released == (int)ev->xkey.keycode
                && ev->xkey.time - xw->last_release_time < 30)
                e.as.key.repeat = true;
            if (ev->type == KeyRelease)
                xw->last_key_released = (int)ev->xkey.keycode,
                xw->last_release_time = ev->xkey.time;
            e.as.key.mods =
                (unsigned)((ev->xkey.state & ShiftMask ? FDK_MOD_SHIFT : 0) |
                           (ev->xkey.state & ControlMask ? FDK_MOD_CTRL : 0) |
                           (ev->xkey.state & Mod1Mask ? FDK_MOD_ALT : 0) |
                           (ev->xkey.state & Mod4Mask ? FDK_MOD_LOGO : 0));
            if (!have_cp && n > 0) { /* Latin-1: byte value == Unicode code point */
                buf[n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1] = '\0';
                e.as.key.codepoint = (unsigned char)buf[0];
            } else if (!e.as.key.sym && sym >= 0xffb0 && sym <= 0xffb9) {
                /* keypad digits without NumLock: XK_KP_0..XK_KP_9 */
                e.as.key.codepoint = '0' + (sym - 0xffb0);
            } else if (!e.as.key.sym) {
                /* keypad operators, whatever the NumLock state */
                switch (sym) {
                case 0xffab: e.as.key.codepoint = '+'; break; /* KP_Add */
                case 0xffad: e.as.key.codepoint = '-'; break; /* KP_Sub */
                case 0xffaa: e.as.key.codepoint = '*'; break; /* KP_Mul */
                case 0xffaf: e.as.key.codepoint = '/'; break; /* KP_Div */
                case 0xff9e: e.as.key.codepoint = '.'; break; /* KP_Dec */
                case 0xff8b: e.as.key.sym = FDK_KEY_ENTER; break; /* KP_Ent */
                default: break;
                }
            }
            fdk__push_event(&e);
        }
        break;
    default:
        break;
    }
}

static void x11_pump(int timeout_ms)
{
    if (XPending(dpy) == 0) {
        if (timeout_ms == 0)
            return;
        struct pollfd pfds[2];
        nfds_t n = 1;
        pfds[0].fd = ConnectionNumber(dpy);
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        if (x11_wake_fd >= 0) {
            pfds[1].fd = x11_wake_fd;
            pfds[1].events = POLLIN;
            pfds[1].revents = 0;
            n = 2;
        }
        int rc = poll(pfds, n, timeout_ms < 0 ? -1 : timeout_ms);
        if (rc <= 0)
            return;
        if (n == 2 && (pfds[1].revents & POLLIN))
            fdk__wake_drain(x11_wake_fd); /* a job finished: the caller polls */
    }
    /* A window manager honoring _NET_WM_MOVERESIZE sends one configure
     * per pointer sample, usually interleaved with the exposes each
     * resize generates. Reallocating the canvas for every one of them
     * makes a fast drag keep resizing after the pointer stopped. Keep
     * only the newest configure per window in this batch and dispatch
     * it once after the other events; input and clipboard events keep
     * their order. */
    struct {
        Window window;
        XEvent ev;
    } cfgs[8];
    int ncfgs = 0;
    while (XPending(dpy)) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == ConfigureNotify) {
            int i;
            for (i = 0; i < ncfgs; i++) {
                if (cfgs[i].window == ev.xconfigure.window) {
                    cfgs[i].ev = ev;
                    break;
                }
            }
            if (i == ncfgs) {
                if (ncfgs < (int)(sizeof(cfgs) / sizeof(cfgs[0]))) {
                    cfgs[ncfgs].window = ev.xconfigure.window;
                    cfgs[ncfgs].ev = ev;
                    ncfgs++;
                } else {
                    handle_event(&ev); /* more windows than slots */
                }
            }
            continue;
        }
        if (im && XFilterEvent(&ev, None))
            continue; /* the IM consumed it (a dead key in flight) */
        handle_event(&ev);
    }
    for (int i = 0; i < ncfgs; i++)
        handle_event(&cfgs[i].ev);
}

/* ------------------------------------------------------------------ backend */

/* -------------------------------------------------------------- clipboard */

static Window clip_window(void)
{
    if (clip_win != None)
        return clip_win;
    XSetWindowAttributes attrs;
    attrs.override_redirect = True;
    attrs.event_mask = PropertyChangeMask;
    clip_win = XCreateWindow(dpy, DefaultRootWindow(dpy), 0, 0, 1, 1, 0,
                             CopyFromParent, InputOnly, CopyFromParent,
                             CWOverrideRedirect | CWEventMask, &attrs);
    XFlush(dpy);
    return clip_win;
}

static int x11_clipboard_set(const char *utf8, size_t len)
{
    char *copy = malloc(len + 1);
    if (!copy) {
        fdk__set_error("x11: out of memory for clipboard text");
        return -1;
    }
    memcpy(copy, utf8, len + 1);
    free(clip_text);
    clip_text = copy;

    Window w = clip_window();
    XSetSelectionOwner(dpy, atom_clipboard, w, CurrentTime);
    XSetSelectionOwner(dpy, XA_PRIMARY, w, CurrentTime);
    XFlush(dpy);
    return 0;
}

static unsigned char *x11_clipboard_get_format(const char *, size_t *, int);

static int x11_clipboard_get(char *buf, size_t cap, int timeout_ms)
{
    size_t n = 0;
    unsigned char *data = x11_clipboard_get_format("UTF8_STRING", &n, timeout_ms);
    if (!data) return 0;
    if (n >= cap) n = cap - 1;
    if (n > INT32_MAX) n = INT32_MAX;
    memcpy(buf, data, n);
    buf[n] = 0;
    free(data);
    return (int)n;
}

/* -------------------------------------------------- clipboard formats ---
 * The multi-format half: set_formats takes the selection and records
 * the TARGETS list (the provider renders bytes on demand);
 * get_format converts the clipboard to the target atom and reads the
 * property (INCR-aware). PRIMARY: text only, the classic pair.
 */
static int x11_clipboard_set_formats(const char *const *mimes, int n_mimes)
{
    clip_n_target_atoms = 0;
    /* n_mimes bounds the loop: reading past the caller's array (the
     * old unbounded scan fed stack garbage to XInternAtom and crashed
     * the whole process — KNOWN-ISSUES #1) */
    for (int i = 0; mimes && i < n_mimes && i < 16; i++) {
        if (!mimes[i] || !*mimes[i])
            continue;
        Atom a = XInternAtom(dpy, mimes[i], False);
        if (a != None && clip_n_target_atoms < 16)
            clip_target_atoms[clip_n_target_atoms++] = a;
    }
    Window w = clip_window();
    XSetSelectionOwner(dpy, atom_clipboard, w, CurrentTime);
    XFlush(dpy);
    return 0;
}

static unsigned char *x11_clipboard_get_format(const char *mime,
                                                size_t *out_len,
                                                int timeout_ms)
{
    *out_len = 0;
    if (XGetSelectionOwner(dpy, atom_clipboard) == None)
        return NULL;
    Atom target = XInternAtom(dpy, mime, False);
    if (target == None)
        return NULL;
    /* our own offer? serve it from the provider directly (the
     * round-trip through the server would also work, but a local
     * owner must not block on its own reply) */
    if (XGetSelectionOwner(dpy, atom_clipboard) == clip_window() &&
        fdk__clipboard_mime_offered(mime)) {
        unsigned char *data = NULL;
        size_t n = fdk__clipboard_provide(mime, &data);
        if (!n) {
            free(data);
            return NULL;
        }
        *out_len = n;
        return data;
    }
    Window w = clip_window();
    clip_got = false;
    XConvertSelection(dpy, atom_clipboard, target, atom_sel_prop, w,
                      CurrentTime);
    XFlush(dpy);
    uint64_t deadline = fdk_time_ms() + (uint64_t)(timeout_ms < 0 ? 1000
                                                          : timeout_ms);
    while (!clip_got) {
        uint64_t now = fdk_time_ms();
        if (now >= deadline)
            return NULL;
        x11_pump((int)(deadline - now));
    }
    unsigned char *out = NULL;
    size_t used = 0;
    bool incremental = false;
    for (;;) {
        Atom type;
        int fmt;
        unsigned long n, left;
        unsigned char *data = NULL;
        chunk_ready = false;
        if (XGetWindowProperty(dpy, w, atom_sel_prop, 0, 0x1fffffffL, True,
                               AnyPropertyType, &type, &fmt, &n, &left,
                               &data) != Success || left || !data) {
            XFree(data);
            break;
        }
        if (!incremental && type == atom_incr && fmt == 32) {
            incremental = true; /* the advertised length is only a hint */
        } else {
            if (fmt != 8 || type != target || n > SIZE_MAX - used - 1) {
                XFree(data);
                break;
            }
            unsigned char *next = realloc(out, used + n + 1);
            if (!next) { XFree(data); break; }
            out = next;
            memcpy(out + used, data, n);
            used += n;
            if (!incremental || !n) {
                XFree(data);
                out[used] = 0;
                *out_len = used;
                return out;
            }
        }
        XFree(data);
        XFlush(dpy);
        while (!chunk_ready) {
            uint64_t now = fdk_time_ms();
            if (now >= deadline) { free(out); return NULL; }
            x11_pump((int)(deadline - now));
        }
    }
    free(out);
    return NULL;
}

static int x11_primary_set(const char *utf8, size_t len)
{
    char *copy = malloc(len + 1);
    if (!copy)
        return -1;
    memcpy(copy, utf8, len + 1);
    free(primary_text);
    primary_text = copy;
    XSetSelectionOwner(dpy, XA_PRIMARY, clip_window(), CurrentTime);
    XFlush(dpy);
    return 0;
}

static int x11_primary_get(char *buf, size_t cap, int timeout_ms)
{
    buf[0] = '\0';
    if (XGetSelectionOwner(dpy, XA_PRIMARY) == clip_window() &&
        primary_text) {
        int n = (int)strlen(primary_text);
        if ((size_t)n >= cap)
            n = (int)cap - 1;
        memcpy(buf, primary_text, (size_t)n);
        buf[n] = '\0';
        return n;
    }
    /* ask the current owner through the server (the classic path) */
    Window w = clip_window();
    clip_got = false;
    XConvertSelection(dpy, XA_PRIMARY, atom_utf8, atom_sel_prop, w,
                      CurrentTime);
    XFlush(dpy);
    uint64_t deadline = fdk_time_ms() + (uint64_t)(timeout_ms < 0 ? 1000
                                                          : timeout_ms);
    while (!clip_got) {
        uint64_t now = fdk_time_ms();
        if (now >= deadline)
            return 0;
        x11_pump((int)(deadline - now));
    }
    Atom type;
    int format;
    unsigned long nitems, left;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, atom_sel_prop, 0,
                           FDK_CLIPBOARD_MAX / 4, True, AnyPropertyType,
                           &type, &format, &nitems, &left, &data)
        != Success)
        return 0;
    int n = 0;
    if (data && type == atom_utf8 && format == 8) {
        n = (int)nitems;
        if ((size_t)n >= cap)
            n = (int)cap - 1;
        memcpy(buf, data, (size_t)n);
        buf[n] = '\0';
    }
    if (data)
        XFree(data);
    return n;
}

/* ------------------------------------------------------------ cursors ---
 * Cursor shapes from the system cursor themes: the loaded ARGB image
 * becomes a core X11 two-color cursor (1-bit source in the theme's
 * dark/light split + 1-bit alpha mask); without a theme image the
 * classic cursor-font shapes are the fallback. X11 core cursors have
 * no per-pixel alpha — that is an XRender feature, and XRender is not
 * one of the allowed dependencies.
 */
static Cursor x11_font_cursor(fdk_cursor shape)
{
    unsigned int font = XC_left_ptr;
    switch (shape) {
    case FDK_CURSOR_DEFAULT: font = XC_left_ptr; break;
    case FDK_CURSOR_NONE: font = XC_left_ptr; break;
    case FDK_CURSOR_TEXT: font = XC_xterm; break;
    case FDK_CURSOR_POINTER: font = XC_hand2; break;
    case FDK_CURSOR_CROSSHAIR: font = XC_crosshair; break;
    case FDK_CURSOR_WAIT: font = XC_watch; break;
    case FDK_CURSOR_MOVE: font = XC_fleur; break;
    case FDK_CURSOR_RESIZE_NS: font = XC_sb_v_double_arrow; break;
    case FDK_CURSOR_RESIZE_EW: font = XC_sb_h_double_arrow; break;
    case FDK_CURSOR_RESIZE_NWSE: font = XC_top_left_corner; break;
    case FDK_CURSOR_RESIZE_NESW: font = XC_top_right_corner; break;
    case FDK_CURSOR_NOT_ALLOWED: font = XC_pirate; break;
    default: font = XC_left_ptr; break;
    }
    return XCreateFontCursor(dpy, font);
}

/* pack a w*h bit-per-pixel plane; XCreateImage in XYBitmap format */
/* Pure packing: a 1-bit plane into a scanline-padded XYBitmap buffer
 * at the server's bit order (testable without a display). */
Pixmap fdk__x11_cursor_bitmap_from_plane(const uint8_t *bits, int w, int h)
{
    /* Create the image FIRST: with bytes_per_line = 0 XCreateImage
     * computes the row stride itself (scanline-padded to the bitmap
     * unit — 4 bytes for a 24px-wide row). Packing at the unpadded
     * (w+7)/8 stride once smeared every row over the next one: the
     * mask came out almost all-ones and the themed cursor rendered
     * as a black box with the cursor shape faintly inside. */
    int order = BitmapBitOrder(dpy) == LSBFirst ? LSBFirst : MSBFirst;
    XImage *img = XCreateImage(dpy, DefaultVisual(dpy, scr),
                               1, XYBitmap, 0, NULL, (unsigned)w,
                               (unsigned)h, 8, 0);
    if (!img)
        return None;
    char *data = calloc((size_t)img->bytes_per_line * h, 1);
    if (!data) {
        XDestroyImage(img);
        return None;
    }
    img->data = data;
    fdk__x11_pack_bitmap((uint8_t *)data, img->bytes_per_line, order, bits,
                        w, h);
    img->bitmap_bit_order = order;
    Pixmap pm = XCreatePixmap(dpy, DefaultRootWindow(dpy),
                              (unsigned)w, (unsigned)h, 1);
    /* XYBitmap XPutImage is a stencil pass: 1-bits draw the GC
     * foreground, 0-bits the background. A default GC (fg = bg = 0)
     * once wrote inverted planes: the cursor mask covered everything
     * and themed cursors rendered as a black box with the shape
     * outlined. */
    XGCValues gcv = { .foreground = 1, .background = 0 };
    GC gc = XCreateGC(dpy, pm, GCForeground | GCBackground, &gcv);
    XPutImage(dpy, pm, gc, img, 0, 0, 0, 0, (unsigned)w, (unsigned)h);
    XFreeGC(dpy, gc);
    XDestroyImage(img); /* frees data */
    return pm;
}

static Cursor x11_theme_cursor(const fdk_cursor_image *img)
{
    int w = img->width, h = img->height;
    uint8_t *shape = calloc((size_t)w * h, 1); /* 1 = dark pixels */
    uint8_t *mask = calloc((size_t)w * h, 1);  /* 1 = visible */
    if (!shape || !mask) {
        free(shape);
        free(mask);
        return None;
    }
    for (int i = 0; i < w * h; i++) {
        uint32_t argb = img->argb[i];
        int a = (int)(argb >> 24 & 0xFF);
        int r = (int)(argb >> 16 & 0xFF);
        int g = (int)(argb >> 8 & 0xFF);
        int b = (int)(argb & 0xFF);
        if (a < 128)
            continue; /* transparent */
        mask[i] = 1;
        shape[i] = (r * 299 + g * 587 + b * 114) < 128 * 1000 ? 1 : 0;
    }
    Pixmap src = fdk__x11_cursor_bitmap_from_plane(shape, w, h);
    Pixmap msk = fdk__x11_cursor_bitmap_from_plane(mask, w, h);
    free(shape);
    free(mask);
    if (src == None || msk == None) {
        if (src != None)
            XFreePixmap(dpy, src);
        if (msk != None)
            XFreePixmap(dpy, msk);
        return None;
    }
    XColor fg = { .red = 0, .green = 0, .blue = 0 };   /* black */
    XColor bg = { .red = 0xFFFF, .green = 0xFFFF, .blue = 0xFFFF }; /* white */
    Cursor c = XCreatePixmapCursor(dpy, src, msk, &fg, &bg,
                                   img->xhot, img->yhot);
    XFreePixmap(dpy, src);
    XFreePixmap(dpy, msk);
    return c;
}

static void x11_set_cursor(fdk_window *win, fdk_cursor shape)
{
    if (shape == FDK_CURSOR_NONE) {
        /* hide: an all-transparent 1x1 cursor */
        if (!x11_cursors[FDK_CURSOR_NONE]) {
            Pixmap one = XCreateBitmapFromData(
                dpy, DefaultRootWindow(dpy), "\0", 1, 1);
            XColor dummy = { 0 };
            x11_cursors[FDK_CURSOR_NONE] = XCreatePixmapCursor(
                dpy, one, one, &dummy, &dummy, 0, 0);
            XFreePixmap(dpy, one);
        }
        XDefineCursor(dpy, ((x11_window *)win->backend)->xid,
                      x11_cursors[FDK_CURSOR_NONE]);
        return;
    }
    if (!x11_cursors[shape]) {
        const fdk_cursor_image *img = fdk__cursor_load(shape);
        Cursor c = img ? x11_theme_cursor(img) : None;
        if (c == None)
            c = x11_font_cursor(shape);
        if (c == None)
            return;
        x11_cursors[shape] = c;
    }
    XDefineCursor(dpy, ((x11_window *)win->backend)->xid,
                  x11_cursors[shape]);
}

/* Xft.rgba, the X resource the desktop sets for the panel's sub-pixel
 * order (fontconfig's rgba reaches GTK and Qt through it or through the
 * session's settings; this is the part Xlib can see) */
static fdk_subpixel x11_subpixel(void)
{
    const char *v = dpy ? XGetDefault(dpy, "Xft", "rgba") : NULL;
    int m = fdk__parse_rgba(v);
    return m >= 0 ? (fdk_subpixel)m : FDK_SUBPIXEL_NONE;
}

static const fdk_backend x11_backend = {
    .name = "x11",
    .init = x11_init,
    .shutdown = x11_shutdown,
    .window_create = x11_window_create,
    .window_destroy = x11_window_destroy,
    .window_set_title = x11_window_set_title,
    .window_set_cursor = x11_set_cursor,
    .present = x11_present,
    .pump = x11_pump,
    .set_wake_fd = x11_set_wake_fd,
    .window_minimize = x11_minimize,
    .window_maximize = x11_maximize,
    .window_resize = x11_resize_window,
    .present_damage = x11_present_damage,
    /* frame_pending stays NULL: X11 reports no frame timing */
    .clipboard_set = x11_clipboard_set,
    .clipboard_get = x11_clipboard_get,
    .clipboard_set_formats = x11_clipboard_set_formats,
    .clipboard_get_format = x11_clipboard_get_format,
    .primary_set = x11_primary_set,
    .primary_get = x11_primary_get,
    .drag_start = x11_drag_start,
    .subpixel = x11_subpixel,
};

const fdk_backend *fdk__x11_backend(void)
{
    return &x11_backend;
}

/* window_ext.c (D2) needs the raw X11 plumbing — same guard as the
 * backend itself: without X11 there is no dpy/scr/atom to expose and
 * window_ext.c compiles its own FDK_HAVE_X11 out anyway */
#endif /* FDK_HAVE_X11 (the backend body) */

#ifdef FDK_HAVE_X11
Display *fdk__x11_display(void) { return dpy; }
int fdk__x11_screen(void) { return scr; }
Atom fdk__x11_atom_netwm_state(void) { return atom_netwm_state; }
Atom fdk__x11_atom_netwm_fullscreen(void) { return atom_netwm_fullscreen; }
Atom fdk__x11_atom_netwm_above(void) { return atom_netwm_above; }
Atom fdk__x11_atom_netwm_opacity(void) { return atom_netwm_opacity; }
Atom fdk__x11_atom_netwm_icon(void) { return atom_netwm_icon; }
bool fdk__x11_ewmh_has(Atom atom) { return x11_ewmh_has(atom); }
Window fdk__x11_xid(const fdk_window *win)
{
    return ((const x11_window *)win->backend)->xid;
}
void fdk__x11_flush(void) { XFlush(dpy); }
#else
typedef int fdk_x11_backend_disabled; /* backend compiled out */
#endif /* FDK_HAVE_X11 */
