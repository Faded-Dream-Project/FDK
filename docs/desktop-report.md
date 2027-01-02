# Desktop implementation and test report

Linux builds include XCB and Wayland. XCB supports Compose but lacks native XIM.

## Reproduce the checks

On Linux install a C17 compiler, make, binutils, pkg-config, libxcb
with its shape, randr and xinput extensions, libwayland-client, Python 3,
Xvfb, Mesa software GL and EGL, D-Bus, gdbus and the AT-SPI registry. Install MinGW-w64 for
the cross-link check. The extended desktop target also needs Weston with
its X11 and headless backends and kiosk shell, xdotool, xwininfo, XTEST, setxkbmap,
xkbcli, XKB layout data and a Noto Color Emoji font. All external test
clients run outside the library.

```sh
make check
make check-desktop
make fuzz
readelf -d build/libfdk.so | grep NEEDED
```

Set `EMOJI_FONT` and `XKB_COMPILE` on the make command line if the font or
keymap compiler is installed elsewhere. (XCB is the only X11 backend; the
Xlib one was removed, so `X11=xcb` is the default and the only choice.)
To instrument a clean tree, run the following.

```sh
export X11=xcb
export CFLAGS='-fsanitize=address,undefined,leak -fno-omit-frame-pointer -g'
export OPT=-O1
reports=$(mktemp -d)
export ASAN_OPTIONS="halt_on_error=1:detect_leaks=1:log_path=$reports/asan"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1:log_path=$reports/ubsan"
export LSAN_OPTIONS="suppressions=$PWD/tests/lsan.supp:print_suppressions=0"
make all clients regressions build/editor_regression build/menu_regression
python3 tests/selftest.py
sh tests/desktop_apps.sh
ls -la "$reports"
```

The existing LSan suppression matches Mesa's GLX module. No suppression
was added. A clean run must also leave the reports directory empty.
The early phase runs combined the full ordinary suite and fuzzing with
instrumented C regressions (two, four and six respectively). The desktop
pass expanded sanitizer testing to the full self-test and app runs.
The self-test ran 277 checks on CI on 2027-01-02 (169 when this report
was first written), none failing, and includes a Wayland protocol
simulator. That count does not measure hardware coverage. Fuzzing at
3,000 iterations per seed over 100 seeds produced 35,262 accepted
decodes and no crash on the same run: the image decoders (PNG, JPEG,
GIF, WebP, TIFF, BMP, ICO, TGA), fonts, SVG documents and their
animations, design themes and icon themes, XSETTINGS and portal
messages. AT-SPI messages still have no fuzz target.

## 1. Input and shortcuts

- The keyboard regression originally failed 13 fixture checks and 12
  checks with a generated map. Wayland now binds seat version 4 when
  available, handles repeat delay, rate and cancellation, reads latched
  modifiers and layout groups, and uses Mod1 for Alt and Mod4 for Logo.
  The generated keysym table is built into FDK. Only the generator needs
  xkbcommon. The four-layout us,ru,de,ro test covers Cyrillic, Romanian,
  AltGr, latched Shift, dead acute and composition. It feeds an actual
  map into callbacks. XTEST on Xvfb separately produced a, ф, @ and ă.
- A nested Weston server under Xvfb received held and released keys
  through xdotool. The client saw repeat, release and modifier masks
  4 and 8. This also exposed incorrect protocol metadata and an invalid
  surface access on focus changes. The mock now follows the seat and
  data-device wire layouts used by the real client.
- Ctrl+W originally drew a label without dispatching the command.
  Menu labels now bind exact-modifier shortcuts through widget dispatch.
  A 90-byte simulated XIM commit originally yielded no text on the Xlib
  backend, which has since been removed (XCB is the only X11 backend and
  carries no native XIM transport; the IME events serve Wayland's
  text-input protocol and the public IME API). A growing event queue
  preserves bursts of 800 events and removes pending events for
  destroyed windows.
- **Open work.** The keymap interpreter handles four groups and four
  levels. It lacks arbitrary XKB type and action interpretation. XCB has
  Compose but lacks a native XIM transport. The Xlib callback test does
  not establish compatibility with a live input method. Test IBus or
  Fcitx composition, cancellation, focus switches and candidate positioning.
  The public inline event buffer limits preedit to 63 bytes. Enlarging
  that field in place would change the ABI.

## 2. Application APIs

- [Custom meter](../examples/custom_meter.c) uses measure, draw, focus,
  input and accessibility callbacks plus mutable table and tree models.
  Model tests cover sorting, deletion, clearing, hidden tab focus and
  1,000 FIFO callbacks posted from a worker. Cross-thread posting needs
  the threaded implementation. The caller must stop producers before
  shutdown.
- The large transfer originally truncated or stalled. Independent clients
  exchanged 2,097,171 bytes under Xvfb and Weston. X11 uses INCR and
  Wayland drains pipes while servicing outgoing writes. Abandoning a
  Wayland paste could terminate the owner with SIGPIPE. The cancellation
  regression now survives. The allocating text reader returns memory
  the caller frees. Lengths must fit an int. Parallel X11 INCR requests
  and large PRIMARY selections lack comparable coverage. Wayland has 16
  outgoing writer slots. Its local-owner round trip can exceed the
  requested timeout if the server stalls.
- [GL surface](../examples/gl_surface.c) uses a dedicated GPU window.
  The Wayland EGL platform constant was wrong. Mesa llvmpipe now
  returns a cyan pixel (0, 255, 255) under Xvfb and nested Weston.
  This tests software rendering; on 2027-01-01 a native Wayland session
  (labwc 0.8.3, wlroots 0.18.2, NVIDIA GeForce GTX 1050 Ti, driver
  550.163.01) returned the same cyan pixel with the NVIDIA renderer.
- On the same native Wayland session (one 1920x1080 output at scale 1,
  OpenGL 4.6.0), explicit `--backend wayland` runs passed the
  CPU-presented paths: `gl_area_probe` (37 PASS, 0 FAIL; it notes the
  GL window presents on the CPU), `gl_area` with frames up to 100 and
  a captured window, `scene_gallery` at `--frames 30`, and
  `hello_window` frames with dumps. That first session found defects in
  the GPU paths: `gl_area_probe` with `FDK_RENDER=gpu` failed only its
  X11 `XGetImage` capture, the example's pause/resume button did not
  dispatch, repeated GPU frames (five or more in `gl_area` and
  `hello_window`) timed out, and `scene_gpu_probe` lost its first frame
  before the Wayland configure. Those fixes are in commit `7bec899` and
  were verified on the GPU on 2027-01-02 in the native labwc session
  (labwc 0.8.3, wlroots 0.18.2, NVIDIA GeForce GTX 1050 Ti, driver
  550.163.01, one 1920x1080 output at 143.996 Hz, scale 1): the
  300-frame GPU freeze matrix exited 0 in 15 of 15 runs;
  `first_frame_probe --backend wayland` reported 3 PASS, 0 failures;
  `scene_gpu_probe --backend wayland` and
  `FDK_RENDER=gpu gl_area_probe --backend wayland` reported 0 failures,
  each with one expected SKIPPED because the compositor's copy of the
  window cannot be read on Wayland; a covered `hello_window --frames
  600` run exited 0; and the pause/resume button stopped and resumed the
  triangle (confirmed on screen; stdout printed `gl area: paused` and
  `gl area: resumed`). The swap-count diagnostic for `hello_window
  --frames 120` counted 118–120 `swapped=1` (six of the last eight runs
  120, two 119), not always 120 — commits, not presents: a present made
  while the compositor still owes the callback of the frame before is
  kept and committed with the next swap, so a few presents share one
  and none is lost (the debug output now accounts for every present;
  the exact check is in KNOWN.md gap 7) — and `perf_scene` reported `path=gpu`,
  `pacing=frame-callback`, the NVIDIA renderer but 51.7 fps (400 moving
  nodes) and 49.6 fps (20 moving) on the 144 Hz output (earlier 40.9 and
  39.7), not near its refresh; those two criteria remain open.
- The embeddable GL area is now
  implemented and was run on X11 with a physical NVIDIA GPU (GTX 1050
  Ti, driver 550.163.01); context recovery after driver reset remains
  separate work.
- X11 drag-and-drop file promises (`XdndDirectSave0`) are implemented
  for both source and target through `fdk_drag_set_filename` and
  `fdk_drop_set_save_dir`. `tests/selftest.py` runs two-process Xvfb
  cases for exact contents, percent-encoded UTF-8 destination URIs,
  refusal `E`, failure `F`, `F` falling back to `application/octet-stream`,
  existing-file preservation, atomic temp cleanup and property/selection
  cleanup, alongside raw-Xlib peers (`xds_peer.c`) that assert the wire
  atoms, property type/format, selection conversion and one-byte
  STRING/8 replies. Unsafe basenames and destination URIs are refused
  and cannot write outside the application's save directory. Wayland
  has no XDS protocol; the capability is false and both calls fail
  honestly naming the backend, asserted by the `capwl` scenario.
- [Events probe](../tests/clients/events_probe.c) reports Wayland fractional
  scrolling, touch, two-contact pan, pinch and rotation, and tablet
  pressure, tilt and buttons. Only synthetic callback sequences cover
  contacts and pen input. The implementation tracks up to 32 contacts.
  X11 receives touch and tablet frames through XInput 2.2 as well
  (`xcb-xinput`, linked); native touchpad gesture protocols also remain
  open. A drag-source request
  capture caught an invalid opcode and missing origin surface. The
  corrected request uses a separate source. Real Wayland drag-out and
  cancellation still need an independent target and pointer grab.

## 3. Rendering, scale and accessibility

- Wayland tracks up to eight outputs and uses fractional-scale and
  viewporter when offered. X11 uses XSETTINGS for DPI. Tests cover
  XSETTINGS and scale arithmetic, including 150/120. Headless Weston at 2× configured an 800×500 surface and the client allocated 1600×1000 buffers. Mixed-DPI output
  transitions, physical sharpness and independent X11 per-output changes
  remain unverified. Test dragging between 100%, 125%, 150% and 200%
  monitors while resizing and using pointer input.
- [Transition](../examples/transition.c) exercises timer-driven curves,
  cancellation and reduced motion. The tests check callback behaviour.
  Frame pacing needs measurements against an actual display clock.
- [Typography](../examples/typography.c) shows styled text runs and
  currentColor icons. The Noto font initially failed to load. Its pixel
  test counted 2,069 coloured pixels and advance 60. The bitmap reader
  supports CBLC index 1 and CBDT format 17 PNG; the COLR and sbix colour
  tables are not read. Automatic emoji fallback through the system's
  fonts and the layout of the emoji sequences (ZWJ sequences, flags,
  keycaps, tag sequences) are in and tested
  ([fallback_regression](../tests/fallback_regression.c),
  [emoji_layouts_regression](../tests/emoji_layouts_regression.c)).
  Styled runs share one baseline, and rich paragraphs wrap with per-run
  attributes ([`examples/paragraph.c`](../examples/paragraph.c)); an
  editable rich document model is still missing. SVG supports a bounded
  static subset documented in the [API reference](api-reference.md):
  every path command including arcs and a transform on every shape; it
  lacks gradients, filters and CSS.
- On 2027-01-02 the full `otl_compare` sweep over 2,466 installed fonts
  found every script in agreement with libharfbuzz (0 glyph, cluster or
  position differences; no variable fonts installed: 0 fonts, 0
  instances). With
  `FDK_TEST_CJK_FONT=/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc`,
  `paragraph_regression` reported 0 failures and 0 skips and
  `cff_regression` reported OK; the vertical Japanese/Chinese column
  including 中文 was confirmed visible in `examples/paragraph` on native
  Wayland. The earlier 39 differing fonts (36 Noto Looped Thai UI, two
  DejaVu Sans Bold Oblique, Noto Nastaliq Urdu Bold) are fixed.
- Chrome metrics, switch styling, popup colours and menu contrast changed.
  Selected menu text went from zero matching foreground pixels to 96 in
  each of three palettes. Separator-only navigation previously timed out.
  Full visual review, popup edge placement under desktop window managers
  and per-control state goldens remain open.
- [Accessibility outline](../tests/clients/a11y_outline.c) exports one window
  when supplied a Unix accessibility bus address. A private D-Bus session
  with a real AT-SPI registry and gdbus checked registration, children,
  roles, names, text ranges, clicking and checkbox activation. It lacks
  comprehensive state and change events, Component, Selection, EditableText,
  automatic discovery and simultaneous window exports. Test with Orca
  after implementing those interfaces. Registry queries alone cannot
  establish screen-reader usability.

## 4. Backend, applications and audit

The X11 build (XCB) reached 277 passed and 0 failed in CI's self-test on
2027-01-02; it was 155, then 166 and 169 when this report was first
written. Tests use an independent Xlib connection for XCB pixel readback.
The XCB shared object's dynamic dependencies from readelf are
libxcb.so.1, libxcb-shape.so.0, libxcb-randr.so.0, libxcb-xinput.so.0,
libm.so.6 and libc.so.6. The archive contains platform_xcb.o and
platform_wayland.o. Only test clients use Xlib. Dynamic metadata excludes
runtime loads, including Wayland and the GL and EGL driver libraries.
The optional HarfBuzz bridge that once carried the shaping was removed:
the built-in shaper (src/otlayout.c, src/font.c) replaced it, and
libharfbuzz is loaded by the tests alone (tests/hbref.h) as the reference
the shaper is compared with. Other X11 visuals beyond the tested
little-endian 32-bit pixel path and desktop window manager interactions
still need coverage.

The [tutorial](getting-started.md) uses an installed prefix and
[project template](../templates/desktop). The header index
([api-reference.md](api-reference.md), regenerated by
`scripts/fix_apiref.py`) holds 828 entries and misses none of the
declarations it matches; fdk.h declares 1,058 functions, callbacks and
values under FDK_API. The static template originally failed with
an unresolved xcb_intern_atom. Private pkg-config flags now carry backend
and thread dependencies. The index links declarations and comments.
Some older APIs still need individual error and ownership contracts.

- The editor read only 262,143 of 440,000 bytes. It now reads a complete
  file, rejects embedded NUL, saves via POSIX temporary file and rename,
  prompts on dirty quit, and supports find, replace and tab renaming.
  It retains eight tabs and 1,024-byte path storage. External edit
  detection, preservation of extended metadata and crash recovery
  remain open.
- The file manager browses, sorts, opens and creates folders. Settings
  persists wrapping and hidden-file preferences. Tests use isolated
  directories and check on-disk results. These apps lack a background
  file operation queue, trash and undo, filesystem watching and live
  cross-process preference notifications. They exercise a limited set
  of desktop workflows.
- The audit added close cancellation, selection queries and replacement,
  dynamic focus traversal, tab storage and event queue growth. Regressions
  caught truncated 300,000-byte paste and cut, split UTF-8 selections and
  byte limits, stale undo storage, multiple edit callbacks, reverse traversal
  and password disclosure through accessible names. These cases now
  have automated checks.
- MinGW linked the library and all 48 Windows-capable examples (with
  both the posix and the win32 thread models). No Windows
  runtime was available to exercise clipboard, shell integration, DPI,
  keyboard or GPU behaviour. macOS remains a stub because AppKit and a
  macOS runtime were unavailable. On 2027-01-01 the embeddable GL area
  was run on X11 with a physical NVIDIA GeForce GTX 1050 Ti (driver
  550.163.01, OpenGL 4.6.0): a GL-presented window and the GL area
  probe both rendered on the GPU. The 2027-01-02 follow-up in native
  labwc on the same GPU verified the Wayland GPU fixes (15/15 freeze
  runs exited 0; `first_frame_probe`, `scene_gpu_probe` and
  `gl_area_probe` passed with the expected Wayland capture skips; the
  covered 600-frame `hello_window` exited 0; the CJK paragraph and
  `gl_area` pause/resume were confirmed on screen; the font sweep found
  0 differences over 2,466 fonts), but the `--frames 120` swap count
  was 118–120 rather than always 120 and `perf_scene` measured about
  40–52 fps against a 144 Hz output. Physical Mesa testing, real touch
  and pen devices, mixed-DPI displays and live desktop input methods
  remain necessary before release.
