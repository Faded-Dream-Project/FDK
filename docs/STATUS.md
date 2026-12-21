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
| B1 Render pipeline | PARTIAL | The new samplers use premultiplied intermediates. Existing canvas storage is straight ARGB. General stroke joins and caps, a standalone image blur and hardware GPU verification remain outstanding. |
| B1 Damage | PARTIAL | `tests/effects_check.py` counts buffer commits after repeated idle presents. Animated widget damage still needs its own checks. |
| B1 Text, colour glyphs and markup | PARTIAL | Noto Color Emoji pixel test and styled runs. No editable rich document model. |
| B2 Scaling | PARTIAL | XSETTINGS checks and output selection arithmetic. Mixed-DPI physical output and sharpness checks remain open. |
| B3 Clock, motion, keyboard and gestures | PARTIAL | Timer and reduced-motion tests, X11 layout changes and Weston repeat. Contact sequences use synthetic callbacks. |
| B4 Chrome, menus and popups | PARTIAL | Xvfb CSD interactions and selected menu ink in three palettes. Desktop edge placement and visual review remain open. |
| B5 Controls, editing, symbols | PARTIAL | Entry and textedit regressions, icon parser and pixel tests. XIM callbacks use simulated commits. |
| B5 AT-SPI bridge | PARTIAL | Private accessibility bus and registry with live queries, text and actions. Screen-reader and event coverage remain open. |
| B6 Showcase applications | PARTIAL | Three runnable apps with file and preference tests. No reviewed per-theme screenshots. |
| B7 CPU performance | DONE+VERIFIED | [Paired CPU comparison](performance.md) using `tools/compare_cpu.py` for the design and initial renderer slices. Repeat for each subsequent slice. |
| B7 Parser fuzzing | PARTIAL | `make fuzz` includes theme files, XSETTINGS, portal signals and replies. Icon, markup and AT-SPI parsers remain outstanding. |
| B7 Goldens and pacing | NOT STARTED | Require reviewed images, difference statistics and a cadence test. |
| B8 Guides and scaffolding | PARTIAL | [Guide](getting-started.md), [API index](api-reference.md) and installed prefix template build and launch. Detailed contracts still needed for some APIs. |
| C xcb migration | PARTIAL | Both X11 builds pass the 169 self-tests. Default shared library links xcb. XIM requires the Xlib build. |

Windows cross-linking, Xvfb, the Wayland mock and nested Weston cover
different paths. Native Windows and macOS, physical GPU drivers, mixed-DPI
monitors and a screen reader still need testing.
