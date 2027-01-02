"""Capture the example windows on an isolated X server for visual review."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from xvfb import start

ROOT = Path(__file__).resolve().parents[1]
BUILD = Path(sys.argv[1]).resolve()
OUTPUT = BUILD / "screenshots"
APPS = BUILD / "examples"
HELPER = BUILD / "x11_helper"
POINTER = BUILD / "x11_cursor_helper"
TITLES = {
    "anim_bounce": "FDK animation",
    "async_demo": "FDK async: timers and jobs",
    "bidi_sample": "FDK bidi sample",
    "bitmap_font": "FDK embedded bitmaps",
    "calculator": "FDK calculator",
    "composite_gallery": "FDK composite gallery",
    "csd_demo": "CSD Demo",
    "custom_layout": "Custom layout",
    "custom_meter": "Volume",
    "draw_primitives": "FDK primitives",
    "file_manager": "Files",
    "font_browser": "FDK font browser",
    "hello_window": "Hello, FDK",
    "hyphen": "FDK hyphenation",
    "i18n_sample": "FDK i18n sample",
    "path_gallery": "FDK path gallery",
    "icon_browser": "FDK icon browser",
    "image_viewer": "FDK image viewer",
    "stream_image": "FDK image stream",
    "settings": "Application preferences",
    "scene_gallery": "FDK scene gallery",
    "gl_area": "FDK GL area",
    "color_spaces": "FDK colour spaces",
    "font_fallback": "FDK font fallback",
    "variable_font": "FDK variable font",
    "tween": "FDK tweens",
    "path_ops": "FDK path operations",
    "paragraph": "FDK paragraphs",
    "animation": "FDK animation",
    "svg_animation": "FDK SVG animation",
    "svg_click": "FDK SVG click targets",
    "async_image": "FDK async image",
    "embedded": "FDK embedded resources",
    "text_editor": "FDK Editor",
    "text_hello": "FDK text",
    "theme_preview": "FDK theme preview",
    "transform_gallery": "FDK transform gallery",
    "transition": "Transitions",
    "widget_gallery": "FDK widget gallery",
    "display_widgets": "FDK display widgets",
    "button_family": "FDK button family",
    "input_widgets": "FDK input widgets",
    "containers": "FDK containers",
}


def run(*args, **extra):
    return subprocess.run(args, env=dict(os.environ, **extra), check=True,
                          timeout=15, stdout=subprocess.PIPE, text=True).stdout


def capture(title, name, proc=None):
    """What the server shows for the window, once the client has painted
    it: a window is mapped before its first frame, so the first captures
    can be blank. Waits up to about ten seconds for the content."""
    path = OUTPUT / (name + ".ppm")
    for attempt in range(60):
        time.sleep(0.15)
        run(HELPER, "--capture", title, path)
        magic, size, depth, pixels = path.read_bytes().split(b"\n", 3)
        w, h = map(int, size.split())
        if magic != b"P6" or depth != b"255" or len(pixels) != w*h*3:
            raise ValueError(f"Bad capture of {name}")
        # Ignore the title bar and edges when checking for a blank client.
        body = b"".join(pixels[(y*w+10)*3:((y+1)*w-10)*3]
                        for y in range(40, h-10, 3))
        if body and body != body[:3] * (len(body)//3):
            return pixels
    state = ""
    if proc is not None:
        # where the client is: its scheduler state and kernel wait channel
        try:
            fields = Path(f"/proc/{proc.pid}/stat").read_text().rsplit(")", 1)[1].split()
            state = f", client state {fields[0]}, waiting in {Path(f'/proc/{proc.pid}/wchan').read_text().strip()}"
        except OSError:
            state = ", client gone"
    raise RuntimeError(f"No content rendered by {name} after {attempt + 1} captures: "
                       f"{w}x{h}, body colour #{body[:3].hex() if body else 'empty'}{state}")


def rect(output, name):
    match = re.search(rf"rect {name} (-?\d+),(-?\d+) (\d+)x(\d+)", output)
    if not match:
        raise RuntimeError(f"No {name} geometry in {output}")
    return tuple(map(int, match.groups()))


def gallery(title, first, width):
    # Use the actual theme's measurements for the combo and scrollbar.
    layout = run(APPS / "widget_gallery", "--frames", "2")
    x, y, w, h = rect(layout, "combo")
    run(HELPER, "--csd-click", title, str(x+w//2), str(y+h//2))
    run(HELPER, "--keys", title, "Down", "Down", "Return")
    run(POINTER, title, "45", "65", X11_WHEEL="3")
    middle = capture(title, "widget_gallery-wheel")
    # Compare the upper left content, away from the mouse and the combo.
    band = slice(100*width*3, 170*width*3)
    if first[band] == middle[band]:
        raise RuntimeError("Gallery wheel did not move the controls")
    run(HELPER, "--resize", title, "350", "300")
    time.sleep(0.25)
    run(HELPER, "--csd-drag", title, "338", "80", "338", "292")
    capture(title, "widget_gallery-bottom")


def window(name, title, *args):
    stdout = subprocess.PIPE if name == "widget_gallery" else subprocess.DEVNULL
    with subprocess.Popen([APPS / name, *args], stdout=stdout,
                          text=True) as proc:
        try:
            geom = run(HELPER, "--geom", title).split()
            width, height = geom[-2:]
            first = capture(title, name, proc)
            if name in ("text_editor", "file_manager"):
                run(POINTER, title, "150", "180", X11_WHEEL="3")
                after = capture(title, name + "-wheel")
                # Inspect the left edge of the rows, away from the scrollbar.
                stride = int(width) * 3
                if all(first[y*stride:y*stride+720] == after[y*stride:y*stride+720]
                       for y in range(110, 150)):
                    raise RuntimeError(f"{name} did not scroll")
            if name == "widget_gallery":
                gallery(title, first, int(width))
                width, height = "350", "300"
            run(HELPER, title, width, height)
            output, _ = proc.communicate(timeout=10)
            if proc.returncode:
                raise RuntimeError(f"{name} exited with {proc.returncode}")
            if name == "widget_gallery":
                if "choice: Forest" not in output:
                    raise RuntimeError(f"Gallery combo selection failed: {output}")
                x, y, w, h = rect(output, "calendar")
                vx, vy, vw, vh = rect(output, "final_viewport")
                if not (vw < 350 and vh < 300 and vx <= x < x+w <= vx+vw
                        and vy <= y < y+h <= vy+vh):
                    raise RuntimeError(f"Calendar outside resized gallery: {output}")
        finally:
            if proc.poll() is None:
                proc.kill()


def check(tmp):
    os.environ.update(DISPLAY=display, FDK_BACKEND="x11", FDK_CSD="1",
                      FDK_WIDGET_DEBUG="1", XDG_CONFIG_HOME=tmp, HOME=tmp,
                      XDG_RUNTIME_DIR=tmp, LIBGL_ALWAYS_SOFTWARE="1")
    for key in ("WAYLAND_DISPLAY", "FDK_WIDGET_SCALE", "FDK_THEME", "FDK_SCALE"):
        os.environ.pop(key, None)
    os.chdir(tmp)
    OUTPUT.mkdir(exist_ok=True)
    names = {p.stem for p in (ROOT / "examples").glob("*.c")}
    if names != TITLES.keys() | {"typography", "gl_surface",
                                 "shortcuts", "vector_export", "depth16",
                                 "canvas16", "wide_canvas"}:
        raise RuntimeError("Update the example list in tests/examples.py")
    run(APPS / "typography")
    image = OUTPUT / "typography.ppm"
    image.write_bytes(Path("typography.ppm").read_bytes())
    print(run(APPS / "gl_surface").strip())
    print(run(APPS / "shortcuts").strip())
    print(run(APPS / "vector_export", str(OUTPUT / "vector_export.svg"),
              str(OUTPUT / "vector_export.png")).strip())
    print(run(APPS / "depth16", str(OUTPUT / "depth16_ramp.png"), str(OUTPUT / "depth16_canvas.png")).strip())
    if not (OUTPUT / "depth16_canvas.png").exists():
        raise RuntimeError("depth16 wrote no canvas")
    print(run(APPS / "canvas16", str(OUTPUT / "canvas16.png"), str(OUTPUT / "canvas16_view.png"),
              str(OUTPUT / "canvas8.png")).strip())
    for name in ("canvas16.png", "canvas16_view.png", "canvas8.png"):
        if not (OUTPUT / name).exists():
            raise RuntimeError(f"canvas16 wrote no {name}")
    print(run(APPS / "wide_canvas", "--frames", "2", "--dump",
              str(OUTPUT / "wide_canvas.ppm")).strip())
    if not (OUTPUT / "wide_canvas.ppm").exists():
        raise RuntimeError("wide_canvas wrote no picture")
    document = (OUTPUT / "vector_export.svg").read_text()
    if not document.startswith("<?xml") or not document.rstrip().endswith("</svg>") or \
            document.count("<g") != document.count("</g>"):
        raise RuntimeError("vector_export wrote no balanced SVG document")
    files = Path("files")
    files.mkdir()
    for i in range(30):
        (files / f"Document {i:02}.txt").touch()
    document = Path("notes.txt")
    document.write_text("".join(f"Example line {i}\n" for i in range(1, 81)))
    arguments = {"image_viewer": [image], "file_manager": [files],
                 "text_editor": [document], "async_image": [image, image],
                 "stream_image": [image]}
    for name, title in TITLES.items():
        print(f"Checking {name}", flush=True)
        window(name, title, *arguments.get(name, []))
    print(f"Checked {len(names)} examples. Captures in {OUTPUT}")


server, display = start()
try:
    with tempfile.TemporaryDirectory() as tmp:
        check(tmp)
finally:
    server.terminate()
    server.wait()
