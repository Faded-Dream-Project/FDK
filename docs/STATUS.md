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
| B1 Render pipeline | PARTIAL | The new samplers use premultiplied intermediates. Existing canvas storage is straight ARGB. General stroke joins and caps, a standalone image blur and hardware GPU verification beyond the X11 and partial native-Wayland NVIDIA checks remain outstanding. |
| B1 Damage | PARTIAL | `tests/effects_check.py` counts buffer commits after repeated idle presents. Animated widget damage still needs its own checks. |
| B1 Text, colour glyphs and markup | PARTIAL | CBDT/CBLC colour emoji pixel test, automatic emoji fallback and emoji sequence layouts, styled runs and wrapping rich paragraphs. COLR and sbix colour fonts are not read; there is no editable rich document model. |
| B2 Scaling | PARTIAL | XSETTINGS checks and output selection arithmetic. Mixed-DPI physical output and sharpness checks remain open. |
| B3 Clock, motion, keyboard and gestures | PARTIAL | Timer and reduced-motion tests, X11 layout changes and Weston repeat. Contact sequences use synthetic callbacks. |
| B4 Chrome, menus and popups | PARTIAL | Xvfb CSD interactions and selected menu ink in three palettes. Desktop edge placement and visual review remain open. |
| B5 Controls, editing, symbols | PARTIAL | Entry and textedit regressions, icon parser and pixel tests. XCB has no native XIM; the IME events are checked through Wayland's text-input protocol. |
| B5 AT-SPI bridge | PARTIAL | Private accessibility bus and registry with live queries, text and actions. Screen-reader and event coverage remain open. |
| B6 Showcase applications | PARTIAL | Three runnable apps with file and preference tests. No reviewed per-theme screenshots. |
| B7 CPU performance | DONE+VERIFIED | [Paired CPU comparison](performance.md) using `tools/compare_cpu.py` for the design and initial renderer slices. Repeat for each subsequent slice. |
| B7 Parser fuzzing | PARTIAL | `make fuzz` covers the image decoders, fonts, SVG documents and animations, design and icon themes, XSETTINGS and portal signals and replies (100 seeds, 35,262 accepted decodes on CI). AT-SPI messages have no fuzz target. |
| B7 Goldens and pacing | NOT STARTED | Require reviewed images, difference statistics and a cadence test. |
| B8 Guides and scaffolding | PARTIAL | [Guide](getting-started.md), [API index](api-reference.md) and installed prefix template build and launch. Detailed contracts still needed for some APIs. |
| C xcb migration | PARTIAL | XCB is the only X11 backend. Native XIM remains open. |

Windows cross-linking, Xvfb, the Wayland mock and nested Weston cover
different paths. Native Windows and macOS, physical GPU drivers beyond the
X11 and native-Wayland NVIDIA checks, mixed-DPI monitors and a screen reader
still need testing. The 2027-01-01 X11 run used an NVIDIA GeForce GTX 1050
Ti (driver 550.163.01, OpenGL 4.6.0) for the GL area. The follow-up native
Wayland session (labwc 0.8.3, wlroots 0.18.2, one 1920x1080 output at
143.996 Hz, scale 1) on the same GPU verified the fixes: the 300-frame GPU
freeze matrix exited 0 in 15 of 15 runs, `first_frame_probe` and
`scene_gpu_probe` passed (the latter with one expected skip reading the
compositor's copy), `gl_area_probe` passed with one expected Wayland
capture skip, the covered 600-frame `hello_window` run exited 0, and the
vertical CJK paragraph and `gl_area` pause/resume were confirmed on
screen. The `hello_window --frames 120` swap diagnostic counted 118–120
(six of the last eight runs 120, two 119) rather than always 120, and
`perf_scene` reported `path=gpu`, `pacing=frame-callback` and the NVIDIA
renderer but only 39.7–51.7 fps on the 144 Hz output; those two checks are
not fully met. The font sweep found 0 differences over 2,466 fonts.

## Session notes (2027-01-01/02)

Where the Phase 3 and Phase 4 work stands, for the session that
continues it. The history was rewritten once (`1bc7477` and earlier: every
commit by FemBoyGamerTechGuy, no co-author lines; the hashes below are
the rewritten ones). Earlier commit ranges: `d4e4f10` (CI fixes), `d345791`
(item 4, animation), `afa5ef2` (item 5, drawing primitives),
`80d5ce4` (GDEF, lookup flags, Arabic joining), `f720f02` (the
HarfBuzz bridge retired; `863ca64` in between carries the bridge's
deletion without the caller's change and does not link — use
`f720f02` or later), `8546c81`..`72d5195` (the complex-script
shapers), `4ad03e5` (the roadmap's shaping entries).

The work order in force numbers the items afresh: Phase 3 items 1–10,
Phase 4 items 11–21 (Roadmap.md's sections keep their own lines).

Phase 3, done and ticked in this order of work:

1. The CI run of the first commit was red (the shaping regressions
   needed a display): `2097cfe` made them run without one; green since.
2. Embedded bitmaps (EBLC/EBDT/EBSC, `8c8c266`) and the vertical
   metrics with variations (vmtx, VORG, VVAR, `7268495`).
3. The device tables of GPOS (VariationIndex and hinting tables,
   anchors of formats 2 and 3), compared with libharfbuzz on a
   generated two-axis font at three sizes and six coordinates, with
   kerning, placements and mark cases; `otl_compare` now shapes every
   variable font at its instances. On the way: the fixtures' `fvar`
   headers were invalid (instance size), which had made libharfbuzz
   compare the default instance only, and the region evaluation of
   the item variation stores dropped single-axis regions in
   multi-axis fonts at other coordinates (fixed; real-font evidence
   in docs/rendering.md).
4. The Windows-1256 Arabic fonts (HarfBuzz's hand-coded table for the
   pre-Unicode fonts of Windows, with its detection;
   `tests/win1256_regression.c` against a build of libharfbuzz with
   the fallback on — `/tmp/hbwin/lib/libharfbuzz.so.0`, built from
   the 10.2.0 tarball with one `#if` patched) and the vertical
   metrics in the paragraph's vertical writing (`vmtx`, VORG, VVAR
   advances and origins for upright glyphs, compared with
   libharfbuzz shaped top to bottom in `tests/paragraph_regression.c`).
   Two shaper faults found by the new corpus string: a `ccmp`
   decomposition lost the joining form (Noto Naskh Arabic's hamza
   alefs), and mark advances were shifted back in right-to-left runs.
5. (first half, `2674d00`) Colour profiles and metadata: an embedded
   matrix/TRC RGB ICC profile converts the pixels to sRGB at load
   (`fdk_image_load_ex` with `FDK_IMAGE_KEEP_PROFILE` keeps them),
   `fdk_image_info_load` reads a file's profile and text (src/icc.c,
   src/image_meta.c, `tests/icc_regression.c` with
   `tests/gen_icc_images.py`; byte-exact with littlecms on the 184
   reference pixels; the image viewer example shows the profile and
   the texts).

Open under Phase 3, in order (the exact next item first):

5. The rest of the image line: the ICC profiles of other shapes are
   applied to sRGB at load — grey (`kTRC`, or a one-input lookup table),
   lookup tables of the `lut8` (`mft1`), `lut16` (`mft2`) and `lutAtoB`
   (`mAB `) kinds (input tables or A curves, the pre-matrix, the colour
   lookup table, the M curves, the 3×4 matrix, the output tables or B
   curves, to XYZ or L*a*b*), and CMYK on the inks of a CMYK TIFF
   (photometric 5; src/icc.c, src/tiff.c's `fdk__tiff_decode_inks`). The
   lookup table is interpolated as littlecms interpolates it — linearly
   over the leading inputs and tetrahedrally over the last three — a
   rule measured on littlecms itself (`cmsPipelineEvalFloat` on an
   indicator table through ctypes; with its optimization off, the
   formula agrees with `cmsDoTransform` on 400 random CMYK inks to
   within one level; its default transform resamples the table and
   differs by up to 13 levels on the fixture's two-point grid).
   `tests/icc_regression.c` now compares thirteen profiles (240 pixels
   against the Python evaluation, 234 identical; 280 against littlecms,
   248 identical, the rest within two levels). The comparison with
   littlecms had never run: the parser read the reference's six-field
   lines as stored samples without a target and skipped the check while
   counting the line as checked. The parent box of the image line is
   ticked. A 16-bit TIFF decodes at full depth through
   `fdk_image_load16` since the canvas commit (src/tiff.c's
   `fdk__tiff_decode16`; nine hand-written TIFFs in
   `tests/gen_depth_images.py`).
5. (second half, `c24e1ac`) Vector export: a record as SVG 1.1
   (`fdk_record_export_svg`, src/svg_export.c, `tests/export_regression.c`
   with `tests/export_reference.py` (cairosvg, when installed); the
   `vector_export` example).
5. (`550541e`) Incremental decoding: `fdk_image_stream` (PNG rows as the
   bytes arrive, every format's complete picture at its end;
   `tests/stream_regression.c`, the `stream_image` example).
5. (`34ed662`) High bit depths: `fdk_image16` (PNG at full depth, other
   formats scaled, 16-bit resampling and blending on the canvas, 16-bit
   PNG; `tests/depth_regression.c` with `tests/gen_depth_images.py`,
   the `depth16` example). A 16-bit canvas followed
   (`fdk_canvas_create16`, src/canvas16.c, `tests/canvas16_regression.c`,
   the `canvas16` example): a composition keeps its depth through
   layers, masks, operators, gradients, shadows and the blur, and a
   16-bit picture composites onto the samples unquantized; a window's
   canvas stays 8-bit (KNOWN.md gap 6). On the way the frame clock
   stopped polling every 2 ms while a present is outstanding (a poll
   that ran no frame still reported a tick, and a loop drawing on
   every tick presented frames the compositor had not asked for — the
   sanitizer build of `perf_scene`, whose frames draw for longer than
   the refresh interval, drew every second frame for nothing); the
   benchmark now presents only when its own frame callback ran.
6. Canvas speed against Qt (PyQt5 5.15.13 in /tmp/qtvenv,
   `FDK_QT_PATH=/tmp/qtvenv/lib/python3.12/site-packages python3
   tests/qt_canvas.py bench`; FDK under Xvfb with the AVX2 kernels). The
   four commits `8a48b14`, `56fdebd`, `d3a0d94` and `46883ce` changed no
   pixel (galleries byte-identical to the library before them; the
   drawing regressions pass under the sanitizers). Best medians of three
   runs, before -> after, against Qt: gradient 70.9 -> 25.9 ms (Qt 5.0;
   the AVX2 span kernel runs the scalar double operations four lanes at
   a time), stroke 16.8 -> 3.0 ms (Qt 6.7; the path fill's active edge
   table replaced the per-line scan of every edge and the qsort), the
   2,000-point fill 24.6 -> 8.9 ms (Qt 726.8), scaled image 77.1 ->
   47.5 ms (Qt 88.4; the horizontal tap weights once per column, the
   compositing state once per draw), the layer workload 19.8 -> 19.6 ms
   (Qt 7.6; an empty 700x500 layer push and pop 0.23 -> 0.03 ms, but the
   workload's layers damage most of their area and the pop's exact
   double blend at half opacity stays at about 3 ns a pixel). What
   remains behind Qt is recorded as KNOWN.md gap 9 (the exact double
   formulas against Qt's 8-bit integers); the two tables of
   docs/rendering.md are updated.
7. (`346bcc7`) Retained rendering: `fdk_scene_get_stats` (frames by
   path, batches, quads, textures, uploads, bytes held, offscreen
   passes), `fdk_window_gl_sync` and `fdk_gl_area_sync` (a fence after
   the last command; llvmpipe refuses glFenceSync, so a driver without
   sync objects finishes the commands), and GL context loss: a context
   that cannot be made current is dropped with everything made on it,
   FDK_EVENT_GL_CONTEXT_LOST is reported, the canvas draws, the context
   is made again before the next frame and FDK_EVENT_GL_CONTEXT_REGAINED
   reported (src/gl_backend.c, src/scene_gl.c, src/gl_area.c;
   `FDK_GL_SIMULATE_LOSS=n` for tests; `scene_gpu_probe` and
   `gl_area_probe` under Mesa llvmpipe, which now runs in the sandbox
   too: `__EGL_VENDOR_LIBRARY_DIRS` pointed at the prefix and
   `LIBGL_ALWAYS_SOFTWARE=1`). Roadmap.md lists the sub-items done and
   open: texture atlases, a render thread, texture import/export and
   DMA-BUF (the last needs the hardware machine) stay open.
7. (`d8d06db`) Texture import and export on a GL area:
   `fdk_gl_area_texture_from_image` and `fdk_gl_area_image_from_texture`
   (src/gl_area.c; `gl_area_probe` checks the round trip under llvmpipe:
   opaque and transparent pixels exact, the translucent ones within the
   premultiplied quantization).
7. (open) Texture atlases for the small path rasters of a scene (the
   gallery's pulsing glow is re-rasterised and uploaded every frame, as
   `fdk_scene_get_stats` shows), then a render thread. DMA-BUF waits for
   the hardware machine.
8. Wide gamut and HDR on Wayland: the colour management protocol
   (`wp_color_manager_v1`, src/wayland_color.inc: every window's surface
   described to the compositor, sRGB or the space it was made in), the
   outputs' colour spaces (`fdk_window_output_color`) and canvases in a
   colour space (`fdk_canvas_create16_space`, `fdk_canvas_fill16`,
   `fdk_canvas_draw_image16_as`, `fdk_window_desc.color_space`,
   `fdk_window_color_space`; every sRGB source converted into the space
   as it is drawn). Checked on the mock compositor's `color` scenario
   (the wire and the committed buffer's P3 bytes) and in
   `color_regression`; `wide_canvas` is the example. The hardware boxes
   stay unticked: a real compositor's answer and a wide or HDR display
   are unverified (commands below).
9. (next) Batch C, Phase 4.
The hardware follow-up (2027-01-01/02, after the labwc report; the code
fixes had been checked against the mock compositor and Xvfb, which have
no EGL). In the native labwc session on the GTX 1050 Ti (labwc 0.8.3,
wlroots 0.18.2, driver 550.163.01, one 1920x1080 output at 143.996 Hz,
scale 1), from the FDK directory at `7bec899`, `make`, `make clients`
and `make build/paragraph_regression build/cff_regression` succeeded.
The hardware commands and their results:

- The Wayland GPU stall (KNOWN.md gap 7): `FDK_RENDER=gpu timeout 60
  ./build/examples/hello_window --frames 300` (the same for `gl_area`
  and `scene_gallery`) exited 0 in all 15 runs (five each), in
  5.98–6.99 s. The `--frames 120` diagnostic (`FDK_GPU_DEBUG=1`, grep
  `swapped=1`) counted 120 in six of the last eight runs and 119 in two
  (earlier runs 118–120), so it is not consistently 120 — which is the
  pacing, not a loss: a present made while the compositor still owes
  the callback of the frame before is kept and committed with the next
  swap (KNOWN.md gap 7). The debug output accounts for every present
  now; the exact check to rerun is
  `FDK_RENDER=gpu FDK_GPU_DEBUG=1 ./build/examples/hello_window --frames 120 2>&1 | grep "gpu: present"`:
  the `swapped` and the `present kept` lines together count 120 and no
  line says `failed`. With the window
  covered by another window, `hello_window --frames 600` exited 0 in
  10.52 s with 119 swaps; the unobstructed run exited 0 in 11.50 s with
  599 swaps, so the frame count did not run ahead of the compositor.
- The first frame (gap 7): `./build/clients/first_frame_probe
  --backend wayland` reported 3 PASS, 0 failures.
  `./build/clients/scene_gpu_probe --backend wayland` reported 0
  failures and one expected SKIPPED (the window's own pixels cannot be
  read on this backend; no skipped GL-context line); the GPU frame
  against the canvas had 54 of 48,000 pixels differ by more than 8
  (0 by more than 48, worst 32). X11 equivalents were run for
  comparison: first_frame 3 PASS plus one expected Wayland-only skip,
  scene_gpu_probe all passed.
- The GL area probe (gap 7): `FDK_RENDER=gpu ./build/clients/gl_area_probe
  --backend wayland` reported 0 failures and one expected SKIPPED (the
  compositor's copy cannot be read on Wayland); `gl_area` ran 300 GPU
  frames five times, all exiting 0 in 6.89–6.99 s. The user confirmed
  the pause/resume button stops and resumes the triangle, and stdout
  printed `gl area: paused` and `gl area: resumed`.
- The benchmark: `FDK_RENDER=gpu ./build/clients/perf_scene --backend
  wayland --frames 120` reported `path=gpu`, `pacing=frame-callback`,
  `renderer=NVIDIA GeForce GTX 1050 Ti/PCIe/SSE2`, 51.7 fps (400 moving
  nodes) and 49.6 fps (20 moving) in the last run (40.9 and 39.7 earlier).
  That is not near the 144 Hz output's refresh; the benchmark then
  waited after each present with a 16 ms `fdk_wait_event` timeout per
  frame (the frame callback produces no FDK event), which bounds the
  reported rate before drawing time. Since then the frame clock drives
  the benchmark (no timed wait); to confirm on that output:
  `FDK_RENDER=gpu ./build/clients/perf_scene --backend wayland --frames
  120` must report `fps` near its `refresh_hz` (about 144) and a
  `draw_ms` well under 7, with `draw_fps` the rate the drawing alone
  reaches.
- The fonts: `FDK_TEST_CJK_FONT=/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc
  ./build/paragraph_regression` reported 0 failures, 0 skips;
  `./build/cff_regression` reported OK; the user confirmed the vertical
  Japanese/Chinese column including 中文 is visible in
  `./build/examples/paragraph` on the native Wayland session; and the
  sweep `./build/clients/otl_compare` over 2,466 fonts found every
  script in agreement with the covering fonts (0 glyph / cluster /
  position differences; variable instances: 0 fonts, 0 instances,
  0 agree).

The colour management follow-up for the hardware machine: it needs a
compositor that offers the staging protocol `wp_color_manager_v1`
(`wayland-info | grep wp_color_manager_v1` says whether yours does) and
a wide-gamut or HDR output. From the FDK directory after
`make clients examples`:

- `./build/clients/color_probe --backend wayland` on a compositor with
  the protocol: it prints each output's space (expect the display's,
  e.g. `space 2 primaries 9 transfer 9` for a P3 output, `hdr 1` with
  a PQ or HLG one) and the window's colour space; its checks that name
  the mock's two outputs fail elsewhere, which is expected — the
  printed lines are the result.
- `./build/examples/wide_canvas --backend wayland`: the window must say
  `canvas in Display P3 (16 bits per channel)` and the first row (the
  P3 swatches) must differ from the second (the sRGB-clipped ones) on
  a wide display; on an sRGB display the compositor maps the first row
  into sRGB and the rows look alike.
- `./build/examples/wide_canvas --backend wayland --dump /tmp/wide.ppm`
  writes the sRGB view (the clipped picture) whatever the display.
- HDR: a window made with `.color_space = FDK_COLOR_REC2100_PQ` on a PQ
  output (`color_probe` prints `hdr 1`): a `fdk_canvas_fill16` with PQ
  components above the diffuse-white code (0.5807) must show brighter
  than white on the display. There is no example for it yet.

Items 7 (atlases, a render thread, DMA-BUF) and 10 of Phase 3 and
Phase 4 items 11–20 are not started (see Roadmap.md for their lines;
every parent box stays unticked until all of its sub-items are). Phase 4 would start with the Lists
(item 11, in-place editing first — the branch at
the end of the TABLE case of `fdk__data_click` in `src/widget_data.c`,
which already reports `on_activate`, opens an FDK_W_ENTRY over the
cell; the table is not a container, so its absolutely positioned child
needs an assign of its own (as `assign_abs_children` does for
containers), Enter commits through `fdk_widget_table_set_cell` and
Escape closes; then column reordering, a virtualized list, grid and
column views), then item 21 (the history cleanup: bundle backup
outside the repo, git filter-repo for the two identities and the
Co-Authored-By lines, `--force-with-lease`, the hashes in the docs).

