/*
 * FDK test helper — drives an X11 window from outside so the self-test can
 * exercise resize and the WM_DELETE_WINDOW close path (test-only tool).
 *
 * Usage:
 *   x11_helper <window-title> <new-width> <new-height>
 *     resize, then send WM_DELETE_WINDOW
 *   x11_helper --resize <window-title> <width> <height>
 *     resize without sending a close request
 *   x11_helper --keys <window-title> <keysym-name>...
 *     send KeyPress+KeyRelease for each keysym (by name, XStringToKeysym)
 *   x11_helper --geom <window-title>
 *     print the window's root-relative geometry as "geom x y w h"
 *   x11_helper --csd-click <window-title> <x> <y>
 *     one press+release inside the client window at window coordinates
 *     (drives the client-side decorations: title bar, buttons, edges)
 *   x11_helper --unmap <window-title>
     unmap the window (the client must report occlusion)
  x11_helper --remap <window-title>
     map the window again (occlusion ends)
  x11_helper --csd-drag <window-title> <x0> <y0> <x1> <y1>
 *     press at (x0,y0), one motion to (x1,y1), release — the CSD
 *     interactive move/resize gesture
 *   x11_helper --resource "<resource line>" | "" [hold-seconds]
 *     set the root window's RESOURCE_MANAGER property (what xrdb does;
 *     an empty value removes it) — the platform's Xft.rgba hint — and
 *     stay connected for the hold time: an X server resets its
 *     properties when the last client goes, so the property only lives
 *     while this connection does
 */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static Window find_by_name(Display *dpy, Window root, const char *title)
{
    Window parent, *children = NULL;
    unsigned int nchildren = 0;
    Window found = None;

    if (XQueryTree(dpy, root, &root, &parent, &children, &nchildren) == 0)
        return None;
    for (unsigned int i = 0; i < nchildren; i++) {
        char *name = NULL;
        if (XFetchName(dpy, children[i], &name) && name) {
            if (strcmp(name, title) == 0) {
                found = children[i];
                XFree(name);
                break;
            }
            XFree(name);
        }
        found = find_by_name(dpy, children[i], title);
        if (found != None)
            break;
    }
    if (children)
        XFree(children);
    return found;
}

int main(int argc, char **argv)
{
    if ((argc == 3 || argc == 4) && strcmp(argv[1], "--resource") == 0) {
        Display *dpy = XOpenDisplay(NULL);
        if (!dpy) {
            fprintf(stderr, "x11_helper: cannot open display\n");
            return 1;
        }
        Window root = DefaultRootWindow(dpy);
        if (argv[2][0])
            XChangeProperty(dpy, root, XA_RESOURCE_MANAGER, XA_STRING, 8,
                            PropModeReplace, (const unsigned char *)argv[2],
                            (int)strlen(argv[2]));
        else
            XDeleteProperty(dpy, root, XA_RESOURCE_MANAGER);
        XSync(dpy, False);
        if (argc == 4)
            sleep((unsigned)atoi(argv[3]));
        XCloseDisplay(dpy);
        return 0;
    }
    bool keys_mode = argc > 1 && strcmp(argv[1], "--keys") == 0;
    bool motif_mode = argc == 3 && strcmp(argv[1], "--motif-hints") == 0;
    bool fake_wm_mode = (argc == 3 || argc == 4)
                        && strcmp(argv[1], "--fake-wm") == 0;
    bool geom_mode = argc == 3 && strcmp(argv[1], "--geom") == 0;
    bool click_mode = argc == 5 && strcmp(argv[1], "--csd-click") == 0;
    bool dclick_mode = argc == 5 && strcmp(argv[1], "--csd-dclick") == 0;
    bool drag_mode = argc == 7 && strcmp(argv[1], "--csd-drag") == 0;
    bool dragback_mode =
        argc == 6 && strcmp(argv[1], "--csd-drag-back") == 0;
    bool capture_mode = argc == 4 && strcmp(argv[1], "--capture") == 0;
    bool unmap_mode = argc == 3 && strcmp(argv[1], "--unmap") == 0;
    bool remap_mode = argc == 3 && strcmp(argv[1], "--remap") == 0;
    bool parent_mode = argc == 3 && strcmp(argv[1], "--parent-of") == 0;
    bool spawn_mode = argc == 5 && strcmp(argv[1], "--spawn-foreign") == 0;
    if (!keys_mode && !motif_mode && !fake_wm_mode && !geom_mode &&
        !unmap_mode && !remap_mode && !parent_mode && !spawn_mode &&
        !click_mode && !dclick_mode && !drag_mode && !dragback_mode &&
        !capture_mode && argc != 4 && argc != 5) {
        fprintf(stderr,
                "usage: %s <title> <new-width> <new-height>\n"
                "       %s --keys <title> <keysym>...\n"
                "       %s --geom <title>\n"
                "       %s --capture <title> <file.ppm>\n"
                "       %s --csd-click <title> <x> <y>\n"
                "       %s --csd-drag <title> <x0> <y0> <x1> <y1>\n"
                "       %s --csd-drag-back <title> <x0> <y0> <y1>\n",
                argv[0], argv[0], argv[0], argv[0], argv[0], argv[0],
                argv[0]);
        return 2;
    }
    if (keys_mode && argc < 4) {
        fprintf(stderr, "usage: %s --keys <title> <keysym>...\n", argv[0]);
        return 2;
    }
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "x11_helper: cannot open display\n");
        return 1;
    }
    if (spawn_mode) {
        /* a foreign window this helper owns and holds alive: the
         * suite passes its XID to the client (wrap + embed target) */
        Window foreign = XCreateSimpleWindow(
            dpy, DefaultRootWindow(dpy), 0, 0,
            (unsigned)atoi(argv[3]), (unsigned)atoi(argv[4]), 0, 0, 0);
        XStoreName(dpy, foreign, argv[2]);
        XMapWindow(dpy, foreign);
        XSync(dpy, False); /* the id is client-side; the window is not */
        printf("XID %lu\n", (unsigned long)foreign);
        fflush(stdout);
        for (;;)
            pause(); /* the window dies with this connection */
    }

    /* the classic mode is "<title> <new-width> <new-height>" (the title
     * first); every --flag mode takes the title as argv[2] */
    bool classic = argc == 4 && !keys_mode && !geom_mode && !unmap_mode
                   && !remap_mode && !parent_mode && !spawn_mode
                   && !click_mode &&
                   !dclick_mode && !drag_mode && !dragback_mode &&
                   !capture_mode;
    const char *title = classic ? argv[1] : argv[2];
    int nw = 0, nh = 0;
    if (classic) {
        nw = atoi(argv[2]);
        nh = atoi(argv[3]);
    }

    Window win = None;
    for (int tries = 0; tries < 50 && win == None; tries++) {
        win = find_by_name(dpy, DefaultRootWindow(dpy),
                           keys_mode ? argv[2] : title);
        if (win == None) {
            XSync(dpy, False);
            usleep(100 * 1000);
        }
    }
    if (win == None) {
        fprintf(stderr, "x11_helper: window \"%s\" not found\n", title);
        XCloseDisplay(dpy);
        return 1;
    }

    if (argc == 5 && strcmp(argv[1], "--resize") == 0) {
        XResizeWindow(dpy, win, (unsigned)atoi(argv[3]), (unsigned)atoi(argv[4]));
        XSync(dpy, False);
        XCloseDisplay(dpy);
        return 0;
    }
    if (motif_mode) {
        /* read back the window's _MOTIF_WM_HINTS: the suite asserts
         * the CSD request keeps all functions granted (Openbox drops
         * MOVE/RESIZE from a decorations-only request) */
        Display *md = dpy;
        Window w = find_by_name(md, DefaultRootWindow(md), argv[2]);
        if (!w) {
            fprintf(stderr, "motif-hints: window '%s' not found\n", argv[2]);
            XCloseDisplay(md);
            return 2;
        }
        Atom a = XInternAtom(md, "_MOTIF_WM_HINTS", True);
        unsigned long n = 0, extra = 0, *v = NULL;
        int fmt = 0;
        Atom type = None;
        if (!a || XGetWindowProperty(md, w, a, 0, 5, False, a, &type, &fmt,
                                     &n, &extra, (unsigned char **)&v)
                != Success || !v || n < 3) {
            fprintf(stderr, "motif-hints: no _MOTIF_WM_HINTS on %lu\n",
                    (unsigned long)w);
            XFree(v);
            XCloseDisplay(md);
            return 3;
        }
        /* flags, functions, decorations in longs */
        printf("motif flags=%lu functions=%lu decorations=%lu\n", v[0],
               v[1], v[2]);
        XFree(v);
        XCloseDisplay(md);
        return 0;
    }
    if (fake_wm_mode) {
        /* a minimal EWMH window manager for the self-test: advertises
         * _NET_SUPPORTING_WM_CHECK + _NET_SUPPORTED (so the toolkit's
         * capability probe succeeds) and answers _NET_WM_MOVERESIZE by
         * moving/resizing the target window itself — the same contract
         * Openbox, mutter and kwin implement for CSD drags */
        int hold = atoi(argv[2]);
        /* mode "ignore": advertise _NET_WM_MOVERESIZE but drop the
         * client messages — exactly what Openbox did on the user's
         * desktop, exercising the toolkit's fallback */
        bool ignore_mr = argc == 4 && strcmp(argv[3], "ignore") == 0;
        Display *wd = dpy;
        Window root = DefaultRootWindow(wd);
        Atom check = XInternAtom(wd, "_NET_SUPPORTING_WM_CHECK", False);
        Atom supported = XInternAtom(wd, "_NET_SUPPORTED", False);
        Atom moveresize = XInternAtom(wd, "_NET_WM_MOVERESIZE", False);
        Atom state = XInternAtom(wd, "_NET_WM_STATE", False);
        Window self = XCreateSimpleWindow(wd, root, -100, -100, 1, 1, 0, 0, 0);
        XChangeProperty(wd, root, check, XA_WINDOW, 32, PropModeReplace,
                        (unsigned char *)&self, 1);
        XChangeProperty(wd, self, check, XA_WINDOW, 32, PropModeReplace,
                        (unsigned char *)&self, 1);
        Atom sup[2] = { moveresize, state };
        XChangeProperty(wd, root, supported, XA_ATOM, 32, PropModeReplace,
                        (unsigned char *)sup, 2);
        XSelectInput(wd, root, SubstructureRedirectMask |
                               SubstructureNotifyMask);
        XSync(wd, False);
        fprintf(stderr, "fake-wm: up for %d s\n", hold);
        time_t end = time(NULL) + hold;
        while (time(NULL) < end) {
            while (XPending(wd)) {
                XEvent ev;
                XNextEvent(wd, &ev);
                if (ev.type != ClientMessage)
                    continue;
                if (ev.xclient.message_type != moveresize)
                    continue;
                if (ignore_mr) {
                    if (getenv("FDK_CSD_DEBUG"))
                        fprintf(stderr,
                                "fake-wm: ignoring moveresize\n");
                    continue;
                }
                long dir = ev.xclient.data.l[2];
                Window target = ev.xclient.window;
                if (getenv("FDK_CSD_DEBUG"))
                    fprintf(stderr, "fake-wm: moveresize dir=%ld on %lu\n",
                            dir, (unsigned long)target);
                if (dir == 8) { /* _NET_WM_MOVERESIZE_MOVE */
                    /* the real WMs honor the grab offset; this one
                     * just moves the window relatively so the check
                     * is independent of where the window sits */
                    int cx, cy;
                    Window child;
                    XTranslateCoordinates(wd, target, root, 0, 0, &cx, &cy,
                                          &child);
                    XMoveWindow(wd, target, cx + 100, cy + 50);
                } else if (dir == 4) { /* _NET_WM_MOVERESIZE_SIZE_SE */
                    XWindowAttributes a;
                    XGetWindowAttributes(wd, target, &a);
                    XMoveResizeWindow(wd, target, a.x, a.y, a.width + 100,
                                      a.height + 80);
                }
                XSync(wd, False);
            }
            usleep(20 * 1000);
        }
        XCloseDisplay(wd);
        return 0;
    }
    if (unmap_mode) {
        XUnmapWindow(dpy, win);
        XCloseDisplay(dpy);
        return 0;
    }
    if (remap_mode) {
        XMapWindow(dpy, win);
        XCloseDisplay(dpy);
        return 0;
    }
    if (parent_mode) {
        Window root, parent2, *children = NULL;
        unsigned int n = 0;
        if (XQueryTree(dpy, win, &root, &parent2, &children, &n) && children)
            XFree(children);
        printf("parent %lu\n", (unsigned long)parent2);
        XCloseDisplay(dpy);
        return 0;
    }
    if (geom_mode) {
        XWindowAttributes a;
        int rx, ry;
        Window child;
        XGetWindowAttributes(dpy, win, &a);
        XTranslateCoordinates(dpy, win, DefaultRootWindow(dpy), 0, 0, &rx,
                              &ry, &child);
        printf("geom %d %d %d %d\n", rx, ry, a.width, a.height);
        XCloseDisplay(dpy);
        return 0;
    }
    if (capture_mode) {
        /* what the server actually shows for the window (the canvas
         * itself always has the right pixels): the off-screen-excursion
         * check compares this before and after the move */
        XWindowAttributes a;
        if (!XGetWindowAttributes(dpy, win, &a) || a.width <= 0 ||
            a.height <= 0) {
            fprintf(stderr, "capture: no window attributes\n");
            XCloseDisplay(dpy);
            return 1;
        }
        XImage *im = XGetImage(dpy, win, 0, 0, (unsigned)a.width,
                               (unsigned)a.height, AllPlanes, ZPixmap);
        if (!im) {
            fprintf(stderr, "capture: XGetImage failed\n");
            XCloseDisplay(dpy);
            return 1;
        }
        FILE *f = fopen(argv[3], "wb");
        if (!f) {
            fprintf(stderr, "capture: cannot write %s\n", argv[3]);
            XDestroyImage(im);
            XCloseDisplay(dpy);
            return 1;
        }
        fprintf(f, "P6\n%d %d\n255\n", a.width, a.height);
        for (int y = 0; y < a.height; y++) {
            for (int x = 0; x < a.width; x++) {
                unsigned long px = XGetPixel(im, x, y);
                unsigned char rgb[3] = { (px >> 16) & 255,
                                         (px >> 8) & 255, px & 255 };
                fwrite(rgb, 1, 3, f);
            }
        }
        fclose(f);
        XDestroyImage(im);
        printf("captured %dx%d to %s\n", a.width, a.height, argv[3]);
        XCloseDisplay(dpy);
        return 0;
    }
    if (click_mode || dclick_mode) {
        /* one press+release inside the client window (--csd-click x y)
         * or two in quick succession (--csd-dclick x y: the CSD title
         * bar's maximize toggle). x/y are window coordinates. */
        int x = atoi(argv[3]), y = atoi(argv[4]);
        int rx, ry;
        Window child;
        XTranslateCoordinates(dpy, win, DefaultRootWindow(dpy), x, y, &rx,
                              &ry, &child);
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xbutton.window = win;
        ev.xbutton.root = DefaultRootWindow(dpy);
        ev.xbutton.time = CurrentTime;
        ev.xbutton.x = x;
        ev.xbutton.y = y;
        ev.xbutton.x_root = rx;
        ev.xbutton.y_root = ry;
        ev.xbutton.button = Button1;
        ev.xbutton.same_screen = True;
        int pairs = dclick_mode ? 2 : 1;
        for (int i = 0; i < pairs; i++) {
            ev.xbutton.type = ButtonPress;
            ev.xbutton.state = 0;
            XSendEvent(dpy, win, False, ButtonPressMask, &ev);
            XFlush(dpy);
            usleep(120 * 1000);
            ev.xbutton.type = ButtonRelease;
            ev.xbutton.state = Button1Mask;
            XSendEvent(dpy, win, False, ButtonReleaseMask, &ev);
            XFlush(dpy);
            usleep(120 * 1000);
        }
        XCloseDisplay(dpy);
        return 0;
    }
    if (drag_mode) {
            int x0 = atoi(argv[3]), y0 = atoi(argv[4]);
            int x1 = atoi(argv[5]), y1 = atoi(argv[6]);
            int rx, ry;
            Window child;
            /* the gesture's root geometry is captured once, before the
             * press: every root coordinate below is the fixed origin
             * plus the window-relative point. Recomputing from the
             * window mid-gesture would double-count the pixels the
             * client moved it already (the client's drag math works in
             * root-space displacement). */
            int ox, oy;
            XTranslateCoordinates(dpy, win, DefaultRootWindow(dpy), 0, 0,
                                  &ox, &oy, &child);
            /* warp the real pointer to the press point first: the
             * client's drag path reads the pointer position itself, so
             * the synthetic events must agree with it */
            XWarpPointer(dpy, None, DefaultRootWindow(dpy), 0, 0, 0, 0,
                         ox + x0, oy + y0);
            XSync(dpy, False);
            usleep(120 * 1000);
            rx = ox + x0;
            ry = oy + y0;
            XEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.xbutton.type = ButtonPress;
            ev.xbutton.window = win;
            ev.xbutton.root = DefaultRootWindow(dpy);
            ev.xbutton.time = CurrentTime;
            ev.xbutton.x = x0;
            ev.xbutton.y = y0;
            ev.xbutton.x_root = rx;
            ev.xbutton.y_root = ry;
            ev.xbutton.button = Button1;
            ev.xbutton.same_screen = True;
            XSendEvent(dpy, win, False, ButtonPressMask, &ev);
            XFlush(dpy);
            usleep(200 * 1000);
            /* an intermediate motion (the first motion past the
             * threshold only starts the drag), then the end point */
            XWarpPointer(dpy, None, DefaultRootWindow(dpy), 0, 0, 0, 0,
                         ox + (x0 + x1) / 2, oy + (y0 + y1) / 2);
            XSync(dpy, False);
            usleep(150 * 1000);
            memset(&ev, 0, sizeof(ev));
            ev.xmotion.type = MotionNotify;
            ev.xmotion.window = win;
            ev.xmotion.root = DefaultRootWindow(dpy);
            ev.xmotion.time = CurrentTime;
            ev.xmotion.x = (x0 + x1) / 2;
            ev.xmotion.y = (y0 + y1) / 2;
            ev.xmotion.x_root = ox + (x0 + x1) / 2;
            ev.xmotion.y_root = oy + (y0 + y1) / 2;
            ev.xmotion.state = Button1Mask;
            ev.xmotion.same_screen = True;
            XSendEvent(dpy, win, False, PointerMotionMask, &ev);
            XFlush(dpy);
            usleep(150 * 1000);
            XWarpPointer(dpy, None, DefaultRootWindow(dpy), 0, 0, 0, 0,
                         ox + x1, oy + y1);
            XSync(dpy, False);
            usleep(150 * 1000);
            memset(&ev, 0, sizeof(ev));
            ev.xmotion.type = MotionNotify;
            ev.xmotion.window = win;
            ev.xmotion.root = DefaultRootWindow(dpy);
            ev.xmotion.time = CurrentTime;
            ev.xmotion.x = x1;
            ev.xmotion.y = y1;
            ev.xmotion.x_root = ox + x1;
            ev.xmotion.y_root = oy + y1;
            ev.xmotion.state = Button1Mask;
            ev.xmotion.same_screen = True;
            XSendEvent(dpy, win, False, PointerMotionMask, &ev);
            XFlush(dpy);
            usleep(250 * 1000);
            memset(&ev, 0, sizeof(ev));
            ev.xbutton.type = ButtonRelease;
            ev.xbutton.window = win;
            ev.xbutton.root = DefaultRootWindow(dpy);
            ev.xbutton.time = CurrentTime;
            ev.xbutton.x = x1;
            ev.xbutton.y = y1;
            ev.xbutton.x_root = ox + x1;
            ev.xbutton.y_root = oy + y1;
            ev.xbutton.button = Button1;
            ev.xbutton.state = Button1Mask;
            ev.xbutton.same_screen = True;
            XSendEvent(dpy, win, False, ButtonReleaseMask, &ev);
            XFlush(dpy);
            usleep(200 * 1000);
            XCloseDisplay(dpy);
            return 0;
    }
    if (dragback_mode) {
        /* one gesture that takes the window down until its content is
         * off the screen and brings it back, then releases: the server
         * discards the off-screen pixels and owes Expose events for
         * them, so the client must restore the text from its retained
         * canvas while the pointer is still held */
        int x0 = atoi(argv[3]), y0 = atoi(argv[4]), y1 = atoi(argv[5]);
        Window child;
        int ox, oy;
        XTranslateCoordinates(dpy, win, DefaultRootWindow(dpy), 0, 0, &ox,
                              &oy, &child);
        XWarpPointer(dpy, None, DefaultRootWindow(dpy), 0, 0, 0, 0,
                     ox + x0, oy + y0);
        XSync(dpy, False);
        usleep(120 * 1000);
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xbutton.type = ButtonPress;
        ev.xbutton.window = win;
        ev.xbutton.root = DefaultRootWindow(dpy);
        ev.xbutton.time = CurrentTime;
        ev.xbutton.x = x0;
        ev.xbutton.y = y0;
        ev.xbutton.x_root = ox + x0;
        ev.xbutton.y_root = oy + y0;
        ev.xbutton.button = Button1;
        ev.xbutton.same_screen = True;
        XSendEvent(dpy, win, False, ButtonPressMask, &ev);
        XFlush(dpy);
        usleep(200 * 1000);

        int ys[4] = { (y0 + y1) / 2, y1, (y0 + y1) / 2, y0 };
        for (int i = 0; i < 4; i++) {
            XWarpPointer(dpy, None, DefaultRootWindow(dpy), 0, 0, 0, 0,
                         ox + x0, oy + ys[i]);
            XSync(dpy, False);
            usleep(120 * 1000);
            memset(&ev, 0, sizeof(ev));
            ev.xmotion.type = MotionNotify;
            ev.xmotion.window = win;
            ev.xmotion.root = DefaultRootWindow(dpy);
            ev.xmotion.time = CurrentTime;
            ev.xmotion.x = x0;
            ev.xmotion.y = ys[i];
            ev.xmotion.x_root = ox + x0;
            ev.xmotion.y_root = oy + ys[i];
            ev.xmotion.state = Button1Mask;
            ev.xmotion.same_screen = True;
            XSendEvent(dpy, win, False, PointerMotionMask, &ev);
            XFlush(dpy);
            usleep(150 * 1000);
        }

        memset(&ev, 0, sizeof(ev));
        ev.xbutton.type = ButtonRelease;
        ev.xbutton.window = win;
        ev.xbutton.root = DefaultRootWindow(dpy);
        ev.xbutton.time = CurrentTime;
        ev.xbutton.x = x0;
        ev.xbutton.y = y0;
        ev.xbutton.x_root = ox + x0;
        ev.xbutton.y_root = oy + y0;
        ev.xbutton.button = Button1;
        ev.xbutton.state = Button1Mask;
        ev.xbutton.same_screen = True;
        XSendEvent(dpy, win, False, ButtonReleaseMask, &ev);
        XFlush(dpy);
        usleep(200 * 1000);
        XCloseDisplay(dpy);
        return 0;
    }

    if (argc > 2 && strcmp(argv[1], "--keys") == 0) {
        /* key injection: the IME/compose paths process KeyPress
         * events through XIM or the built-in engine */
        for (int k = 3; k < argc; k++) {
            KeySym ks = XStringToKeysym(argv[k]);
            if (!ks || ks == NoSymbol) {
                fprintf(stderr, "x11_helper: unknown keysym %s\n", argv[k]);
                XCloseDisplay(dpy);
                return 1;
            }
            for (int press = 1; press >= 0; press--) {
                XEvent ev;
                memset(&ev, 0, sizeof(ev));
                ev.xkey.type = press ? KeyPress : KeyRelease;
                ev.xkey.window = win;
                ev.xkey.root = DefaultRootWindow(dpy);
                ev.xkey.subwindow = None;
                ev.xkey.time = CurrentTime;
                ev.xkey.x = 10;
                ev.xkey.y = 10;
                ev.xkey.x_root = 10;
                ev.xkey.y_root = 10;
                ev.xkey.state = 0;
                ev.xkey.keycode = XKeysymToKeycode(dpy, ks);
                ev.xkey.same_screen = True;
                if (ev.xkey.keycode == 0) {
                    /* a keysym with no keycode on this layout (dead
                     * keys on US): map it onto the last keycode for
                     * the life of the injection, then restore */
                    int min_kc = 0, max_kc = 0, per = 0;
                    XDisplayKeycodes(dpy, &min_kc, &max_kc);
                    int kc = max_kc;
                    int n_old = 0;
                    KeySym *old = XGetKeyboardMapping(dpy, kc, 1, &per);
                    XChangeKeyboardMapping(dpy, kc, 1, &ks, 1);
                    XSync(dpy, False);
                    ev.xkey.keycode = (unsigned)kc;
                    XSendEvent(dpy, win, False, NoEventMask, &ev);
                    XFlush(dpy);
                    usleep(80 * 1000);
                    if (old) {
                        XChangeKeyboardMapping(dpy, kc, per, old, 1);
                        XFree(old);
                    }
                    XFlush(dpy);
                    usleep(30 * 1000);
                    continue;
                }
                XSendEvent(dpy, win, False, NoEventMask, &ev);
                XFlush(dpy);
                usleep(80 * 1000);
            }
        }
        XCloseDisplay(dpy);
        return 0;
    }

    /* resize -> the client must handle ConfigureNotify + redraw */
    XResizeWindow(dpy, win, (unsigned)nw, (unsigned)nh);
    XSync(dpy, False);
    usleep(700 * 1000);

    /* WM_DELETE_WINDOW -> the client must treat it as a close request */
    Atom protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    Atom delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = protocols;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)delete;
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, win, False, NoEventMask, &ev);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return 0;
}
