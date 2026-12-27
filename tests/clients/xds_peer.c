/*
 * xds_peer - raw Xlib wire peers for the B9 XDS tests in xds_probe.c.
 *
 * raw-target drives an FDK XDS drag source: it checks the exact source
 * XdndDirectSave0 property, writes the destination file:// URI back,
 * requests the XdndDirectSave0 selection conversion and verifies the
 * one-byte STRING reply (S/F/E) and source property cleanup.
 *
 * raw-source drives an FDK XDS target: it sets the source property,
 * sends XdndEnter/Position/Drop, lets the target write the URI and
 * request XdndDirectSave0, then answers S/F/E (and octet-stream for
 * the F fallback) and verifies the resulting file and XdndFinished.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>

static Display *dpy;
static Window win;
static Atom a_aware, a_enter, a_leave, a_position, a_status, a_drop;
static Atom a_finished, a_selection, a_directsave, a_directsave_action;
static Atom a_copy, a_typelist, a_textplain, a_textplain_utf8, a_octet;
static Atom a_reply;
static int failures;

static void check(bool cond, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (cond) {
        printf("ok: ");
    } else {
        printf("FAIL: ");
        failures++;
    }
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

static int ignore_xerror(Display *d, XErrorEvent *e)
{
    (void)d; (void)e;
    return 0;
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static bool wait_event(XEvent *ev, int timeout_ms)
{
    uint64_t deadline = now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        if (XPending(dpy) > 0) {
            XNextEvent(dpy, ev);
            return true;
        }
        uint64_t now = now_ms();
        if (now >= deadline)
            return false;
        int left = (int)(deadline - now);
        int fd = ConnectionNumber(dpy);
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        struct timeval tv;
        tv.tv_sec = left / 1000;
        tv.tv_usec = (left % 1000) * 1000;
        if (select(fd + 1, &fds, NULL, NULL, &tv) <= 0
            && now_ms() >= deadline)
            return false;
    }
}

static void init_atoms(void)
{
    a_aware = XInternAtom(dpy, "XdndAware", False);
    a_enter = XInternAtom(dpy, "XdndEnter", False);
    a_leave = XInternAtom(dpy, "XdndLeave", False);
    a_position = XInternAtom(dpy, "XdndPosition", False);
    a_status = XInternAtom(dpy, "XdndStatus", False);
    a_drop = XInternAtom(dpy, "XdndDrop", False);
    a_finished = XInternAtom(dpy, "XdndFinished", False);
    a_selection = XInternAtom(dpy, "XdndSelection", False);
    a_directsave = XInternAtom(dpy, "XdndDirectSave0", False);
    a_directsave_action = XInternAtom(dpy, "XdndActionDirectSave", False);
    a_copy = XInternAtom(dpy, "XdndActionCopy", False);
    a_typelist = XInternAtom(dpy, "XdndTypeList", False);
    a_textplain = XInternAtom(dpy, "text/plain", False);
    a_textplain_utf8 = XInternAtom(dpy, "text/plain;charset=utf-8", False);
    a_octet = XInternAtom(dpy, "application/octet-stream", False);
    a_reply = XInternAtom(dpy, "XDS_REPLY", False);
}

static void send_client(Window dest, Atom type, unsigned long a0,
                        unsigned long a1, unsigned long a2,
                        unsigned long a3, unsigned long a4)
{
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.xclient.type = ClientMessage;
    ev.xclient.window = dest;
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)a0;
    ev.xclient.data.l[1] = (long)a1;
    ev.xclient.data.l[2] = (long)a2;
    ev.xclient.data.l[3] = (long)a3;
    ev.xclient.data.l[4] = (long)a4;
    XSendEvent(dpy, dest, False, NoEventMask, &ev);
    XFlush(dpy);
}

static bool wait_cm(Atom type, XClientMessageEvent *out, int timeout_ms)
{
    uint64_t deadline = now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        uint64_t now = now_ms();
        if (now >= deadline)
            return false;
        XEvent ev;
        if (!wait_event(&ev, (int)(deadline - now)))
            return false;
        if (ev.type == ClientMessage && ev.xclient.message_type == type) {
            *out = ev.xclient;
            return true;
        }
    }
}

static Window find_window(const char *want, int tries)
{
    for (int t = 0; t < tries; t++) {
        Window root_ret, parent, *kids = NULL;
        unsigned n = 0;
        if (XQueryTree(dpy, DefaultRootWindow(dpy), &root_ret, &parent,
                       &kids, &n)) {
            for (unsigned i = 0; i < n; i++) {
                char *name = NULL;
                if (XFetchName(dpy, kids[i], &name) && name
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

static bool read_prop(Window w, Atom prop, Atom *type, int *format,
                      unsigned long *nitems, unsigned char **data)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *val = NULL;
    int rc = XGetWindowProperty(dpy, w, prop, 0, 65536, False,
                                AnyPropertyType, &actual, &fmt, &n, &after,
                                &val);
    if (rc != Success)
        return false;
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

static bool wait_prop_exact(Window w, Atom prop, Atom want_type,
                            const char *want, size_t want_len, int tries)
{
    for (int t = 0; t < tries; t++) {
        Atom type = None;
        int format = 0;
        unsigned long n = 0;
        unsigned char *val = NULL;
        bool exists = read_prop(w, prop, &type, &format, &n, &val);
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

static bool wait_prop_gone(Window w, Atom prop, int tries)
{
    for (int t = 0; t < tries; t++) {
        Atom type = None;
        int format = 0;
        unsigned long n = 0, after = 0;
        unsigned char *val = NULL;
        int rc = XGetWindowProperty(dpy, w, prop, 0, 16, False,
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

static unsigned char *read_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    unsigned char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[n] = 0;
    *out_len = n;
    return buf;
}

static bool file_equals(const char *path, const char *want)
{
    size_t n = 0;
    unsigned char *data = read_file(path, &n);
    if (!data)
        return false;
    size_t wl = strlen(want);
    bool ok = n == wl && memcmp(data, want, wl) == 0;
    free(data);
    return ok;
}

static void send_finished(Window source, bool ok)
{
    send_client(source, a_finished, (unsigned long)win, ok ? 1u : 0u,
                ok ? (unsigned long)a_copy : 0ul, 0, 0);
}

static void send_selection_notify(XSelectionRequestEvent *r)
{
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SelectionNotify;
    ev.xselection.requestor = r->requestor;
    ev.xselection.selection = r->selection;
    ev.xselection.target = r->target;
    ev.xselection.property = r->property;
    ev.xselection.time = r->time;
    XSendEvent(dpy, r->requestor, False, NoEventMask, &ev);
    XFlush(dpy);
}

static void reply_selection(XSelectionRequestEvent *r, Atom type,
                            const unsigned char *data, size_t len)
{
    XChangeProperty(dpy, r->requestor, r->property, type, 8,
                    PropModeReplace, data, (int)len);
    send_selection_notify(r);
}

static bool event_offered(const XClientMessageEvent *enter, Atom *types,
                          int *out_n)
{
    int n = 0;
    if (enter->data.l[1] & 1) {
        Atom type = None;
        int format = 0;
        unsigned long count = 0;
        unsigned char *val = NULL;
        if (!read_prop((Window)enter->data.l[0], a_typelist, &type,
                       &format, &count, &val))
            return false;
        bool ok = type == XA_ATOM && format == 32 && count <= 16;
        if (ok) {
            long *atoms = (long *)val;
            for (unsigned long i = 0; i < count; i++)
                types[n++] = (Atom)atoms[i];
        }
        if (val)
            XFree(val);
        if (!ok)
            return false;
    } else {
        for (int i = 0; i < 3; i++)
            if (enter->data.l[2 + i])
                types[n++] = (Atom)enter->data.l[2 + i];
    }
    *out_n = n;
    return true;
}

static bool contains_atom(const Atom *types, int n, Atom want)
{
    for (int i = 0; i < n; i++)
        if (types[i] == want)
            return true;
    return false;
}

static int run_raw_target(int argc, char **argv)
{
    if (argc < 8) {
        fprintf(stderr, "raw-target needs <mode> <title> <filename> "
                        "<uri> <file_path> <payload>\n");
        return 2;
    }
    const char *mode = argv[2];
    const char *title = argv[3];
    const char *filename = argv[4];
    const char *uri = argv[5];
    const char *file_path = argv[6];
    const char *payload = argv[7];
    char expect_reply = 'S';
    if (strcmp(mode, "success") == 0)
        expect_reply = 'S';
    else if (strcmp(mode, "refuse") == 0)
        expect_reply = 'E';
    else if (strcmp(mode, "fail") == 0)
        expect_reply = 'F';
    else if (strcmp(mode, "bad-uri") == 0)
        expect_reply = 'E';
    else {
        fprintf(stderr, "unknown raw-target mode %s\n", mode);
        return 2;
    }

    dpy = XOpenDisplay(NULL);
    if (!dpy)
        return 1;
    XSetErrorHandler(ignore_xerror);
    init_atoms();
    int screen = DefaultScreen(dpy);
    win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen),
                              340, 20, 300, 200, 0, 0, 0);
    XStoreName(dpy, win, title);
    unsigned long aware_ver = 5;
    XChangeProperty(dpy, win, a_aware, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)&aware_ver, 1);
    XMapWindow(dpy, win);
    XSync(dpy, False);
    printf("peer up\n");
    fflush(stdout);

    bool ok = true;
    XClientMessageEvent enter;
    if (!wait_cm(a_enter, &enter, 15000)) {
        printf("FAIL: no XdndEnter\n");
        XCloseDisplay(dpy);
        return 1;
    }
    Window source = (Window)enter.data.l[0];
    Atom types[16];
    int ntypes = 0;
    bool list_ok = event_offered(&enter, types, &ntypes);
    check(list_ok && contains_atom(types, ntypes, a_directsave)
          && contains_atom(types, ntypes, a_textplain_utf8),
          "enter offers XdndDirectSave0 + text/plain;charset=utf-8");
    check(((enter.data.l[1] >> 24) & 0xff) >= 5,
          "enter advertises XDND version >= 5");

    XClientMessageEvent pos;
    if (!wait_cm(a_position, &pos, 3000)) {
        printf("FAIL: no XdndPosition\n");
        XCloseDisplay(dpy);
        return 1;
    }
    check((Window)pos.data.l[0] == source
          && (Atom)pos.data.l[4] == a_directsave_action,
          "position carries XdndActionDirectSave");
    send_client(source, a_status, (unsigned long)win, 1, 0, 0,
                (unsigned long)a_copy);

    XClientMessageEvent drop;
    if (!wait_cm(a_drop, &drop, 3000)) {
        printf("FAIL: no XdndDrop\n");
        XCloseDisplay(dpy);
        return 1;
    }
    check((Window)drop.data.l[0] == source, "drop names the source window");

    Atom ptype = None;
    int pformat = 0;
    unsigned long pn = 0;
    unsigned char *pval = NULL;
    bool has_prop = read_prop(source, a_directsave, &ptype, &pformat,
                              &pn, &pval);
    bool prop_exact = has_prop && ptype == a_textplain && pformat == 8
                      && pn == strlen(filename) && pval
                      && memcmp(pval, filename, pn) == 0;
    check(prop_exact, "source property is text/plain/8 exact basename "
                      "(%lu bytes)", pn);
    if (pval)
        XFree(pval);

    XChangeProperty(dpy, source, a_directsave, a_textplain, 8,
                    PropModeReplace, (const unsigned char *)uri,
                    (int)strlen(uri));
    XDeleteProperty(dpy, win, a_reply);
    XConvertSelection(dpy, a_selection, a_directsave, a_reply, win,
                      CurrentTime);
    XFlush(dpy);

    XEvent notify;
    bool got_notify = false;
    uint64_t deadline = now_ms() + 4000;
    while (now_ms() < deadline) {
        XEvent ev;
        if (!wait_event(&ev, 100))
            continue;
        if (ev.type == SelectionNotify && ev.xselection.requestor == win
            && ev.xselection.selection == a_selection) {
            check(ev.xselection.target == a_directsave
                  && ev.xselection.property == a_reply,
                  "selection notify names XdndDirectSave0 + reply property");
            notify = ev;
            got_notify = true;
            break;
        }
    }
    check(got_notify, "source answered the selection request");
    if (!got_notify) {
        printf("RESULT: FAIL\n");
        XCloseDisplay(dpy);
        return 1;
    }
    (void)notify;

    Atom rtype = None;
    int rformat = 0;
    unsigned long rn = 0;
    unsigned char *rval = NULL;
    bool has_reply = read_prop(win, a_reply, &rtype, &rformat, &rn, &rval);
    bool reply_exact = has_reply && rtype == XA_STRING && rformat == 8
                       && rn == 1 && rval && rval[0] == (unsigned char)expect_reply;
    check(reply_exact, "reply is STRING/8 one byte '%c' (got '%c')",
          expect_reply, (rn == 1 && rval) ? rval[0] : '?');
    if (rval)
        XFree(rval);

    if (strcmp(mode, "success") == 0) {
        check(file_equals(file_path, payload),
              "source wrote exact destination contents");
    } else if (strcmp(mode, "refuse") == 0) {
        check(file_equals(file_path, payload),
              "existing file untouched after E refusal");
    } else if (strcmp(mode, "fail") == 0) {
        struct stat st;
        check(stat(file_path, &st) == 0 && S_ISDIR(st.st_mode),
              "existing destination directory untouched after F failure");
    } else {
        struct stat st;
        check(stat(file_path, &st) != 0 && errno == ENOENT,
              "bad URI wrote nothing at '%s'", file_path);
    }

    send_finished(source, expect_reply == 'S');
    bool gone = wait_prop_gone(source, a_directsave, 300);
    check(gone, "source deleted XdndDirectSave0 after XdndFinished");

    printf("RESULT: %s\n", (ok && failures == 0) ? "PASS" : "FAIL");
    XCloseDisplay(dpy);
    return failures ? 1 : 0;
}

static void set_source_property(const char *filename, bool utf8_type)
{
    XChangeProperty(dpy, win, a_directsave,
                    utf8_type ? a_textplain_utf8 : a_textplain, 8,
                    PropModeReplace, (const unsigned char *)filename,
                    (int)strlen(filename));
    XSync(dpy, False);
}

static int run_raw_source(int argc, char **argv)
{
    if (argc < 8) {
        fprintf(stderr, "raw-source needs <mode> <target_title> <filename> "
                        "<expected_uri> <file_path> <payload>\n");
        return 2;
    }
    const char *mode = argv[2];
    const char *target_title = argv[3];
    const char *filename = argv[4];
    const char *expected_uri = argv[5];
    const char *file_path = argv[6];
    const char *payload = argv[7];
    bool fallback = strcmp(mode, "fallback") == 0;
    bool unsafe = strcmp(mode, "unsafe") == 0;
    bool success_uri = strcmp(mode, "success-uri") == 0
                       || strcmp(mode, "utf8-uri") == 0;
    bool utf8_type = strcmp(mode, "utf8-uri") == 0
                     || (argc > 8 && strcmp(argv[8], "utf8") == 0);
    bool refuse = strcmp(mode, "refuse") == 0;
    bool no_fallback = strcmp(mode, "no-fallback") == 0;
    if (!fallback && !unsafe && !success_uri && !refuse && !no_fallback) {
        fprintf(stderr, "unknown raw-source mode %s\n", mode);
        return 2;
    }

    dpy = XOpenDisplay(NULL);
    if (!dpy)
        return 1;
    XSetErrorHandler(ignore_xerror);
    init_atoms();
    int screen = DefaultScreen(dpy);
    win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen),
                              20, 20, 120, 80, 0, 0, 0);
    XStoreName(dpy, win, "xds-raw-src");
    set_source_property(filename, utf8_type);
    XSetSelectionOwner(dpy, a_selection, win, CurrentTime);
    XSync(dpy, False);
    Window target = find_window(target_title, 200);
    if (!target) {
        printf("FAIL: target window not found\n");
        XCloseDisplay(dpy);
        return 1;
    }

    Atom t0 = a_directsave;
    Atom t1 = fallback ? a_octet : a_textplain_utf8;
    Atom t2 = fallback ? a_textplain_utf8 : None;
    send_client(target, a_enter, (unsigned long)win, (5ul << 24),
                (unsigned long)t0, (unsigned long)t1, (unsigned long)t2);
    send_client(target, a_position, (unsigned long)win, 0,
                ((unsigned long)390 << 16) | 70ul, CurrentTime,
                (unsigned long)a_directsave_action);

    XClientMessageEvent status;
    bool got_status = wait_cm(a_status, &status, 3000);
    bool accepted = got_status && (status.data.l[1] & 1) != 0;
    check(got_status && accepted != unsafe,
          "target status %s the XDS position",
          unsafe ? "refuses" : "accepts");
    check(!got_status || (accepted
                          ? (Atom)status.data.l[4] == a_copy
                          : status.data.l[4] == 0),
          "status action reports copy on accept, none on refuse");
    send_client(target, a_drop, (unsigned long)win, 0, CurrentTime, 0, 0);

    if (unsafe) {
        bool finished = false, selection_seen = false;
        uint64_t deadline = now_ms() + 4000;
        while (now_ms() < deadline && !finished) {
            XEvent ev;
            if (!wait_event(&ev, 100))
                continue;
            if (ev.type == SelectionRequest) {
                selection_seen = true;
                continue;
            }
            if (ev.type == ClientMessage
                && ev.xclient.message_type == a_finished) {
                check((Window)ev.xclient.data.l[0] == target,
                      "finished names the target");
                check(ev.xclient.data.l[1] == 0
                      && ev.xclient.data.l[2] == 0,
                      "unsafe filename is refused (finished flags 0)");
                finished = true;
            }
        }
        check(!selection_seen,
              "unsafe filename never reaches a selection conversion");
        check(finished, "target sent XdndFinished for the refused drop");
        bool unchanged = wait_prop_exact(win, a_directsave, a_textplain,
                                         filename, strlen(filename), 20);
        check(unchanged, "target did not write a URI for the unsafe name");
        printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
        XCloseDisplay(dpy);
        return failures ? 1 : 0;
    }

    XEvent ev;
    bool got_req = false;
    XSelectionRequestEvent req;
    uint64_t deadline = now_ms() + 5000;
    while (now_ms() < deadline) {
        if (!wait_event(&ev, 100))
            continue;
        if (ev.type == SelectionRequest) {
            req = ev.xselectionrequest;
            got_req = true;
            break;
        }
    }
    check(got_req, "target requested the XdndDirectSave0 selection");
    if (!got_req) {
        printf("RESULT: FAIL\n");
        XCloseDisplay(dpy);
        return 1;
    }
    check(req.selection == a_selection && req.target == a_directsave
          && req.requestor != None && req.property != None,
          "selection request is XdndSelection -> XdndDirectSave0");

    bool uri_exact = wait_prop_exact(win, a_directsave, a_textplain,
                                     expected_uri, strlen(expected_uri), 50);
    Atom utype = None;
    int ufmt = 0;
    unsigned long un = 0;
    unsigned char *uval = NULL;
    if (read_prop(win, a_directsave, &utype, &ufmt, &un, &uval)) {
        printf("ok: destination property len=%lu type=%s format=%d\n", un,
               utype == a_textplain ? "text/plain" : "other", ufmt);
        if (uval)
            XFree(uval);
    }
    check(uri_exact, "target wrote the exact file:// URI into the property");

    if (success_uri) {
        unsigned char s = 'S';
        reply_selection(&req, XA_STRING, &s, 1);
    } else if (refuse) {
        unsigned char e = 'E';
        reply_selection(&req, XA_STRING, &e, 1);
    } else if (no_fallback) {
        unsigned char f = 'F';
        reply_selection(&req, XA_STRING, &f, 1);
    } else {
        unsigned char f = 'F';
        reply_selection(&req, XA_STRING, &f, 1);
        /* the target must now ask for application/octet-stream */
        bool got_octet = false;
        XSelectionRequestEvent oreq;
        deadline = now_ms() + 3000;
        while (now_ms() < deadline) {
            if (!wait_event(&ev, 100))
                continue;
            if (ev.type == SelectionRequest) {
                oreq = ev.xselectionrequest;
                got_octet = oreq.selection == a_selection
                            && oreq.target == a_octet
                            && oreq.property != None;
                break;
            }
        }
        check(got_octet, "target requested the application/octet-stream "
                        "fallback after F");
        if (got_octet)
            reply_selection(&oreq, a_octet, (const unsigned char *)payload,
                            strlen(payload));
        else
            failures++;
    }

    bool finished = false;
    bool finished_ok = true;
    deadline = now_ms() + 4000;
    while (now_ms() < deadline && !finished) {
        if (!wait_event(&ev, 100))
            continue;
        if (ev.type == SelectionRequest) {
            check(false, "unexpected extra selection request target=%lu",
                  (unsigned long)ev.xselectionrequest.target);
            continue;
        }
        if (ev.type == ClientMessage && ev.xclient.message_type == a_finished) {
            finished = true;
            bool should_ok = success_uri || fallback;
            finished_ok = (Window)ev.xclient.data.l[0] == target
                          && ((ev.xclient.data.l[1] & 1) != 0) == should_ok
                          && (should_ok
                              ? (Atom)ev.xclient.data.l[2] == a_copy
                              : ev.xclient.data.l[2] == 0);
        }
    }
    check(finished && finished_ok,
          "target sent XdndFinished with the right success/action");

    if (success_uri) {
        check(true, "source-side S reply accepted by target");
    } else if (fallback) {
        check(file_equals(file_path, payload),
              "fallback wrote exact file contents");
        check(wait_prop_exact(win, a_directsave, a_textplain, expected_uri,
                              strlen(expected_uri), 20),
              "fallback leaves the destination property non-empty");
    } else if (refuse) {
        check(file_equals(file_path, payload),
              "existing file preserved after E refusal");
        check(wait_prop_exact(win, a_directsave, a_textplain, expected_uri,
                              strlen(expected_uri), 20),
              "E leaves the destination property untouched for cleanup");
    } else {
        Atom type = None;
        int format = 0;
        unsigned long n = 0;
        unsigned char *val = NULL;
        bool exists = read_prop(win, a_directsave, &type, &format, &n, &val);
        check(exists && format == 8 && n == 0,
              "target cleared the source property to length zero after F");
        if (val)
            XFree(val);
        check(file_equals(file_path, payload),
              "existing file preserved after F without fallback");
    }

    printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    XCloseDisplay(dpy);
    return failures ? 1 : 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        fprintf(stderr, "usage: xds_peer raw-target ... | raw-source ...\n");
        return 2;
    }
    if (strcmp(argv[1], "raw-target") == 0)
        return run_raw_target(argc, argv);
    if (strcmp(argv[1], "raw-source") == 0)
        return run_raw_source(argc, argv);
    fprintf(stderr, "unknown mode: %s\n", argv[1]);
    return 2;
}
