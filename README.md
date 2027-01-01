# FDK — Faded Dream Toolkit

FDK is a fast, reliable GUI toolkit for apps and software, built with minimal
dependencies. It is a from-scratch alternative to GTK and Qt: one plain C
library that lets you open a window, react to input and render a UI on X11
and Wayland.

X11 uses XCB. Wayland loads `libwayland-client` at runtime.

Start with the [desktop tutorial](docs/getting-started.md), [C API
reference](docs/api-reference.md) and [desktop test report and open
issues](docs/desktop-report.md).

## Build and test status

Run `make check` for current results. The self-test prints the totals.
Windows builds and links under mingw-w64. Runtime behaviour on real
Windows is unverified. Run `tests/check_win32.sh --require` to cross-link
the library and Windows-capable examples.

## Linux features

- **Desktop integration** includes XDND, Wayland drops, multi-format
  clipboard transfers, primary selection and a StatusNotifierItem tray.
  The tests exercise registration and property queries on a session bus
  and fragmented replies on simulated tray and notification services.
- **Windows** on X11 and Wayland with one API (`fdk_window_create`, present, close,
  resize), CSD chrome, minimize/maximize, DPI/fractional scale (see Roadmap.md)
- **The object system** (foundation, works without a backend): runtime type
  registration with subclasses and interfaces, atomic reference counting,
  parent ownership, weak handles, destroy notifications, per-object data and
  reentrancy-safe signals with scoped connections (`tests/clients/object_demo.c`)
- **Values and properties**: the `fdk_value` variant (bool, int, double,
  string, object) with conversions and round-trip serialization; typed
  properties on your types with validators, `"notify::name"` signals,
  grouped notifications and bidirectional bindings
  (`tests/clients/property_demo.c`)
- **A main context**: event sources with priorities (custom sources, fd
  watches, idle handlers, monotonic timeouts), nested dispatch, a
  thread-safe post queue with wakeup, run/quit — plus futures with
  progress, cooperative cancellation, dependencies and map/reduce, and
  mutex/cond/once/TLS wrappers (`tests/clients/mainctx_demo.c`)
- **Shared data models**: a list-model interface on the object system
  (stores plus composable filter/sort/slice/join proxies), persistent
  ids, batched mutations and edit transactions, fetch-on-demand, an
  independent selection model, a tree store, and a recycled item
  factory (`tests/clients/model_demo.c`)
- **An application object**: lifecycle hooks (startup/activate/open/
  command-line/shutdown), single instance with argv forwarding,
  background holds, session state, inhibition registry, action groups
  with accelerators, undo stacks with command merging, and state
  machines with history (`tests/clients/app_demo.c`)
- **Event propagation and size negotiation**: capture/target/bubble
  phases with consumption-based arbitration, per-widget event hooks,
  a pinch gesture recognizer, size requests in both directions,
  baselines, and app accelerators bound into window key dispatch
  (`tests/clients/event_phases.c`)
- **The built-in layouts on the manager interface**: the
  stack/box/grid algorithms as a vtable the default path calls and
  fdk_layout_builtin_new installs — custom and built-in managers
  compose (`tests/clients/event_phases.c`)
- **CPU 2D renderer** into an ARGB8888 canvas: fills, rects, lines, circles,
  blending, clipping, anti-aliased vector shapes, damage-driven presentation,
  reusable path objects with fill rules, joins, caps and dashes, affine
  transforms with saved state, blend modes and opacity, compositing layers
  with alpha and luminance masks, and standalone blur
- **Images decoded in-tree**: PNG (every colour type and depth), JPEG
  (baseline and progressive, grayscale, 4:4:4/4:2:2/4:2:0, restart
  markers, CMYK), animated GIF (frames, timing, transparency, every
  disposal method, loop counts — played by the image widget), WebP
  (lossless VP8L: transforms, palettes, LZ77, colour cache; lossy VP8
  key frames; alpha; animations with blending and disposal — played by
  the image widget), TIFF (strips and tiles, uncompressed, PackBits, LZW,
  deflate or JPEG, 1 to 16 bits, both byte orders), ICO/CUR (the
  largest image: BMP entries with their AND mask, PNG entries) and BMP,
  TGA, PPM/PGM, plus a PNG encoder — no libpng, no libjpeg, no libwebp;
  images also decode on a worker thread (`fdk_image_load_async`: progress
  reported, delivered by the event loop, cancellable) and from memory,
  and `tools/fdkres` compiles pictures and fonts into a program
- **Icons from the installed themes**: the freedesktop.org icon theme
  lookup (`index.theme` directories by distance, Inherits chains, hicolor
  and the unthemed fallbacks) with a loader that renders SVG icons at
  the requested size and skips files it cannot decode (`.xpm`), and
  symbolic icons recoloured with the theme's colours (`name` or
  `name-symbolic`; `error`, `warning` and `success` classes), and
  animated SVG (a SMIL subset: `animate`, `animateTransform`, `set`)
  drawn at a time or played by the image widget, and click targets
  (the shape under a point, by id)
- **Text**: built-in TrueType/OpenType rasterizer with system font discovery,
  subpixel (LCD) rendering, gamma/contrast, optional HarfBuzz shaping (dlopen,
  never required), the full UAX #9 bidi reordering, Arabic/Indic shaping,
  OpenType features (kern, liga, ssXX…), font fallback across scripts
  (CJK and colour emoji inside Latin text, from the system's fonts), and
  variable fonts (axes, named instances, `gvar` outlines, `HVAR` advances), Unicode text
  segmentation (grapheme clusters, word boundaries, UAX #14 line breaks and
  script runs against the Unicode 16.0 conformance files), and rich
  paragraphs (per-run attributes, Unicode line breaking, justification,
  alignment, tab stops, elision, bidi caret affinity, hit testing,
  selection rectangles and vertical writing)
- **The widget layer**: retained tree, stacks/boxes/grids, themes, buttons,
  entries, checkboxes, radios, lists, scrollbars, tabs, the multi-line
  TEXTEDIT editor (undo/redo, selection, clipboard), menus composed from
  popups — with keyboard navigation and an accessibility outline
- **i18n**: message catalogs with plural rules, IME (Wayland text-input,
  X11 Compose)
- **System integration**: file dialogs, notifications (raw-C D-Bus client
  or self-drawn toast), `fdk_open_uri`, settings store, async jobs/timers
- **Acceleration**: SIMD kernels with runtime dispatch, optional OpenGL
  present path (EGL, runtime-loaded, automatic CPU fallback), a
  retained scene graph drawn through GL or the canvas (see
  [retained scenes](docs/rendering.md#retained-scenes)) and GL areas that
  put OpenGL drawing inside widget windows on any present path (see
  [GL areas](docs/rendering.md#gl-areas))
- **Wayland** uses a runtime-loaded client library. Tests exercise the
  protocol with a mock compositor and check the marshalled surface requests.

Use [Roadmap.md](Roadmap.md) for the active plan and [KNOWN.md](KNOWN.md)
for implementation notes and verification gaps.

## Design rules

1. **Raw C only — no C++.** The whole toolkit, including future backends, is C17.
   No exceptions, no ABI pitfalls, bindings stay trivial for any language.
2. **One library, minimal dependencies.** The display client targets
   are xcb and `libwayland-client`.
   The renderer and font parser are part of FDK.
3. **No bundled fonts.** FDK ships no fonts of its own; it renders with the
   fonts already installed on the user's system.
4. **Keep examples focused.** Use runnable examples to teach common tasks.
   Put test clients, diagnostic probes and benchmarks in `tests/clients/`.
5. **A phase ends when `make check` is green** — X11 exercised under Xvfb,
   Wayland exercised against the conformance harness in `tests/`.

## Quick start

Build with a C17 compiler, make and the libxcb development headers.
libxcb-shape0-dev (optional) enables X11 input regions —
`fdk_window_set_input_region` — through the SHAPE extension; without
it the build still works and X11 input regions fail honestly.
Install `libxcb-randr0-dev` for X11 monitor events and per-monitor scaling,
and `libxcb-xinput-dev` for XI2 touch and tablet input. Both are optional.
Independent test clients use Xlib headers.
See [test prerequisites](docs/desktop-report.md) for the extended suite.

```sh
make            # -> build/libfdk.a, build/libfdk.so, all examples
make check-examples  # run the example apps and capture their windows on Linux
make check      # self-tests: X11 under Xvfb + Wayland against the mock compositor
./build/examples/hello_window
```

Hello, FDK — a complete app:

```c
#include <fdk/fdk.h>

int main(void) {
    fdk_window_desc desc = {
        .width = 640, .height = 480,
        .title = "Hello, FDK",
        .app_id = "org.fadeddream.hello",
        .resizable = true,
    };
    fdk_init(FDK_PLATFORM_AUTO);
    fdk_window *win = fdk_window_create(&desc);

    fdk_event ev;
    while (!fdk_window_should_close(win)) {
        fdk_canvas *cv = fdk_window_canvas(win);
        fdk_canvas_clear(cv, FDK_RGB(0x14, 0x14, 0x1E));
        fdk_canvas_fill_rect(cv, 40, 40, 120, 120, FDK_RGB(0xE0, 0x53, 0x3F));
        fdk_canvas_fill_circle(cv, 320, 240, 80, FDK_RGB(0x4F, 0x9D, 0xEA));
        fdk_window_present(win);

        fdk_wait_event(&ev, -1);
    }

    fdk_window_destroy(win);
    fdk_shutdown();
    return 0;
}
```

`FDK_PLATFORM_AUTO` picks Wayland when `WAYLAND_DISPLAY` is set and falls
back to X11 (set `FDK_BACKEND=x11|wayland` to force one).

On X11, automatic presentation tries EGL when the server advertises DRI3
or NV-GLX. FDK creates and manages windows with XCB. It tries EGL's X11
platform first so drivers without the XCB EGL extension can accelerate
presentation. The XCB EGL platform remains a fallback. Set
`FDK_RENDER=cpu` to disable GL or `FDK_RENDER=gpu` to request it on
X11 or Wayland. Run `build/examples/gl_surface` to check the driver and
pixel readback. The normal FDK canvas still rasterizes on the CPU.

A window can also show a retained scene graph (`fdk_window_set_scene`):
nodes are built once and changed as things move, and the window redraws
only the changed places, through GL when it has a context and through
the canvas otherwise, with the same compositing formulas on both paths.
`build/examples/scene_gallery` shows it; the
[rendering guide](docs/rendering.md#retained-scenes) has the model, the
limits and the measured tolerances between the two paths.

OpenGL drawing can also live inside a widget window: a GL area
(`fdk_gl_area_create`) is a widget whose content an application draws with
GL; its pixels are composited at the widget's rectangle on CPU- and
GL-presented windows alike (`build/examples/gl_area`; see
[GL areas](docs/rendering.md#gl-areas)).

Timers and jobs plug into that same loop. `fdk_timer_every(16, on_frame, NULL)`
calls `on_frame` every 16 ms on the main thread, and each time it fired the
`fdk_wait_event()` above returns an `FDK_EVENT_TICK` instead of waiting for
input — so the loop simply draws again (`examples/async_demo.c`). A job,
`fdk_job_run(work, done, user)`, runs `work` on a worker thread and `done`
on the main thread from the same wait; FDK frees the job right after `done`
returned, so clear your pointer inside the callback.

## Examples

Run `make` from the checkout, then start with the [widget gallery](examples/widget_gallery.c).

```sh
./build/examples/widget_gallery
FDK_WIDGET_SCALE=1.5 ./build/examples/widget_gallery
```

Try the mouse wheel, drag the scrollbar or use **Page Up** and **Page Down**.
**Tab** and **Shift+Tab** bring focused controls into view. Shrink the window
and scroll to the calendar at the bottom. You should still be able to select
a date. Drag the volume slider to change the progress bar, choose a color
from the dropdown and open **More** to check that the controls below it move.

### Check the front ends

```sh
make check-examples
./build/examples/image_viewer build/screenshots/widget_gallery-bottom.ppm
```

On Linux, `make check-examples` uses Python 3, Xvfb, the Xlib development
headers, a system font and Mesa software GL. It runs all 35 examples with
temporary settings and sample files. It checks that 22 windows draw content,
saves their screenshots in `build/screenshots/`, and exercises the gallery's
dropdown, wheel, scrollbar and resize behavior. It also checks scrolling in
the file manager and text editor. The two remaining examples
produce a typography image and a GL pixel readback. Inspect the screenshots
for visual details like alignment, clipping and text spacing.

Run `make check` for the wider regression suite, including X11 and the mock
Wayland compositor. `make clients` builds the diagnostic programs separately.
For a single probe, use `make build/clients/events_probe`.

### What to try in each app

Run each command from the repository root. Close a window before starting
the next example in the same terminal.

| Command | What to check |
| --- | --- |
| `./build/examples/widget_gallery` | Scroll, tab through controls, drag the split divider and sort the table by clicking a heading. |
| `./build/examples/theme_preview` | Choose a theme, scroll the list and text independently, then toggle larger metrics. |
| `./build/examples/calculator` | Try `7 + 5 =` using the buttons and the keyboard. |
| `./build/examples/file_manager .` | Browse a long directory. Check that the folder name and Create folder controls stay visible. |
| `./build/examples/text_editor` | Open a document, add a tab and try Find and replace. |
| `./build/examples/settings` | Save preferences and reopen Files or Editor to see the changes. |
| `./build/examples/custom_meter` | Click the meter or press Space. The table and tree should show the same level. |
| `./build/examples/custom_layout` | Click the panel and inspect how its two halves share the row with A and B. |
| `./build/examples/hello_window` | Check the outline, two squares, circle and gradient. Try `FDK_GPU=1` for GPU presentation. |
| `./build/examples/draw_primitives` | Inspect the line fan, clipped fill, circles and transparent rectangles. |
| `./build/examples/path_gallery` | Compare both fill rules, the three joins and caps and dashed rings. |
| `./build/examples/transform_gallery` | See rotated, scaled and sheared shapes, gradients, pictures, text and a turned clip. |
| `./build/examples/composite_gallery` | Compare blend modes, layers with opacity and masks, path masks, blur and blended text. |
| `./build/examples/anim_bounce` | Resize the window and watch the balls bounce inside the content area. |
| `./build/examples/transition` | Click to reverse the animation. Try `FDK_REDUCE_MOTION=1` to skip motion. |
| `./build/examples/animation` | The frame clock at work: drag a spring-driven ball, a timeline that reverses on click and a morphing quadrilateral; the status line reports the presentation time and the refresh interval. |
| `./build/examples/paragraph` | A styled paragraph with a caret and selection (click, drag, arrows), a right-to-left paragraph, tab stops, an elided line and a vertical column. |
| `./build/examples/async_demo` | Click to restart the background job while the timer keeps moving. |
| `./build/examples/csd_demo` | Drag the title bar, resize from a corner and toggle the title bar. |
| `./build/examples/font_browser` | Scroll with the wheel, arrows or page keys. Home and End jump to the first and last pages. |
| `./build/examples/text_hello` | Use 1–3 to change subpixel rendering and 4–5 to adjust gamma. |
| `./build/examples/bidi_sample` | Edit mixed-direction text and change the base direction. Launch without test flags for the interactive view. |
| `./build/examples/i18n_sample` | Switch between Russian and English with `r` and `e`. Use `+` and `-` to change plural counts. |
| `./build/examples/typography` | Write `typography.ppm` in the current directory. Optionally pass a color emoji font path. |
| `./build/examples/image_viewer typography.ppm` | Run typography first, or supply your own image. Zoom with `+` and `-`, press `f` to fit and `q` to quit. An image with an ICC profile loads converted to sRGB, and the status line names the profile and the text metadata. |
| `./build/examples/stream_image` | Feed an image to `fdk_image_stream` in six-kilobyte pieces, one every 40 ms: a PNG's rows appear as they decode and the complete picture at the end. Without an argument it writes and streams `stream_image.png`. |
| `./build/examples/depth16` | Write a PNG whose red channel climbs by one 16-bit step per pixel, load it at 16 bits (`fdk_image16`), draw it at 1:1 and reduced on a canvas and save the canvas. |
| `./build/examples/vector_export` | Draw a card with shapes, a gradient, a shadow, a clip, a layer and a title on an offscreen canvas with a record attached, then write the record as `vector_export.svg` and the pixels as `vector_export.png`. Pass other paths and `--font FILE.ttf` for the title. |
| `./build/examples/embedded` | A logo and a font compiled in by `tools/fdkres`, decoded from memory. |
| `./build/examples/async_image typography.ppm` | Load one or more images on worker threads: the window shows the progress, then the pictures. |
| `./build/examples/svg_click` | Move over the shapes (the pointer cursor follows the hit test) and click one to select its id. |
| `./build/examples/svg_animation` | A spinner looping for ever, a progress bar running once and a pulse drawn from the event loop's clock. |
| `./build/examples/icon_browser [theme]` | Shows the theme's icons at four sizes and their symbolic form (`--theme NAME` or `FDK_ICON_THEME`); `--list` prints the lookups without a window. |
| `./build/examples/scene_gallery` | A retained scene graph animating on the canvas or on GL (`FDK_RENDER=gpu`); the terminal says which path drew it and what the GL can do. |
| `./build/examples/color_spaces` | Swatches and gradients described in sRGB, Display P3, Adobe RGB, Rec. 2020 and Rec. 2100 PQ, each brought into the canvas's sRGB; the terminal lists the conversions. |
| `./build/examples/variable_font` | One variable font drawn at every coordinate of its weight axis; the terminal names the axes and the named instances. |
| `./build/examples/font_fallback` | One default font drawing Latin, Chinese, Japanese, Korean, Greek, Cyrillic, shaped Arabic and Devanagari, and colour emoji: the characters the font lacks come from the system's fonts, named per row. |
| `./build/examples/bitmap_font` | A generated font with embedded bitmap strikes (EBLC/EBDT): its glyphs at the strike's pixel size (the bitmaps, with the bitmap advances), at a size with no strike (the outlines), through a scaled strike of EBSC, and with `fdk_font_set_embedded_bitmaps` off. |
| `./build/examples/gl_area` | A rotating, depth-tested triangle drawn with OpenGL inside a widget window, between a label and a button that pauses it; the terminal names the GL renderer, or says that the canvas fallback drew the picture. |
| `./build/examples/gl_surface` | Look for `GL pixel 0 255 255` in the terminal. The GL window closes after readback. |

Examples using [the shared option parser](examples/args.h) accept
`--frames N`, `--dump FILE.ppm`, `--backend x11|wayland` and `--wait-close`.
For example, capture the gallery without window decorations with
`./build/examples/widget_gallery --csd 0 --frames 2 --dump gallery.ppm`.

### Client-side decorations

FDK draws its own window chrome — a title bar with the title text and
minimize/maximize/close buttons, drag-to-move, and the edge/corner
strips that resize (with the matching cursor on each). It is on by
default and it asks the platform to keep its decorations to itself:
X11 sets the Motif no-decoration hints (what Openbox, mutter and kwin
honor) and drives interactive move/resize through the EWMH
`_NET_WM_MOVERESIZE` message — with a direct grab-and-drag when no
window manager answers; Wayland requests client mode through
`zxdg_decoration_manager_v1` and moves/resizes through `xdg_toplevel`,
as the protocol requires. The window's canvas holds the chrome plus
the app's content; `fdk_window_content_rect()` reports where the
content begins, and the widget tree fills exactly that rectangle.
Disable per program with `--csd 0`, for every FDK program with
`FDK_CSD=0`, or in code with `desc.csd = FDK_CSD_OFF` /
`fdk_window_set_csd(win, false)`.

### Text antialiasing

Text is drawn in grayscale antialiasing by default. On an LCD panel
subpixel (LCD) rendering — the same as GTK and Qt use — makes the
diagonal strokes of bold text (`V`, `W`, `w`) read as smooth lines
instead of a staircase of gray steps. FDK takes the mode from the
platform: the `wl_output.geometry` subpixel layout on Wayland, the
`Xft.rgba` X resource on X11 (what the desktop session sets). Where the
platform does not tell, set it per program with the flag, for every FDK
program with the environment variable, or in code:

```sh
./build/examples/text_hello --rgba rgb      # rgb | bgr | none
FDK_TEXT_RGBA=rgb ./build/examples/font_browser
```

```c
fdk_text_set_subpixel(FDK_SUBPIXEL_RGB);   /* fdk_text_subpixel() reads it */
```

## Repository layout

```
include/fdk/fdk.h      the entire public API — one header, C17
src/                   core, window, events, renderer, X11 backend, Wayland backend
examples/              runnable apps and focused API examples
tests/clients/         test clients, probes and benchmarks
tests/                 self-tests: mock Wayland compositor, X11 close/resize helper
tools/                 development utilities (wire-format probe vs. libwayland)
Roadmap.md             the phased plan — what ships when
```

## License

FDK is **semi-open** — half open source, half proprietary, by design (see
[LICENSE](LICENSE), `LicenseRef-FDK-SOL-1.0`). The open half: use FDK in any
application — open or closed, free or commercial, no royalties — and
redistribute FDK itself freely with notices intact. The proprietary half:
the "FDK" / "Faded Dream" names, removal of attribution, and derived
toolkits built from FDK's source under a different name require written
permission from the Faded Dream Project. It is not an OSI-approved license
and is not meant to be.
