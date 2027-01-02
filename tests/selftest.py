#!/usr/bin/env python3
"""FDK self-test — `make check`.

Layers, from inside out:
  1. canvas_test.c    — renderer unit test (no display needed);
                        glyph_test.c — glyph engine: LCD render, strokes;
                        bidi_test.c — full UAX #9 + BidiCharacterTest.txt
  2. X11 suite        — every example runs under Xvfb; rendered pixels are
                        verified against the deterministic example layouts;
                        events_probe is driven by tests/x11_helper.c
                        (resize + WM_DELETE_WINDOW)
  3. Wayland suite    — tests/mock_compositor.py runs the full conformance
                        handshake, verifies protocol, fd passing and pixels

Collects failures across independent scenarios before exiting non-zero.
"""
import ctypes
import glob
import os
from contextlib import contextmanager
import traceback
from xvfb import start as start_xvfb
import re
import shutil
import signal
import select
import struct
import subprocess
import sys
import tempfile
import resource
import time
# never leave core dumps behind: children inherit this rlimit, so a
# crashing example under test cannot drop a `core` file into the repo
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")

passed = []
failed = []

# when the library was built with sanitizers (make check under
# CFLAGS=-fsanitize=...), every test binary compiled here must carry
# the same flags or the link fails on the sanitizer runtime symbols
import subprocess as _sp
_nm = _sp.run(["nm", os.path.join(BUILD, "libfdk.a")],
              capture_output=True, text=True)
SAN_FLAGS = (["-fsanitize=address,undefined"]
             if "asan_" in _nm.stdout or "ubsan_" in _nm.stdout else [])

# Xlib is used by independent readback and input peers.
ARCHIVE_LIBS = _sp.run(
    ["make", "-s", "print-archive-libs"],
    cwd=os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    capture_output=True, text=True).stdout.split()
os.environ["X11"] = "xcb"


def report(name, ok, detail=""):
    (passed if ok else failed).append(name)
    mark = "PASS" if ok else "FAIL"
    print(f"[{mark}] {name}" + (f" — {detail}" if detail and not ok else ""),
          flush=True)
    if not ok and os.getenv("GITHUB_ACTIONS"):
        msg = f"{name} {detail}"[:1500].replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
        print("::error::" + msg)
    return ok


class PrerequisiteError(Exception):
    pass


def blocked(name, detail=""):
    report(name, False, detail)
    raise PrerequisiteError(name)


@contextmanager
def scenario(name):
    try:
        yield
    except PrerequisiteError as exc:
        report(f"{name} SKIPPED-BECAUSE-OF {exc}", False)
    except Exception:
        report(f"{name} SKIPPED-BECAUSE-OF setup or execution error", False,
               traceback.format_exc())


def run_scenario(args, **kwargs):
    try:
        return subprocess.run(args, **kwargs)
    except (OSError, UnicodeError, subprocess.TimeoutExpired) as exc:
        return subprocess.CompletedProcess(args, 1, "", str(exc))


# ---------------------------------------------------------------- ppm utils

def load_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:2] != b"P6":
        raise ValueError("not a P6 PPM")
    idx = data.index(b"255\n") + 4
    w, h = map(int, data[3:idx].split(b"\n")[0].split())
    px = data[idx:]
    if len(px) != w * h * 3:
        raise ValueError("truncated pixel data")
    return w, h, px


def pix(px, w, x, y):
    off = (y * w + x) * 3
    return (px[off], px[off + 1], px[off + 2])


def blend(dst, src_rgb, a):
    """Mirror of FDK blend_pixel() for an opaque destination."""
    ia = 255 - a
    return tuple((s * a + (d * ia * 255 + 127) // 255 + 127) // 255
                 for s, d in zip(src_rgb, dst))


def check_pixels(name, path, checks):
    """Each check is (label, x, y, want_rgb) or (label, x, y, want_rgb, tol):
    an anti-aliased edge is exact in area, not in a single channel."""
    w, h, px = load_ppm(path)
    for check in checks:
        label, x, y, want = check[:4]
        tol = check[4] if len(check) > 4 else 0
        got = pix(px, w, x, y)
        if any(abs(g - v) > tol for g, v in zip(got, want)):
            return report(name, False,
                          f"{label} at ({x},{y}): want {want}, got {got}")
    return report(name, True)


# ------------------------------------------------------------- unit test

def suite_fuzz_build():
    # Resolve the full dependency graph against a nonexistent build
    # directory, even if a previous fuzz run left object files around.
    with tempfile.TemporaryDirectory(prefix="fdk-fuzz-") as tmp:
        result = subprocess.run(
            ["make", "-n", "BUILD=" + os.path.join(tmp, "build"), "fuzz"],
            cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            text=True, timeout=30)
        seeds = subprocess.run(
            ["make", "BUILD=" + tmp, "fuzz-seeds"], cwd=ROOT,
            capture_output=True, text=True, timeout=30)
        font = os.path.join(tmp, "fuzz-seeds", "fixture.ttf")
        report("fuzz seeds include generated TrueType face",
               seeds.returncode == 0 and os.path.isfile(font)
               and os.path.getsize(font) > 0, seeds.stderr)
    return report("make fuzz resolves from a clean tree",
                  result.returncode == 0, result.stderr)


def suite_canvas():
    src = os.path.join(ROOT, "tests", "canvas_test.c")
    exe = os.path.join(BUILD, "canvas_test")
    # the static lib contains the X11 backend when it was built with one;
    # the text engine's gamma tables need the math library
    libs = ["-lX11"] if os.path.exists("/usr/include/X11/Xlib.h") else []
    libs = libs + ["-lm"]
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-I" + os.path.join(ROOT, "include"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-o", exe],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        return report("canvas unit test (compile)", False, cc.stderr)
    rc = subprocess.run([exe]).returncode
    if not report("canvas unit test", rc == 0, f"exit {rc}"):
        return False
    return True


def suite_foundation():
    src = os.path.join(ROOT, "tests", "foundation_test.c")
    exe = os.path.join(BUILD, "foundation_test")
    libs = ["-lX11"] if os.path.exists("/usr/include/X11/Xlib.h") else []
    libs = libs + ["-lm"]
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-I" + os.path.join(ROOT, "include"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-o", exe],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        return report("foundation unit test (compile)", False, cc.stderr)
    rc = subprocess.run([exe], capture_output=True, text=True)
    return report("foundation unit test (str, arena, vec, map, settings)",
                  rc.returncode == 0, rc.stdout + rc.stderr)


def suite_object():
    """The Phase 1 object system through the headless example:
    typed instances, casts, the interface override, detail signals,
    parent ownership, scoped connections, weak handles and the
    destruction order (object_regression.c covers the rest)."""
    exe = os.path.join(BUILD, "clients", "object_demo")
    if not os.path.exists(exe):
        return report("object system demo (build)", False,
                      "missing " + exe)
    pr = subprocess.run([exe], capture_output=True, text=True, timeout=60)
    out = pr.stdout
    checks = [
        "object system demo",
        "instances: counter=0 (zeroed allocation), loud=100",
        "checked cast of the loud one to Counter: accepted",
        "checked cast of the counter to LoudCounter: refused",
        "interface vtable (most-derived wins)",
        "signal: odd-level detail handler (41)",
        "(with one handler blocked:)",
        "the document now owns 3 items",
        "emit through the scope-connected handler",
        "weak handle before close: alive",
        "finalize: LOUD counter at 110 (the subclass hook runs first)",
        "after close: weak handle dead",
    ]
    bad = [c for c in checks if c not in out]
    # exactly one line per finalize: 3 items + their counter chains
    finals = [ln for ln in out.splitlines() if ln.strip().startswith("finalize:")]
    ok = pr.returncode == 0 and not bad and len(finals) == 5
    return report("P1 object system (types, refs, weak, signals, "
                  "ownership)", ok, "; ".join(bad) + "\n" + out + pr.stderr)


def suite_property():
    """The Phase 1 value/property/binding layer through the headless
    example: defaults, the notify detail syntax, validation clamping,
    grouped notifications, bidirectional and transform bindings
    (property_regression.c covers the rest, including teardown)."""
    exe = os.path.join(BUILD, "clients", "property_demo")
    if not os.path.exists(exe):
        return report("property demo (build)", False, "missing " + exe)
    pr = subprocess.run([exe], capture_output=True, text=True, timeout=60)
    out = pr.stdout
    checks = [
        "values: int 42, as_bool true, as_double 42.0",
        "round trip: equal",
        "properties: level starts at 10 (the default)",
        'title starts as "" (the zero default)',
        "notify: level = 55",
        "notify: level = 100",          # the validator clamped 999
        "notify: level = 25",           # thawed, the final value
        "notify: title = grouped",
        "the initial sync moved 25 to the display",
        "the readout is 31",
        "the far side flows back: level = 12",
        'caption now "level is 12"',
    ]
    bad = [c for c in checks if c not in out]
    ok = pr.returncode == 0 and not bad
    # the equal write stays silent: exactly one "= 56" notify line
    ok &= out.count("notify: level = 56") == 1
    return report("P1 values, properties and bindings", ok,
                  "; ".join(bad) + "\n" + out + pr.stderr)


def suite_drag():
    """The shared CSD drag geometry (src/drag.c): every direction's
    rect from one known press, the minimum clamps and the
    pinned-opposite-corner rule — the arithmetic both manual-drag
    backends (X11 without a WM, Win32) run per pointer position."""
    src = os.path.join(ROOT, "tests", "drag_test.c")
    exe = os.path.join(BUILD, "drag_test")
    libs = ["-lX11"] if os.path.exists("/usr/include/X11/Xlib.h") else []
    libs = libs + ["-lm"]
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-I" + os.path.join(ROOT, "include"),
                         "-I" + os.path.join(ROOT, "src"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-o", exe],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        return report("drag geometry unit test (compile)", False, cc.stderr)
    rc = subprocess.run([exe], capture_output=True, text=True)
    return report("drag geometry unit test (move, 8 edges, clamps, pins)",
                  rc.returncode == 0, rc.stdout + rc.stderr)


def suite_keymap():
    libs = ["-lX11", "-lm"]
    src = os.path.join(ROOT, "tests", "keymap_test.c")
    exe = os.path.join(BUILD, "keymap_test")
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-I" + os.path.join(ROOT, "include"),
                         "-I" + os.path.join(ROOT, "src"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-o", exe],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        return report("keymap unit test (compile)", False, cc.stderr)
    rc = subprocess.run([exe]).returncode
    if not report("keymap unit test (XKB parse, levels, U-keysyms)", rc == 0,
                  f"exit {rc}"):
        return False


def suite_cursor():
    libs = ["-lX11", "-lm"]
    # cursor loader: the generated Xcursor theme (gen_cursor_theme.py)
    src = os.path.join(ROOT, "tests", "cursor_test.c")
    exe = os.path.join(BUILD, "cursor_test")
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-I" + os.path.join(ROOT, "include"),
                         "-I" + os.path.join(ROOT, "src"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-o", exe],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        return report("cursor unit test (compile)", False, cc.stderr)
    import tempfile as _tf
    import subprocess as _sp
    icons = _tf.mkdtemp(prefix="fdk-cursor-test-")
    gen_cur = os.path.join(ROOT, "tests", "gen_cursor_theme.py")
    if _sp.run([sys.executable, gen_cur, icons],
               capture_output=True).returncode != 0:
        return report("cursor unit test (theme generation)", False)
    env_cur = dict(os.environ, XCURSOR_PATH=icons, XCURSOR_THEME="FDKCursor",
                   XCURSOR_SIZE="24")
    rc = _sp.run([exe], env=env_cur, capture_output=True)
    return report("cursor unit test (Xcursor parse, sizes, hotspots, "
                  "inheritance)", rc.returncode == 0,
                  rc.stdout.decode(errors="replace"))


# ------------------------------------------------------------- bidi test

def suite_bidi():
    """tests/bidi_test.c: the full UAX #9 — known vectors (paragraph
    base, embeddings, overrides, isolates, numbers, bracket pairs,
    mirroring, cluster safety) and every line of
    BidiCharacterTest.txt."""
    src = os.path.join(ROOT, "tests", "bidi_test.c")
    exe = os.path.join(BUILD, "bidi_test")
    libs = ["-lX11"] if os.path.exists("/usr/include/X11/Xlib.h") else []
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-I" + os.path.join(ROOT, "include"),
                         "-I" + os.path.join(ROOT, "src"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-ldl",
                         "-lm", "-pthread", "-o", exe],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        return report("bidi unit test (compile)", False, cc.stderr)
    rc = subprocess.run([exe, os.path.join(ROOT, "tests",
                                           "BidiCharacterTest.txt")],
                        capture_output=True, text=True, timeout=300)
    return report("bidi unit test (full UAX #9 + BidiCharacterTest.txt)",
                  rc.returncode == 0 and "bidi_test: OK" in rc.stdout,
                  rc.stdout + rc.stderr)


# ------------------------------------------------------------- glyph test

def suite_glyph():
    """tests/glyph_test.c: the glyph engine on synthetic outlines — the
    LCD render (3x sampling, FreeType's filter, channel order) against
    exact numbers, its blit over opaque and transparent pixels, and the
    diagonal stroke rule that keeps the strokes of a bold V even."""
    src = os.path.join(ROOT, "tests", "glyph_test.c")
    exe = os.path.join(BUILD, "glyph_test")
    libs = ["-lX11"] if os.path.exists("/usr/include/X11/Xlib.h") else []
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-I" + os.path.join(ROOT, "include"),
                         "-I" + os.path.join(ROOT, "src"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-lm",
                         "-o", exe], capture_output=True, text=True)
    if cc.returncode != 0:
        return report("glyph unit test (compile)", False, cc.stderr)
    rc = subprocess.run([exe], capture_output=True, text=True, timeout=120)
    return report("glyph unit test (LCD render, diagonal strokes)",
                  rc.returncode == 0 and "glyph_test: OK" in rc.stdout,
                  rc.stdout + rc.stderr)


def fringe_pixels(px, bg, colours):
    """Pixels no single blend of bg with one of colours explains: the
    signature of an LCD render (channels covered by different amounts).
    A grayscale antialiased pixel is always such a blend."""
    n = 0
    for o in range(0, len(px), 3):
        p = (px[o], px[o + 1], px[o + 2])
        plain = False
        for c in colours:
            # the coverage each channel implies; a channel the colour
            # hardly moves (red of the teal on this background) is 1
            # level per 0.016 and left out of the comparison
            alphas = [(pc - bc) / (cc - bc)
                      for pc, bc, cc in zip(p, bg, c) if abs(cc - bc) > 24]
            if alphas and all(abs(a - alphas[0]) <= 0.05 for a in alphas):
                plain = True
        n += not plain
    return n

# ------------------------------------------------------------- async test

_async_exe = []


def build_async_test():
    """tests/async_test.c: jobs, timers, the wake path of the event loop
    and the tick that returns a wait after callbacks ran — one binary,
    run once per backend."""
    if _async_exe:
        return _async_exe[0]
    src = os.path.join(ROOT, "tests", "async_test.c")
    exe = os.path.join(BUILD, "async_test")
    libs = ["-lX11"] if os.path.exists("/usr/include/X11/Xlib.h") else []
    libs = libs + ["-ldl", "-lm"]
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-pthread", "-I" + os.path.join(ROOT, "include"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-o", exe],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        report("async unit test (compile)", False, cc.stderr)
        _async_exe.append(None)
    else:
        _async_exe.append(exe)
    return _async_exe[0]


def run_async_test(exe, env, name):
    rc = subprocess.run([exe], env=env, capture_output=True, text=True,
                        timeout=120)
    return report(name, rc.returncode == 0 and "async: ok" in rc.stdout,
                  rc.stdout + rc.stderr)


def suite_async_wayland():
    """The wake fd in wl_pump: the mock compositor plays the handshake
    for the test's (never presented) window. Its scenario checks are
    hello_window-specific, so the Server is driven directly here."""
    exe = build_async_test()
    if not exe:
        return report("wayland async SKIPPED-BECAUSE-OF async compile", False)
    sys.path.insert(0, os.path.join(ROOT, "tests"))
    import mock_compositor
    import socket
    runtime = tempfile.mkdtemp(prefix="fdk-async-wl-")
    name = "fdk-async"
    sock_path = os.path.join(runtime, name)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(sock_path)
    srv.listen(1)
    srv.settimeout(30.0)
    env = dict(os.environ, XDG_RUNTIME_DIR=runtime, WAYLAND_DISPLAY=name)
    env.pop("DISPLAY", None)
    proc = subprocess.Popen([exe], env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    try:
        conn, _ = srv.accept()
        server = mock_compositor.Server(lambda msg: None, "hello")
        server.start(conn)
        server.run()  # until the client exits and the socket closes
        conn.close()
    except Exception as e:  # the client never connected or broke the rules
        proc.kill()
        srv.close()
        os.unlink(sock_path)
        out, _ = proc.communicate()
        return report("wayland async (wake fd in wl_pump, tick on idle callbacks)", False,
                      repr(e) + out[-400:])
    srv.close()
    os.unlink(sock_path)
    out, _ = proc.communicate(timeout=30)
    return report("wayland async (wake fd in wl_pump, tick on idle callbacks)",
                  proc.returncode == 0 and "async: ok" in out
                  and "backend wayland" in out, out)


# --------------------------------------------------------------- X11 suite

def check_xvfb_lifetime(display):
    # A reset after the last disconnect drops atoms, and can reject
    # a new connection during the reset. Two clients must see one server
    # generation even with no other X clients keeping it alive.
    x = ctypes.CDLL("libX11.so.6")
    x.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x.XOpenDisplay.restype = ctypes.c_void_p
    x.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
    x.XInternAtom.restype = ctypes.c_ulong
    x.XCloseDisplay.argtypes = [ctypes.c_void_p]
    for existing in (0, 1):
        conn = x.XOpenDisplay(display.encode())
        if not conn:
            return False
        atom = x.XInternAtom(conn, b"_FDK_TEST_DISPLAY_LIFETIME", existing)
        x.XCloseDisplay(conn)
        if not atom:
            return False
    return True


def suite_x11():

    tmp = tempfile.mkdtemp(prefix="fdk-selftest-")
    try:
        xvfb, display = start_xvfb()
    except (OSError, ValueError, TimeoutError) as exc:
        blocked("Xvfb startup", str(exc))
    env = dict(os.environ, DISPLAY=display)
    # the pixel scenarios assert example layouts in content
    # coordinates: the chrome is tested by suite_x11_csd
    env["FDK_CSD"] = "0"
    env.pop("WAYLAND_DISPLAY", None)

    try:
        with scenario("X11 resize readback"):
            for mode in ("cpu", "gpu"):
                resize = subprocess.run([os.path.join(BUILD, "clients", "x11_resize_probe")],
                                     env=dict(env, FDK_RENDER=mode, FDK_SCALE="1"),
                                     timeout=20, capture_output=True, text=True)
                report(f"x11 single-frame resize readback ({mode} requested)",
                       resize.returncode == 0, resize.stdout + resize.stderr)
        with scenario("desktop integration"):
            dtest=subprocess.run([os.path.join(BUILD,"clients","desktop_probe")],
                                  env=dict(env,XDG_CONFIG_HOME=tmp),timeout=15,
                                  capture_output=True,text=True)
            report("X11 popup, state, session and asynchronous INCR",
                   dtest.returncode==0 and "desktop integration: PASS" in dtest.stdout,
                   dtest.stdout+dtest.stderr)
        with scenario("Xvfb lifetime"):
            report("Xvfb survives a last-client disconnect", check_xvfb_lifetime(display))
        hello = os.path.join(BUILD, "examples", "hello_window")
        prim = os.path.join(BUILD, "examples", "draw_primitives")
        anim = os.path.join(BUILD, "examples", "anim_bounce")
        events = os.path.join(BUILD, "clients", "events_probe")

        with scenario('hello_window'):
            # --- hello_window: the 14-point layout check
            dump = os.path.join(tmp, "hello.ppm")
            rc = subprocess.run([hello, "--backend", "x11", "--frames", "5",
                                 "--dump", dump], env=env).returncode
            report("x11 hello_window runs", rc == 0)
            BG, RED, BLUE, GREEN, OUT = (20, 20, 30), (224, 83, 63), (79, 157, 234), (63, 208, 104), (138, 138, 154)
            bar_w = (640 - 80) // 16
            checks = [
                ("bg", 5, 5, BG), ("bg2", 638, 478, BG),
                ("red", 100, 100, RED), ("red-edge", 45, 100, RED),
                ("bg-of-red", 39, 100, BG),
                ("blue", 260, 100, BLUE),
                ("green", 320, 300, GREEN), ("green-out", 410, 300, BG),
                ("outline", 320, 12, OUT), ("outline2", 12, 240, OUT),
                ("bg3", 7, 7, BG),
            ] + [(f"bar{i}", 40 + i * bar_w + bar_w // 2, 430,
                  blend(BG, (0x7A, 0x5A, 0xE0), min(16 * (i + 1), 255)))
                 for i in (0, 8, 15)]
            check_pixels("x11 hello_window pixels", dump, checks)

        with scenario('EGL presentation'):
            # --- Phase 6: the same 14 points through the GL present path
            genv = dict(env, FDK_GPU="1", FDK_RENDER="gpu")
            dump = os.path.join(tmp, "gpu_hello.ppm")
            gr = subprocess.run([hello, "--backend", "x11", "--frames",
                                 "5", "--dump", dump], env=genv,
                                capture_output=True, text=True)
            # Probe the client independently. With libGL installed,
            # silently falling back is still a failure.
            try:
                ctypes.CDLL("libGL.so.1")
                ctypes.CDLL("libEGL.so.1")
                expected = "gpu: active"
                path = "EGL"
            except OSError:
                expected = "gpu: unavailable — CPU present path"
                path = "CPU fallback without libGL or libEGL"
            report(f"x11 gpu_hello: {path} present path active",
                   gr.returncode == 0 and expected in gr.stdout,
                          gr.stdout + gr.stderr)
            check_pixels("x11 gpu_hello pixels (GL window)", dump,
                                checks)
            gpu_anim = os.path.join(BUILD, "clients", "perf_anim")
            ar = subprocess.run([gpu_anim, "--backend", "x11", "--frames",
                                 "60"], env=genv, capture_output=True,
                                text=True)
            ok_anim = (ar.returncode == 0 and expected in ar.stdout
                       and "perf: anim frames=60" in ar.stdout)
            report(f"x11 gpu_anim: 60 animated frames through {path}",
                          ok_anim, ar.stdout + ar.stderr)
            # --- the retained scene graph: the same scene through GL and
            # through the canvas, compared with documented tolerances;
            # the window's own pixels (X11) against the frame; partial
            # frames, the CPU fallback and back, a second window, a
            # decorated window, and the lifecycles. With the libraries
            # present the GL path must be taken; without them the probe
            # says it skipped it.
            scene = os.path.join(BUILD, "clients", "scene_gpu_probe")
            sr = subprocess.run([scene, "--backend", "x11"], env=genv,
                                capture_output=True, text=True, timeout=120)
            gl_here = path == "EGL"
            scene_ok = (sr.returncode == 0 and "RESULT: FAIL" not in sr.stdout
                        and sr.stdout.count("RESULT: PASS") >= 40
                        and (("RESULT: PASS: the frame went through the GPU" in sr.stdout)
                             == gl_here)
                        and ("RESULT: SKIPPED: no GL context here" in sr.stdout) != gl_here)
            report(f"x11 scene graph: GL against the canvas ({path}), fallback, lifecycle",
                   scene_ok, sr.stdout[-3000:] + sr.stderr[-2000:])
            # --- the atlas of small path rasters: a frame drawn with the
            # rasters in one texture and its quads batched per page must
            # be the frame drawn without it (FDK_SCENE_ATLAS=0), byte for
            # byte; the statistics tell the two apart
            if gl_here:
                import tempfile as _tf
                adir = _tf.mkdtemp(prefix="fdk-atlas-")
                dumps = [os.path.join(adir, n) for n in ("atlas.ppm", "noatlas.ppm")]
                outs = []
                for i, extra in enumerate(({}, {"FDK_SCENE_ATLAS": "0"})):
                    env_a = dict(genv, **extra)
                    r = subprocess.run([scene, "--backend", "x11", "--dump", dumps[i]], env=env_a,
                                       capture_output=True, text=True, timeout=120)
                    outs.append(r)
                same = (all(r.returncode == 0 and "RESULT: FAIL" not in r.stdout for r in outs)
                        and all(os.path.exists(d) for d in dumps)
                        and open(dumps[0], "rb").read() == open(dumps[1], "rb").read()
                        and "atlas uploads 0 " in outs[1].stdout
                        and "atlas uploads 0 " not in outs[0].stdout)
                report("x11 scene atlas: small path rasters in one texture, the frame "
                       "identical without it, the statistics name the uploads",
                       same, outs[0].stdout[-1500:] + outs[1].stdout[-1500:])
            # --- GL areas: OpenGL inside a widget window on the CPU and
            # the GL present path, composited at the widget's rectangle,
            # with animation, idle frames, a size change, transparency,
            # error reporting and the lifecycles; the X server's own
            # pixels checked on the GL window. The area needs a GL
            # context: with the libraries present it must come up;
            # without them the probe says it skipped.
            area = os.path.join(BUILD, "clients", "gl_area_probe")
            ar = subprocess.run([area, "--backend", "x11"], env=genv,
                                capture_output=True, text=True, timeout=120)
            area_ok = (ar.returncode == 0 and "RESULT: FAIL" not in ar.stdout
                       and ar.stdout.count("RESULT: PASS") >= 38
                       and ("RESULT: SKIPPED: no GL context for an area here" in ar.stdout) != gl_here)
            report(f"x11 GL area: OpenGL inside a widget window ({path}), both present paths, lifecycle",
                   area_ok, ar.stdout[-3000:] + ar.stderr[-2000:])
            bench = os.path.join(BUILD, "clients", "perf_scene")
            for mode in ("cpu", "gpu"):
                benv = dict(env, FDK_RENDER=mode)
                br = subprocess.run([bench, "--backend", "x11", "--frames", "120"],
                                    env=benv, capture_output=True, text=True, timeout=300)
                lines = [l for l in br.stdout.splitlines() if l.startswith("perf: scene")]
                ok = br.returncode == 0 and len(lines) == 2 and all(
                    f"path={mode}" in l for l in lines)
                if ok and mode == "gpu" and gl_here:
                    ok = "renderer=llvmpipe" in lines[0] or "renderer=softpipe" in lines[0]
                report(f"x11 scene benchmark ({mode} requested, software rendering)",
                       ok, br.stdout + br.stderr)

        with scenario('images'):
            # --- images: FDK's own decoders (PNG every colour type and
            # depth + Adam7 interlace + dynamic-Huffman streams, BMP, TGA,
            # PPM/PGM; the inflate is FDK's own). The deterministic set is
            # generated by tests/gen_test_images.py and decoded through
            # image_probe.
            imgdir = os.path.join(tmp, "imgs")
            os.makedirs(imgdir, exist_ok=True)
            gen = subprocess.run(
                [sys.executable, os.path.join(ROOT, "tests",
                                             "gen_test_images.py"), imgdir],
                capture_output=True, text=True)
            if gen.returncode != 0:
                blocked("images: generate the test set",
                              gen.stderr)
            probe = os.path.join(BUILD, "clients", "image_probe")
            files = ["g8", "g1", "g16", "rgb8", "rgb16", "pal8", "pal4",
                     "paltrns", "ga8", "rgba8", "rgba16", "gtrns", "adam7",
                     "dyn"]
            pr = subprocess.run([probe] + [os.path.join(imgdir, f + ".png")
                                           for f in files],
                                env=env, capture_output=True, text=True)
            got = {}
            for line in pr.stdout.splitlines():
                parts = line.split(" ")
                if parts and parts[0] == "load" and len(parts) > 3:
                    name = parts[1].split("/")[-1].rstrip(":")
                    got[name] = " ".join(parts[2:])
            want = {
                "g8.png": "ok 4x2 p00=ff0a0a0a p01=ff141414 plast=ff505050 "
                          "hash=2846ec5811b38673",
                "g1.png": "ok 8x2 p00=ffffffff p01=ff000000 plast=ffffffff "
                          "hash=b671a2c38d87b603",
                "g16.png": "ok 2x1 p00=ff121212 p01=ff565656 plast=ff565656 "
                           "hash=378b2cd0449835d7",
                "rgb8.png": "ok 2x1 p00=ffff0000 p01=ff00ff00 plast=ff00ff00 "
                            "hash=963ee5f973f70eb1",
                "rgb16.png": "ok 2x1 p00=ffff0000 p01=ff00ff00 plast=ff00ff00 "
                             "hash=963ee5f973f70eb1",
                "pal8.png": "ok 3x1 p00=ffff0000 p01=ff00ff00 plast=ff0000ff "
                            "hash=bb9f19d84797bb1f",
                "pal4.png": "ok 4x1 p00=ffff0000 p01=ff00ff00 plast=ffffff00 "
                            "hash=3684f250643fff3c",
                "paltrns.png": "ok 2x1 p00=800a141e p01=ff28323c "
                               "plast=ff28323c hash=32b515c39f445508",
                "ga8.png": "ok 2x1 p00=ff646464 p01=80c8c8c8 plast=80c8c8c8 "
                           "hash=a4bce97adbdc83a6",
                "rgba8.png": "ok 2x1 p00=ff010203 p01=00040506 plast=00040506 "
                             "hash=322717a5d12a4e7b",
                "rgba16.png": "ok 2x1 p00=ff000000 p01=00000000 plast=00000000 "
                              "hash=21f163ff37a012ba",
                "gtrns.png": "ok 2x1 p00=00070707 p01=ff090909 plast=ff090909 "
                             "hash=42599e46ea0ac410",
                "adam7.png": "ok 4x4 p00=ff000000 p01=ff0a0001 plast=ff1e1e06 "
                             "hash=9ebb9d0f37bc1193",
                "dyn.png": "ok 100x55 p00=ffa5a5a5 p01=ff4d4d4d plast=ff414141 "
                           "hash=ccc2a1af637822a7",
            }
            bad = []
            for name, w in want.items():
                if got.get(name) != w:
                    bad.append(f"{name}: got {got.get(name)!r} want {w!r}")
            report("image: PNG decode (all colour types/depths, "
                          "interlace, dynamic blocks)", not bad, "; ".join(bad))

            # the corrupt fixtures: every one must be REJECTED cleanly
            # (fdk_image_load fails with an error, no crash, no hang — the
            # probe exits non-zero because every load failed, which is the
            # expected outcome here)
            pr = subprocess.run([probe] + [
                    os.path.join(imgdir, f + ".png")
                    for f in ("bad_sig", "trunc_idat", "bad_crc", "no_end",
                              "crit_unknown")],
                                env=env, capture_output=True, text=True)
            rejected = sum(1 for line in pr.stdout.splitlines()
                           if line.startswith("load") and ": FAIL " in line)
            report("image: corrupt PNGs rejected cleanly "
                          "(bad sig, truncated IDAT, wrong CRC, missing IEND, "
                          "unknown critical chunk)",
                          rejected == 5 and pr.returncode == 1 and not pr.stderr, pr.stdout + pr.stderr)

            # BMP / PPM / TGA through the same probe (whole-image hashes:
            # every pixel exact)
            pr = subprocess.run([probe, os.path.join(imgdir, "t.bmp"),
                                 os.path.join(imgdir, "t.ppm"),
                                 os.path.join(imgdir, "t.tga")],
                                env=env, capture_output=True, text=True)
            ok = ("ok 2x1 p00=ffff0000 p01=ff00ff00 plast=ff00ff00 "
                  "hash=963ee5f973f70eb1" in pr.stdout
                  and pr.stdout.count("ok 2x1") == 3)
            report("image: BMP/PPM/TGA decode", ok,
                          pr.stdout + pr.stderr)

            # the BMP stride regressions, pixel-exact through the same
            # whole-image hash: 1-bpp 33x2 (top black, bottom white) and
            # 4-bpp 9x2 (16-colour palette, different content per row).
            # The old (w*bpp/8 + 3) & ~3 stride computed 4 where both need
            # 5 and every row decoded from the wrong bytes.
            for name, want_line in (
                ("s1.bmp", "ok 33x2 p00=ff000000 p01=ff000000 "
                           "plast=ffffffff hash=9b65f9a60548d696"),
                ("s4.bmp", "ok 9x2 p00=ff00ff00 p01=ff01ef10 "
                           "plast=ff078f70 hash=e1a2e6bafafbc070")):
                pr = subprocess.run([probe, os.path.join(imgdir, name)],
                                    env=env, capture_output=True, text=True)
                line = pr.stdout.split(":", 1)[1].strip() if ":" in pr.stdout \
                    else pr.stdout.strip()
                report(f"image: BMP stride pixel-exact ({name})",
                              line == want_line,
                              f"got {line!r} want {want_line!r}")

            # JPEG: the hand-written flat-block files (DC only, every
            # pixel known) through the same probe — baseline, a progressive
            # DC scan (same pixels, same hash), restart markers and 4:2:0
            # with a chroma step. Whole-image hashes: every pixel exact.
            for name, want_line in (
                ("j_gray.jpg", "ok 16x16 p00=ff282828 p01=ff282828 "
                              "plast=ffdcdcdc hash=0a108bb53608a983"),
                ("j_gray_prog.jpg", "ok 16x16 p00=ff282828 p01=ff282828 "
                                   "plast=ffdcdcdc hash=0a108bb53608a983"),
                ("j_rst.jpg", "ok 24x8 p00=ff0a0a0a p01=ff0a0a0a "
                              "plast=fffafafa hash=da5a2027ab87a183"),
                ("j_420.jpg", "ok 32x16 p00=ff323232 p01=ff323232 "
                              "plast=ff323232 hash=f567f79959305783"),
                ("j_420_chroma.jpg", "ok 32x16 p00=ff646464 p01=ff646464 "
                                    "plast=ff646e32 hash=cd8f096dc56de203")):
                pr = subprocess.run([probe, os.path.join(imgdir, name)],
                                    env=env, capture_output=True, text=True)
                line = pr.stdout.split(":", 1)[1].strip() if ":" in pr.stdout \
                    else pr.stdout.strip()
                report(f"image: JPEG decode pixel-exact ({name})",
                              line == want_line, f"got {line!r} want {want_line!r}")

            # a JPEG scan before any frame is rejected with the decoder's
            # own reason; a file cut inside the entropy-coded segment
            # decodes the blocks that are complete (the rest stay grey)
            pr = subprocess.run([probe, os.path.join(imgdir, "j_noframe.jpg"),
                                 os.path.join(imgdir, "j_trunc.jpg")],
                                env=env, capture_output=True, text=True)
            ok = ("j_noframe.jpg: FAIL image: " in pr.stdout
                  and "jpeg: scan before frame" in pr.stdout
                  and "j_trunc.jpg: ok 16x16 p00=ff282828 p01=ff282828 "
                      "plast=ff5a5a5a hash=01e55f23f8ae8683" in pr.stdout)
            report("image: JPEG without a frame rejected, truncated scan "
                          "decodes the complete blocks", ok, pr.stdout + pr.stderr)

            # GIF: fdk_image_load shows the first frame (whole-image hash);
            # the two-frame animation and its copy cut inside the second
            # frame's data start from the same picture, and a GIF without
            # an image is rejected with the decoder's reason
            for name in ("g_still.gif", "g_two.gif", "g_trunc.gif"):
                pr = subprocess.run([probe, os.path.join(imgdir, name)],
                                    env=env, capture_output=True, text=True)
                line = pr.stdout.split(":", 1)[1].strip() if ":" in pr.stdout \
                    else pr.stdout.strip()
                report(f"image: GIF first frame pixel-exact ({name})",
                              line == "ok 4x2 p00=ffff0000 p01=ff00ff00 plast=ffff0000 "
                                      "hash=346391d6819c69d3",
                              f"got {line!r}")
            pr = subprocess.run([probe, os.path.join(imgdir, "g_noimage.gif")],
                                env=env, capture_output=True, text=True)
            report("image: GIF without an image rejected cleanly",
                          "g_noimage.gif: FAIL image: " in pr.stdout and
                          "gif: no image" in pr.stdout, pr.stdout + pr.stderr)

            # WebP (lossless): the hand-written VP8L streams decode to their
            # exact pixels (whole-image hash); a cut chunk and a RIFF file
            # without an image chunk are refused with the decoder's reason
            for name, want_line in (
                ("w_1x1.webp", "ok 1x1 p00=78123456 p01=00000000 plast=78123456 "
                              "hash=c29f194bc1ecef23"),
                ("w_2x1.webp", "ok 2x1 p00=78123456 p01=78129956 plast=78129956 "
                              "hash=6e26957766c83038")):
                pr = subprocess.run([probe, os.path.join(imgdir, name)],
                                    env=env, capture_output=True, text=True)
                line = pr.stdout.split(":", 1)[1].strip() if ":" in pr.stdout \
                    else pr.stdout.strip()
                report(f"image: WebP lossless pixel-exact ({name})",
                              line == want_line, f"got {line!r}")
            pr = subprocess.run([probe, os.path.join(imgdir, "w_trunc.webp"),
                                 os.path.join(imgdir, "w_nochunk.webp")],
                                env=env, capture_output=True, text=True)
            rejected = sum(1 for line in pr.stdout.splitlines()
                           if line.startswith("load") and ": FAIL image: " in line
                           and "webp: " in line)
            report("image: WebP with a cut chunk or no image chunk rejected cleanly",
                          rejected == 2, pr.stdout + pr.stderr)

            # WebP (lossy): the VP8 key frames decode to libwebp's pixels
            # (first, second and last pixel and the whole-image hash were
            # read off Pillow's decode of the same files); a cut inside the
            # token partition and a first partition reaching past the chunk
            # are refused with the decoder's reason
            for name, want_line in (
                ("v_gradient.webp", "ok 16x16 p00=ff040000 p01=ff0e0007 plast=ffffffff "
                                    "hash=c22eea868aec0b29"),
                ("v_odd.webp", "ok 17x13 p00=fffaff00 p01=fffaff00 plast=ff0807c5 "
                               "hash=b50bd2bcae739a7c"),
                ("v_dot.webp", "ok 1x1 p00=ffcf6f8b p01=00000000 plast=ffcf6f8b "
                               "hash=8a0024a0ec3e66c3")):
                pr = subprocess.run([probe, os.path.join(imgdir, name)],
                                    env=env, capture_output=True, text=True)
                line = pr.stdout.split(":", 1)[1].strip() if ":" in pr.stdout \
                    else pr.stdout.strip()
                report(f"image: WebP lossy pixel-exact ({name})",
                          line == want_line, f"got {line!r}")
            pr = subprocess.run([probe, os.path.join(imgdir, "v_trunc.webp"),
                                 os.path.join(imgdir, "v_badpart.webp")],
                                env=env, capture_output=True, text=True)
            rejected = sum(1 for line in pr.stdout.splitlines()
                           if line.startswith("load") and ": FAIL image: " in line
                           and "webp: " in line)
            report("image: WebP lossy with a cut token partition or a bad partition "
                          "length rejected cleanly", rejected == 2, pr.stdout + pr.stderr)

            # WebP alpha chunk and animation: the loader shows the first frame
            # of the animation (whole-image hash); the animated loader gives
            # the frame count, the loop count, the delays and the hash of
            # every composited frame; a frame reaching outside the canvas is
            # refused with the decoder's reason
            pr = subprocess.run([probe, os.path.join(imgdir, "a_alpha.webp"),
                                 os.path.join(imgdir, "a_anim.webp")],
                                env=env, capture_output=True, text=True)
            want = ["ok 6x5 p00=00170014 p01=33350026 plast=00eefff3 hash=74c634448f598af1",
                    "ok 12x10 p00=00000000 p01=00000000 plast=00000000 hash=219e9828e766a4a6"]
            got = [line.split(":", 1)[1].strip() for line in pr.stdout.splitlines()
                   if line.startswith("load")]
            report("image: WebP alpha chunk and animated file first frame pixel-exact",
                          got == want, f"got {got!r}")
            pr = subprocess.run([probe, "--anim", os.path.join(imgdir, "a_anim.webp"),
                                 "--anim", os.path.join(imgdir, "a_outside.webp")],
                                env=env, capture_output=True, text=True)
            lines = pr.stdout.splitlines()
            report("image: WebP animation frames, delays and loop pixel-exact",
                  lines and lines[0].split(":", 1)[1].strip() == "7 frames 12x10 loop 2 "
                  "delays 100 40 70 0 30 60 5 hashes 219e9828e766a4a6 48f9565c303a01b7 "
                  "3d7e5c2b38142340 d1870b2b4c275bcd c8e449aee6c5f1e6 04403ea3595273b7 "
                  "9e674eb765c5e973", pr.stdout + pr.stderr)
            report("image: WebP animation frame outside the canvas rejected cleanly",
                  len(lines) == 2 and lines[1].endswith("FAIL webp: frame outside the canvas"),
                  pr.stdout + pr.stderr)

            # TIFF: the LZW strips of a libtiff file decode pixel-exact
            # (whole-image hash); a strip offset outside the file is refused
            # with the decoder's reason
            pr = subprocess.run([probe, os.path.join(imgdir, "t_lzw.tif"),
                                 os.path.join(imgdir, "t_bad.tif")],
                                env=env, capture_output=True, text=True)
            got = [line.split(":", 1)[1].strip() for line in pr.stdout.splitlines()
                   if line.startswith("load")]
            report("image: TIFF LZW pixel-exact and bad strip offset rejected cleanly",
                  got == ["ok 13x7 p00=ff000000 p01=ff070005 plast=ff544e5a hash=4ca1bd02a59c2414",
                          "FAIL image: " + os.path.join(imgdir, "t_bad.tif") + ": tiff: strip outside the file"],
                  f"got {got!r}")

            # ICO: PNG entries of two Pillow-written icons decode
            # pixel-exact (whole-image hash); an entry pointing outside the
            # file is refused by the loader
            pr = subprocess.run([probe, os.path.join(imgdir, 'i_png_a.ico'),
                                 os.path.join(imgdir, 'i_png_b.ico'),
                                 os.path.join(imgdir, "i_bad.ico")],
                                env=env, capture_output=True, text=True)
            got = [line.split(":", 1)[1].strip() for line in pr.stdout.splitlines()
                   if line.startswith("load")]
            report("image: ICO PNG entries pixel-exact, bad entry rejected cleanly",
                  got == ["ok 16x16 p00=067f7f55 p01=1673737f plast=f6907a87 hash=afd5f3eb7ff122dd",
                          "ok 16x16 p00=6b2187ea p01=dedea6c8 plast=a6e1fd19 hash=9e6dec10461984fe",
                          "FAIL image: " + os.path.join(imgdir, "i_bad.ico") +
                          " is not a supported/valid image (PNG, JPEG, GIF, WebP, TIFF, ICO, BMP, TGA, PPM, PGM)"],
                  f"got {got!r}")

            # hostile headers must be REJECTED cleanly: a shift into the
            # sign bit (off high byte >= 0x80 — UBSan trapped on it), the
            # INT32_MIN height (-h_raw overflowed), and a 30-byte TGA
            # claiming 32768x32768 RLE (a 4 GB malloc before validation)
            pr = subprocess.run([probe, os.path.join(imgdir, "ev_off.bmp"),
                                 os.path.join(imgdir, "ev_hmin.bmp"),
                                 os.path.join(imgdir, "ev_tga_rle.tga")],
                                env=env, capture_output=True, text=True)
            rejected = sum(1 for line in pr.stdout.splitlines()
                           if line.startswith("load") and ": FAIL " in line)
            report("image: hostile headers rejected cleanly "
                          "(sign-bit shift, INT32_MIN height, 4GB RLE claim)",
                          rejected == 3, pr.stdout + pr.stderr)

            # the image viewer: the 400x300 PNG drawn scaled into the window
            viewer = os.path.join(BUILD, "examples", "image_viewer")
            vd = os.path.join(tmp, "viewer.ppm")
            vr = subprocess.run([viewer, "--backend", "x11", "--frames", "3",
                                 "--dump", vd,
                                 os.path.join(imgdir, "big.png")],
                                env=env, capture_output=True, text=True,
                                timeout=30)
            checks = [("viewer left half red", 100, 300, (255, 0, 0)),
                      ("viewer right half green", 600, 300, (0, 255, 0))]
            check_pixels("image viewer pixels (scaled draw)", vd,
                                checks)
            # an animated WebP plays in the widget: the viewer reports the
            # frames and the loop count of the file
            vr = subprocess.run([viewer, "--backend", "x11", "--frames", "3",
                                 "--dump", vd, os.path.join(imgdir, "a_anim.webp")],
                                env=env, capture_output=True, text=True,
                                timeout=30)
            report("image viewer plays an animated WebP",
                  vr.returncode == 0 and "animation: 7 frames, loop 2" in vr.stdout,
                  vr.stdout + vr.stderr)

            # the icon theme lookup on a theme built here: a bitmap keeps
            # its size whatever the requested one, an SVG renders at the
            # requested size, a missing icon falls back to hicolor and an
            # unknown name is missing
            icons = os.path.join(tmp, "icons")
            for d in ("TestTheme/48x48/apps", "TestTheme/48x48/mimetypes", "hicolor/48x48/apps"):
                os.makedirs(os.path.join(icons, d), exist_ok=True)
            with open(os.path.join(icons, "TestTheme", "index.theme"), "w") as f:
                f.write("[Icon Theme]\nDirectories=48x48/apps,48x48/mimetypes\n"
                        "[48x48/apps]\nSize=48\nType=Fixed\n"
                        "[48x48/mimetypes]\nSize=48\nType=Fixed\n")
            with open(os.path.join(icons, "hicolor", "index.theme"), "w") as f:
                f.write("[Icon Theme]\nDirectories=48x48/apps\n[48x48/apps]\nSize=48\n")
            shutil.copy(os.path.join(imgdir, "big.png"),
                        os.path.join(icons, "TestTheme", "48x48", "apps", "folder.png"))
            with open(os.path.join(icons, "TestTheme", "48x48", "mimetypes", "text-x-generic.svg"),
                      "w") as f:
                f.write("<svg viewBox='0 0 8 8'><rect width='8' height='8' fill='currentColor'/></svg>")
            # only installed with the -symbolic suffix, with a fill of its own
            with open(os.path.join(icons, "TestTheme", "48x48", "mimetypes", "mail-message-new-symbolic.svg"),
                      "w") as f:
                f.write("<svg viewBox='0 0 8 8'><rect width='8' height='8' fill='#00ff00'/></svg>")
            shutil.copy(os.path.join(imgdir, "big.png"),
                        os.path.join(icons, "hicolor", "48x48", "apps", "document.png"))
            ienv = dict(env)
            ienv["HOME"] = os.path.join(tmp, "home")
            ienv["XDG_DATA_DIRS"] = tmp
            ienv["XDG_DATA_HOME"] = os.path.join(tmp, "home", "local")
            os.makedirs(ienv["HOME"], exist_ok=True)
            browser = os.path.join(BUILD, "examples", "icon_browser")
            ir = subprocess.run([browser, "--list", "--theme", "TestTheme"],
                                env=ienv, capture_output=True, text=True, timeout=30)
            lines = ir.stdout.splitlines()
            want = [
                "folder 16 %s 400x300" % os.path.join(icons, "TestTheme", "48x48", "apps", "folder.png"),
                "folder 64 %s 400x300" % os.path.join(icons, "TestTheme", "48x48", "apps", "folder.png"),
                # the 32-pixel line also carries the symbolic load of the name
                "text-x-generic 32 %s 32x32   symbolic 32x32" % os.path.join(
                    icons, "TestTheme", "48x48", "mimetypes", "text-x-generic.svg"),
                "text-x-generic 64 %s 64x64" % os.path.join(icons, "TestTheme", "48x48", "mimetypes", "text-x-generic.svg"),
                "document 48 %s 400x300" % os.path.join(icons, "hicolor", "48x48", "apps", "document.png"),
                "help-about 48 - -",
                # the -symbolic name is tried for a symbolic load
                "mail-message-new 32 - -   symbolic 32x32",
            ]
            report("icon theme: nearest directory, SVG at the size, hicolor fallback, missing name",
                  ir.returncode == 0 and all(w in lines for w in want) and
                  "theme TestTheme: 12 found, 12 loaded" in ir.stdout,
                  ir.stdout + ir.stderr)
            # FDK_ICON_THEME names the theme for fdk_icon_lookup
            ienv["FDK_ICON_THEME"] = "TestTheme"
            ir = subprocess.run([browser, "--list"],
                                env=ienv, capture_output=True, text=True, timeout=30)
            report("icon theme: FDK_ICON_THEME selects the theme",
                  ir.returncode == 0 and ("folder 16 %s 400x300" % os.path.join(
                      icons, "TestTheme", "48x48", "apps", "folder.png")) in ir.stdout.splitlines(),
                  ir.stdout + ir.stderr)
            # SVG animation: the example's pictures have the frame counts
            # and loop counts of their documents, and the window shows them
            svg_anim = os.path.join(BUILD, "examples", "svg_animation")
            sd = os.path.join(tmp, "svg_animation.ppm")
            sr = subprocess.run([svg_anim, "--backend", "x11", "--frames", "3", "--dump", sd],
                                env=env, capture_output=True, text=True, timeout=30)
            lines = sr.stdout.splitlines()
            report("SVG animation: spinner loops with 30 frames, progress runs once with 60",
                  sr.returncode == 0 and "spinner: 30 frames, loop 0, duration 0 s" in lines
                  and "progress: 60 frames, loop 1, duration 2 s" in lines and "pulse: loops 1" in lines,
                  sr.stdout + sr.stderr)
            # the three pictures differ from the window background around
            # them (the layout depends on the scale, so count the whole
            # client area below the title bar)
            sw, sh, spx = load_ppm(sd)
            bg = pix(spx, sw, sw // 2, sh - 8)  # below the pictures
            ink = sum(1 for y in range(40, sh) for x in range(sw) if pix(spx, sw, x, y) != bg)
            report("SVG animation pixels (spinner, progress and pulse drawn)",
                  ink > 400, f"{ink} pixels differ from the background")
            # asynchronous loading: the example decodes on a worker thread
            # and reports through the event loop; a missing file is an
            # error, not a crash
            async_image = os.path.join(BUILD, "examples", "async_image")
            big = os.path.join(imgdir, "big.png")
            ar = subprocess.run([async_image, "--backend", "x11", "--frames", "400",
                                 big, os.path.join(imgdir, "missing.png")],
                                env=env, capture_output=True, text=True, timeout=30)
            report("async image: decoded on a worker thread and delivered by the event loop",
                  ar.returncode == 0 and "loaded big.png 400x300" in ar.stdout.splitlines()
                  and any(l.startswith("failed missing.png: image: cannot read") for l in ar.stdout.splitlines()),
                  ar.stdout + ar.stderr)
            # embedded resources: the example's table was written by fdkres
            # at build time; the memory loaders decode its picture and font
            embedded = os.path.join(BUILD, "examples", "embedded")
            er = subprocess.run([embedded, "--backend", "x11", "--frames", "3"],
                                env=env, capture_output=True, text=True, timeout=30)
            report("embedded resources: a picture and a font compiled in decode from memory",
                  er.returncode == 0 and "embedded logo.png 8x8 pixel=ff5aa0ff" in er.stdout.splitlines()
                  and "embedded font.ttf family=FDK Test style=Regular ascent=19" in er.stdout.splitlines(),
                  er.stdout + er.stderr)
            # the tool itself: a table written for two files holds their bytes
            res_c, res_h = os.path.join(tmp, "res.c"), os.path.join(tmp, "res.h")
            tool = os.path.join(BUILD, "fdkres")
            tr = subprocess.run([tool, res_c, res_h, "a.bin=" + os.path.join(imgdir, "big.png"),
                                 "b.bin=" + os.path.join(imgdir, "i_png_a.ico")],
                                capture_output=True, text=True, timeout=30)
            text = open(res_c).read() if tr.returncode == 0 else ""
            report("fdkres writes a table with every file's bytes",
                  tr.returncode == 0 and '{ "a.bin", fdk_res_0, sizeof fdk_res_0 }' in text
                  and '{ "b.bin", fdk_res_1, sizeof fdk_res_1 }' in text
                  and "const size_t fdk_resource_count = 2;" in text
                  and "extern const fdk_resource fdk_resources[];" in open(res_h).read(),
                  tr.stdout + tr.stderr + text[:200])
            # a name with a quote, a backslash, control and non-ASCII
            # bytes is escaped in the C string and found again as given
            odd = os.fsdecode(b'q"uote\\back\x01\x7f\xc3\xa9')
            tr = subprocess.run([tool, res_c, res_h, odd + "=" + big],
                                capture_output=True, text=True, timeout=30)
            probe_src = os.path.join(tmp, "res_probe.c")
            with open(probe_src, "w") as f:
                f.write('#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n'
                        '#include "res.h"\n'
                        'int main(int argc, char **argv) {\n'
                        '    (void)argc;\n'
                        '    const fdk_resource *r = fdk_resource_find(fdk_resources, fdk_resource_count, argv[1]);\n'
                        '    printf("%s %zu\\n", r ? r->name : "-", r ? r->size : 0);\n'
                        '    return !(r && !strcmp(r->name, argv[1]) && r->size == strtoul(argv[2], NULL, 10));\n'
                        '}\n')
            probe = os.path.join(tmp, "res_probe")
            pc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                                 "-I" + os.path.join(ROOT, "include"), "-I" + tmp, probe_src, res_c,
                                 os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lm", "-o", probe],
                                capture_output=True, text=True, timeout=120)
            pr = subprocess.run([probe, odd, str(os.path.getsize(big))], capture_output=True, text=True, timeout=30) \
                if pc.returncode == 0 else None
            report("fdkres: a name with a quote, a backslash and other bytes round-trips through fdk_resource_find",
                  tr.returncode == 0 and pc.returncode == 0 and pr is not None and pr.returncode == 0
                  and pr.stdout.splitlines()[:1] == [odd + " " + str(os.path.getsize(big))],
                  (tr.stderr or "") + (pc.stderr if pc.returncode else "") + (pr.stdout + pr.stderr if pr else ""))
            # every C17 trigraph sequence that can occur in a name (the
            # '=' sequence is the name=file separator), consecutive
            # escapes, quotes, backslashes, controls and UTF-8: the
            # generated table must compile as strict C17 and the lookup
            # must see the original bytes
            tri_seqs = [b"??/", b"??'", b"??(", b"??)", b"??!", b"??<", b"??>", b"??-"]
            all_names = [os.fsdecode(b"n%02d" % i + seq + b"end")
                         for i, seq in enumerate(tri_seqs)]
            all_names += [
                os.fsdecode(b'q"uote\\back\x01\x7f\xc3\xa9'),
                os.fsdecode(b'\xe2\x82\xac??/??\'??(end'),
                os.fsdecode(b'consecutive\\"??!??-\\??'),
                os.fsdecode(b'line\nbreak\ttab\x1f\x7f?a??'),
            ]
            res_args = [tool, res_c, res_h] + [n + "=" + big for n in all_names]
            tr = subprocess.run(res_args, capture_output=True, text=True, timeout=30)
            probe2 = os.path.join(tmp, "res_probe2")
            pc2 = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                                  "-I" + os.path.join(ROOT, "include"), "-I" + tmp, probe_src, res_c,
                                  os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lm", "-o", probe2],
                                 capture_output=True, text=True, timeout=120) \
                if tr.returncode == 0 else None
            ok_names = tr.returncode == 0 and pc2 is not None and pc2.returncode == 0
            detail = (tr.stderr or "") + (pc2.stderr if pc2 is not None and pc2.returncode else "")
            if ok_names:
                want = str(os.path.getsize(big))
                for n in all_names:
                    nr = subprocess.run([probe2, n, want], capture_output=True, text=True, timeout=30)
                    # a name may itself hold line breaks: as many output
                    # lines as the expected text has
                    want_lines = (n + " " + want).splitlines()
                    if nr.returncode != 0 or nr.stdout.splitlines()[:len(want_lines)] != want_lines:
                        ok_names = False
                        detail = n + ": " + nr.stdout + nr.stderr
                        break
            report("fdkres: trigraphs, quotes, backslashes, controls and UTF-8 round-trip in strict C17",
                  ok_names, detail)
            # an output that is not a regular file is refused, a run that
            # cannot open its outputs writes nothing, and a repeated name
            # or one path for both outputs is a usage error
            tr = subprocess.run([tool, "/dev/full", res_h, "a=" + big], capture_output=True, text=True, timeout=30)
            report("fdkres: an output that is not a regular file is refused",
                  tr.returncode != 0 and "not a regular file" in tr.stderr, tr.stdout + tr.stderr)
            os.remove(res_c)
            os.remove(res_h)
            tr = subprocess.run([tool, res_c, os.path.join(tmp, "no-such-dir", "x.h"), "a=" + big],
                                capture_output=True, text=True, timeout=30)
            report("fdkres: a run that cannot write leaves no output behind",
                  tr.returncode != 0 and not os.path.exists(res_c)
                  and not glob.glob(os.path.join(tmp, "res.c.tmp*")), tr.stdout + tr.stderr)
            tr = subprocess.run([tool, res_c, res_h, "a=" + big, "a=" + big],
                                capture_output=True, text=True, timeout=30)
            report("fdkres: a name given twice is refused",
                  tr.returncode == 2 and "given twice" in tr.stderr, tr.stdout + tr.stderr)
            tr = subprocess.run([tool, res_c, res_c, "a=" + big],
                                capture_output=True, text=True, timeout=30)
            report("fdkres: one path for both outputs is refused",
                  tr.returncode == 2 and "the same file" in tr.stderr, tr.stdout + tr.stderr)
            # the same file by another spelling or through a hard link
            alias_c = os.path.join(tmp, ".", "res.c")
            tr = subprocess.run([tool, res_c, alias_c, "a=" + big],
                                capture_output=True, text=True, timeout=30)
            hard_a, hard_b = os.path.join(tmp, "hard_a"), os.path.join(tmp, "hard_b")
            open(hard_a, "w").write("x")
            os.link(hard_a, hard_b)
            tr2 = subprocess.run([tool, hard_a, hard_b, "a=" + big],
                                 capture_output=True, text=True, timeout=30)
            os.remove(hard_a)
            os.remove(hard_b)
            report("fdkres: equivalent source and header paths are refused",
                  tr.returncode == 2 and "the same file" in tr.stderr
                  and tr2.returncode == 2 and "the same file" in tr2.stderr,
                  tr.stderr + tr2.stderr)
            # existing outputs survive a failed run, are both replaced on
            # success, and leave no temporary or backup files behind
            open(res_c, "wb").write(b"old source\n")
            open(res_h, "wb").write(b"old header\n")
            f_tr = subprocess.run([tool, res_c, os.path.join(tmp, "no-such-dir", "x.h"), "a=" + big],
                                  capture_output=True, text=True, timeout=30)
            kept = (f_tr.returncode != 0
                    and open(res_c, "rb").read() == b"old source\n"
                    and not glob.glob(os.path.join(tmp, "res.c.tmp*"))
                    and not glob.glob(os.path.join(tmp, "res.c.bak*")))
            g_tr = subprocess.run([tool, res_c, res_h, "a=" + big],
                                  capture_output=True, text=True, timeout=30)
            clean = not (glob.glob(os.path.join(tmp, "res.c.tmp*"))
                         or glob.glob(os.path.join(tmp, "res.c.bak*"))
                         or glob.glob(os.path.join(tmp, "res.h.tmp*"))
                         or glob.glob(os.path.join(tmp, "res.h.bak*")))
            replaced = (g_tr.returncode == 0
                        and open(res_c, "rb").read() != b"old source\n"
                        and "extern const fdk_resource" in open(res_h).read())
            report("fdkres: existing outputs survive a failed run and are replaced together on success",
                  kept and clean and replaced, f_tr.stderr + g_tr.stderr)
            # if the second rename fails after the first succeeded, the old
            # pair is restored and no temporary or backup is left
            tool_test = os.path.join(BUILD, "fdkres_test")
            open(res_c, "wb").write(b"old source 2\n")
            open(res_h, "wb").write(b"old header 2\n")
            env_roll = dict(os.environ, FDKRES_TEST_FAIL_SECOND_RENAME="1")
            rb = subprocess.run([tool_test, res_c, res_h, "a=" + big], env=env_roll,
                                capture_output=True, text=True, timeout=30)
            restored = (rb.returncode != 0
                        and open(res_c, "rb").read() == b"old source 2\n"
                        and open(res_h, "rb").read() == b"old header 2\n")
            new_c, new_h = os.path.join(tmp, "new_out.c"), os.path.join(tmp, "new_out.h")
            rb2 = subprocess.run([tool_test, new_c, new_h, "a=" + big], env=env_roll,
                                 capture_output=True, text=True, timeout=30)
            absent = rb2.returncode != 0 and not os.path.exists(new_c) and not os.path.exists(new_h)
            clean2 = not (glob.glob(os.path.join(tmp, "res.c.*")) or glob.glob(os.path.join(tmp, "res.h.*"))
                          or glob.glob(os.path.join(tmp, "new_out.c.*")) or glob.glob(os.path.join(tmp, "new_out.h.*")))
            report("fdkres: a failed second rename restores the old pair and leaves no stray files",
                  restored and absent and clean2, rb.stderr + rb2.stderr)
            # the asynchronous loader across the FDK lifecycle: deliveries
            # and progress reports queued through a shutdown never run in
            # the next session (the sanitizer build checks the leaks)
            lifecycle = os.path.join(BUILD, "clients", "async_lifecycle_probe")
            lr = subprocess.run([lifecycle, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=120)
            report("async image: a delivery waiting through a shutdown never runs later, "
                   "cancellation before and after the decode, a decode blocked in I/O",
                  lr.returncode == 0 and "RESULT: PASS (0 failure(s))" in lr.stdout.splitlines()
                  and "RESULT: FAIL" not in lr.stdout,
                  "\n".join(l for l in lr.stdout.splitlines() if "FAIL" in l) + lr.stderr[-400:])
            # the loader's branch for builds without thread support
            inline = os.path.join(BUILD, "clients", "async_inline_probe")
            inr = subprocess.run([inline], env=env, capture_output=True, text=True, timeout=60)
            report("async image: without threads the reports run inline, none after completion",
                  inr.returncode == 0 and "RESULT: PASS" in inr.stdout and "late=0" in inr.stdout,
                  inr.stdout + inr.stderr)
            # SVG click targets: a synthesized click on the play triangle
            # of the example selects "play" through fdk_svg_hit_test
            x11_helper = os.path.join(BUILD, "x11_helper")
            click = os.path.join(BUILD, "examples", "svg_click")
            proc = subprocess.Popen([click, "--backend", "x11", "--frames", "600"],
                                    env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            time.sleep(0.8)
            subprocess.run([x11_helper, "--csd-click", "FDK SVG click targets", "56", "138"],
                           env=env, capture_output=True)
            try:
                out, err = proc.communicate(timeout=15)
            except subprocess.TimeoutExpired:
                proc.kill()
                out, err = proc.communicate()
            report("SVG click targets: a click on the play triangle selects it",
                  proc.returncode == 0 and "clicked play" in out and "shape 0: play" in out,
                  out + err)

        with scenario('A1'):
            # --- A1: heap text — a 100 KB textview, a 5000-char label, a
            # 500-key entry; the probe prints PASS/FAIL
            lt = os.path.join(BUILD, "clients", "longtext_probe")
            pr = subprocess.run([lt, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            ok = (pr.returncode == 0 and "RESULT: PASS" in pr.stdout
                  and "textview: 102400 bytes" in pr.stdout
                  and "label: 5000 chars" in pr.stdout
                  and "entry: 500 chars" in pr.stdout)
            report("A1 heap text: 100KB textview, 5000-char label, "
                          "500-key entry", ok, pr.stdout + pr.stderr)

            # the label-ellipsis regression: the painted text must be a
            # whole-UTF-8-character prefix + "..." at every width through
            # the 509..511 byte zone where the old strcat wrote past
            # ebuf[512] (ASan stack-buffer-overflow) and split multi-byte
            # characters. The probe finds the zone itself, so no font or
            # padding constants here; under the sanitizer build the same
            # suite catches the memory error, and under the plain build
            # the CJK/emoji cases catch a byte-cut prefix.
            ep = os.path.join(BUILD, "clients", "ellipsis_probe")
            pr = subprocess.run([ep], env=env,
                                capture_output=True, text=True, timeout=120)
            report("label ellipsis: prefix + '...' whole-UTF-8 "
                          "through the 509..511 byte zone (ascii/cjk/emoji)",
                          pr.returncode == 0 and "RESULT: PASS" in pr.stdout,
                          pr.stdout + pr.stderr)
        with scenario("coordinated layout changes"):
            # fdk_window_set_layout_animation: a relayout that moves or
            # resizes widgets draws every changed widget between its old
            # and new rectangle on the frame clock (pixels at the start,
            # half the way and the end), continues from the rectangles
            # drawn now when the layout changes again meanwhile, and
            # lays out at once under reduced motion or without an
            # animation. Property tweens and the animated state machines
            # are checked without a display by animation_regression.
            la = os.path.join(BUILD, "clients", "layout_anim_probe")
            lr = subprocess.run([la], env=env, capture_output=True, text=True,
                                timeout=120)
            report("layout animation: widgets move together from the old to "
                   "the new rectangles, continue from the drawn ones, snap "
                   "under reduced motion",
                   lr.returncode == 0 and "RESULT: PASS (0 failure(s))" in lr.stdout,
                   "\n".join(l for l in lr.stdout.splitlines() if "FAIL" in l) + lr.stderr[-400:])
            tw = os.path.join(BUILD, "examples", "tween")
            tr = subprocess.run([tw, "--backend", "x11", "--frames", "3"],
                                env=env, capture_output=True, text=True, timeout=60)
            report("tween example: a knob object, an animated state machine "
                   "and a layout animation in one window",
                   tr.returncode == 0, tr.stdout + tr.stderr)

        with scenario('A2'):
            # --- A2: dynamic children, enumeration, getters, user_data
            ch = os.path.join(BUILD, "clients", "children_probe")
            pr = subprocess.run([ch, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            ok = (pr.returncode == 0 and "RESULT: PASS" in pr.stdout
                  and "children: 200" in pr.stdout
                  and "user_data survives set_handlers: 1" in pr.stdout)
            report("A2 dynamic children + user_data (200 children)",
                          ok, pr.stdout + pr.stderr)

        with scenario('A3'):
            # --- A3: layout additions — margin, max size, expand weights,
            # overlay, flow, the ScrolledContainer
            lp = os.path.join(BUILD, "clients", "layout_probe")
            pr = subprocess.run([lp, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            out = pr.stdout
            checks = [
                ("margin+max applied", "a (margin 10, weight 3, max 200): 10,0 200x186"),
                ("expand weight 3:1 split", "b (weight 1): 0,206 400x94"),
                ("overlay fills children", "o1 full: 0,240 200x60"),
                ("overlay centered fixed child", "o2 centered 60x20: 70,240 60x20"),
                ("flow first child", "F0: 0,130 40x20"),
                ("scrolled viewport rect", "scrolled viewport: 0,330 200x50"),
                # 16px em, 60/100 advance, 15+4 line height and 8px pads.
                ("scrolled content natural size", "tall content: 8,338 64x130"),
                # Include both 8px pads. Shrinking to 54px clamps the old
                # 40px offset to 24px, keeping the final line in view.
                ("widest line and clamped offset", "variable advances: 8,314 57x54"),
                ("scrolled range with padding", "scroll_max=100"),
            ]
            bad = [n for n, s in checks if s not in out]
            report("A3 layout: margin/max/weights/overlay/flow/"
                          "scrolled", pr.returncode == 0 and not bad,
                          "; ".join(bad) + "\n" + out + pr.stderr)

        with scenario('P1 custom layout'):
            # --- Phase 1: the custom layout manager + the custom
            # widget assign hook, end to end through the example
            clp = os.path.join(BUILD, "examples", "custom_layout")
            pr = subprocess.run([clp, "--backend", "x11", "--frames", "1"],
                                env=env, capture_output=True, text=True,
                                timeout=60)
            out = pr.stdout
            # Font-independent contract checks (the natural button
            # widths depend on the theme font; the RELATIONSHIPS do
            # not): A and B keep their natural width and start at the
            # same y; the plus panel starts 2*gap after A's left edge +
            # B's width and stretches to the row's right edge (root
            # pad 8 -> inner 464); the assign hook derives halves from
            # the assigned rect; the click path works through them.
            import re as _re
            def rect(name):
                m = _re.search(name + r": (\d+),(\d+) (\d+)x(\d+)",
                               out)
                return tuple(int(v) for v in m.groups()) if m else None
            a = rect("A")
            b = rect("B")
            plus = rect(r"plus \(stretches\)")
            ok = pr.returncode == 0
            ok &= a is not None and b is not None and plus is not None
            if ok:
                ok &= a[1] == b[1] == plus[1] == 16   # one row
                ok &= b[0] == a[0] + a[2] + 10        # gap 10
                ok &= plus[0] == b[0] + b[2] + 10     # gap 10
                ok &= plus[0] + plus[2] == 464        # right edge
                ok &= a[2] == b[2]                    # natural widths
            m = _re.search(r"derived: left (\d+),(\d+) (\d+)x(\d+) "
                           r"right (\d+),(\d+) (\d+)x(\d+)", out)
            if m:
                lx, ly, lw, lh, rx, ry, rw, rh = map(int, m.groups())
                ok &= (lx, ly) == (plus[0], plus[1])
                ok &= lw + rw == plus[2] and lx + lw == rx  # halves
            else:
                ok = False
            m = _re.search(r"after relayout: left (\d+),(\d+) (\d+)x(\d+) "
                           r"right (\d+),(\d+) (\d+)x(\d+)", out)
            if m:
                # the same derived rects, at the new row height 150-16
                lx, ly, lw, lh, rx, ry, rw, rh = map(int, m.groups())
                ok &= lx + lw == rx and lw + rw == plus[2]
                ok &= lh == 134
            else:
                ok = False
            ok &= "level after click: 65" in out
            ok &= "a11y: Plus panel 65% focused=1" in out
            report("P1 custom layout manager + custom assign hook", ok,
                   out + pr.stderr)

        with scenario('B1'):
            # --- B1: the entry's interactions through the probe
            ep = os.path.join(BUILD, "clients", "entry_probe")
            pr = subprocess.run([ep, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            out = pr.stdout
            checks = [
                ("typing works", "typed: [hello world]"),
                ("Ctrl+A selects", "selected: [hello world]"),
                ("delete selection", "after delete selection: []"),
                ("backspace", "after bs: [hello worl]"),
                ("undo restores", "undo: [hello world]"),
                ("redo reapplies", "redo: [hello worl]"),
                ("max length caps typing", "len after typed over max: 10"),
                ("on_activate on Enter", "activate fired=1"),
                ("password keeps text", "password text kept: [hello worl]"),
                ("drag selection", "drag selected: ["),
                ("double-click word", "dblclick word: [world]"),
            ]
            bad = [n for n, s in checks if s not in out]
            report("B1 entry: caret/selection/clipboard/undo/"
                          "password/activate", not bad, "; ".join(bad))

        with scenario('B2'):
            # --- B2: list management, navigation, multi-select,
            # built-in scrollbars
            lpr = os.path.join(BUILD, "clients", "list_probe")
            pr = subprocess.run([lpr, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            out = pr.stdout
            checks = [
                ("50 rows", "count=50"),
                ("insert at 0", "after insert first: inserted"),
                ("set_item", "item1: replaced"),
                ("remove keeps text", "after remove: replaced"),
                ("set_selected(40)", "selected=40"),
                ("End key", "after End: 49"),
                ("Home key", "after Home: 0"),
                ("Down keys", "after 2 Down: 2"),
                ("PageDown", "after PageDown: 6"),
                ("Enter activates", "enter fired=1"),
                ("multi-select set", "sel count after set: 1"),
                ("vertical scrollbar", "sb attached=1"),
                ("horizontal scrollbar", "hsb attached=1"),
                ("clear", "after clear: count=0 sel=-1"),
            ]
            bad = [n for n, s in checks if s not in out]
            report("B2 list: items/keys/multi-select/scrollbars",
                          not bad, "; ".join(bad))

        with scenario('B3'):
            # --- B3: explicit radio groups
            rp = os.path.join(BUILD, "clients", "radio_probe")
            pr = subprocess.run([rp, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            ok = ("r1=1 r2=0 r3=0" in pr.stdout
                  and "r1=0 r3=1" in pr.stdout
                  and "r1=0 r2=1" in pr.stdout
                  and pr.returncode == 0)
            report("B3 radio groups (explicit id across containers)",
                          ok, pr.stdout + pr.stderr)

        with scenario('C'):
            # --- C: the new widget set through the probe
            cp2 = os.path.join(BUILD, "clients", "controls_probe")
            pr = subprocess.run([cp2, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            out = pr.stdout
            checks = [
                ("slider range+value", "slider value=25"),
                ("slider drag", "slider after drag=9"),
                ("slider on_change fires", "changes=2"),
                ("progress value", "progress=0.50"),
                ("spin stepper click", "spin after +=6"),
                ("combo open signal", "combo opened signal item=-1"),
                ("switch toggles + on_change", "switch=1 changes=1"),
                ("expander expands child", "expander=1 child visible=1"),
                ("final", "RESULT: PASS"),
            ]
            bad = [n for n, s in checks if s not in out]
            report("C widgets: slider/progress/spin/combo/switch/"
                          "expander", not bad, "; ".join(bad))

        with scenario('D1'):
            # --- D1: focus/enter/leave events, click count, key repeat
            ep2 = os.path.join(BUILD, "clients", "d1_events_probe")
            pr = subprocess.run([ep2, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            ok = ("focus_in=1 focus_out=1 enter=1 leave=1 dbl=2" in pr.stdout
                  and "key repeat=1" in pr.stdout
                  and pr.returncode == 0)
            report("D1 events: focus in/out, enter/leave, click "
                          "count, key repeat", ok, pr.stdout + pr.stderr)

        with scenario('D2'):
            # --- D2: the window-management API (X11 probe + Wayland mock)
            wp = os.path.join(BUILD, "clients", "window_api_probe")
            pr = subprocess.run([wp, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            out = pr.stdout
            checks = [
                ("set_position", "set_position(40,50) rc=0"),
                ("get_position round-trip", "get_position rc=0 x=40 y=50"),
                ("min size", "set_min_size rc=0"),
                ("max size", "set_max_size rc=0"),
                ("icon", "set_icon rc=0"),
                ("opacity ok", "set_opacity(0.75) rc=0"),
                ("opacity range rejected", "set_opacity(2.0) rc=-1"),
                ("single output", "outputs=1"),
                ("output geometry", "output0 rc=0 1280x1024 scale=1"),
                ("bad output index", "output5 rc=-1"),
                ("transient", "set_transient_for rc=0"),
                ("fullscreen fails honestly (no WM)",
                 "fullscreen rc=-1 err=[fullscreen: no EWMH window manager"),
                ("on-top fails honestly",
                 "always_on_top rc=-1 err=[always_on_top: no EWMH"),
                ("theme unknown", "system_theme=0"),
                ("B8 lower", "lower rc=0"),
                ("B8 restack", "restack above rc=0"),
                ("B8 restack rejects the same window",
                 "restack same-window rc=-1"),
                ("B8 input region", "set_input_region(2 rects) rc=0"),
                ("B8 empty input region", "set_input_region(empty) rc=0"),
                ("B8 input region reset", "reset_input_region rc=0"),
                ("B8 work area fallback", "work_area rc=0 1280x1024"),
                ("B8 safe margins", "safe_margins rc=0 0,0,0,0"),
                ("B8 group", "set_group rc=0"),
                ("B8 fullscreen_on honest", "fullscreen_on rc=-1 err=["),
                ("B8 system_move honest", "system_move rc=-1 err=["),
                ("B8 system_resize honest", "system_resize rc=-1 err=["),
                ("B8 resize bad edge", "system_resize bad edge rc=-1"),
                ("B8 activate honest", "activate rc=-1 err=["),
            ]
            bad = [n for n, s in checks if s not in out]
            report("D2 window API (X11): position/icon/sizes/opacity/"
                          "outputs/honest failures", not bad,
                          "; ".join(bad))

        with scenario('occlusion (X11)'):
            # --- B8: unmap is the X11 occlusion signal; the helper drives
            # it from outside, the probe must report both transitions
            import threading
            if not os.path.exists(os.path.join(BUILD, "x11_helper")):
                blocked("B8 occlusion (X11)",
                        "x11_helper not built (run make check-examples)")
                return
            op = os.path.join(BUILD, "clients", "occlusion_probe")
            lines = []

            def drain():
                for line in pr.stdout:
                    lines.append(line.rstrip("\n"))
            pr = subprocess.Popen([op, "--backend", "x11"], env=env,
                                  stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True)
            threading.Thread(target=drain, daemon=True).start()
            helper = os.path.join(BUILD, "x11_helper")
            subprocess.run([helper, "--unmap", "occlusion probe"],
                           env=env, capture_output=True, timeout=10)
            deadline = time.time() + 8
            while time.time() < deadline:
                if any(l == "occlusion=1" for l in lines):
                    break
                time.sleep(0.1)
            subprocess.run([helper, "--remap", "occlusion probe"],
                           env=env, capture_output=True, timeout=10)
            rc = pr.wait(timeout=15)
            ok = (rc == 0 and "occlusion=1" in lines
                  and "occlusion=0" in lines and "RESULT: PASS" in lines)
            report("B8 occlusion (X11): unmap/remap reported as "
                   "occlusion and recovery", ok,
                   "; ".join(lines[-4:]))

        with scenario('display reconnect (X11)'):
            # --- B8: kill the X server under the probe; a new
            # generation on the same display must bring the window
            # back through LOST -> REGAINED -> EXPOSE
            display = 91
            xvfb1 = subprocess.Popen(
                ["Xvfb", f":{display}", "-screen", "0", "800x600x24"])
            time.sleep(1.0)
            env2 = dict(env)
            env2["DISPLAY"] = f":{display}"
            rp = os.path.join(BUILD, "clients", "reconnect_probe")
            rlines = []
            rproc = subprocess.Popen([rp, "--backend", "x11"], env=env2,
                                     stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, text=True)
            import threading as _th

            def _rdrain():
                for line in rproc.stdout:
                    rlines.append(line.rstrip("\n"))
            _th.Thread(target=_rdrain, daemon=True).start()
            time.sleep(0.8)
            xvfb1.kill()                      # the server dies under it
            xvfb1.wait(timeout=10)
            time.sleep(0.5)
            xvfb2 = subprocess.Popen(
                ["Xvfb", f":{display}", "-screen", "0", "800x600x24"])
            try:
                deadline = time.time() + 20
                while time.time() < deadline:
                    if "RESULT: PASS" in rlines:
                        break
                    time.sleep(0.2)
                rc = rproc.wait(timeout=10)
                ok = (rc == 0 and "display-lost" in rlines
                      and "display-regained" in rlines)
                report("B8 display reconnect (X11): server death is "
                       "reported and a new generation revives the "
                       "windows", ok, "; ".join(rlines[-4:]))
            finally:
                rproc.kill()
                xvfb2.kill()
                xvfb2.wait(timeout=10)

        with scenario('foreign handles (X11)'):
            # --- B8: the helper owns a foreign window; the probe wraps
            # it (renders into the adopted window), embeds it, and the
            # helper reports the parent = the probe's native id
            import threading as _fth
            helper = os.path.join(BUILD, "x11_helper")
            if not os.path.exists(helper):
                blocked("B8 foreign handles (X11)",
                        "x11_helper not built (run make check-examples)")
                return
            spawn = subprocess.Popen(
                [helper, "--spawn-foreign", "foreign host", "80", "60"],
                env=env, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                text=True)
            xid_line = spawn.stdout.readline().strip()
            fxid = xid_line.split()[1] if xid_line.startswith("XID") else ""
            flines = []

            def _fdrain():
                for line in fproc.stdout:
                    flines.append(line.rstrip("\n"))
            fproc = subprocess.Popen(
                [os.path.join(BUILD, "clients", "foreign_probe"),
                 "--foreign", fxid],
                env=env, stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT, text=True)
            _fth.Thread(target=_fdrain, daemon=True).start()
            deadline = time.time() + 8
            while time.time() < deadline:
                if any(l.startswith("native_id=") for l in flines):
                    break
                time.sleep(0.1)
            own_id = ""
            for l in flines:
                if l.startswith("native_id="):
                    own_id = l.split("=")[1]
            pr = subprocess.run([helper, "--parent-of", "foreign host"],
                                env=env, capture_output=True, text=True,
                                timeout=10)
            parent = ""
            for l in pr.stdout.splitlines():
                if l.startswith("parent "):
                    parent = l.split()[1]
            frc = fproc.wait(timeout=15)
            spawn.kill()
            ok = (fxid and frc == 0 and parent == own_id and own_id
                  and "wrap rc=0" in flines and "present ok" in flines
                  and "embed rc=0" in flines and "unembed rc=0" in flines
                  and "RESULT: PASS" in flines)
            report("B8 foreign handles (X11): wrap, render into an "
                   "adopted window, embed under a verified parent",
                   ok, f"xid={fxid} parent={parent} own={own_id}")

        with scenario('clipboard ownership and formats (X11)'):
            # --- B9: the SELECTION_CLEAR takeover event and the
            # TARGETS enumeration, across two real processes
            import threading as _cth
            probe = os.path.join(BUILD, "clients", "clipboard_own_probe")
            clines = []
            holder = subprocess.Popen([probe, "hold"], env=env,
                                      stdout=subprocess.PIPE,
                                      stderr=subprocess.STDOUT,
                                      text=True)

            def _cdrain():
                for line in holder.stdout:
                    clines.append(line.rstrip("\n"))
            _cth.Thread(target=_cdrain, daemon=True).start()
            deadline = time.time() + 5
            while time.time() < deadline:
                if "holding" in clines:
                    break
                time.sleep(0.1)
            steal = subprocess.run([probe, "steal"], env=env,
                                   capture_output=True, text=True,
                                   timeout=15)
            hrc = holder.wait(timeout=10)
            ok = (hrc == 0 and steal.returncode == 0
                  and "clipboard-lost" in clines
                  and any("x-fdk/steal" in l and l.startswith("formats:")
                          for l in clines))
            report("B9 clipboard ownership (X11): the takeover is "
                   "reported and the new owner's formats enumerated",
                   ok, "; ".join(clines[-4:]))

        with scenario('primary selection across processes (X11)'):
            # --- B9: PRIMARY and CLIPBOARD stay independent when a
            # second process reads both, then replaces only the primary
            probe = os.path.join(BUILD, "clients", "primary_probe")
            plines = []
            holder = subprocess.Popen([probe, "hold"], env=env,
                                      stdout=subprocess.PIPE,
                                      stderr=subprocess.STDOUT,
                                      text=True)

            def _pdrain():
                for line in holder.stdout:
                    plines.append(line.rstrip("\n"))
            _cth.Thread(target=_pdrain, daemon=True).start()
            deadline = time.time() + 5
            while time.time() < deadline:
                if "holding" in plines:
                    break
                time.sleep(0.1)
            peer = subprocess.run([probe, "peer"], env=env,
                                  capture_output=True, text=True,
                                  timeout=15)
            hrc = holder.wait(timeout=10)
            ok = (hrc == 0 and peer.returncode == 0
                  and "peer clip: holder clip text" in peer.stdout
                  and "peer primary: holder primary text" in peer.stdout
                  and "after: clip 'holder clip text' "
                      "primary 'peer primary text'" in peer.stdout)
            report("B9 primary selection (X11): cross-process reads, "
                   "the primary replace leaves the clipboard alone",
                   ok, peer.stdout[-300:] + "|".join(plines[-2:]))

        with scenario('pointer button map (X11)'):
            # --- B11: read, swap and restore the server's button map
            bp = os.path.join(BUILD, "clients", "button_map_probe")
            bmr = subprocess.run([bp], env=env, capture_output=True,
                                 text=True, timeout=30)
            report("B11 button map (X11): the swap lands on the "
                   "server (a raw Xlib read agrees)",
                   bmr.returncode == 0
                   and "raw agrees: yes" in bmr.stdout,
                   bmr.stdout[-250:])

        with scenario('pointer grab (X11)'):
            # --- B11: the server pointer grab, proven by another
            # --- process being refused
            gp = os.path.join(BUILD, "clients", "grab_probe")
            hold = subprocess.Popen([gp, "hold"], env=env,
                                    stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT,
                                    text=True)
            hlines = []

            def _gdrain():
                for line in hold.stdout:
                    hlines.append(line.rstrip("\n"))
            _cth.Thread(target=_gdrain, daemon=True).start()
            deadline = time.time() + 5
            while time.time() < deadline:
                if "grabbed" in hlines:
                    break
                time.sleep(0.1)
            peer = subprocess.run([gp, "peer"], env=env,
                                   capture_output=True, text=True,
                                   timeout=15)
            hold.wait(timeout=15)
            report("B11 pointer grab (X11): the holder owns the "
                   "server pointer (a peer's grab is refused)",
                   peer.returncode == 0
                   and "AlreadyGrabbed (the holder owns it)"
                       in peer.stdout
                   and hold.returncode == 0,
                   peer.stdout[-200:])

        with scenario('capability audit (X11)'):
            # --- B10: fdk_backend_supports reports the audited matrix
            cap = os.path.join(BUILD, "clients", "cap_probe")
            cp = subprocess.run([cap], env=env, capture_output=True,
                                text=True, timeout=30)
            report("B10 capability audit (X11): the matrix, the "
                   "range check, the honest failure",
                   cp.returncode == 0 and "audit: x11 PASS" in cp.stdout,
                   cp.stdout[-200:])

        with scenario('clipboard manager (X11)'):
            # --- B9: the freedesktop SaveTargets handshake; the
            # content survives the client's exit
            import threading as _mth
            probe = os.path.join(BUILD, "clients", "clip_manager_probe")
            mlines = []
            mgr = subprocess.Popen([probe, "manager"], env=env,
                                   stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True)

            def _mdrain():
                for line in mgr.stdout:
                    mlines.append(line.rstrip("\n"))
            _mth.Thread(target=_mdrain, daemon=True).start()
            deadline = time.time() + 5
            while time.time() < deadline:
                if "manager ready" in mlines:
                    break
                time.sleep(0.1)
            # 1. the explicit handshake
            cl = subprocess.run([probe, "client"], env=env,
                                capture_output=True, text=True, timeout=15)
            # the manager's lines arrive through the drain thread:
            # give them time to land before asserting on them
            deadline = time.time() + 3
            while (time.time() < deadline
                   and "manager took the clipboard" not in mlines):
                time.sleep(0.05)
            ok = (cl.returncode == 0
                  and "offer_manager rc=0" in cl.stdout
                  and "manager read: 'manager survives'" in mlines
                  and "manager took the clipboard" in mlines)
            # 2. the automatic path: fdk_shutdown hands it over alone
            if ok:
                mlines.clear()
                deadline = time.time() + 5
                while time.time() < deadline:
                    if "manager ready" in mlines:
                        break
                    time.sleep(0.1)
                auto = subprocess.run([probe, "client-auto"], env=env,
                                      capture_output=True, text=True,
                                      timeout=15)
                deadline = time.time() + 3
                while (time.time() < deadline
                       and "manager took the clipboard" not in mlines):
                    time.sleep(0.05)
                ok &= (auto.returncode == 0
                       and "manager took the clipboard" in mlines)
            mgr.kill()
            report("B9 clipboard manager (X11): SaveTargets hands the "
                   "clipboard over, explicitly and on shutdown",
                   ok, "; ".join(mlines[-3:]))

        with scenario('split pane and labels'):
            # --- C rest: split pane + label upgrades
            sp = os.path.join(BUILD, "clients", "split_probe")
            pr = subprocess.run([sp, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            out = pr.stdout
            checks = [
                ("initial split 50/50", "pane1: 0,0 0x200"),
                ("second pane gets rest", "pane2: 6,0 384x200"),
                ("set_split_position(0.25)", "after 0.25 pane1: 96x200"),
                ("position readback", "pos=0.25"),
                ("divider drag", "after drag pos=0.78"),
                ("wrapped label size", "wrapped label: 120x100"),
            ]
            bad = [n for n, s in checks if s not in out]
            report("C split pane + label upgrades (wrap/align/"
                          "ellipsize)", not bad, "; ".join(bad))

        with scenario('the PNG encoder'):
            # --- the PNG encoder: round-trip through FDK's own decoder
            png = os.path.join(BUILD, "clients", "png_probe")
            pr = subprocess.run([png], env=env, capture_output=True,
                                text=True, timeout=60)
            ok = (pr.returncode == 0 and "mismatches=0" in pr.stdout
                  and "RESULT: PASS" in pr.stdout)
            report("png encoder: encode -> decode round-trip exact "
                          "(all filters) + save/load", ok,
                          pr.stdout + pr.stderr)

        with scenario('D3 drag and drop'):
            # --- D3 drag and drop: XDND v5, one process (two windows) and
            # --- cross-process (the pair catches atom/window-id mistakes)
            dnd = os.path.join(BUILD, "clients", "dnd_probe")
            dr = subprocess.run([dnd], env=env, capture_output=True,
                                text=True, timeout=60)
            ok = (dr.returncode == 0 and "RESULT: PASS" in dr.stdout
                  and "action: move" in dr.stdout)
            report("DnD XDND v5 (two windows, one process: enter/"
                          "position/status/drop/deliver + the move "
                          "action negotiated, no substitution)", ok,
                          dr.stdout + dr.stderr)
            # the widget hooks: built-in drops onto every widget type
            dndw = os.path.join(BUILD, "clients", "dnd_widgets_probe")
            dw = subprocess.run([dndw], env=env, capture_output=True, text=True,
                                timeout=120)
            okw = (dw.returncode == 0 and "RESULT: PASS" in dw.stdout)
            report("DnD widget hooks (text onto entry/textedit/"
                          "textview, png + uri onto image, uri onto the "
                          "chooser's name field, selection drag-out)", okw,
                          dw.stdout + dw.stderr)

            # the cross-process pair: the peer holds the target window, the
            # probe --own drives the drag from another process
            peer = os.path.join(BUILD, "clients", "dnd_peer")
            peer_proc = subprocess.Popen([peer], env=env, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, text=True)
            time.sleep(1.5)
            dr2 = subprocess.run([dnd, "--own"], env=env, capture_output=True,
                                 text=True, timeout=60)
            try:
                peer_out, _ = peer_proc.communicate(timeout=50)
            except Exception:
                peer_proc.kill()
                peer_out = ""
            ok2 = (dr2.returncode == 0 and "RESULT: PASS" in peer_out)
            report("DnD XDND v5 cross-process (source/target in two "
                          "processes)", ok2, peer_out + dr2.stdout)

        with scenario('B9 XDS file promises (X11)'):
            # --- B9: XdndDirectSave0 between two X11 processes under Xvfb,
            # plus raw-Xlib wire peers verifying the exact property, URI,
            # selection conversion and S/F/E reply semantics.
            xds_probe = os.path.join(BUILD, "clients", "xds_probe")
            xds_peer = os.path.join(BUILD, "clients", "xds_peer")
            from urllib.parse import quote as _xds_quote

            def xds_missing(out, needles):
                return [n for n in needles if n not in out]

            def xds_run(args):
                try:
                    return subprocess.run(args, env=env, capture_output=True,
                                          text=True, timeout=40)
                except subprocess.TimeoutExpired as exc:
                    return subprocess.CompletedProcess(
                        args, 124, (exc.stdout or b"").decode(errors="replace"),
                        (exc.stderr or b"").decode(errors="replace") + "\n[timeout]")

            def xds_start_target(save_dir):
                stop = save_dir + ".stop"
                if os.path.exists(stop):
                    os.unlink(stop)
                proc = subprocess.Popen(
                    [xds_probe, "target", save_dir, stop], env=env,
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                    text=True)
                time.sleep(0.6)
                return proc, stop

            def xds_stop_target(proc, stop):
                try:
                    open(stop, "w").close()
                    out, _ = proc.communicate(timeout=15)
                    return proc.returncode, out
                except subprocess.TimeoutExpired:
                    proc.kill()
                    out, _ = proc.communicate()
                    return 124, out + "\n[timeout]"

            def xds_start_peer(args):
                proc = subprocess.Popen(
                    [xds_peer] + args, env=env, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT, text=True)
                time.sleep(0.6)
                return proc

            def xds_stop_peer(proc):
                try:
                    out, _ = proc.communicate(timeout=15)
                    return proc.returncode, out
                except subprocess.TimeoutExpired:
                    proc.kill()
                    out, _ = proc.communicate()
                    return 124, out + "\n[timeout]"

            def xds_no_temps(dirpath, allowed):
                bad = [n for n in os.listdir(dirpath)
                       if n.startswith(".fdk-xds-") or n not in allowed]
                return bad

            # 1. public API validation
            ap = xds_run([xds_probe, "api"])
            report("B9 XDS API validation (safe basenames, writable "
                   "existing save dir)",
                   ap.returncode == 0 and "api: cap=1" in ap.stdout
                   and "api: validation=ok" in ap.stdout
                   and "RESULT: PASS" in ap.stdout,
                   ap.stdout + ap.stderr)

            # 2. FDK source -> FDK target: success, percent-encoded UTF-8
            # name, exact contents, property/selection cleanup
            d = tempfile.mkdtemp(prefix="xds-ok-", dir=tmp)
            tproc, stop = xds_start_target(d)
            fname = "résumé final ✓.txt"
            payload = "XDS payload with spaces\nsecond line\tand UTF-8 ✓"
            sp = xds_run([xds_probe, "source", fname, payload,
                          "--expect-copy"])
            trc, tout = xds_stop_target(tproc, stop)
            target_file = os.path.join(d, fname)
            contents = (open(target_file, "rb").read()
                        if os.path.isfile(target_file) else None)
            extra = xds_no_temps(d, {fname})
            ok = (sp.returncode == 0 and trc == 0
                  and contents == payload.encode()
                  and not (os.stat(target_file).st_mode & 0o077)
                  and not extra
                  and not xds_missing(sp.stdout, [
                      "source-property-before: exact=1",
                      "source-property-after: gone=1",
                      "source-selection-after: released=1",
                      "source-end: ended=1 cancelled=0 action=copy",
                      "RESULT: PASS"])
                  and not xds_missing(tout, [
                      "target-end: stopped=1 last-action=copy",
                      "RESULT: PASS"]))
            report("B9 XDS two-process success: source + target save exact "
                   "contents under the app save dir, cleanup complete",
                   ok, sp.stdout + sp.stderr + "\n-- target --\n" + tout
                   + f"\nextra={extra} contents={contents!r}")

            # 3. refusal E: provider refuses -> existing file preserved
            d = tempfile.mkdtemp(prefix="xds-refuse-", dir=tmp)
            existing = os.path.join(d, "keep.txt")
            with open(existing, "wb") as f:
                f.write(b"OLD CONTENT MUST SURVIVE")
            tproc, stop = xds_start_target(d)
            sp = xds_run([xds_probe, "source", "keep.txt", "NEW DATA",
                          "--empty", "--expect-cancel"])
            trc, tout = xds_stop_target(tproc, stop)
            kept = open(existing, "rb").read() if os.path.isfile(existing) else None
            extra = xds_no_temps(d, {"keep.txt"})
            ok = (sp.returncode == 0 and trc == 0
                  and kept == b"OLD CONTENT MUST SURVIVE" and not extra
                  and not xds_missing(sp.stdout, [
                      "source-property-before: exact=1",
                      "source-property-after: gone=1",
                      "source-selection-after: released=1",
                      "source-end: ended=1 cancelled=1 action=none",
                      "RESULT: PASS"])
                  and not xds_missing(tout, [
                      "target-end: stopped=1 last-action=none",
                      "RESULT: PASS"]))
            report("B9 XDS refusal E: source sends E, target sends Finished "
                   "failure, existing file preserved, cleanup done",
                   ok, sp.stdout + sp.stderr + "\n-- target --\n" + tout
                   + f"\nkept={kept!r} extra={extra}")

            # 4. failure F: destination is an existing directory -> rename
            # fails, target receives F, no fallback is offered, property
            # cleared; directory and sentinel survive, temp file removed
            d = tempfile.mkdtemp(prefix="xds-fail-", dir=tmp)
            # (a local name of its own: blocked() is this module's way of
            # recording an environment-blocked check)
            blocked_dir = os.path.join(d, "blocked.txt")
            os.mkdir(blocked_dir)
            sentinel = os.path.join(blocked_dir, "sentinel")
            with open(sentinel, "wb") as f:
                f.write(b"KEEP")
            tproc, stop = xds_start_target(d)
            sp = xds_run([xds_probe, "source", "blocked.txt", "NEW DATA",
                          "--expect-cancel"])
            trc, tout = xds_stop_target(tproc, stop)
            sent_ok = (os.path.isdir(blocked_dir)
                       and os.path.isfile(sentinel)
                       and open(sentinel, "rb").read() == b"KEEP")
            extra = xds_no_temps(d, {"blocked.txt"})
            ok = (sp.returncode == 0 and trc == 0 and sent_ok and not extra
                  and not xds_missing(sp.stdout, [
                      "source-property-before: exact=1",
                      "source-property-after: gone=1",
                      "source-selection-after: released=1",
                      "source-end: ended=1 cancelled=1 action=none",
                      "RESULT: PASS"])
                  and not xds_missing(tout, [
                      "target-end: stopped=1 last-action=none",
                      "RESULT: PASS"]))
            report("B9 XDS failure F: atomic temp+rename fails without "
                   "touching the existing destination, temp cleaned, source "
                   "reports cancel",
                   ok, sp.stdout + sp.stderr + "\n-- target --\n" + tout
                   + f"\nsentinel={sent_ok} extra={extra}")

            # 5. cancelled drag without a target: property + selection owner
            # are removed
            sp = xds_run([xds_probe, "source", "cancel.txt", "DATA",
                          "--cancel", "--expect-cancel"])
            ok = (sp.returncode == 0
                  and not xds_missing(sp.stdout, [
                      "source-property-before: exact=1",
                      "source-property-after: gone=1",
                      "source-selection-after: released=1",
                      "source-end: ended=1 cancelled=1 action=none",
                      "RESULT: PASS"]))
            report("B9 XDS cancelled drag cleans up XdndDirectSave0 and "
                   "XdndSelection ownership", ok, sp.stdout + sp.stderr)

            # 6. raw-Xlib target verifies FDK source wire details and S/E/F
            d = tempfile.mkdtemp(prefix="xds-rt-s-", dir=tmp)
            fname = "héllo world.txt"
            fp = os.path.join(d, fname)
            uri = "file://" + d + "/" + _xds_quote(fname)
            proc = xds_start_peer(
                ["raw-target", "success", "xds-dst", fname, uri, fp,
                 "hello xds contents"])
            sr = xds_run([xds_probe, "source", fname,
                          "hello xds contents", "--expect-copy"])
            prc, pout = xds_stop_peer(proc)
            missing = xds_missing(pout, [
                "enter offers XdndDirectSave0 + text/plain;charset=utf-8",
                "enter advertises XDND version >= 5",
                "position carries XdndActionDirectSave",
                "drop names the source window",
                "source property is text/plain/8 exact basename (16 bytes)",
                "selection notify names XdndDirectSave0 + reply property",
                "source answered the selection request",
                "reply is STRING/8 one byte 'S' (got 'S')",
                "source wrote exact destination contents",
                "source deleted XdndDirectSave0 after XdndFinished",
                "RESULT: PASS"])
            extra = xds_no_temps(d, {fname})
            contents = open(fp, "rb").read() if os.path.isfile(fp) else None
            ok = (sr.returncode == 0 and prc == 0 and not extra
                  and contents == b"hello xds contents"
                  and not xds_missing(sr.stdout, [
                      "source-property-after: gone=1",
                      "source-selection-after: released=1",
                      "RESULT: PASS"])
                  and not missing)
            report("B9 XDS raw wire target: exact property/type/format, "
                   "DirectSave action, XdndSelection conversion, STRING/8 "
                   "reply, source write + property deletion",
                   ok, sr.stdout + sr.stderr + "\n-- peer --\n" + pout
                   + f"\nmissing={missing} extra={extra} contents={contents!r}")

            # refusal E on the wire, existing file preserved
            d = tempfile.mkdtemp(prefix="xds-rt-e-", dir=tmp)
            fp = os.path.join(d, "keep.txt")
            with open(fp, "wb") as f:
                f.write(b"OLD")
            uri = "file://" + fp
            proc = xds_start_peer(
                ["raw-target", "refuse", "xds-dst", "keep.txt", uri, fp, "OLD"])
            sr = xds_run([xds_probe, "source", "keep.txt", "NEW", "--empty",
                          "--expect-cancel"])
            prc, pout = xds_stop_peer(proc)
            missing = xds_missing(pout, [
                "reply is STRING/8 one byte 'E' (got 'E')",
                "existing file untouched after E refusal",
                "source deleted XdndDirectSave0 after XdndFinished",
                "RESULT: PASS"])
            ok = (sr.returncode == 0 and prc == 0 and not missing
                  and open(fp, "rb").read() == b"OLD")
            report("B9 XDS raw wire target: refusal E reply, existing file "
                   "preserved, source still deletes property", ok,
                   sr.stdout + pout + f"\nmissing={missing}")

            # failure F on the wire, destination directory preserved
            d = tempfile.mkdtemp(prefix="xds-rt-f-", dir=tmp)
            fp = os.path.join(d, "dir.txt")
            os.mkdir(fp)
            with open(os.path.join(fp, "sentinel"), "wb") as f:
                f.write(b"KEEP")
            uri = "file://" + fp
            proc = xds_start_peer(
                ["raw-target", "fail", "xds-dst", "dir.txt", uri, fp, "x"])
            sr = xds_run([xds_probe, "source", "dir.txt", "NEW",
                          "--expect-cancel"])
            prc, pout = xds_stop_peer(proc)
            missing = xds_missing(pout, [
                "reply is STRING/8 one byte 'F' (got 'F')",
                "existing destination directory untouched after F failure",
                "source deleted XdndDirectSave0 after XdndFinished",
                "RESULT: PASS"])
            extra = xds_no_temps(d, {"dir.txt"})
            sent_ok = (os.path.isdir(fp)
                       and open(os.path.join(fp, "sentinel"), "rb").read() == b"KEEP")
            ok = (sr.returncode == 0 and prc == 0 and not missing
                  and not extra and sent_ok)
            report("B9 XDS raw wire target: failure F reply, existing "
                   "destination untouched, temp cleaned", ok,
                   sr.stdout + pout + f"\nmissing={missing} extra={extra}")

            # unsafe destination URIs from a target: .. and encoded slash
            bad_results = []
            for label, uri_fn, outside_fn in [
                ("dotdot", lambda d: f"file://{d}/../escape.txt",
                 lambda d: os.path.join(os.path.dirname(d), "escape.txt")),
                ("pct2f", lambda d: f"file://{d}/sub%2Fescape.txt",
                 lambda d: os.path.join(d, "sub", "escape.txt")),
            ]:
                d = tempfile.mkdtemp(prefix="xds-uri-", dir=tmp)
                outside = outside_fn(d)
                if os.path.exists(outside):
                    os.unlink(outside)
                path = os.path.join(d, "bad.txt")
                proc = xds_start_peer(
                    ["raw-target", "bad-uri", "xds-dst", "bad.txt",
                     uri_fn(d), path, "NEW"])
                time.sleep(0.1)
                sr = xds_run([xds_probe, "source", "bad.txt", "NEW",
                              "--expect-cancel"])
                prc, pout = xds_stop_peer(proc)
                ok_bad = (sr.returncode == 0 and prc == 0
                          and not os.path.exists(outside)
                          and not xds_missing(pout, [
                              "reply is STRING/8 one byte 'E' (got 'E')",
                              "RESULT: PASS"])
                          and not xds_missing(sr.stdout, ["RESULT: PASS"]))
                bad_results.append((label, ok_bad, outside,
                                    sr.stdout + pout))
            report("B9 XDS unsafe destination URI rejected: .. component "
                   "and %2F cannot escape the target path",
                   all(ok_bad for _, ok_bad, _, _ in bad_results),
                   "\n".join(f"[{l}] ok={o} outside={p}\n{d}"
                              for l, o, p, d in bad_results if not o))

            # 7. raw-Xlib source verifies FDK target: exact destination URI,
            # unsafe basenames refused, F -> octet fallback, F clear, E
            # success-uri: exact percent-encoded UTF-8 destination URI
            d0 = tempfile.mkdtemp(prefix="xds-sym-", dir=tmp)
            real_dir = os.path.join(d0, "real")
            os.mkdir(real_dir)
            link = os.path.join(d0, "link")
            os.symlink(real_dir, link)
            # target via symlink -> canonical realpath in URI
            tproc, stop = xds_start_target(link)
            fname = "from raw ü.txt"
            expect_uri = "file://" + os.path.realpath(real_dir) + "/" + _xds_quote(fname)
            pr = xds_run([xds_peer, "raw-source", "success-uri", "xds-dst",
                          fname, expect_uri,
                          os.path.join(real_dir, fname), "x"])
            trc, tout = xds_stop_target(tproc, stop)
            missing = xds_missing(pr.stdout, [
                "target status accepts the XDS position",
                "status action reports copy on accept, none on refuse",
                "target requested the XdndDirectSave0 selection",
                "selection request is XdndSelection -> XdndDirectSave0",
                "target wrote the exact file:// URI into the property",
                "target sent XdndFinished with the right success/action",
                "RESULT: PASS"])
            ok = (pr.returncode == 0 and trc == 0 and not missing
                  and not xds_missing(tout, [
                      "target-end: stopped=1 last-action=copy",
                      "RESULT: PASS"]))
            report("B9 XDS raw wire source: FDK target canonicalizes the "
                   "app-selected save dir, writes exact UTF-8 file:// URI, "
                   "answers selection and finishes", ok,
                   pr.stdout + pr.stderr + "\n-- target --\n" + tout
                   + f"\nmissing={missing} uri={expect_uri}")

            # unsafe basenames from a raw source are refused before any
            # selection conversion and never escape the save directory
            unsafe_names = ["../escape.txt", "sub/escape.txt",
                            "..\\escape.txt", "..", "."]
            unsafe_ok = True
            unsafe_detail = []
            d = tempfile.mkdtemp(prefix="xds-unsafe-", dir=tmp)
            outside_candidates = [
                os.path.join(os.path.dirname(d), "escape.txt"),
                os.path.join(d, "sub", "escape.txt"),
            ]
            for nm in unsafe_names:
                tproc, stop = xds_start_target(d)
                uri = "file://" + os.path.join(d, "should-not-exist")
                pr = xds_run([xds_peer, "raw-source", "unsafe", "xds-dst",
                              nm, uri, os.path.join(d, "should-not-exist"), "x"])
                trc, tout = xds_stop_target(tproc, stop)
                missing = xds_missing(pr.stdout, [
                    "target status refuses the XDS position",
                    "status action reports copy on accept, none on refuse",
                    "unsafe filename is refused (finished flags 0)",
                    "unsafe filename never reaches a selection conversion",
                    "target sent XdndFinished for the refused drop",
                    "target did not write a URI for the unsafe name",
                    "RESULT: PASS"])
                escaped = any(os.path.exists(p) for p in outside_candidates)
                if pr.returncode != 0 or trc != 0 or missing or escaped:
                    unsafe_ok = False
                    unsafe_detail.append(f"{nm!r}: rc={pr.returncode}/{trc} "
                                         f"missing={missing} escaped={escaped}")
            escaped = any(os.path.exists(p) for p in outside_candidates)
            report("B9 XDS target refuses unsafe source basenames "
                   "(../, slash, backslash, . / ..): no selection request, "
                   "no write outside the save dir",
                   unsafe_ok and not escaped,
                   "\n".join(unsafe_detail) + f"\nescaped={escaped}")

            # utf8 type variant, exact URI
            d = tempfile.mkdtemp(prefix="xds-rs-utf8-", dir=tmp)
            fp = os.path.join(d, "utf8.txt")
            expect_uri = "file://" + _xds_quote(fp)
            tproc, stop = xds_start_target(d)
            pr = xds_run([xds_peer, "raw-source", "utf8-uri", "xds-dst",
                          "utf8.txt", expect_uri, fp, "x"])
            trc, tout = xds_stop_target(tproc, stop)
            missing = xds_missing(pr.stdout, [
                "target status accepts the XDS position",
                "target wrote the exact file:// URI into the property",
                "target sent XdndFinished with the right success/action",
                "RESULT: PASS"])
            ok = pr.returncode == 0 and trc == 0 and not missing
            report("B9 XDS target accepts text/plain;charset=utf-8 in the "
                   "source property and still writes the exact URI", ok,
                   pr.stdout + tout + f"\nmissing={missing}")

            # F -> application/octet-stream fallback writes exact bytes and
            # leaves the URI property non-empty for the source to inspect
            d = tempfile.mkdtemp(prefix="xds-rs-fb-", dir=tmp)
            fp = os.path.join(d, "resp.txt")
            with open(fp, "wb") as f:
                f.write(b"OLD")
            expect_uri = "file://" + _xds_quote(fp)
            tproc, stop = xds_start_target(d)
            pr = xds_run([xds_peer, "raw-source", "fallback", "xds-dst",
                          "resp.txt", expect_uri, fp, "fallback payload ✓"])
            trc, tout = xds_stop_target(tproc, stop)
            missing = xds_missing(pr.stdout, [
                "target requested the application/octet-stream fallback after F",
                "fallback wrote exact file contents",
                "fallback leaves the destination property non-empty",
                "target sent XdndFinished with the right success/action",
                "RESULT: PASS"])
            got = open(fp, "rb").read() if os.path.isfile(fp) else None
            ok = (pr.returncode == 0 and trc == 0 and not missing
                  and got == "fallback payload ✓".encode()
                  and not xds_missing(tout, [
                      "target-end: stopped=1 last-action=copy",
                      "RESULT: PASS"]))
            report("B9 XDS F fallback: target requests octet-stream, writes "
                   "exact bytes, keeps URI property for Finished check", ok,
                   pr.stdout + tout + f"\nmissing={missing} got={got!r}")

            # F without a fallback offer: property cleared to length 0,
            # existing destination preserved, Finished failure
            d = tempfile.mkdtemp(prefix="xds-rs-f-", dir=tmp)
            fp = os.path.join(d, "nf.txt")
            with open(fp, "wb") as f:
                f.write(b"OLD")
            expect_uri = "file://" + _xds_quote(fp)
            tproc, stop = xds_start_target(d)
            pr = xds_run([xds_peer, "raw-source", "no-fallback", "xds-dst",
                          "nf.txt", expect_uri, fp, "OLD"])
            trc, tout = xds_stop_target(tproc, stop)
            missing = xds_missing(pr.stdout, [
                "target cleared the source property to length zero after F",
                "existing file preserved after F without fallback",
                "target sent XdndFinished with the right success/action",
                "RESULT: PASS"])
            kept = open(fp, "rb").read() if os.path.isfile(fp) else None
            ok = (pr.returncode == 0 and trc == 0 and not missing
                  and kept == b"OLD"
                  and not xds_missing(tout, [
                      "target-end: stopped=1 last-action=none",
                      "RESULT: PASS"]))
            report("B9 XDS F without fallback: property cleared to length "
                   "zero, existing file preserved, Finished reports failure",
                   ok, pr.stdout + tout + f"\nmissing={missing} kept={kept!r}")

            # E refusal: target leaves the URI property untouched, preserves
            # the existing destination, and reports failure
            d = tempfile.mkdtemp(prefix="xds-rs-e-", dir=tmp)
            fp = os.path.join(d, "ref.txt")
            with open(fp, "wb") as f:
                f.write(b"OLD")
            expect_uri = "file://" + _xds_quote(fp)
            tproc, stop = xds_start_target(d)
            pr = xds_run([xds_peer, "raw-source", "refuse", "xds-dst",
                          "ref.txt", expect_uri, fp, "OLD"])
            trc, tout = xds_stop_target(tproc, stop)
            missing = xds_missing(pr.stdout, [
                "existing file preserved after E refusal",
                "E leaves the destination property untouched for cleanup",
                "target sent XdndFinished with the right success/action",
                "RESULT: PASS"])
            kept = open(fp, "rb").read() if os.path.isfile(fp) else None
            ok = (pr.returncode == 0 and trc == 0 and not missing
                  and kept == b"OLD"
                  and not xds_missing(tout, [
                      "target-end: stopped=1 last-action=none",
                      "RESULT: PASS"]))
            report("B9 XDS E handling on the target: property untouched for "
                   "source cleanup, existing file preserved, Finished failure",
                   ok, pr.stdout + tout + f"\nmissing={missing} kept={kept!r}")

        with scenario('event phases and size negotiation'):
            # --- capture/target/bubble, arbitration, pinch claims,
            # both-directions size requests, baselines, app
            # accelerators — synthetic events, fully deterministic
            ph = os.path.join(BUILD, "clients", "event_phases")
            pr = subprocess.run([ph, "--backend", "x11"], env=env,
                                capture_output=True, text=True,
                                timeout=60)
            ok = (pr.returncode == 0 and "done (0 failures)" in pr.stdout
                  and "capture first" in pr.stdout
                  and "claimed every event" in pr.stdout)
            report("event phases: capture/target/bubble, gesture "
                          "arbitration, size requests, baselines, app "
                          "accelerators", ok, pr.stdout + pr.stderr)

        with scenario('the standard dialogs'):
            # --- the standard dialogs (message/confirm/about/colour/font)
            dg = os.path.join(BUILD, "clients", "dialog_probe")
            pr = subprocess.run([dg, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=180)
            out = pr.stdout
            checks = [
                ("message info OK", "message info rc=0"),
                ("message question Yes", "message question rc=0"),
                ("confirm true", "confirm rc=1"),
                ("about true", "about rc=1"),
                ("colour initial kept", "color rc=1 value=4080C0"),
                ("font family picked", "font rc=1 family="),
                ("async message non-blocking", "async message rc=0 ticks="),
            ]
            bad = [n for n, s in checks if s not in out]
            report("standard dialogs (message/confirm/about/colour/"
                          "font, keyboard-driven)", not bad,
                          "; ".join(bad) or pr.stdout)

        with scenario('the tab-strip overflow scrolling'):
            # --- the tab-strip overflow scrolling
            tb = os.path.join(BUILD, "clients", "tab_overflow_probe")
            pr = subprocess.run([tb, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            out = pr.stdout
            checks = [
                ("select scrolls into view", "after select 11: scroll=2"),
                ("wheel scrolls", "after wheel down: scroll=2"),
                ("arrow scrolls", "after right arrow: scroll=2"),
            ]
            bad = [n for n, s in checks if s not in out]
            report("tab-strip overflow scrolling (into-view, wheel, "
                          "arrows)", not bad, "; ".join(bad))

        with scenario('tree, table and calendar'):
            # --- C rest: tree + table + calendar
            dp = os.path.join(BUILD, "clients", "data_probe")
            pr = subprocess.run([dp, "--backend", "x11"], env=env,
                                capture_output=True, text=True, timeout=60)
            out = pr.stdout
            checks = [
                ("tree rows", "tree rows=5"),
                ("collapse works", "a open=0"),
                ("tree keyboard select", "tree selected=1"),
                ("sort ascending", "cell[0][1]=7"),
                ("sort column tracked", "sort col=1 desc=0"),
                ("sort descending", "after 2nd click cell[0][1]=42"),
                ("calendar day pick", "cal day=2"),
                ("calendar END", "cal day=31"),
                ("calendar month page", "after page month=2"),
            ]
            bad = [n for n, s in checks if s not in out]
            report("C tree/table/calendar (expand, sort asc/desc, "
                          "navigation)", not bad, "; ".join(bad))

        with scenario('menus'):
            # --- menus: bar open/hover/fire, mnemonics, checks, submenus,
            # context menu — all through the menu_probe's synthetic events
            menu_probe = os.path.join(BUILD, "clients", "menu_probe")
            pr = subprocess.run([menu_probe, "--backend", "x11",
                                 "--open-file", "--hover-quit", "--enter"],
                                env=env, capture_output=True, text=True)
            ok = (pr.returncode == 0 and "file_fired=3," in pr.stdout)
            report("x11 menu: open File, hover Quit, Enter fires it",
                          ok, pr.stdout + pr.stderr)
            pr = subprocess.run([menu_probe, "--backend", "x11", "--alt-f",
                                 "--down", "--down", "--down", "--enter"],
                                env=env, capture_output=True, text=True)
            ok = (pr.returncode == 0 and "file_fired=3," in pr.stdout)
            report("x11 menu: Alt+F mnemonic opens, arrows walk, Enter",
                          ok, pr.stdout + pr.stderr)
            pr = subprocess.run([menu_probe, "--backend", "x11", "--letter-n"],
                                env=env, capture_output=True, text=True)
            ok = (pr.returncode == 0 and "file_fired=0," in pr.stdout)
            report("x11 menu: letter jump fires the &New item",
                          ok, pr.stdout + pr.stderr)
            pr = subprocess.run([menu_probe, "--backend", "x11",
                                 "--toggle-check"],
                                env=env, capture_output=True, text=True)
            ok = (pr.returncode == 0 and "view_fired=0," in pr.stdout
                  and "wrap_checked=0" in pr.stdout)
            report("x11 menu: View mnemonic + Enter toggles the check "
                          "(wrap true -> false)", ok, pr.stdout + pr.stderr)
            pr = subprocess.run([menu_probe, "--backend", "x11",
                                 "--open-file", "--hover-sub", "--enter-sub"],
                                env=env, capture_output=True, text=True)
            ok = (pr.returncode == 0 and "sub_fired=0," in pr.stdout)
            report("x11 menu: hover opens the submenu, Enter fires it",
                          ok, pr.stdout + pr.stderr)

        with scenario('text editing'):
            # --- Phase 7: the textedit widget, driven by synthetic events
            probe = os.path.join(BUILD, "clients", "textedit_probe")
            pr = subprocess.run([probe, "--backend", "x11",
                                 "--do", "set:hello world",
                                 "--do", "caret_mark",
                                 "--do", "type:!",
                                 "--do", "bs",
                                 "--do", "left",
                                 "--do", "type:X",
                                 "--do", "select:0:5",
                                 "--do", "type:HOWDY"],
                                env=env, capture_output=True, text=True)
            ok = (pr.returncode == 0 and "text=HOWDYo world" in pr.stdout
                  and "caret=5 line=0 column=5" in pr.stdout
                  and "modified=1" in pr.stdout)
            report("x11 textedit: typing, selection replace, caret",
                          ok, pr.stdout + pr.stderr)
            pr = subprocess.run([probe, "--backend", "x11",
                                 "--do", "set:abc",
                                 "--do", "caret_mark",
                                 "--do", "type:d",
                                 "--do", "ctrl:z",
                                 "--do", "ctrl:y"],
                                env=env, capture_output=True, text=True)
            ok = pr.returncode == 0 and "text=dabc" in pr.stdout
            report("x11 textedit: undo then redo", ok,
                          pr.stdout + pr.stderr)
            pr = subprocess.run([probe, "--backend", "x11",
                                 "--do", "set:one two three",
                                 "--do", "caret_mark",
                                 "--do", "select:4:7",
                                 "--do", "ctrl:x",
                                 "--do", "type:END",
                                 "--do", "enter",
                                 "--do", "type:next"],
                                env=env, capture_output=True, text=True)
            # the newline splits the document: line 1 holds "next three"
            ok = (pr.returncode == 0 and "text=one END" in pr.stdout
                  and "next three" in pr.stdout
                  and "line=1 column=4" in pr.stdout)
            report("x11 textedit: cut, newline, line/column caret",
                          ok, pr.stdout + pr.stderr)

        with scenario('notification and tray fallback'):
            # --- Phase 7: the notification toast (no session bus here) and
            # the file dialog opening + cancelling deterministically
            notify = os.path.join(BUILD, "clients", "notify_probe")
            nr = subprocess.run([notify, "--timeout", "50"], env=env,
                                capture_output=True, text=True, timeout=60)
            report("x11 notify: the toast fallback shows and closes",
                          nr.returncode == 0 and "toast: shown" in nr.stdout,
                          nr.stdout + nr.stderr)
            tray = os.path.join(BUILD, "clients", "tray_probe")
            tenv = dict(env)
            tenv.pop("DBUS_SESSION_BUS_ADDRESS", None)
            tr = subprocess.run([tray, "--no-bus"], env=tenv,
                                capture_output=True, text=True, timeout=60)
            report("x11 tray: no bus -> honest NULL + fdk_last_error",
                          tr.returncode == 0
                          and "tray: PASS (no bus, honest failure)" in tr.stdout,
                          tr.stdout + tr.stderr)

            from fake_sni_watcher import exercise_replies
            for exe, is_notify in ((tray, False), (notify, True)):
                name = os.path.basename(exe) + " framed D-Bus replies"
                try:
                    exercise_replies(exe, env, is_notify)
                except Exception as exc:
                    report(name, False, repr(exc))
                    continue
                report(name, True)

        with scenario("tray registration and activation"):
            # --- tray registration and activation
            # session bus: a dbus-daemon, the fake watcher (a test-side
            # org.kde.StatusNotifierWatcher), and the probe; the watcher's
            # Activate must fire the app's on_activate on the main thread.
            if shutil.which("dbus-daemon"):
                import tempfile as _tr_tf
                _tr_rt = _tr_tf.mkdtemp(prefix="fdk-tray-")
                _tr_bus = os.path.join(_tr_rt, "bus.sock")
                _tr_trig = os.path.join(_tr_rt, "go")
                _tr_daemon = subprocess.Popen(
                    ["dbus-daemon", "--session",
                     f"--address=unix:path={_tr_bus}"],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                _tr_w = None
                try:
                    _tr_wenv = dict(env,
                                    FDK_TRAY_BUS_SOCKET=_tr_bus,
                                    FDK_TRAY_TRIGGER=_tr_trig)
                    _tr_w = subprocess.Popen(
                        [sys.executable,
                         os.path.join(ROOT, "tests", "fake_sni_watcher.py")],
                        env=_tr_wenv, stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT, text=True)
                    if not select.select([_tr_w.stdout], [], [], 10)[0]:
                        _tr_w.kill()
                        blocked("tray watcher readiness", "timed out")
                    ready = _tr_w.stdout.readline()
                    if "[watcher] owns org.kde.StatusNotifierWatcher" not in ready:
                        _tr_w.kill()
                        blocked("tray watcher readiness", ready)
                    open(_tr_trig, "w").close()  # arm Activate immediately
                    _tr_penv = dict(env, DBUS_SESSION_BUS_ADDRESS=
                                    f"unix:path={_tr_bus}")
                    _tr_pr = subprocess.run(
                        [tray, "--bus-ok", "--activate"], env=_tr_penv,
                        capture_output=True, text=True, timeout=90)
                    _tr_wout = ""
                    try:
                        _tr_w.wait(timeout=5)
                        _tr_wout = _tr_w.stdout.read()
                    except Exception:
                        _tr_w.kill()
                    ok = (_tr_pr.returncode == 0
                          and "tray: activated=1" in _tr_pr.stdout
                          and "tray: PASS" in _tr_pr.stdout
                          and "RegisterItem from" in _tr_wout
                          and "GetAll answered: props_ok=True" in _tr_wout
                          and "Get(Status) answered" in _tr_wout
                          and "Activate sent" in _tr_wout)
                    report("tray E2E: register + property service "
                                  "(GetAll a{sv} + single Get) + Activate -> "
                                  "on_activate fires (real dbus-daemon + watcher)",
                                  ok, _tr_pr.stdout + _tr_pr.stderr + _tr_wout)
                finally:
                    if _tr_w is not None:
                        if _tr_w.poll() is None:
                            _tr_w.kill()
                        _tr_w.wait()
                    _tr_daemon.terminate()
                    try:
                        _tr_daemon.wait(timeout=5)
                    except Exception:
                        _tr_daemon.kill()

            else:
                print("[unavailable] real tray bus integration requires dbus-daemon")

        with scenario('tray protocol validation'):
            # --- tray protocol validation: a mock bus (the watcher script
            # itself speaking SASL, no daemon) throws malformed, truncated,
            # oversized and big-endian frames and decoy signals straight
            # at the client. It must survive, answer the big-endian GetAll
            # and answer NOTHING to the decoys (a real daemon would reject
            # the malformed frames before delivery, so they go direct).
            import tempfile as _th_tf
            _th_rt = _th_tf.mkdtemp(prefix="fdk-hostile-")
            _th_sock = os.path.join(_th_rt, "mockbus.sock")
            _th_w = subprocess.Popen(
                [sys.executable,
                 os.path.join(ROOT, "tests", "fake_sni_watcher.py"),
                 "--hostile", _th_sock],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True)
            try:
                for _ in range(100):  # wait for the mock bus to listen
                    if os.path.exists(_th_sock):
                        break
                    if _th_w.poll() is not None:
                        break
                    time.sleep(0.05)
                _th_penv = dict(env, DBUS_SESSION_BUS_ADDRESS=
                                f"unix:path={_th_sock}")
                _th_pr = subprocess.run(
                    [tray, "--bus-ok", "--activate"], env=_th_penv,
                    capture_output=True, text=True, timeout=90)
                try:
                    _th_w.wait(timeout=10)
                    _th_wout = _th_w.stdout.read()
                except Exception:
                    _th_w.kill()
                    _th_wout = ""
                ok = (_th_pr.returncode == 0
                      and "tray: activated=1" in _th_pr.stdout
                      and "tray: PASS" in _th_pr.stdout
                      and "[hostile] PASS" in _th_wout
                      and "survived malformed frames" in _th_wout
                      and "big-endian GetAll answered" in _th_wout
                      and "signal with GetAll text ignored" in _th_wout
                      and "signal with Activate text ignored" in _th_wout)
                report(
                        "tray hardening: malformed/truncated/oversized/"
                        "big-endian frames + decoy signals (mock bus)",
                        ok, _th_pr.stdout + _th_pr.stderr + _th_wout)
            finally:
                if _th_w.poll() is None:
                    _th_w.kill()

        with scenario("file chooser"):
            dialog = os.path.join(BUILD, "clients", "stdlib_dialog_probe")
            dr = subprocess.run([dialog, "--dir", str(ROOT), "--cancel"],
                                env=env, capture_output=True, text=True,
                                timeout=60)
            ok = (dr.returncode == 0 and "dialog: opened" in dr.stdout
                  and "dialog: cancelled" in dr.stdout
                  and f"dialog: saw {os.path.basename(str(ROOT))}"
                      not in dr.stdout)
            report("x11 dialog: the chooser opens and cancels", ok,
                          dr.stdout + dr.stderr)

            # the non-blocking variant: same close, delivered through
            # the main context (no nested loop)
            da = subprocess.run([dialog, "--dir", str(ROOT), "--async",
                                 "--cancel"],
                                env=env, capture_output=True, text=True,
                                timeout=60)
            oka = (da.returncode == 0 and "dialog: opened" in da.stdout
                   and "async dialog: cancelled" in da.stdout)
            report("x11 dialog: the async chooser cancels through the "
                          "context", oka, da.stdout + da.stderr)

        with scenario('draw_primitives'):
            # --- draw_primitives
            dump = os.path.join(tmp, "primitives.ppm")
            rc = subprocess.run([prim, "--backend", "x11", "--frames", "3",
                                 "--dump", dump], env=env).returncode
            report("x11 draw_primitives runs", rc == 0)
            CHA, CHB = (0x1A, 0x1A, 0x24), (0x24, 0x24, 0x2E)
            FAN, CIRC = (0x53, 0xE0, 0xD3), (0xE0, 0xA5, 0x3F)
            FIL, OUTL = (0x9D, 0x4F, 0xEA), (0x8A, 0x8A, 0x9A)
            CLIP = (0x33, 0x33, 0x44)
            blend_pt = blend(blend((0, 0, 0), (255, 0, 0), 160), (0, 0, 255), 160)
            checks = [
                ("checkA", 4, 4, CHA), ("checkB", 12, 4, CHB),
                ("fan-h", 420, 240, FAN), ("fan-v", 320, 100, FAN),
                # the anti-aliased 1 px ring through the pixel's centre leaves
                # its outer corners uncovered: 254/255 of the circle colour
                ("circle-rim", 160, 168, CIRC, 2), ("circle-center", 160, 120, CHB),
                ("filled", 480, 120, FIL), ("filled-out", 480, 175, CHB),
                ("blend-stack", 300, 370, blend_pt),
                ("outline", 220, 300, OUTL),
                ("clip-inside", 65, 385, CLIP), ("clip-outside", 55, 385, CHA),
            ]
            check_pixels("x11 draw_primitives pixels", dump, checks)

        with scenario('anim_bounce'):
            # --- anim_bounce: 60 deterministic physics steps, then ball pixels
            dump = os.path.join(tmp, "anim.ppm")
            rc = subprocess.run([anim, "--backend", "x11", "--frames", "60",
                                 "--dump", dump], env=env).returncode
            report("x11 anim_bounce runs", rc == 0)
            balls = [
                dict(x=100, y=120, vx=5, vy=7, r=30, c=(0xE0, 0x53, 0x3F)),
                dict(x=500, y=90, vx=-6, vy=4, r=24, c=(0x3F, 0xD0, 0x68)),
                dict(x=300, y=300, vx=4, vy=-5, r=36, c=(0x4F, 0x9D, 0xEA)),
            ]
            for _ in range(60):
                for b in balls:
                    b["x"] += b["vx"]
                    b["y"] += b["vy"]
                    if b["x"] < b["r"]:
                        b["x"] = b["r"]
                        b["vx"] = -b["vx"]
                    if b["x"] > 640 - b["r"]:
                        b["x"] = 640 - b["r"]
                        b["vx"] = -b["vx"]
                    if b["y"] < b["r"]:
                        b["y"] = b["r"]
                        b["vy"] = -b["vy"]
                    if b["y"] > 480 - b["r"]:
                        b["y"] = 480 - b["r"]
                        b["vy"] = -b["vy"]
            checks = [(f"ball{i}", b["x"], b["y"], b["c"])
                     for i, b in enumerate(balls)]
            check_pixels("x11 anim_bounce physics", dump, checks)

        with scenario('x11 XIM (live server)'):
            # --- native XIM over XCB against a live IM server: the
            # fake server speaks the real protocol (XIM_SERVERS,
            # TRANSPORT, the _XIM_XCONNECT handshake, XIM packets);
            # xim_test focuses an entry (auto-enabling the input
            # method), types the scripted keys and reports every IME
            # event, the pass-through key and the final entry text
            server = os.path.join(BUILD, "clients", "xim_fake_server")
            probe = os.path.join(BUILD, "clients", "xim_test")
            srv = subprocess.Popen([server, "45"], env=env,
                                   stdout=subprocess.PIPE,
                                   stderr=subprocess.DEVNULL, text=True)
            try:
                import time as _t
                _t.sleep(0.7)
                r = subprocess.run([probe], env=env, capture_output=True,
                                   text=True, timeout=60)
                out = r.stdout
                for line in ("feedback: 1 2", "ime: preedit 'ni'", "ime: preedit 'nihao'",
                             "ime: preedit ''", "ime: commit 'nihao'",
                             "key: z", "entry: 'nihaoz'", "RESULT: PASS"):
                    if line not in out:
                        report("x11 XIM live: " + line, False, out)
                        break
                else:
                    report("x11 XIM live: preedit inline, cancellation, "
                           "commit, pass-through, entry text", True)
                # candidate positioning: the server's spot must sit
                # inside the entry rect xim_test reported
                import re as _re
                rect = _re.search(r"entry-rect: (\d+),(\d+) (\d+)x(\d+)",
                                  out)
            finally:
                srv.kill()
                srv_out = srv.stdout.read()
            spot = _re.search(r"server: spot (-?\d+),(-?\d+)", srv_out)
            if rect and spot:
                sx, sy = int(spot.group(1)), int(spot.group(2))
                x, y, w, h = (int(rect.group(i)) for i in (1, 2, 3, 4))
                report("x11 XIM live: candidate spot inside the entry",
                       x <= sx <= x + w and y <= sy <= y + h,
                       f"spot {sx},{sy} entry {x},{y} {w}x{h}")
            else:
                report("x11 XIM live: candidate spot inside the entry",
                       False, srv_out[:400])

        with scenario('cursor_demo'):
            # --- cursor_demo: zone grid renders; set_cursor smoke
            cursor = os.path.join(BUILD, "clients", "cursor_demo")
            dump = os.path.join(tmp, "cursor.ppm")
            rc = subprocess.run([cursor, "--backend", "x11", "--frames", "2",
                                 "--dump", dump], env=env).returncode
            report("x11 cursor_demo runs", rc == 0)
            # zone borders: the top-left cell's outline at the expected color
            DIMC = (0x50, 0x50, 0x64)
            checks = [("zone border", 4, 8, DIMC), ("gap between zones", 2, 2,
                                                     (0x12, 0x12, 0x1A))]
            check_pixels("x11 cursor_demo pixels", dump, checks)

        with scenario('cursor_demo driven by synthetic motion'):
            # --- cursor_demo driven by synthetic motion: the real X11
            # cursor-image path (theme image -> 1-bit shape/mask ->
            # XCreatePixmapCursor) executes, zone by zone
            icons = os.path.join(tmp, "icons")
            gen_cur = os.path.join(ROOT, "tests", "gen_cursor_theme.py")
            if subprocess.run([sys.executable, gen_cur, icons],
                               capture_output=True).returncode != 0:
                blocked("x11 cursor theme generation")
            helper_cur = os.path.join(BUILD, "x11_cursor_helper")
            hcc = subprocess.run(
                ["cc", *SAN_FLAGS, "-O2", os.path.join(ROOT, "tests", "x11_cursor_helper.c"),
                 "-lX11", "-o", helper_cur], capture_output=True, text=True)
            if hcc.returncode != 0:
                blocked("x11 cursor helper (compile)", hcc.stderr)
            out_path = os.path.join(tmp, "cursor_motion.out")
            cenv = dict(env, XCURSOR_PATH=icons, XCURSOR_THEME="FDKCursor",
                       XCURSOR_SIZE="24")
            with open(out_path, "w") as out:
                proc = subprocess.Popen([cursor, "--backend", "x11"],
                                        env=cenv, stdout=out)
                time.sleep(1.0)  # wait for the window to map
                # zone centers of the 3x4 grid (default, none, text, wait,
                # resize ns)
                for cx, cy in [(106, 60), (319, 60), (532, 60), (532, 180),
                               (319, 300)]:
                    subprocess.run([helper_cur, "FDK cursors", str(cx), str(cy)],
                                   env=env, capture_output=True)
                time.sleep(0.3)
                proc.terminate()
                proc.wait(timeout=5)
            got = open(out_path).read()
            want = ["cursor: default", "cursor: none", "cursor: text",
                    "cursor: wait", "cursor: resize ns"]
            missing = [w for w in want if w not in got]
            ok = not missing
            report("x11 cursor_demo theme images under motion", ok,
                          f"missing: {missing}")

        with scenario('widget_gallery'):
            # --- widget_gallery: retained tree, layout, damage redraw
            gallery = os.path.join(BUILD, "examples", "widget_gallery")
            dump = os.path.join(tmp, "gallery.ppm")
            # Read the laid-out rects back
            # (FDK_WIDGET_DEBUG prints them after the first frame) and
            # sample inside them
            genv = dict(env, FDK_WIDGET_DEBUG="1")
            proc = subprocess.run([gallery, "--backend", "x11", "--frames", "2",
                                   "--dump", dump],
                                  env=genv, capture_output=True, text=True)
            report("x11 widget_gallery runs",
                                                  proc.returncode == 0)
            rects = {}
            for line in proc.stdout.splitlines():
                parts = line.split()
                if len(parts) == 4 and parts[0] == "rect":
                    x, y = parts[2].split(",")
                    rects[parts[1]] = (int(x), int(y), int(parts[3].split("x")[0]),
                                       int(parts[3].split("x")[1]))
            need = ("b1", "b2", "entry", "cb")
            if not all(k in rects for k in need):
                blocked("x11 widget_gallery rect dump",
                              proc.stdout[-200:])
            cx = lambda k: rects[k][0] + rects[k][2] // 2
            cy = lambda k: rects[k][1] + rects[k][3] // 2
            # sample the fill beside the text (left of the text inset):
            # center hits glyph ink now that baselines sit correctly
            fill_x = lambda k: rects[k][0] + 3
            WBGC = (0x1C, 0x1C, 0x28)
            BRDC = (0x50, 0x50, 0x64)
            WINBG = (0x12, 0x12, 0x1A)
            checks = [
                ("hello button fill", fill_x("b1"), cy("b1"), WBGC),
                ("world button fill", fill_x("b2"), cy("b2"), WBGC),
                ("entry fill", fill_x("entry"), cy("entry"), WBGC),
                ("entry border", rects["entry"][0], cy("entry"), BRDC),
                ("window background", 250, 250, WINBG),
            ]
            check_pixels("x11 widget_gallery pixels (layout + paint)",
                                dump, checks)

        with scenario('widget theming'):
            # --- widget theming: a .fdktheme overrides the default colors
            theme = os.path.join(tmp, "test.fdktheme")
            with open(theme, "w") as f:
                f.write("window_bg = #101010\nwidget_bg = #0000c8\n"
                        "accent = #e03030\n")
            dump2 = os.path.join(tmp, "gallery_theme.ppm")
            tenv = dict(env, FDK_THEME=theme)
            rc = subprocess.run([gallery, "--backend", "x11", "--frames", "2",
                                 "--dump", dump2],
                                env=tenv).returncode
            report("x11 widget_gallery themed runs", rc == 0)
            checks = [
                ("themed button fill", fill_x("b1"), cy("b1"),
                 (0x00, 0x00, 0xC8)),
                ("themed window bg", 250, 250, (0x10, 0x10, 0x10)),
            ]
            check_pixels("x11 widget_gallery .fdktheme colors",
                                dump2, checks)

        with scenario('hover highlight'):
            # --- hover highlight: a real visible hover state (a +10 step
            # once read as "no hover highlight"); motion over a button must
            # leave it filled with the hover color in the exit dump (fixture
            # font layout: b1 starts at (12,49), the fill left of its text)
            hov_helper = os.path.join(BUILD, "x11_cursor_helper")
            hov_dump = os.path.join(tmp, "gallery_hover.ppm")
            with open(hov_dump, "w") as devnull:
                proc = subprocess.Popen(
                    [gallery, "--backend", "x11", "--frames", "150",
                     "--dump", hov_dump],
                    env=env, stdout=devnull, stderr=devnull)
                time.sleep(1.0)
                subprocess.run([hov_helper, "FDK widget gallery", "45", "65"],
                               env=env, capture_output=True)
                proc.wait(timeout=30)
            report("x11 gallery hover run",
                          proc.returncode == 0)
            hover_ok = False
            try:
                with open(hov_dump, "rb") as f:
                    assert f.readline().strip() == b"P6"
                    line = f.readline()
                    while line.startswith(b"#"):
                        line = f.readline()
                    ww, hh = map(int, line.split())
                    assert f.readline().strip() == b"255"
                    data = f.read(ww * hh * 3)

                def hpx(x, y):
                    o = (y * ww + x) * 3
                    return (data[o], data[o + 1], data[o + 2])

                # the fill left of b1's text at its vertical center
                hover_ok = hpx(15, 65) == (0x34, 0x34, 0x4A)
                detail = f"b1 fill {hpx(15, 65)}"
            except Exception as e:  # noqa: BLE001
                detail = str(e)
            report("x11 gallery hover fill (visible hover state)",
                          hover_ok, detail)

        with scenario('wheel on X11'):
            # --- wheel on X11: two notches over the list must scroll it
            # (not click it — wheel-as-clicks once selected rows)
            tprev2 = os.path.join(BUILD, "examples", "theme_preview")
            out_path = os.path.join(tmp, "tprev_wheel.out")
            # gen font: the row geometry is font-dependent; with it the
            # list sits at (12,96) with 32px rows (same as the mock's
            # wheel scenario), so (97,155) is row 1 before, row 3 after
            # two notches
            wfontdir = os.path.join(tmp, "wfonts")
            os.makedirs(wfontdir, exist_ok=True)
            wgen = subprocess.run(
                [sys.executable, os.path.join(ROOT, "tests",
                                             "gen_test_font.py"),
                 os.path.join(wfontdir, "z-good.ttf"), "DejaVu Sans",
                 "Regular"], capture_output=True)
            if wgen.returncode != 0:
                blocked("x11 wheel test (gen font)",
                              wgen.stderr.decode())
            wenv = dict(env, X11_CLICK="1",
                       X11_WHEEL="2", FDK_FONT_PATH=wfontdir)
            with open(out_path, "w") as out:
                proc = subprocess.Popen([tprev2, "--backend", "x11",
                                         "--frames", "200"],
                                        env=wenv, stdout=out)
                time.sleep(1.0)
                subprocess.run([hov_helper, "FDK theme preview", "97",
                                "155"], env=wenv, capture_output=True)
                proc.wait(timeout=30)
            got = open(out_path).read()
            ok = ("select: widget_bg_active" in got
                  and "select: widget_bg\n" not in got)
            report("x11 theme_preview wheel scroll (no clicks)",
                          ok and proc.returncode == 0, got[-200:])

        with scenario('window resize'):
            # --- window resize: a resizable window must reflow (FILL root:
            # the text view stretches, the window background stays at the
            # margins)
            rsz_dump = os.path.join(tmp, "tprev_resize.ppm")
            rsz_env = dict(env, FDK_FONT_PATH=wfontdir)
            proc = subprocess.Popen([tprev2, "--backend", "x11", "--frames",
                                     "260", "--dump", rsz_dump],
                                    env=rsz_env,
                                    stdout=subprocess.DEVNULL)
            time.sleep(1.0)
            subprocess.run([hov_helper, "FDK theme preview", "200", "300"],
                           env=dict(rsz_env, X11_RESIZE="700x640"),
                           capture_output=True)
            proc.wait(timeout=30)
            try:
                with open(rsz_dump, "rb") as f:
                    assert f.readline().strip() == b"P6"
                    line = f.readline()
                    while line.startswith(b"#"):
                        line = f.readline()
                    ww, hh = map(int, line.split())
                    assert f.readline().strip() == b"255"
                    data = f.read(ww * hh * 3)

                def rpx(x, y):
                    o = (y * ww + x) * 3
                    return (data[o], data[o + 1], data[o + 2])

                ok = (ww == 700 and hh == 640
                      and rpx(600, 300) == (0x1C, 0x1C, 0x28)  # tview fill
                      and rpx(695, 300) == (0x12, 0x12, 0x1A))  # margin
                detail = (f"{ww}x{hh}, tview {rpx(600, 300)}, "
                          f"margin {rpx(695, 300)}")
            except Exception as e:  # noqa: BLE001
                ok = False
                detail = str(e)
            report(f"x11 theme_preview resize reflow ({detail})", ok)

        with scenario('RTL rendering in widgets'):
            # --- RTL rendering in widgets (Phase 4): wheel the list to its
            # bottom (25 rows -> 25 notches) and the Hebrew row's band must
            # render ink (the reorder itself is unit-tested; here it goes
            # through the widget paint path with a fixture font)
            rtl_dump = os.path.join(tmp, "tprev_rtl.ppm")
            rtl_env = dict(env, X11_WHEEL="25")
            proc = subprocess.Popen([tprev2, "--backend", "x11", "--frames",
                                     "300", "--dump", rtl_dump],
                                    env=rtl_env, stdout=subprocess.DEVNULL)
            time.sleep(1.0)
            subprocess.run([hov_helper, "FDK theme preview", "97", "120"],
                           env=rtl_env, capture_output=True)
            proc.wait(timeout=30)
            ink = 0
            try:
                with open(rtl_dump, "rb") as f:
                    assert f.readline().strip() == b"P6"
                    line = f.readline()
                    while line.startswith(b"#"):
                        line = f.readline()
                    ww, hh = map(int, line.split())
                    assert f.readline().strip() == b"255"
                    data = f.read(ww * hh * 3)
                # the last list row's band (fixture layout: 25 rows,
                # scrolled to the bottom): TEXT pixels only — the row fill
                # (widget_bg) and window bg do not count as ink
                def rtl_px(x, y):
                    o = (y * ww + x) * 3
                    return (data[o], data[o + 1], data[o + 2])

                ink = sum(
                    1 for y in range(200, 240, 2) for x in range(16, 178, 2)
                    if rtl_px(x, y) != (0x12, 0x12, 0x1A)
                    and rtl_px(x, y) != (0x1C, 0x1C, 0x28))
            except Exception:  # noqa: BLE001
                ink = 0
            report(
                    f"x11 theme_preview RTL row renders after full wheel "
                    f"scroll ({ink} ink px)", ink > 60)

        with scenario('calculator'):
            # --- calculator: grid keypad renders; scale grows the metrics
            calc = os.path.join(BUILD, "examples", "calculator")
            dump = os.path.join(tmp, "calc.ppm")
            cenv = dict(env, FDK_WIDGET_DEBUG="1")
            proc = subprocess.run([calc, "--backend", "x11", "--frames", "2",
                                   "--dump", dump],
                                  env=cenv, capture_output=True, text=True)
            report("x11 calculator runs",
                                                  proc.returncode == 0)
            rects = {}
            for line in proc.stdout.splitlines():
                parts = line.split()
                if len(parts) == 4 and parts[0] == "rect":
                    x, y = parts[2].split(",")
                    rects[parts[1]] = (int(x), int(y),
                                       int(parts[3].split("x")[0]),
                                       int(parts[3].split("x")[1]))
            need = ("display", "key0", "key3", "key15")
            if not all(k in rects for k in need):
                blocked("x11 calculator rect dump",
                              proc.stdout[-200:])
            WBGC = (0x1C, 0x1C, 0x28)
            WINBG = (0x12, 0x12, 0x1A)
            checks = [
                # the display is a label (no fill, text only): its content
                # is pixel-verified by the mock-compositor calculator run
                ("calc key0 fill", rects["key0"][0] + 3,
                 rects["key0"][1] + rects["key0"][3] // 2, WBGC),
                ("calc key15 fill", rects["key15"][0] + 3,
                 rects["key15"][1] + rects["key15"][3] // 2, WBGC),
                ("calc display band is window bg (label)",
                 rects["display"][0] + rects["display"][2] - 6,
                 rects["display"][1] + rects["display"][3] // 2, WINBG),
                ("calc window bg", 285, 4, WINBG),
            ]
            check_pixels("x11 calculator pixels (grid layout)", dump,
                                checks)

            # metric scale: 1.5x grows the natural-sized widgets (the
            # calculator's rects are clamped by its fixed window and sizes)
            gproc = subprocess.run([gallery, "--backend", "x11", "--frames",
                                    "2"],
                                   env=dict(env, FDK_WIDGET_DEBUG="1",
                                            FDK_WIDGET_SCALE="1.5"),
                                   capture_output=True, text=True)
            grects = {}
            for line in gproc.stdout.splitlines():
                parts = line.split()
                if len(parts) == 4 and parts[0] == "rect":
                    x, y = parts[2].split(",")
                    grects[parts[1]] = (int(x), int(y),
                                       int(parts[3].split("x")[0]),
                                       int(parts[3].split("x")[1]))
            bproc = subprocess.run([gallery, "--backend", "x11", "--frames",
                                    "2"],
                                    env=dict(env, FDK_WIDGET_DEBUG="1"),
                                    capture_output=True, text=True)
            brects = {}
            for line in bproc.stdout.splitlines():
                parts = line.split()
                if len(parts) == 4 and parts[0] == "rect":
                    x, y = parts[2].split(",")
                    brects[parts[1]] = (int(x), int(y),
                                       int(parts[3].split("x")[0]),
                                       int(parts[3].split("x")[1]))
            grew = all(k in grects and k in brects
                       and grects[k][2] > brects[k][2] + 8
                       and grects[k][3] > brects[k][3] + 4
                       for k in ("b1", "entry", "cb", "title"))
            report("x11 widget metric scale (1.5x grows natural sizes)",
                          grew and gproc.returncode == 0, gproc.stdout[-200:])

        with scenario('theme_preview'):
            # --- theme_preview: list + scrollbar + text view + hidden popup
            tprev = os.path.join(BUILD, "examples", "theme_preview")
            dump = os.path.join(tmp, "tprev.ppm")
            proc = subprocess.run([tprev, "--backend", "x11", "--frames", "2",
                                   "--dump", dump],
                                  env=dict(env, FDK_WIDGET_DEBUG="1"),
                                  capture_output=True, text=True)
            report("x11 theme_preview runs",
                                                  proc.returncode == 0)
            trects = {}
            for line in proc.stdout.splitlines():
                parts = line.split()
                if len(parts) == 4 and parts[0] == "rect":
                    x, y = parts[2].split(",")
                    trects[parts[1]] = (int(x), int(y),
                                       int(parts[3].split("x")[0]),
                                       int(parts[3].split("x")[1]))
            if not all(k in trects for k in ("list", "sbar", "tview")):
                blocked("x11 theme_preview rect dump",
                              proc.stdout[-200:])
            checks = [
                ("list fill", trects["list"][0] + trects["list"][2] // 2,
                 trects["list"][1] + trects["list"][3] // 2, WBGC),
                ("scrollbar fill", trects["sbar"][0] + trects["sbar"][2] // 2,
                 trects["sbar"][1] + trects["sbar"][3] // 2, WBGC),
            ]
            check_pixels("x11 theme_preview pixels (list, scrollbar)",
                                dump, checks)

        with scenario('cursor bitmap packing round-trip'):
            # --- cursor bitmap packing round-trip: the themed-cursor bug
            # class (a stride mistake made real cursors render as a black
            # box) verified on the live server, per pixel
            bmp_test = os.path.join(BUILD, "x11_cursor_bitmap_test")
            bcc = subprocess.run(
                ["cc", *SAN_FLAGS, "-O2", f"-I{os.path.join(ROOT, 'include')}",
                 os.path.join(ROOT, "tests",
                                                  "x11_cursor_bitmap_test.c"),
                 os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-lm", "-o",
                 bmp_test], capture_output=True, text=True)
            if bcc.returncode != 0:
                blocked("x11 cursor bitmap test (compile)",
                              bcc.stderr)
            rc = subprocess.run([bmp_test], env=env, capture_output=True,
                                text=True)
            report("x11 cursor bitmap packing (readback per pixel)",
                          rc.returncode == 0, rc.stdout + rc.stderr)

        with scenario('events_probe driven by the X11 helper'):
            # --- events_probe driven by the X11 helper: resize + WM delete
            helper = os.path.join(BUILD, "x11_helper")
            hcc = subprocess.run(
                ["cc", *SAN_FLAGS, "-O2", os.path.join(ROOT, "tests", "x11_helper.c"),
                 "-lX11", "-o", helper], capture_output=True, text=True)
            if hcc.returncode != 0:
                blocked("x11 helper (compile)", hcc.stderr)
            probe = subprocess.Popen([events, "--backend", "x11",
                                      "--wait-close"], env=env,
                                     stdout=subprocess.PIPE, text=True)
            time.sleep(1.5)
            subprocess.run([helper, "FDK events", "800", "600"], env=env)
            try:
                out, _ = probe.communicate(timeout=20)
            except subprocess.TimeoutExpired:
                probe.kill()
                out, _ = probe.communicate()
                blocked("x11 events_probe + helper", "timed out")
            rc = probe.returncode
            ok = (rc == 0 and "event=WINDOW_RESIZE width=800 height=600" in out
                  and "event=WINDOW_CLOSE" in out and "backend: x11" in out)
            report("x11 events_probe (resize+close)", ok,
                          f"rc={rc}, output: {out!r}")

        with scenario('IME'):
            # --- IME: the built-in compose engine drives dead keys + a
            # Multi_key sequence through the full X11 stack
            ctest = os.path.join(BUILD, "compose_test")
            ccc = subprocess.run(
                ["cc", *SAN_FLAGS, "-O2", f"-I{os.path.join(ROOT, 'include')}",
                 os.path.join(ROOT, "tests", "compose_test.c"),
                 os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-o",
                 ctest], capture_output=True, text=True)
            if ccc.returncode != 0:
                blocked("compose test (compile)", ccc.stderr)
            cdir = os.path.join(tmp, "compose")
            os.makedirs(cdir, exist_ok=True)
            rc = subprocess.run([ctest], env={**env, "TESTDIR": cdir},
                                capture_output=True, text=True)
            report("compose engine (dead keys, Multi_key, resets)",
                          rc.returncode == 0, rc.stdout + rc.stderr)

            ime = subprocess.Popen(
                [os.path.join(BUILD, "clients", "ime_test"), "--frames", "500"],
                env=env, stdout=subprocess.PIPE, text=True)
            time.sleep(1.2)
            subprocess.run([helper, "--keys", "FDK ime test", "dead_acute", "e"],
                           env=env, capture_output=True)
            time.sleep(0.6)
            subprocess.run([helper, "--keys", "FDK ime test", "Multi_key", "a",
                           "e"], env=env, capture_output=True)
            try:
                out, _ = ime.communicate(timeout=15)
            except subprocess.TimeoutExpired:
                ime.kill()
                out, _ = ime.communicate()
                blocked("x11 ime_test", "timed out")
            ok = (ime.returncode == 0 and "edit: \u00e9" in out
                  and "edit: \u00e9\u00e6" in out)
            report("x11 IME: dead_acute e -> \u00e9, Multi_key a e -> "
                          "\u00e6 (end to end)", ok,
                          f"rc={ime.returncode}, output: {out!r}")

        with scenario('a11y'):
            # --- a11y: the accessibility outline + keyboard navigation
            # driven end to end (TAB cycling, ENTER/SPACE activation,
            # list arrows) through real key events
            a11y = subprocess.Popen(
                [os.path.join(BUILD, "clients", "a11y_outline")],
                env=env, stdout=subprocess.PIPE, text=True)
            time.sleep(1.2)
            keys = ["Tab", "Tab", "Return", "Tab", "Tab", "space", "Tab",
                    "Tab", "Tab", "Tab", "Escape"]
            subprocess.run([helper, "--keys", "FDK a11y outline"] + keys,
                           env=env, capture_output=True)
            try:
                out, _ = a11y.communicate(timeout=15)
            except subprocess.TimeoutExpired:
                a11y.kill()
                out, _ = a11y.communicate()
                blocked("x11 a11y_outline", "timed out")
            expected = [
                "outline:   entry ''",
                "outline:   button 'OK'",
                "outline:   checkbox 'Remember me'",
                "focus: entry ''",
                "focus: button 'OK'",
                "click: 'OK'",
                "focus: button 'Cancel'",
                "focus: checkbox 'Remember me'",
                "check: 'Remember me' 1",
                "focus: radio 'Low'",
                "focus: radio 'High'",
                "focus: list ''",
            ]
            missing = [l for l in expected if l not in out]
            ok = a11y.returncode == 0 and not missing
            report("x11 a11y: outline + TAB cycle + ENTER/SPACE "
                          "activate", ok,
                          f"rc={a11y.returncode}, missing={missing}")

        with scenario('async'):
            # --- async: jobs, timers, the wake pipe and the tick through the X11 pump
            exe = build_async_test()
            if exe:
                run_async_test(
                    exe, env, "x11 async (jobs, timers, wake fd, tick on idle callbacks)")
            else:
                blocked("async unit test (compile)")

        with scenario('async_demo'):
            # --- async_demo: no input at all — a 16 ms timer's ticks draw
            # the frames and end the run at 30 of them; the worker's job
            # result is on the canvas (its dot turned green)
            demo = os.path.join(BUILD, "examples", "async_demo")
            dump = os.path.join(tmp, "async_demo.ppm")
            dproc = subprocess.run([demo, "--backend", "x11", "--frames", "30",
                                    "--dump", dump], env=env, capture_output=True,
                                   text=True, timeout=60)
            m_ticks = re.search(r"async: ticks (\d+)", dproc.stdout)
            m_knob = re.search(r"knob (\d+) (\d+)", dproc.stdout)
            ok_demo = (dproc.returncode == 0 and m_ticks
                       and int(m_ticks.group(1)) == 30 and m_knob is not None
                       and "148933 primes below 2000000" in dproc.stdout
                       and "job done" in dproc.stdout)
            report("x11 async_demo runs (30 timer ticks, no input, job done)",
                         ok_demo, dproc.stdout + dproc.stderr)
            kx, ky = int(m_knob.group(1)), int(m_knob.group(2))
            check_pixels("x11 async_demo pixels (knob at its tick, job dot green)",
                                dump, [("knob", kx, ky, (0x53, 0xE0, 0xD3)),
                                       ("job dot", 32, 200, (0x3F, 0xD0, 0x68))])

        with scenario('perf_flood'):
            # --- perf_flood: the Phase 5 kernels + damage numbers. The
            # dispatch name is whatever the CPU has; the quiet frame sends
            # the same as the frame before it (a present with no damage
            # updates last_present_pixels with nothing — it keeps the
            # previous frame's number, which is the point: nothing went out)
            pflood = os.path.join(BUILD, "clients", "perf_flood")
            rc = subprocess.run([pflood, "--backend", "x11", "--frames", "1"],
                                env=env, capture_output=True, text=True,
                                timeout=60)
            out = rc.stdout + rc.stderr
            m_cpu = re.search(r"perf: cpu=(\S+)", out)
            m_fill = re.search(r"fill=(\d+) Mpix/s", out)
            m_quiet = re.search(r"perf: last_present_pixels=(\d+) quiet=(\d+)", out)
            ok = (rc.returncode == 0 and m_cpu and m_fill and m_quiet
                  and m_cpu.group(1) in ("scalar", "sse2", "avx2", "neon")
                  and int(m_fill.group(1)) > 100
                  and m_quiet.group(1) == m_quiet.group(2))
            report(f"x11 perf_flood (cpu={m_cpu.group(1) if m_cpu else '?'}, "
                          f"fill={m_fill.group(1) if m_fill else '?'} Mpix/s, "
                          "quiet sends nothing)", ok, out[:300])

        with scenario('perf_anim'):
            # --- perf_anim: moving balls repaint a fraction of the window
            panim = os.path.join(BUILD, "clients", "perf_anim")
            rc = subprocess.run([panim, "--backend", "x11", "--frames", "90"],
                                env=env, capture_output=True, text=True,
                                timeout=60)
            out = rc.stdout + rc.stderr
            m_avg = re.search(r"avg_sent=(\d+) px of (\d+) \((\S+)%\)", out)
            m_frames = re.search(r"anim frames=(\d+) ", out)
            ok = (rc.returncode == 0 and m_avg and m_frames
                  and int(m_frames.group(1)) == 90
                  and float(m_avg.group(3)) < 30.0)
            detail = (f"avg {m_avg.group(3)}% of the window"
                      if m_avg else out[:300])
            report("x11 perf_anim (moving balls: damage stays small)",
                          ok, detail)

        with scenario('perf_canvas'):
            # --- perf_canvas: the immediate-mode canvas under fourteen
            # representative workloads (rectangles, blend modes, clipping,
            # a long path, a stroke, repeated boxes, text, a scaled image,
            # a gradient, a shadow, a layer at half opacity, half-opacity
            # draws), each on a fresh 800x600 canvas with a fixed seed, one
            # warm-up and five measured passes; the medians go into the
            # log, the check is that every workload ran
            pcanvas = os.path.join(BUILD, "clients", "perf_canvas")
            rc = subprocess.run([pcanvas], env=env, capture_output=True,
                                text=True, timeout=600)
            lines = [l for l in rc.stdout.splitlines() if l.startswith("perf: canvas")]
            medians = re.findall(r"perf: canvas (\S+) passes=5 median=(\S+) ms", rc.stdout)
            ok = (rc.returncode == 0 and len(medians) == 14
                  and all(float(m[1]) > 0 for m in medians))
            report("x11 perf_canvas (fourteen canvas workloads measured)",
                   ok, " ".join(f"{m[0]}={m[1]}ms" for m in medians) if ok
                   else (rc.stdout + rc.stderr)[-300:])

        with scenario('system theme'):
            # --- system theme: the EWMH color-scheme property on the root
            # (planted through Xlib directly — the sandbox has no xprop)
            theme_dbg = os.path.join(BUILD, "theme_dbg")
            if not os.path.exists(theme_dbg):
                fcc = subprocess.run(
                    ["cc", *SAN_FLAGS, "-O2", f"-I{os.path.join(ROOT, 'include')}",
                     os.path.join(ROOT, "scripts", "theme_dbg.c"),
                     os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-lm",
                     "-o", theme_dbg], capture_output=True, text=True)
                if fcc.returncode != 0:
                    blocked("theme probe (compile)", fcc.stderr)
            r1 = subprocess.run([theme_dbg, "", "unknown"], env=env,
                                capture_output=True, text=True).stdout
            r2 = subprocess.run([theme_dbg, "set-dark", "dark"], env=env,
                                capture_output=True, text=True).stdout
            r3 = subprocess.run([theme_dbg, "set-light", "light"], env=env,
                                capture_output=True, text=True).stdout
            ok = all("theme check: PASS" in r for r in (r1, r2, r3))
            report("x11 system theme (root _NET_WM_COLOR_SCHEME "
                          "-> dark/light/unknown)", ok, r1 + r2 + r3)

        # --- text: deterministic glyphs from the generated test font
        with scenario("X11 text"):
            suite_x11_text(env, tmp)
    finally:
        xvfb.terminate()
        try:
            xvfb.wait(timeout=5)
        except subprocess.TimeoutExpired:
            xvfb.kill()
    return True


def suite_x11_text(env, tmp):
    """Phase 2 text: the self-generated test font makes pixels exact."""
    gen = os.path.join(ROOT, "tests", "gen_test_font.py")
    fontdir = os.path.join(tmp, "fonts")
    os.makedirs(fontdir, exist_ok=True)
    ttf = os.path.join(fontdir, "fdktest.ttf")
    if subprocess.run([sys.executable, gen, ttf],
                      capture_output=True).returncode != 0:
        blocked("generate test font")

    with scenario('discovery through FDK_FONT_PATH + enumeration output'):
        # discovery through FDK_FONT_PATH + enumeration output
        from gen_test_font import build
        many = os.path.join(tmp, "many")
        os.mkdir(many)
        for i in range(210):
            with open(os.path.join(many, f"{i}.ttf"), "wb") as file:
                file.write(build(f"AAA Sans {i:03d}"))
        tenv = dict(env, FDK_FONT_PATH=many + os.pathsep + fontdir)
        fonts = os.path.join(BUILD, "examples", "font_browser")
        proc = subprocess.run([fonts, "--backend", "x11", "--frames", "2"],
                              env=tenv, capture_output=True, text=True)
        lines = [l for l in proc.stdout.splitlines() if l.strip()]
        # FDK_FONT_PATH dirs are searched: the test font must be listed
        # (the list is sorted by family/style; picking priority is verified
        # by the default-font picker test below)
        ok = (proc.returncode == 0 and lines and lines[0].startswith("fonts: ")
              and "211 faces" in lines[0] and len([row for row in lines if " | " in row]) == 211
              and any("FDK Test" in l for l in lines[210:]))
        report("text font discovery (FDK_FONT_PATH priority)", ok,
                      f"rc={proc.returncode}, output: {proc.stdout[:300]!r}")

    with scenario('text rendering, pixel-exact with the test font'):
        # text rendering, pixel-exact with the test font (scale 1.0 at 100px)
        text = os.path.join(BUILD, "examples", "text_hello")
        dump = os.path.join(tmp, "text.ppm")
        proc = subprocess.run([text, "--backend", "x11", "--font", ttf,
                               "--frames", "3", "--dump", dump],
                              env=env, capture_output=True, text=True)
        report("text_hello runs", proc.returncode == 0,
                                              proc.stdout + proc.stderr)
        BG = (0x14, 0x14, 0x20)
        ACCENT = (0x53, 0xE0, 0xD3)
        FG = (0xE8, 0xE8, 0xF0)
        # marker geometry: pen 16, baselines 320 ("ABC") and 430 ("AC"); at
        # scale 1.0 ink boxes are exact pixel ranges (see gen_test_font.py)
        checks = [
            ("A ink", 46, 270, ACCENT), ("left of A", 25, 270, BG),
            ("gap A-B", 76, 270, BG), ("B triangle", 116, 285, ACCENT),
            ("C ring left", 166, 270, ACCENT), ("C hole", 186, 280, BG),
            ("C ring right", 210, 280, ACCENT),
            ("AC A ink", 46, 390, FG),
            ("kerned C ring", 86, 390, FG),  # BG here would mean kerning is off
            ("kerned C hole", 106, 390, BG),
            ("C right edge+1", 136, 390, BG),
        ]
        check_pixels("text_hello glyph pixels", dump, checks)

    with scenario('antialiasing'):
        # antialiasing: 16x vertical supersampling must leave many
        # distinct coverage shades on glyph edges (4x once left ~14
        # shades — visibly banded, "letters look pixelated"; binary
        # rendering would leave ~2)
        aa_dump = os.path.join(tmp, "aa.ppm")
        subprocess.run([text, "--backend", "x11", "--font", ttf,
                       "--frames", "2", "--dump", aa_dump],
                      env=env, capture_output=True, text=True)
        shades = 0
        try:
            with open(aa_dump, "rb") as f:
                assert f.readline().strip() == b"P6"
                line = f.readline()
                while line.startswith(b"#"):
                    line = f.readline()
                ww, hh = map(int, line.split())
                assert f.readline().strip() == b"255"
                data = f.read(ww * hh * 3)
            seen = set()
            for o in range(0, len(data), 3):
                px_ = (data[o], data[o + 1], data[o + 2])
                if px_ not in (BG, ACCENT, FG):
                    seen.add(px_)
            shades = len(seen)
        except Exception:  # noqa: BLE001
            shades = 0
        report(
                f"text antialiasing shades on glyph edges ({shades} > 40)",
                shades > 40)

    with scenario('default-font picker'):
        # default-font picker: a symbols-named font placed FIRST must never
        # be picked; the well-known family must win even from a later slot
        trap = os.path.join(fontdir, "trap")
        os.makedirs(trap, exist_ok=True)
        subprocess.run([sys.executable, gen, os.path.join(trap, "a-trap.ttf"),
                        "Aardvark Symbols", "Regular"], check=True,
                       capture_output=True)
        good = os.path.join(fontdir, "good")
        os.makedirs(good, exist_ok=True)
        # same family, non-regular face first in directory order: the picker
        # must still choose the Regular face (OS/2 weight + fsSelection)
        subprocess.run([sys.executable, gen, os.path.join(good, "b-bold.ttf"),
                        "DejaVu Sans", "Bold Italic"], check=True,
                       capture_output=True)
        subprocess.run([sys.executable, gen, os.path.join(good, "z-good.ttf"),
                        "DejaVu Sans", "Regular"], check=True,
                       capture_output=True)
        penv = dict(env, FDK_FONT_PATH=fontdir, FDK_NO_SYSTEM_FONTS="1")
        proc = subprocess.run([text, "--backend", "x11", "--frames", "2"],
                              env=penv, capture_output=True, text=True)
        picked = next((l for l in proc.stdout.splitlines()
                       if l.startswith("font: ")), "")
        ok = (proc.returncode == 0 and "DejaVu Sans Regular" in picked
              and "Aardvark" not in picked)
        report("default font picks the Regular face, never symbols",
                      ok, f"picked: {picked!r} rc={proc.returncode}")

    with scenario('line spacing'):
        # line spacing: with the generated font (asc 26 desc 6 line 38 at
        # 32px) the four text lines must be fully separated bands
        genpath = os.path.join(fontdir, "fdktest.ttf")
        subprocess.run([sys.executable, gen, genpath, "FDK Test", "Regular"],
                       check=True, capture_output=True)
        dump = os.path.join(tmp, "text_lines.ppm")
        proc = subprocess.run(
            [text, "--backend", "x11", "--font", genpath, "--size", "32",
             "--frames", "2", "--dump", dump],
            env=env, capture_output=True, text=True)
        line1 = next((l for l in proc.stdout.splitlines()
                      if l.startswith("font: ")), "")
        ok = proc.returncode == 0 and "line 38" in line1
        if ok:
            asc, desc, lh = 26, 6, 38
            base = 60 + 3 * lh  # baselines: 60, 98, 136, 174
            bg = (0x14, 0x14, 0x20)
            w, h, px = load_ppm(dump)
            bands = []
            in_band = False
            for y in range(20, base + desc + 2):
                n = sum(1 for x in range(24, 600)
                        if pix(px, w, x, y) != bg)
                if n and not in_band:
                    start, in_band = y, True
                elif not n and in_band:
                    bands.append((start, y - 1))
                    in_band = False
            if in_band:
                bands.append((start, base + desc + 1))
            # four text bands now — the guide lines are gone from the
            # default render (title, pangram, UTF-8, Hxpg)
            ok = len(bands) == 4 and all(
                bands[i + 1][0] > bands[i][1] for i in range(len(bands) - 1))
        report("text_hello line pitch = line height",
                      ok, f"stdout: {line1!r}")

    with scenario('guide lines'):
        # guide lines: off by default; with FDK_DEBUG_METRICS=1 they are
        # 1px ticks in the left margin (x <= 18, text starts at 24) —
        # guide pixels must never fall inside the glyph ink area
        dim = (0x50, 0x50, 0x64)
        w, h, px = load_ppm(dump)
        def dim_pixels(x0, x1, y0, y1):
            return sum(1 for y in range(y0, y1)
                       for x in range(x0, x1)
                       if pix(px, w, x, y) == dim)
        asc, desc, lh = 26, 6, 38
        base = 60 + 3 * lh
        ok = (dim_pixels(0, 600, 20, base + desc + 2) == 0
              and dim_pixels(0, 600, 300, 470) == 0)
        report("text_hello guide lines off by default", ok)

        dump_dbg = os.path.join(tmp, "text_lines_dbg.ppm")
        denv = dict(env, FDK_DEBUG_METRICS="1")
        proc = subprocess.run(
            [text, "--backend", "x11", "--font", genpath, "--size", "32",
             "--frames", "2", "--dump", dump_dbg],
            env=denv, capture_output=True, text=True)
        ok = proc.returncode == 0
        if ok:
            w, h, px = load_ppm(dump_dbg)
            ticks = (pix(px, w, 10, base - asc) == dim
                     and pix(px, w, 10, base) == dim
                     and pix(px, w, 10, base + desc) == dim
                     and pix(px, w, 10, 320) == dim
                     and pix(px, w, 10, 430) == dim)
            # ticks stay in the margin; nothing guide-colored over glyphs
            # (the marker baselines 320/430; the "advance" readout at
            # x=300 is text, not a guide, and sits outside these bands)
            over_text = (dim_pixels(20, 600, base - asc - 1, base + desc + 2)
                         + dim_pixels(20, 600, 316, 325)
                         + dim_pixels(20, 600, 426, 435))
            ok = ticks and over_text == 0
        report("text_hello FDK_DEBUG_METRICS=1: margin ticks, "
                      "never over glyphs", ok, f"rc={proc.returncode}")

    with scenario('font_browser'):
        # font_browser: fixed columns must never overlap — the gutters
        # between columns and the right margin stay pure background
        browser = os.path.join(BUILD, "examples", "font_browser")
        dump = os.path.join(tmp, "browser.ppm")
        proc = subprocess.run(
            [browser, "--backend", "x11", "--frames", "2", "--dump", dump],
            env=penv, capture_output=True, text=True)
        ok = proc.returncode == 0
        if ok:
            w, h, px = load_ppm(dump)
            bbg = (0x12, 0x12, 0x1A)
            # family col 20..269, style 276..446, path 456..w-16
            for gx in (272, 450, 452):
                if any(pix(px, w, gx, y) != bbg for y in range(80, 560)):
                    ok = False
                    break
            for gx in (890, 895):
                if any(pix(px, w, gx, y) != bbg for y in range(20, 620)):
                    ok = False
                    break
            ok = ok and "faces" in proc.stdout
        report("font_browser columns do not overlap, paths truncated",
                      ok, proc.stdout[:200])

    with scenario("fixture default"):
        proc = subprocess.run([text, "--backend", "x11", "--frames", "3",
                               "--dump", dump], env=env, capture_output=True,
                              text=True)
        if proc.returncode != 0:
            blocked("text_hello fixture default",
                          proc.stdout + proc.stderr)
        w, h, px = load_ppm(dump)
        ink = sum(1 for y in range(0, h, 2) for x in range(0, w, 2)
                  if pix(px, w, x, y) != BG)
        report("text_hello fixture default", ink > 300,
                      f"only {ink} ink pixels")

    with scenario('subpixel'):
        # subpixel (LCD) render through the example: --rgba rgb draws the
        # glyph edges with colour fringes — pixels no single blend of the
        # background with one text colour can make — while the ink keeps its
        # colour; --rgba none leaves no such pixel; the demo prints its mode
        rgb_dump = os.path.join(tmp, "text_rgb.ppm")
        none_dump = os.path.join(tmp, "text_none.ppm")
        proc = subprocess.run([text, "--backend", "x11", "--frames", "2",
                               "--rgba", "rgb", "--dump", rgb_dump],
                              env=env, capture_output=True, text=True)
        report("text_hello --rgba rgb runs", proc.returncode == 0
                      and "text: subpixel rgb" in proc.stdout,
                      proc.stdout + proc.stderr)
        w, h, px = load_ppm(rgb_dump)
        fringes = fringe_pixels(px, BG, (ACCENT, FG))
        report(f"LCD text has colour fringes ({fringes} > 50)",
                      fringes > 50)
        proc = subprocess.run([text, "--backend", "x11", "--frames", "2",
                               "--rgba", "none", "--dump", none_dump],
                               env=env, capture_output=True, text=True)
        report("text_hello --rgba none runs", proc.returncode == 0
                      and "text: grayscale" in proc.stdout,
                      proc.stdout + proc.stderr)
        w, h, px = load_ppm(none_dump)
        plain = fringe_pixels(px, BG, (ACCENT, FG))
        report(f"grayscale text has no colour fringes ({plain} == 0)",
                      plain == 0)
    with scenario('bgr and rgb have the same amount of fringes, mirrored in colour'):
        # bgr and rgb have the same amount of fringes, mirrored in colour
        bgr_dump = os.path.join(tmp, "text_bgr.ppm")
        subprocess.run([text, "--backend", "x11", "--frames", "2", "--rgba",
                        "bgr", "--dump", bgr_dump], env=env, capture_output=True,
                       text=True)
        w, h, px = load_ppm(bgr_dump)
        bgr_fringes = fringe_pixels(px, BG, (ACCENT, FG))
        report(f"text_hello --rgba bgr has colour fringes ({bgr_fringes} > 50)",
                      bgr_fringes > 50)
    with scenario('the marker block keeps its exact pixels in LCD'):
        # the marker block keeps its exact pixels in LCD (ink is ink); an
        # empty pixel right next to an ink edge shows the fringe of the LCD
        # filter, which reaches two thirds of a pixel past the ink (blue
        # left of A at x=25, red right of C at x=136): those three checks go,
        # a pixel clear of the filter's reach comes in
        lcd_checks = [c for c in checks if c[0] not in
                      ("left of A", "gap A-B", "C right edge+1")]
        lcd_checks.append(("clear of A", 20, 270, BG))
        rgb_marker = os.path.join(tmp, "text_rgb_marker.ppm")
        proc = subprocess.run([text, "--backend", "x11", "--font", ttf,
                               "--frames", "2", "--rgba", "rgb",
                               "--dump", rgb_marker], env=env, capture_output=True,
                              text=True)
        report("LCD marker render", proc.returncode == 0, proc.stderr)
        check_pixels(
                "text_hello glyph pixels with --rgba rgb", rgb_marker, lcd_checks)
    with scenario('FDK_TEXT_RGBA precedence'):
        # FDK_TEXT_RGBA= selects the mode for every program; an explicit flag
        # wins over it; an unknown value is refused
        proc = subprocess.run([text, "--backend", "x11", "--frames", "2"],
                               env=dict(env, FDK_TEXT_RGBA="bgr"),
                               capture_output=True, text=True)
        report("FDK_TEXT_RGBA=bgr sets the mode",
                      proc.returncode == 0 and "text: subpixel bgr" in proc.stdout,
                      proc.stdout + proc.stderr)
        proc = subprocess.run([text, "--backend", "x11", "--frames", "2",
                               "--rgba", "none"],
                               env=dict(env, FDK_TEXT_RGBA="bgr"),
                               capture_output=True, text=True)
        report("--rgba wins over FDK_TEXT_RGBA",
                      proc.returncode == 0 and "text: grayscale" in proc.stdout,
                      proc.stdout + proc.stderr)
        proc = subprocess.run([text, "--backend", "x11", "--frames", "2",
                               "--rgba", "purple"],
                              env=env, capture_output=True, text=True)
        report("--rgba refuses an unknown value",
                      proc.returncode != 0 and "unknown rgba" in proc.stderr,
                      proc.stdout + proc.stderr)
    with scenario("the platform's own hint"):
        # the platform's own hint: the Xft.rgba resource (set by the desktop
        # session for every toolkit, read here through XGetDefault) selects
        # the mode with no flag and no variable; without it, grayscale
        # (the helper holds its connection open for the example: an X server
        # resets its properties when the last client disconnects)
        helper = os.path.join(BUILD, "x11_helper")
        if os.path.exists(helper):
            res_dump = os.path.join(tmp, "text_xft.ppm")
            for res, want in (("Xft.rgba: rgb", "subpixel rgb"),
                              ("Xft.rgba: bgr", "subpixel bgr"),
                              ("", "grayscale")):
                holder = subprocess.Popen([helper, "--resource", res, "20"],
                                          env=env)
                time.sleep(0.4)
                proc = subprocess.run([text, "--backend", "x11", "--frames", "2",
                                       "--dump", res_dump],
                                      env=env, capture_output=True, text=True)
                holder.kill()
                holder.wait()
                ok = (proc.returncode == 0 and f"text: {want}" in proc.stdout)
                if ok:
                    w, h, px = load_ppm(res_dump)
                    fringes = fringe_pixels(px, BG, (ACCENT, FG))
                    ok = fringes > 50 if res else fringes == 0
                report(f"X11 resource {res or '(none)'} selects {want}",
                              ok, proc.stdout + proc.stderr)

    with scenario('i18n_sample'):
        # i18n_sample (Phase 4): loads the shipped Russian catalog and
        # prints every plural form the rule picks
        i18n = os.path.join(BUILD, "examples", "i18n_sample")
        proc = subprocess.run([i18n, "--backend", "x11", "--frames", "2"],
                              capture_output=True, text=True, env=env,
                              cwd=ROOT)
        ok = (proc.returncode == 0
              and "ru: \u041f\u0440\u0438\u0432\u0435\u0442" in proc.stdout
              and "ru n=1: 1 \u044f\u0431\u043b\u043e\u043a\u043e" in proc.stdout
              and "ru n=3: 3 \u044f\u0431\u043b\u043e\u043a\u0430" in proc.stdout
              and "ru n=11: 11 \u044f\u0431\u043b\u043e\u043a" in proc.stdout
              and "ru n=101: 101 \u044f\u0431\u043b\u043e\u043a\u043e" in proc.stdout)
        report("i18n_sample (catalog + Russian plural forms)",
                      ok, proc.stdout + proc.stderr)

    with scenario('bidi_sample'):
        # bidi_sample (Phase 4): the in-tree reorder prints the visual
        # line with the Hebrew in reversed byte order (logical
        # D7A9 D79C D795 D79D -> visual D79D D795 D79C D7A9) and renders
        # it (any font carrying Hebrew glyphs; DejaVu Sans has them)
        bidi = os.path.join(BUILD, "examples", "bidi_sample")
        b_dump = os.path.join(tmp, "bidi.ppm")
        proc = subprocess.run([bidi, "--backend", "x11", "--frames", "2",
                               "--dump", b_dump],
                              capture_output=True, text=True, env=env)
        seq_ok = False
        shaped_ok = False
        for line in proc.stdout.splitlines():
            if line.startswith("visual:") and "abc" in line:
                b = line.encode("utf-8", "surrogateescape")
                seq_ok = (b.find(b"\xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9")
                          != -1)
            if line.startswith("shaped:"):
                # contextual presentation forms (FE70-FEFF = EF BA/EF BB
                # leads) substituted for the raw Arabic (D8/D9 leads)
                b = line.encode("utf-8", "surrogateescape")
                shaped_ok = (b.find(b"\xEF\xBA") != -1
                             or b.find(b"\xEF\xBB") != -1)
        try:
            w, h, px = load_ppm(b_dump)
            ink = sum(1 for y in range(0, h, 2) for x in range(0, w, 2)
                      if pix(px, w, x, y) != BG)
        except Exception:  # noqa: BLE001
            ink = 0
        report(
            f"bidi_sample renders + prints the reorder ({ink} ink px)",
            proc.returncode == 0 and seq_ok and shaped_ok and ink > 300,
            proc.stdout + proc.stderr)


# ------------------------------------------------------------ unicode

# ------------------------------------------------ layout against Pango/Qt

# paragraphs laid out by FDK, Pango and Qt at 16 px DejaVu Sans: the
# width in pixels (0: one line), the text. Words that fit; the long
# words below are compared with Qt alone (Pango's default keeps a word
# longer than the line whole on a line of its own, and its word-char
# mode cuts such words at other places than FDK and Qt). Text in a
# script DejaVu Sans lacks would come from a fallback font that each
# side picks its own way, so Chinese is laid out with a CJK font as the
# font itself (CJK_SPEC, the first of CJK_FONTS that exists).
CJK_SPEC = [
    (200, "中文文本的换行测试，这是一个较长的句子，用来测试自动换行的行为。"),
    (120, "中文文本的换行测试，这是一个较长的句子，用来测试自动换行的行为。"),
    (90, "中文文本的换行测试，这是一个较长的句子，用来测试自动换行的行为。"),
]
CJK_FONTS = [
    "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Regular.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
]
LAYOUT_SPEC = [
    (0, "Hello world"),
    (0, "AVATAR Wafer"),
    (0, "مقالة عن البرمجة بلغة سي مع مكتبة رسوميات جديدة"),
    (200, "The quick brown fox jumps over the lazy dog. Pack my box with "
          "five dozen liquor jugs."),
    (120, "The quick brown fox jumps over the lazy dog. Pack my box with "
          "five dozen liquor jugs."),
    (75, "The quick brown fox jumps over the lazy dog. Pack my box with "
          "five dozen liquor jugs."),
    (150, "A state-of-the-art technique, 1234 units and 5678 more, isn't it?"),
    (60, "a b c d e f g h i j k l m n o p q r s t u v w x y z"),
    (0, "To be, or not to be, that is the question: Whether 'tis nobler "
        "in the mind to suffer The slings and arrows of outrageous "
        "fortune, Or to take arms against a sea of troubles, And by "
        "opposing end them?"),
    (45, "Hello world"),
]
LONG_WORD_SPEC = [
    (30, "Hello"), (20, "Hello"), (40, "Hello world"), (12, "Hello"), (8, "Hello"),
    (100, "Supercalifragilisticexpialidocious antidisestablishmentarianism "
          "floccinaucinihilipilification"),
    (50, "Supercalifragilisticexpialidocious antidisestablishmentarianism "
         "floccinaucinihilipilification"),
]


def parse_layout(text):
    """the PARA/LINE/END dumps: a list of (start, end, width) lists"""
    paras = []
    for line in text.splitlines():
        f = line.split()
        if not f:
            continue
        if f[0] == "PARA":
            paras.append([])
        elif f[0] == "LINE" and paras:
            paras[-1].append((int(f[1]), int(f[2]), int(f[3])))
    return paras


def compare_layout(spec, fdk, ref, name):
    """every line of every paragraph starts and ends at the same byte
    (the references keep the trailing space of a line) and its width is
    within a pixel (a fifth of a percent of a long line)"""
    ok, lines, detail = True, 0, ""
    if len(fdk) != len(spec) or len(ref) != len(spec):
        return False, 0, f"{name}: {len(fdk)} paragraphs from FDK, {len(ref)} from {name}"
    for (width, text), mine, theirs in zip(spec, fdk, ref):
        data = text.encode("utf-8")
        trimmed = []
        for s, e, _ in theirs:
            e = min(e, len(data))
            while e > s and data[e - 1] == 32:
                e -= 1
            trimmed.append((s, e))
        if [(s, e) for s, e, _ in mine] != trimmed or len(mine) != len(theirs):
            ok = False
            detail = (f"{name}: '{text[:40]}' in {width} px: FDK "
                      f"{[(s, e) for s, e, _ in mine]} against {trimmed}")
            break
        for (_, _, w), (_, _, w_ref) in zip(mine, theirs):
            lines += 1
            if abs(w - w_ref) > max(64, w // 500):
                ok = False
                detail = (f"{name}: '{text[:40]}' a line is {w / 64:.2f} px, "
                          f"{name} {w_ref / 64:.2f}")
                break
        if not ok:
            break
    return ok, lines, detail


def suite_layout_reference():
    """The lines of wrapped paragraphs against Pango (ctypes) and Qt
    (PyQt5), the references when installed: the same lines at the same
    widths, with Qt also for words longer than the line."""
    font = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    probe = os.path.join(BUILD, "clients", "layout_dump")
    if not os.path.exists(probe) or not os.path.exists(font):
        return report("layout (Pango and Qt references when installed)", True,
                      "no layout_dump or DejaVu Sans: skipped")
    spec_all = LAYOUT_SPEC + LONG_WORD_SPEC
    text_all = "".join(f"{w}\t{t}\n" for w, t in spec_all)
    rc = run_scenario([probe, font, "16"], input=text_all, capture_output=True,
                      text=True, timeout=120)
    fdk = parse_layout(rc.stdout)
    ok = report("layout_dump: FDK's lines", rc.returncode == 0 and len(fdk) == len(spec_all),
                rc.stderr[-300:] if rc.returncode else "")
    script = os.path.join(ROOT, "tests", "reference_layout.py")
    env = dict(os.environ)
    # Pango through the system's library
    try:
        import ctypes
        import ctypes.util
        pango = ctypes.util.find_library("pango-1.0")
        pango_ft2 = ctypes.util.find_library("pangoft2-1.0")
    except (OSError, ImportError):
        pango = pango_ft2 = None
    if pango and pango_ft2:
        text = "".join(f"{w}\t{t}\n" for w, t in LAYOUT_SPEC)
        rc = run_scenario([sys.executable, "-I", script, "pango", "DejaVu Sans", "16"],
                          input=text, capture_output=True, text=True, timeout=120, env=env)
        ref = parse_layout(rc.stdout)
        good, lines, detail = compare_layout(LAYOUT_SPEC, fdk[:len(LAYOUT_SPEC)], ref, "Pango")
        ok &= report(f"layout against Pango: {lines} lines of {len(LAYOUT_SPEC)} paragraphs",
                     good, detail or rc.stderr[-300:])
    else:
        ok &= report("layout against Pango (reference when installed)", True,
                     "no libpango: skipped")
    # Qt through PyQt5 (FDK_QT_PATH: where it is installed)
    has_qt = True
    rc = run_scenario([sys.executable, "-I", script, "qt", font, "16"], input=text_all,
                      capture_output=True, text=True, timeout=180, env=env)
    if "No module named" in rc.stderr:
        has_qt = False
        ok &= report("layout against Qt: skipped (no PyQt5)", True,
                     "FDK_QT_PATH names where PyQt5 is installed")
    else:
        ref = parse_layout(rc.stdout)
        good, lines, detail = compare_layout(spec_all, fdk, ref, "Qt")
        ok &= report(f"layout against Qt: {lines} lines of {len(spec_all)} paragraphs "
                     "(words longer than the line included)", good,
                     detail or rc.stderr[-300:])
    # Chinese with a CJK font as the font itself
    cjk = next((f for f in CJK_FONTS if os.path.exists(f)), None)
    if cjk and pango and pango_ft2:
        text = "".join(f"{w}\t{t}\n" for w, t in CJK_SPEC)
        rc = run_scenario([probe, cjk, "16"], input=text, capture_output=True, text=True,
                          timeout=120)
        mine = parse_layout(rc.stdout)
        family = os.path.basename(cjk).split(".")[0].replace("NotoSerifSC-Regular", "Noto Serif SC")
        rc = run_scenario([sys.executable, "-I", script, "pango", family, "16"], input=text,
                          capture_output=True, text=True, timeout=120, env=env)
        ref = parse_layout(rc.stdout)
        good, lines, detail = compare_layout(CJK_SPEC, mine, ref, "Pango")
        ok &= report(f"layout of Chinese against Pango: {lines} lines of {len(CJK_SPEC)} "
                     f"paragraphs in {family}", good, detail or rc.stderr[-300:])
        if has_qt:
            rc = run_scenario([sys.executable, "-I", script, "qt", cjk, "16"], input=text,
                              capture_output=True, text=True, timeout=180, env=env)
            ref = parse_layout(rc.stdout)
            good, lines, detail = compare_layout(CJK_SPEC, mine, ref, "Qt")
            ok &= report(f"layout of Chinese against Qt: {lines} lines of {len(CJK_SPEC)} "
                         f"paragraphs", good, detail or rc.stderr[-300:])
    else:
        ok &= report("layout of Chinese: skipped (no CJK font or no libpango)", True)
    return ok


def suite_bitmap_fonts():
    """Embedded bitmap strikes (EBLC/EBDT) against FreeType, the library
    every desktop rasterizer draws them through (tests/ebdt_reference.py,
    libfreetype through ctypes when installed): every bitmap of the
    generated fixture — each index subtable and image format, the four
    bit depths, the composites, the bitmap-only font's strikes — has the
    pixels, the place and the advance FreeType gives it."""
    script = os.path.join(ROOT, "tests", "ebdt_reference.py")
    dump = os.path.join(BUILD, "clients", "bitmap_dump")
    if not os.path.exists(dump) or not os.path.exists(os.path.join(BUILD, "ebdt.ttf")):
        return report("embedded bitmaps against FreeType", True, "no bitmap_dump or fixture: skipped")
    rc = run_scenario([sys.executable, "-I", script, BUILD], capture_output=True, text=True,
                      timeout=300)
    detail = (rc.stdout + rc.stderr).strip().splitlines()
    return report("embedded bitmaps against FreeType: " + (detail[-1] if detail else ""),
                  rc.returncode == 0, "\n".join(detail[-12:]) if rc.returncode else "")


# ------------------------------------------- canvas against Qt's painter

def suite_qt_canvas_reference():
    """A fixed scene drawn by FDK's canvas and by Qt's QPainter on a
    QImage (tests/qt_canvas.py, PyQt5 when installed): the same flat
    colours, the same extents; the gradient's midpoint differs by
    design (FDK interpolates in linear light, Qt in sRGB)."""
    scene = os.path.join(BUILD, "clients", "canvas_scene")
    font = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    if not os.path.exists(scene) or not os.path.exists(font):
        return report("canvas against Qt's painter (reference when installed)", True,
                      "no canvas_scene or DejaVu Sans: skipped")
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        fdk_path = os.path.join(tmp, "fdk.rgb")
        qt_path = os.path.join(tmp, "qt.rgb")
        rc = run_scenario([scene, fdk_path, font], capture_output=True, text=True, timeout=120)
        if rc.returncode != 0 or os.path.getsize(fdk_path) != 800 * 600 * 3:
            return report("canvas_scene: FDK's scene", False, rc.stderr[-300:])
        ok = report("canvas_scene: FDK's scene", True)
        rc = run_scenario([sys.executable, "-I", os.path.join(ROOT, "tests", "qt_canvas.py"),
                           "scene", qt_path, font], capture_output=True, text=True, timeout=180)
        if "No module named" in rc.stderr:
            return ok & report("canvas against Qt's painter: skipped (no PyQt5)", True,
                               "FDK_QT_PATH names where PyQt5 is installed")
        if rc.returncode != 0 or os.path.getsize(qt_path) != 800 * 600 * 3:
            return ok & report("canvas against Qt's painter", False, rc.stderr[-300:])

        def load(path):
            with open(path, "rb") as f:
                return f.read()

        fdk, qt = load(fdk_path), load(qt_path)

        def px(img, x, y):
            i = (y * 800 + x) * 3
            return img[i], img[i + 1], img[i + 2]

        def bbox(img, x0, y0, x1, y1):
            xs, ys = [], []
            for y in range(y0, y1):
                for x in range(x0, x1):
                    r, g, b = px(img, x, y)
                    if abs(r - 255) > 8 or abs(g - 255) > 8 or abs(b - 255) > 8:
                        xs.append(x)
                        ys.append(y)
            return (min(xs), min(ys), max(xs), max(ys)) if xs else None

        # flat colours: identical on both, and what they should be
        for name, (x, y), want, tol in (("opaque red", (70, 45), (255, 0, 0), 0),
                                        ("half-transparent blue over white", (190, 45),
                                         (127, 127, 255), 2),
                                        ("the star's centre", (400, 300), (0, 192, 0), 0),
                                        ("the line", (150, 100), (0, 0, 0), 0),
                                        ("above the line", (150, 99), (255, 255, 255), 0),
                                        ("the clip's centre", (600, 100), (0, 0, 0), 0),
                                        ("outside the clip", (600, 170), (255, 255, 255), 0)):
            a, b = px(fdk, x, y), px(qt, x, y)
            good = all(abs(p - q) <= tol for p, q in zip(a, b)) and \
                all(abs(p - w) <= tol for p, w in zip(a, want))
            ok &= report(f"canvas against Qt: {name} {a} / {b}", good)
        # extents: within a pixel
        for name, region in (("the diagonal stroke", (0, 110, 320, 215)),
                             ("the text", (0, 540, 600, 600)),
                             ("the circular clip", (520, 20, 680, 180))):
            a, b = bbox(fdk, *region), bbox(qt, *region)
            good = a and b and all(abs(p - q) <= 1 for p, q in zip(a, b))
            ok &= report(f"canvas against Qt: {name} spans {a} / {b}", good)
        a, b = bbox(fdk, 240, 140, 560, 300), bbox(qt, 240, 140, 560, 300)
        ok &= report(f"canvas against Qt: the star's spikes {a} / {b}",
                     a and b and all(abs(p - q) <= 1 for p, q in zip(a, b)))
        # the gradient: each side follows its model at the ends (FDK in
        # linear light: 21 levels of blue at the red end, 8 of red at the
        # blue end; Qt in sRGB: 2 and 1) and at the midpoint (187 / 128)
        start_fdk, start_qt = px(fdk, 21, 475), px(qt, 21, 475)
        ok &= report(f"canvas against Qt: the gradient's red end {start_fdk} (linear light) "
                     f"/ {start_qt} (sRGB)",
                     15 <= start_fdk[2] <= 25 and 0 <= start_qt[2] <= 5 and start_fdk[0] >= 250)
        end_fdk, end_qt = px(fdk, 219, 475), px(qt, 219, 475)
        ok &= report(f"canvas against Qt: the gradient's blue end {end_fdk} (linear light) "
                     f"/ {end_qt} (sRGB)",
                     5 <= end_fdk[0] <= 12 and 0 <= end_qt[0] <= 3 and end_fdk[2] >= 250)
        mid_fdk, mid_qt = px(fdk, 120, 475), px(qt, 120, 475)
        ok &= report(f"canvas against Qt: the gradient's midpoint {mid_fdk} (linear light) "
                     f"/ {mid_qt} (sRGB)",
                     180 <= mid_fdk[0] <= 195 and 120 <= mid_qt[0] <= 135)
        return ok


# ------------------------------------------------- EXIF against Pillow

def suite_exif_reference():
    """The EXIF orientation of PNG, TIFF and JPEG files against Pillow
    (the reference, when installed): the pixels FDK loads are the pixels
    Pillow shows upright — exif_transpose of a PNG or a JPEG, a TIFF as
    Pillow loads it (its reader applies the tag itself). The JPEG
    decoders differ by a few levels."""
    try:
        import io
        from PIL import Image, ImageOps
    except ImportError:
        return report("EXIF orientation (Pillow reference when installed)", True,
                      "no Pillow: skipped")
    dump = os.path.join(BUILD, "clients", "exif_dump")
    fixtures = os.path.join(BUILD, "exif-fixtures")
    if not os.path.exists(dump) or not os.path.isdir(fixtures):
        return report("EXIF orientation (Pillow reference when installed)", True,
                      "no exif_dump or fixtures: skipped")
    ok, count = True, 0
    with tempfile.TemporaryDirectory() as tmp:
        for o in range(1, 9):
            for ext in ("png", "tif", "jpg"):
                name = f"exif_{o}.{ext}"
                src = os.path.join(fixtures, name)
                raw = os.path.join(tmp, name + ".rgb")
                rc = run_scenario([dump, src, raw], capture_output=True, text=True, timeout=60)
                if rc.returncode != 0:
                    ok &= report(f"EXIF against Pillow: {name}", False, rc.stderr[-200:])
                    continue
                with open(raw, "rb") as f:
                    head = [int(v) for v in f.readline().split()]
                    mine = f.read()
                im = Image.open(src)
                if ext != "tif":
                    im = ImageOps.exif_transpose(im)
                im = im.convert("RGB")
                theirs = im.tobytes()
                good = head == list(im.size) and len(mine) == len(theirs)
                tol = 4 if ext == "jpg" else 0
                if good:
                    good = all(abs(a - b) <= tol for a, b in zip(mine, theirs))
                count += good
                ok &= report(f"EXIF against Pillow: {name} {head[0]}x{head[1]} against "
                             f"{im.size[0]}x{im.size[1]}", good)
    ok &= report(f"EXIF against Pillow: {count} of 24 files identical (JPEG within 4 levels)",
                 count == 24)
    return ok


def suite_unicode():
    """Phase 4: the in-tree Unicode tables + the base-LTR reorder."""
    # a pure unit test: known code points, known visual orders
    ucd_bin = os.path.join(BUILD, "ucd_test")
    ucc = subprocess.run(
        ["cc", *SAN_FLAGS, "-O2", f"-I{os.path.join(ROOT, 'include')}",
         os.path.join(ROOT, "tests", "ucd_test.c"),
         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-lm", "-o",ucd_bin],
        capture_output=True, text=True)
    if ucc.returncode != 0:
        return report("ucd test (compile)", False, ucc.stderr)
    rc = subprocess.run([ucd_bin], capture_output=True, text=True)
    report("unicode tables (case, bidi, width, graphemes)",
                  rc.returncode == 0, rc.stdout + rc.stderr)


def suite_shaping():
    # shaping: the built-in engine cross-validated against
    # libharfbuzz (the reference, tests/hbref.h, when installed)
    hb_bin = os.path.join(BUILD, "hbshape_test")
    hcc = subprocess.run(
        ["cc", *SAN_FLAGS, "-O2", f"-I{os.path.join(ROOT, 'include')}",
         os.path.join(ROOT, "tests", "hbshape_test.c"),
         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-lm", "-o",hb_bin],
        capture_output=True, text=True)
    if hcc.returncode != 0:
        return report("hbshape test (compile)", False, hcc.stderr)
    rc = subprocess.run([hb_bin], capture_output=True, text=True)
    report("shaping (libharfbuzz reference when installed)",
                  rc.returncode == 0, rc.stdout + rc.stderr)

    return True


def suite_hyphen_reference():
    """Hyphenation against pyphen (the reference, when installed) with
    the English patterns: hyphen_probe's hyphenated words against
    pyphen's inserted() on a list of words of varied shape."""
    try:
        import pyphen
    except ImportError:
        return report("hyphenation (pyphen reference when installed)", True,
                      "no pyphen: skipped")
    dic = os.path.join(os.path.dirname(pyphen.__file__), "dictionaries", "hyph_en_US.dic")
    if not os.path.exists(dic):
        return report("hyphenation (pyphen reference when installed)", True,
                      "no English patterns: skipped")
    probe = os.path.join(BUILD, "clients", "hyphen_probe")
    words = ("hyphenation paragraph example association conscientiousness "
             "extraordinarily communication understandable internationalization "
             "Mississippi convention constitution algorithm encoding development "
             "illustration programming characteristics welcome capitalization "
             "unbelievable simultaneously responsibility mathematician "
             "psychology thermometer transcription advertisement abbreviation "
             "accommodation acknowledge acquaintance alternative anniversary "
             "appreciate arrangement attractive beautiful beginning behaviour "
             "biography boundary breakthrough celebration circumstances "
             "comfortable community comprehensive concentration configuration "
             "congratulations connection consciousness curiosity decoration "
             "deliberate desperate difference disappointment discipline "
             "distinction effective efficiency electricity embarrassed "
             "environment equilibrium enthusiasm equivalent essentially "
             "exaggerate excellence experience experiment explanation facility "
             "familiar fascinating forecast foundation furthermore generation "
             "generosity geography grateful happiness heritage however identity "
             "imagination immediately independent individual industry inference "
             "innovation inspiration intelligence interactive interruption "
             "introduction invasion knowledge laboratory legislation library "
             "maintenance manufacturer mathematics mechanism medicine miserable "
             "mysterious nationality necessary nonsense obligation observation "
             "occasion opportunity orchestra paragraph particular passenger "
             "performance permanent personnel photograph picture politics "
             "position possession possibility practical precious preparation "
             "president privilege probable procedure process production "
             "profession progress projection prominent pronouncation proverb "
             "publication punctuation qualification quantity quotation reaction "
             "recommendation reduction reference reflection registration "
             "religion remarkable repetition representative reputation requirement "
             "reservation resolution resource restaurant retirement secretary "
             "security signature significance similar society sophistication "
             "spectacular statement statistics stomach strength structure "
             "substance succession suggestion sympathy technique temperature "
             "territory theory tradition translation transportation understand "
             "university variety vehicle veteran vocabulary volume wisdom").split()
    try:
        rc = subprocess.run([probe, dic], input="\n".join(words) + "\n",
                            capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired:
        return report("hyphenation (pyphen reference)", False, "the probe timed out")
    # pyphen keeps 2 and 2 unless told: the dictionary's own lines say 2 and 3
    ref = pyphen.Pyphen(lang="en_US", left=2, right=3)
    got = {}
    for line in rc.stdout.splitlines():
        if line.startswith("hyphen_probe:"):
            continue
        word, _, hyph = line.partition(" ")
        got[word] = hyph
    bad = [w for w in words if got.get(w) != ref.inserted(w)]
    return report(f"hyphenation (pyphen reference): {len(words)} English words",
                  rc.returncode == 0 and not bad,
                  "differ: " + ", ".join(f"{w}: {got.get(w)} against {ref.inserted(w)}"
                                         for w in bad[:8]))


# ------------------------------------------------------------- i18n suite

def suite_i18n():
    """Phase 4 message catalogs: loader, plural rules, {n}."""
    i18n_bin = os.path.join(BUILD, "i18n_test")
    icc = subprocess.run(
        ["cc", *SAN_FLAGS, "-O2", f"-I{os.path.join(ROOT, 'include')}",
         os.path.join(ROOT, "tests", "i18n_test.c"),
         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-lm", "-o",i18n_bin],
        capture_output=True, text=True)
    if icc.returncode != 0:
        return report("i18n test (compile)", False, icc.stderr)
    tmp = os.path.join(BUILD, "selftest-tmp", "i18n")
    os.makedirs(tmp, exist_ok=True)
    rc = subprocess.run([i18n_bin, tmp], capture_output=True, text=True)
    report("message catalogs (load, plural rules, {n})",
                  rc.returncode == 0, rc.stdout + rc.stderr)
    # the example loads the shipped catalog and prints every plural
    # form (its rendering is ink-checked with the UI fixture)
    return True


# ------------------------------------------------------------ font speed



def suite_cff_fonts():
    """CFF (OTF) fonts load and rasterise: the Type 2 charstring
    decoder with the shared operand stack (subrs see the caller's
    stack; the width allowance is consumed once, top-level only)."""
    probe = os.path.join(BUILD, "clients", "cff_probe")
    urw = "/usr/share/fonts/opentype/urw-base35"
    from gen_test_font import build
    fixture = os.path.join(BUILD, "fixture.otf")
    with open(fixture, "wb") as file:
        file.write(build(cff=True))
    faces = [fixture]
    if os.path.isdir(urw):
        faces.extend(os.path.join(urw, f) for f in sorted(os.listdir(urw))
                     if f.endswith(".otf"))
    rc = subprocess.run([probe, *faces],
                        capture_output=True, text=True, timeout=300)
    ok = (rc.returncode == 0
          and "cff: PASS" in rc.stdout
          and "FAIL" not in rc.stdout)
    return report(f"cff/otf fonts: {len(faces)} faces load "
                  "and rasterise non-empty glyphs", ok,
                  rc.stdout + rc.stderr)

def suite_font_speed(tmp):
    # The default-font fast path: thousands of fonts must not cost a
    # full enumeration parse on startup (apps once took seconds to
    # open on large font systems).
    fspeed = os.path.join(BUILD, "font_speed_test")
    fcc = subprocess.run(
        ["cc", *SAN_FLAGS, "-O2", f"-I{os.path.join(ROOT, 'include')}",
         os.path.join(ROOT, "tests", "font_speed_test.c"),
         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-lm", "-o",fspeed],
        capture_output=True, text=True)
    if fcc.returncode != 0:
        return report("font speed test (compile)", False, fcc.stderr)
    fontsdir = os.path.join(tmp, "fonts")
    os.makedirs(fontsdir, exist_ok=True)
    zpath = os.path.join(tmp, "z-speed.ttf")
    g = subprocess.run([sys.executable,
                        os.path.join(ROOT, "tests", "gen_test_font.py"),
                        zpath, "DejaVu Sans", "Regular"],
                       capture_output=True)
    if g.returncode != 0:
        return report("font speed test (gen font)", False, g.stderr)
    zdata = open(zpath, "rb").read()
    for i in range(2399):
        with open(os.path.join(fontsdir, f"dummy{i:04d}.ttf"), "wb") as fh:
            fh.write(zdata)
    with open(os.path.join(fontsdir, "dejavu.ttf"), "wb") as fh:
        fh.write(zdata)
    import time as _t
    # the override dir takes the full ordered scan: with 2400 fonts
    # the pick must still be correct and fast enough
    t0 = _t.time()
    rc = subprocess.run([fspeed],
                        env=dict(os.environ, FDK_FONT_PATH=fontsdir),
                        capture_output=True, text=True)
    dt = _t.time() - t0
    full_ok = (rc.returncode == 0 and dt < 5.0
               and "DejaVu Sans" in rc.stdout)
    report(
            f"font picker ordered scan (2400 fonts, {dt:.2f}s, "
            f"DejaVu picked)", full_ok, rc.stdout + rc.stderr)
    # the real end-user case (no override): the dejavu fast path must
    # not parse every font on the system
    t0 = _t.time()
    system = os.environ.copy()
    system.pop("FDK_FONT_PATH")
    system.pop("FDK_NO_SYSTEM_FONTS")
    system["XDG_DATA_HOME"] = tmp
    os.makedirs(os.path.join(tmp, "fonts"), exist_ok=True)
    with open(os.path.join(tmp, "fonts", "dejavu.ttf"), "wb") as face:
        face.write(zdata)
    rc = subprocess.run([fspeed], env=system, capture_output=True, text=True)
    dt = _t.time() - t0
    return report(
        f"font picker fast path (system dirs, {dt:.2f}s, {rc.stdout.strip()})",
        rc.returncode == 0 and dt < 2.0, rc.stdout + rc.stderr)


# --------------------------------------------------------------- x11 + csd

def suite_x11_csd():
    """The client-side decorations, driven end to end on Xvfb: chrome
    geometry, title-bar drag to move (no EWMH WM on Xvfb: FDK's own
    drag path), the bottom-right edge drag to resize, double-click
    maximize/restore, the close button. All coordinates are window
    (canvas) pixels: the canvas is 650x519 = 640x480 content + 34 px
    bar + 5 px edges."""

    tmp = tempfile.mkdtemp(prefix="fdk-selftest-")
    try:
        xvfb, display = start_xvfb()
    except (OSError, ValueError, TimeoutError) as exc:
        blocked("Xvfb startup", str(exc))
    env = dict(os.environ, DISPLAY=display, FDK_CSD="1")
    env.pop("WAYLAND_DISPLAY", None)

    try:
        helper = os.path.join(BUILD, "x11_helper")
        hcc = subprocess.run(
            ["cc", *SAN_FLAGS, "-O2", os.path.join(ROOT, "tests", "x11_helper.c"),
             "-lX11", "-o", helper], capture_output=True, text=True)
        if hcc.returncode != 0:
            return report("x11 helper (compile)", False, hcc.stderr)

        demo = os.path.join(BUILD, "examples", "csd_demo")
        dump = os.path.join(tmp, "csd.ppm")

        def geom():
            r = subprocess.run([helper, "--geom", "CSD Demo"], env=env,
                               capture_output=True, text=True)
            for line in r.stdout.splitlines():
                if line.startswith("geom "):
                    _, x, y, w, h = line.split()
                    return (int(x), int(y), int(w), int(h))
            return None

        proc = subprocess.Popen([demo, "--backend", "x11", "--wait-close",
                                 "--dump", dump], env=env,
                                stdout=subprocess.DEVNULL)
        time.sleep(1.5)
        try:
            g0 = geom()
            report("x11 csd: window is content + chrome (650x519)",
                          g0 is not None and g0[2:] == (650, 519),
                          str(g0))
            if g0 is None:
                proc.kill()
                blocked("CSD geometry")
            x0, y0 = g0[0], g0[1]

            # Take the window down until its content leaves the virtual
            # screen and bring it back in one gesture. The server drops
            # pixels that were off-screen and owes Expose events for the
            # uncovered area; FDK must restore them from the retained
            # canvas during the drag, not leave the text blank until some
            # later damage happens to repaint it.
            before = os.path.join(tmp, "csd_expose_before.ppm")
            after = os.path.join(tmp, "csd_expose_after.ppm")
            subprocess.run([helper, "--capture", "CSD Demo", before],
                           env=env, capture_output=True)
            down_y = 1023 - g0[1]  # window-relative: pointer at screen bottom
            subprocess.run([helper, "--csd-drag-back", "CSD Demo", "325",
                            "17", str(down_y)], env=env,
                           capture_output=True)
            time.sleep(0.25)
            g_off = geom()
            subprocess.run([helper, "--capture", "CSD Demo", after],
                           env=env, capture_output=True)

            def ppm_load(path):
                try:
                    with open(path, "rb") as f:
                        if f.readline().strip() != b"P6":
                            return None
                        dims = f.readline().split()
                        if len(dims) != 2:
                            return None
                        w, h = map(int, dims)
                        if f.readline().strip() != b"255":
                            return None
                        return w, h, f.read()
                except OSError:
                    return None

            b_img, a_img = ppm_load(before), ppm_load(after)
            diff = None
            if (b_img and a_img and b_img[:2] == a_img[:2]
                    and len(b_img[2]) == len(a_img[2])):
                w, h, b_px = b_img
                a_px = a_img[2]
                # compare the content rows only: the title bar may
                # change focus colours after the press
                diff = 0
                for y in range(40, h):
                    for x in range(w):
                        i = (y * w + x) * 3
                        if b_px[i:i + 3] != a_px[i:i + 3]:
                            diff += 1
            ok = (g_off == g0 and diff is not None
                  and diff * 100 <= b_img[0] * (b_img[1] - 40))
            report("x11 csd: off-screen move restores exposed "
                          "content", ok,
                          f"{g0} -> {g_off}, {diff} content px differ")

            # title bar drag: the window moves, the size does not
            subprocess.run([helper, "--csd-drag", "CSD Demo", "30", "17",
                            "130", "67"], env=env, capture_output=True)
            time.sleep(0.5)
            g1 = geom()
            ok = (g1 is not None and g1[2:] == (650, 519)
                  and g1[0] == x0 + 100 and g1[1] == y0 + 50)
            report("x11 csd: title bar drag moves the window "
                          "(+100,+50)", ok, f"{g0} -> {g1}")

            # bottom-right edge drag: the window grows, position kept
            subprocess.run([helper, "--csd-drag", "CSD Demo", "648", "516",
                            "748", "596"], env=env, capture_output=True)
            time.sleep(0.5)
            g2 = geom()
            ok = (g2 is not None and g2[2:] == (750, 599)
                  and g2[0] == g1[0] and g2[1] == g1[1])
            report("x11 csd: SE edge drag resizes (+100,+80)", ok,
                          f"{g1} -> {g2}")

            # double-click on the bar: FDK's own maximize (no WM on
            # Xvfb) resizes to the root (1280x1024), twice restores
            subprocess.run([helper, "--csd-dclick", "CSD Demo", "30", "17"],
                           env=env, capture_output=True)
            time.sleep(0.6)
            g3 = geom()
            ok = g3 is not None and g3[2:] == (1280, 1024)
            report("x11 csd: double-click maximizes to the root",
                          ok, f"{g2} -> {g3}")
            subprocess.run([helper, "--csd-dclick", "CSD Demo", "30", "17"],
                           env=env, capture_output=True)
            time.sleep(0.6)
            g4 = geom()
            ok = (g4 is not None and g4[2:] == (750, 599)
                  and (g4[0], g4[1]) == (g2[0], g2[1]))
            report("x11 csd: double-click restores the geometry",
                          ok, f"{g3} -> {g4}")

            # the hints must grant all functions: a decorations-only
            # request makes Openbox drop MOVE/RESIZE and ignore the
            # moveresize client messages entirely
            mh = subprocess.run([helper, "--motif-hints", "CSD Demo"],
                                env=env, capture_output=True, text=True)
            ok = mh.returncode == 0 and "functions=1" in mh.stdout \
                and "flags=3" in mh.stdout
            report("x11 csd: hints keep all WM functions "
                          "(Openbox quirk)", ok,
                          mh.stdout.strip() or mh.stderr.strip())

            # --- the EWMH path (what Openbox/mutter/kwin take): a
            # fake window manager advertises _NET_WM_MOVERESIZE and
            # answers the client message by moving/resizing the window
            # itself. With it up, the same drag gestures must land as
            # well-formed client messages.
            fake = subprocess.Popen([helper, "--fake-wm", "12"], env=env,
                                    stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL)
            time.sleep(0.8)
            subprocess.run([helper, "--csd-drag", "CSD Demo", "30", "17",
                            "130", "67"], env=env, capture_output=True)
            time.sleep(0.5)
            ge = geom()
            ok = (ge is not None
                  and ge[0] == g4[0] + 100 and ge[1] == g4[1] + 50)
            report("x11 csd: EWMH _NET_WM_MOVERESIZE move "
                          "(fake WM)", ok, f"{g4} -> {ge}")
            subprocess.run([helper, "--csd-drag", "CSD Demo", "746", "594",
                            "846", "674"], env=env, capture_output=True)
            time.sleep(0.5)
            ge = geom()
            ok = (ge is not None and ge[2] == g4[2] + 100
                  and ge[3] == g4[3] + 80)
            report("x11 csd: EWMH moveresize resize (fake WM)",
                          ok, f"{g4} -> {ge}")
            fake.kill()
            time.sleep(0.3)

            # the Openbox bug: a WM that advertises _NET_WM_MOVERESIZE
            # but ignores the message — the toolkit must notice the
            # dropped drag (motion still arriving with the button held)
            # and finish it with its own pointer grab
            fake = subprocess.Popen([helper, "--fake-wm", "12", "ignore"],
                                    env=env, stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL)
            time.sleep(0.8)
            g5 = geom()
            subprocess.run([helper, "--csd-drag", "CSD Demo", "30", "17",
                            "130", "67"], env=env, capture_output=True)
            time.sleep(0.5)
            ge = geom()
            ok = (ge is not None and g5 is not None
                  and ge[0] == g5[0] + 100 and ge[1] == g5[1] + 50
                  and ge[2] == g5[2] and ge[3] == g5[3])
            report("x11 csd: EWMH-ignored drag falls back to the "
                          "manual grab (Openbox bug)", ok,
                          f"{g5} -> {ge}")
            fake.kill()
            time.sleep(0.3)

            # the close button: the app decides, exits cleanly (its
            # center follows the window's current width)
            gc_ = geom()
            subprocess.run([helper, "--csd-click", "CSD Demo",
                            str(gc_[2] - 21), "17"],
                           env=env, capture_output=True)
            try:
                proc.wait(timeout=15)
            except subprocess.TimeoutExpired:
                proc.kill()
                return report("x11 csd: close button closes", False,
                              "still running")
            report("x11 csd: close button closes cleanly",
                          proc.returncode == 0, f"rc={proc.returncode}")

            # the dump from the restored window: chrome pixels + content
            ok = True
            detail = ""
            try:
                with open(dump, "rb") as f:
                    assert f.readline().strip() == b"P6"
                    line = f.readline()
                    while line.startswith(b"#"):
                        line = f.readline()
                    ww, hh = map(int, line.split())
                    assert f.readline().strip() == b"255"
                    data = f.read(ww * hh * 3)

                def cpx(x, y):
                    o = (y * ww + x) * 3
                    return (data[o], data[o + 1], data[o + 2])

                # the window grew by the EWMH resize (+100,+80): the
                # chrome pixels follow its current geometry
                checks = [
                    ("bar", 10, 10, (36, 38, 46)),
                    ("left edge", 2, 300, (44, 47, 55)),
                    ("bottom edge", 300, hh - 4, (44, 47, 55)),
                    ("min glyph", ww - 105, 21, (214, 217, 223)),
                    ("content", 100, 300, (0x12, 0x12, 0x1A)),
                ]
                for label, cx, cy, want in checks:
                    got = cpx(cx, cy)
                    if any(abs(a - b) > 2 for a, b in zip(got, want)):
                        ok = False
                        detail = f"{label} at ({cx},{cy}): {got} != {want}"
                        break
                if ww != 850 or hh != 679:
                    ok = False
                    detail = f"dump is {ww}x{hh}, want 850x679"
            except Exception as e:  # noqa: BLE001
                ok, detail = False, str(e)
            report("x11 csd: chrome pixels + content in the dump",
                          ok, detail)
            return True
        except Exception as e:  # noqa: BLE001
            proc.kill()
            return report("remaining CSD gestures SKIPPED-BECAUSE-OF earlier geometry or helper", False, str(e))
    finally:
        xvfb.terminate()
        xvfb.wait()


def live_resize_check():
    """The resize-during-drag live repaint: a manual CSD resize held
    mid-gesture must already show the grown geometry with the chrome
    painted (screenshot under Xvfb), not stale pixels until release.
    Runs live_resize_check.py as its own process."""
    script = os.path.join(ROOT, "tests", "live_resize_check.py")
    if not os.path.exists(script):
        blocked("live resize script missing")
    rc = subprocess.run([sys.executable, script], capture_output=True,
                        text=True, timeout=120)
    out = rc.stdout + rc.stderr
    ok = rc.returncode == 0 and "LIVE RESIZE REPAINT: PASS" in out
    return report("x11 csd: live resize repaint during the drag "
                  "(mid-drag geometry + chrome pixels)", ok,
                  out[-800:])


# ------------------------------------------------------------ wayland suite

def suite_wayland():
    mock = os.path.join(ROOT, "tests", "mock_compositor.py")
    rc = run_scenario([sys.executable, mock],
                         capture_output=True, text=True, timeout=120)
    ok = report("wayland conformance (mock compositor)", rc.returncode == 0,
                rc.stdout + rc.stderr)
    # the wl_surface request table speaks the REAL protocol order now
    # (attach=1, damage=2, frame=3, commit=6, damage_buffer=9 — see
    # the note in src/platform_wayland.c). The mock was updated with it;
    # this check additionally validates the marshaling path itself
    # against the reference libwayland-client: the probe drives
    # libwayland through FDK's exact interface tables and asserts the
    # wire bytes (binds, create_surface, create_pool fd, create_buffer,
    # attach, damage, frame new_id, commit) carry the real opcodes —
    # the historic failure mode was the first commit being dropped.
    wl_check = os.path.join(ROOT, "tools", "wl_commit_check.py")
    rc = run_scenario([sys.executable, wl_check],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland real-protocol marshaling (reference libwayland "
                 "emits attach/damage/frame/commit at the real opcodes)",
                 rc.returncode == 0 and "WL COMMIT CHECK: PASS" in rc.stdout,
                 rc.stdout + rc.stderr)
    # Phase 6: with the GPU requested, EGL init fails against the mock
    # compositor (no dmabuf, no real EGL display) and every window must
    # silently fall back to the CPU path — all scenarios still pass
    rc = run_scenario([sys.executable, mock], env=dict(os.environ,
                        FDK_GPU="1"), capture_output=True, text=True,
                        timeout=120)
    ok &= report("wayland GPU->CPU fallback (mock compositor, FDK_GPU=1)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    # the retained scene graph through the Wayland backend: the mock
    # offers no EGL, so the window draws the scene by the canvas and the
    # probe says that the GL path is skipped here
    rc = run_scenario([sys.executable, mock, "--scenario", "scene"],
                      capture_output=True, text=True, timeout=120)
    ok &= report("wayland scene graph (canvas path through the mock; GL skipped, no EGL)",
                 rc.returncode == 0 and "ALL CHECKS PASSED" in rc.stdout and
                 "RESULT: SKIPPED: no GL context here" in rc.stdout and
                 "RESULT: FAIL" not in rc.stdout, rc.stdout[-3000:] + rc.stderr[-2000:])
    # a GL area through the Wayland backend: no EGL on the mock, so the
    # probe reports the skip instead of a pass
    rc = run_scenario([sys.executable, mock, "--scenario", "gl_area"],
                      capture_output=True, text=True, timeout=120)
    ok &= report("wayland GL area (no EGL on the mock: the skip is said honestly)",
                 rc.returncode == 0 and "ALL CHECKS PASSED" in rc.stdout and
                 "RESULT: FAIL" not in rc.stdout and
                 ("RESULT: SKIPPED: no GL context for an area here" in rc.stdout or
                  rc.stdout.count("RESULT: PASS") >= 38), rc.stdout[-3000:] + rc.stderr[-2000:])
    # the scene benchmark through the backend: the frames are committed
    # and the reported rate is the compositor's
    rc = run_scenario([sys.executable, mock, "--scenario", "perf"],
                      capture_output=True, text=True, timeout=180)
    ok &= report("wayland scene benchmark (frames committed, paced rate above zero)",
                 rc.returncode == 0 and "ALL CHECKS PASSED" in rc.stdout and
                 "fps=0.0" not in rc.stdout, rc.stdout[-3000:] + rc.stderr[-2000:])
    # the gl_area example's button pauses and resumes the animation
    # (its loop dispatches every event to the widgets)
    rc = run_scenario([sys.executable, mock, "--scenario", "glarea"],
                      capture_output=True, text=True, timeout=120)
    ok &= report("wayland gl_area example (the button pauses and resumes)",
                 rc.returncode == 0 and "ALL CHECKS PASSED" in rc.stdout and
                 "gl area: paused" in rc.stdout and "gl area: resumed" in rc.stdout,
                 rc.stdout[-3000:] + rc.stderr[-2000:])
    # a frame presented before the compositor's first configure: the
    # backend keeps it and commits it on the configure
    rc = run_scenario([sys.executable, mock, "--scenario", "firstframe"],
                      capture_output=True, text=True, timeout=120)
    ok &= report("wayland first frame (presented before the configure, kept and "
                 "committed on it)",
                 rc.returncode == 0 and "ALL CHECKS PASSED" in rc.stdout and
                 "first frame kept" in rc.stdout and "RESULT: FAIL" not in rc.stdout,
                 rc.stdout[-3000:] + rc.stderr[-2000:])
    rc = run_scenario([sys.executable, mock, "--scenario", "keys"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland keyboard conformance (keymap, shift/caps/level3)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "text"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland text pixels (compositor-side buffer)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "text_lcd"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland LCD text (wl_output subpixel geometry, no flag)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "scroll"],
                         capture_output=True, text=True, timeout=180)
    ok &= report("wayland font_browser scroll (keys redraw, columns clean)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "cursor"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland cursor shapes (theme image, hotspot, serial)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "widgets"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland widgets (clicks, entry editing, check state)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "calc"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland calculator (grid keypad clicks compute 12+3)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "theme"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland theme_preview (menu, list, scrollbar, scale)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "scale"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland per-monitor scale (wl_output 2x buffers, pixels)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "ime"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland IME (zwp_text_input_v3 preedit + commit)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "ime2"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland IME delete + privacy (delete_surrounding "
                 "applied, PASSWORD surrounding gated, clean exit)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "clipboard"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland clipboard (set + paste through the mock "
                 "selection)", rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario",
                       "fractional"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland fractional scale (exact 1.5 buffers, the "
                 "rendered detail at the scaled position, a live "
                 "change to 2.0 re-buffers an open window)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "color"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland colour management (a Display P3 window's "
                 "surface described to the compositor and its buffer in "
                 "P3, an sRGB window's, the outputs' colour spaces)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario",
                       "inputrate"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland high-rate input + gesture cancellation "
                 "(the full burst lands; a cancelled pinch ends "
                 "cleanly)", rc.returncode == 0,
                 rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario",
                       "relative"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland relative pointer (opt-in, the delta, "
                 "the release)", rc.returncode == 0,
                 rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario",
                       "constraint"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland pointer constraints (lock + confine "
                 "activated, then released)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "axes"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland scroll axes (the finger/fling source and "
                 "the momentum stop surface)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "seats"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland multi-seat (a second seat bound, its events "
                 "tagged with their seat)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "inputts"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland input timestamps + serials (the events "
                 "carry what the compositor sent)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "capwl"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland capability audit (fdk_backend_supports "
                 "matrix + honest failures)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "primary"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland primary selection (own shortcut, takeover "
                 "offers, clipboard stays independent)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "clipfmt"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland multi-format clipboard (4 mimes, png/uri/custom "
                 "bytes through the pipe)", rc.returncode == 0,
                 rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "dnd"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland DnD target (drag offer + release -> receive, "
                 "pipe read, widget delivery)", rc.returncode == 0,
                 rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "icon"],
                        capture_output=True, text=True, timeout=120)
    ok &= report("wayland window icon (xdg_toplevel_icon_v1: create_icon, "
                 "add_buffer 4x4, set_icon on the toplevel, pixels "
                 "verified)", rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "icon-none"],
                        capture_output=True, text=True, timeout=120)
    ok &= report("wayland window icon honest failure (no icon manager -> "
                 "fdk_last_error names the protocol)", rc.returncode == 0,
                 rc.stdout + rc.stderr)

    import tempfile as _wm_tf
    _wm_rt = _wm_tf.mkdtemp(prefix="fdk-wm-")
    _wm_env = {k: v for k, v in os.environ.items()
               if k not in ("DISPLAY", "FDK_CSD", "WAYLAND_DISPLAY")}
    _wm_env["XDG_RUNTIME_DIR"] = _wm_rt
    rc = run_scenario([sys.executable, mock, "--scenario", "wm"],
                        capture_output=True, text=True, timeout=120,
                        env=_wm_env)
    if not report("D2 window API (Wayland): fullscreen/min/max/parent "
                  "+ honest failures",
                  rc.returncode == 0, rc.stdout + rc.stderr):
        ok = False

    rc = run_scenario([sys.executable, mock, "--scenario", "csd"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland CSD (xdg-decoration CLIENT, move/resize, "
                 "min/max/close buttons, chrome pixels)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    rc = run_scenario([sys.executable, mock, "--scenario", "async"],
                         capture_output=True, text=True, timeout=120)
    ok &= report("wayland async_demo (timer ticks deliver frames without input)",
                 rc.returncode == 0, rc.stdout + rc.stderr)
    return ok


# --------------------------------------------------- symbol clash (wayland)

def suite_wl_clash():
    """libfdk.so must never interpose libwayland-client's symbols.

    The toolkit's dlsym'd pointers were once named exactly like the
    real libwayland functions AND exported from libfdk.so: a program
    linking libfdk.so first called them through libfdk's NULL
    variables and crashed. Both link orders must now behave. (The
    -fvisibility=hidden + FDK_API part of the same rule is checked by
    suite_exports right after this one.)
    """
    import ctypes.util
    soname = ctypes.util.find_library("wayland-client")
    if not soname:
        print("[skip] wayland symbol clash: no libwayland-client present")
        return True
    src = os.path.join(ROOT, "tests", "wl_clash.c")
    so = os.path.abspath(os.path.join(BUILD, "libfdk.so"))
    ok = True
    for name, order in (("fdk first",
                         [so, "-Wl,--no-as-needed", "-l:" + soname]),
                        ("wayland first",
                         ["-Wl,--no-as-needed", "-l:" + soname, so])):
        exe = os.path.join(BUILD, "wl_clash_" + name.replace(" ", "_"))
        cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                             "-I" + os.path.join(ROOT, "include"), src,
                             *order, "-o", exe],
                            capture_output=True, text=True)
        if cc.returncode != 0:
            ok &= report(f"wayland clash link ({name})", False, cc.stderr)
            continue
        try:
            rc = subprocess.run([exe], capture_output=True, text=True,
                                timeout=60)
            ok &= report(f"wayland symbol clash ({name} link order)",
                         rc.returncode == 0,
                         f"exit {rc.returncode}: {rc.stdout}{rc.stderr}")
        except subprocess.TimeoutExpired:
            ok &= report(f"wayland symbol clash ({name} link order)", False,
                         "timed out")
    return ok


def suite_exports():
    """libfdk.so may export ONLY the public fdk_* ABI — anything else
    (internal helpers, the dlsym'd wayland pointers, w_* widgets
    internals) is a future interposition bug waiting to happen."""
    so = os.path.join(BUILD, "libfdk.so")
    if not os.path.exists(so):
        return report("export table check", False, "build/libfdk.so missing")
    nm = subprocess.run(["nm", "-D", "--defined-only", so],
                        capture_output=True, text=True)
    if nm.returncode != 0:
        return report("export table check", False, nm.stderr)
    bad = []
    for line in nm.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 3 and not parts[-1].startswith("fdk_"):
            bad.append(line)
    if bad:
        return report("libfdk.so exports only fdk_* symbols", False,
                      f"{len(bad)} foreign exports: "
                      + "; ".join(bad[:8]))
    n = len(nm.stdout.splitlines())
    return report(f"libfdk.so exports only fdk_* symbols ({n} exports)",
                  n > 0)


# --------------------------------------------------- open_uri (system)

def suite_openuri():
    """fdk_open_uri: the opener is reaped asynchronously (no
    zombie left in this process once it exits) and receives '--'
    before the URI, so a leading '-' can never become an option. A
    fake xdg-open first on PATH logs its argv and outlives the call."""
    import tempfile
    tmp = tempfile.mkdtemp(prefix="fdk-openuri-")
    binp = os.path.join(tmp, "bin")
    os.makedirs(binp, exist_ok=True)
    xdg = os.path.join(binp, "xdg-open")
    with open(xdg, "w") as f:
        f.write('#!/bin/sh\nprintf \'%s\\n\' "$@" > "$FDK_XDG_LOG"\necho $$ > "$FDK_XDG_LOG.pid"\nsleep 1\n')
    os.chmod(xdg, 0o755)
    log = os.path.join(tmp, "argv.log")
    src = os.path.join(ROOT, "tests", "openuri_test.c")
    exe = os.path.join(BUILD, "openuri_test")
    libs = ["-lX11"] if os.path.exists("/usr/include/X11/Xlib.h") else []
    libs = libs + ["-lm"]
    cc = subprocess.run(["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
                         "-I" + os.path.join(ROOT, "include"), src,
                         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, *libs, "-o", exe],
                        capture_output=True, text=True)
    if cc.returncode != 0:
        return report("openuri test (compile)", False, cc.stderr)
    env = dict(os.environ,
               PATH=binp + os.pathsep + os.environ.get("PATH", ""),
               FDK_XDG_LOG=log)
    pr = subprocess.run([exe], env=env, capture_output=True, text=True,
                        timeout=90)
    return report("fdk_open_uri: '--' before the URI + asynchronously reaped "
                  "opener (no zombie)", pr.returncode == 0
                  and "RESULT: PASS" in pr.stdout, pr.stdout + pr.stderr)




# ------------------------------------------------- install test (Phase 8b)

def suite_install():
    """make install into a temp prefix, then compile+link both sample
    apps against ONLY the installed tree (pkg-config cflags before the
    source, libs after it - the order the linker needs)."""
    import shutil as _sh
    import tempfile as _tf
    tmp = _tf.mkdtemp(prefix="fdk-install-")
    inst = subprocess.run(["make", "install", f"PREFIX={tmp}/usr"],
                          cwd=ROOT, capture_output=True, text=True,
                          timeout=300)
    if inst.returncode != 0:
        blocked("make install (temp prefix)", inst.stderr)
    pc = os.path.join(tmp, "usr", "lib", "pkgconfig", "fdk.pc")
    have = sorted(os.listdir(os.path.join(tmp, "usr", "include", "fdk")))
    report("install: all four public headers",
           have == ["fdk.h", "fdk_compose.h", "fdk_i18n.h", "fdk_unicode.h"],
           f"got {have}")
    cflags = ["-I" + os.path.join(tmp, "usr", "include")]
    ldflags = ["-L" + os.path.join(tmp, "usr", "lib"), "-lfdk", "-lm",
               "-Wl,-rpath," + os.path.join(tmp, "usr", "lib")]
    ok = True
    for name in ("bidi_sample", "i18n_sample"):
        exe = os.path.join(tmp, name)
        cc = subprocess.run(
            ["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS, *cflags,
             os.path.join(ROOT, "examples", name + ".c"), "-o", exe,
             *ldflags], capture_output=True, text=True)
        ok &= report(f"install: {name} compiles+links against the "
                     "installed headers", cc.returncode == 0, cc.stderr)
    son = subprocess.run(
        ["readelf", "-d", os.path.join(tmp, "usr", "lib",
                                       "libfdk.so")],
        capture_output=True, text=True)
    ok &= report("install: the shared lib carries SONAME libfdk.so.0",
                 son.returncode == 0 and "[libfdk.so.0]" in son.stdout, son.stdout[:300])
    return ok


def suite_effects():
    exe = os.path.join(BUILD, "effects_test")
    cc = subprocess.run(
        ["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", *SAN_FLAGS,
         "-I" + os.path.join(ROOT, "include"), "-I" + os.path.join(ROOT, "src"),
         os.path.join(ROOT, "tests", "effects_test.c"),
         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-lm", "-o", exe],
        capture_output=True, text=True)
    if cc.returncode:
        blocked("effects probe compile", cc.stderr)
    modes = ["x11", "wayland"]
    try:
        ctypes.CDLL("libGL.so.1")
        ctypes.CDLL("libEGL.so.1")
        modes.append("egl")
    except OSError:
        print("[unavailable] EGL readback requires libGL and libEGL")
    for mode in modes:
        with scenario("effects " + mode):
            result = subprocess.run(
                [sys.executable, os.path.join(ROOT, "tests", "effects_check.py"), exe, mode],
                capture_output=True, text=True, timeout=90)
            report("effects " + mode + " " + " ".join(result.stdout.splitlines()),
                   result.returncode == 0, result.stderr)


def suite_design():
    exe = os.path.join(BUILD, "design_test")
    cc = subprocess.run(
        ["cc", "-std=c17", "-Wall", "-Wextra", "-Werror", "-D_GNU_SOURCE",
         *SAN_FLAGS, "-I" + os.path.join(ROOT, "include"),
         "-I" + os.path.join(ROOT, "src"), os.path.join(ROOT, "tests", "design_test.c"),
         os.path.join(BUILD, "libfdk.a"), *ARCHIVE_LIBS, "-lX11", "-ldl", "-lm", "-o", exe],
        capture_output=True, text=True)
    if cc.returncode:
        blocked("design probe compile", cc.stderr)
    modes = ["palette", "xsettings", "x11", "wayland"]
    if shutil.which("dbus-daemon"):
        modes.append("dbus")
    for mode in modes:
        with scenario("design " + mode):
            result = subprocess.run(
                [sys.executable, os.path.join(ROOT, "tests", "fake_portal.py"), exe, mode],
                capture_output=True, text=True, timeout=45)
            report("design " + mode + " " + result.stdout.strip(),
                   result.returncode == 0, result.stderr)


def suite_display_widgets():
    exes = [os.path.join(BUILD, "clients", name)
            for name in ("display_widgets_test", "buttons_test", "entry_features_test",
                         "input_widgets_test", "textedit_commands_test",
                         "containers_test")]
    if not all(os.path.exists(exe) for exe in exes):
        blocked("display widgets test binaries", "make clients")
    with scenario("display widgets"):
        result = subprocess.run(
            [sys.executable, os.path.join(ROOT, "tests", "display_check.py"), *exes],
            capture_output=True, text=True, timeout=400)
        lines = [line for line in result.stdout.splitlines() if line.strip()]
        report("display widgets " + " | ".join(lines[-7:]), result.returncode == 0,
               result.stdout + result.stderr)


def main():
    if not os.path.exists(os.path.join(BUILD, "libfdk.a")):
        print("selftest: run `make` first", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="fdk-") as private:
        return run_all(private)


def run_all(private):
    global BUILD
    for target in ("libfdk.a", "libfdk.so", "examples", "clients",
                   "x11_helper", "x11_cursor_helper", "fdkres", "fdkres_test"):
        os.symlink(os.path.join(BUILD, target), os.path.join(private, target))
    BUILD = tempfile.tempdir = private
    fonts = os.path.join(private, "ui")
    os.mkdir(fonts)
    from gen_test_font import build
    with open(os.path.join(fonts, "ui.ttf"), "wb") as face:
        face.write(build("FDK Sans", ui=True))
    # The font chooser clicks an interior row, so supply a full page.
    for i in range(12):
        with open(os.path.join(fonts, f"row{i}.ttf"), "wb") as face:
            face.write(build(f"Sample {i:02d}", ui=True))
    for key in ("DBUS_SESSION_BUS_ADDRESS", "FDK_TEXT_RGBA", "FDK_DEBUG_METRICS",
                "FDK_WIDGET_DEBUG", "FDK_GPU", "FDK_SCALE", "FDK_THEME",
                "FDK_ACCENT", "FDK_REDUCE_MOTION"):
        os.environ.pop(key, None)
    os.environ.update(TMPDIR=private, XDG_RUNTIME_DIR=private,
                      FDK_NO_SYSTEM_FONTS="1", FDK_FONT_PATH=fonts)
    suites = (suite_fuzz_build, suite_canvas, suite_foundation, suite_object,
              suite_property, suite_openuri,
              suite_wl_clash, suite_exports, suite_drag, suite_keymap, suite_cursor,
              suite_glyph, suite_bidi, suite_design, suite_effects, suite_display_widgets,
              suite_x11, suite_x11_csd, live_resize_check,
              suite_unicode, suite_shaping, suite_hyphen_reference,
              suite_layout_reference, suite_qt_canvas_reference,
              suite_exif_reference, suite_bitmap_fonts, suite_i18n,
              suite_font_speed, suite_cff_fonts, suite_wayland, suite_async_wayland,
              suite_install)
    for suite in suites:
        with scenario(suite.__name__):
            before = len(failed)
            result = suite(private) if suite is suite_font_speed else suite()
            if result is False and len(failed) == before:
                report(suite.__name__, False, "returned failure without a result")

    summary = f"{len(passed)} passed, {len(failed)} failed"
    print("\n" + summary)
    if os.getenv("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as out:
            print(summary, file=out)
    if failed:
        print("failed:", ", ".join(failed))
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())
