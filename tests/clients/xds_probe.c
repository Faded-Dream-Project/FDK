/*
 * xds_probe - B9 XDS (XdndDirectSave0) end-to-end halves using the FDK
 * public API. "source" owns a drag source and drives a real X11 gesture
 * into a peer target window; "target" selects the application save
 * directory through fdk_drop_set_save_dir and pumps until the harness
 * signals completion. "api" exercises the configuration validation.
 * The raw Xlib wire peers live in xds_peer.c.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include "fdk/fdk.h"

static void send_motion(Display *d, Window w, int x, int y, int rx, int ry)
{
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = MotionNotify;
    ev.xmotion.window = w;
    ev.xmotion.x = x;
    ev.xmotion.y = y;
    ev.xmotion.x_root = rx;
    ev.xmotion.y_root = ry;
    XSendEvent(d, w, False, 0, &ev);
    XFlush(d);
}

static void send_release(Display *d, Window w, int rx, int ry)
{
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = ButtonRelease;
    ev.xbutton.window = w;
    ev.xbutton.button = 1;
    ev.xbutton.x_root = rx;
    ev.xbutton.y_root = ry;
    XSendEvent(d, w, False, 0, &ev);
    XFlush(d);
}

static Window find_window(Display *d, const char *want, int tries)
{
    for (int t = 0; t < tries; t++) {
        Window root_ret, parent, *kids = NULL;
        unsigned n = 0;
        if (XQueryTree(d, DefaultRootWindow(d), &root_ret, &parent, &kids, &n)) {
            for (unsigned i = 0; i < n; i++) {
                char *name = NULL;
                if (XFetchName(d, kids[i], &name) && name
                    && strcmp(name, want) == 0) {
                    Window found = kids[i];
                    XFree(name);
                    if (kids)
                        XFree(kids);
                    return found;
                }
                if (name)
                    XFree(name);
            }
            if (kids)
                XFree(kids);
        }
        usleep(50000);
    }
    return 0;
}

/* Read a property once; returns true when it currently exists (even
 * zero-length). Data is allocated by Xlib and must be XFree'd. */
static bool read_prop(Display *d, Window w, Atom prop, Atom *type,
                      int *format, unsigned long *nitems,
                      unsigned char **data)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *val = NULL;
    int rc = XGetWindowProperty(d, w, prop, 0, 65536, False,
                                AnyPropertyType, &actual, &fmt, &n, &after,
                                &val);
    if (rc != Success) {
        return false;
    }
    if (type)
        *type = actual;
    if (format)
        *format = fmt;
    if (nitems)
        *nitems = n;
    if (data)
        *data = val;
    else if (val)
        XFree(val);
    return actual != None;
}

static void discard_prop(Display *d, Window w, Atom prop,
                         Atom *type, int *format, unsigned long *nitems)
{
    unsigned char *val = NULL;
    if (read_prop(d, w, prop, type, format, nitems, &val) && val)
        XFree(val);
}

static bool wait_prop_exact(Display *d, Window w, Atom prop, Atom want_type,
                            const char *want, size_t want_len,
                            int tries)
{
    for (int t = 0; t < tries; t++) {
        Atom type = None;
        int format = 0;
        unsigned long n = 0;
        unsigned char *val = NULL;
        bool exists = read_prop(d, w, prop, &type, &format, &n, &val);
        bool ok = exists && type == want_type && format == 8
                  && n == want_len && val
                  && memcmp(val, want, want_len) == 0;
        if (val)
            XFree(val);
        if (ok)
            return true;
        if (exists)
            return false;
        usleep(10000);
    }
    return false;
}

/* Verify the property is absent; a destroyed source window also counts
 * as cleanup, but only after we had seen it exist. */
static bool wait_prop_gone(Display *d, Window w, Atom prop, int tries)
{
    for (int t = 0; t < tries; t++) {
        Atom type = None;
        int format = 0;
        unsigned long n = 0, after = 0;
        unsigned char *val = NULL;
        int rc = XGetWindowProperty(d, w, prop, 0, 16, False,
                                    AnyPropertyType, &type, &format, &n,
                                    &after, &val);
        if (val)
            XFree(val);
        if (rc == BadWindow || type == None)
            return true;
        usleep(10000);
    }
    return false;
}

static int ignore_xerror(Display *d, XErrorEvent *e)
{
    (void)d; (void)e;
    return 0;
}

typedef struct {
    bool ended, cancelled;
    const char *payload;
    bool refuse;
} source_state;

static source_state source;

static void on_drag_end(fdk_window *win, bool cancelled)
{
    (void)win;
    source.ended = true;
    source.cancelled = cancelled;
}

static size_t provider(const char *mime, void *user, unsigned char **out)
{
    (void)user;
    if (source.refuse) {
        *out = NULL;
        return 0;
    }
    if (strcmp(mime, "text/plain;charset=utf-8") != 0
        && strcmp(mime, "application/octet-stream") != 0)
        return 0;
    size_t n = strlen(source.payload);
    if (n == 0)
        return 0;
    unsigned char *buf = malloc(n);
    if (!buf)
        return 0;
    memcpy(buf, source.payload, n);
    *out = buf;
    return n;
}

static const char *action_name(unsigned act)
{
    if (act == FDK_DND_COPY)
        return "copy";
    if (act == FDK_DND_MOVE)
        return "move";
    if (act == FDK_DND_LINK)
        return "link";
    return "none";
}

static int run_api(void)
{
    bool ok = true;
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        printf("api: init failed: %s\n", fdk_last_error());
        printf("RESULT: FAIL\n");
        return 1;
    }
    bool cap = fdk_backend_supports(FDK_CAP_FILE_PROMISES);
    printf("api: cap=%d\n", cap);
    if (!cap) {
        printf("api: FILE_PROMISES missing on X11\n");
        printf("RESULT: FAIL\n");
        fdk_shutdown();
        return 1;
    }
    if (fdk_drag_set_filename(NULL) != 0) {
        ok = false;
        printf("api: clear filename failed\n");
    }
    if (fdk_drag_set_filename("ok.txt") != 0) {
        ok = false;
        printf("api: valid filename failed: %s\n", fdk_last_error());
    }
    const char *bad[] = {
        "", "/absolute", "../up", "a/b", "a\\b", ".", "..", "bad\nname",
        "bad\tname", NULL
    };
    for (int i = 0; bad[i]; i++) {
        if (fdk_drag_set_filename(bad[i]) != -1) {
            ok = false;
            printf("api: unsafe filename accepted: '%s'\n", bad[i]);
        }
    }
    char longname[257];
    memset(longname, 'x', 256);
    longname[256] = '\0';
    if (fdk_drag_set_filename(longname) != -1) {
        ok = false;
        printf("api: 256-byte filename accepted\n");
    }
    if (fdk_drag_set_filename(NULL) != 0) {
        ok = false;
        printf("api: clear filename 2 failed\n");
    }
    if (fdk_drop_set_save_dir("") != -1) {
        ok = false;
        printf("api: empty save dir accepted\n");
    }
    if (fdk_drop_set_save_dir("/definitely/no/such/xds-dir") != -1) {
        ok = false;
        printf("api: missing save dir accepted\n");
    }
    if (fdk_drop_set_save_dir("/dev/null") != -1) {
        ok = false;
        printf("api: non-directory save dir accepted\n");
    }
    if (fdk_drop_set_save_dir("/tmp") != 0) {
        ok = false;
        printf("api: valid save dir failed: %s\n", fdk_last_error());
    }
    if (fdk_drop_set_save_dir(NULL) != 0) {
        ok = false;
        printf("api: clear save dir failed\n");
    }
    printf("api: validation=%s\n", ok ? "ok" : "FAIL");
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    fdk_shutdown();
    return ok ? 0 : 1;
}

static int run_source(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "source needs <filename> <payload>\n");
        return 1;
    }
    const char *filename = argv[2];
    source.payload = argv[3];
    bool cancel = false, expect_cancel = false;
    for (int i = 4; i < argc; i++) {
        if (strcmp(argv[i], "--empty") == 0)
            source.refuse = true;
        else if (strcmp(argv[i], "--cancel") == 0)
            cancel = true;
        else if (strcmp(argv[i], "--expect-cancel") == 0)
            expect_cancel = true;
        else if (strcmp(argv[i], "--expect-copy") == 0)
            expect_cancel = false;
    }
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        fprintf(stderr, "fdk init: %s\n", fdk_last_error());
        return 1;
    }
    bool ok = true;
    if (fdk_drag_set_filename(filename) != 0) {
        printf("source: set filename failed: %s\n", fdk_last_error());
        ok = false;
    }
    /* an invalid attempt must fail and leave the valid name in place */
    if (fdk_drag_set_filename("../bad") != -1
        || fdk_drag_set_filename("/abs") != -1
        || fdk_drag_set_filename("..") != -1) {
        printf("source: unsafe filename accepted\n");
        ok = false;
    }
    fdk_window_desc desc = {
        .width = 120, .height = 80, .title = "xds-src", .csd = FDK_CSD_OFF
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        printf("source: window failed: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_window_set_position(win, 20, 20);

    Display *d = XOpenDisplay(NULL);
    if (!d) {
        printf("source: XOpenDisplay failed\n");
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    XSetErrorHandler(ignore_xerror);
    Window own = find_window(d, "xds-src", 100);
    if (!own) {
        printf("source: own window not found\n");
        XCloseDisplay(d);
        fdk_window_destroy(win);
        fdk_shutdown();
        return 1;
    }
    if (!cancel) {
        Window peer = find_window(d, "xds-dst", 200);
        if (!peer) {
            printf("source: peer window not found\n");
            XCloseDisplay(d);
            fdk_window_destroy(win);
            fdk_shutdown();
            return 1;
        }
    } else {
        usleep(80000);
    }

    Atom ds = XInternAtom(d, "XdndDirectSave0", False);
    Atom tp = XInternAtom(d, "text/plain", False);

    if (!cancel) {
        const char *mimes[] = { "text/plain;charset=utf-8" };
        if (fdk_clipboard_set_formats(mimes, 1, provider, NULL) != 0
            || fdk_drag_start(win, NULL, mimes, 1, provider, NULL,
                              on_drag_end) != 0) {
            printf("source: drag start failed: %s\n", fdk_last_error());
            ok = false;
        } else {
            bool prop_before = wait_prop_exact(d, own, ds, tp, filename,
                                               strlen(filename), 100);
            Atom before_type = None;
            int before_fmt = 0;
            unsigned long before_n = 0;
            discard_prop(d, own, ds, &before_type, &before_fmt, &before_n);
            printf("source-property-before: exact=%d len=%lu format=%d\n",
                   prop_before, before_n, before_fmt);
            if (!prop_before)
                ok = false;
            printf("source dragging\n");
            fflush(stdout);
            for (int step = 0; step <= 10; step++) {
                int rx = 40 + (390 - 40) * step / 10;
                int ry = 30 + (60 - 30) * step / 10;
                send_motion(d, own, 10, 10, rx, ry);
                fdk_event ev;
                fdk_wait_event(&ev, 10);
            }
            send_release(d, own, 390, 60);
            for (int i = 0; i < 500 && !source.ended; i++) {
                fdk_event ev;
                fdk_wait_event(&ev, 10);
            }
        }
    } else {
        const char *mimes[] = { "text/plain;charset=utf-8" };
        if (fdk_clipboard_set_formats(mimes, 1, provider, NULL) != 0
            || fdk_drag_start(win, NULL, mimes, 1, provider, NULL,
                              on_drag_end) != 0) {
            printf("source: drag start failed: %s\n", fdk_last_error());
            ok = false;
        }
        bool prop_before = wait_prop_exact(d, own, ds, tp, filename,
                                           strlen(filename), 100);
        printf("source-property-before: exact=%d\n", prop_before);
        if (!prop_before)
            ok = false;
        send_motion(d, own, 5, 5, 5, 5);
        {
            fdk_event ev;
            fdk_wait_event(&ev, 20);
        }
        send_release(d, own, 5, 5);
        for (int i = 0; i < 200 && !source.ended; i++) {
            fdk_event ev;
            fdk_wait_event(&ev, 10);
        }
    }
    if (cancel && source.ended) {
        /* Widget drags do not supply a completion callback. */
        const char *types[] = { "text/plain" };
        if (fdk_drag_set_filename(filename) ||
            fdk_drag_start(win,NULL,types,1,provider,NULL,NULL) ||
            !wait_prop_exact(d,own,ds,tp,filename,strlen(filename),100))
            ok = false;
        send_release(d,own,5,5);
        for (int i=0; i<10; i++) {
            fdk_event ev;
            fdk_wait_event(&ev,10);
        }
    }
    if (!source.ended) {
        printf("source: drag end never arrived\n");
        ok = false;
    }
    bool gone = wait_prop_gone(d, own, ds, 200);
    printf("source-property-after: gone=%d\n", gone);
    if (!gone)
        ok = false;
    Atom xsel = XInternAtom(d, "XdndSelection", False);
    bool released = XGetSelectionOwner(d, xsel) == None;
    printf("source-selection-after: released=%d\n", released);
    if (!released)
        ok = false;
    unsigned act = fdk_drag_last_action();
    printf("source-end: ended=%d cancelled=%d action=%s\n",
           source.ended, source.cancelled, action_name(act));
    bool outcome_ok = expect_cancel
        ? (source.cancelled && act == 0)
        : (!source.cancelled && act == FDK_DND_COPY);
    if (!outcome_ok)
        ok = false;
    /* let a raw wire peer observe the property deletion before exit */
    usleep(250000);
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    XCloseDisplay(d);
    fdk_window_destroy(win);
    fdk_shutdown();
    return ok ? 0 : 1;
}

static int run_target(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "target needs <save_dir> <stop_file>\n");
        return 1;
    }
    const char *save_dir = argv[2];
    const char *stop_file = argv[3];
    if (fdk_init(FDK_PLATFORM_X11) != 0) {
        fprintf(stderr, "fdk init: %s\n", fdk_last_error());
        return 1;
    }
    bool ok = true;
    if (fdk_drop_set_save_dir("") != -1
        || fdk_drop_set_save_dir("/definitely/no/such/xds-dir") != -1
        || fdk_drop_set_save_dir("/dev/null") != -1) {
        printf("target: invalid save dir accepted\n");
        ok = false;
    }
    if (fdk_drop_set_save_dir(save_dir) != 0) {
        printf("target: set save dir failed: %s\n", fdk_last_error());
        ok = false;
    }
    fdk_window_desc desc = {
        .width = 300, .height = 200, .title = "xds-dst", .csd = FDK_CSD_OFF
    };
    fdk_window *win = fdk_window_create(&desc);
    if (!win) {
        printf("target: window failed: %s\n", fdk_last_error());
        fdk_shutdown();
        return 1;
    }
    fdk_window_set_position(win, 340, 20);
    printf("target up\n");
    fflush(stdout);
    bool stopped = false;
    for (int i = 0; i < 2000; i++) {
        if (access(stop_file, F_OK) == 0) {
            stopped = true;
            break;
        }
        fdk_event ev;
        fdk_wait_event(&ev, 10);
    }
    unsigned act = fdk_drag_last_action();
    printf("target-end: stopped=%d last-action=%s\n", stopped, action_name(act));
    if (!stopped)
        ok = false;
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    fdk_window_destroy(win);
    fdk_shutdown();
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        fprintf(stderr, "usage: xds_probe api | source ... | target ...\n");
        return 2;
    }
    if (strcmp(argv[1], "api") == 0)
        return run_api();
    if (strcmp(argv[1], "source") == 0)
        return run_source(argc, argv);
    if (strcmp(argv[1], "target") == 0)
        return run_target(argc, argv);
    fprintf(stderr, "unknown mode: %s\n", argv[1]);
    return 2;
}
