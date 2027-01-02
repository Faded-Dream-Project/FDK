# FDK Roadmap

FDK aims to support the full range of applications developers can build
with GTK or Qt, from a small utility to an IDE, office suite, CAD workstation
or scientific instrument console. The dependency limit applies to what FDK
loads and links. It places no ceiling on toolkit features or application size.

**Parity target.** Cover the union of public GTK and Qt capabilities,
including obscure functions, extension points, tools and specialist modules.
Expose equivalent behaviour through a C17 API. Existing applications may
need source changes when ported. Record any behaviour a port cannot express
as an open defect. Game development itself is outside the target. Keep
graphics, physics, input and simulation capabilities used by applications.

**Start here.** Use [Phase 0](#phase-0-correctness) for the next fixes.
The [desktop report](docs/desktop-report.md) records the current implementation,
tests and limitations. [Verification status](docs/STATUS.md) tracks release
evidence. The [implementation history](#implementation-history) preserves
earlier milestones and session notes under their original numbering.

## Version strategy

- **0.x** releases follow phases 0–10 below. Start accessibility and test
  hooks in phase 1. Develop input and graphics together before expanding
  the widget set. Finish the core architecture before starting unrelated
  projects or new platforms.
- **1.0** requires [the parity review](#phase-10-large-applications-and-release)
  across all phases, stable public APIs and showcase applications that use
  only public headers without workarounds. Start the inventory in phase 0,
  build the applications throughout development and repeat the review at
  every milestone. Phase numbers group work. They do not delay testing.
- **2.0** is a longer-term proposal to speak both display protocols directly
  over sockets. The original Wayland wire client in commit `237484b` and
  `tools/wire_check*.py` provide starting points for comparison with the
  reference clients. Keep the 1.x backends working throughout.

## Development rules

- Use raw C17 throughout the toolkit. Keep X11 as the baseline.
- Limit new library dependencies to xcb, libwayland-client and Mesa or
  NVIDIA driver libraries. External test tools are allowed. XCB is the
  only X11 backend. Native XIM shipped (src/xim.c, raw C17).
  The existing optional HarfBuzz bridge still needs an internal replacement.
- Discover system fonts. Do not bundle fonts, icon themes or theme engines.
  Keep CPU rendering available and Vulkan optional.
- Reproduce each bug with a failing test. Preserve existing assertions.
  Test and document each feature. Keep probes in `tests/clients/` and user-facing examples in `examples/`.
- Build with `-Wall -Wextra -Werror`. Run `make check`, `make fuzz` and
  ASan, UBSan and LSan after each phase. Run `make check-desktop` for the
  extended Linux checks. Record mock, cross-build and hardware results separately.

## How to measure parity

The 22 December 2026 planning pass sampled the official indexes below.
These are counts of upstream records. They measure the size of the review.
They give no percentage of FDK completion. Index entries can overlap,
contain deprecated items or omit inherited and platform-specific members.

| Reference | Snapshot | Work to reconcile |
| --- | ---: | --- |
| [GTK](https://docs.gtk.org/gtk4/), [GDK](https://docs.gtk.org/gdk4/), [GSK](https://docs.gtk.org/gsk4/) | 6,442 / 3,317 / 444 | Widgets, display, input and rendering |
| [GLib](https://docs.gtk.org/glib/), [GObject](https://docs.gtk.org/gobject/), [GIO](https://docs.gtk.org/gio/) | 2,439 / 817 / 3,273 | Core types, runtime, application services and I/O |
| [Pango](https://docs.gtk.org/Pango/) and [GdkPixbuf](https://docs.gtk.org/gdk-pixbuf/) | 597 / 173 | Text layout and image handling |
| [Qt modules](https://doc.qt.io/qt-6/qtmodules.html) | 74 headings | Essentials, add-ons, previews, compatibility and commercial modules |
| [Qt classes](https://doc.qt.io/qt-6/classes.html) and [QML types](https://doc.qt.io/qt-6/qmltypes.html) | 2,050 / 1,242 | Type pages. Member and overload counts remain open |

GTK-family counts use each linked site's `index.json` symbols excluding
`content`. The live GTK page reported 4.25.2. Separate development additions
from the older release baseline below. Qt counts use module headings and
distinct definition-list links in the Qt 6.12 indexes. Track updates to
these moving references using versioned snapshots.

- [ ] Create a machine-readable inventory under version control. Record
  upstream project, release, module, stable symbol or signature, platform,
  source URL, owning phase, FDK equivalent, status, test, example and docs.
  Keep this file as the single roadmap. Generate audit tables from the data.
- [ ] Enumerate constructors, overloads, methods, free functions, macros,
  flags, enum values, properties, signals, slots, virtual hooks, interfaces,
  boxed types, metadata, callbacks and backend-specific native interfaces.
  Include QML attached and grouped properties, singleton types, value types,
  imports, revisions and tooling. Follow inherited and extension APIs.
- [ ] Reconcile the indexes with release headers, introspection metadata,
  module manifests, tools, documentation and migration guides. Include
  platform bindings, accessibility adapters, designer plugins, private
  implementation behaviours exposed through public contracts and APIs
  available only in particular build configurations.
- [ ] Review older GTK 3 and Qt 5 workflows, deprecated functionality,
  removed modules and preview APIs separately. Record a replacement for
  every distinct behaviour. Preserve the history when a symbol disappears.
- [ ] Track each mapping as unreviewed, missing, partial, blocked,
  implemented or behaviourally verified. Many upstream calls can use one
  FDK facility only when tests exercise every distinct contract. Record
  defaults, null handling, ownership, cancellation, thread affinity,
  notification order, errors and platform differences.
- [ ] Compare small independent reference programs against FDK using
  test-only upstream installations. Check results, signals, pixels,
  accessibility trees and failure paths. Add regressions for every mismatch.
  Report counts by release, module and platform. Flag new or unmapped
  symbols, stale evidence and regressions in CI.
  - [x] results and pixels: libharfbuzz (shaping, glyph extents, font
    metrics), Pango and Qt (text layout; the canvas painter's colours
    and extents), each in a regression or the self test when the
    reference is installed; every mismatch found became a fix with a
    regression (the left side bearing, the ligature's glyph in a cut)
  - [ ] signals, accessibility trees and failure paths; the counts by
    release, module and platform

For example, mapping a persistent model index requires inserting, moving,
sorting, filtering and deleting rows while a view holds an index. Check
that surviving items keep identity, removed items invalidate their indexes
and selection changes reach observers in the documented order. A table
that merely displays the same data leaves that mapping open.

## Audit baseline

The 21 December 2026 audit of `4da93b9` used GTK 4.24.2 and Qt 6.12.1 LTS
as comparison targets. The following results describe that commit.
The checklist incorporates subsequent work in the desktop report.

| Check | Result |
| --- | --- |
| Build with `-Wall -Wextra -Werror` | Clean |
| `make check` | 169 passed, 0 failed |
| Full suite under ASan + UBSan + LSan | 169 passed, no reports |
| Fuzzer (2000 iterations, previous audit of the same commit) | No failures |
| GCC `-fanalyzer` | Warnings, see Phase 0 |

Not covered: a real Wayland desktop, physical GPUs, Windows, macOS, screen
readers. The audit used targeted reading, probes and tools, not a line-by-line
review of all ~36,000 lines.

The tables use ✅ for an existing capability, 🟡 for partial support and
❌ for missing work. Checked tasks cover the stated scope only. See the
[desktop report](docs/desktop-report.md) for the limits of each test.
A tick records the specific result described. No whole phase has met
all its release requirements. The tables track broader capabilities.

The latest audit reran `make regressions`, `make check-desktop` and
`sh tests/desktop_apps.sh`. All passed. The previous full XCB and Xlib
runs each passed 169 self-tests. Those totals exclude the extra checks.

## Phase 0 Correctness

The first six input and shortcut findings have regression tests in
[the desktop report](docs/desktop-report.md#1-input-and-shortcuts).
The XIM references predate the Xlib removal: the X11 backend is XCB
now, and the input-method work landed as a native XIM client in raw
C17 (src/xim.c, no Xlib and no xcb-imdkit), driven end to end against
a live XIM server in the suite (tests/clients/xim_fake_server.c +
xim_test.c).

- [x] Correct Wayland Alt and Logo modifier masks, including latched modifiers.
- [x] Bind a repeat-capable Wayland seat and implement repeat timing and cancellation.
- [x] Resolve named keysyms including `abreve`, `scircumflex` and `Cyrillic_ef`.
- [x] Honour Wayland keyboard layout groups for the tested four-layout map.
- [x] Dispatch menu accelerators from shortcut labels.
- [x] Preserve multi-character Xlib XIM commits and preedit updates in
  [callback tests](tests/input_regression.c).
- [x] Verify inline preedit drawing, cancellation and candidate positioning with a live XIM server. Implemented as the native XIM client for the XCB backend (src/xim.c, raw C17 speaking the XIM wire protocol: discovery through XIM_SERVERS and the selection owner, TRANSPORT negotiation, the _XIM_XCONNECT handshake, inline-chunk and property packet framing, all on a dedicated XCB connection). Verified against a live server — tests/clients/xim_fake_server.c, a real XIM server over XCB scripted by keysym: the suite scenario runs it with xim_test.c under Xvfb and asserts the inline preedit, the cancellation, the commit landing in the focused entry, the pass-through key and the candidate spotLocation inside the entry's rect. fdk_ime_enable/disable drive the context (focus, reset, destroy, close, disconnect) through the shared fdk__ime_notify hook.
- [x] Check the full chunk header length in `xcursor_parse` before reading its fields.
- [x] Add allocation-failure coverage for `fdk_widget_table_add_column`.
  The code now stores the first successful reallocation before attempting
  the second. Test retry and teardown after either allocation fails.
- [x] Triage the other analyzer warnings: possible NULL dereferences (`widget.c`, `widget_menu.c`, `platform_x11.c`), unchecked `fdopen` (`dnd.c`, `clipboard_formats.c`), possible leaks. Fixed: the future use-after-free in `fdk_future_after`/`map_common`, both unchecked `fdopen` paths, the state-less MENUBAR child `fdk_widget_menu_add`/`fdk_menu_create` left behind, the unchecked selection-set growth in the list, and the `memcpy(NULL, 0)` on the empty join. The false positives and their reasons are in [docs/analyzer-triage.md](docs/analyzer-triage.md); `platform_x11.c` is gone and `platform_xcb.c` is clean.
- [x] Add the cursor parser to the fuzzer and exercise allocation failures across parsers. The fuzzer gained the cursor parse through the internal in-memory entry `fdk__cursor_parse_mem` (left_ptr + text .xcur seeds, 6,000 mutated iterations accepted or rejected cleanly), and `tests/parser_oom_regression.c` fails every allocation ordinal of the Xcursor, PNG and TTF parses in isolation: clean failure each time, no leaks under LSan, allocation-free retry succeeding.

Close this phase when tests establish a fix or rule out each reported fault.

## Phase 1 Core architecture

- [x] Build a focusable [custom meter](examples/custom_meter.c) with public
  headers. Its test checks sizing, dispatched input, focus, accessible name
  and model updates after drawing.
- [x] Deliver 1,000 worker submissions in FIFO order on the polling thread
  in a threaded build. See [model regression](tests/model_regression.c).
- [x] Ship the object system core: runtime type registration (classes
  and interfaces), checked casts, atomic reference counting with
  resurrection, parent ownership with cycle refusal, destruction
  notifications, per-object data, weak handles (thread-safe) and
  reentrancy-safe signals with GTK detail syntax, blocking, scoped
  connections and the documented destruction order. Covered by
  [object regression](tests/object_regression.c) (green under
  ASan/UBSan/LSan), the [object demo](tests/clients/object_demo.c) and
  the selftest's object-system suite; the ABI rules are in
  [docs/abi.md §6](docs/abi.md).
- [x] Ship the value/property/binding layer: the `fdk_value`
  variant with conversions and round-trip-safe serialization,
  typed properties installed on a type before its first instance
  (validators, canonical chain order, per-instance defaults), the
  `"notify::name"` signal with detail syntax, freeze/thaw grouped
  notifications, and bidirectional bindings with transforms,
  far-side validation and endpoint-death auto-unbind. Covered by
  [property regression](tests/property_regression.c) (green under
  ASan/UBSan/LSan), the [property demo](tests/clients/property_demo.c)
  and the selftest's property suite; the ABI rules are in
  [docs/abi.md §6.4](docs/abi.md).

| Capability | GTK / Qt equivalent | FDK |
| --- | --- | --- |
| Object lifetime, properties, signals with many listeners | GObject / QObject | ✅ object system core (session 11), values/properties/bindings (session 12), expressions and queued signal calls (session 13) |
| Public custom widgets: measure, allocate, draw, input, focus | GtkWidget / QWidget | ✅ the full hook set (measure/draw/input/describe/assign) plus size requests in both directions (a separate min from natural through the size_request hook, queried with fdk_widget_size_request) and baselines (fdk_widget_baseline; custom hook, text widgets by font ascent) |
| Layout manager interface | GtkLayoutManager / QLayout | ✅ public custom managers AND the built-in layouts living on the interface: the stack/box/grid algorithms are the fdk__builtin_layout_vt vtable — the container's default path calls it and fdk_layout_builtin_new installs it as a manager with identical results (verified rect-for-rect) |
| Actions and app shortcuts, mnemonics | GAction, GtkShortcutController / QAction, QShortcut | ✅ action groups with enable state + app accelerators (parse/dispatch) bound into the window's key dispatch (before the menus), plus the menu accelerators and mnemonics that already existed |
| Event capture and bubbling, controllers, gestures | GtkEventController / event filters | ✅ capture/target/bubble phases on every pointer/wheel/touch/tablet/gesture/key event (keys travel the focus chain), hooks installable per widget, consumption IS the arbitration rule; the pinch recognizer (fdk_gesture_pinch_new) claims in capture — on the Wayland gesture events that already existed |
| Application object, single instance, file opening | GtkApplication / QApplication | ✅ the app object (session 13): lifecycle hooks, the single-instance socket with command-line forwarding and "open" documents, background holds, session state, inhibition registry, action groups + accelerators, undo with merging, state machines with history |
| Main loop: watch file descriptors, post from threads | GMainContext / QEventLoop | ✅ the main context (session 13): sources with priorities, fd watches, idle, monotonic timeouts, nested dispatch, wakeups, thread affinity and cross-thread posts, on top of the existing timers/jobs |
| Non-blocking dialogs | GTK async dialogs / QDialog::open | ✅ async message/confirm/open-file/save-file (session 13): the dialog runs as a main-context source at the 16 ms frame cadence, the rest of the app keeps dispatching (verified: a repeating timer ticks during the dialog) |
| List and tree models, selection models, sort and filter | GListModel / Model-View | ✅ the model layer (session 13): a list-model INTERFACE on the object system (stores, filter/sort/slice/join proxies compose), persistent ids, batched mutations, transactions, fetch-on-demand, an independent selection, a tree store, a recycled item factory |
| Error and ownership conventions | GError / Qt conventions | ✅ the last-error string is per-thread (_Thread_local): a worker's failure never clobbers the main thread's error (verified in the object regression); ownership conventions follow the ABI doc's caller-owns rules |

- [x] Write an ABI design document before implementing: opaque types, versioned structs.
  [docs/abi.md](docs/abi.md) records the object model (opaque handles,
  versioned/append-only descriptor structs, frozen value structs), the
  enum and function-contract rules, symbol visibility and the SONAME
  discipline; the layout-manager interface is its worked example.

The public-header widget milestone is met. Earlier sessions shipped the
ABI design document, the custom-widget allocation hook (`assign` in
`fdk_custom_hooks`) and the public layout-manager interface
(`fdk_layout_custom_new` + `fdk_widget_set_layout_manager`, with
`fdk_layout_child` / `fdk_layout_measure_child` inside the hooks) —
covered by `tests/custom_layout_regression.c`, the `custom_layout`
example and the P1 selftest scenario, all green in `make check`.

The object system core shipped next (session 11): `fdk_type_register`
with the frozen `fdk_object` header (one pointer, docs/abi.md §6),
subclass and interface registration, checked casts, atomic reference
counting with resurrection from destruction notifications, parent
ownership, weak handles, per-object data and the reentrancy-safe
signal layer. The regression reproduces every documented rule —
including the deferred disposal when a handler drops the emission's
own guard reference mid-delivery — and the example walks the whole
surface headless. Widgets have not been retrofitted onto
`fdk_object` yet; they keep their own handler structs until the
values/bindings layer defines what the refactor migrates first.

Session 12 added the value/property/binding layer on top of the
object system: `fdk_value` (bool/int64/double/string/object, honest
conversions, round-trip-safe as_string/parse), properties
(`fdk_type_install_property` before the first instance — names
unique along the chain, canonical root-first indexing, deep-copied
defaults, the zero default for strings, explicit READ/WRITE flags,
an optional validate hook that may clamp or reject), the
`"notify::name"` emission riding on the signal detail rule,
freeze/thaw grouped notifications, and `fdk_binding` (initial sync,
detail-only delivery, transforms that may decline, far-side
validation, endpoint-death auto-unbind through destroy
notifications — the binding holds no endpoint references).
Remaining in this table's row: expressions and queued calls, the
main context, the application object and the models below.

Session 13 finished Phase 1. The three reported bugs went first
(pointer motion firing menu accelerators, the modal iteration caps
that made dialogs cancel themselves, strndup breaking MinGW). Then
the main context (`fdk_main_context`: sources with priorities,
custom sources, fd watches, idle, monotonic timeouts, nested
dispatch, a self-pipe wake, thread affinity, cross-thread posts) —
with the threading wrappers (mutex/cond/once/TLS) and futures
(progress, cooperative cancellation, dependencies, map/reduce) over
the existing job pool; expressions (many-to-one bindings with
stable watch nodes) and queued signal calls; the shared data
models (a list-model interface on the object system — stores plus
filter/sort/slice/join proxies, persistent ids, transactions,
fetch-on-demand, an independent selection, a tree store, a recycled
item factory); the application object (lifecycle, the
single-instance socket with command-line forwarding, holds,
session state, the inhibition registry, action groups with
accelerators, undo with merging, state machines with history);
non-blocking dialogs (the shared main-context driver); event
propagation (capture/target/bubble with consumption as the
arbitration rule, the pinch recognizer, app accelerators in window
key dispatch); size requests in both directions and baselines; the
built-in layouts refactored onto the manager interface
(rect-for-rect identical); and the per-thread last error. Four
self-verifying demos cover the new surface (mainctx_demo,
model_demo, app_demo, event_phases — green plain and under
ASan/UBSan/LSan; event_phases feeds synthetic events
deterministically), the property/object regressions grew sections,
and the full selftest suite ran green through the dispatch and
layout refactors.

### Lifetimes, composition and concurrency

- [x] Add runtime type registration, interfaces, checked casts, reference
  and weak handles, parent ownership, destruction notifications, deferred
  disposal, safe reentrancy, scoped connections and per-object data.
  Shipped in session 11 ([object regression](tests/object_regression.c),
  [object demo](tests/clients/object_demo.c), [docs/abi.md §6](docs/abi.md)).
- [x] Support typed values, variants, conversion and serialization, property
  validation, grouped notifications and bidirectional bindings, with signal
  ordering, blocking and disconnection during delivery already in the
  object system core. Shipped in sessions 11-12
  ([property regression](tests/property_regression.c),
  [property demo](tests/clients/property_demo.c), [docs/abi.md
  §6.4](docs/abi.md)).
- [x] Add expressions (properties computed from other properties, the
  GBinding-expression chain) and queued signal calls (emissions deferred
  to the main context's dispatch). Shipped in session 13:
  `fdk_expression` (many-to-one: watch N source properties, evaluate
  into one target; stable watch nodes, one source dying only removes
  that source, target death unbinds, ownership mirrors the binding's)
  and `fdk_signal_emit_queue` (a main-context post carrying a strong
  object reference and a byte-wise event copy, deliverable from any
  thread). Checked by the extended
  [property regression](tests/property_regression.c) (green plain and
  under ASan/UBSan/LSan).
- [x] Add a main-context API with custom event sources, priorities, idle
  handlers, monotonic deadlines, nested dispatch, wakeups and thread affinity.
  Support futures, progress, cancellation, task dependencies, parallel
  map/reduce, locks, conditions, atomics and thread-local storage. Shipped
  in session 13: `fdk_main_context` (sources, fd watches, idle, timeouts,
  posts with a self-pipe wake, run/quit, acquire/release), the threading
  wrappers (mutex, cond, once, TLS; plain C11 atomics need no wrapper) and
  the futures layer (progress, cooperative cancellation, dependencies,
  map/reduce). Checked by [mainctx_demo](tests/clients/mainctx_demo.c)
  (self-verifying: 17 checks, green plain and under ASan/UBSan/LSan); the
  contracts are in fdk.h. fd watches are POSIX-only (Windows has no
  poll()); the no-threads build keeps every semantic minus the pool.
- [x] Provide application lifecycle hooks, command-line forwarding, document
  activation, session recovery, inhibition, background holds, action groups,
  undo stacks, command merging and hierarchical state machines with history.
  Shipped in session 13: `fdk_app` (startup/activate/open/command-line/
  shutdown signals, a single-instance Unix socket with argv forwarding to
  the primary, quit deferred while holds exist, an async-poll driver so
  jobs complete during the run, session save/load under
  XDG_CONFIG_HOME, the inhibition cookie registry — the session-backend
  integration itself is pending, see KNOWN.md), action groups (add/has/
  activate/enabled + a "changed" signal) with app accelerators
  (parse + dispatch, wired into app key handling; the widget-layer
  binding is the Phase 2 retrofit), the undo stack (execute-first merge
  semantics, drop-oldest limit, redo), and string state machines with
  wildcard transitions and a return-through-history stack. Checked by
  [app demo](tests/clients/app_demo.c) (green plain and under
  ASan/UBSan/LSan; two real bugs fixed on the way: the shared
  undo/redo capacity and the run-to-run socket ownership).
- [x] Expose size requests in both directions, baselines, allocation, child
  properties, constraints, custom layout managers, invalidation, picking,
  event capture, target and bubble phases, and gesture arbitration.
  Session 13 closed the open parts: size requests in both directions
  (fdk_widget_size_request; the size_request custom hook separates
  minimum from natural — built-ins report min = natural, documented),
  baselines (fdk_widget_baseline: text widgets by font ascent, custom
  hook, containers -1), event capture/target/bubble phases
  (fdk_widget_add_capture/add_bubble/remove_hook: capture walks
  root-to-target, keys travel the focus chain, a consumed hook stops
  everything — the arbitration rule), and the pinch recognizer
  (fdk_gesture_pinch_new) claiming gestures in capture over the
  Wayland gesture events. Allocation (the assign hook), child
  properties (fixed size/expand/margin/min-max/layout), constraints
  (the min/max clamps), custom layout managers (the interface
  below), invalidation (invalidate) and picking (hit-test) were
  already shipped. The app's accelerators now bind into the window
  (fdk_window_set_app: Ctrl+S dispatches before the menus). Checked
  by [event_phases](tests/clients/event_phases.c) (synthetic events,
  deterministic: phase order, consumption, arbitration, size
  requests, baselines, accelerators), wired into the selftest.

### Shared data models

- [x] Follow the [model and view contracts](https://doc.qt.io/qt-6/model-view-programming.html)
  for flat and hierarchical data with typed roles (items are fdk_objects;
  their properties ARE the roles), persistent indexes (ids never reused,
  stable across removals and moves), batched inserts, moves, removals,
  splice resets, edit transactions (begin/end with one combined change)
  and an independent selection model (positions tracked through the
  model's changes, single/multiple, range ops, iteration). Shipped in
  session 13 ([model demo](tests/clients/model_demo.c), green plain and under
  ASan/UBSan/LSan; the contracts are in fdk.h's model section).
- [x] Compose filtering, sorting, slicing, joining and flattening (the
  join proxy IS the flatten), with tree expansion as data on the tree
  store. Incremental updates: every proxy pointer-diffs its old and new
  visible sequences (common prefix + suffix) and emits the one hunk a
  view must rebind; fetch-on-demand through a producer callback (which
  may post to a main context — asynchronous arrival); stable identity
  through the persistent ids; drag moves (identity travels); edit
  transactions. Section grouping stays open: it is a display concern
  for the view layer.
- [x] Support recycled item factories and delegates with bind, unbind
  and teardown hooks (fdk_item_factory: acquire/release/flush with a
  free-list pool — one cell created for many acquires, verified).
  Variable row heights and shared scroll anchors are view-side state,
  deliberately out of the factory. Concurrent views while a background
  producer changes the model: the demo's producer thread posts appends
  through the default main context, which is the supported thread
  model (mutations arrive on the model's thread).

## Phase 2 Input, windows and display

- [x] Switch between US, Russian, German and Romanian layouts on Xvfb
  using [XTEST](tests/x11_groups.sh). Check AltGr, latched modifiers and
  dead keys separately with a [generated keymap](tests/keyboard_regression.c).
- [x] Transfer 2,097,171 bytes of text between independent clients on
  [X11](tests/desktop_apps.sh) and [nested Weston](tests/weston.sh).
- [x] Allocate 1600×1000 buffers for an 800×500 logical surface at 2×
  under [headless Weston](tests/weston_scale.sh).
- [x] Test live changes across mixed-DPI displays and fractional sharpness.
  - [x] a live scale change on a window that is open at the time
    (hotplug or a settings change, not a setup-time query) — the
    fractional mock scenario prefers 1.5 at startup, lets the window
    present, then prefers 2.0 mid-session: the client's canvas
    re-buffers from 150x120 to exactly 200x160 and redraws. What the
    mock proves: the buffer dimensions, the viewport mapping back to
    the logical 100x80, and the rendered detail — a red rectangle at
    content (10..30) lands at buffer (15sc,15sc) with grey one
    content pixel left at BOTH scales, i.e. the detail is genuinely
    rendered at the new scale, not stretched
  - [x] the window's output-set membership updates through the change
    — the fractional test observes A → A+B at 1.5×, then B at 2×
    via wl_surface enter/leave events and fdk_window_on_output.
  - [x] fractional sharpness holds through the change (no blurry
    re-render at the new scale) — the pixel checks at the scaled
    positions pass at 1.5 AND at 2.0 (see the scenario's checks:
    exact red at the scaled interior and grey one buffer pixel
    outside the left edge, on every frame)
  - [x] [RandR virtual monitors](tests/randr.sh) move one open window from
    1× to 2× and back. Xvfb needs a screen change notification after a
    logical monitor deletion. The test verifies that the window returns
    to 1× when that notification arrives.
  - [x] The Wayland mock removes output A after the window moves to B.
    The client observes one remaining output and B moves to index zero.
  - Physical monitor hotplug has not been tested.
- [ ] Exercise touch, gestures and pen input on physical devices. The
  [contact regression](tests/contact_regression.c) calls listeners directly.
  - [ ] touch on real hardware
  - [ ] multi-touch gestures on real hardware
  - [ ] pen input (pressure and tilt) on real hardware

| Capability | FDK |
| --- | --- |
| Full XKB behaviour (layouts, latch, lock, AltGr, dead keys, compose) | 🟡 X11 GetMap types and Wayland named level maps, four groups, up to 16 levels, AltGr, dead keys and compose. The server applies latch and lock actions. A remapped LevelThree is tested. Arbitrary virtual modifier definitions are still limited. |
| Input methods with inline preedit and candidate positioning (XIM plus IBus/Fcitx on X11, text-input on Wayland) | ✅ X11 XIM preedit and spot location, including IBus and Fcitx5 via their XIM servers. Wayland text-input covers surrounding text, deletion, hints and cursor rectangles. |
| Touch, multi-touch gestures | ✅ Wayland and X11 XI2 touch contacts and pinch gestures. Synthetic coverage only. |
| Tablet and pen pressure and tilt | ✅ Wayland tablet events and XI2 pressure and tilt valuators. Synthetic coverage only. |
| Smooth and kinetic scrolling | ✅ Fractional scroll distances and time-based deceleration on finger stop in scrollable widgets. X11 core wheels use detents. |
| Multiple windows, modality, parenting | ✅ Native transient parents and parent-scoped modal input filtering. Unrelated windows remain interactive. |
| Popup surfaces that extend beyond the window, with edge placement | ✅ Wayland xdg_popup with positioner constraints and X11 override-redirect popups with edge flipping and clamping. |
| Window state events (minimized, maximized, tiled, focus) | 🟡 Focus transitions, X11 window manager state and Wayland maximized, fullscreen and tiled configure events. Wayland does not report minimization. |
| Monitor hotplug and change events | ✅ Wayland output updates and removal, X11 RandR 1.5 notifications. Refresh the output list on FDK_EVENT_MONITORS_CHANGED. |
| Per-monitor scaling, fractional scaling, automatic X11 HiDPI | ✅ Wayland fractional viewports and live scale changes. X11 RandR monitor density with XSETTINGS fallback. Xvfb verifies 1× → 2× → 1× and a screen change after output removal. Physical monitor changes remain untested. |
| Blurred background protocol (GTK 4.24) | ✅ Wayland ext-background-effect-v1 and X11 KDE blur regions where advertised. The compositor controls the visual result. |
| Session save and restore (planned for GTK 4.26, present in Qt) | 🟡 Application checkpoint for one window, restoring size, maximization and X11 position. X11 WM_SAVE_YOURSELF support. Desktop-managed relaunch is outside this API. |
| Clipboard: any type, asynchronous, large transfers | ✅ Event-loop MIME reads with cancellation and timeout on X11 and Wayland. Xvfb verifies 2,097,171 binary bytes during timer dispatch. |
| Drag and drop with actions and drag icons | ✅ Wayland drag icon surfaces and XDND pointer-following preview windows with negotiated actions. |
| Cursors, custom and animated | ✅ Named cursors, custom hotspots and copied frame sequences on X11 and Wayland. X11 uses monochrome cursor masks. |

The [desktop regression](tests/desktop_regression.c) feeds synthetic XI2
packets and checks kinetic scrolling and modal input. The
[Wayland regression](tests/contact_regression.c) covers contact callbacks
and animated cursor backpressure. The [desktop probe](tests/clients/desktop_probe.c)
checks popup placement, window state, blur, session geometry and asynchronous
binary clipboard reads. [Real XIM peers](tests/xim_bridges.sh) check IBus
and Fcitx5 input context creation. Preedit text and commit assertions use
the fake XIM server. These checks do not certify physical hardware.

### Native integration and input edge cases

- [ ] Expose seats, physical devices, axes, timestamps, serials, grabs,
  pointer constraints, relative motion, button mapping, stylus tools,
  erasers, tablet pads, gesture cancellation, momentum and high-rate input.
  - [x] seats — fdk_input_seat_count() + fdk_event.seat: the wl
    backend binds every seat the registry names (up to four) and tags
    pointer/keyboard events with the seat they came from; X11 and
    Win32 report exactly one. E2E: the seats mock scenario advertises
    a second wl_seat and drives both pointers — the client sees two
    seats and every event carries the right tag ('motion 1201 seat
    1', 'button 1202 seat 1'). One pointer and one keyboard focus
    are tracked at a time (the last seat to act owns them — the
    single-widget interaction model, documented in the header)
  - [ ] physical devices — Linux sysfs input nodes exposed by fdk_input_devices.
    Hardware validation remains open.
  - [x] axes — fdk_event.as.scroll.source: what produced the
    scroll (FDK_SCROLL_WHEEL/FINGER/CONTINUOUS/TILT, from the wl
    axis_source event; X11 wheel notches are FDK_SCROLL_WHEEL — it
    has no smooth-scroll protocol). E2E: the axes mock scenario sends
    a finger drag and a fling and the demo reports 'dy=-0.20 src=1',
    'dy=-0.50 src=2'
  - [x] timestamps — fdk_event.time: the platform's input clock in
    ms (the compositor's on Wayland, the X server's on X11 — motion,
    buttons, keys, wheels, scroll, touch, gestures). E2E: the inputts
    mock scenario sends deterministic times and the demo reports
    them back exactly ('motion 1111 0', 'button 1112 778',
    'key 1114 781')
  - [x] serials — fdk_event.serial: the Wayland request serial where
    the protocol carries one (pointer enter, buttons, keys, touch
    down, gesture begin — the serial to activate popups or start
    drags with); 0 otherwise, and X11 has none (its timestamps ride
    fdk_event.time). Same E2E: the enter's synthetic motion carries
    the enter's serial 777, the buttons 778/779, the key 781
  - [x] grabs — fdk_pointer_grab(win, grab): X11 wraps XGrabPointer
    (async modes, the window as the grab target, ungrab with the
    current time); Wayland clients cannot grab — the compositor owns
    grabs, drags and popups get implicit ones — so it fails honestly
    there, and the capwl scenario asserts the error names the
    backend. E2E cross-process: the holder grabs through FDK and a
    raw-Xlib peer's own grab is refused with AlreadyGrabbed — proof
    the server pointer really changed hands — then the release lands
    cleanly
  - [x] pointer constraints — fdk_pointer_constraint(win,
    LOCK/CONFINE/NONE) over zwp_pointer_constraints_v1 (persistent
    lifetime, the whole surface as the region) +
    fdk_pointer_constraint_state() reporting the compositor's own
    activation events (locked/unlocked, confined/unconfined) — never
    the request's echo. X11 has no protocol equivalent: the honest
    failure names the backend (the cap probe asserts it). E2E: the
    constraint mock scenario locks, releases, confines and releases
    — each state change is the mock's activation event
  - [x] relative motion — fdk_pointer_relative(win, enable) opts
    into zwp_relative_pointer_v1; its 120.8-fixed deltas arrive as
    FDK_EVENT_POINTER_RELATIVE with the dx/dy in window-content
    pixels (as.motion.x/y). X11 has no relative protocol here — the
    honest failure names the backend (the cap probe asserts it).
    E2E: the relative mock scenario sends dx=5, dy=7 and the demo
    reports 'rel 5 7', then releases cleanly
  - [x] button mapping — fdk_pointer_button_map /
    fdk_pointer_set_button_map: X11 reads and writes the server's
    map (XGet/XSetPointerMapping — the whole map, every button the
    device reports: Xvfb's pointer has ten, and a partial map is a
    BadValue; a held button is an honest refusal). Wayland's buttons
    are the compositor's business: get reports none, set fails
    honestly naming the backend (the capwl scenario asserts both).
    E2E: the button_map_probe swaps the middle and right buttons,
    verifies through FDK AND a raw Xlib read ('raw agrees: yes'),
    then restores
  - [x] stylus tools and erasers — Wayland tool type, tilt, pressure and frame time
  - [x] tablet pads — Wayland button, mode, ring and strip events.
    Listener regressions are separate from physical-device checks above.
  - [x] gesture cancellation — a cancelled touch sequence (the wl
    touch cancel event) reports FDK_CONTACT_CANCEL for every contact
    AND a final zeroed FDK_EVENT_GESTURE with cancelled set, so
    recognizers end cleanly instead of in silence. E2E: the
    inputrate mock scenario drives a two-finger pinch apart and
    cancels it — 'gesture moved cancelled', both contacts cancelled
  - [x] momentum — fdk_event.as.scroll.stopped: the wl axis_stop
    that ends a smooth-scroll sequence surfaces as a zero-delta
    SCROLL with stopped set (the source rides along), so apps finish
    their fling handling; X11 wheel notches are complete on arrival
    (no stop exists there). E2E: the same axes scenario asserts
    'stopped (src 2)'
  - [x] high-rate input — the event queue drops nothing: a burst of
    100 pointer motions sent in one batch all arrive ('motions:
    101' with the enter's synthetic motion), each with its own
    timestamp, and FDK never coalesces input behind the app's back.
    E2E: the inputrate mock scenario
- [x] Support multi-stroke shortcuts, alternative bindings, application,
  window and widget scope, conflicts, user remapping, keyboard navigation,
  access keys, shortcut recording and platform-specific key names. The
  Phase 2 engine is `fdk_shortcut_map` (src/shortcut.c, public API in
  fdk.h): chains up to four strokes dispatched by a pure state machine
  (timeout, missed-stroke fall-through, reset on focus loss),
  alternative bindings per action, application/window/widget scopes
  with widget > window > application precedence and newest-wins
  shadowing, exact-duplicate conflict reporting across overlapping
  scopes, remove/rebind for user remapping, a single- and
  multi-stroke key recorder, and platform display names (Cmd/Option
  on Apple, Win on Windows, Super on X11). Keyboard navigation (Tab
  traversal) and access keys (menu '&' mnemonics) already ship with
  the widget layer. tests/shortcut_regression.c drives 51 checks
  without a display; examples/shortcuts.c demonstrates every half of
  the item as it runs.
- [x] Handle surrounding text, deletion requests, preedit attributes,
  selection and cursor offsets, reconversion, handwriting, virtual keyboards,
  input hints, privacy modes and candidate geometry across scale changes.
  - [x] input hints — the public API (fdk_ime_set_hint with the zwp
    purposes) sets the content type on Wayland (set_content_type +
    commit through fdk__wl_ime_update, including on enable); the mock
    logs it with its values
  - [x] surrounding text — fdk_ime_set_surrounding and the Wayland
    batch (set_surrounding_text + commit through fdk__wl_ime_update);
    the entry refreshes its context after every IME event
  - [x] deletion requests — the FDK_IME_DELETE event delivered from
    zwp delete_surrounding_text, with the focused entry applying it
    (widget.c)
  - [x] privacy modes — the gate that keeps PASSWORD/PIN from ever
    leaving the entry (event.c)
  - [x] a dedicated mock-scenario E2E for the delete/privacy flow
    (tests/mock_compositor.py --scenario ime2): a committed string
    reaches the entry, zwp delete_surrounding_text 11,0 is applied
    ("Hello world" becomes empty, the surrounding update on the wire
    proves it), preedits drive the loop, the PASSWORD switch
    (content_type 8) stops every surrounding byte on the wire while
    the client keeps calling set_surrounding, and the client exits
    cleanly after the close
  - [x] preedit attributes (XIM feedback arrays) — per-character flags
    exposed on preedit events, tested against the live XIM test server
  - [x] selection and cursor offsets into the IM — UTF-8 byte offsets
    on Wayland, with private context and both offsets cleared
  - [x] reconversion — focused selection to preedit and replacement commit
  - [x] handwriting — stroke input through an application-supplied
    recognizer, tested with a deterministic callback
  - [x] virtual keyboards — in-process text and editing key delivery
    through the focused editor (tests/input_regression.c)
  - [x] candidate geometry across scale changes — XIM spot and
    Wayland cursor rectangles at 1.5× and 2× in the fractional scenario
- [x] Cover transient windows, window groups, embedded native children,
  foreign handles, activation tokens, work areas, safe margins, stacking,
  fullscreen on selected outputs, decorations, transparency, input regions,
  system move and resize, occlusion and display reconnects.
  - [x] transient windows (the D2 window API: set_transient_for)
  - [x] window groups — X11 WM_CLIENT_LEADER plus the WM_HINTS
    window_group
  - [x] work areas — fdk_monitor_work_area: X11 _NET_WORKAREA clamped
    to the monitor with the full-geometry fallback, Win32 rcWork,
    Wayland's honest full-output answer
  - [x] safe margins — fdk_monitor_safe_margins (zeros on today's
    desktops, the query exists for the platforms that report insets)
  - [x] stacking — fdk_window_lower / fdk_window_restack; X11
    configure requests, Win32 SetWindowPos, honest Wayland failures
  - [x] fullscreen on selected outputs — fdk_window_fullscreen_on
    (X11 position plus EWMH state, Wayland set_fullscreen(output),
    Win32)
  - [x] decorations (the CSD toggle and zxdg_decoration negotiation)
  - [x] transparency (fdk_window_set_opacity)
  - [x] input regions — fdk_window_set_input_region with the
    empty-region mode plus fdk_window_reset_input_region; X11 through
    libxcb-shape (a new xcb-family dependency the Makefile probes for
    and CI installs), Wayland through wl_region, the reset sends no
    region object
  - [x] system move and resize — fdk_window_system_move /
    fdk_window_system_resize with fdk_resize_edge; X11
    _NET_WM_MOVERESIZE, Wayland xdg_toplevel.move/resize, Win32
    WM_SYSCOMMAND
  - [x] activation without tokens — X11 _NET_ACTIVE_WINDOW, Win32
    SetForegroundWindow
  - [x] embedded native children (X11 reparenting verified by the
    helper reading the parent back; Win32 SetParent; Wayland fails
    honestly — no foreign-window protocol)
  - [x] foreign handles (fdk_window_wrap_native adopts and renders
    into a foreign window without taking ownership; the probe wraps a
    helper-owned window end to end)
  - [x] activation tokens (the Wayland xdg-activation protocol:
    fdk_window_activate commits a token and spends it in the done
    handler; the wm scenario asserts the whole handshake)
  - [x] occlusion (Wayland): FDK_EVENT_WINDOW_OCCLUSION inferred from
    frame callbacks that stay unanswered for 750 ms while a frame is
    pending, recovery when frames arrive again — E2E against the mock
    (it holds the first callback and releases it on a timer)
  - [x] occlusion (X11): the same event on unmap/map; the helper
    drives --unmap/--remap against the probe under Xvfb
  - [x] display reconnects (X11): the connection loss is reported as
    FDK_EVENT_DISPLAY_LOST, the backend retries and re-creates every
    window on the next server generation — FDK_EVENT_DISPLAY_REGAINED
    with an EXPOSE per window, tested by killing Xvfb under the probe
  - [ ] display reconnects (Wayland) — not implementable client-side:
    the compositor owns the session and its loss stays fatal (this is
    a platform limitation, not open work; it needs no code)

  E2E for the landed parts: the D2 X11 probe covers every new call
  under Xvfb (EWMH-gated ones assert the honest failure without a
  WM), and the Wayland wm scenario asserts the wire requests — region
  create/add, set_input_region with and without a region object,
  toplevel move/resize, set_fullscreen — plus the honest
  stacking/grouping failures (lower/restack/group have no Wayland
  equivalents; activation is the xdg-activation handshake above).
- [x] Provide lazy MIME negotiation, stream backpressure, transfer cancellation,
  clipboard ownership changes, primary selection, clipboard managers,
  file promises, drag previews, copy/move/link negotiation and drop feedback.
  - [x] lazy MIME negotiation — the offering side renders each mime
    on demand through the provider (X11 SelectionRequest, Wayland
    data_source.send), and the receiving side enumerates before it
    fetches: fdk_clipboard_formats lists the current owner's mimes
    (a cross-process TARGETS round-trip on X11, the data offer on
    Wayland), E2E on both backends
  - [x] stream backpressure — X11 serves large data in INCR chunks
    driven by the reader's property deletes; the Wayland writer uses
    non-blocking fds, stops on EAGAIN and resumes from the pump,
    and abandons dead readers on EPIPE; the 2,097,171-byte transfer
    is E2E on both backends
  - [x] transfer cancellation — fdk_clipboard_cancel() aborts an
    in-flight formats/get wait from another thread; the wait loops
    pump in bounded slices so the cancel is seen within one slice
    (not after the whole timeout). E2E: a thread's 8 s formats wait
    returns in under 1.5 s after the cancel in the clipfmt scenario
  - [x] clipboard ownership changes — FDK_EVENT_CLIPBOARD_LOST:
    X11 SelectionClear, Wayland the data source's cancelled event.
    E2E on both backends (a second process steals the clipboard;
    the holder reports the loss and then enumerates the new owner's
    formats through it). Fixed on the way: clear_selection zeroed
    the display-constant atoms, so any app that lost the clipboard
    could not use it again in the same process
  - [x] primary selection — set/get on both backends, now with
    cross-process E2E: on X11 two processes prove PRIMARY and the
    clipboard stay independent (a peer reads both from the holder,
    replaces only the primary, and the clipboard still serves the
    holder's text); on Wayland the real peer read path landed
    (zwp_primary_selection_offer_v1 + the device's data_offer/
    selection handlers and the pipe receive), E2E against the mock:
    the client's own text answers through the shortcut, the mock's
    takeovers serve two DIFFERENT texts, and each selection reads
    its own. Two real bugs fixed on the way: the zwp source event
    table was missing `send` (cancelled sat in its opcode slot and
    dispatched into the send handler, so takeovers never arrived),
    and X11 SelectionClear wiped the whole selection state when only
    the named selection was lost
  - [x] clipboard managers — the freedesktop SaveTargets handshake:
    fdk_clipboard_offer_manager(timeout) tells a running manager to
    save this process's targets before exit, and fdk_shutdown offers
    the clipboard automatically on X11 when it is owned. E2E with a
    two-process probe: a minimal manager (raw Xlib) owns
    CLIPBOARD_MANAGER, answers SaveTargets by reading the owner's
    text and taking the CLIPBOARD ownership — the explicit handshake
    and the automatic shutdown path both land, in the suite. Wayland
    has no client-side manager: the compositor owns the session's
    selections (zwp_data_control is not spoken) — documented in the
    header, an honest -1
  - [x] file promises — X11 XDS with independent Xlib peers, private temporary
    files, refusal, fallback and cancellation tests. Wayland reports unsupported.
  - [x] drag previews — fdk_drag_set_preview(image) gives the next
    drag an icon: the Wayland drag builds a surface with a one-shot
    shm buffer (the same shape as the toplevel icon) and passes it in
    wl_data_device.start_drag; the surface is destroyed when the drag
    ends. E2E: the mock receives start_drag with a non-null icon
    surface and cancels the drag; the client reports the cancelled
    end. X11 moves a preview window with the pointer. The XDND
    probe checks for that window during the drag. Three real bugs
    fixed on the way: the wl data-source
    request table was missing set_actions (marshaling it aborted every
    client that declared drag actions), wl_clipboard_set_formats
    re-added the data-device listener on every call (a second
    clipboard set crashed any Wayland app), and a cancelled drag never
    pushed FDK_EVENT_DRAG_END (apps waiting for it hung)
  - [x] copy/move/link negotiation — fdk_drag_set_actions(allowed,
    preferred) + fdk_drag_last_action(): the wl source declares its
    actions and receives the negotiated one (the action event,
    reported from dnd_finished, zeroed on cancel); the wl target
    declares copy|move|link with COPY preferred and the offer's
    action event feeds the drop; X11 carries the preferred action on
    every XdndPosition, the target echoes the source's action in
    XdndStatus (an action outside the declared set aborts — never a
    silently substituted one), and XdndFinished reports what the
    target performed. E2E both: the mock dnd scenario drops with a
    negotiated MOVE (the demo reports 'action: move'), and the X11
    dnd_probe negotiates move end to end under Xvfb
  - [x] drop feedback — the target answers the compositor during the
    drag: on wl the data offer's accept carries the accepted mime or
    NULL (the refused drop in the dnd scenario proves the NULL
    reaches the wire and nothing is delivered); on X11 the
    XdndStatus accept bit plus the echoed action tell the source the
    drop will land before the release. The rejected and cancelled
    drags are E2E in the mock's dnd scenario ('reject: no drop',
    'cancel: no drop'), and the wl drag offers still announce over
    the wire before any drop
- [x] Audit X11, Wayland, Win32 and macOS native access separately. Report
  unavailable compositor operations through capability queries and tested
  failure results. Track Wayland compositor and shell APIs in phase 9.
  - [x] audit X11 native access — the matrix asserted by the cap
    probe under Xvfb (every capability, the range check, the honest
    clipboard-manager refusal)
  - [x] audit Wayland native access — the capwl scenario runs the
    same probe against the mock compositor
  - [x] audit Win32 native access — the matrix implemented in
    platform_win32.c (OLE drag yes, actions/preview/PRIMARY/manager/
    occlusion/reconnect no) and green through the mingw cross-build
    gate; runtime verification needs a Windows runner (this sandbox
    has none — the honest limitation, not open code work)
  - [x] audit macOS native access — platform_darwin.c has no window or
    native access implementation. The skeleton rejects initialization and
    every capability in the host-side contract test. AppKit runtime work
    remains in Phase 9.
  - [x] report unavailable compositor operations through capability
    queries — fdk_backend_supports(cap): the documented per-backend
    matrix lives in fdk.h, each backend owns its truth, and the
    suite asserts both real matrices (make check 186 passed, 0
    failed)
  - [x] tested failure results for the unavailable operations — the
    probe checks an unsupported call fails with fdk_last_error
    naming the backend (the same answer supports() gives), and the
    D2/D3 suites already assert the per-operation honest failures
    (stacking/grouping on Wayland, wrap without a protocol, drag on
    a backend without one)

## Phase 3 Graphics, text and animation

Replaces the jobs of Cairo, GSK, Pango and GdkPixbuf, or QPainter.

**2D drawing**
- [x] Rectangles, rounded rectangles, circles, lines, gradients, shadows, images, clipping
- [x] Fill static SVG paths including quadratic and cubic curves and
  even-odd holes. See [art regression](tests/art_regression.c).
- [x] Expose general canvas paths, fill rules, stroke joins, caps and dashes
  - [x] general canvas paths (moveto/lineto/curveto/closepath on an
    explicit path object, filled and stroked)
  - [x] fill rules (nonzero and even-odd) on every fill
  - [x] stroke joins (miter, round, bevel)
  - [x] stroke caps (butt, round, square)
  - [x] dashes (offset, array)

  `fdk_path` objects with move/line/quadratic/cubic/close,
  `fdk_canvas_fill_path` (both rules) and `fdk_canvas_stroke_path` /
  `fdk_path_stroke` (joins, caps, miter limit, dash arrays and
  offsets): [path regression](tests/path_regression.c) and
  [path gallery](examples/path_gallery.c). The scanline fill
  integrates exact horizontal coverage over four vertical samples per
  row (integer-aligned geometry renders pixel-exact); the stroke
  decomposes into positively wound closed contours (segment quads,
  inner wedges, outer join wedges, caps, dots) whose nonzero union is
  the stroke region — robust for self-intersecting and reversing
  paths, multiple contours, open and closed subpaths and degenerate
  geometry (zero-length subpaths draw round-cap dots, closed ones
  draw nothing, like SVG 2). Verified under ASan+UBSan+LSan.
- [x] Mask grouped content with rounded clips and draw blurred shadows.
  See [rendering tests and limits](docs/rendering.md).
- [x] Add affine transforms, general layers, blend modes, arbitrary masks and standalone image blur
  - [x] affine transforms (translate, scale, rotate, arbitrary matrix)

  `fdk_matrix` algebra, the canvas transform with translate/scale/rotate/
  transform and a 64-level save/restore stack (transform, device clip,
  compositing state): every primitive honours it — paths and strokes
  (stroked in user units, then transformed), the shape helpers through
  the path engine, user-space gradients and shadows, transformed clip
  masks, inverse-mapped images and glyph outlines rasterized in device
  space. Identity output is unchanged pixel for pixel: [transform
  regression](tests/transform_regression.c) and [transform
  gallery](examples/transform_gallery.c). Verified under ASan+UBSan+LSan.
  - [x] general layers (push/pop with independent state + compositing)
  - [x] blend modes beyond source-over
  - [x] arbitrary masks (alpha and luminance)
  - [x] standalone image blur (separate from shadow rendering)

  `fdk_canvas_push_layer` / `pop_layer` / `pop_layer_ex` (16 nested
  layers, saved drawing state, compositing with an `fdk_composite`),
  `fdk_canvas_set_blend` / `set_opacity` (Porter-Duff, separable and
  non-separable W3C blend modes applied by every primitive),
  alpha and luminance image masks and path mask groups
  (`fdk_canvas_push_mask`), and `fdk_image_blur` / `fdk_canvas_blur`:
  [composite regression](tests/composite_regression.c) and [composite
  gallery](examples/composite_gallery.c). Verified under
  ASan+UBSan+LSan.
- [x] Retained scene graph with GPU drawing (GL drew a CPU canvas before)
  - [x] nodes and ownership (groups, rectangles, circles, paths, images;
    the scene owns and copies them; removal, cycles refused, 256 levels)
  - [x] transform, clip, opacity and layer nodes (a blend mode of a node's
    own composites its subtree as a unit, as a layer does)
  - [x] damage (old and new place of a changed node, grown for the
    anti-aliased fringe; partial frames skip nodes outside the place)
  - [x] GPU drawing: batched analytic shapes with exact pixel coverage,
    premultiplied-filtered image textures, paths rasterised in device
    pixels and cached, layers and blended nodes in offscreen buffers
    composited by a shader applying the canvas's W3C formulas
  - [x] CPU fallback (a clip under a rotated or skewed transform, a buffer
    or texture that cannot be made, a window without a context) and
    whole redraws whenever the path changes
  - [x] capability reporting (`fdk_scene_capabilities`), the last frame's
    path, readback of a window's picture after either path
  - [x] several windows sharing one scene; destruction in either order;
    the window's own title bar over GPU frames; resize
  - [x] the immediate-mode canvas unchanged (`make regressions`, every
    example)

  `fdk_scene_create` … `fdk_window_set_scene`: [scene
  regression](tests/scene_regression.c), [GL against the canvas with
  documented tolerances, the X server's own pixels, fallback, decorated
  window, lifecycles](tests/clients/scene_gpu_probe.c) on X11 and the
  canvas path through the mock Wayland compositor, [scene
  gallery](examples/scene_gallery.c), [benchmark](tests/clients/perf_scene.c)
  (400 nodes: 157 whole frames/s on the canvas and 77 through software GL;
  20 moving nodes: 436 and 177 partial frames/s — Mesa llvmpipe under
  Xvfb, a software renderer). Verified under ASan+UBSan+LSan. Native
  Wayland CPU scene rendering was checked on 2027-01-01 (labwc 0.8.3,
  wlroots 0.18.2, NVIDIA GeForce GTX 1050 Ti, driver 550.163.01) with
  `scene_gallery` at `--frames 30`. On 2027-01-02 at commit `7bec899`,
  the Wayland GL scene path passed `scene_gpu_probe --backend wayland`
  (0 failures; one expected SKIPPED for the window's own pixels, which
  cannot be read on Wayland; the GPU frame against the canvas differed
  by 54 of 48,000 pixels over 8 levels, none over 48, worst 32) and five
  300-frame `FDK_RENDER=gpu scene_gallery` runs exited 0. The benchmark
  on the same 143.996 Hz output reported `path=gpu`,
  `pacing=frame-callback`, the NVIDIA renderer, 51.7 fps (400 moving
  nodes) and 49.6 fps (20 moving; earlier 40.9 and 39.7) — not near the
  refresh, and the settle loop waits out a 16 ms event timeout per
  frame. The mock compositor has no EGL; see
  [retained scenes](docs/rendering.md#retained-scenes).
- [x] Render directly into a [dedicated GL window](examples/gl_surface.c)
  and read back cyan pixels on Xvfb and Weston with Mesa llvmpipe, and
  on native Wayland (labwc 0.8.3, wlroots 0.18.2, NVIDIA GeForce GTX
  1050 Ti, driver 550.163.01) on 2027-01-01.
- [x] Add an embeddable GL area alongside the dedicated GL window. Keep Vulkan optional
  - [x] embeddable GL area (`fdk_gl_area_create`: a widget whose content the
    application draws with OpenGL, rendered into an offscreen framebuffer on
    a per-window GL context — sharing objects with the presentation context
    when the window has one — and composited into the canvas at the widget's
    rectangle, so it works on CPU- and GL-presented windows; `--dump`,
    animation, idle frames, size changes, transparency, GL error reporting,
    input and the lifecycles are covered by
    [gl_area_probe](tests/clients/gl_area_probe.c) and
    [gl_area.c](examples/gl_area.c); verified under Xvfb with Mesa llvmpipe
    on both present paths, with the X server's pixels checked on the GL
    window, and under ASan+UBSan+LSan. Hardware GPU output was verified on
    X11 with an NVIDIA GeForce GTX 1050 Ti (driver 550.163.01, OpenGL
    4.6.0): the example's GL-presented window ran with `FDK_GPU=1` and
    rendered the rotating triangle, and the probe passed when its window
    was raised above the live desktop. On 2027-01-01 a native Wayland
    session (labwc 0.8.3, wlroots 0.18.2, same NVIDIA GPU and driver)
    passed the CPU-presented path (`gl_area_probe` 37 PASS, 0 FAIL;
    `gl_area` to 100 frames with a captured window) and rendered short
    GL-presented runs, but repeated GPU frames intermittently timed out
    after a few frames; the cause was resolved (GL presents are paced by
    FDK's frame callback with swap interval 0). On 2027-01-02 at commit
    `7bec899`, the same native session verified the GL-presented path:
    `FDK_RENDER=gpu gl_area_probe --backend wayland` reported 0 failures
    and one expected SKIPPED (the compositor's copy cannot be read on
    Wayland), and `gl_area --frames 300` exited 0 in five of five runs
    (6.89–6.99 s). The user confirmed pause/resume stops and resumes the
    triangle (`gl area: paused` / `resumed`; the example now dispatches
    widget events). Speed is unverified; the mock Wayland compositor
    offers no EGL; see [GL areas](docs/rendering.md#gl-areas).
    Vulkan is not involved: it stays optional and is not implemented.)
  - [x] Vulkan stays optional (an additional backend, never required) —
    nothing in FDK requires it: the GL backend is loaded at runtime and
    every window falls back to the CPU canvas without it, the public API
    names neither GL nor Vulkan, and the embeddable GL area above is the
    only place a second GPU backend would plug in. No Vulkan backend is
    built or planned for 1.0; the dependency rule admits only the Mesa
    and NVIDIA driver libraries, which a Vulkan backend would use the
    same way.
- [ ] Colour management, wide gamut, HDR
  - [x] colour-space conversion into the canvas's sRGB (`fdk_color_in`,
    `fdk_color_out`, `fdk_image_convert`: sRGB, linear sRGB, Display P3,
    Adobe RGB, Rec. 2020, Rec. 2100 PQ tone mapped with 203 cd/m² as white;
    out-of-gamut colours clip channel by channel) —
    [color_regression](tests/color_regression.c) against independently
    computed values, [color_spaces.c](examples/color_spaces.c); see
    [colour spaces](docs/rendering.md#colour-spaces)
  - [ ] wide-gamut output: the canvas in a space wider than sRGB and the
    output's space reported by the platform (needs a compositor colour
    management protocol and a wide-gamut display to verify)
    - [x] Wayland's colour management protocol on the client side: every
      window's surface described (sRGB, or the space the window was made
      in), the outputs' descriptions read (`fdk_window_output_color`),
      on the mock compositor's `color` scenario — the wire and the P3
      bytes of the committed buffer ([color_probe](tests/clients/color_probe.c))
    - [x] a canvas in a colour space (`fdk_canvas_create16_space`,
      `fdk_canvas_fill16`, `fdk_canvas_draw_image16_as`,
      `fdk_window_desc.color_space`): every sRGB source converted into
      the space, the sRGB view clipped ([color_regression](tests/color_regression.c),
      [wide_canvas.c](examples/wide_canvas.c))
    - [ ] a wide-gamut display shows it (hardware: docs/STATUS.md)
  - [ ] HDR output with highlights above diffuse white (needs an HDR
    display and protocol to verify)
    - [x] the protocol side: a Rec. 2100 PQ window is described with the
      PQ transfer function, the BT.2020 primaries and the luminances
      (0..10,000 cd/m², 203 cd/m² white) when the compositor offers
      `set_luminances`; a PQ canvas keeps codes above diffuse white
    - [ ] an HDR display shows highlights above diffuse white (hardware)
- [ ] High-performance canvas comparable to Qt Canvas Painter
  - [x] reproducible benchmark and optimisation of the measured
    bottlenecks — [perf_canvas](tests/clients/perf_canvas.c) measures
    fourteen workloads (small rectangles opaque, translucent and at half
    opacity, a blend mode, clipping, full-canvas fills, a 2,000-point path
    fill, a stroke, repeated boxes, a text run, a scaled image, a gradient,
    a shadow, a layer at half opacity); drawing inside a layer takes the
    direct path under its integer translation (247 → 20 ms for twenty
    layers of fifty rectangles), blend modes over an opaque backdrop skip
    the general formula (25 → 12 ms), scaled images compute their sampling
    footprints once per draw and row (151 → 75 ms); pixels unchanged, see
    [canvas performance](docs/rendering.md#canvas-performance)
  - [x] comparison with Qt Canvas Painter: PyQt5's QPainter on a QImage,
    test-only ([qt_canvas.py](tests/qt_canvas.py)). A fixed scene
    ([canvas_scene](tests/clients/canvas_scene.c)) has the same flat
    colours and extents in both (a half-transparent box over white, a
    stroke, a 2,000-point star, text within a pixel, a circular clip);
    the gradient differs by design (linear light against sRGB). The
    workloads timed on both (2027-01-02, after the gradient's AVX2 span
    kernel, the path fill's active edge table and the scaled image's
    hoisted weights, no pixel changed): FDK is ahead on small rectangles
    (46x), clipped fills (135x), the star fill (82x), strokes (2.3x),
    scaled images (1.9x) and text (2x), behind on layers (2.6x) and
    gradients (5.1x) — both compute every pixel in double precision from
    FDK's own formulas where Qt blends 8-bit integers (KNOWN.md gap 9).

**Text**
- [x] TrueType/CFF, system font discovery, bidi, Arabic shaping, basic Indic
- [x] Own full shaping engine (HarfBuzz is outside the dependency rule).
  `src/otlayout.c` reads GSUB (types 1–8) and GPOS (types 1–9) with
  GDEF, the lookup flags and the features by language system; the
  HarfBuzz bridge (`src/hbshape.c`, libharfbuzz dlopen'd) is retired —
  the API keeps `fdk_set_shaper` and `fdk_harfbuzz_available` (always
  false), every shaper value selects the built-in engine — and
  libharfbuzz shapes the reference in the tests only (`tests/hbref.h`).
  The shapers follow HarfBuzz 10.2 script by script:
  - [x] the Arabic and Syriac shaper: the Unicode joining (the joining
      types of `src/arabic_joining.inc`, the state machine with the
      alaph and dalath rish groups), the Syriac `fin2`, `fin3` and
      `med2`, the Mongolian variation selectors, each joining feature
      in its own stage before the ligatures, the presentation-form
      fallback of a font without the joining features
      (`src/arabic_fallback.inc`: the letter forms and the mandatory
      ligatures, as Unifont shapes), and the Syriac stretch (`stch`)
      spread over the word after it (FreeSans).
  - [x] the Indic shaper (`src/shaper_indic.c`) for Devanagari,
      Bengali, Gurmukhi, Gujarati, Odia, Tamil, Telugu, Kannada,
      Malayalam and Sinhala: the syllable grammar, the reordering of
      the pre-base matras and the reph, the dead-consonant features in
      their stages, the vowel constraints with their dotted circle,
      the marks zeroed by GDEF early.
  - [x] the Universal Shaping Engine (`src/shaper_use.c`, 84 scripts)
      with the Arabic joining of the scripts that have it, the Khmer
      and Myanmar syllable machines, Thai and Lao (the sara am
      decomposed, the PUA glyphs of a font without GSUB for the
      script), Hangul (the jamo composed to the syllables the font
      has, the tone marks kept with their syllable, the `ljmo`,
      `vjmo` and `tjmo` features of the jamo left apart) and Hebrew
      (the patach or qamats, sheva and meteg order, the presentation
      forms with dagesh composed when the font has no mark
      positioning, GPOS taken from a script system of its own only).
  - [x] the script of a run from its letters (`src/script_ranges.inc`,
      generated from Unicode's `Scripts.txt`) and the OpenType script
      tags chosen as HarfBuzz chooses them; the general categories
      and combining classes from `tests/ucd/UnicodeData.txt` (Unicode
      17.0.0, libharfbuzz's).
  - [x] the fallback placement of marks in fonts without mark
      positioning (`src/mark_fallback.c`), by the combining classes as
      HarfBuzz modifies them, in the reading direction of the run; the
      cursive attachment (`curs`) with the chain reversal that keeps
      its attachments a tree (Noto Nastaliq Urdu's line).
  The [sweep](tests/clients/otl_compare.c) over the installed fonts —
  2,466 fonts here, 86 script groups with several strings each — the
  2027-01-01 run found 2,427 agreeing with libharfbuzz and 39 differing
  (36 Noto Looped Thai UI faces on one Thai string, a glyph id: 0
  against HarfBuzz's 69; the two DejaVu Sans Bold Oblique faces on two
  Hebrew strings each, mark positions two units apart; Noto Nastaliq
  Urdu Bold on four positions of one string). Both causes were fixed
  and the full rerun on 2027-01-02 found all 2,466 agreeing on every
  string of every script each covers: the same glyph ids, clusters,
  advances and offsets, 0 differences (KNOWN.md gap 4). The
  regressions:
  [otlayout_regression](tests/otlayout_regression.c),
  [indic_regression](tests/indic_regression.c) on a generated font,
  [use_regression](tests/use_regression.c) on two generated fonts
  (`tests/gen_use_font.py`, `tests/gen_arabic_fallback_font.py`),
  [fallback_regression](tests/fallback_regression.c),
  [win1256_regression](tests/win1256_regression.c) on a font laid out
  like the Windows-1256 Arabic fonts (the hand-coded table HarfBuzz
  applies on Windows, compared with a build of libharfbuzz that has
  it). The sweep's 39 differing fonts are resolved (KNOWN.md gap 4).
- [x] The device tables of GPOS: the VariationIndex tables (the deltas
  of the item variation store of GDEF 1.3 at the font's coordinates)
  and the hinting tables (formats 1 to 3, keyed by the pixel size) in
  pair and single adjustments and in the anchors of mark attachment
  (formats 2 and 3), as libharfbuzz applies them. The region
  evaluation of the item variation stores was corrected on the way
  (an axis without a peak no longer drops a region at other
  coordinates). [vargpos_regression](tests/vargpos_regression.c)
  checks a generated two-axis font's hand-computed values and
  compares every glyph with libharfbuzz at three pixel sizes and six
  coordinates (kerning, placements, marks);
  [otl_compare](tests/clients/otl_compare.c) also shapes every
  variable font at its instances; no variable font was installed in
  the 2027-01-01 run or the 2027-01-02 rerun (0 fonts, 0 instances,
  0 agree), while an earlier run's installed two-axis Inconsolata
  agreed on all ten.
- [x] Font fallback across scripts, verified with CJK and emoji: an explicit
  list (`fdk_font_set_fallbacks`) and the system's fonts (probed once per
  file for the scripts they cover, the closest family first, colour emoji
  preferred); `A中B` measures as the sum of its parts, the ideograph
  draws ink and not the `.notdef` box, the emoji draws in colour and
  monochrome after U+FE0E ([regression](tests/fallback_regression.c),
  [example](examples/font_fallback.c),
  [guide](docs/rendering.md#font-fallback)). The first system question
  reads the font tables once (about 40 ms on 312 files here).
- [x] Draw bitmap emoji from Noto Color Emoji with CBLC index 1 and
  CBDT format 17. The [pixel test](tests/emoji_test.c) found 2,069 coloured pixels.
- [x] Draw styled spans on one baseline with background and decoration
  support. See [typography](examples/typography.c) and the art regression.
- [x] Extend colour emoji beyond CBLC index 1 and CBDT format 17. Add variable fonts and OpenType features
  (complete and tested: every sub-item above is ticked, and on
  2027-01-02 the native Wayland session passed `paragraph_regression`
  with Noto Sans CJK forced while the font sweep over the 2,466
  installed fonts found 0 differences against libharfbuzz)
  - [x] colour emoji beyond CBLC index 1 and CBDT format 17: the index
      subtable formats 1 to 5 (7 reads like 1) and the image formats 17,
      18 and 19, with the strike nearest the font's pixel size chosen
      (the larger on a tie); a generated fixture
      ([tests/gen_emoji_font.py](tests/gen_emoji_font.py), every
      format combination, two strikes) is checked pixel by pixel by
      [emoji_layouts_regression](tests/emoji_layouts_regression.c) in
      `make check`, under the sanitizers too, with corrupt index and
      data tables drawn without harm. The index formats 4 and 5 were
      read wrongly until the embedded bitmap work below corrected them
      to the specification (glyph id and 16-bit offset pairs; sparse
      glyph ids).
  - [x] embedded bitmaps (EBLC/EBDT, the grey strikes, and EBSC's scaled
      strikes), read as FreeType reads them: index subtables 1 to 5 and
      image formats 1, 2, 5, 6, 7, 8 and 9 (components) at 1, 2, 4 or 8
      bits per pixel; a font with outlines draws the strike whose pixel
      size is its own and takes the bitmap's advance, a bitmap-only font
      the nearest strike (scaled between strikes), a variable font away
      from its default coordinates its outlines; `fdk_font_set_embedded_bitmaps`
      turns them off. A generated fixture
      ([tests/gen_bitmap_font.py](tests/gen_bitmap_font.py)) is checked
      by [ebdt_regression](tests/ebdt_regression.c) (the selection, the
      advances, the composites, an empty bitmap, a cut record) and
      bitmap by bitmap against FreeType's rendering of the same font
      ([tests/ebdt_reference.py](tests/ebdt_reference.py), 36 bitmaps
      pixel by pixel). See [bitmap_font.c](examples/bitmap_font.c) and
      the [rendering guide](docs/rendering.md#font-fallback).
  - [x] variable fonts (named instances and axis interpolation):
    `fdk_font_variation_axes`, `fdk_font_set_variation`,
    `fdk_font_named_instances`, `fdk_font_set_named_instance`; `gvar`
    deltas on the outlines (simple and composite glyphs) and `HVAR` on
    the advances (the HVAR delta rounded to font units, as libharfbuzz
    applies it), the normalized coordinates mapped through the font's
    `avar` table and handed to libharfbuzz as the reference. The deltas
    of the points a tuple leaves unnamed are inferred from the named
    points of their contour (the rule of the `gvar` chapter, as
    libharfbuzz and FreeType apply it); the packed point lists are read
    in their run format, whatever their length. The
    [regression](tests/varfont_regression.c) sets Noto Serif SC Variable
    to weight 900 and matches the family's static Black face (ink within
    3 %, identical in that run) and libharfbuzz's advances at four
    coordinates when the font is installed (on this machine it skipped:
    Noto Serif SC was not installed);
    [otl_compare](tests/clients/otl_compare.c) shapes every variable
    font at its instances (each axis alone at its ends and middle, all
    the axes and each pair at their ends): an earlier run's two-axis
    Inconsolata agreed with libharfbuzz on all ten, which is how the
    region evaluation of the item variation stores was corrected (an
    axis without a peak had dropped its region at other coordinates),
    while no variable font was installed on this machine (the sweep
    reported 0 variable fonts and 0 instances);
    [varfix_regression](tests/varfix_regression.c) draws a generated
    font ([generator](tests/gen_varfont_fixture.py), plain struct and
    zlib-free) whose tuples name only some points and checks the
    inferred ones pixel by pixel (a midpoint on a moving edge, an apex
    between two named base points) at three weights and through the
    named instance. `MVAR` varies the font-wide metrics with the
    coordinates — the ascent, descent and line gap (`hasc`, `hdsc`,
    `hlgp`, applied to the hhea values as libharfbuzz and FreeType do),
    the x and cap heights, the underline and the strikeout line — in
    `fdk_font_get_metrics` and the line metrics;
    [mvar_regression](tests/mvar_regression.c) checks the fixture's
    values at the default, half way and the peak against
    hand-computed numbers and every one against libharfbuzz at the same
    coordinates, with corrupt tables leaving the static values (which
    also found and fixed the x and cap heights never being reported).
    CFF2 outlines (the `CFF2` table) vary through the `blend` operator:
    the operands' deltas per region of the variation store's data
    subtable, scaled at the coordinates — the subtable the font DICT's
    private DICT names with `vsindex`, or the one the charstring names
    before its first blend; the 32-bit INDEX counts and the private
    DICT's offset from the table's start are read as HarfBuzz, FreeType
    and fontTools read them. [cff2_regression](tests/cff2_regression.c)
    draws a generated font ([generator](tests/gen_cff2_fixture.py)) — a
    rectangle with a moving edge, a triangle whose apex moves in both
    directions and the same triangle on one region — pixel by pixel
    against the design's values (fontTools' instancer agrees) and
    against libharfbuzz's extents, through the named instance, a static
    copy and a blend with a wrong count. The version 2 `avar` table
    adds a store's delta to each mapped coordinate (the data subtable
    an index map names), as HarfBuzz applies it:
    [avar2_regression](tests/avar2_regression.c) checks the ink against
    the plain fixture at the equivalent weight, hand-computed edges and
    libharfbuzz's extents, with damaged tables falling back to the
    version 1 maps. TrueType glyphs are placed by their `hmtx` left side
    bearing when it differs from the glyph's box, as every renderer
    places them (found by the libharfbuzz comparison; a check in
    `varfix_regression`). The vertical metrics are read with their
    variations: `vmtx` (the long metrics and the ones past them),
    `VORG` and the `VVAR` deltas of the advance heights, the top side
    bearings and the vertical origins, with libharfbuzz's fallbacks
    (no `VORG`, no long metrics, no `vmtx`); the index map of format 1
    (a 32-bit count), which the large fonts use, was read two bytes off
    and is now read as the specification and libharfbuzz read it.
    [vvar_regression](tests/vvar_regression.c) compares every glyph's
    vertical advance and origin with libharfbuzz's at six coordinates
    and two sizes on a generated fixture
    ([tests/gen_vvar_font.py](tests/gen_vvar_font.py)).
  - [x] OpenType features (kern, liga, ssXX, locl...)
    - [x] the layout tables and a feature API: `fdk_font_set_feature`,
      `fdk_font_features`, `fdk_set_shaper`; the built-in engine applies
      GSUB single, alternate, ligature, context and chaining-context
      lookups (formats 1–3) and GPOS single and pair adjustments, the
      default features and user features by tag (`liga`, `kern`, `salt`,
      `ssXX`…), with every offset checked and glyph ids bounded —
      [otlayout_regression](tests/otlayout_regression.c): identical
      glyphs and clusters to libharfbuzz on DejaVu Sans/Serif and
      Liberation Sans/Serif, advances within 1/64 px; see
      [text shaping](docs/rendering.md#text-shaping-and-opentype-features)
    - [x] mark attachment (GPOS 4, 5, 6) and language systems (`locl`
      by BCP 47 language, `fdk_font_set_language`): marks attach to
      their base's anchor, a base and a mark compose into one glyph when
      the font has the character, a mark joins its base's cluster, a
      single-glyph run gets the font's substitutions and adjustments.
      `GDEF` is read (glyph classes, mark attachment classes, mark
      filtering sets) and drives the lookup flags: lookups restricted
      to a mark attachment type or a mark filtering set apply to those
      marks, and IgnoreBaseGlyphs, IgnoreLigatures and IgnoreMarks
      leave a class out of every sequence. A mark attaches to the
      nearest glyph before it that is not a mark, to the ligature
      component it followed, or (mark to mark) to a mark of the same
      base or component, as in HarfBuzz.
      [otlayout_regression](tests/otlayout_regression.c) against
      libharfbuzz: the offsets of an attached accent in DejaVu Sans and
      Liberation Sans within 1/64 px, composition (`á`, `Å`, `ǻ`),
      DejaVu Sans's Macedonian and Serbian б under `mk` and `sr`, and a
      corpus of stacked marks, marks between ligature components,
      Greek, Cyrillic, Vietnamese and Arabic strings with identical
      glyphs and positions within 1/64 px. The
      [sweep](tests/clients/otl_compare.c) over the installed fonts:
      the 2027-01-02 rerun found all 2,466 agree on the whole corpus
      (0 glyph, cluster or position differences); the earlier 39
      differing fonts (Noto Looped Thai UI, DejaVu Sans Bold Oblique,
      Noto Nastaliq Urdu Bold) are fixed (KNOWN.md gap 4).
- [x] Extend single-line styled spans to rich paragraphs with attributes, line breaking by Unicode rules, justification, tabs, vertical text
  - [x] rich paragraphs with per-run attributes — `fdk_paragraph` lays
    UTF-8 text out at a wrap width (lazily, after any setting changes):
    the text is itemized by font, style, script and bidi level, every
    item shaped with the font's fallbacks, and the lines broken at the
    UAX #14 opportunities (never inside a shaping cluster; a stretch
    without an opportunity that is wider than the line is cut where it
    stops fitting). A style (`fdk_paragraph_add_style`) covers a byte
    range with a font, a foreground and background colour, an underline,
    a strikeout and a baseline rise; the latest style covering a byte
    wins. `fdk_canvas_draw_paragraph` draws a laid-out paragraph.
  - [x] Unicode line breaking (UAX #14, Unicode 16.0 rules): line break
    opportunities at every byte of a UTF-8 string
    (`fdk_utf8_line_break_boundary`, `fdk_utf8_next_line_break`,
    `fdk_utf8_prev_line_break`; `FDK_LINE_BREAK_CHINESE` for CJKV
    text) — the character database's `LineBreakTest.txt` passes with
    all 16,666 strings and every boundary as expected
    (`tests/clients/textseg_conformance.c`); the grapheme cluster and
    word boundary predicates (`fdk_utf8_grapheme_boundary`,
    `fdk_utf8_word_boundary` and their steps) and the script runs
    (`fdk_utf8_script`, `fdk_utf8_next_script_run`) pass their
    conformance files as well (1,093 and 1,826 strings); a selection
    and the API contract are in [textseg_regression](tests/textseg_regression.c)
    and the [guide](docs/rendering.md#text-segmentation). The paragraph
    layout breaks lines at these opportunities
    (`fdk_paragraph_set_line_break_flags` passes the flags on).
  - [x] justification and alignment — `FDK_TEXT_ALIGN_JUSTIFY` gives the
    slack of every line but the last to its untrimmed spaces (the last
    line keeps its natural spaces); start, center and end place a line
    in the wrap width, start being the right edge in a right-to-left
    paragraph (the base direction comes from the text or
    `fdk_paragraph_set_direction`). A first-line indent
    (`fdk_paragraph_set_indent`) and a line height of the paragraph's own
    (`fdk_paragraph_set_line_height`) complete the line box.
  - [x] tabs (alignment stops) — `fdk_paragraph_add_tab_stop` places left,
    right and center stops; a tab advances to the next one (a grid of 8
    spaces without stops), a right or center stop ends or centers the text
    after the tab on it, and a stop whose text would start before the pen
    is passed over for the next one.
  - [x] vertical text — `fdk_paragraph_set_vertical` turns the lines into
    columns from the right; ideographs, kana and the CJK punctuation stand
    upright in the column in their vertical forms (the font's `vert` and
    `vrt2` substitutions), the rest turns 90 degrees clockwise with its
    line box centered. Carets, hit tests and selection boxes follow the
    columns. The column width is the line height.

  The layout answers where everything is: `fdk_paragraph_line` (a line's
  bytes and box), `fdk_paragraph_hit_test` (the byte a point is nearest
  to, with the side it sticks to), `fdk_paragraph_caret_rect`,
  `fdk_paragraph_selection_rects` (one box per visual run piece on each
  line) and `fdk_paragraph_move_caret` (visual left/right through both
  directions of a line — moving right completes the glyph on the left,
  moving left enters the glyph on the right — up and down by the x,
  line ends, graphemes and words). `fdk_paragraph_set_max_lines` ends a
  longer paragraph in an ellipsis at its last break opportunity
  (`fdk_paragraph_ellipsized` tells). Verified by
  [paragraph_regression](tests/paragraph_regression.c) (lines and widths
  against `fdk_text_width_266`, alignment, justification, bidi caret
  order and affinity, hit tests, selection boxes, movement, tabs,
  elision, line breaks, attributes and decorations on a canvas, the font
  metrics and vertical writing with a CJK font when one is installed;
  under ASan, UBSan and LSan, with both shapers) and shown by
  [paragraph.c](examples/paragraph.c) (click, drag and arrows on a
  styled paragraph); on 2027-01-02 the user confirmed the vertical
  Japanese/Chinese column including 中文 is visible in it on native
  Wayland. The [guide](docs/rendering.md#rich-paragraphs) has the model.
  Open: the Indic reference comparisons of the built-in shaper (the
  Arabic ones are in otlayout_regression and the sweep).

**Images**
- [x] PNG load and save; BMP, TGA, PPM
- [x] JPEG, GIF with animation, WebP, TIFF, ICO
  - [x] JPEG decode — in-tree ISO/IEC 10918-1 decoder (src/jpeg.c): baseline,
    extended sequential and progressive Huffman coding, grayscale and
    4:4:4/4:2:2/4:2:0 sampling, restart markers, YCbCr/RGB/CMYK/YCCK, with
    libjpeg's triangle chroma upsampling; pixel-exact flat-block
    regression plus libjpeg-encoded files in
    [jpeg regression](tests/jpeg_regression.c)
  - [x] animated GIF (frame timing + disposal) — in-tree GIF87a/89a decoder
    (src/gif.c) into an `fdk_anim_image` of frames with durations and
    disposal methods composited onto a canvas (src/anim_image.c); the
    image widget plays it on a timer with loop counts and reduced motion;
    pixel-exact [gif regression](tests/gif_regression.c)
  - [x] WebP — lossless (VP8L: transforms, palettes, LZ77, colour cache,
    multiple Huffman groups; src/webp.c), lossy (VP8 key frames: boolean
    decoder, segmentation, loop filter, 4x4/16x16 prediction; src/vp8.c),
    the alpha chunk and animations (blending, disposal and key frames as
    libwebp composes them, played by the image widget) decode
    bit-exactly against libwebp in
    [webp regression](tests/webp_regression.c)
  - [x] TIFF — in-tree decoder (src/tiff.c) for the baseline strip layout and
    the common extensions: either byte order, strips and tiles,
    uncompressed/PackBits/LZW/deflate/JPEG, 1–16 bits, grey/palette/RGB/
    CMYK/YCbCr, alpha; pixels verified against libtiff in
    [tiff regression](tests/tiff_regression.c)
  - [x] ICO — icons and cursors (src/image.c): the largest image, BMP
    entries of every bit depth with their AND mask as alpha (and
    bitfield masks, now honoured in BMP files too) or PNG entries;
    pixels verified against Pillow in [ico regression](tests/ico_regression.c)
- [x] Recolour static SVG shapes and paths with `currentColor` in the art regression.
- [x] Extend the static SVG subset to full paths, transforms, animation and events
  - [x] extended SVG paths (arcs, full command set) — every SVG 1.1 command
    including S, T and elliptical arcs (src/svg_path.inc), checked in the
    [art regression](tests/art_regression.c)
  - [x] SVG transforms — the transform attribute on every shape (matrix,
    translate, scale, rotate about a point, skewX, skewY; src/svg.c),
    checked in the art regression
  - [x] SVG animation (SMIL subset) — animate, animateTransform and set
    inside a shape (begin, dur, repeatCount, freeze, linear or discrete,
    from/to or values; numbers, colours, opacity and transforms;
    src/svg.c), drawn at a time or played as frames by the image widget;
    checked in [svg_anim_regression](tests/svg_anim_regression.c)
  - [x] SVG events (click targets) — fdk_svg_hit_test (the topmost shape
    under a point: filled areas by the fill rule, strokes, under the
    transform and at a time), fdk_svg_shape_count and fdk_svg_shape_id
    (src/svg.c), checked in the svg animation regression and driven by a
    click in [svg_click](examples/svg_click.c)
- [x] Add icon theme lookup and extend currentColor symbolic recolouring
  - [x] icon theme lookup (index.theme, inherits, fallbacks) —
    fdk_icon_theme_lookup / fdk_icon_theme_load (src/icon_theme.c): the
    directories by distance (Fixed, Scalable, Threshold), the Inherits
    chain, hicolor, the unthemed directories, with the filesystem's
    answers remembered between lookups and checked by modification time
    (no repeated traversal; an icon installed or removed is seen at
    once); checked in the icon theme regression, shown by
    examples/icon_browser.c
  - [x] symbolic recolouring beyond currentColor —
    fdk_canvas_draw_svg_symbolic and fdk_icon_theme_load_symbolic
    (src/svg.c, src/icon_theme.c): every shape in the foreground colour,
    the error/warning/success classes, the `name-symbolic` fallback;
    checked in the art and icon theme regressions
- [x] Asynchronous loading, embedded resources
  - [x] asynchronous image loading (background decode, progressive) —
    fdk_image_load_async (src/image_async.c): a decode thread per
    request, progress reported by the PNG, JPEG, TIFF, TGA and PPM
    decoders, delivery and progress on the main thread, cancellation;
    a request belongs to the FDK session that started it, so nothing is
    delivered into a later session after fdk_shutdown and nothing leaks
    when a delivery is discarded; a cancelled decode stops at its next
    progress point; checked in
    [image_async_regression](tests/image_async_regression.c) and the
    async lifecycle probe (tests/clients/async_lifecycle_probe.c)
  - [x] embedded resources (compiled-in images and fonts) — tools/fdkres
    writes a resource table from files (any name, escaped; output
    replaced only when complete); fdk_resource_find,
    fdk_image_load_mem, fdk_anim_image_load_mem and fdk_font_load_mem
    decode it (src/resource.c, src/image.c, src/font.c); checked in
    [resource_regression](tests/resource_regression.c) and
    [embedded](examples/embedded.c)

**Animation**
- [x] Sample timing curves and cancel or replace pending reduced-motion
  animations in [animation regression](tests/animation_regression.c).
- [x] Extend timer-driven curves and transitions with a frame clock, springs, property animation and state machines
  - [x] frame clock (vsync-aligned, per-window) — `fdk_window_add_frame_callback`
      (`src/frameclock.c`): one callback per frame before the draw; under
      Wayland the next frame waits for the compositor's frame callback of
      the frame before and runs right after it, an occluded window runs
      no frames, a compositor that does not answer gets the refresh rate;
      under X11 and Windows the refresh interval from the last frame's
      start (no bursts). The presentation time (Wayland's frame callback
      timestamp) and the estimated refresh interval (the shortest
      presentation interval seen) are in `fdk_frame_times`; the clock
      stops without callbacks and wakes a waiting loop with a tick event
  - [x] springs (physical, interruptible) — `fdk_spring` (`src/animation.c`):
      the damped oscillator in closed form (a step of any length equals
      many small ones; underdamped, critically damped and overdamped),
      physical or response/damping parameters, a new target keeps the
      value and the velocity in flight
  - [x] property animation (tween any property) — `fdk_tween` (`src/tween.c`):
    destinations for the INT, DOUBLE and BOOL properties of any
    `fdk_object` (`fdk_tween_to`), run on a window's frame clock or the
    core timers through a player and a tween track (`fdk_tween_run`);
    every step is an `fdk_object_set_property` write, so validators,
    notify handlers and bindings take part, an INT property receives the
    nearest integer and the last write is the exact destination. Running
    again continues from the values in flight; reduced motion writes the
    destinations at once. Covered in
    [animation_regression](tests/animation_regression.c) (plain and
    ASan+UBSan+LSan) and shown by [tween.c](examples/tween.c)
  - [x] state machines — the `fdk_state_machine` of the application layer
    assigns properties on entering a state (`fdk_state_machine_assign`)
    and animates the numeric values that change on a transition
    (`fdk_state_machine_set_animation`, `fdk_state_machine_animate` for
    the transitions of one event or state); other values, reduced motion
    and unanimated transitions write at once. Covered in
    animation_regression (a retarget from the value in flight, a rule per
    transition, `return`, reduced motion) and shown by tween.c
- [x] Respect reduced motion in the animation API

### Rendering and document primitives

- [x] Add regions, path measurement, intersections and boolean operations,
  text outlines, cosmetic strokes, patterns, projective transforms,
  offscreen targets, recording and replay, raster operations and hit tests.
  — `src/pathops.c`, `src/pathbool.c`, `src/record.c`: `fdk_region` (the
  algebra of rectangle unions), `fdk_path_length`, `fdk_path_point_at`,
  `fdk_path_bounds_exact`, `fdk_path_hit_test`,
  `fdk_path_stroke_hit_test`, `fdk_path_intersect`, `fdk_path_boolean`
  (union, intersection, difference and xor of filled paths, polygons
  exact and curves within the flattening tolerance, the areas checked
  against the closed forms), `fdk_canvas_stroke_path_cosmetic`,
  `fdk_canvas_blit` with the raster operations, `fdk_pattern` fills
  (colour, gradients of any number of stops, images; nothing, repeat,
  reflect or pad beyond), `fdk_font_glyph_path` and
  `fdk_canvas_text_path`, `fdk_matrix3` with
  `fdk_canvas_draw_image_projective` and
  `fdk_path_transform_projective`, and `fdk_canvas_attach_record` /
  `fdk_canvas_replay`. Offscreen targets are the offscreen canvas
  (`fdk_canvas_create`, its pixels through `fdk_canvas_pixels`), which
  every operation above draws to. Checked by
  [pathops_regression](tests/pathops_regression.c) (pixels, areas and
  a pixel-for-pixel replay) and shown by
  [path_ops.c](examples/path_ops.c); see
  [path operations](docs/rendering.md#path-operations-regions-and-patterns).
- [ ] Provide retained render nodes, scene invalidation, batching, texture
  atlases, render-thread synchronization, shader resources, offscreen effects,
  shared contexts, texture import/export, DMA-BUF, fences, device loss and
  readback. Test CPU fallback and mixed native and rendered content.
  (what is done is ticked below; the rest stays open and is named)
  - [x] retained render nodes and scene invalidation — the scene graph
    (`fdk_scene`, `fdk_node`: groups, rectangles, circles, paths, images,
    transforms, opacity, blend modes, clips, layers), damage per change,
    partial frames, an unchanged scene sending nothing
    ([scene_regression](tests/scene_regression.c), `scene_gallery`)
  - [x] batching — rectangles and circles are drawn as batches of quads
    through one signed-distance shader; `fdk_scene_get_stats` counts the
    batches and quads, the textures and uploads, the offscreen passes
    (src/scene_gl.c; `scene_gpu_probe` under Mesa llvmpipe)
  - [x] shader resources — the three programs are linked once per context
    and made again after a lost one
  - [x] offscreen effects — a layer or a node with a blend mode of its own
    is drawn into an offscreen buffer and composited by a shader with every
    blend mode of `fdk_blend_mode` (a blur or a shadow on a node is open)
  - [x] shared contexts — a window's GL areas share one context, and its
    objects with the presentation context when the window has one
  - [x] readback — `fdk_scene_readback` after either kind of frame; a GL
    area's pixels reach the canvas through one readback a render
  - [x] fences — `fdk_window_gl_sync`, `fdk_gl_area_sync`: a fence after
    the last command and a bounded wait (a driver without sync objects
    finishes the commands)
  - [x] device loss — a context that cannot be made current is dropped
    with everything made on it, `FDK_EVENT_GL_CONTEXT_LOST` is reported,
    the canvas draws, the context is made again before the next frame and
    `FDK_EVENT_GL_CONTEXT_REGAINED` reported (`FDK_GL_SIMULATE_LOSS=n`
    for tests; both probes)
  - [x] CPU fallback and mixed content — a frame the GL path cannot draw
    goes to the canvas and the next GL frame is whole again; the window's
    own chrome (the canvas) is drawn over every GL frame
    (`scene_gpu_probe`)
  - [x] texture atlases — small path rasters (up to 254 x 254) in pages
    of one texture, a changed raster drawn into its slot with one
    sub-image upload, the quads of a page drawn in one call
    (`fdk_scene_stats.atlas_uploads` and `texture_batches`;
    `scene_gpu_probe` with and without the atlas, identical frames;
    `FDK_SCENE_ATLAS=0` turns it off)
  - [ ] render-thread synchronization — the GL scene draws on the UI
    thread; a render thread with fences handing frames to it is open
  - [x] texture import/export — `fdk_gl_area_texture_from_image` (a
    picture as a premultiplied texture the application owns) and
    `fdk_gl_area_image_from_texture` (a texture's pixels as a picture);
    `gl_area_probe` checks the round trip under llvmpipe
  - [ ] DMA-BUF — a Wayland buffer shared with the compositor; the mock
    compositor has no linux-dmabuf, so this needs the hardware machine
- [x] Cover colour profiles, linear compositing, transfer functions, alpha
  conventions, high bit depths, orientation, metadata, incremental decoding,
  animation disposal, vector export and image allocation limits.
  (complete and tested: every sub-item below is ticked; linear
  compositing is the canvas's blending space, and the animation disposal
  methods are covered by gif_regression and webp_regression)
  - [x] orientation — the EXIF orientation (JPEG's APP1, PNG's `eXIf`,
    WebP's `EXIF`, TIFF's own tag) turns a loaded image upright, as
    image viewers show it (src/exif.c);
    [exif_regression](tests/exif_regression.c) checks a generated set in
    all eight orientations against the corners the EXIF descriptions
    name, and the self test compares the PNG, TIFF and JPEG files with
    Pillow (24 of 24 identical) when it is installed
  - [x] image allocation limits — the pixel limits of the decoders
    (JPEG 2^30 samples, TIFF and WebP 2^26 pixels, the animations' frame
    and pixel limits), buffers sized from the headers before they are
    allocated and the 1 GiB limit on an input; the fuzzers and the OOM
    regressions exercise the paths. Linear compositing is the canvas's
    blending space
  - [x] colour profiles (ICC) and the metadata beyond the orientation —
    an embedded profile converts the pixels to sRGB at load, or is kept
    with `FDK_IMAGE_KEEP_PROFILE`: a matrix/TRC RGB profile (PNG, JPEG,
    WebP, TIFF), a grey one, and a lookup-table profile of the lut8,
    lut16 or lutAtoB kind, RGB or CMYK (a CMYK one on the inks of a CMYK
    TIFF), the table interpolated as littlecms interpolates it;
    `fdk_image_info_load` reads the profile (header, description,
    primaries) and the text of the four containers (src/icc.c,
    src/image_meta.c); [icc_regression](tests/icc_regression.c)
    compares every pixel of thirteen hand-written profiles with an
    independent evaluation (240 pixels, 234 identical) and with
    littlecms when it is installed (280 pixels, 248 identical, the rest
    within two levels). 8-bit, one rendering intent (KNOWN.md gap 5)
  - [x] vector export — a record as an SVG 1.1 document
    (`fdk_record_export_svg`: shapes, paths with stroke styles,
    gradients, images as PNG data, text, transforms, clips, masks,
    layers with their compositing; src/svg_export.c);
    [export_regression](tests/export_regression.c) checks the document
    of a scene with every command, and cairosvg renders a second scene
    within anti-aliasing of FDK's own pixels when it is installed
  - [x] incremental decoding — `fdk_image_stream`: the bytes of an image
    pushed as they arrive; a PNG's rows decode as its data comes (a
    preview), every format's complete picture at its end (src/image.c);
    [stream_regression](tests/stream_regression.c) checks a PNG in
    pieces row by row and every format byte by byte
  - [x] high bit depths — 16-bit pictures (`fdk_image16`): a PNG with
    16-bit samples decodes at full depth, other pictures scale to 16
    bits, the canvas resamples and blends them at 16 bits before one
    quantization (`fdk_canvas_draw_image16`), and they save as 16-bit
    PNG; [depth_regression](tests/depth_regression.c) compares every
    sample with an independent evaluation and with Pillow
  - [x] the canvas's own storage and compositing at 16 bits (HDR
    pictures kept at depth through layers and effects) — a 16-bit
    canvas (`fdk_canvas_create16`, src/canvas16.c;
    [canvas16_regression](tests/canvas16_regression.c), the `canvas16`
    example): a composition keeps its depth through layers, masks,
    operators, gradients, shadows and the blur, and a 16-bit picture
    composites onto the samples unquantized; a 16-bit TIFF decodes at
    full depth through `fdk_image_load16` for every layout the decoder
    reads ([depth_regression](tests/depth_regression.c) with nine
    hand-written TIFFs, Pillow's decode where it reads them). A
    window's canvas stays 8-bit (KNOWN.md gap 6)
- [x] Expose grapheme and word boundaries, script runs, glyph clusters,
  font variation axes, language features, bidi caret affinity, selection
  rectangles, hit testing, hyphenation, elision and precise font metrics.
  Compare with [Pango](https://docs.gtk.org/Pango/) and Qt text layout.
  (complete and tested: every sub-item below is ticked; on 2027-01-02
  the native Wayland session passed `paragraph_regression` with Noto
  Sans CJK forced, 0 failures and 0 skips)
  - [x] grapheme and word boundaries, script runs — the segmentation API
    above (conformance files passed).
  - [x] glyph clusters — every shaper's clusters are kept (a mark joins
    its base's cluster; the paragraph breaks no line inside one, puts one
    caret at a cluster's edges and reports its bytes).
  - [x] font variation axes — `fdk_font_variation_axes`,
    `fdk_font_set_variation`, named instances (varfont_regression).
  - [x] language features — `fdk_font_set_language` (the `locl` forms of
    a language) and `fdk_font_set_feature` (otlayout_regression).
  - [x] bidi caret affinity, selection rectangles, hit testing — the
    paragraph API (`fdk_paragraph_hit_test` answers the side a caret
    sticks to where runs of both directions meet; the movement rules are
    in the [guide](docs/rendering.md#rich-paragraphs)).
  - [x] elision — `fdk_paragraph_set_max_lines` and the ellipsis.
  - [x] precise font metrics — `fdk_font_get_metrics` (hhea ascent,
    descent and line gap, OS/2 x and cap heights, the underline and
    strikeout lines) in 26.6 px; the decorations are placed by them.
  - [x] hyphenation — `fdk_hyphenator_load` reads hyphenation patterns in
    TeX's format (the `\patterns{...}` block of a pattern file, the
    `\hyphenation{...}` exceptions, `\lefthyphenmin` and
    `\righthyphenmin`) or in the dictionary format of hunspell and
    libhyphen (both UTF-8), and `fdk_hyphenator_points` applies Liang's
    algorithm: a word wrapped in dots, the values of every pattern that
    matches a part of it, a hyphen where the value is odd, as far from
    both ends as the minima ask (case-insensitive, the letters of any
    script, combining marks kept with their letter, words with a digit
    left alone). `fdk_paragraph_set_hyphenator` makes a paragraph cut a
    word that does not fit its line at the last of its points that fits
    and draw a hyphen there. [hyphen_regression](tests/hyphen_regression.c)
    checks generated pattern sets value by value (the end dots, the
    maximum of two patterns at one gap, the minima, the exceptions, the
    formats, the errors) and the paragraph's lines and ink; the self
    test compares the English patterns with pyphen word for word on a
    word list when pyphen is installed (7072 words of this repository
    agree), and [hyphen.c](examples/hyphen.c) shows a column with and
    without. No patterns ship with the toolkit (an application loads
    its language's); the nonstandard hyphenation entries of a few
    dictionaries (`/` alternatives) are skipped.
  - [x] the comparison with Pango (through ctypes) and Qt's QTextLayout
    (PyQt5), test-only ([reference_layout.py](tests/reference_layout.py)
    against [layout_dump](tests/clients/layout_dump.c)): the same lines
    at the same widths — Pango on 10 paragraphs (42 lines), Qt on 17
    (86 lines), words longer than the line included (Qt cuts a word to
    fill its line as FDK does; Pango's word-char mode cuts elsewhere),
    and Chinese in Noto Serif SC on both (15 lines of 3 paragraphs).
    The comparison found and fixed a ligature's glyph counted twice
    when a long word was cut.
- [x] Support animation groups, timelines, keyframes, interruption, reversal,
  coordinated layout changes, vector animation and frame presentation feedback.
  - [x] timelines and keyframes — `fdk_track_timeline` (keys with the values
      at their time and the curve into the next key; a step at equal times;
      the ends hold), sampled by `fdk_track_sample`
  - [x] interruption and reversal — `fdk_player_retarget` continues from the
      values in flight towards new ones; `fdk_player_reverse` plays the
      track backwards from the position in flight (again: forward)
  - [x] groups — `fdk_group_new`/`_add`/`_play`/`_cancel`: parallel or
      sequential players on one clock
  - [x] vector animation — tracks hold n values (a path's points, a colour's
      channels) on one clock (`fdk_track_tween`, vector keyframes)
  - [x] frame presentation feedback — the frame clock's
      `presentation_time_us` (Wayland's frame callback timestamp on the
      monotonic clock; 0 where the platform cannot tell), the estimated
      `refresh_interval_us`, `fdk_window_frame_times`; the existing
      `fdk_window_frame_pending` and occlusion events stay
  - [x] coordinated layout changes — `fdk_window_set_layout_animation`
    (src/widget.c): a relayout that moves or resizes widgets draws every
    changed widget between its old and its new rectangle on the window's
    frame clock, so a panel narrowing and the content beside it widening
    move together; the widgets take input at their final rectangles, a
    relayout meanwhile continues from the rectangles drawn now, a live
    resize is not animated and reduced motion lays out at once. The
    [layout_anim_probe](tests/clients/layout_anim_probe.c) checks the
    pixels at the start, half the way and the end (in the self-test,
    plain and ASan+UBSan+LSan)
  - [x] players on either clock — `fdk_player_new` takes a window (its frame
      clock) or none (the core timers); `tests/animation_regression.c`
      covers springs, tracks, players, groups and the frame clock;
      `examples/animation.c` shows them under Xvfb, the mock Wayland
      compositor and weston (where the presentation timestamps and a
      16 ms refresh interval are reported)

## Phase 4 Widgets

| Family | Capability | FDK |
| --- | --- | --- |
| Display | Label, image, separator, progress, status bar | ✅ |
| | Spinner | ✅ frame-clock animation, [example](examples/display_widgets.c), [animation check](tests/clients/display_widgets_test.c) |
| | Rich text label with links | ✅ markup subset (b, i, u, s, big, small, span, a), pointer and keyboard |
| | Picture with content fit | ✅ fill, contain, cover, scale-down, centre ([test](tests/clients/display_widgets_test.c)) |
| | Level bar, LCD-style number | ✅ continuous or blocks, inverted, vertical; seven-segment cells with decimals and a minus |
| | Info bar / banner | ✅ five kinds, buttons with responses, close box, revealed; a banner is an info bar over the content (overlay) |
| Buttons | Button, checkbox, radio, switch, link | ✅ |
| | Toggle, menu button, split button, button box | ✅ [test](tests/clients/buttons_test.c), [example](examples/button_family.c) |
| | Colour, font, file picker buttons | ✅ the modal dialogs; on_change after a choice |
| Input | Entry with password and placeholder, spin, slider, combo | ✅ |
| | Search field, completion, validators, input masks | ✅ [test](tests/clients/entry_features_test.c), [example](examples/input_widgets.c) |
| | Date, time and date-time editors | ✅ masked entries with validators (a date-time is a date and a time entry in a row); no calendar dropdown |
| | Dial, range slider, key sequence editor | ✅ [test](tests/clients/input_widgets_test.c) |
| | Calendar month navigation | ✅ [data probe](tests/clients/data_probe.c) |
| Text | Plain editor with selection, wrap and keyboard undo/redo | ✅ |
| | Public undo and redo commands | ✅ [test](tests/clients/textedit_commands_test.c) |
| | Large-file buffer, tags, marks, line numbers, find and replace | 🟡 marks, line numbers, public find/replace/replace_all done ([test](tests/clients/textedit_commands_test.c)); a 440 KB file loads; open: styled tags and a buffer beyond one contiguous document |
| | Rich editor: lists, tables, images, Markdown and HTML subset | ❌ |
| | Syntax highlighting, spell checking | ❌ |
| Lists | String list, sortable string table, expandable tree | ✅ |
| | Virtualized list, grid and column views with any widget in a cell | ❌ |
| | In-place editing, delegates, column resize and reorder, lazy loading | 🟡 column resizing by dragging a header edge and from code ([test](tests/clients/input_widgets_test.c)); open: in-place editing, delegates, column reordering, lazy loading |
| | Set cells, remove rows, rename or remove tree nodes, clear models | ✅ |
| | Icon view, column browser | ❌ |
| Containers | Box, grid, flow, split, overlay, tabs, expander, group box, scrolling | ✅ |
| | Stack with switcher and sidebar, revealer | ✅ [test](tests/clients/containers_test.c), [example](examples/containers.c); the switcher is a button box or tabs driving the stack |
| | Form, constraint, aspect-ratio and centre layouts | 🟡 form rows ([test](tests/clients/containers_test.c)); open: aspect-ratio and centre layouts (the custom layout managers of Phase 1 cover constraint layouts) |
| | Dock widgets, tool boxes, MDI area | ❌ |
| Menus and bars | Menu bar shortcuts, mnemonics and submenus | ✅ |
| | Context menu and toolbar | 🟡 in-window menu and toolbar container |
| | Popover, popover menus from a model | 🟡 |
| | Header bar, action bar, movable toolbars | ❌ |
| Dialogs | Keyboard-driven message, confirm, about, colour and font dialogs | ✅ |
| | Open and save | 🟡 chooser opening and cancellation tested |
| | Folder and multi-file selection, portal file chooser | ❌ |
| | Input, progress, wizard, app chooser, shortcuts window | ❌ |
| | Print and page setup | ❌ |
| Other | Graphics view: thousands of interactive items | ❌ |
| | Video and media controls | ❌ |
| | Emoji chooser | ✅ [test](tests/clients/containers_test.c): 108 emoji in nine groups, a name filter, a group filter, the keyboard; the glyph pixels depend on an emoji font of the system (the test font has none) |

- [x] The display widgets of the second batch — the picture's fit modes,
  the level bar, the seven-segment number, the info bar and the rich
  text label with links — in the [display widgets
  test](tests/clients/display_widgets_test.c) under Xvfb (pixels read
  back for every fit mode, the bar's blocks and inversion, the number's
  segments, the info bar's colours, buttons and close box, the label's
  link range, click, keyboard and hover, malformed markup refused) and
  in [examples/display_widgets.c](examples/display_widgets.c); the
  spinner's animation is checked through the frame clock (the pixels
  change over half a second of events and rest under
  FDK_REDUCE_MOTION=1). Bold and italic runs use the faces of the
  default font's family when the system has them; the test supplies a
  Bold and an Italic face of its family for that. Open: the AT-SPI
  bridge gives the new widgets the default role (the a11y outline lists
  them by type); a rich text label is not selectable.
- [x] The button family — the toggle (click, Enter and Space), the menu
  button's popup (opened under the button, a choice forwarded to the
  button's on_menu, closed by the choice or a second click), the split
  button's two parts, the button box's placements (start, end, centre,
  fill, stacked) and the three picker buttons whose dialogs a forked
  watchdog answers with Return and Escape — in the
  [buttons test](tests/clients/buttons_test.c) (X11 events through
  Xlib) and [examples/button_family.c](examples/button_family.c).
- [x] The input family — the entry's input mask (typing, Backspace,
  Delete and set_text fill and empty the slots, literals are stepped
  over or jumped to), the validator (the error border, the verdict
  after every edit) and the completions (a popup list under the entry
  with Down, Up, Enter, Escape and a click; it follows the focus), the
  search field and the date and time entries in the
  [entry features test](tests/clients/entry_features_test.c); the dial
  (a drag of 150 px sweeps the range; arrows, Shift, Home and End), the
  range slider (the nearest handle follows; the handles meet but do
  not cross; arrows and Shift+arrows) and the key sequence editor
  (recording, Escape) in the [input widgets
  test](tests/clients/input_widgets_test.c). The flow now measures a
  fixed-size child at its fixed size, so a row of a fixed-width entry
  and a button no longer overlaps.
- [x] The editor's commands — public undo and redo over the editor's own
  stacks, the line number gutter (the wrapped parts of a line share its
  number; the caret hit test knows the gutter), find with wrapping,
  replace_range as one undoable edit, replace_all as one undo step that
  is not re-scanned into its own replacements, and 64 marks that
  insertion, replacement and deletion keep in place (clamped when a
  text is loaded) — in the [editor commands
  test](tests/clients/textedit_commands_test.c); the example editor
  finds through the public call.
- [x] The emoji chooser — the build's 108 emoji with names and groups, a
  name filter and a group filter, a click or the keyboard choosing, a
  choice or Escape closing — in the [containers
  test](tests/clients/containers_test.c). Popups (menus, the
  completion list, the chooser) now win a hit test over the widgets
  they cover, as they are painted over them.
- [x] Change and remove sorted table rows, rename and remove tree branches,
  and clear both models in the [model regression](tests/model_regression.c).
- [x] Read an entire 440,000-byte file, save it and exercise find and
  replace in the [editor regression](tests/editor_regression.c).
- [ ] Every widget: keyboard use, RTL, disabled/hover/focus states, scaling, accessibility, light, dark and high contrast.

### Workspaces, editors and specialist controls

- [ ] Implement detachable and nested docks, tab groups, pane restore,
  floating tool palettes, command palettes, keyboard customization,
  tear-off and overflow menus, native menu export and workspace persistence.
- [ ] Add movable and grouped headers, frozen rows and columns, spanning
  cells, rubber-band selection, editable delegates, tree navigation,
  incremental search, accessible headers and spreadsheet clipboard formats.
- [ ] Expose a document model with stable cursors, marks, tags, anchors,
  embedded widgets, rich clipboard fragments, style inheritance, custom
  object layout, page breaks, printing, revision tracking and grouped undo.
- [ ] Cover password reveal policy, clear buttons, editable labels, token
  entry, completion providers, input validation states, placeholder pages,
  tooltips, help mode, split actions, system palettes and custom delegates.
- [ ] Add scene items with spatial indexing, transforms, collision queries,
  embedded controls, selection, zoom, multiple views and export. Exercise
  diagrams, node editors, floor plans and GIS overlays.
- [ ] Compare every control with [GTK widgets](https://docs.gtk.org/gtk4/)
  and [Qt Widgets](https://doc.qt.io/qt-6/qtwidgets-index.html), including
  factory, delegate, accessibility and subclass customization behaviour.

## Phase 5 Styling, accessibility and internationalization

- [x] Check light, dark and high-contrast palette combinations and
  XSETTINGS changes in [design tests](tests/design_test.c).
- [x] Register one window on a real AT-SPI registry and query roles, names,
  text ranges and button and checkbox actions in a [private session](tests/atspi.sh).
- [x] Load message catalogs, choose plural forms and substitute counts
  in [the translation example](examples/i18n_sample.c).
- [ ] Full style system with selectors, states and transitions (GTK CSS / Qt style sheets). Today: a small key/value theme 🟡
- [ ] Style classes and per-widget styling; live reload
- [ ] Follow desktop settings: fonts, accent, contrast, animations 🟡
- [ ] AT-SPI bridge with roles, states, relations, text interfaces, live announcements. Add multiple windows, automatic bus discovery and editable text support.
- [ ] Screen reader test with Orca on a real desktop
- [ ] Message context, extraction tool, gettext or XLIFF import 🟡
- [ ] Locale-aware numbers, currency, dates, sorting; time zones
- [ ] Automatic RTL mirroring of layouts

### Desktop behaviour across languages and access methods

- [ ] Cover style inheritance, pseudo-states, priorities, custom properties,
  provider stacking, platform style metrics, proxy styles, icon variants,
  cursor themes, symbolic palettes, dark mode and forced colours.
- [ ] Implement accessible text boundaries, caret and selection updates,
  value ranges, actions, focus, relationships, tables, virtual children,
  hit testing, coordinate conversion and event ordering. Add UI Automation
  and macOS accessibility alongside AT-SPI and test real assistive clients.
- [ ] Support runtime language switching, fallback chains, plural and gender
  choices, extraction and translation tools, mnemonic conflicts, calendars,
  numbering systems, collation, segmentation and locale-sensitive search.

## Phase 6 Application platform

The roles of GLib/GIO and the non-widget Qt modules.

- [x] Exercise strings, arenas, vectors, maps and file-backed settings.
- [x] Run jobs, timers and UI callbacks in the threaded Linux build.
- [x] Check notification fallback, tray registration and activation with a
  test watcher, and URI opener arguments and process cleanup.
  See [the self-test suite](tests/selftest.py).
- [ ] Check notifications and tray interaction in real desktop sessions.
- [ ] File abstraction, async I/O, file monitoring, MIME types, trash
- [ ] Recent files, bookmarks
- [ ] Subprocesses
- [ ] General D-Bus client and server; portals
- [ ] Typed settings schema with change signals
- [ ] Sockets, HTTP, WebSocket (see [dependency decisions](#dependency-decisions))
- [ ] JSON and XML
- [ ] Printing through IPP, PDF output
- [ ] Logging, resources, plugins

### Data, services and long-running operations

- [ ] Provide byte arrays, Unicode strings and views, container iterators,
  regular expressions, pattern matching, URLs, MIME databases, timestamps,
  UUIDs, streams, compression, checksums and versioned binary data.
- [ ] Include mapped files, file descriptors, atomic replacement, permissions,
  links, volumes, mounts, file metadata, remote locations, temporary files,
  sandbox grants, async enumeration, change coalescing and copy progress.
- [ ] Add subprocess environments, pipelines, standard stream redirection,
  exit notifications, local sockets, shared memory, IPC and service lifetime.
- [ ] Provide SQL connections, driver interfaces, prepared queries, bound
  parameters, transactions, metadata, migrations and editable query models.
  Track database engine and server protocol coverage independently.
- [ ] Cover streaming XML, namespaces, DOM, JSON, CBOR, schema validation,
  network proxies, DNS, HTTP client and server, caching, redirects, cookies,
  authentication, offline handling and cancellable streaming requests.
- [ ] Implement portal requests for files, settings, notifications, screenshots,
  screen sharing, global shortcuts, opening URIs, printing and background use.
  Test service loss, permission denial, restart and asynchronous replies.
- [ ] Support printer discovery, capabilities, paper and margin negotiation,
  page ranges, duplex, copies, preview, spool status, cancellation, IPP,
  PDF export and custom print backends.

## Phase 7 Developer experience

- [x] Index the public C declarations in the [API reference](docs/api-reference.md).
- [x] Build and run the [starter project](templates/desktop/README.md)
  against both shared and archive-only installations using pkg-config.
- [ ] Declarative UI format with a loader and data bindings (GtkBuilder / QML)
- [ ] Scripting and hot reload for that format (Qt 6.12 has QML hot reload)
- [ ] Visual designer
- [ ] Runtime inspector
- [ ] UI test library with synthetic input and screenshots
- [ ] Introspection data and at least Python and Rust bindings
- [ ] Expand the [API index](docs/api-reference.md) with ownership and error contracts, tutorials and GTK and Qt migration guides
- [ ] Add distro and Flatpak packaging guides for the [tested project template](templates/desktop/README.md) and [tutorial](docs/getting-started.md)

### Declarative applications and tools

- [ ] Cover reusable components, imports, versioned modules, object factories,
  attached properties, binding loops, list models, asynchronous incubation,
  state transitions, worker scripts and embedding between widget and
  declarative views. Include expression debugging and source locations.
- [ ] Provide resource compilation, UI validation, ahead-of-time compilation,
  type metadata, a language server, formatter, linter, designer previews,
  custom component plugins, live object inspection and binding profiling.
- [ ] Support translation catalogs and editors, searchable offline help,
  help collections, context IDs, API doc generation, migration tooling,
  application templates, dependency inspection and deployment tools.
- [ ] Add deterministic clocks, input recording and replay, signal spies,
  model invariant checks, accessibility assertions, screenshot comparisons,
  benchmarks, memory tracing and profiling for native and declarative apps.
- [ ] Document plugin discovery, compatible ABI negotiation, extension
  registration, unload safety, failure isolation and host-owned resources.
  Keep toolkit implementations in C17. Bindings consume the C ABI.

## Phase 8 Platforms and deployment

- [x] Make xcb the default after both X11 suites pass. Confirm direct library dependencies with `readelf -d`.
- [x] Cross-link the library and 58 Windows-capable examples with
  [MinGW](tests/check_win32.sh). Native runtime checks remain below.
- [x] Exercise editor operations, create a folder in the file manager and
  persist both app preferences in [desktop app tests](tests/desktop_apps.sh).
- [ ] Close XCB gaps in XIM, visuals and desktop integration.
- [ ] Test matrix: GNOME, KDE Plasma, wlroots, Openbox; AMD, Intel, NVIDIA
- [ ] Run all Windows examples natively. Cover IME preedit, per-monitor DPI, accessibility, WGL and settings under `%APPDATA%`
- [ ] Implement the macOS backend in C17, including AppKit event handling, pasteboard and Retina scaling. Run all examples on macOS
- [ ] Cover platform menus, file associations, application identifiers,
  open-document events, system trays, notifications, session management,
  native dialogs, per-display metrics, input methods and accessibility.
- [ ] Audit [Qt platform targets](https://doc.qt.io/qt-6/supported-platforms.html)
  and GTK backends individually. Track Linux desktop and embedded displays,
  BSD, Windows, macOS, Android, iOS, WebAssembly, remote browser displays,
  embedded Linux, real-time operating systems and headless rendering.
  Record toolchain, architecture, endianness and native runtime evidence.
- [ ] Exercise mobile lifecycle, orientation, permissions, safe areas,
  background tasks and soft keyboards. Document any native bridge that
  cannot be implemented under the C17 and dependency rules as blocked.
- [ ] Test cross-builds, relocatable installs, runtime discovery, static and
  shared linking, bundles, packaging, upgrades and removal on each target.

## Phase 9 Specialist application modules

The [Qt module list](https://doc.qt.io/qt-6/qtmodules.html) extends beyond
traditional widgets. Keep each area below on the roadmap even if its
implementation needs a separate FDK module. Let applications select the
features they use. Apply the same dependency rules to every module.

| Area | Required application capabilities | Acceptance example |
| --- | --- | --- |
| Media and speech | Playback, capture, recording, camera controls, subtitles, codecs, device selection, audio routing, spatial audio, speech synthesis and synchronization | Accessible video editor with timeline scrubbing and device switching |
| Web integration | Embedded browser views, profiles, navigation, downloads, permissions, script integration, native messaging, developer tools, PDF printing and offline content | Documentation browser with isolated profiles and application callbacks |
| Documents | PDF loading, rendering, navigation, forms, search, selection, links, annotations and print preview | Review a long PDF with accessible search and page selection |
| Charts and science | 2D and 3D graphs, axes, series, surfaces, themes, picking, legends, streaming updates and export | Live instrument dashboard with linked plots and data cursors |
| Engineering visualization | 3D scenes, cameras, lights, materials, meshes, asset import, shaders, particles, animation, physics, spatial interaction and XR | CAD assembly viewer with measurements and simulation |
| Mapping and positioning | Location providers, coordinate systems, geofencing, offline tiles, routes, geocoding, places and map item models | Field survey app with cached maps and recorded tracks |
| Device integration | Bluetooth classic and LE, NFC, serial ports, sensors, hotplug, permissions, service discovery and device errors | Instrument console that reconnects without losing measurements |
| Industrial control | Serial buses, CAN, Modbus, OPC UA, device descriptions, monitored values and alarms | Simulated plant console followed by real equipment tests |
| Distributed apps | Remote objects, replicas, typed messaging, protobuf, gRPC, OpenAPI, HTTP services, WebSockets, MQTT, CoAP and network authorization | Multi-process dashboard with stream resumption and cancellation |
| Automation and state | Hierarchical and parallel states, SCXML, history, timers, event queues, task graphs, automation objects and Windows COM integration | Workflow editor with persisted execution state |
| Desktop shells | Wayland compositor roles, output and seat routing, shell extensions, virtual keyboards, input panels, remote displays and VNC serving | Multi-output kiosk shell and remote support session |
| Application services | Offline help, plugin management, spelling services, opt-in diagnostics and user-controlled usage analytics | Extensible editor with searchable help and a visible privacy policy |

- [ ] For each row, enumerate the actual public operations and platform
  prerequisites, assign an owner phase to shared features, and add an
  executable example with success, cancellation and failure tests.
- [ ] Include compatibility, preview and commercial-only capabilities in
  the comparison. Track older 3D, chart, data visualization, graphical
  effects and core compatibility APIs alongside their successors.
- [ ] Distinguish application-facing APIs from vendor-hosted services.
  Document service contracts, permission requirements, offline behaviour
  and what cannot be exercised without access to real devices or accounts.

## Phase 10 Large applications and release

Build these programs through the installed public interface from the start.
Each workaround becomes a tracked toolkit requirement in the relevant phase.

| Application | Required stress case |
| --- | --- |
| Editor and IDE | Multi-gigabyte document, incremental syntax and diagnostics, split views, coordinated undo, background indexing, debugger and workspace recovery |
| File manager | Million-entry directory model, remote mounts, thumbnail cache, file watching, conflict resolution, cancellable transfers and trash recovery |
| Settings and control centre | Searchable plugin pages, live previews, rollback, permissions, keyboard-only navigation, RTL and assistive technology |
| Spreadsheet and office suite | Sparse million-row data, formulas, rich documents, synchronized views, clipboard formats, pagination and print fidelity |
| Creative and scientific tools | Colour-managed high-resolution canvases, pressure-sensitive input, graphs, 3D data, independent windows and device recovery |
| Enterprise operations console | Concurrent database views, live network feeds, reconnect, offline edits, accessible virtual tables and long-running background work |

- [ ] Define reproducible budgets for cold start, peak and steady memory,
  allocation count, input latency, frame-time percentiles, model updates,
  text shaping and shutdown. Publish hardware, datasets and raw measurements.
  Compare equivalent GTK, Qt and FDK workloads on the same machine.
- [ ] Run long sessions with repeated document and plugin reloads, monitor
  changes, concurrent windows, input bursts, resource exhaustion, simulated
  allocation failures, interrupted saves and service loss. Check responsiveness,
  data integrity, recovery, leaks and bounded queues.
- [ ] Expand the text editor, file manager and settings workflows. Add a media viewer.
- [ ] Add an ABI checker in CI, freeze the API, publish a security policy and certify distribution packages.
- [ ] Generate the documentation site from tested examples.
- [ ] Publish the [parity inventory](#how-to-measure-parity) for each target
  release. Reconcile every public symbol and application workflow. Require
  a documented C17 equivalent and behavioural evidence on every applicable
  backend. Any unreviewed, partial, missing or blocked capability keeps the
  full replacement claim open. A passing build cannot close a runtime gap.

## Dependency decisions

The feature target includes web, multimedia, databases, printing, secure
networking and hardware access. A missing permitted implementation is a
blocker to record, never a reason to delete the capability from the plan.

- [ ] For each backend and module, record direct links, runtime loads,
  transitive requirements, native APIs, device permissions and service
  protocols. Check release binaries and run with only permitted libraries.
- [ ] Prefer built-in C17 implementations and documented service protocols
  where feasible. Keep external comparison engines in test tools. An
  optional runtime load still counts as a library dependency.
- [ ] Track blockers explicitly for browser engines, codec support, secure
  transports, native platform bridges and proprietary device SDKs. Do not
  add prohibited libraries or invent a TLS implementation. Leave affected
  functionality open until a permitted, independently validated route exists.

## Comparison sources

Use the [index table](#how-to-measure-parity) as the starting point. Check
[GTK migration guidance](https://docs.gtk.org/gtk4/migrating-3to4.html),
[Qt 6.12 changes](https://doc.qt.io/qt-6/whatsnew612.html),
[Qt Widgets](https://doc.qt.io/qt-6/qtwidgets-index.html) and the
[Qt platform matrix](https://doc.qt.io/qt-6/supported-platforms.html)
when refreshing the inventory. Preserve upstream release identifiers so
future additions cannot silently change earlier results.

## Implementation history

The following records use the original milestones 1–10. They describe
the implementation at the time, including old test totals, dependency
proposals and limitations that may have changed. Use phases 0–10 above
for current priorities and the development rules for all new work.

<details>
<summary>Original milestones and implementation notes</summary>

### Phase 1 — Foundation ✅ (shipped)

**Goal:** FDK displays a window and renders something by itself, on X11 and
Wayland, with zero or one dependency.

- Core: `fdk_init`/`fdk_shutdown`, platform auto-detection (`WAYLAND_DISPLAY`,
      else X11; `FDK_BACKEND` override)
- Windows: create, show, title, app-id, min-size, resizable flag, close,
      resize, `should_close`
- CPU 2D renderer on an ARGB8888 canvas: clear, fill_rect, draw_rect,
      draw_line (Bresenham), draw_circle, fill_circle, alpha blending,
      clip rect — all pure C, no system graphics calls
- Unified events: close, resize, expose, pointer motion, pointer buttons,
      keys (keycode → FDK symbol + codepoint) — one struct, both backends
- X11 backend over `libX11`: XImage sharing the canvas memory, configure/
      expose handling, WM_DELETE_WINDOW, keyboard via `XLookupString`
- Wayland backend on **libwayland-client** (runtime-loaded via dlopen,
      no link-time dependency, no build-time wayland headers needed) —
      registry, xdg-shell toplevel, wl_shm double buffering, frame
      callbacks, seat pointer/keyboard, ping/pong. Phase 1 shipped a raw
      wire-protocol client with zero dependencies; it moved to the 2.0
      milestone (see "Version strategy") and remains in git history
      (commit 237484b) as its starting point
- `examples/`: `hello_window`, `draw_primitives`, `anim_bounce`
- Self-tests: `make check` — pixel-verified rendering under Xvfb; mock
      Wayland compositor verifies the protocol, the pixels, ping/pong,
      resize, frame callbacks and clean close
- Semi-open license (FDK-SOL v1.0): half open (all apps free, including
      commercial), half proprietary (name, attribution removal, derived
      toolkits need permission)

**Known Phase-1 limits (by design, fixed in later phases):** no text drawing
yet; Wayland keyboard uses the built-in base US evdev table (full keymaps and
modifiers arrive with Phase 2); single-threaded; no GPU path; damage is
full-window.

**Verified (2026-11-29):** builds clean with gcc 14 / clang-class strictness
(`-Wall -Wextra -Werror`, C17); `make check` — canvas unit test,
X11 examples under Xvfb with point-by-point pixel verification and a
simulated 60-step animation, X11 resize + WM_DELETE_WINDOW close, Wayland
protocol + pixels conformance against `tests/mock_compositor.py`; the raw
wire encoder is byte-compared against reference libwayland
(`tools/wire_check.py`).

### Phase 2 — Text, fonts, input

**Goal:** real text rendering with the user's system fonts, no new dependencies.

- Built-in TrueType/OpenType rasterizer in raw C (glyf outlines, gray
      antialiasing, composite glyphs with the full transform set) — no
      FreeType; .ttc collections supported; CFF outlines refused with a
      clear error until Phase 4
- System font discovery (no fontconfig required): standard dirs,
      `XDG_DATA_DIRS`, `FDK_FONT_PATH` override; preference-based default
      font that skips emoji/symbol/broken files
- Text API: draw text, measure text, font enumeration, kerning
      (kern format 0), per-size glyph cache; font fallback arrives with
      shaping
- Subpixel (LCD) text rendering: the glyph engine samples a pixel
      three times horizontally and applies FreeType's default filter;
      per-channel blending; the mode comes from the platform
      (`wl_output.geometry` subpixel layout, the `Xft.rgba` X resource —
      what GTK and Qt read), else grayscale, overridable per program
      (`--rgba rgb|bgr|none` on every example), per environment
      (`FDK_TEXT_RGBA`) and in code (`fdk_text_set_subpixel`). Bold
      strokes stay one width along their length: steep parallel diagonals
      (`V`, `W`, `w`, `7`) take the stems' width across the stroke and
      a vertex shared by two strokes keeps its place
- Built-in keymap compiler: parses the compositor-delivered XKB
      keymap (keycodes, symbols, modifier_map), Shift/Caps Lock/Level3
      levels, Uxxxx keysyms — no libxkbcommon
- Clipboard (v1): copy/paste UTF-8 text on X11 (verified end-to-end)
      and Wayland (wl_data_device; X11-style conformance scenario pending
      a mock-compositor server-id fix)
- Cursor shapes from system cursor themes (raw-C Xcursor loader:
      XCURSOR_THEME/XCURSOR_SIZE, `Inheritance=` chains, best-size pick;
      ARGB on Wayland, theme-shaped core cursors on X11, font-cursor
      fallback — no libXcursor)
- Examples: `text_hello`, `font_browser`, `keymap_probe`, `clipboard_demo`,
  `cursor_demo` ✅ all shipped

**Verified (2026-11-30):** `make check` — loader unit test
(generated Xcursor theme: sizes, hotspots, pixels, `Inheritance=`,
missing-theme fallback; also loads the installed Adwaita theme), X11
cursor demo render check, and a mock-compositor cursor scenario that
drives the pointer through all 12 zones and verifies every
`wl_pointer.set_cursor` (serial, hotspot, premultiplied ARGB image
bytes, hidden cursor with a NULL surface).

**Verified (2026-12-01):** `make check` — `glyph_test`
(LCD render against exact numbers for RGB and BGR, the blit over opaque
and transparent pixels, the diagonal stroke rule on a synthetic V: one
row width down both strokes, the exact width for a face without a stem
width), the LCD render against FreeType's own (same filter, mean
difference under 4 of 255 levels over 13 glyphs of DejaVu Sans Bold at
16 px), `--rgba rgb/bgr/none` through `text_hello` (8354 colour-fringe
pixels in rgb, 0 in grayscale), `FDK_TEXT_RGBA` and its precedence, the
`Xft.rgba` resource on X11 (rgb, bgr, none), and a mock-compositor
scenario whose `wl_output.geometry` announces rgb subpixels: the text
switches to LCD with no flag at all. Regular faces render 0 of 62
glyphs differently under the diagonal rule; bold faces change the 7
glyphs with steep parallel diagonals.

### Phase 3 — Widget system ✅ (shipped)

**Goal:** the first real applications become comfortable.

- Retained widget tree with damage-driven redraw (one root per
      window; fdk_widget_dispatch feeds input, fdk_widget_frame
      repaints dirty rects with the canvas clip confined to them)
- Layout engine: stacks, boxes, grids, insets, alignment —
      vertical/horizontal stacks and grids (natural sizes, fixed
      sizes, start/center/end/fill alignment; grid cells share extra
      space)
- Core widgets: button, label, entry (with IME-ready editor),
      checkbox, radio, list (selectable rows), scrollbar (pointer
      grab), text view (word wrap, scroll) — a menu is composed, not
      a class: a button plus a popup container (absolute position,
      added last to paint on top, closes on an outside click). The
      entry edits on UTF-8 boundaries (insert, BackSpace, Delete,
      Left/Right/Home/End, caret at the insertion point)
- Theming: a default clean theme and the `.fdktheme` description
      format (`key = #rrggbb` over the defaults)
- Metric scaling: `fdk_widget_set_scale` (font size, padding,
      spacing; `FDK_WIDGET_SCALE=` in the examples)
- DPI / fractional scaling, per-monitor scale on Wayland
      (wl_output v2 scale → wl_surface.set_buffer_scale; the canvas
      allocates at scale × logical, the widget tree's metric scale
      follows (fonts, pads, fixed sizes render sharp), pointer input
      scales logical → device; FDK_SCALE= overrides for testing;
      mock-verified: 2x buffers, scale-proof pixel checks)
      — FIXED (2026-12-13): the wl_surface request table now carries the
      real protocol order (destroy=0, attach=1, damage=2, frame=3,
      set_opaque_region=4, set_input_region=5, commit=6,
      set_buffer_transform=7, set_buffer_scale=8, damage_buffer=9,
      offset=10), verified byte-for-byte against the installed
      libwayland-client's own wl_surface_interface dump, the reference
      marshaling check (tools/wl_commit_check.py: libwayland itself
      emits attach/damage/frame/commit at the real opcodes with the
      table, the frame new_id on the wire matches the callback proxy),
      and a REAL weston 14.0.2 headless compositor: hello_window,
      text_hello and widget_gallery present windows and exit cleanly.
      The same test pass also caught and fixed a second divergence the
      mock could never see: xdg_wm_base.get_xdg_surface's arg order
      (the XML says id:new_id THEN surface:object — weston rejected
      the old swapped order with "invalid arguments"; signature now
      "no", the mock reads the new_id first). xdg_surface.get_popup
      takes the same XML order ("noon").
- Examples: `widget_gallery`, `calculator` (grid keypad + working
      immediate-execution arithmetic), `theme_preview` (menu, list +
      scrollbar, text view, metric scale toggle) ✅ all shipped

**Verified (2026-12-02):** `make check` — the full UAX #9
suite (`tests/bidi_test.c`: known vectors for the paragraph base,
embeddings, overrides, isolates, numbers, bracket pairs, mirroring and
cluster safety, plus the committed conformance subset of Unicode's
BidiCharacterTest.txt — 5921 official vectors; the full file passes
87835 of 91704), and the widget display pipeline reorders on each
line's own paragraph base.

**Verified (2026-11-30):** `make check` — gallery pixel
checks on X11 (buttons, entry, borders, layout), a `.fdktheme` color
override run, a metric-scale run (1.5x grows every natural-sized
widget), and four mock-compositor scenarios asserting every callback
line and pixel state: the widget gallery (click, entry typing with
BackSpace, checkbox, radio group), the calculator (a real `1 2 + 3 =`
keypad run → `= 15`, grid layout exactness), and theme_preview (menu
popup open + theme switch with the new background pixels, list
selection, scrollbar drag at 0.5, scale toggle to 1.5).

### Phase 4 — i18n and accessibility (shipped: full Unicode, shaping, bidi, catalogs, IME both backends, a11y fallback + tree surface)

**Goal:** FDK apps are world-ready without ICU.

- [~] Full Unicode in-tree (first slice shipped: generated tables
      `src/ucd_tables.h` — Unicode 15.0.0, `tests/gen_ucd.py` — with
      simple case mapping, bidi classes R/AL, East Asian width; the
      `fdk/fdk_unicode.h` API: utf8 decode, upper/lower, is_rtl,
      grapheme walk, width, base-LTR reorder; `examples/bidi_sample`.
      Second slice: labels, buttons, checkboxes/radios, list rows and
      text view lines render RTL runs reordered (paint-time, with a
      pure-ASCII fast path; the entry keeps logical order for editing),
      reorder joins interior neutrals (N1-style: spaces and
      punctuation between RTL clusters belong to the run) and mirrors
      paired brackets inside RTL runs; third slice: Arabic contextual
      shaping — `fdk_shape_arabic` picks each letter's presentation
      form from its joinable neighbours (marks transparent, tatweel
      join-causing, mandatory lam-alef ligatures) with all tables
      derived from the presentation forms' own decompositions, and
      it runs before the reorder in the widget display pipeline;
      fourth slice: NFC/NFD normalization (`fdk_utf8_normalize`) —
      canonical decomposition (2061 mappings, Hangul algorithmic),
      canonical ordering of the combining marks (388 class ranges),
      NFC composition with blocking (941 pairs; exclusions drop out of
      the generation's own NFC round trip; compatibility
      decompositions are never applied), differential-tested 616
      normalizations byte-exact against Python's unicodedata 15.0.0;
      fifth slice: full case conversion `fdk_utf8_case` — the 102
      multi-character upper + 1 lower mappings, the Final_Sigma
      context rule, titlecase (first cased letter of each word),
      Turkish/Azeri dotted-I modes; `fdk_utf8_case` string API with
      the 1:1 per-code-point pair kept; sixth slice: Indic basics —
      `fdk_shape_indic` moves each pre-base matra (the VOWEL SIGN I
      of the nine scripts) before its consonant cluster (conjunct
      chains through viramas; spacing matras end the cluster), wired
      into the widget display pipeline after the Arabic shaper;
      seventh slice: the full UAX #9 — every Bidi_Class from the
      generated 15.0.0 tables (1510 class ranges; the UCD's derived
      defaults fill the unassigned gaps), X1-X10 embeddings, overrides
      and isolates (the X9 controls ride their position, never split a
      grapheme), W1-W7 number and separator resolution, N0 BD16
      bracket pairs (the Bidi_Paired_Bracket table), N1-N2, I1-I2,
      L1-L2 and table-driven L4 mirroring; `fdk_bidi_paragraph`
      (P2/P3) and `fdk_bidi_reorder_ex` take a line's own base (the
      widget display pipeline does, per line), `fdk_bidi_reorder`
      stays the base-LTR entry, differential-tested against Unicode's
      own BidiCharacterTest.txt: 87835 of 91704 official vectors exact
      (the committed subset tests 5921 of them; the residual is the
      sequential nested-pair step of N0 and the BD13/BD14
      isolating-run-sequence sos/eos edge cases — marks inside removed
      controls and deep bracket nesting; closed by the Phase 3
      paragraph work — the X5a-X5c/X6a override retyping of the isolate
      controls and the N0 sequence pairing: every line of the 16.0 file
      now resolves exactly, `tests/bidi_known_gaps.txt` is empty)
- BiDi and complex text layout (built-in shaper: Arabic done with
      tables derived from the presentation forms' own decompositions,
      Indic basics — the pre-base matras of the nine scripts reorder
      before their consonant clusters; HarfBuzz optional via dlopen,
      never required: `fdk_font_shape` + `fdk_canvas_draw_shaped` —
      when libharfbuzz.so is present it shapes everything the font
      covers (script itemization, contextual forms, mark attachment,
      ligatures, GPOS), pinning LTR for the visual-ordered input
      draw_text receives by contract; without it, one glyph per code
      point through the cmap with kern format-0. Cross-validated in
      the suite: harfbuzz on the logical string agrees with harfbuzz
      on our own shaped+reordered presentation forms; the fallback
      path runs in a child with FDK_DISABLE_HARFBUZZ=1; pure-ASCII
      keeps the byte-wise fast path). draw_text and the widget
      display pipeline use it end to end)
- Message catalogs and plural rules (`.fdkmo` format: key = value
      lines, `#` comments, an optional `lang = xx` picking the plural
      rule family — 1-form CJK, 2-form default, 3-form Slavic, 6-form
      Arabic — `|`-separated forms, `{n}` substitution;
      `include/fdk/fdk_i18n.h`, `examples/i18n_sample.c` +
      `examples/messages-ru.fdkmo`, unit-tested for all four rule
      families including the Russian one/few/many edges 11, 101, 111)
- IME on Wayland (text-input protocol) and X11 (X11: XIM when a
      server is reachable — per-window input contexts, XFilterEvent,
      Xutf8LookupString — plus the built-in Compose engine
      (`src/compose.c`, parses the system Compose file into a trie and
      runs dead-key/Multi_key sequences with XIM's interruption
      semantics) when it is not, driven end-to-end on Xvfb:
      dead_acute e -> é, Multi_key a e -> æ through the full stack;
      Wayland: zwp_text_input_v3 — wire layout exactly per the
      official protocol XML, enable+set_surrounding+commit when an
      entry gains focus, preedit_string/commit_string events feed
      FDK_EVENT_IME (kind PREEDIT/COMMIT + utf8) which the focused
      entry renders (preedit underlined at the caret) and commits
      (inserted text fires on_edit); fdk_widget_focus /
      fdk_ime_enable / fdk_ime_disable public; tests/clients/ime_test +
      a mock-compositor `ime` scenario scripting the input method —
      enter, preedit batch, commit batch — asserting the printed
      preedit/commit/edit lines and the rendered entry pixels)
- Accessibility (the self-sufficient fallback shipped: keyboard
      navigation everywhere — TAB cycles focus through the interactive
      widgets in layout order (wrapping), ENTER/SPACE work the focused
      button, checkbox and radio exactly like a click, so a keyboard
      user can run any FDK app with no assistive tech installed; the
      bridge surface shipped: `fdk_a11y_count`/`fdk_a11y_get` walk the
      widget tree depth-first in layout order — type, name (lists: the
      selected row), enabled/focused/checked/selected states,
      geometry, child count — which is exactly what a screen-reader
      bridge consumes; `tests/clients/a11y_outline` prints the outline and
      reports every focus change and activation, driven end to end on
      Xvfb through real key events in the suite. The AT-SPI wire
      itself (D-Bus provider: needs glib/atk-bridge object glue, not a
      raw libatspi dlopen) stays a scoped remainder with the tree API
      as its surface)
- Examples: `bidi_sample` (interactive lab when run without test
      flags: edit the entry, the visual reorder / Arabic shaping /
      grapheme walk / case map re-render live, and a base-direction
      button forces LTR/RTL over the paragraph's own P2/P3 level),
      `ime_test` (preedit/commit history in an on-screen log),
      `a11y_outline` (the focused widget echoed in the window),
      `i18n_sample` (keys r/e switch the language, +/- shift the four
      plural counts through the rule's boundaries), `text_hello`
      (keys 1-5 switch subpixel mode and glyph gamma live) ✅

### Window chrome — client-side decorations ✅ (shipped)

**Goal:** FDK windows look like FDK everywhere, with or without a
window manager's decorations.

- The chrome (src/deco.c, shared by both backends): a title bar
      with the title text (ellipsized when it does not fit) and
      minimize/maximize/close buttons drawn from primitives, hover and
      pressed states, double-click-to-maximize on the bar, drag-to-move
      past a small threshold, and the edge/corner strips that resize
      (NW/N/NE/E/SE/S/SW/W) with the matching cursor on each. The
      chrome paints over the canvas on every present — one composition
      path for both backends — and the widget root fills exactly the
      content rectangle below it (`fdk_window_content_rect()`).
- X11: the Motif no-decoration hints ask the WM to keep its chrome
      (Openbox, mutter, kwin, labwc's X11 mode honor them); interactive
      move/resize goes through the EWMH `_NET_WM_MOVERESIZE` client
      message, with FDK's own grab-and-drag when no EWMH WM answers
      (bare Xvfb, plain X servers); minimize is XIconifyWindow,
      maximize the `_NET_WM_STATE` message tracked back through
      PropertyNotify, and min sizes translate to window minima
      including the chrome.
- Wayland: `zxdg_decoration_manager_v1` binds and requests
      CLIENT mode (the compositor's answer is recorded; FDK paints its
      chrome regardless); move/resize are `xdg_toplevel.move/resize`
      with the press serial, minimize/maximize the toplevel requests,
      the maximized state read back from the configure states; min
      sizes translate to logical surface minima including the chrome.
- API: `fdk_csd_mode` in `fdk_window_desc` (DEFAULT follows
      `FDK_CSD`, on unless it is "0"), `fdk_window_set_csd()` toggles
      at run time keeping the content size, `fdk_window_csd()`,
      `fdk_window_content_rect()`, `fdk_window_minimize()`,
      `fdk_window_set_maximized()`, `fdk_window_maximized()`; every
      example takes `--csd 0|1`.
- Tested end to end: the mock compositor drives a CSD window
      (decoration bind + CLIENT mode, title drag → move with the press
      serial, edge drag → resize with the right edge bitmask, the three
      buttons → set_minimized / set_maximized+unset_maximized / a
      self-close with no compositor close, chrome pixels in the
      compositor-side buffer); the X11 suite drives csd_demo on Xvfb
      (geometry = content + chrome, title drag moves +100/+50, SE edge
      drag resizes +100/+80, double-click maximizes to the root and
      restores, the close button closes cleanly, chrome pixels in the
      dump). `examples/csd_demo` is the human run-through.

### Phase 5 — CPU acceleration (shipped: damage, SIMD fill, frame pacing, worker pipeline)

**Goal:** the software path becomes a first-class fast path.

- Dirty-rectangle damage tracking through the whole stack: every
      primitive marks the rectangle it touched (overlapping marks
      merge, 64 cap then a bounding box), present() takes the list and
      sends only those — X11: one XPutImage per rectangle; Wayland:
      wl_surface.damage_buffer per rectangle with only the damaged
      rows copied into the buffer. An app that drew nothing sends
      nothing at all (fdk_canvas_invalidate marks direct
      fdk_canvas_pixels() writes; fdk_canvas_damage_count /
      fdk_canvas_damage_rect / fdk_window_last_present_pixels report).
      The CSD chrome repaints only when its look changed or the app
      drew over it.
- SIMD fill kernel with runtime CPU dispatch from raw C
      intrinsics (src/simd.c; SSE2/AVX2 on x86-64 via per-function
      target attributes, NEON on aarch64; FDK_SIMD=<name> pins one;
      fdk_cpu_features() names the choice). The glyph blend stays
      scalar by design — see simd.c's header note.
- Frame-callback-gated presentation on Wayland:
      fdk_window_frame_pending(); a present made while a frame is
      still on its way is remembered (queued damage accumulates) and
      commits when that frame is shown.
- Worker-thread copy pipeline: fdk_set_render_threads(>0) moves
      the canvas→upload-buffer copy onto a worker (one frame deep;
      the next present or the next idle pump waits for it at most
      once); single-thread stays the default.
- Examples: `perf_flood` (fill/text/line throughput + the quiet
      frame that sends nothing), `perf_anim` (moving balls: the
      damage stays a small fraction of the window; reports fps, the
      average sent area and deferred presents). Both take --threads.
- Suite: damage unit checks in canvas_test, perf_flood/perf_anim
      scenarios on X11, the mock compositor scenarios converted to a
      time-driven cadence (a damage-driven app legitimately sends
      nothing when nothing changed, so per-commit stepping would
      starve).

The widgets ghost-pixel remainder above is closed: the mock
scenarios run on a time-driven cadence now (commit `de80131`), so the
dump always lands after the client's last scripted present. The AT-SPI
bridge (Phase 4) and AVX-512 dispatch stay scoped as before.

### Phase 6 — GPU acceleration (shipped: GLX/EGL present path with automatic CPU fallback)

**Goal:** same API, GPU speed, on the widest possible hardware.

OpenGL first, deliberately: many perfectly capable machines — including
long-supported GPUs and whole markets of desktops — have OpenGL drivers but
no Vulkan ones. FDK's GPU path must run where its users are.

- OpenGL present backend — GLX on X11 (an RGBA8 double-buffered
      FBConfig visual chosen before the window exists, compatibility
      context, vsync through the swap interval), EGL on Wayland
      (EGL_PLATFORM_WAYLAND, wl_egl_window over the xdg surface,
      eglSwapBuffers is the commit). The frame-callback pacing, the
      damage lists and the CSD chrome work unchanged on both paths.
      Everything GL/GLX/EGL loads at runtime (dlopen +
      glXGetProcAddress + eglGetProcAddress): libfdk gains zero new
      link-time dependencies.
- Presentation model: the canvas is uploaded damage-aware into a
      texture and composited each frame (X11: only the damaged
      rectangles cross the bus; Wayland: EGL owns the buffers, the
      swap is the commit). BGRA zero-copy uploads turned out to be
      rejected by current Mesa builds (GL_INVALID_OPERATION on every
      combination we tested — see gl_backend.c), so the upload
      swizzles into RGBA scratch; dmabuf zero-copy stays scoped.
- GPU-resident canvas abstraction: apps keep the same 2D API —
      `hello_window` runs on either backend. The
      canvas remains the pixel source of truth (dumps, damage checks
      and the widget layer need no GL awareness).
- Automatic GPU→CPU fallback: fdk_set_gpu(1) / FDK_GPU=1 asks for
      the GL path per new window; when no context can be created the
      window silently keeps the CPU present path (fdk_gpu_active()
      reports). The whole mock-compositor suite passes with FDK_GPU=1 —
      every scenario exercises the fallback.
- Vulkan backend later, as an *optional* accelerator for machines that
      have it — never a requirement (see explicit non-goals)
- Use `FDK_GPU=1` with `hello_window` and `perf_anim`
- Suite: hello_window's 14-point pixel check through the GL window, 60
  animated perf_anim frames, and the mock-compositor FDK_GPU=1 run.

### Phase 7 — Application APIs (shipped: foundation, settings, dialogs, notifications, text editor, tabs; menubar/images/tray/portal scoped)

**Goal:** building a complex FDK app needs no second library.

- Foundation (fdk.h "foundation (7)" section, exactly as declared):
      the UTF-8 string (NULL-until-use, erase/insert/codepoint append),
      the chunked arena (create/destroy, 64-aligned usable starts, reset
      keeps the first chunk), the generic vector (reserve/insert/remove/
      range/sort) and the open-addressing string map (FNV-1a, load
      factor under 0.75, cluster-rehashing removes, foreach). Every
      failing call returns 0/-1 and leaves the container unchanged.
      Key events now carry `mods` (FDK_MOD_SHIFT/CTRL/ALT/LOGO), filled
      by both platforms — the modifier-aware editing below needs it.
- Async: jobs, timers, a main-loop-integrated event system
      (`examples/async_demo`) — shipped in an earlier slice
- System integration, FDK-drawn:
      - `fdk_dialog_open_file` / `fdk_dialog_save_file` (declared
        signatures: filters parsed from the "Name\t*.a;*.b" format,
        suggested name, out+cap) — a modal chooser window built on the
        widget layer with the FDK chrome, identical on X11 and Wayland
      - `fdk_notify` — a raw-C D-Bus session client (connect, EXTERNAL
        auth, one marshalled org.freedesktop.Notifications.Notify call,
        no libdbus) with a self-drawn toast window as the fallback when
        no session bus exists
      - `fdk_open_uri` — xdg-open, detached, with a 300 ms probe that
        catches a missing opener
      - `fdk_window_set_should_close` — the programmatic close menus
        and notifications need
- Persistence: `fdk_settings_*` (declared opaque-handle API) at
      $XDG_CONFIG_HOME/<app_id>/settings.conf — hand-editable "key =
      value" lines, atomic saves (tmp + rename), int/double/bool/str,
      set(key, NULL/"") removes; close() saves per the contract
- The FDK_W_TEXTEDIT widget: heap-resident UTF-8 document (the
      256-byte w->text stays for labels and entries; fdk_widget_text
      reads the document), soft wrap, caret, selection (Shift+arrows,
      Ctrl+A), clipboard cut/copy/paste, undo/redo (snapshot stacks),
      Home/End, word-wise Ctrl+arrows, IME commit, wheel scrolling and
      the declared textedit_caret/set_modified/modified/select/wrap API
- Tabs (fdk_widget_tabs_add/select/remove/selected/set_page): the
      strip paints labels with close boxes (on_close), pages are
      sibling widgets whose visibility follows the selection
- Examples: `text_editor` (tabs + editor + dialogs + settings +
      notifications + toolbar), `textedit_probe`, `dialog_probe`,
      `notify_probe`; the suite drives all of them with synthetic
      events and chrome gestures

### Phase 8 — Windows

Windows builds and links under mingw-w64. Runtime behaviour on real
Windows is unverified.

- Win32 windowing/input backend (src/platform_win32.c, inside
      #ifdef _WIN32): the message loop translated to FDK events, GDI
      presentation of the canvas through a DIB section (the damage
      paths included), CF_UNICODETEXT clipboard, and the CSD chrome
      driving Win32 moves directly with SetCapture — no window manager
      protocol, so the Openbox class of bugs cannot exist here
- The build path: Makefile.mingw (plain make + mingw-w64, links
      gdi32, user32, shell32, ole32 and uuid), windows/BUILD-WINDOWS.md with the exact
      commands and the testing checklist
- The MinGW `-Werror` breakage fixed at the source: async.c's
      pool-only helpers are guarded behind FDK_HAVE_THREADS (the
      no-threads build compiled with unused-variable/function errors),
      and gl_backend.c's GL loader is guarded behind the GLX/EGL
      backends. Every core source now compiles clean in the exact
      Makefile.mingw configuration (-std=c17 -Wall -Wextra -Werror,
      no threads, no X11, no Wayland)
- The CSD drag shares one geometry with X11 (src/drag.c) and
      repaints live during an interactive resize (the canvas follows
      the frame while the button is held, not on release)
- **Compile and run on a real Windows machine** — the build is
      warning-clean in the MinGW flag configuration, but this sandbox
      has no Windows runtime, so the Win32 API calls themselves are
      still unexercised; the first real build+run will shake out the
      inevitable remaining mistakes
- The GPU path through WGL (the Phase 6 backend's third platform)
- IME preedit display, per-monitor DPI, the settings store's
      %APPDATA% location
- Windows examples run unchanged from the Linux ones (they are
      built by the same wildcard rules already)

### Phase 9 — macOS (planned last; skeleton only)

- The skeleton (src/platform_darwin.c): the backend contract, the
      AppKit implementation plan written down (NSApplication pump, a
      flipped NSView blitting the canvas through a CGDataProvider, the
      CSD chrome unchanged), every entry returns failure until the
      ObjC layer lands — never compiled, no macOS in this sandbox
- The AppKit backend (src/platform_darwin.m), the event stream,
      the pasteboard, retina scaling
- Full platform parity: every example runs on all three families

### Phase 10 — 1.0

- API freeze and stable ABI promise for `fdk/fdk.h`
- Language bindings on top of the C ABI
- Certified release builds, distribution packaging
- Documentation site generated from the same examples

</details>

<details>
<summary>Session notes through the Windows cross-build</summary>

### Session status

Done and test-verified (each its own green commit):
- A1 heap text; A2 dynamic children + enumeration/getters/user_data;
  A3 margin/min-max/expand weights/overlay/flow/ScrolledContainer
- B1 entry interactions; B2 list management/keys/multi-select/scrollbars;
  B3 radio groups
- C widgets: slider, progress, spin, combo, switch, spinner,
  separator, groupbox, statusbar, toolbar, expander, link, tooltip,
  split pane, label wrap/ellipsize/align/selectable, tree, table,
  calendar; all shown in examples/widget_gallery.c
- D1 events (focus in/out, pointer enter/leave, click count,
  key-repeat); D2 window API (fullscreen/icon/min-max/position/
  always-on-top/transient/opacity/outputs; honest Wayland failures)

Not done (honest):
- D3 drag-and-drop, clipboard formats beyond UTF-8 text, primary
  selection as a public API — unstarted this session (budget).
- E1 tray icon, E2 file-chooser portal — unstarted: no dbus-daemon
  was built from .debs yet.
- From C: tab-strip overflow scrolling, standard dialogs (message box/
  confirm/colour/font choosers/About) — deferred (budget); the
  colour/font choosers and dialogs documented as unimplemented.


### Session 3 status

Done and test-verified (each its own green commit):
- The Wayland "marshal race" ROOT-CAUSED and fixed in FDK (d291024):
  the evidence chain is in the commit message — an LD_PRELOAD
  write-trace shim proved the marshals left the process (flush
  rc=12), the mock never saw them; cause = abortive close (RST
  discards in-flight requests); fix = flush + roundtrip before
  disconnect + an EAGAIN-correct flush helper at interactive sites
  + the cursor double-buffering (a real protocol violation found on
  the way).
- The standard dialogs (240c8e2): message/confirm/About/colour/font
  in src/dialogs.c — the fdk.h claims are now true. Found+fixed:
  set_handlers overwrites the whole struct (the font table's
  on_menu was silently wiped).
- Tab-strip overflow scrolling (a86cbe3): into-view, wheel, arrows;
  found+fixed a REAL regression from the data-widget session (the
  list_add guard dropped FDK_W_TABS — tabs_add silently failed).

Not done, and why (honest):
- D3 (XDND + wl_data_device drag-and-drop, clipboard formats beyond
  UTF-8 text, primary selection API): not started — the session
  budget went to items 1–4 (the root-cause work alone took a third
  of it). The weston harness for its testing is in download/ and
  /tmp (weston-run3.sh works; verified this session: hello_window,
  wm_probe and cursor_demo all run against real headless weston).
- E (dbus-daemon from .debs → tray icon + file-chooser portal): not
  started — no session bus was built. fdk.h makes no claim about a
  tray; the portal section already states plainly that the
  self-drawn chooser is used and the portal is NOT wired.


### Session 4 status

Done and test-verified:
- Tray stubs (a3482e6): fdk_tray_icon_create/set_icon/destroy link
  and return NULL + fdk_last_error('no system tray available') until
  E lands — the header DID declare them (the session-3 report was
  wrong about that).
- PNG ENCODER (4fc1ac2): src/png_encode.c — colour type 6, per-row
  filter heuristic, zlib STORED-deflate wrapper, fdk_image_save.
  Round-trip byte-exact; it exposed a REAL decoder bug (the inter-row
  filter prev pointer was off by one — every up/avg/paeth row decoded
  garbage) fixed in the same commit.
- Multi-format clipboard + primary (97d9e44): set_formats/get_format
  with a provider callback; set/get_image, set/get_file_list; X11
  TARGETS + INCR (owner + reader sides), PRIMARY served before any
  clipboard fallback; Wayland multi-mime data source + per-mime
  receive (the pipe read drains POLLIN before POLLHUP — data + closed
  writer arrive together); zwp_primary_selection_v1 set path; entry/
  textedit select->PRIMARY, middle-click paste. Two-process X11 probe
  PASS; mock clipfmt scenario PASS; both scenarios added to the
  suite. The mock's takeover id was outside libwayland's server range
  (the standalone clipboard scenario had been silently broken) —
  fixed, and clipboard_demo prints its backend line again.

Partly done (DnD): the widget API (set_drop_mimes + drag_start +
fdk_drop_cb) and the X11 XDND v5 protocol code are committed, but the
drop delivery path core-dumps in the two-window probe — removed the
probe, documented in KNOWN-ISSUES.md for the next session's debugging
pass. Wayland wl_data_device drag source/target NOT implemented (the
backend hook is NULL there -> fdk_drag_start fails honestly).

Not done, and why:
- E (dbus-daemon from .debs, tray, file-chooser portal, settings
  portal): no budget left — the clipboard work took the session.
- Item 4 gaps (clipboard watch, cursor confine, request attention,
  IME state exposure): untouched.


### Session 5 status

Done and test-verified:
- Item 1 (12b0ae8): the XDND crash root-caused from the core dump
  (x11_clipboard_set_formats ignored n_mimes and read mimes[1] past
  the caller's array -> XInternAtom strlen'd stack garbage). The full
  protocol fixed and verified by wire trace: XdndAware on every
  window, the Enter 3-type flag + zero-slot guard, Position's root
  coords translated to window-local (and remembered for the drop,
  which carries none), the source's target search as a manual
  XQueryTree walk, the drop requesting the first offered type,
  ButtonRelease ending the gesture (FDK_EVENT_DRAG_END + as.drag,
  added to the public event enum). Two probes in the suite:
  dnd_probe (two windows, one process) and dnd_probe --own +
  dnd_peer (cross-process — the probe's own same-titled window had
  to be destroyed first; it shadowed the peer in the by-title
  lookup).
- Item 2 (b7b558b): the widget hooks — built-in drops (text onto
  entry/textedit/textview; image/png + text/uri-list onto the image
  widget; text/uri-list onto any entry = the file chooser's name
  field) and the drag-out (selection snapshotted at press because the
  entry's own press clears it; list rows too). fdk_widget_get_image
  added (public, additive). `dnd_widgets_probe` runs in the suite.

Partly done (item 3): wl_drag_start (the wl_data_source + start_drag
source half, dnd events wired) and wl_dnd_maybe_drop (the target
half: release-with-pending-offer = drop, pipe read, widget delivery)
are committed, but the mock 'dnd' scenario shows the client never
sends receive — the drop path stalls before the pipe. NOT in the
selftest. KNOWN-ISSUES.md #3 has the repro + suspects. The weston
run was not reached.

Not done, and why:
- Item 4 (PNG fixtures): no budget left after DnD.
- Item 5 (E: dbus-daemon, tray, portals): not started; the tray stubs
  from session 4 remain the honest state.
- Item 6 gaps: not started.

### Session 6 status

Done and test-verified:
- KNOWN-ISSUES #3 closed — the Wayland DnD TARGET side. Root cause was
  never in FDK: the mock compositor announced its drag data_offer
  with server object id 0xfffffff0, which violates libwayland's
  client object-map rules (wl_map_reserve_new -> ENOSPC, the
  connection dies mid-dispatch — proven by an LD_PRELOAD syscall
  trace and libwayland's own disassembly). The mock now allocates
  server ids sequentially from 0xff000000 as the spec requires.
  With a legal id FDK's drop path works as written: the release
  reads the offer through the pipe and delivers to the widget. The
  'dnd' mock scenario passes and is IN the suite.
- The tray's StatusNotifierItem client is real (src/tray.c): the
  toolkit's own raw-C D-Bus session client — connect, EXTERNAL auth
  (the uid cookie was one-char-per-byte "hex", rejected as
  non-ASCII; two digits per byte, the same latent bug fixed in
  notify.c), Hello, unique name, RegisterItem, the NewIcon/
  NewToolTip/NewStatus pushes, and Activate dispatched to the app's
  on_activate on the main thread through fdk__tray_pump (core.c's
  pump calls it). Three wire rules found the hard way against a live
  dbus-daemon: header fields are STRUCTs (each starts 8-aligned);
  variant signatures marshal as type 'g' (byte length, never a u32
  string); the SASL NEGOTIATE_UNIX_FD reply must be CONSUMED before
  BEGIN (the write length was off by one, truncating the \n — the
  daemon then answered the first binary message with an SASL error
  and killed the connection). Tests: a no-bus honest-failure probe
  AND a full E2E (a test-side fake watcher, tests/
  fake_sni_watcher.py, on a real dbus-daemon: register, then the
  watcher's Activate fires on_activate) — both in the suite.
- Corrupt-PNG fixtures (session 5's item 4): bad signature,
  truncated IDAT, wrong CRC, missing IEND, unknown critical chunk —
  the decoder must reject each cleanly (tests/gen_test_images.py
  generates them; the suite checks every rejection).


Not done, and why (honest):
- The X11 XEmbed tray protocol: deliberately not implemented — every
  modern desktop runs a StatusNotifierWatcher (the plasma XEmbed
  bridge serves both), one protocol in the toolkit is enough.
- The property SERVICE half of StatusNotifierItem (GetAll answers
  with the marshalled pixmap/tooltip values): the click path is done
  and verified; the shell's property polling is served through the
  New* signal pushes; a full property marshalling slice is future
  work.
- The file-chooser portal (E2): untouched; the FDK-drawn chooser
  answers everywhere, as the header states plainly.
- A weston run of the whole suite: not reached (Xvfb + the mock
  compositor remain the wired harnesses).


### Session 7 status (the tray property service + KNOWN.md)

Done and test-verified:
- The tray's property service is complete: GetAll answers the full
  a{sv} set (Category/Id/Title/ToolTip/Status/IconName + the
  IconPixmap a(iiay) big-endian ARGB), a single Get answers the
  variant, and the shells that poll properties at registration now
  see a real icon. The two final wire bugs, both found by replaying
  captured bytes against a live dbus-daemon: (1) variants built in
  a detached buffer lose their absolute alignment — the string u32
  lands misaligned and the daemon kills the connection (marshal
  everything inline into the caller's buffer); (2) this
  dbus-daemon does NOT auto-route a reply from reply_serial alone —
  the reply needs an explicit DESTINATION field, whose value is the
  call's SENDER (field code 7, not 6) recovered by walking the
  incoming call's header fields. The E2E (watcher queries GetAll +
  a single Get, then Activate fires on_activate) is in the suite.
- KNOWN.md created at the repo root as the permanent state file:
  the full done-inventory (every subsystem, the dependency rule,
  the wire rules, the test harness) and the honest gap list for the
  FDK "a missing API is a bug, not a limitation" release rule.
  PLAN.md removed (fully superseded).
- The stale "PARTIALLY IMPLEMENTED" DnD comment in fdk.h corrected
  to the real state: both Linux backends done and suite-covered,
  Windows runtime verification pending.

Not done, and why (honest):
- The six gaps in KNOWN.md (Windows completeness, darwin, CFF-OTF
  font loading, system theme, Wayland set_icon, the two
  protocol-owned Wayland ops) — none touched this session; Windows
  and darwin need toolchains/machines the sandbox lacks.


### Session 8 status (CFF fonts + system theme + Wayland icons)

Done and test-verified (suite green (see make check)):
- CFF (OTF) fonts load and rasterise. The Type 2 charstring decoder
  (cff.c) had two real bugs: (1) cs_ctx.ok gates the run loop and the
  memset in fdk__cff_outline left it false — no charstring ever
  executed, every glyph came out empty; (2) the operand stack was
  per-call, so callsubr never saw the caller's arguments (Type2
  semantics: the stack is shared across subroutines; the width
  allowance is consumed once by the top-level charstring only — a
  subr re-eating it desyncs every following operator). The suite runs
  tests/clients/cff_probe over all 35 urw-base35 .otf faces and asserts
  non-empty rasterisation.
- fdk_system_theme_get: the X11 route reads the root window's
  _NET_WM_COLOR_SCHEME ("prefer-dark"/"prefer-light" → FDK_THEME_DARK/
  LIGHT, else the honest UNKNOWN with fdk_last_error). E2E in
  suite_x11 plants the atom through Xlib (the sandbox has no xprop)
  and asserts dark/light/unknown.
- Wayland fdk_window_set_icon: xdg_toplevel_icon_v1 (manager bound
  from the registry, create_icon, a one-shot shm pool per icon — the
  buffer must outlive the icon and stay unmodified — add_buffer with
  scale, set_icon on the manager with the toplevel + icon). The
  mock grew the protocol (icon manager + icon object + the pixel
  verification) and two scenarios: "icon" (the full round trip, all
  four quadrant pixels checked) and "icon-none" (no manager
  advertised → the honest failure names the protocol). Both in the
  suite.

Not done, and why (honest): Windows completeness and the darwin
backend still need toolchains/machines this sandbox lacks (gap 1
and 2 in KNOWN.md — unchanged). The D-Bus appearance-portal fallback
for the theme (for desktops that set no X11 atom) was left out: the
XSETTINGS blob parser and the portal call are real work for a
desktop that the sandbox cannot verify — the honest UNKNOWN stands
until a live desktop can drive it.


### Session 9 status (Windows window_ext + the cross-compile gate)

Done and verified (suite green (see make check) locally + the new gate):
- The whole library cross-compiles clean under mingw-w64
  `-Wall -Wextra -Werror` for `_WIN32`. tests/check_win32.sh is the
  gate: it builds the library and links Windows-capable examples with the mingw toolchain when
  one is present (skips honestly otherwise), runs as part of
  `make check`, and has its own CI step.
- Three real cross-compile bugs found by the first sweep, all fixed:
  tray.c included <poll.h>/sys/*.h unconditionally (now inside
  #ifndef _WIN32 with the implementation); platform_x11.c's and
  platform_wayland.c's D2 window_ext helper functions sat AFTER
  their backend guards' #else, referencing state that does not exist
  when the backend is compiled out — they compiled on Linux only
  because FDK_HAVE_X11/WAYLAND was always set.
- The Win32 window_ext surface (the D2 dispatch now reaches a real
  implementation instead of the honest fallback):
  * fullscreen: the monitor's rcMonitor frame + WS_POPUP style,
    restore frame remembered
  * min/max size: WM_GETMINMAXINFO answered from stored hints with
    the non-CSD frame chrome inflated into the limits; an
    already-violating window is pulled in immediately
  * transient: GWLP_HWNDPARENT (owner), NULL detaches
  * opacity: SetLayeredWindowAttributes LWA_ALPHA; 1.0 clears the
    layered style again
  * outputs: EnumDisplayMonitors in index order, one fdk_output per
    monitor (scale 1 — the per-monitor-DPI-aware route is future work)
  * set_icon: CreateIconIndirect (32-bpp ARGB color plane + mask),
    WM_SETICON ICON_BIG/ICON_SMALL, previous icons destroyed
  * set_position/get_position/always_on_top: SetWindowPos /
    GetWindowRect / HWND_TOPMOST
- window_ext.c dispatches all of these under #ifdef _WIN32 by
  backend_name "win32" — same pattern as the Wayland branches.

### Session 10 Windows implementation notes

These describe the cross-compiled code. Windows runtime verification is pending.

- Multi-format clipboard (D3): win32_clipboard_set_formats registers
  the mimes (text/plain→CF_UNICODETEXT, image/png→"PNG",
  text/uri-list and the rest through RegisterClipboardFormat), then
  promises them with SetClipboardData(NULL) — the delayed-render
  contract. WM_RENDERFORMAT on the message-only clipboard-owner
  window produces the bytes through fdk__clipboard_provide (the same
  provider entry X11 uses); WM_RENDERALLFORMATS keeps the clipboard
  alive at exit. win32_clipboard_get_format reads any format off the
  clipboard verbatim (GlobalSize-copy).
- Drag-and-drop (D3): the OLE route — an IDataObject (vtable in the
  documented order: QI/AddRef/Release, GetData/GetDataHere/
  QueryGetData/GetCanonicalFormatEtc/SetData/EnumFormatEtc/DAdvise/
  DUnadvise/EnumDAdvise) whose GetData maps the requested clipboard
  format back to the registered mime and renders through the provider;
  a minimal IDropSource (DRAGDROP_S_USEDEFAULTCURSORS feedback, the
  button release drops, escape cancels); DoDragDrop runs on a worker
  thread with COINIT_APARTMENTTHREADED so its modal loop never blocks
  the app's message loop. dnd.c's contract needed no change: the
  payload is already registered through fdk_clipboard_set_formats.
- Tray: tray.c's _WIN32 branch is now the Shell_NotifyIcon bridge
  (the old honest NULL stub is gone): a message-only sink window
  registered with its own WndClass, NOTIFYICONDATAW with NIF_MESSAGE
  (WM_APP callback), NIF_ICON (HICON built from the canvas ARGB —
  nearest-neighbour into the 64x64 shell slot, the CreateIconIndirect
  route) and NIF_TIP; WM_LBUTTONUP in the callback fires on_activate;
  set_icon swaps the HICON through NIM_MODIFY; destroy NIM_DELETEs and
  frees.

Honest limits (unchanged in kind): compile-verified only — no Windows
machine exists in this sandbox. The KNOWN.md refinement list names
exactly what to check when one appears: run the suite, the drag
cursor/feedback corner cases, Explorer's NOTIFYICON_VERSION_4 context
menu quirks.

### Session 11 status (the code audit + the object system core)

Code-against-roadmap audit (this session, before any change):
- Every checked Phase 0 and Phase 1 claim was verified in the tree
  and holds: `docs/abi.md`, the layout-manager API, the custom
  assign hook, `tests/custom_layout_regression.c`, the P1 selftest
  scenario, `tests/model_regression.c` (the 1,000-submission FIFO
  check), the custom meter `--test` mode in
  `tests/desktop_apps.sh`, the last-error convention. The open
  Phase 0 items are still genuinely open (the `xcursor_parse`
  chunk-header read before the bounds check is real, the fuzzer
  has no cursor seeds, `fdk_widget_table_add_column` stores the
  first reallocation before the second with no failure tests).
- One drift found and fixed: the last sessions grew
  `include/fdk/fdk.h` without renumbering, so the
  `docs/api-reference.md` links below the new API had drifted (the
  tail links sat 68 lines off). All 350 fdk.h links are
  re-resolved against the real header now (349 moved, one was
  already right), and the object-system declarations are indexed.

Done and verified (regression + selftest scenario green in
`make check`, the regression also green under ASan+UBSan+LSan in a
fully sanitized build):
- The object system core, as recorded in the Phase 1 table above:
  runtime type registration (classes and interfaces, the
  copy-everything descriptor, duplicate-name identity, the chain
  and interface count guards), the frozen one-pointer `fdk_object`
  header with the private area appended after the subclass fields,
  checked casts, class-area and interface-vtable queries
  (most-derived implementation wins), atomic refcounts,
  resurrection from destroy notifications, parent ownership with
  re-parenting and cycle refusal, per-object data with destroy
  callbacks, thread-safe weak handles, and the destruction
  sequence in its documented order.
- The signal layer: connection-order delivery, GTK detail syntax,
  per-object never-reused ids, nestable block/unblock,
  disconnection during delivery, connections added during an
  emission not firing for it, nested emission, and the emission
  guard — a handler unref'ing the sender still lets the remaining
  handlers receive it, with the deferred-disposal path exercised
  by a deliberately unbalanced second unref in the regression.
  Scoped connections group senders across objects through weak
  handles and prune dead entries.
- Two implementation bugs the test caught on the way (both fixed):
  the weak-clear loop nulled `w->next` while iterating it (only
  the first weak handle of an object was ever cleared), and
  `fdk_type_register` stored the caller's `implements` array
  pointer instead of copying it — ASan flagged the stack
  compound literal.
- Docs: fdk.h contract comments, docs/abi.md §6 (frozen headers,
  class layout, registration rules, the destruction order as a
  breaking-change boundary), the api-guide task section and the
  api-reference index entries.

Honest limits: the GL suite's three Xvfb failures in this sandbox
are environmental (no GPU — `gpu: unavailable — CPU present path`;
the same tests pass where GLX exists, as in the audit baseline
runs), mingw-w64 is absent here so the win32 gate skipped honestly,
and nothing in the object system is Windows-runtime-verified. The
widget tree still uses its own handler structs — the retrofit onto
`fdk_object` waits for the values/bindings layer. No GPU, physical
display, screen reader or Windows machine was available for this
session's checks.

### Session 12 status (values, properties, bindings)

Session 11's follow-up, the second Lifetimes bullet: the typed-value
layer is shipped as recorded in the Phase 1 table above.

Done and verified (regression + the selftest's property suite green
in `make check`; the regression also green under ASan+UBSan+LSan in
a fully sanitized build):
- fdk_value: the variant with deep copy/clear, equality, honest
  as_bool/as_int/as_double conversions and round-trip-safe
  serialization (as_string/parse; OBJECT never parses, its printed
  form is informational).
- The property registry on types: install before the first instance
  (refused after, including through subtypes — the per-instance
  storage is sized at creation), names unique along the chain,
  canonical root-first indexing, deep-copied defaults (NONE = the
  zero default, an owned "" for strings), explicit READ/WRITE
  flags, the validate hook (clamp or reject).
- Writes: type check (an OBJECT property also accepts NONE,
  clearing it), equal-write no-op, "notify::name" emissions riding
  on the signal layer's detail rule, freeze/thaw grouped
  notifications (first-change order, one notify per property with
  the final value, nesting, honest unbalanced thaw).
- Bindings: fdk_binding objects holding NO endpoint references —
  destroy notifications plus "notify::prop" detail connections (an
  unrelated property change never syncs), the initial sync at
  creation, transforms that may decline, far-side validation
  dropping the update, bidirectional sync with the busy-flag
  ping-pong guard, endpoint-death auto-unbind, unbind dropping the
  internal self-reference (an inert binding would otherwise never
  release it — LSan caught exactly that), and the reference
  accounting verified by finalize counters in both orders
  (endpoint dies first / application unrefs first).
- Two teardown reentrancy holes fixed in object.c along the way:
  the destruction-notification list is now snapshotted and each
  callback re-checked against the live list (a handler may remove
  others — bindings do exactly that at endpoint death), and the
  per-object data list is snapshot-drained with re-added entries
  drained in turn (bounded); a data destroy callback that calls
  set_data again was a use-after-free before.
- Docs: fdk.h contract comments, docs/abi.md §6.4 (the frozen
  fdk_value layout, the versioned property descriptor, the notify
  detail rule), api-guide task 12, the api-reference index (all
  388 fdk.h links re-resolved after the header growth, plus 28
  new entries), KNOWN.md, README.

Honest limits: unchanged in kind from session 11 — the GL suite
still fails without a GPU here, mingw-w64 is absent (the win32
gate skips honestly), and nothing in this layer is
Windows-runtime-verified. Expressions, queued calls, the main
context, the application object, the models and the widget retrofit
remain open; the widget retrofit now has everything it needs from
the values/bindings side to start.

</details>
