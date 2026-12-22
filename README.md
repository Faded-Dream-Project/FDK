# FDK — Faded Dream Toolkit

FDK is a fast, reliable GUI toolkit for apps and software, built with minimal
dependencies. It is a from-scratch alternative to GTK and Qt: one plain C
library that lets you open a window, react to input and render a UI on X11
and Wayland.

X11 defaults to xcb. Build with `make X11=xlib` for the compatibility
backend with XIM. Wayland loads `libwayland-client` at runtime.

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
  reentrancy-safe signals with scoped connections (`examples/object_demo.c`)
- **Values and properties**: the `fdk_value` variant (bool, int, double,
  string, object) with conversions and round-trip serialization; typed
  properties on your types with validators, `"notify::name"` signals,
  grouped notifications and bidirectional bindings
  (`examples/property_demo.c`)
- **A main context**: event sources with priorities (custom sources, fd
  watches, idle handlers, monotonic timeouts), nested dispatch, a
  thread-safe post queue with wakeup, run/quit — plus futures with
  progress, cooperative cancellation, dependencies and map/reduce, and
  mutex/cond/once/TLS wrappers (`examples/mainctx_demo.c`)
- **Shared data models**: a list-model interface on the object system
  (stores plus composable filter/sort/slice/join proxies), persistent
  ids, batched mutations and edit transactions, fetch-on-demand, an
  independent selection model, a tree store, and a recycled item
  factory (`examples/model_demo.c`)
- **An application object**: lifecycle hooks (startup/activate/open/
  command-line/shutdown), single instance with argv forwarding,
  background holds, session state, inhibition registry, action groups
  with accelerators, undo stacks with command merging, and state
  machines with history (`examples/app_demo.c`)
- **Event propagation and size negotiation**: capture/target/bubble
  phases with consumption-based arbitration, per-widget event hooks,
  a pinch gesture recognizer, size requests in both directions,
  baselines, and app accelerators bound into window key dispatch
  (`examples/event_phases.c`)
- **The built-in layouts on the manager interface**: the
  stack/box/grid algorithms as a vtable the default path calls and
  fdk_layout_builtin_new installs — custom and built-in managers
  compose (`examples/event_phases.c`)
- **CPU 2D renderer** into an ARGB8888 canvas: fills, rects, lines, circles,
  blending, clipping, anti-aliased vector shapes, damage-driven presentation
- **Text**: built-in TrueType/OpenType rasterizer with system font discovery,
  subpixel (LCD) rendering, gamma/contrast, optional HarfBuzz shaping (dlopen,
  never required), the full UAX #9 bidi reordering, Arabic/Indic shaping
- **The widget layer**: retained tree, stacks/boxes/grids, themes, buttons,
  entries, checkboxes, radios, lists, scrollbars, tabs, the multi-line
  TEXTEDIT editor (undo/redo, selection, clipboard), menus composed from
  popups — with keyboard navigation and an accessibility outline
- **i18n**: message catalogs with plural rules, IME (Wayland text-input,
  X11 Compose and XIM on the Xlib build)
- **System integration**: file dialogs, notifications (raw-C D-Bus client
  or self-drawn toast), `fdk_open_uri`, settings store, async jobs/timers
- **Acceleration**: SIMD kernels with runtime dispatch, optional OpenGL
  present path (GLX/EGL, runtime-loaded, automatic CPU fallback)
- **Wayland** uses a runtime-loaded client library. Tests exercise the
  protocol with a mock compositor and check the marshalled surface requests.

Use [Roadmap.md](Roadmap.md) for the active plan and [KNOWN.md](KNOWN.md)
for implementation notes and verification gaps.

## Design rules

1. **Raw C only — no C++.** The whole toolkit, including future backends, is C17.
   No exceptions, no ABI pitfalls, bindings stay trivial for any language.
2. **One library, minimal dependencies.** The display client targets
   are xcb and `libwayland-client`. The Xlib compatibility build requires `libX11`.
   The renderer and font parser are part of FDK.
3. **No bundled fonts.** FDK ships no fonts of its own; it renders with the
   fonts already installed on the user's system.
4. **Every app is an example.** Each capability FDK gains lands together with a
   runnable program in `examples/` that demonstrates it. FDK's own tools start
   their life as examples too.
5. **A phase ends when `make check` is green** — X11 exercised under Xvfb,
   Wayland exercised against the conformance harness in `tests/`.

## Quick start

Build with a C17 compiler, make and the libxcb development headers.
The compatibility build and independent test clients use Xlib headers.
See [test prerequisites](docs/desktop-report.md) for the extended suite.

```sh
make            # -> build/libfdk.a, build/libfdk.so, all examples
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

Timers and jobs plug into that same loop. `fdk_timer_every(16, on_frame, NULL)`
calls `on_frame` every 16 ms on the main thread, and each time it fired the
`fdk_wait_event()` above returns an `FDK_EVENT_TICK` instead of waiting for
input — so the loop simply draws again (`examples/async_demo.c`). A job,
`fdk_job_run(work, done, user)`, runs `work` on a worker thread and `done`
on the main thread from the same wait; FDK frees the job right after `done`
returned, so clear your pointer inside the callback.

## Examples

| Example | Shows |
| --- | --- |
| `hello_window` | the complete minimal app: window, clear, rects, circles, event loop |
| `draw_primitives` | every renderer primitive, blending, clipping, checkerboards |
| `anim_bounce` | smooth animation, double buffering, frame timing |
| `events_probe` | prints every event FDK delivers — input, resize, close — live |
| `text_editor`, `file_manager`, `settings` | desktop apps with shared preferences |
| `custom_meter`, `custom_layout`, `transition`, `typography` | custom input and drawing, custom layout managers and the assign hook, motion, styled text and icons |
| `gl_surface`, `large_clipboard` | GL rendering and large clipboard transfers |
| `text_hello` | real text from the system fonts: metrics, kerning, UTF-8; keys 1-5 switch subpixel mode and gamma live |
| `bidi_sample` | mixed-direction text: the full UAX #9 reorder + Arabic shaping; without test flags an interactive lab (edit the entry, flip the base direction) |
| `font_browser` | font discovery: sorted, grouped, scrollable, clipped columns |
| `keymap_probe` | the compositor-delivered XKB keymap compiled live |
| `clipboard_demo` | UTF-8 clipboard copy/paste on both backends |
| `cursor_demo` | cursor shapes from the system cursor themes, per-zone |
| `widget_gallery` | retained widget tree: layout, damage redraw, callbacks, theming |
| `calculator` | grid keypad layout + entry display + working arithmetic |
| `theme_preview` | menu popups, list + scrollbar, text view, metric scale, .fdktheme |
| `async_demo` | a timer's ticks drive the redraws; a job on a worker thread reports back |
| `object_demo` | the Phase 1 object system, headless: runtime types, interfaces, casts, signals with details and scopes, weak handles, parent ownership |
| `property_demo` | values, properties with validation and grouped notifications, bidirectional and transform bindings, headless |
| `mainctx_demo` | the main context: priorities, timeouts, an fd watch, cross-thread posts, run/quit, and futures (map/reduce, cancel, dependencies), headless |
| `model_demo` | shared data models: the store, filter/sort/slice/join proxies, selection, tree, item factory, headless and self-verifying |
| `app_demo` | the application object: lifecycle, single instance + forwarding, holds, session, inhibition, actions + accelerators, undo, state machines, headless |
| `event_phases` | event propagation: capture/target/bubble, arbitration, a pinch claim, size requests, baselines, app accelerators — synthetic events, deterministic |
| `csd_demo` | FDK's own title bar: drag to move, edge/corner resize, min/max/close, run-time chrome toggle |
| `ime_test` | input-method layers end to end: preedit at the caret, commits, an on-screen log |
| `i18n_sample` | message catalogs + plural rules; keys r/e switch language, +/- shift the counts through the rule's boundaries |
| `a11y_outline` | the accessibility tree + TAB cycling, with the focused widget echoed in the window |

Examples using the common option parser accept `--frames N`, `--dump FILE.ppm`, `--backend x11|wayland`,
`--wait-close` or `--csd 0|1` (used by the self-tests).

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
examples/              every app is an example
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
