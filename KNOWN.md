# KNOWN.md — the FDK state file

This is the working memory for anyone (human or agent) touching this
repo. It exists so that nothing already built is searched for again,
re-implemented, or accidentally re-added — and so the honest gaps are
impossible to miss. **The FDK rule: if the toolkit is missing an API
an app needs, that is a BUG, not a limitation.** The first release
must be 100% working, so every gap below is a to-do, never a "won't
do".

Last full `make check`: **140 passed, 0 failed** (plus the Win32
cross-compile gate: every src/*.c builds clean under mingw-w64
`-Wall -Wextra -Werror` — tests/check_win32.sh, run by `make check`
when a toolchain is present, and by CI).

## The dependency rule (the project's law)

The whitelist stays: **xcb, libwayland-client, and the mesa/NVIDIA
GL/EGL drivers only.** Everything else is implemented inside the
toolkit, in raw C:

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
- Font stack: TrueType + CFF parsing, glyph rasterisation, optional
  HarfBuzz shaping (hbshape.c — dlopen'd, graceful without it).
- X11 via Xlib/libX11 (the xcb port is a pending owner decision); Wayland via libwayland-client only (the protocol
  is marshalled by hand in platform_wayland.c/wayland_client.h —
  including the xdg_toplevel_icon_v1 tables for window icons).

## What is DONE and verified (do NOT re-implement)

### Core / windowing
- init/shutdown, event loop, keymap, hotkeys; the public event enum
  (core.c, event.c, keymap.c)
- X11 backend (platform_x11.c): windows, CSD chrome (deco.c, drag.c),
  GLX/EGL, XInput2, clipboard + PRIMARY with all the format targets
  (clipboard.c, clipboard_formats.c: PNG/TARGETS/INCR/URI list),
  cursor themes rendered by hand (cursor.c), EWMH fullscreen/above/
  opacity/icon/min/max/transient, multi-monitor outputs (window_ext.c),
  and the system theme through the root's _NET_WM_COLOR_SCHEME
  (fdk_system_theme_get: prefer-dark/prefer-light → FDK_THEME_DARK/
  LIGHT; the unknown case is honest)
- Wayland backend (platform_wayland.c): xdg-shell, wl_shm + EGL,
  wl_seat pointer/keyboard, data-device clipboard, wl_output,
  cursor-shape, outputs, and window icons through
  xdg_toplevel_icon_v1 (one-shot shm pool + add_buffer + set_icon;
  the honest failure when the compositor lacks the protocol)
- Windows backend (platform_win32.c, 771 lines): GDI window + paint,
  clipboard text, CSD drag; compiled with Makefile.mingw
  (never compiled here — no mingw in the sandbox)

### Rendering
- CPU software rasteriser with SIMD (simd.c), GPU path (gl_backend.c)
  with thread fence; render.c's draw/fill/stroke set, damage tracking
- Fonts: rasterised glyphs with subpixel modes, grid-fit, UTF-8/BMP
  text, 26.6 fixed-point variants, HarfBuzz shaping, bidi + UCD tables
  (ucd.c, ucd_tables.h, i18n.c), compose/dead-key input (compose.c);
  CFF (OTF) faces load and rasterise — the Type 2 charstring decoder
  (cff.c) with the SHARED operand stack (subrs see the caller's
  stack; the width allowance is consumed once, top-level only) and
  the ok-flag that gates the run loop; verified on all 35
  urw-base35 faces in the suite
- Images: PNG (all colour types/depths, interlace, dynamic Huffman
  blocks; corrupt inputs rejected cleanly — the generator emits five
  corrupt fixtures and the suite asserts all five rejections), BMP,
  PPM, TGA, save (PPM), PNG encoder round-trip exact

### Widgets (widget.c, widget_*.c — 34 kinds, all in the suite)
container, button, label, entry, textedit, textview, list, table
(sortable columns), tree, tabs (+overflow scroll), combo, checkbox,
radio (+groups), switch, slider, spin, progress (+indeterminate),
spinner, scrollbar, separator, statusbar, menubar (+context menus),
toolbar, image, link, calendar, expander, groupbox, flow, split,
overlay. Layout engine + themes + a11y outline traversal
(a11y_outline.c).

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

## The test harness

- `make check` runs tests/selftest.py: 136 checks over the unit
  tests (canvas/foundation/glyph/hbshape/compose/keymap/i18n/ucd/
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

Priority order for the next sessions:

1. **Windows runtime verification** — everything is now
   implemented and compile-verified under mingw-w64 `-Werror`
   (tests/check_win32.sh): the D2 window_ext surface (session 9),
   and as of session 10 the multi-format clipboard (registered
   formats + WM_RENDERFORMAT delayed render), drag-and-drop (an
   IDataObject served from the clipboard provider through
   DoDragDrop on a dedicated COM thread), and the tray
   (Shell_NotifyIcon with a message-only sink window; the click
   fires on_activate). Nothing RUNS on Windows here: no machine
   exists in this sandbox, so the behaviour is per the documented
   Win32/OLE semantics, not test-observed. The remaining honest
   refinement list for a Windows machine: run the suite, check the
   drag cursor/feedback corner cases, and the tray's Explorer
   quirks (NIM_SETVERSION's NOTIFYICON_VERSION_4 context menus).
2. **macOS backend** — platform_darwin.c is a 65-line skeleton by
   design (Phase 9, last): every function returns a failure with
   fdk_last_error(). The header comment contains the full plan
   (AppKit, NSView blits, NSPasteboard, bundle). Needs a macOS
   machine; nothing can be verified in this sandbox.
3. **Wayland unparameterised ops** — set_position/always_on_top are
   honest failures by protocol design (the compositor owns them);
   documented as such in fdk.h — not a bug, a Wayland property. Left
   in this list so nobody "fixes" what cannot be fixed.

Closed in session 8 (for the record): CFF/OTF font loading (the
Type 2 decoder's ok-flag and shared-stack bugs), fdk_system_theme_get
(X11 _NET_WM_COLOR_SCHEME), and Wayland set_icon (xdg_toplevel_icon_v1
with the honest fallback). All three are in the DONE inventory above
and suite-covered.

Session 10: the last three Windows surface gaps closed in code —
the multi-format clipboard (well-known mimes map to CF ids, the rest
RegisterClipboardFormat; the payloads render on WM_RENDERFORMAT/
WM_RENDERALLFORMATS through fdk__clipboard_provide, the same
provider path the X11 backend serves its own offers through),
drag-and-drop (the OLE route: an IDataObject whose GetData calls the
provider, a minimal IDropSource, DoDragDrop on a worker thread so the
modal loop never freezes the app's windows), and the tray (the
Shell_NotifyIcon bridge in tray.c's _WIN32 branch replacing the old
NULL stub). All compile-verified: the mingw sweep is 0 errors over
src/, and `make check` stays 140/0.

Session 9: the Windows backend's window_ext surface implemented
(fullscreen via the monitor's rcMonitor + WS_POPUP, min/max size
through WM_GETMINMAXINFO with the chrome-inflated limits, transient
through GWLP_HWNDPARENT, opacity through SetLayeredWindowAttributes
LWA_ALPHA, outputs through EnumDisplayMonitors, set_icon through
CreateIconIndirect + WM_SETICON ICON_BIG/SMALL with ownership
tracking, position/on-top through SetWindowPos) — and the whole
library now cross-compiles clean under mingw-w64 -Werror
(tests/check_win32.sh; three real cross-compile bugs fixed on the
way: tray.c's unix includes, and the D2 helper tails of
platform_x11.c/platform_wayland.c sitting outside their guards).

Nothing else is stubbed: the sweep (TODO/FIXME/not-implemented/\
honest-failure greps over src/ and include/) is clean apart from the
three items above. KNOWN-ISSUES.md keeps the resolved debugging history
(the four numbered issues, all closed); PLAN.md was removed in favour
of this file — everything it tracked is either in the DONE list or in
the gaps above.

## State notes (updated after the Phase 1-8 hardening pass)

- **Windows**: BUILDS and LINKS through mingw-w64 (all 50
  Windows-capable examples, -Werror) and CI enforces it - but it has
  NOT been run on a real Windows machine. Treat it as "builds,
  untested at runtime".
- **X11 backend**: implemented with Xlib (libX11), not xcb. The
  xcb-only port is a pending decision (two options with effort
  estimates were presented to the owner).
- **wayland font_browser scroll gutter check**: a report of 4 dirty
  pixels at x=450 y=281..283 on another machine could NOT be
  reproduced (the scenario pins its font set; the suite passes here).
  The mock now prints diagnostic column info when it fails - if it
  reproduces for you, open an issue with that output.
- **Version**: ONE source of truth - fdk.h (FDK_VERSION_*), 0.3.0;
  SONAME, fdk.pc and README derive from it.
