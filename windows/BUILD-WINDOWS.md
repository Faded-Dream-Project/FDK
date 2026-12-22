# FDK on Windows (Phase 8)

Status: **in progress — implemented; the MinGW build path is now clean
under `-Werror`** (the async/gl no-threads warnings the first MinGW
attempt hit are fixed at the source: `src/async.c` guards
`enqueue`/`wake`/the wait deadline behind `FDK_HAVE_THREADS`,
`src/gl_backend.c` guards its GL loader behind the GLX/EGL backends —
and every core source was compiled in the exact `Makefile.mingw`
configuration: `-std=c17 -Wall -Wextra -Werror -O2
-fno-strict-aliasing -D_GNU_SOURCE`, no threads, no X11, no Wayland,
25/25 objects clean). This development sandbox still has no Windows
machine, so the runtime half is untested: everything below is the
exact build path; what works, what breaks, report back and it gets
fixed. The CSD drag on Win32 now shares the geometry with X11
(`src/drag.c`) and repaints live during an interactive resize.

## What is implemented

`src/platform_win32.c` — the Win32 backend, inside `#ifdef _WIN32` (an
empty translation unit everywhere else):

- Windows via `RegisterClass` / `CreateWindowW`, the message loop
  translated to FDK events: pointer (move, three buttons, wheel),
  keyboard (a VK→FDK_KEY table, `ToUnicode`-free text through
  `WM_CHAR`), window close/resize, the IME route through the same key
  event contract as X11/Wayland.
- Presentation: the canvas is the client rect, copied into a 32bpp
  top-down DIB section (the canvas' `A<<24|R<<16|G<<8|B` layout is the
  same byte order a `BI_RGB` DIB reads — no swizzle) and blitted with
  `SetDIBitsToDevice` — the whole canvas on resize, damaged rectangles
  only otherwise (the Phase 5 damage paths).
- Clipboard over `CF_UNICODETEXT`.
- The CSD chrome (deco.c) works unchanged: its press/motion hooks are
  wired in the window proc, and the chrome's drag/resize drives Win32
  directly with `SetCapture` + `SetWindowPos` — no window manager
  protocol needed, so the Openbox-class bugs cannot exist here.
- WM-decorated windows: `FDK_CSD=0` keeps `WS_OVERLAPPEDWINDOW` and
  the canvas is the client rect.

`fdk_platform` gains `FDK_PLATFORM_WIN32`; `fdk_init(FDK_PLATFORM_AUTO)`
prefers it on Windows.

## Building

MSYS2's mingw64 shell (or any mingw-w64 with make):

```
make -f Makefile.mingw          # library + all examples
build/windows/examples/hello_window.exe
build/windows/examples/csd_demo.exe --frames 300
build/windows/examples/text_editor.exe
```

Nothing else is linked: `gdi32`, `user32`, the C runtime.

## What is deliberately not there yet

- The GPU (Phase 6) path: no GLX/EGL on Windows; the OpenGL backend
  would come through WGL — scoped.
- The IME composition window (preedit display): text via `WM_CHAR`
  works; the in-window preedit decoration does not.
- Per-monitor DPI: windows open at 96 DPI and scale content through
  the widget layer's metric scale; `GetDpiForWindow` wiring is next.
- The self-test suite (`make check`): Xvfb/mock-compositor are
  POSIX-only; a Windows smoke test (a scripted example asserting
  pixels via a dump) is the first thing to add once an exe has run.

## Testing checklist (on a Windows machine)

1. `make -f Makefile.mingw` — expect zero warnings (`-Werror`).
2. `hello_window.exe` — the Phase 1 picture, ESC closes.
3. `csd_demo.exe` — drag the title bar, resize from every edge and
   corner, the buttons work (minimize/maximize/close).
4. `text_editor.exe` — type, open/save through the FDK dialog, the
   settings file lands in `%APPDATA%`.. (the settings store uses
   `XDG_CONFIG_HOME`/`HOME` — on Windows set one of them, or the store
   stays memory-only; wiring `%APPDATA%` is on the list).
5. With `FDK_GPU=1`, `hello_window.exe` must print "unavailable — CPU present path" (the
   WGL backend does not exist yet — that is the automatic fallback
   working).
