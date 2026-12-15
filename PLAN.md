# PLAN.md — FDK session 6

The rule that governs every line below: FDK stays ONE plain-C library
whose only dependencies are the platform's own display-server client
libraries (`libX11` / `libwayland-client`, the latter runtime-loaded),
plus the GPU present path (GLX/EGL via the vendor driver stack —
libGL/libEGL, which is what "mesa / nvidia" resolve to at runtime).
Everything else is built inside the toolkit. No new external
dependency, ever: whatever the feature needs, the toolkit does itself.

## Where the tree stands (session 6 start)

Phases 1–7 shipped and test-verified (session 5 final: 132 passed,
0 failed): windows on X11 + Wayland with CSD, the CPU 2D renderer,
the full text stack (TrueType/OpenType rasterizer, shaping, bidi),
the widget set (entry/textedit/list/tree/table/calendar/…), dialogs,
tabs with overflow, i18n + IME, clipboard formats + primary, PNG
encode/decode, X11 XDND v5 end-to-end, the Wayland DnD source, and
the widget DnD hooks.

## Session 6 — done items

1. **KNOWN-ISSUES #3 closed: the Wayland DnD target side.**
   Root cause (by wire trace + LD_PRELOAD syscall tracing + reading
   libwayland's own demarshal path): the MOCK compositor announced
   its drag `data_offer` with object id `0xfffffff0`. libwayland's
   client object-map rejects that id inside `wl_map_reserve_new`
   (`wl_connection.c` demarshal → NEW_ID argument) with `ENOSPC`,
   which `wl_display_dispatch` surfaces as a fatal connection
   error — the "stall before the pipe read" was the connection dying
   mid-dispatch, before any FDK drop code could run. Fix: the mock
   now allocates server-side object ids sequentially from
   `0xff000000` (as the Wayland spec requires — `wl_map_reserve_new`
   only accepts strictly sequential server ids). With a legal id the
   FDK target path works as written: `wl_dnd_maybe_drop` sends
   `wl_data_offer.receive`, reads the pipe, delivers to the widget.
   The `dnd` mock scenario passes all four assertions and is now IN
   the selftest suite. Suite: **133 passed, 0 failed**.

2. **The menubar widget (FDK_W_MENUBAR) — verified complete.** The
   Phase 7 "scoped remainder" turned out already shipped:
   src/widget_menu.c implements the bar, mnemonics, check/radio/
   submenu items, the standalone context menu; examples/menu_probe.c
   drives click-open, hover, keyboard walk, Alt+F mnemonic, letter
   jump, check toggle and submenu fire — five assertions in the
   suite, all green before this session and re-verified now.

3. **The tray (StatusNotifierItem) — DONE.** src/tray.c runs the real
   protocol over the toolkit's own raw-C D-Bus session client:
   connect, EXTERNAL auth, Hello, unique name, RegisterItem, the
   NewIcon/NewToolTip/NewStatus signal pushes, and Activate dispatched
   to the app's on_activate on the main thread (fdk__tray_pump, called
   from core.c's pump). Verified end to end against a live dbus-daemon
   with a test-side fake watcher (tests/fake_sni_watcher.py): the
   watcher registers the item and its Activate fires on_activate.
   Both the no-bus honest failure and the E2E are in the suite. The
   wire rules found on the way also fixed the same latent bugs in
   notify.c's D-Bus client (the EXTERNAL uid cookie encoding; 'g'
   signatures). Remaining future slice: the property-service half
   (GetAll answers with the marshalled pixmap/tooltip) — the signal
   pushes carry the shell today. The X11 XEmbed tray stays out by
   design (every modern desktop serves the D-Bus watcher).

4. **Corrupt-PNG fixtures (session 5's item 4) — DONE.** The
   generator emits a bad signature, a truncated IDAT, a wrong CRC,
   a missing IEND and an unknown critical chunk; the suite asserts
   the decoder rejects all five cleanly.

## Session 6 — remaining items (next session's PLAN)

- PNG test fixtures (session 5's item 4): a checked-in corpus of
  PNGs (all colour types, interlaced, large, truncated) that the
  decoder test iterates. Currently the round-trip test only covers
  images FDK itself encoded.
- The file-chooser portal (freedesktop `org.freedesktop.portal`
  FileChooser interface over the same D-Bus client), with the
  FDK-drawn chooser as the no-bus fallback.
- The session-4 "item 4 gaps": clipboard watch (Wayland
  `wl_data_device.selection` arriving from OTHER clients), cursor
  confine, request-attention, IME state exposure.
- A weston run of the whole suite against a REAL compositor (the
  mock + Xvfb runs are the only ones wired into `make check`).

## Non-goals restated

- No C++, no glib/Qt/ICU/HarfBuzz-required/fontconfig-required.
- No Vulkan requirement. GLX/EGL stays the GPU baseline.
- No new dependency of any kind: xcb (if the X11 socket work ever
  happens it goes in at 2.0 as a replacement for libX11, not an
  addition), wayland, mesa/nvidia GL — that is the complete list.
