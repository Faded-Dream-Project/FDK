# FDK design specification

This document defines design targets. See [STATUS](STATUS.md) for implementation
and test coverage. The [GNOME styling guide](https://developer.gnome.org/hig/guidelines/ui-styling.html)
and [typography guide](https://developer.gnome.org/hig/guidelines/typography.html)
inform the restrained use of emphasis. All values below are FDK choices.

## Rhythm

Work in logical pixels. Use 4 between an icon and its caption, 8 inside
controls, 12 between related controls, 16 around cards and 24 between
sections. Use 6, 10 and 16 for control, card and window radii. Keep
interactive rows at least 32 high. Align labels on the text baseline.

| Text role | Size | Weight | Line height |
| --- | ---: | ---: | ---: |
| Caption | 13 | 400 | 18 |
| Body | 16 | 400 | 22 |
| Heading | 16 | 600 | 22 |
| Title | 22 | 700 | 28 |
| Display | 34 | 700 | 42 |

## Surfaces and emphasis

Reserve the accent for actions and focus. A view is the reading surface.
A card groups controls. A header separates navigation from the view. Text,
dim text, disabled text and status colours on those surfaces must reach
4.5 to 1 contrast. Focus indicators need 3 to 1. Choose black or white
accent text by relative luminance. Adjust the accent toward that foreground
only as far as legibility permits. Mix in linear sRGB for state changes.
Pair selection with the same foreground as the accent. High contrast uses
black surfaces and white text. No state should rely on hue alone.

| Elevation | Offset Y | Blur radius | Black opacity |
| --- | ---: | ---: | ---: |
| Inline | 0 | 0 | 0 |
| Card | 1 | 4 | 12% |
| Floating | 4 | 12 | 20% |
| Window | 10 | 28 | 28% |

## Motion

Use 100 ms for feedback, 150 for short reveals, 200 for rearrangement and
300 for major transitions. The cubic Bézier control points are (.2,0,0,1)
for standard motion, (0,0,0,1) for arrivals and (.4,0,1,1) for departures.
Reduced motion resolves directly to the target.

## Preferences

Resolve each preference separately. Explicit application settings take
precedence over environment overrides, then the
[Settings portal](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Settings.html),
then X11 desktop properties and [XSETTINGS](https://specifications.freedesktop.org/xsettings/latest/).
A missing preference falls through. A style change invalidates a whole
window once. Keep unchanged frames idle.

## Using the colour and metric tokens

Initialize a built-in palette with `fdk_design_init`. The available styles
are `FDK_STYLE_LIGHT`, `FDK_STYLE_DARK` and `FDK_STYLE_HIGH_CONTRAST`.
An accent of zero requests the built-in colour. The opaque colour
`FDK_RGB(0, 0, 0)` requests black. `fdk_theme` remains the widget-facing
subset. An explicit `fdk_widget_set_theme` pins that subset for the window.

```c
fdk_design style;
fdk_design_init(&style, FDK_STYLE_LIGHT, FDK_RGB(64, 128, 191));
fdk_widget_set_theme(win, &style.theme);
```

For system settings, create a widget tree without pinning a theme.
Use `fdk_design_current(&style)` on the event-loop thread for custom
drawing. The portal connection starts asynchronously. The initial result
can therefore reflect local preferences until replies arrive. Widget
windows check for updates at 200 ms intervals while pumping events.
When there is no colour-scheme preference, the original dark widget
colours are retained. The selection of a palette does not imply that
every control has been restyled.

The X11 probe reads the XSETTINGS selection owner and its
`_XSETTINGS_SETTINGS` property. The test in `tests/fake_portal.py` installs
a real selection owner under Xvfb. It checks both byte orders and removal
of the property. `desktop_scale` exposes the integer window scale above
one, otherwise the Xft DPI value divided by 96. This field does not
automatically rescale the canvas.

Use `FDK_THEME=light`, `dark` or `high-contrast`, `FDK_ACCENT=#rrggbb`
and `FDK_REDUCE_MOTION=1` for overrides. With reduced motion all four
duration tokens are zero. Existing applications that pass a file path to
`fdk_theme_load` can continue doing so. `fdk_design_load` accepts the
original keys and semantic colours including `card`, `headerbar`,
`view_bg`, `focus_ring` and `accent_fg`. Put `accent` before explicit
state colours because it recalculates those values. Custom files can
override contrast-safe pairs. The built-in contrast test covers the
three supplied palettes.
