# FDK — Faded Dream Toolkit

FDK is a fast, reliable GUI toolkit for apps and software, built with minimal
dependencies. It is a from-scratch alternative to GTK and Qt: one plain C
library that lets you open a window, react to input and render a UI on X11
and Wayland today — with Windows and macOS planned as the last platforms.

The rule that shapes every design decision: **link FDK, and your app works
without a hitch.** No grabbing 100 libraries along with it. FDK is a single
library (`libfdk.a` / `libfdk.so`), written in raw C, that sustains itself:

| Platform | Dependencies of FDK |
| --- | --- |
| X11 | `libX11` only (the display-server client library) |
| Wayland | `libwayland-client` only (runtime-loaded via dlopen — the compositor's own client library) |

Both are the platform's own client libraries — nothing beyond them, and
nothing at build time. Everything else — windowing, the event loop, the 2D
renderer — is built in raw C inside the one library. Not "avoid
dependencies at all costs", just "never the dependency avalanche of
GTK/Qt". If FDK can do it itself, FDK does it itself. And at the
**FDK 2.0** milestone both drop away entirely: FDK will talk to the X
server and the Wayland compositor directly over the socket
([Roadmap.md](Roadmap.md), "Version strategy").

## Status: Phases 1–7 + widget-system, window-management, standard dialogs, tab overflow, clipboard formats + primary, Wayland DnD target, SNI tray (0.3.0); Windows backend pending a real machine

Session 10: the last three Windows surface gaps are implemented and
compile-verified — the multi-format clipboard (registered formats with
WM_RENDERFORMAT delayed rendering through the app's provider),
drag-and-drop (OLE: an IDataObject served from the clipboard-formats
provider, a minimal IDropSource, DoDragDrop on a dedicated COM thread
so the modal loop cannot freeze the app), and the tray (the
Shell_NotifyIcon bridge: a message-only sink window, NIF_MESSAGE
callback, the click fires on_activate). With session 9's window_ext
surface this completes the Windows API surface; what remains is
runtime verification on an actual Windows machine (documented honestly
in KNOWN.md — nothing runs Windows here). The mingw gate is now
0 errors over all of src/ and the suite stays see `make check` for the live count.

Session 9: the Windows backend's window_ext surface is implemented
(fullscreen, min/max size, transient, opacity, outputs, set_icon,
position, always-on-top — the Win32-native routes: WM_GETMINMAXINFO,
GWLP_HWNDPARENT, SetLayeredWindowAttributes, EnumDisplayMonitors,
CreateIconIndirect/WM_SETICON), and the entire library now
cross-compiles clean under mingw-w64 `-Wall -Wextra -Werror`
(tests/check_win32.sh, wired into `make check` and CI). Three real
cross-compile bugs fell out of the first sweep: tray.c's unix-only
includes, and the D2 helper tails of platform_x11.c and
platform_wayland.c sitting outside their backend guards. What is NOT
claimed: Windows runtime behaviour — no Windows machine exists in
this sandbox, so the implementation follows the documented Win32
semantics and is compile-verified only; the KNOWN.md gap list says
so explicitly.

Session 8: three more KNOWN.md gaps closed. CFF (OTF) fonts load
and rasterise — the Type 2 charstring decoder had two bugs: the
ok-flag gating the run loop was never set true (no charstring ever
executed), and the operand stack was per-call so subroutines never
saw the caller's arguments (Type2 requires a shared stack; the width
allowance is consumed once, top-level only) — all 35 urw-base35
faces verified in the suite. fdk_system_theme_get reads the root's
_NET_WM_COLOR_SCHEME (prefer-dark/prefer-light; unknown honest).
Wayland windows get icons through xdg_toplevel_icon_v1 (one-shot
shm pool, add_buffer, set_icon; the honest failure when the
compositor lacks the protocol) — see `make check` for the live count.

Session 7: the tray's property service is real (GetAll answers
a{sv} with the marshalled IconPixmap a(iiay); single Get answers a
variant) — the shells that poll properties instead of trusting the
New* signals now see a working icon. The reply's DESTINATION field
routing and the queued-message walk were the last two wire bugs
(both found against a live dbus-daemon with the test-side watcher).
KNOWN.md added at the repo root as the permanent state file (the
done-inventory + the honest gaps for the 1.0 rule); PLAN.md retired.
The stale "PARTIALLY IMPLEMENTED" DnD comment in fdk.h corrected —
both Linux backends are done and suite-covered.

Session 6: the Wayland DnD TARGET side landed (KNOWN-ISSUES #3
root-caused: the test mock announced its drag offer with a server
object id outside libwayland's map rules — the connection died
mid-dispatch before any FDK code ran; with a spec-legal id FDK's
drop path works as written: receive, pipe read, widget delivery —
the dnd scenario is in the suite). The tray's StatusNotifierItem
client is REAL now (src/tray.c: the toolkit's own raw-C D-Bus —
Hello, RegisterItem, the New* signals, Activate dispatched on the
app's main thread), verified end to end against a live dbus-daemon
by a test-side fake watcher; the wire rules it now encodes (fields
are 8-aligned structs, 'g' signatures, the SASL reply must be
consumed before BEGIN, Hello precedes every other call) also fixed
the same latent bugs in notify.c's client. Corrupt-PNG fixtures
(bad signature, truncated IDAT, wrong CRC, missing IEND, unknown
critical chunk) assert the decoder rejects them cleanly — 136
passed, 0 failed.

Session 5: XDND v5 finished end to end (the KNOWN-ISSUES #1 crash
root-caused: set_formats read past the caller's mime array; plus the
full protocol: XdndAware, the Enter flags, root->local translation,
the tree-walk target search, the first-type selection request) with
one-process and CROSS-PROCESS probes in the suite, and the widget
hooks (built-in drops for entry/textedit/textview/image/chooser +
the selection drag-out) — 132 passed, 0 failed.

Session 4: the PNG ENCODER (round-trip exact through FDK's own
decoder — it exposed and fixed a real off-by-one in the decoder's
inter-row filters), the multi-format clipboard (images as PNG, file
lists as text/uri-list, arbitrary mimes through one provider
callback; X11 TARGETS/INCR — 70KB through the chunked path in the
two-process probe; Wayland multi-mime sources + per-mime pipe reads
against the mock), and the PRIMARY selection (set/get + entry hooks:
select sets it, middle-click pastes). DnD's widget API and the X11
XDND v5 protocol code are in but the drop path is NOT working
(KNOWN-ISSUES.md); the session bus work (E) is not started. The tray
stubs return NULL with an honest error until E lands.

Since the last status: the standard dialogs (message box with
button sets, confirm, About, colour chooser with RGB sliders + hex +
live preview, font chooser over the font enumeration in a sortable
table — src/dialogs.c, real widgets, keyboard-driven, modal
transients); tab-strip overflow scrolling (into-view on select,
wheel, end arrows); and two real Wayland protocol fixes — the
shutdown now flushes + roundtrips before disconnect (closing with
unread server data got an RST that discarded the client's own
just-flushed requests), and the cursor pool is double-buffered with
per-buffer release tracking (writing an attached wl_buffer in place
tore pixels under load — a genuine wl_buffer contract violation).
Drag-and-drop (D3), clipboard formats beyond UTF-8, the
primary-selection API, the session-bus tray and the file-chooser
portal are NOT implemented — see Roadmap.md.

Newest beyond the phases: heap (unlimited) widget text, dynamic
children with child enumeration/getters/user_data; layout with margins,
min/max sizes, expand weights, overlay/flow containers and a
ScrolledContainer; the entry's full interaction set (caret-by-click,
drag/double-click selection, clipboard, undo/redo, password,
placeholder, on_activate); the list's item management, keyboard
navigation, multi-select and built-in scrollbars; explicit radio
groups; the C widget set (slider, progress, spin, combo, switch,
spinner, separator, group box, status bar, toolbar, expander, link,
tooltips, split pane, tree view, sortable table, calendar) — all in
examples/widget_gallery.c; window management (fullscreen, icon,
min/max size, position, transient parent, opacity, outputs, honest
Wayland limits); focus/enter/leave events, click counts and key-repeat
flags. Drag-and-drop, clipboard image formats, the primary-selection
API, the session-bus tray and the file-chooser portal are NOT
implemented — see Roadmap.md.

Working **today**, in this repository:

- **Windows** on X11 and Wayland with one API (`fdk_window_create`, present, close,
  resize), CSD chrome, minimize/maximize, DPI/fractional scale (see Roadmap.md)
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
  X11 XIM + built-in Compose)
- **System integration**: file dialogs, notifications (raw-C D-Bus client
  or self-drawn toast), `fdk_open_uri`, settings store, async jobs/timers
- **Acceleration**: SIMD kernels with runtime dispatch, optional OpenGL
  present path (GLX/EGL, runtime-loaded, automatic CPU fallback)
- **Wayland through libwayland-client** — runtime-loaded
  (`src/wayland_client.h`); the wire conventions are verified against the
  reference implementation (`tools/wire_check*.py`,
  `tools/wl_commit_check.py`), and the wl_surface request table was
  byte-verified against a real weston 14.0.2 headless compositor
- **Examples for every app**: everything FDK can do is a runnable example
  in `examples/`

Planned next (details, acceptance criteria and progress: [Roadmap.md](Roadmap.md)):
text via system fonts and a built-in TrueType rasterizer, the widget system, i18n,
CPU (SIMD) and GPU (OpenGL-first) acceleration, the application APIs, then Windows and
macOS last.

## Design rules

1. **Raw C only — no C++.** The whole toolkit, including future backends, is C17.
   No exceptions, no ABI pitfalls, bindings stay trivial for any language.
2. **One library, minimal dependencies.** X11: `libX11`. Wayland:
   `libwayland-client`, loaded at runtime. No pthread requirement, no
   fontconfig, no xkbcommon, no glib, no ICU — ever. Capabilities that
   would normally be a dependency (font rendering, keymaps, Unicode, text
   shaping) get built into FDK instead.
3. **No bundled fonts.** FDK ships no fonts of its own; it renders with the
   fonts already installed on the user's system.
4. **Every app is an example.** Each capability FDK gains lands together with a
   runnable program in `examples/` that demonstrates it. FDK's own tools start
   their life as examples too.
5. **A phase ends when `make check` is green** — X11 exercised under Xvfb,
   Wayland exercised against the conformance harness in `tests/`.

## Quick start

Requirements: a C17 compiler, `make`, and (only for the X11 backend) the X11
client headers. Plain `make` — no cmake, no meson, no configuration step.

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
| `csd_demo` | FDK's own title bar: drag to move, edge/corner resize, min/max/close, run-time chrome toggle |
| `ime_test` | input-method layers end to end: preedit at the caret, commits, an on-screen log |
| `i18n_sample` | message catalogs + plural rules; keys r/e switch language, +/- shift the counts through the rule's boundaries |
| `a11y_outline` | the accessibility tree + TAB cycling, with the focused widget echoed in the window |

Run any of them with `--frames N`, `--dump FILE.ppm`, `--backend x11|wayland`,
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
