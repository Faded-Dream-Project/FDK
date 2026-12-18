# Verification status

Run `make check` for current results. The table distinguishes local checks
from release gates. A green build alone cannot establish visual parity.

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
| B1 Text, colour glyphs and markup | NOT STARTED | Require glyph fixtures, selection and markup tests. |
| B2 Scaling | NOT STARTED | Require live X11 changes and fractional Wayland sharpness measurements. |
| B3 Clock, motion, keyboard and gestures | NOT STARTED | Require cadence, interruption, reduced motion, focus and synthetic gesture checks. |
| B4 Chrome, menus and popups | NOT STARTED | Require geometry, input regions, edge placement and dismissal tests. |
| B5 Controls, editing, symbols | NOT STARTED | Require state images, keyboard and IME sequences and icon parser tests. |
| B5 AT-SPI bridge | NOT STARTED | Require a fake registry and interface tests. No screen reader tested. |
| B6 Showcase applications | NOT STARTED | Require deterministic light and dark screenshots for each app. |
| B7 CPU performance | DONE+VERIFIED | [Paired CPU comparison](performance.md) using `tools/compare_cpu.py` for the design and initial renderer slices. Repeat for each subsequent slice. |
| B7 Parser fuzzing | PARTIAL | `make fuzz` includes theme files, XSETTINGS, portal signals and replies. Icon, markup and AT-SPI parsers remain outstanding. |
| B7 Goldens and pacing | NOT STARTED | Require reviewed images, difference statistics and a cadence test. |
| B8 Guides and scaffolding | NOT STARTED | Require building the generated project against an installed prefix. |
| C xcb migration | NOT STARTED | Keep Xlib until the complete X11, golden and sanitizer suites establish parity on both font configurations. Verify dependencies with `readelf -d build/libfdk.so`. |

No macOS, real Windows, physical GPU driver, desktop Wayland compositor or
screen-reader validation was performed for this work. Xvfb and the Wayland
mock exercise different paths from a desktop session.
