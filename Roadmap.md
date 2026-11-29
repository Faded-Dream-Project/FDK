# FDK Roadmap

FDK is built to be a complete replacement for GTK and Qt — windows, input,
2D rendering, text, widgets, i18n, CPU and GPU acceleration, and the
application-level APIs needed to build complex apps — as **one raw C
library** that sustains itself without dragging a hundred dependencies into
your project. Windows and macOS are planned **last**: Linux/X11 and
Wayland come first, and every phase lands on a green `make check`.

## Guiding principles (apply to every phase)

1. **Raw C only, no C++.** All of FDK, including all backends, is C11. A C
   ABI is the only ABI worth keeping stable for decades.
2. **One library, minimal dependencies.** FDK itself must keep running with
   at most the platform's display-server client library (X11: `libX11`;
   Wayland: none — the wire protocol is implemented inside FDK). Anything
   that would normally be a third-party dependency — font parsing, keymaps,
   Unicode tables, text shaping — is built into FDK as raw C code instead.
3. **No bundled fonts, ever.** FDK ships no fonts. It renders text with the
   fonts already installed on the user's system, discovered on its own
   (standard system font directories, `XDG_DATA_DIRS`, environment override).
   If `fontconfig` happens to be installed FDK may *optionally* consult it,
   but it is never required.
4. **Every app is an example.** Each feature lands together with a runnable
   program in `examples/`. FDK's own future tools (inspectors, font browser,
   theme editor) are developed as examples first.
5. **A phase is done when:** everything compiles clean with
   `-Wall -Wextra -Werror`, `make check` is green (X11 under Xvfb, Wayland
   against the `tests/mock_compositor.py` conformance harness), the docs are
   updated, and the new capability has its example. No phase ships half a
   feature.

---

## Phase 1 — Foundation ✅ (shipped)

**Goal:** FDK displays a window and renders something by itself, on X11 and
Wayland, with zero or one dependency.

- [x] Core: `fdk_init`/`fdk_shutdown`, platform auto-detection (`WAYLAND_DISPLAY`,
      else X11; `FDK_BACKEND` override)
- [x] Windows: create, show, title, app-id, min-size, resizable flag, close,
      resize, `should_close`
- [x] CPU 2D renderer on an ARGB8888 canvas: clear, fill_rect, draw_rect,
      draw_line (Bresenham), draw_circle, fill_circle, alpha blending,
      clip rect — all pure C, no system graphics calls
- [x] Unified events: close, resize, expose, pointer motion, pointer buttons,
      keys (keycode → FDK symbol + codepoint) — one struct, both backends
- [x] X11 backend over `libX11`: XImage sharing the canvas memory, configure/
      expose handling, WM_DELETE_WINDOW, keyboard via `XLookupString`
- [x] Wayland backend with **no libwayland**: raw wire protocol client
      (registry, binds, xdg-shell toplevel, wl_shm double buffering,
      frame callbacks, seat pointer/keyboard, ping/pong), byte-verified
      against reference libwayland (`tools/wire_check.py`)
- [x] `examples/`: `hello_window`, `draw_primitives`, `anim_bounce`,
      `events_probe` — every app is an example
- [x] Self-tests: `make check` — pixel-verified rendering under Xvfb; mock
      Wayland compositor verifies the protocol, the pixels, ping/pong,
      resize, frame callbacks and clean close
- [x] Semi-open license (FDK-SOL v1.0): half open (all apps free, including
      commercial), half proprietary (name, attribution removal, derived
      toolkits need permission)

**Known Phase-1 limits (by design, fixed in later phases):** no text drawing
yet; Wayland keyboard uses the built-in base US evdev table (full keymaps and
modifiers arrive with Phase 2); single-threaded; no GPU path; damage is
full-window.

**Verified (2026-11-29):** builds clean with gcc 14 / clang-class strictness
(`-Wall -Wextra -Werror`, C11); `make check` green 9/9 — canvas unit test,
X11 examples under Xvfb with point-by-point pixel verification and a
simulated 60-step animation, X11 resize + WM_DELETE_WINDOW close, Wayland
protocol + pixels conformance against `tests/mock_compositor.py`; the raw
wire encoder is byte-compared against reference libwayland
(`tools/wire_check.py`).

## Phase 2 — Text, fonts, input

**Goal:** real text rendering with the user's system fonts, no new dependencies.

- [ ] Built-in TrueType/OpenType rasterizer in raw C (glyf outlines, gray
      antialiasing, embedded bitmaps when present) — no FreeType
- [ ] System font discovery (no fontconfig required): standard dirs,
      `XDG_DATA_DIRS`, `FDK_FONT_PATH` override; optional fontconfig use if
      installed (dlopen, never linked)
- [ ] Text API: draw text, measure text, font enumeration, font fallback
- [ ] Built-in keymap compiler: load real XKB keymaps, modifiers, dead keys
      — no libxkbcommon
- [ ] Clipboard (v1): copy/paste UTF-8 text on X11 and Wayland
- [ ] Cursor shapes from system cursor themes
- Examples: `text_hello`, `font_browser`, `keymap_probe`, `clipboard_demo`

## Phase 3 — Widget system

**Goal:** the first real applications become comfortable.

- [ ] Retained widget tree with damage-driven redraw
- [ ] Layout engine: stacks, boxes, grids, insets, alignment
- [ ] Core widgets: button, label, entry (with IME-ready editor), checkbox,
      radio, list, menu, scrollbar, text view
- [ ] Theming: a default clean theme, theme description format
- [ ] DPI / fractional scaling, per-monitor scale on Wayland
- Examples: `widget_gallery`, `calculator`, `theme_preview`

## Phase 4 — i18n and accessibility

**Goal:** FDK apps are world-ready without ICU.

- [ ] Full Unicode in-tree (embedded tables, normalization, case mapping)
- [ ] BiDi and complex text layout (built-in shaper: Arabic, Indic basics;
      HarfBuzz optional via dlopen, never required)
- [ ] Message catalogs and plural rules (`.fdkmo` format)
- [ ] IME on Wayland (text-input protocol) and X11
- [ ] Accessibility bridge (AT-SPI via optional dlopen; self-sufficient
      fallback: keyboard navigation everywhere)
- Examples: `bidi_sample`, `ime_test`, `a11y_outline`

## Phase 5 — CPU acceleration

**Goal:** the software path becomes a first-class fast path.

- [ ] SIMD blitters with runtime CPU dispatch (SSE2/AVX2/AVX-512/NEON),
      compiled from raw C intrinsics — no asm files
- [ ] Dirty-rectangle damage tracking through the whole stack
- [ ] Frame-callback-gated presentation (no over-render)
- [ ] Worker-thread render pipeline (optional; single-thread stays supported)
- Examples: `perf_flood` (renderer stress), `perf_anim`

## Phase 6 — GPU acceleration

**Goal:** same API, GPU speed.

- [ ] Vulkan 1.1+ render backend — no OpenGL, no EGL, no windowing extras
- [ ] Zero-copy swapchain presentation on X11 and Wayland
- [ ] GPU-resident canvas abstraction: apps keep the same 2D API
- [ ] Automatic GPU→CPU fallback if Vulkan is unavailable
- Examples: `gpu_hello`, `gpu_anim` (same code as CPU, flipped backend)

## Phase 7 — Application APIs (complex app building)

**Goal:** building a complex FDK app needs no second library.

- [ ] Foundation: dynamic strings, vectors, hashmaps, arenas, UTF-8 helpers
- [ ] Async: jobs, timers, a main-loop-integrated event system
- [ ] System integration: native file dialogs, notifications, app menus,
      system tray, URI opening — implemented per platform inside FDK
- [ ] Persistence: a tiny key-value store for app settings
- [ ] Packaging: flatpak/appimage-friendly metadata, install prefix rules
- Examples: `text_editor` (first real app: multi-tab, settings, file dialog),
      `image_viewer`, `file_manager`

## Phase 8 — Windows (planned late by design)

- [ ] Win32 windowing/input backend, GDI software path first
- [ ] Direct3D 11/12 GPU path (same canvas abstraction)
- [ ] Windows examples run unchanged from the Linux ones

## Phase 9 — macOS (planned last)

- [ ] Cocoa-less CoreGraphics/Metal backend via the C API
- [ ] Keyboard/IME bridging, retina scaling
- [ ] Full platform parity: every example runs on all three families

## Phase 10 — 1.0

- [ ] API freeze and stable ABI promise for `fdk/fdk.h`
- [ ] Language bindings on top of the C ABI
- [ ] Certified release builds, distribution packaging
- [ ] Documentation site generated from the same examples

## Explicit non-goals

- C++ — anywhere, in any form (bindings may exist, the toolkit stays C)
- Bundling fonts, icon themes or theme engines
- Pulling glib, Qt, Boost, ICU, HarfBuzz, FreeType, fontconfig or xkbcommon
  as *required* dependencies
- An OpenGL/EGL dependency for GPU work (Vulkan is the chosen path)
