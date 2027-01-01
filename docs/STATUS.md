# Verification status

Run `make check` for current results. The table distinguishes local checks
from release gates. See the [desktop report](desktop-report.md) for scope and reproduction steps. A green build alone cannot establish visual parity.

| Work | Status | Evidence or required check |
| --- | --- | --- |
| A0 Hosted failure reproduction | PARTIAL | Noble user namespaces, workflow package payloads extracted without maintainer scripts. The default POSIX compiler linked successfully. Forcing MSVCRT format checking reproduced the diagnostic. Changing the available font reproduced the layout mismatch. |
| A1 Windows cross-link | DONE+VERIFIED | `tests/check_win32.sh --require x86_64-w64-mingw32-gcc-posix` links the library and Windows examples. Real Windows runtime unverified. |
| A2 Textview natural dimensions | DONE+VERIFIED | `tests/selftest.py` drives `layout_probe` with fixed advances, including a shorter line wider than its predecessor. |
| A3 Independent results | DONE+VERIFIED | A temporary incorrect layout expectation failed with exit status 1 while the remaining suites ran through the install check. |
| A3 Concurrent resize and temporary files | DONE+VERIFIED | Concurrent self-tests and simultaneous `tests/live_resize_check.py` runs under Xvfb. The original intermittent failure was not traced to a unique cause. |
| A3 Font isolation | DONE+VERIFIED | `tests/selftest.py` uses generated UI and text fixtures. Matching full-suite totals on Noble with and without system TrueType and OpenType fonts. The font scanning benchmark deliberately enables system discovery. |
| B0 Built-in styles and semantic tokens | DONE+VERIFIED | `tests/design_test.c` checks the three palettes, accent states and extended theme loading. The original widget theme remains ABI-compatible. |
| B0 Live settings | DONE+VERIFIED | `tests/fake_portal.py` checks fragmented replies, live colour changes, environment overrides and window pixels on Xvfb and mock Wayland. A private dbus-daemon routes a second transcript. XSETTINGS tests cover selection ownership, truncation and both byte orders. |
| B0 Desktop integration limits | PARTIAL | The test portal implements ReadOne and SettingChanged. No real desktop portal, service restart, or visual review on a physical monitor. Automatic metric scaling and application-wide restyling remain in B2 and B5. |
| B1 Rounded coverage, gradients, shadows, clips, images | DONE+VERIFIED | [Drawing and limits](rendering.md). `tests/effects_check.py` compares analytic coverage, gradient endpoints, mask groups, blur energy, fractional image samples and RGB readback on Xvfb CPU, llvmpipe GLX and mock Wayland. |
| B1 Render pipeline | PARTIAL | The new samplers use premultiplied intermediates. Existing canvas storage is straight ARGB. General stroke joins and caps, a standalone image blur and hardware GPU verification remain outstanding. |
| B1 Damage | PARTIAL | `tests/effects_check.py` counts buffer commits after repeated idle presents. Animated widget damage still needs its own checks. |
| B1 Text, colour glyphs and markup | PARTIAL | Noto Color Emoji pixel test and styled runs. No editable rich document model. |
| B2 Scaling | PARTIAL | XSETTINGS checks and output selection arithmetic. Mixed-DPI physical output and sharpness checks remain open. |
| B3 Clock, motion, keyboard and gestures | PARTIAL | Timer and reduced-motion tests, X11 layout changes and Weston repeat. Contact sequences use synthetic callbacks. |
| B4 Chrome, menus and popups | PARTIAL | Xvfb CSD interactions and selected menu ink in three palettes. Desktop edge placement and visual review remain open. |
| B5 Controls, editing, symbols | PARTIAL | Entry and textedit regressions, icon parser and pixel tests. XIM callbacks use simulated commits. |
| B5 AT-SPI bridge | PARTIAL | Private accessibility bus and registry with live queries, text and actions. Screen-reader and event coverage remain open. |
| B6 Showcase applications | PARTIAL | Three runnable apps with file and preference tests. No reviewed per-theme screenshots. |
| B7 CPU performance | DONE+VERIFIED | [Paired CPU comparison](performance.md) using `tools/compare_cpu.py` for the design and initial renderer slices. Repeat for each subsequent slice. |
| B7 Parser fuzzing | PARTIAL | `make fuzz` includes theme files, XSETTINGS, portal signals and replies. Icon, markup and AT-SPI parsers remain outstanding. |
| B7 Goldens and pacing | NOT STARTED | Require reviewed images, difference statistics and a cadence test. |
| B8 Guides and scaffolding | PARTIAL | [Guide](getting-started.md), [API index](api-reference.md) and installed prefix template build and launch. Detailed contracts still needed for some APIs. |
| C xcb migration | PARTIAL | XCB is the only X11 backend. Native XIM remains open. |

Windows cross-linking, Xvfb, the Wayland mock and nested Weston cover
different paths. Native Windows and macOS, physical GPU drivers, mixed-DPI
monitors and a screen reader still need testing.

## Session notes (2026-12-31)

Where the Phase 3 and Phase 4 work stands, for the session that
continues it. Commit ranges: `f74e515` (CI fixes), `a5ca37a` (item 4,
animation), `4046b5e` (item 5, drawing primitives), `5c3aff0` (GDEF,
lookup flags, Arabic joining), `3faf694` (the HarfBuzz bridge retired;
`9acad66` in between carries the bridge's deletion without the caller's
change and does not link — use `3faf694` or later).

Done and ticked: Phase 3 items 4 (animation) and 5 (drawing
primitives), item 6 (the own shaping engine: GDEF, the lookup flags,
the Unicode joining of the cursive scripts, GSUB 1–8, GPOS 1–9,
libharfbuzz as the test suite's reference only, `tests/hbref.h`; the
complex-script shapers of `4ddf9d4`..`5c5ae3c` — Arabic and Syriac
with the stretch and the presentation-form fallback, Indic, the
Universal Shaping Engine, Khmer, Myanmar, Thai and Lao, Hangul,
Hebrew — agree with libharfbuzz 10.2 on every installed font and
corpus string, the sweep of 1,927 fonts over 86 script groups),
item 12 (Vulkan optional, reason recorded). The variable font code
applies `avar` (version 1 part), rounds the HVAR delta as libharfbuzz
does and infers the deltas of unnamed points.

Next, in order:

1. Phase 3 item 7 (fonts): the remaining variable font open is VVAR
   (vertical metrics are not read at all; nothing can exercise it).
   Done since the notes above: the colour bitmap formats of CBLC/CBDT,
   the interpolation of unnamed points (`tests/varfix_regression.c`),
   hyphenation (`src/hyphen.c`, `tests/hyphen_regression.c`, the
   pyphen comparison in the self test, `examples/hyphen.c`), `MVAR`
   (`tests/mvar_regression.c`), CFF2 outlines
   (`tests/cff2_regression.c`; fontTools' instancer ignores a private
   DICT's `vsindex`, so the fontTools comparison of the fixture runs on
   an equivalent copy with the subtables swapped), `avar` version 2
   (`tests/avar2_regression.c`) and the `hmtx` left side bearing of
   TrueType glyphs (a check in `varfix_regression`).
2. Phase 3 item 8 (reference comparisons): libharfbuzz is done
   (`tests/hbref.h`, the layout regression, `tests/clients/otl_compare.c`);
   Pango (the system's library through ctypes) and Qt (PyQt5 in a venv,
   `FDK_QT_PATH`) are compared for layout (`tests/reference_layout.py`,
   `tests/clients/layout_dump.c`, 42 lines against Pango and 86 against
   Qt, Chinese in Noto Serif SC against both) and for the canvas painter
   (`tests/qt_canvas.py`, `tests/clients/canvas_scene.c`), in the self
   test when installed. Open under the item's general line: signals,
   accessibility trees and failure paths against reference programs.
3. Phase 3 items 9 (images and colour: the EXIF orientation is done;
   open: ICC colour profiles, metadata, high bit depths in the canvas,
   incremental decoding, vector export), 10 (scene graph and GPU —
   no GPU here; the CPU paths and the GL fallbacks are testable, a
   hardware run is not), 11 (wide gamut and HDR on the platform side).
4. Phase 4 items 13–26 (widgets), batch by batch. Done since the notes
   above: the Display family — the picture's fit modes (fill, contain,
   cover, scale-down, centre), the spinner on the frame clock with an
   example and an animation check, the level bar, the seven-segment
   number, the info bar and the rich text label with links
   (`src/widget_display.c`, `tests/clients/display_widgets_test.c` run
   by `tests/display_check.py`, `examples/display_widgets.c`), and the
   Buttons family (`src/widget_buttons.c`, `tests/clients/buttons_test.c`,
   `examples/button_family.c`), and the Input family (`src/widget_input.c`,
   the entry features at the end of `src/widget_entry.c`,
   `tests/clients/entry_features_test.c`, `tests/clients/input_widgets_test.c`,
   `examples/input_widgets.c`), and the Text family's commands
   (`tests/clients/textedit_commands_test.c`: public undo/redo, line
   numbers, find/replace_all, marks; open under the row: styled tags and
   a buffer beyond one contiguous document), and the table's column
   resizing (dragging a header edge; `fdk_widget_table_set_column_width`),
   and the Containers family's stack, revealer and form
   (`src/widget_containers.c`, `tests/clients/containers_test.c`,
   `examples/containers.c`), and the emoji chooser (`src/widget_emoji.c`,
   checked in the containers test). Next: Lists (virtualized list, grid
   and column views, in-place editing, column reordering), the remaining
   Containers (aspect-ratio and centre layouts, dock widgets), Menus and
   bars (header bar, action bar, movable toolbars, popovers), Dialogs
   (folder and multi-file selection, portal chooser, input, progress,
   wizard, app chooser, shortcuts window, print), Other (graphics view,
   media controls).

   The exact next item: the Lists family's in-place editing — a
   double-click on a table cell (the branch at the end of the TABLE
   case of `fdk__data_click` in `src/widget_data.c`, which already
   reports `on_activate`) opens an FDK_W_ENTRY over the cell; the table
   is not a container, so its absolutely positioned child needs an
   assign of its own (as `assign_abs_children` does for containers),
   Enter commits through `fdk_widget_table_set_cell` and Escape
   closes. Then column reordering (a drag of a header's text moves the
   column; `col_w`, `cols` and every row's cells move with it), a
   virtualized list (rows asked for through a callback:
   `fdk_widget_list_set_model(list, count, fetch, user)`) and a grid
   view with a widget in a cell (the flow's assign over a column
   count). After Lists: the remaining Containers (aspect-ratio and
   centre layouts as two small containers beside the form; dock
   widgets and tool boxes), Menus and bars (a header bar with titles
   and window controls, an action bar, movable toolbars, popovers on
   the menu popup code), Dialogs (a multi-select and a folder mode of
   the self-drawn chooser, the portal file chooser's request protocol,
   input, progress, wizard, app chooser and shortcuts windows, print
   and page setup), Other (a graphics view of interactive items on the
   retained scene, media controls over the animated picture player).
   Phase 3 item 9 still has ICC colour profiles, metadata, high bit
   depths in the canvas, incremental decoding and vector export open;
   the canvas comparison with Qt has the gradient's vector kernel open;
   the general reference-program comparison (signals, accessibility
   trees, failure paths, counts) is open under Phase 3 item 8.

Open problems:

- The emoji chooser's glyphs need an emoji font of the system: the
  test font has none, so the test checks the panel, the filters, the
  choices and the keyboard, not the glyph pixels.
- A rich text label is not selectable, and the AT-SPI bridge gives the
  new widget kinds its default role (the a11y outline lists them by
  type).

Open problems:

- `make check` fails three GL scenarios in the sandbox only (no
  libGL/libEGL here); they pass on the runner.
- The examples check's capture of `icon_browser` stayed black for 2.5 s
  on the runner twice (`4046b5e`, `ee18f91`) and passed other times;
  the check now waits up to ten seconds and reports the client's state
  (`9acad66`). If it fails again, the message names the wait channel.
- The shapers (Arabic and Syriac, Indic, the Universal Shaping
  Engine, Khmer, Myanmar, Thai and Lao, Hangul, Hebrew) follow
  HarfBuzz 10.2: the sweep over the 1,927 installed fonts agrees
  with libharfbuzz on every string of every script group. Open in
  the shaping engine: the GPOS device tables (a variable font's
  positioning deltas away from the default coordinates), the
  Windows-1256 fallback, vertical text.
