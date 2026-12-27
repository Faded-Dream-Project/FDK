/* platform_darwin.c — Phase 9: the macOS backend skeleton.
 *
 * Status: **skeleton only — never compiled, never run** (no macOS
 * exists in this development sandbox; per Roadmap.md Phase 9 is
 * planned last). It exists so the shape of the work is visible and
 * the build files can reference it; every function returns failure
 * until the AppKit layer lands.
 *
 * A real macOS backend needs Objective-C for AppKit (NSWindow,
 * NSTextView, the event stream, the pasteboard). The plan, written
 * down so it survives:
 *
 *   1. `src/platform_darwin.m` — an ObjC translation unit compiled
 *      only on __APPLE__ with -x objective-c: NSApplication as the
 *      event pump, one NSWindow per fdk_window with a flipped
 *      NSView whose drawRect blits the canvas (the same
 *      top-down-ARGB DIB trick works over a CGImage with
 *      CGDataProviderCreateDirect — no copy), the NSEvent stream
 *      translated to FDK events (the same contract as the X11/Win32
 *      backends: pointer, keyboard with the modifiers in
 *      as.key.mods, text through the IME route).
 *   2. The CSD chrome (deco.c) works unchanged as on Windows — the
 *      chrome paints into the canvas and the drag/resize moves the
 *      NSWindow frame; the standard title bar is opt-out via
 *      NSWindowStyleMaskBorderless + the CSD path.
 *   3. Clipboard over NSPasteboard (UTF-8 strings).
 *   4. The GPU path through CGL/EGL-on-MoltenVK later (Phase 6's
 *      "widest possible hardware" rule: Metal stays out until the
 *      CPU path is proven).
 *   5. The app bundle: Info.plist + the icon, `make darwin` in a
 *      Makefile.darwin mirroring Makefile.mingw.
 *
 * The window-ops contract this must implement (see fdk_internal.h's
 * fdk_backend) is exactly platform_win32.c's — read that file as the
 * working example.
 */

#if defined(__APPLE__) || defined(FDK_TEST_DARWIN)

#include "fdk_internal.h"

static int darwin_init(void)
{
    fdk__set_error("darwin: the AppKit backend is not implemented yet "
                   "(Phase 9 skeleton)");
    return -1;
}

static bool darwin_supports(int cap)
{
    (void)cap;
    return false;
}

static const fdk_backend darwin_backend = {
    .name = "darwin",
    .init = darwin_init,
    .supports = darwin_supports,
    .shutdown = NULL,
    .window_create = NULL,
    .window_destroy = NULL,
    .window_set_title = NULL,
    .window_set_cursor = NULL,
    .present = NULL,
};

const fdk_backend *fdk__darwin_backend(void)
{
    return &darwin_backend;
}

#endif /* __APPLE__ */
