# KNOWN.md — the FDK state file

This is the working memory for anyone (human or agent) touching this
repo. It exists so that nothing already built is searched for again,
re-implemented, or accidentally re-added — and so the honest gaps are
impossible to miss. **The FDK rule: if the toolkit is missing an API
an app needs, that is a BUG, not a limitation.** The first release
must be 100% working, so every gap below is a to-do, never a "won't
do".

Run `make check` for current results. The self-test prints the totals.
Windows builds and links under mingw-w64. Runtime behaviour on real
Windows is unverified.

## Display dependencies

X11 uses XCB with Compose and lacks native XIM. Wayland loads
`libwayland-client`. See the [desktop report](docs/desktop-report.md)
for test evidence and remaining gaps. Historical notes below describe
individual paths and do not establish parity across backends.
GPU presentation uses optional GL drivers.

- D-Bus (notify.c, tray.c): hand-marshalled wire protocol over the
  session socket — no libdbus, no glib. The wire rules live in the
  code comments and were verified byte-by-byte against a live
  dbus-daemon: header fields are 8-aligned STRUCTs; variant signatures
  marshal as type 'g'; the EXTERNAL uid cookie is two hex digits per
  byte; the SASL NEGOTIATE_UNIX_FD reply must be consumed before
  BEGIN; Hello precedes every other call; a METHOD_RETURN needs an
  explicit DESTINATION field (this daemon does not auto-route from
  reply_serial alone); one read() can deliver several queued messages
  — walk them on their boundaries.
- PNG decode + encode (image.c, png_encode.c): own zlib inflate
  (vendered) and deflate, own CRC, Adam7, every colour type/depth.
- Font stack: TrueType + CFF parsing, glyph rasterisation, OpenType
  shaping (otlayout.c and the shapers beside it: Arabic and Syriac,
  Indic, the Universal Shaping Engine, Khmer, Myanmar, Thai and Lao,
  Hangul, Hebrew — matching libharfbuzz 10.2 on all 2,466 installed
  font files in the 2027-01-02 sweep; no variable font was installed
  there, so the sweep's instance check reported 0 fonts, 0 instances and
  0 agree, while the generated variable-font regressions pass;
  libharfbuzz is the test suite's reference only, tests/hbref.h — the
  library loads nothing).
- Wayland via libwayland-client (the protocol
  is marshalled by hand in platform_wayland.c/wayland_client.h —
  including the xdg_toplevel_icon_v1 tables for window icons).

## What is DONE and verified (do NOT re-implement)

### Core / windowing
- init/shutdown, event loop, keymap, hotkeys; the public event enum
  (core.c, event.c, keymap.c)
- The X11 backend (platform_xcb.c) supports windows,
  CSD, clipboard, XDND and EWMH. The test matrix covers Xvfb with
  software GL. XI2 and physical multi-monitor behaviour remain open.
- Wayland backend (platform_wayland.c): xdg-shell, wl_shm + EGL,
  wl_seat pointer/keyboard, data-device clipboard, wl_output,
  cursor-shape, outputs, and window icons through
  xdg_toplevel_icon_v1 (one-shot shm pool + add_buffer + set_icon;
  the honest failure when the compositor lacks the protocol)
- Windows cross-build with `Makefile.mingw` and `tests/check_win32.sh`.
  The gate links the library and Windows-capable examples.

### Rendering
- CPU software rasteriser with SIMD (simd.c), GPU path (gl_backend.c)
  with thread fence; render.c's draw/fill/stroke set, damage tracking
- Fonts: rasterised glyphs with subpixel modes, grid-fit, UTF-8/BMP
  text, 26.6 fixed-point variants, OpenType shaping, bidi + UCD tables
  (ucd.c, ucd_tables.h, i18n.c), compose/dead-key input (compose.c);
  CFF (OTF) faces load and rasterise — the Type 2 charstring decoder
  (cff.c) with the SHARED operand stack (subrs see the caller's
  stack; the width allowance is consumed once, top-level only) and
  the ok-flag that gates the run loop; verified on all 35
  urw-base35 faces in the suite; CFF2 (variable) outlines too, with
  blends and vsindex (tests/cff2_regression.c); CID-keyed CFF (an
  FDArray of font DICTs and an FDSelect, the local subrs of each font
  DICT wherever its private DICT points — tests/cff_regression.c on a
  generated CID fixture, and Noto Sans/Serif CJK's 65,535-glyph fonts
  draw horizontally and vertically); TrueType glyphs are
  placed by their hmtx left side bearing when it differs from the
  glyph's box, as FreeType and HarfBuzz place them
- Images: PNG (all colour types/depths, interlace, dynamic Huffman
  blocks; corrupt inputs rejected cleanly — the generator emits five
  corrupt fixtures and the suite asserts all five rejections), BMP,
  PPM, TGA, save (PPM), PNG encoder round-trip exact; an embedded
  ICC profile — matrix/TRC RGB, grey, or a lookup table of the lut8,
  lut16 or lutAtoB kind, RGB or CMYK — converts the pixels to sRGB at
  load (icc.c, within two levels of littlecms on the suite's 280
  reference pixels, 248 identical) and a file's profile and text
  metadata are read
  (image_meta.c); a recorded picture exports as SVG 1.1
  (svg_export.c; cairosvg draws it within anti-aliasing of FDK's
  pixels); an image whose bytes arrive in pieces decodes through
  fdk_image_stream (a PNG's rows as they arrive, every format's
  complete picture at its end); 16-bit pictures load at full depth from
  PNG (image.c's png_decode16), convert, save as 16-bit PNG and are
  drawn with 16-bit resampling and blending

### Widgets (widget.c, widget_*.c — 52 kinds, all in the suite)
container, button, label, entry, textedit, textview, list, table
(sortable columns), tree, tabs (+overflow scroll), combo, checkbox,
radio (+groups), switch, slider, spin, progress (+indeterminate),
spinner, scrollbar, separator, statusbar, menubar (+context menus),
toolbar, image, link, calendar, expander, groupbox, flow, split,
overlay, level bar (continuous or in blocks), seven-segment number,
info bar, rich text label with links, toggle button, menu button, split
button, button box, colour/font/file picker buttons, dial, range slider,
key sequence editor; entries take an input mask, a validator and
completions (a search field and date/time entries are built from them);
stack, revealer and form containers; the table's columns resize; an
emoji chooser (its glyphs need an emoji font of the system). Layout engine + themes + a11y outline traversal
(a11y_outline.c). Phase 1 core architecture: the public custom
layout-manager interface (fdk_layout_custom_new / set_layout_manager /
layout_child / layout_measure_child, docs/abi.md §5), the custom
widget's assign allocation hook, the ABI design document
(docs/abi.md) — covered by custom_layout_regression, the
custom_layout example and the P1 selftest scenario (make check).

### Desktop integration
- Notifications (notify.c): the org.freedesktop.Notifications Notify
  call over the own D-Bus client + the in-app toast fallback
- System tray (tray.c): the FULL StatusNotifierItem — register, the
  property service (GetAll answers a{sv} with Category/Id/Title/
  ToolTip/Status/IconName + the IconPixmap a(iiay) big-endian ARGB;
  single Get answers a variant), New* signal pushes, Activate/
  SecondaryActivate/Scroll dispatched to the app on the main thread
  through fdk__tray_pump. E2E-verified against a live dbus-daemon with
  the test-side watcher (tests/fake_sni_watcher.py + tray_probe.c).
- Drag and drop: X11 XDND v5 end-to-end (one-process AND
  cross-process probes in the suite) + the widget hooks (built-in
  drops for entry/textedit/textview/image/chooser; selection/list-row
  drag-out); Wayland wl_data_device drag source + target (the mock's
  'dnd' scenario is IN the suite after the mock's object-id fix)
- Standard dialogs (dialogs.c): message, confirm, about, color,
  font, open/save file — FDK-drawn, work on every backend
- i18n message catalogs (i18n.c, examples/messages-ru.fdkmo)

### Async / foundation
- fdk_job/fdk_async thread pool + wake-fd integration into the event
  loop (async.c)
- arena, map, string/vector builders (foundation.c)
- Settings persistence (settings.c), system queries (system.c)

### The object system (object.c — Phase 1 core)
- Runtime type registry: fdk_type_register (classes AND interfaces,
  parent 0 = interface; the descriptor is COPIED including the
  implements array — callers pass stack compound literals),
  duplicate names return the existing id, chain depth capped at 256.
- Frozen public fdk_object header = ONE pointer (docs/abi.md §6);
  the private state (refs, conns, weaks, data, notifies, children)
  lives after the subclass fields in the same allocation.
- Atomic refcount; the last unref runs the documented sequence:
  destroy notifications (the resurrection point) -> children ->
  weak clear -> finalize chain most-derived first -> free. A
  refs==0 unref racing the sequence is absorbed.
- Signals: singly-linked conn list, append-only; disconnect marks
  dead, compaction only when no emission runs; an emission
  snapshots the connect counter (new connections miss the flight);
  the emission guard ref keeps the sender alive; the deferred-
  disposal path frees after the last emission when the guard
  itself is dropped mid-flight.
- Weak handles under one global mutex (the only thread-safe object
  API besides ref/unref). Scoped connections hold weaks and prune.
- COVERED by tests/object_regression.c (plain + ASan/UBSan/LSan),
  the object_demo example and the selftest's suite_object. Do NOT
  rebuild this; extend it — the main context and the widget retrofit
  are the open Phase 1 follow-ups.

### The MinGW build (session 13, fixed)
- The cross toolchain lives in /home/z/mingw-root (extracted from
  the Debian mingw-w64 debs — no root in the sandbox): build with
  PATH=/home/z/mingw-root/usr/bin:$PATH make -f Makefile.mingw
  CC=/home/z/mingw-root/usr/bin/x86_64-w64-mingw32-gcc-posix.
  Clean build: libfdk.a + all 65 example exes, zero warnings.
- mingw's <time.h> hides struct timespec/timespec_get under the
  __USE_MINGW_ANSI_STDIO feature macros: now_us() on Windows uses
  GetSystemTimeAsFileTime (FILETIME -> us since epoch) instead.
  mkdir is one-arg _mkdir on Windows (direct.h; app.c wraps it as
  fdk_mkdir). fdk_main_watch_fd's Windows branch marks its unused
  params.
- The new demos are Windows-portable: app_demo guards its Unix
  socket test (the single-instance machinery is POSIX-only; the
  app degrades to always-primary, documented) and uses _putenv_s /
  fixed scratch dirs; mainctx_demo guards the pipe/fd-watch section
  and sleeps via a portable helper.
- Also: fdk_widget_destroy now releases an installed layout manager
  (the documented "until detached or destroyed" ownership — an
  installed manager leaked with the window), and replacing/detaching
  a manager in fdk_widget_set_layout_manager releases the previous
  one. The async dialog driver takes a state destructor (the file
  chooser's names array leaked at conclusion; the blocking path's
  dialog_free already released it).

### The thread-local last error (core.c)
- fdk_error_buf is _Thread_local: every thread reads its own
  fdk_last_error(). Verified in the object regression: the main
  thread's error survives a worker setting a different one
  (both planted through public failure paths — the tests only use
  public APIs).

### The built-in layouts on the manager interface (widget.c +
### widget_layoutmgr.c)
- The stack/box/grid math moved into builtin_vt_measure /
  builtin_vt_assign with the INTERFACE's semantics: content size
  (no padding — the caller frames it) and the INNER rectangle for
  assign. The container's default path calls them and adds the pad
  frame itself; fdk_layout_builtin_new() installs the same vtable
  as a manager (fdk__lm_measure/assign then do the framing).
- The abs-children pass (popups) belongs to the CALLER, not the
  vtable: the default path and the manager branch each run it
  exactly once (inside the vtable it would run twice when
  installed).
- Equivalence is verified rect-for-rect (event_phases: two
  identical trees, one default one manager-installed — same
  relative child rects, same container measure).
- fdk_layout_manager is NOT an fdk_object: release with
  fdk_layout_manager_unref, and after INSTALLING one the container
  owns it (unref only what you created and did not install).

### Event phases, size negotiation, gestures (widget.c)
- fdk_widget_dispatch is now: CAPTURE (root to target, per-event)
  -> the old target handling (renamed dispatch_target, unchanged
  semantics) -> BUBBLE (target to root) when the target did not
  consume. A hook returning true consumes outright — that IS the
  arbitration rule (outer capture beats target beats bubble; the
  first claimant wins a gesture). WHEEL/SCROLL address the LAST
  pointer position: park the pointer with a motion event first (the
  probe does). Keys travel the FOCUS chain. Plain buttons do NOT
  take keyboard focus (only entries/custom do).
- Hooks: per-widget singly-linked list, ids unique per widget, freed
  with the widget. fdk_window_set_app stores a BORROWED app; its
  accelerators run FIRST in the KEY case (before menus).
- fdk_widget_size_request: measure + the custom size_request hook
  (min clamped to [0, natural]); built-ins are min = natural
  (documented — they do not distinguish). fdk_widget_baseline: text
  widgets = pad + font ascent (scaled); custom via the baseline
  hook; the container reports -1.
- The pinch recognizer: one capture hook + an accumulator of the
  INCREMENTAL gesture scale; fires crossing the threshold (ratio
  above 1.0, either direction) and resets. Attached to a widget
  (freed with it). Two recognizers at different depths: the outer
  (capture-first) starves the inner by claiming every event —
  verified in the probe.
- Checked by tests/clients/event_phases.c (deterministic, synthetic
  events) + the full selftest suite (171 scenarios green after the
  dispatch restructure; the 3 GLX failures are environmental: this
  sandbox's Xvfb has no GLX, hello_window with FDK_GPU=1 prints "CPU present path").

### Non-blocking dialogs (dialogs.c + system.c)
- The shared driver fdk__dialog_async: a dialog runs as a
  TIMER-SHAPED main-context source (ready at the 16 ms frame
  deadline — an always-ready source would spin, and a never-ready
  one never dispatches, which was the first hang). Events are read
  with fdk_next_event, NOT fdk_wait_event(.., 0): a zero timeout
  returns BEFORE the backend pump drains the platform queue (that
  was the second hang).
- A source may destroy ITSELF inside its own dispatch (the dialog
  concludes there): fdk_source_destroy defers via a `dead` flag and
  the context's dispatch epilogue does the free — the context never
  writes a source after its callback. The async_dialog is owned by
  the SOURCE's destroy-notify (single free; a manual free plus the
  notify was a double free).
- on_done receives (result, state, user): the state (the heap
  dialog state) is still valid during the callback and freed after
  — the file dialogs build their path from it there. The blocking
  and async forms share builders: message_build / dialog_build +
  chooser_step + chooser_result.
- The message dialogs' step: buttons set m->done; Escape/Enter and
  the window-close conclude. The chooser's step is its old loop body
  (keys + row selection + accept/cancel).
- Verified under Xvfb: dialog_probe's async scenario (Return
  concludes, a 100 ms timer ticks 9 times DURING the dialog — the
  non-blocking proof) and stdlib_dialog_probe --async (cancel
  delivered through the context).

### The application layer (app.c)
- fdk_app drives the DEFAULT main context. Single instance = a Unix
  socket at $XDG_RUNTIME_DIR/<sanitized id>.sock (fallback /tmp; off
  with a NULL id). The primary binds/listens/watches through the
  context; a secondary forwards one length-prefixed argv message and
  returns 0 WITHOUT activating. argv[0] is the program name, never a
  document; options (leading '-', until "--") are skipped. Run END
  releases the socket ownership (watch destroyed, fd closed, path
  unlinked) so a later run of the same app can rebind — the tests run
  one app three times.
- app_run installs a 10 ms DEFAULT_IDLE poll timer so the async layer
  (jobs/futures/timers) delivers completions inside the loop; it is
  destroyed at run end.
- Holds defer quit (quit_pending until the last release). Session
  state = an opaque string under XDG_CONFIG_HOME/<id>/session.conf
  (the directory is created). Inhibition is a cookie registry with
  flags — the portal/dbus session-backend integration is OPEN.
- The undo stack: execute FIRST, then merge — an absorbed command's
  effect is real; the top's record must cover it (undoing the top
  undoes both). Pushing clears redo; a positive limit drops the
  OLDEST. The undo and redo arrays have SEPARATE capacities (a
  shared cap NULL-wrote the redo array — ASan caught it).
- State machines: string states, (from, event) -> to with "*" as the
  any-state fallback, a "transition" signal, and return() popping
  the history of states we left.
- Checked by tests/clients/app_demo.c (secondary forwarding read back
  from a rival listener, lifecycle, holds, session, inhibition,
  actions, accelerators, undo merge, machine history).

### The shared data models (model.c)
- The list model is an INTERFACE on the object system
  (fdk_list_model_type): stores and the proxies implement the
  versioned vtable, so a proxy is a list model — chains compose.
  The interface/store pair registers through one lazy gate (the
  interface first: the registry resolves implements before
  instances). Property values ARE the roles (items are fdk_objects).
- The store: strong item refs, parallel id array (never reused),
  splice as the batch primitive, begin/end transactions folding into
  one combined change (smallest covering extent, batch=true),
  moves rotating the affected range (ids travel), a fetch producer
  with a no-progress guard (has_more).
- Proxies hold a STRONG base ref and disconnect from the base in
  finalize BEFORE the unref (a base emission must never reach a
  half-dead proxy — that was a use-after-free ASan caught). The
  cached visible sequence holds BORROWED item pointers: after a base
  change they are only compared, never dereferenced. Rebuild =
  recompute + pointer-diff (common prefix/suffix) + one hunk. The
  sort is a stable insertion sort (b.n-1-at shifts onto the pushed
  slot — an off-by-one there corrupted the heap; fixed and covered).
- The selection tracks the model's items-changed (positions shift by
  removed/added, selections inside a removed range drop) and is a
  strong-ref model observer that disconnects in its finalize. The
  join proxy connects to every base; the factory pools unbound cells
  and tears them down on flush (and on OOM instead of pooling).
- Checked by tests/clients/model_demo.c: 50 self-verifying checks (plain
  + ASan/UBSan/LSan green). The widget list/tree views still own
  their string copies — the retrofit onto these models is Phase 2+.

### Expressions and queued signal calls (property.c, mainctx.c)
- fdk_expression: a many-to-one binding. The per-source watch node
  is heap-allocated and NEVER moves (the destroy notifications are
  registered against the node itself), unlike a growable array.
  One source dying removes just that source (target death unbinds
  the whole expression). Ownership mirrors the binding: no endpoint
  references, an internal self-reference dropped at unbind, unref
  exactly once. Evaluation happens on add_source and on every
  source notify; NOT on creation with zero sources (the target
  keeps its default until inputs exist). A busy flag stops a
  target==source loop.
- fdk_signal_emit_queue: the queued emission holds a STRONG object
  reference (the object cannot die before its delivery) and copies
  the event byte-wise — events must be value types (they already
  are, per the ABI rules). Event-less queued emissions deliver NULL
  to the handlers. The delivery unrefs (possibly destroying the
  object right there, inside the context's dispatch).
- Both are covered by tests/property_regression.c sections 7-8.

### The main context, threading and futures (mainctx.c, threading.c,
### async.c's futures section)
- fdk_main_context: sources sorted by (priority, registration seq)
  — lower priority number first, GLib-style constants. The dispatch
  loop re-picks the lowest ready thing (post or source) after EVERY
  callback: no cursor survives a user callback, which is what makes
  nested iterate/attach/destroy inside a dispatch safe. A
  `dispatching` flag stops a nested iterate from re-firing the
  source whose callback is on the stack (that was a stack overflow
  the demo caught). A one-shot timeout removes itself no matter
  what fn returned.
- The wake is a self-pipe (POSIX; Windows has none — same honest
  deal as core.c). Posts go through a lock-guarded priority queue;
  fd watches report IN/OUT only when asked, ERR/HUP always.
  Thread affinity: acquire/is_owner/release; run() acquires.
- Futures build on the job pool: the completion handshake lives in
  a separately refcounted sync block so a waiting thread never
  reads flags of a future the polling thread just freed.
  Cancellation is cooperative (request + check in the work). A
  map/reduce future uses a work-stealing cursor with one EXTRA
  "creation slot" released via fdk_post — the workers can finish
  every job while the creation loop is still enqueueing them, so
  the state may only die after a release that is guaranteed to run
  after the creation returned (that was a use-after-free the demo
  caught). The map array is FDK-freed when untaken; a reduced
  result is the app's.
- The default context is a singleton (never freed, refs floor 1).
- Checked by tests/clients/mainctx_demo.c (self-verifying, green plain
  and ASan/UBSan/LSan) — fd watches are POSIX-only.

### The value/property/binding layer (property.c + object.c's
### property registry)
- fdk_value: the variant (bool/int/double/string/object). A value
  holding a string or object OWNS it: fdk_value_copy/clear only,
  never assignment. as_string serializes (%.17g round-trips),
  parse is strict whole-text; OBJECT never parses.
- Properties install on a TYPE before its first instance (refused
  after, including through subtypes — the instance storage is
  sized at creation). Names unique along the chain; canonical
  index order root-first. def.type NONE = the zero default (an
  owned "" for strings). Flags are explicit: READ and/or WRITE,
  at least one.
- set_property: type check (OBJECT also accepts NONE, clearing),
  validate hook (may clamp or reject), equal-write no-op, then
  "notify::name" through the signal layer (plain "notify"
  connections hear everything). freeze/thaw groups notifications
  with a first-change-order queue.
- The teardown order matters: property values are released AFTER
  the finalize chain (finalizes can read them). Destroy
  notifications and data destroys run over SNAPSHOTTED lists
  (re-checked against the live list): handlers may remove or add
  entries safely; data added during a data destroy is drained in
  turn (bounded).
- Bindings are fdk_objects holding NO endpoint references —
  destroy notifications + "notify::prop" connections with the
  detail syntax (an unrelated property change never syncs). The
  internal self-reference drops at unbind (an unbound binding is
  inert: nothing else would ever release it — that was a leak the
  LSan run caught). A busy flag kills the bidirectional ping-pong.
- COVERED by tests/property_regression.c (plain + ASan/UBSan/LSan),
  the property_demo example and the selftest's suite_property.
  Open follow-ups: expressions, queued calls (need the main
  context), and the widget retrofit onto properties.

## The test harness

- `make check` runs `tests/selftest.py`, covering the unit
  tests (canvas/foundation/glyph/shaping/compose/keymap/i18n/ucd/
  bidi/drag/cursor/x11-bitmap), the probes under Xvfb (widgets,
  dialogs, DnD both backends, clipboard formats, tray E2E with a
  real dbus-daemon), the mock-compositor Wayland scenarios, and the
  corrupt-PNG rejections.
- tests/mock_compositor.py is a spec-legal wl_compositor/seat/shm/
  data-device mock. Its server object ids MUST be sequential from
  0xff000000 (libwayland's map rules — 0xfffffff0 killed the
  connection mid-dispatch; that was KNOWN-ISSUES #3's root cause).
- tests/fake_sni_watcher.py owns org.kde.StatusNotifierWatcher on a
  real dbus-daemon, registers the item, queries GetAll + a single
  Get, then Activates it. It is the tray's E2E oracle.
- tests/gen_test_images.py generates every PNG/BMP/PPM/TGA fixture
  including the five corrupt ones.

## The HONEST gaps (each is a bug to fix for the 1.0 release)

Use [Roadmap.md](Roadmap.md) for the active checklist and priorities.
The platform notes below provide additional context. Gaps 4 and 8 were
resolved and verified on 2027-01-02; their entries stay numbered for the
references in the docs.

1. **Windows runtime verification** remains open. Test the clipboard,
   drag feedback, tray activation and Explorer context menus on Windows.
2. **macOS backend** — platform_darwin.c is a 65-line skeleton by
   design (Phase 9, last): every function returns a failure with
   fdk_last_error(). The header comment contains the full plan
   (AppKit, NSView blits, NSPasteboard, bundle). Needs a macOS
   machine; nothing can be verified in this sandbox.
3. **Wayland unparameterised ops** — set_position/always_on_top are
   honest failures by protocol design (the compositor owns them);
   documented as such in fdk.h — not a bug, a Wayland property. Left
   in this list so nobody "fixes" what cannot be fixed.
4. **The font sweep against libharfbuzz** (`tests/clients/otl_compare.c`)
   — resolved 2027-01-02. The 2027-01-01 sweep over 2,466 fonts found 39
   differing — 36 Noto Looped Thai UI faces on one Thai string (glyph 10
   was 0 against HarfBuzz's 69), the two DejaVu Sans Bold Oblique faces
   on two Hebrew strings each (mark positions two units apart) and Noto
   Nastaliq Urdu Bold on one of its twelve strings (`سلام لا الله`:
   the first glyph's rise 314 against 123). Both causes are fixed:
   the legacy-Thai fallback (a font without GSUB for the script) took
   glyph 0 — what a cmap answers for a code point it does not map —
   for one of the font's PUA glyphs and so moved sara u and sara uu to
   .notdef after a space or a non-consonant (src/font.c); and an anchor
   of format 2, which names a contour point of the glyph, was read
   through the point's coordinates where HarfBuzz (its OpenType font
   functions answer no contour points) uses the anchor's own; FDK draws
   unhinted, so the point — where the hinted glyph would carry the
   anchor — has no hold on it. The DejaVu dagesh sits one unit off its
   anchor, and Nastaliq's cursive chain compounds the difference
   (src/otlayout.c). `tests/thai_regression.c` (a generated Thai
   fixture without PUA glyphs) and the Indic fixture's u matra, whose
   anchor is now of format 2, fail on the old code. Checked here on the
   36 Looped Thai UI faces, the two DejaVu files and both Nastaliq
   weights (159 fonts, every script in agreement). The full rerun on the
   reporting machine on 2027-01-02 covered 2,466 fonts: every script
   agrees with every covering font (0 glyph, cluster and position
   differences), and the variable-instance check reported 0 fonts,
   0 instances and 0 agree (no variable font installed). The Zawgyi
   fonts of the `mm` sample directory are not Unicode fonts (their cmaps
   are the Zawgyi code points) and are not counted.
5. **Colour management is 8-bit and has no intents, no gamut mapping
   and no calibration.** The conversion goes 8-bit samples to 8-bit
   samples (nothing is dithered); every profile is applied with its
   media white point and relative colorimetry in mind, whatever
   rendering intents it declares, and an out-of-gamut colour is clipped
   to sRGB rather than compressed. A lookup table is interpolated as
   littlecms interpolates it (linearly over the leading inputs,
   tetrahedrally over the last three), which the format leaves open and
   which other colour engines may do differently; an 8-bit table is
   read at its own precision, where littlecms's default transform
   resamples it. A profile of a space other than RGB, grey or CMYK (a
   Duotone or an n-colour one), a grey profile without a curve or a
   one-input table, and a CMYK profile on anything but a TIFF's inks are
   reported by `fdk_image_info_icc_summary` but not applied.
   Wide-gamut and HDR output exists only on Wayland compositors that
   offer `wp_color_manager_v1` (docs/rendering.md, "Colour management
   on Wayland"): the window's surface is described to the compositor and
   a canvas in a colour space keeps its samples in that space. It was
   checked against the mock compositor only — no real compositor's
   answer and no wide-gamut or HDR display has been seen (docs/STATUS.md
   has the commands). On such a canvas the non-separable blend modes
   keep their sRGB luminance coefficients and a blur on a PQ canvas runs
   on the encoded samples; a window in a space draws through the canvas,
   never through GL; X11 and Windows have no colour management and
   Windows' advanced colour is not implemented.
6. **A window's canvas stores 8 bits per channel.** A canvas with 16
   bits per channel (`fdk_canvas_create16`, src/canvas16.c) keeps a
   composition at depth through layers, masks, operators, gradients,
   shadows and the blur, and composites a 16-bit picture
   (`fdk_image16`) onto its samples unquantized; it is offscreen, and a
   16-bit composition reaches an 8-bit window through one quantization
   (its 8-bit view, or `fdk_canvas_draw_image16` of a picture copied
   from it). Gradients and text are 8-bit sources.
7. **Native Wayland GL presentation** — open for the swap-count and
   frame-rate criteria after the 2027-01-02 hardware follow-up. On
   2027-01-01 (labwc 0.8.3, wlroots 0.18.2, NVIDIA GeForce GTX 1050 Ti,
   driver 550.163.01) CPU presentation, `gl_surface`, GL areas and short
   GL-presented runs worked, but repeated GPU presents (five or more
   frames in `gl_area` and `hello_window`) intermittently stalled after
   a few frames; a debug trace of a hung `hello_window` run showed five
   EGL swaps and an unanswered Wayland frame callback for the next swap.
   The cause, in FDK's code: the CPU present path paced itself with FDK's
   own `wl_surface.frame` callback (one commit while a callback is owed,
   the rest queued until its answer), but the GL present path never
   asked for or consulted that callback — every `fdk_window_present`
   called `eglSwapBuffers` on a context made with swap interval 1, so
   the driver throttled inside the swap by waiting for a frame callback
   of its own, and a compositor withholding that callback (a hidden or
   unanswered window) blocked the whole event loop in the swap. Fixed
   (src/platform_wayland.c, src/gl_backend.c): the Wayland EGL context
   is made with swap interval 0, and the GL path is paced like the CPU
   path — the callback is requested before each swap, presents made
   while it is owed wait in the damage queue and go out on the answer,
   and a callback asked for when nothing was committed is cancelled. The
   mock compositor asserts the pacing on the wire (one callback owed at
   a time, every commit preceded by its request, no commit while a
   frame is owed, the client alive while the answer is withheld).
   The first frame: a present made before the compositor's first
   configure was dropped (nothing may be committed before it), so
   `scene_gpu_probe` — which presents before it processes an event —
   read back frames that had never been drawn. The backend now keeps
   such a frame (it counts as pending) and commits it, whole, on the
   configure without another present; `tests/clients/first_frame_probe`
   and the mock's `firstframe` scenario check it on the wire (the buffer
   that follows the ack carries the frame; the scenario fails on the old
   code). `scene_gpu_probe` now waits after each present until nothing
   is pending, so its frames are drawn and committed before it reads
   them back.
   On 2027-01-02, in the native labwc session on the same machine (one
   1920x1080 output at 143.996 Hz, scale 1, commit `7bec899`), the fixes
   were verified on the GPU:
   - the freeze matrix (`FDK_RENDER=gpu`, `--backend wayland`,
     `--frames 300`, `timeout 60`, five runs each of `hello_window`,
     `gl_area` and `scene_gallery`) exited 0 in 15 of 15 runs
     (5.98–6.99 s);
   - `first_frame_probe --backend wayland` reported 3 PASS, 0 failures;
     `scene_gpu_probe --backend wayland` and
     `FDK_RENDER=gpu gl_area_probe --backend wayland` reported 0
     failures, each with one expected SKIPPED because Wayland has no
     capture protocol for the window's own pixels; X11 equivalents
     passed (`first_frame_probe`: 3 PASS plus one expected Wayland-only
     skip);
   - `hello_window --frames 600` exited 0 in 10.52 s with 119 swaps
     while covered by another window (unobstructed: 11.50 s, 599 swaps),
     so the frame count did not run ahead of the compositor;
   - `gl_area` pause/resume was fixed (its loop dispatches widget
     events), the user confirmed it stops and resumes the triangle on
     screen, and stdout printed `gl area: paused` / `resumed`;
   - `gl_area_probe` now captures X11 windows only and reports the skip
     on Wayland instead of asking X for a Wayland window.
   Two checks of the follow-up did not pass fully:
   `hello_window --frames 120` with `FDK_GPU_DEBUG=1` counted 118–120
   `swapped=1` (six of the last eight runs 120, two 119), not always
   120. That count is of commits, not of presents, and the criterion was
   wrong: a present made while the compositor still owes the callback of
   the frame before is kept and goes out with the next commit (the
   pacing above), so a few of the 120 presents share a swap — none is
   lost, each one's damage goes out. `FDK_GPU_DEBUG=1` now says what
   became of every present (`present swapped`, `present kept (waiting
   for the compositor's answer)` or `(waiting for the configure)`,
   `present failed`; a kept frame's commit is logged `kept frame
   committed`), so the criterion is exact: with
   `FDK_RENDER=gpu FDK_GPU_DEBUG=1 ./build/examples/hello_window --frames 120 2>&1 | grep "gpu: present"`,
   the lines ending in `swapped` plus those beginning `gpu: present kept`
   count 120 and no line says `failed`. And `perf_scene --backend wayland --frames 120` reported
   `path=gpu`, `pacing=frame-callback` and the NVIDIA renderer but 51.7
   fps with 400 moving nodes and 49.6 fps with 20 moving (earlier 40.9
   and 39.7), not near the 144 Hz output's refresh — the benchmark then
   waited after each present with a 16 ms event timeout, which no frame
   callback ends. It is driven by the window's frame clock since (the
   nodes move in the frame callback, the loop presents on the tick; the
   perf line reports the paced rate, the drawing time apart from it and
   the estimated refresh), and the run on that output is still to be
   made. Gap 7 therefore stays open for the swap-count and Wayland
   frame-rate criteria; the stall and first-frame issues are resolved
   and verified, and the wrong-backend capture check now skips honestly
   on Wayland.
8. **CID-keyed CFF fonts drew nothing** (Noto Sans CJK, Noto Serif CJK
   — their TTCs, every face; reported 2027-01-01 on the installed
   fonts) — resolved 2027-01-02. The CFF binder bounded each font DICT's
   Subrs offset by the size of the font DICT's private DICT; the offset
   is relative to the DICT's start and is not bounded by its size — the
   INDEX usually follows the DICT, and in Noto Sans CJK's 18 font DICTs
   it lies hundreds of bytes to a megabyte past it — so the binder
   rejected every font DICT that had subrs and the whole font rendered
   blank. Fixed in src/cff.c (the table's own bounds are the limit).
   `tests/cff_regression.c` loads a generated CID-keyed fixture whose
   font DICT keeps its subrs 200 bytes past its private DICT (fails on
   the old code: no outline, no ink), and `paragraph_regression` run
   with `FDK_TEST_CJK_FONT=<path>[,face]` passes with the installed CJK
   fonts (checked in the sandbox against Debian's `fonts-noto-cjk`
   20220127: Noto Sans CJK and Noto Serif CJK, Regular and Bold, faces
   0–4, horizontal and vertical ink). The examples and the paragraph
   regression enumerate every system font (the 512-font cap that hid the
   families sorting late is gone; the scan itself stops at 4,096 files).
   On the reporting machine on 2027-01-02,
   `FDK_TEST_CJK_FONT=/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc ./build/paragraph_regression`
   reported 0 failures and 0 skips, `./build/cff_regression` reported
   OK, and the user confirmed the vertical Japanese/Chinese column
   including 中文 is visible in `./build/examples/paragraph` in the
   native Wayland session.

9. **Two canvas workloads stay behind Qt's painter: the gradient and
   the layer pop** (docs/rendering.md, "Against Qt's painter";
   `gradient_round_box` 26 against 5 ms, `layer_opacity` 20 against
   8 ms, on 2027-01-02). Both compute each pixel's colour in double
   precision from FDK's own formulas — a gradient interpolates its stops
   in linear light and encodes each pixel through a 4,097-entry table; a
   pop at an opacity applies the Porter-Duff factors with the opacity as
   doubles, the same values a masked pop or another operator produces —
   so a kernel can only run the same operations wider (the gradient's
   AVX2 span does, 6.7 -> 2.6 ns a pixel), not swap them for 8-bit
   integer arithmetic as Qt does without changing pixels. The other
   eleven measured workloads are ahead of Qt, the stroke and the path
   fill by 2.3 and 82 times.

Closed in session 8 (for the record): CFF/OTF font loading (the
Type 2 decoder's ok-flag and shared-stack bugs), fdk_system_theme_get
(X11 _NET_WM_COLOR_SCHEME), and Wayland set_icon (xdg_toplevel_icon_v1
with the honest fallback). All three are in the DONE inventory above
and suite-covered.

### Path operations (pathops.c, pathbool.c, record.c)
- Regions, path measurement, hit tests, intersections, boolean path
  operations (pieces classified by sampling either side; a crossing is
  one pair of doubles for both paths and a vertex inside a segment cuts
  it), cosmetic strokes, raster-operation blits, pattern fills (through
  `fdk__path_alpha`), glyph/text outlines, 3x3 projective maps and the
  recording of canvas primitives (`cv->rec`; the shape helpers in
  render.c and stroke_path record themselves under `rec_guard`, their
  inner path fills are not recorded again).

### Animation (animation.c, tween.c, app.c's state machines, widget.c)
- Tracks, players and groups on a window's frame clock or the core
  timers; a player freed inside its own callback is released when the
  callback returned (it used to be marked and never freed — LSan).
- `fdk_tween` tweens INT/DOUBLE/BOOL properties of fdk_objects through a
  player: every step is an `fdk_object_set_property` write. The
  `fdk_state_machine` assigns properties on entering a state and
  animates transitions. `fdk_window_set_layout_animation` animates
  relayouts in the widget tree (the drawn rectangle is interpolated for
  the paint; input and `fdk_widget_rect` use the final rectangles).
- Reduced motion ends all of them at once.

## State notes (updated after the Phase 1-8 hardening pass)

- The Wayland font browser scroll test checks all three gutter columns
  over the full height of both captured pages.
- **Version**: The Makefile reads `FDK_VERSION_*` from `fdk.h` for the shared
  library and pkg-config metadata.
