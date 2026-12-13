#!/usr/bin/env python3
"""Live check for the CSD resize-during-drag repaint (no xwd needed).

Starts csd_demo under Xvfb (no WM: the manual drag path), presses the
SE edge, drags half-way and HOLDS ~2 s while a small X client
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
    XFlush(d); usleep(250000);
    memset(&ev, 0, sizeof(ev));
    ev.xmotion.type = MotionNotify;
    ev.xmotion.window = win; ev.xmotion.root = root;
    ev.xmotion.time = CurrentTime;
    ev.xmotion.x = 798; ev.xmotion.y = 636;
    ev.xmotion.x_root = ox + 798; ev.xmotion.y_root = oy + 636;
    ev.xmotion.state = Button1Mask; ev.xmotion.same_screen = True;
    XSendEvent(d, win, False, PointerMotionMask, &ev);
    XFlush(d);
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
    XFlush(d);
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
    tmp = tempfile.mkdtemp(prefix="fdk-liverezise-")
    display = f":{os.getpid() % 300 + 101}"
    xvfb = subprocess.Popen(["Xvfb", display, "-screen", "0",
                             "1280x1024x24"],
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    env = dict(os.environ, DISPLAY=display, FDK_CSD="1")
    env.pop("WAYLAND_DISPLAY", None)
    # probe the display with the toolkit itself (no xdpyinfo here)
    hello = os.path.join(BUILD, "examples", "hello_window")
    for _ in range(50):
        if subprocess.run([hello, "--backend", "x11", "--frames", "1"],
                          env=env, capture_output=True).returncode == 0:
            break
        time.sleep(0.1)
    else:
        xvfb.terminate()
        print("FAIL: Xvfb did not come up")
        return 1

    _dbg = open(os.path.join(tmp, "csd_demo.err"), "w")
    proc = subprocess.Popen([os.path.join(BUILD, "examples", "csd_demo"),
                             "--backend", "x11", "--wait-close"],
                            env=env, stdout=subprocess.DEVNULL,
                            stderr=_dbg, bufsize=1)
    time.sleep(1.5)

    helper = os.path.join(BUILD, "x11_helper")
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

    g0 = geom()
    print("before drag:", g0)

    drive = compile_c(tmp, "drive", DRIVE_C)
    release = compile_c(tmp, "release", RELEASE_C)
    shot = compile_c(tmp, "shot", SHOT_C)
    if not (drive and release and shot):
        proc.kill(); xvfb.terminate()
        return 1

    subprocess.run([drive], env=env, capture_output=True)
    # the drag is HELD mid-gesture; poll for the grown geometry rather
    # than a fixed 2 s sleep — under CPU contention the client may be
    # scheduled late, and the assertion (mid-gesture repaint) is about
    # ORDER, not wall-clock speed. The polling is bounded (10 s).
    want_w, want_h = 800, 639
    deadline = time.time() + 10.0
    g_mid = None
    while time.time() < deadline:
        g_mid = geom()
        if g_mid and g_mid[2] >= want_w and g_mid[3] >= want_h:
            break
        time.sleep(0.2)
    print("mid-drag geometry:", g_mid)
    time.sleep(0.5)  # let the repaint land after the geometry
    ppm = os.path.join(tmp, "mid.ppm")
    subprocess.run([shot, ppm], env=env, capture_output=True)

    subprocess.run([release], env=env, capture_output=True)
    time.sleep(0.6)
    g_end = geom()
    print("after release:", g_end)

    subprocess.run([helper, "--csd-click", "CSD Demo", str(g_end[2] - 21),
                    "17"], env=env, capture_output=True)
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
    xvfb.terminate()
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
