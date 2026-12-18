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
| B0 Design tokens, themes, portal, XSETTINGS | NOT STARTED | Require contrast, settings precedence and live-update tests. |
| B1 Coverage, gradients, shadows, clips, images | NOT STARTED | Require analytic coverage, energy, endpoint and CPU/GPU pixel comparisons. |
| B1 Damage, text, colour glyphs and markup | NOT STARTED | Require idle-present counts, glyph fixtures and markup tests. |
| B2 Scaling | NOT STARTED | Require live X11 changes and fractional Wayland sharpness measurements. |
| B3 Clock, motion, keyboard and gestures | NOT STARTED | Require cadence, interruption, reduced motion, focus and synthetic gesture checks. |
| B4 Chrome, menus and popups | NOT STARTED | Require geometry, input regions, edge placement and dismissal tests. |
| B5 Controls, editing, symbols | NOT STARTED | Require state images, keyboard and IME sequences and icon parser tests. |
| B5 AT-SPI bridge | NOT STARTED | Require a fake registry and interface tests. No screen reader tested. |
| B6 Showcase applications | NOT STARTED | Require deterministic light and dark screenshots for each app. |
| B7 Goldens, timing and performance gates | NOT STARTED | Require reviewed images, difference statistics, cadence and paired CPU benchmarks. |
| B8 Guides and scaffolding | NOT STARTED | Require building the generated project against an installed prefix. |
| C xcb migration | NOT STARTED | Keep Xlib until the complete X11, golden and sanitizer suites establish parity on both font configurations. Verify dependencies with `readelf -d build/libfdk.so`. |

No macOS, real Windows, physical GPU driver, desktop Wayland compositor or
screen-reader validation was performed for this work. Xvfb and the Wayland
mock exercise different paths from a desktop session.
