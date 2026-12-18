#!/usr/bin/env python3
"""Live check for the CSD resize-during-drag repaint (no xwd needed).

Starts csd_demo under Xvfb (no WM: the manual drag path), presses the
SE edge, drags half-way and holds until a small X client
screenshots the root through XGetImage, then releases. The window must
already show the grown geometry with the chrome painted during the
hold; before the fix the grown area kept stale pixels until release.
"""
import os
import struct
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack
from xvfb import start as start_xvfb

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")

DRIVE_C = r'''
/* press (648,516) + one motion to (798,636) on the "CSD Demo" window,
 * then exit: the drag stays held because nobody sends the release */
#include <X11/Xlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static Window find(Display *d, Window root) {
    for (int tries = 0; tries < 50; tries++) {
        Window dummy, *ch = NULL; unsigned int n = 0;
        if (XQueryTree(d, root, &dummy, &dummy, &ch, &n)) {
            for (unsigned i = 0; i < n; i++) {
                char *nm = NULL;
                if (XFetchName(d, ch[i], &nm) && nm &&
                    strcmp(nm, "CSD Demo") == 0) {
                    Window found = ch[i];
                    XFree(nm); XFree(ch); return found;
                }
                if (nm) XFree(nm);
            }
            if (ch) XFree(ch);
        }
        XSync(d, False); usleep(100000);
    }
    return None;
}
int main(void) {
    Display *d = XOpenDisplay(NULL);
    if (!d) return 1;
    Window root = DefaultRootWindow(d);
    Window win = find(d, root);
    if (!win) { fprintf(stderr, "drive: no window\n"); return 1; }
    int ox, oy; Window child;
    XTranslateCoordinates(d, win, root, 0, 0, &ox, &oy, &child);
    XEvent ev; memset(&ev, 0, sizeof(ev));
    ev.xbutton.type = ButtonPress;
    ev.xbutton.window = win; ev.xbutton.root = root;
    ev.xbutton.time = CurrentTime;
    ev.xbutton.x = 648; ev.xbutton.y = 516;
    ev.xbutton.x_root = ox + 648; ev.xbutton.y_root = oy + 516;
    ev.xbutton.button = Button1; ev.xbutton.state = 0;
    ev.xbutton.same_screen = True;
    XSendEvent(d, win, False, ButtonPressMask, &ev);
    XSync(d, False);
    memset(&ev, 0, sizeof(ev));
    ev.xmotion.type = MotionNotify;
    ev.xmotion.window = win; ev.xmotion.root = root;
    ev.xmotion.time = CurrentTime;
    ev.xmotion.x = 798; ev.xmotion.y = 636;
    ev.xmotion.x_root = ox + 798; ev.xmotion.y_root = oy + 636;
    ev.xmotion.state = Button1Mask; ev.xmotion.same_screen = True;
    XSendEvent(d, win, False, PointerMotionMask, &ev);
    XCloseDisplay(d);
    return 0;
}
'''

RELEASE_C = r'''
/* a raw ButtonRelease at (798,636): ends the held drag */
#include <X11/Xlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static Window find(Display *d, Window root) {
    for (int tries = 0; tries < 20; tries++) {
        Window dummy, *ch = NULL; unsigned int n = 0;
        if (XQueryTree(d, root, &dummy, &dummy, &ch, &n)) {
            for (unsigned i = 0; i < n; i++) {
                char *nm = NULL;
                if (XFetchName(d, ch[i], &nm) && nm &&
                    strcmp(nm, "CSD Demo") == 0) {
                    Window found = ch[i];
                    XFree(nm); XFree(ch); return found;
                }
                if (nm) XFree(nm);
            }
            if (ch) XFree(ch);
        }
        XSync(d, False); usleep(100000);
    }
    return None;
}
int main(void) {
    Display *d = XOpenDisplay(NULL);
    if (!d) return 1;
    Window root = DefaultRootWindow(d);
    Window win = find(d, root);
    if (!win) return 1;
    int ox, oy; Window child;
    XTranslateCoordinates(d, win, root, 0, 0, &ox, &oy, &child);
    XEvent ev; memset(&ev, 0, sizeof(ev));
    ev.xbutton.type = ButtonRelease;
    ev.xbutton.window = win; ev.xbutton.root = root;
    ev.xbutton.time = CurrentTime;
    ev.xbutton.x = 798; ev.xbutton.y = 636;
    ev.xbutton.x_root = ox + 798; ev.xbutton.y_root = oy + 636;
    ev.xbutton.button = Button1; ev.xbutton.state = Button1Mask;
    ev.xbutton.same_screen = True;
    XSendEvent(d, win, False, ButtonReleaseMask, &ev);
    XCloseDisplay(d);
    return 0;
}
'''

SHOT_C = r'''
/* screenshot the root via XGetImage into a P6 PPM */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
int main(int argc, char **argv) {
    Display *d = XOpenDisplay(NULL);
    if (!d) return 1;
    Window root = DefaultRootWindow(d);
    int W = DisplayWidth(d, DefaultScreen(d));
    int H = DisplayHeight(d, DefaultScreen(d));
    XImage *img = XGetImage(d, root, 0, 0, W, H, AllPlanes, ZPixmap);
    if (!img) return 2;
    FILE *f = fopen(argv[1], "wb");
    if (!f) return 3;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            unsigned long p = XGetPixel(img, x, y);
            fputc((int)((p >> 16) & 0xFF), f);
            fputc((int)((p >> 8) & 0xFF), f);
            fputc((int)(p & 0xFF), f);
        }
    fclose(f);
    XDestroyImage(img);
    XCloseDisplay(d);
    return 0;
}
'''


def compile_c(tmp, name, code):
    src = os.path.join(tmp, name + ".c")
    exe = os.path.join(tmp, name)
    with open(src, "w") as f:
        f.write(code)
    r = subprocess.run(["cc", "-O2", src, "-lX11", "-o", exe],
                       capture_output=True, text=True)
    if r.returncode != 0:
        print(f"FAIL: {name} compile:\n{r.stderr}")
        return None
    return exe


def load_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    idx = data.index(b"255\n") + 4
    w, h = map(int, data[3:idx].split(b"\n")[0].split())
    return w, h, data[idx:]


def px(w, buf, x, y):
    o = (y * w + x) * 3
    return buf[o], buf[o + 1], buf[o + 2]


def main():
    with ExitStack() as stack:
        tmp = stack.enter_context(tempfile.TemporaryDirectory(prefix="fdk-resize-"))
        xvfb, display = start_xvfb()
        stack.callback(stop, xvfb)
        env = dict(os.environ, DISPLAY=display, FDK_CSD="1")
        env.pop("WAYLAND_DISPLAY", None)
        debug = stack.enter_context(open(os.path.join(tmp, "csd_demo.err"), "w"))
        return check(stack, tmp, env, debug)


def stop(proc):
    if proc.poll() is None:
        proc.kill()
    proc.wait()


def check(stack, tmp, env, _dbg):
    proc = subprocess.Popen([os.path.join(BUILD, "examples", "csd_demo"),
                             "--backend", "x11", "--wait-close"],
                            env=env, stdout=subprocess.DEVNULL,
                            stderr=_dbg, bufsize=1)
    stack.callback(stop, proc)

    helper = os.path.join(tmp, "x11_helper")
    if not os.path.exists(helper):
        subprocess.run(["cc", "-O2", os.path.join(ROOT, "tests",
                         "x11_helper.c"), "-lX11", "-o", helper], check=True)

    def geom():
        r = subprocess.run([helper, "--geom", "CSD Demo"], env=env,
                           capture_output=True, text=True)
        for line in r.stdout.splitlines():
            if line.startswith("geom "):
                _, x, y, w, h = line.split()
                return int(x), int(y), int(w), int(h)
        return None

    drive = compile_c(tmp, "drive", DRIVE_C)
    release = compile_c(tmp, "release", RELEASE_C)
    shot = compile_c(tmp, "shot", SHOT_C)
    if not (drive and release and shot):
        return 1

    # A configured window may still contain the old frame. Keep the
    # gesture held until the root actually shows both new chrome strips.
    ppm = os.path.join(tmp, "mid.ppm")

    def wait_frame(width, height, bar_x):
        deadline = time.monotonic() + 10
        g = None
        while proc.poll() is None and time.monotonic() < deadline:
            g = geom()
            if not g or g[2:] != (width, height):
                continue
            subprocess.run([shot, ppm], env=env, check=True, timeout=5)
            w, _, buf = load_ppm(ppm)
            bar = px(w, buf, g[0] + bar_x, g[1] + 10)
            edge = px(w, buf, g[0] + width - 2, g[1] + 300)
            if (all(abs(a-b) <= 3 for a, b in zip(bar, (36, 38, 46)))
                    and all(abs(a-b) <= 3 for a, b in zip(edge, (44, 47, 55)))):
                return g
        raise RuntimeError(f"no painted {width}x{height} frame, last geometry {g}")

    g0 = wait_frame(650, 519, 60)
    print("before drag:", g0)
    subprocess.run([drive], env=env, check=True, timeout=10)
    g_mid = wait_frame(g0[2] + 150, g0[3] + 120, g0[2] + 60)
    print("mid-drag geometry:", g_mid)
    subprocess.run([release], env=env, check=True, timeout=10)
    g_end = geom()
    print("after release:", g_end)

    subprocess.run([helper, "--csd-click", "CSD Demo", str(g_end[2] - 21),
                    "17"], env=env, capture_output=True)
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        raise RuntimeError("close after drag timed out")
    if os.environ.get("FDK_CSD_DEBUG"):
        print("--- csd_demo stderr (tail) ---")
        with open(os.path.join(tmp, "csd_demo.err")) as f:
            print(f.read()[-1500:])
    if proc.stderr:
        print("--- app stderr (csd debug) ---")
        print(proc.stderr.read().decode(errors="replace")[-1500:])

    ok = True
    want_w, want_h = g0[2] + 150, g0[3] + 120
    if g_mid is None or g_mid[2] != want_w or g_mid[3] != want_h:
        ok = False
        print(f"FAIL: mid-drag geometry {g_mid} want {want_w}x{want_h}")
    W, H, buf = load_ppm(ppm)
    # the title bar inside the GROWN region must be chrome (36,38,46)
    x, y = g_mid[0] + g0[2] + 60, g_mid[1] + 10
    r, g, b = px(W, buf, x, y)
    if not (abs(r - 36) <= 3 and abs(g - 38) <= 3 and abs(b - 46) <= 3):
        ok = False
        print(f"FAIL: grown-area bar at ({x},{y}) rgb=({r},{g},{b})"
              " want ~(36,38,46): chrome not painted live during the drag")
    # the grown right edge strip must be its color (44,47,55)
    x2, y2 = g_mid[0] + want_w - 2, g_mid[1] + 300
    r2, g2, b2 = px(W, buf, x2, y2)
    if not (abs(r2 - 44) <= 3 and abs(g2 - 47) <= 3 and abs(b2 - 55) <= 3):
        ok = False
        print(f"FAIL: grown right edge at ({x2},{y2}) rgb=({r2},{g2},{b2})"
              " want ~(44,47,55)")
    print("LIVE RESIZE REPAINT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
