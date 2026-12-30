# FDK C17 API reference

The declarations below link to the installed header sources, including
type definitions and ownership comments. Use the [getting started
guide](getting-started.md) for a complete application and the [task
guide](api-guide.md) for short examples.

## Objects and signals

Register your own runtime types once, then create instances: a
subclass embeds `fdk_object` as its first struct member and fills an
`fdk_type_info` descriptor (the library copies it, name and
implements array included). `parent = 0` in the descriptor registers
an interface instead; classes list interfaces under `implements` and
read the resolved vtable with `fdk_object_interface`. References are
atomic — `fdk_object_ref`/`fdk_object_unref` work from worker
threads; the thread dropping the last reference runs the documented
destruction sequence (notifications, children, weak handles,
finalize). Weak handles (`fdk_weak_*`) read NULL from that moment.
`fdk_object_set_parent` transfers ownership; cycles are refused.
Signals connect by name with GTK's detail syntax
(`"changed::level"`), block per connection id, and are safe to
reenter: handlers may disconnect themselves, connect new handlers
(not delivered for the flight in progress), emit again, or unref the
sender — the object outlives the emission. An `fdk_signal_scope`
groups connections across objects and disconnects them together.
See [object_demo.c](../tests/clients/object_demo.c) for the annotated
tour, [object_regression.c](../tests/object_regression.c) for the
contract and the [ABI rules](abi.md) for the frozen headers.

Properties extend the same surface: an `fdk_property_info`
descriptor installs a named, typed slot on a type before its first
instance (`fdk_type_install_property`); instances carry the defaults
and `fdk_object_set_property` / `fdk_object_get_property` move
values in and out (deep copies, an optional validate hook that may
clamp or reject). A change emits `"notify::name"` through the signal
system above. `fdk_object_freeze_notify` / `fdk_object_thaw_notify`
group notifications. `fdk_binding_new` keeps two properties in sync,
optionally bidirectionally and through a transform function.
`fdk_value` is the variant holding the data: bool, int64, double,
owned string or a strong object reference, with conversions
(`fdk_value_as_*`) and round-trip-safe serialization
(`fdk_value_as_string` / `fdk_value_parse`). Run
[property_demo.c](../tests/clients/property_demo.c) for the tour and
[property_regression.c](../tests/property_regression.c) for the
contract.

## Input and menus

Call `fdk_widget_dispatch` once for each delivered event. Menu item
shortcut labels bind accelerators. Use a plus sign between modifiers and
the final key, for example `Ctrl+Shift+S`. Recognized modifiers are Ctrl
or Control, Shift, Alt and Logo or Super. The final key can be a single
printable ASCII key, F1 through F12, Enter, Delete, Tab, Esc, Backspace
or an arrow name. The modifier set must match exactly. The first matching
visible enabled menu wins. Repeats are consumed without reactivation.
See [menu_probe.c](../tests/clients/menu_probe.c).

A key event exposes a codepoint, a special key symbol, modifiers, press
state and repeat flag. In an IME event, replace the current composition
with the preedit string. An empty preedit clears it. Append every commit
in order. A long XIM commit can arrive as multiple UTF-8 chunks. Entries
and text editors handle this through dispatch. Keep ordinary text keys
and IME commits distinct to avoid double insertion. See
[ime_test.c](../tests/clients/ime_test.c).

On Wayland, a scroll event carries fractional notches. Positive values
mean right or up. The legacy wheel event follows when accumulated motion
crosses a whole notch. Choose one stream for a given action. Track touch
contacts by ID until end or cancellation. Two contacts yield incremental
translation, a scale multiplier and rotation in radians. Tablet events
include position, pressure, tilt, tool and button state.
[events_probe.c](../tests/clients/events_probe.c) prints the stream.

## Widgets and data

Add `FDK_W_CUSTOM` and install a copied `fdk_custom_hooks` structure.
Measure returns preferred dimensions. Draw uses the supplied canvas clip
and window coordinates. Input returns true to consume an event. Describe
can fill the accessible node. The optional assign hook receives the
widget's rectangle on every relayout — recompute derived content there
so a resize moves it. The user pointer is borrowed. Invalidate
the widget after changing the model.

A container can delegate its layout to application code: build an
`fdk_layout_vtable` (measure and assign; append-only by the ABI rules in
[abi.md](abi.md)), pass it to `fdk_layout_custom_new`, and install the
result with `fdk_widget_set_layout_manager`. Inside the assign hook place
children with `fdk_layout_child` (fixed sizes, margins and min/max are
honored exactly like the built-in layouts) and measure them with
`fdk_layout_measure_child`. Hooks run on the main thread during a layout
pass and must not add or destroy widgets. Pass NULL to detach and
restore the built-in layout. [custom_layout.c](../examples/custom_layout.c)
implements a "last child stretches" shelf that the built-ins cannot
express in one rule. Tab and Shift+Tab traverse enabled,
visible controls in tree order. A password entry omits its contents from
the accessible name.

Table row indices follow display order. Setting a cell and removing a
row return false for invalid indices. Clear preserves column definitions.
Tree indices refer to flat rows. Removing a parent also removes descendants
and compacts remaining indices. Refresh cached indices after a removal.
[custom_meter.c](../examples/custom_meter.c) connects a control to both models.

## Runtime and graphics

- `fdk_post` queues a callback for the thread that polls. A false result
  means the callback was not queued. Keep its argument alive through
  delivery. Use a threaded build for cross-thread submission.
- Zero-initialize an `fdk_animation` and keep its address stable until
  completion or cancellation. Starting again replaces the previous timer.
  Reduced motion delivers the final value at the next poll. Sample a
  cubic timing curve with `fdk_curve_sample`. See [transition.c](../examples/transition.c).
- Animation runs on the frame clock of a window
  (`fdk_window_add_frame_callback`: one callback per frame, paced by the
  compositor's frame callbacks under Wayland and by the refresh interval
  elsewhere, with the presentation time and the estimated interval in
  `fdk_frame_times`); values come from a spring (`fdk_spring_*`, exact
  for any step, retargeted from the state in flight) or from a track
  (`fdk_track_timeline`, `fdk_track_tween`: scalar or vector), and a
  player (`fdk_player_*`) runs a track on that clock or on the core
  timers with reversal and retargeting; groups run players together or
  in sequence. Reduced motion ends a player at its first step. See
  [animation.c](../examples/animation.c) and the
  [guide](rendering.md#animation).
- `fdk_window_scale` gives the pixel scale as a double. Use the current
  canvas dimensions for pixel operations. Re-evaluate the scale when the
  window changes monitors.
- Request GPU rendering before creating a dedicated window with CSD off.
  Check `fdk_window_gl_make_current` and each pointer from
  `fdk_window_gl_proc`. Use the correct C function type for each call and
  finish with `fdk_window_gl_swap`. Wait for the first Wayland configure
  before swapping. See [gl_surface.c](../examples/gl_surface.c).
- Attach a retained scene with `fdk_window_set_scene` and change its
  nodes instead of redrawing a canvas; each present redraws the changed
  places through GL or the canvas. A node with a blend mode composites
  its subtree as a unit. Check `fdk_scene_capabilities` and
  `fdk_scene_last_path`; read a window's picture with
  `fdk_scene_readback`. Trees nest at most 256 levels and layers 16.
  See [scene_gallery.c](../examples/scene_gallery.c) and the
  [rendering guide](rendering.md#retained-scenes).
- Shape with OpenType features: `fdk_font_set_feature` switches a feature
  off (0), on (1) or to an alternate (2 and up) for the built-in engine
  (`fdk_set_shaper`); `fdk_font_features` lists a font's features. See
  [text shaping](rendering.md#text-shaping-and-opentype-features).
  `fdk_font_set_language` picks the font's language system for a BCP 47
  tag (`locl`: the localized glyphs of a language). A variable font's
  axes and named instances are set with `fdk_font_set_variation` and
  `fdk_font_set_named_instance`.
- Draw any script with one font: the characters a font lacks come from
  its fallback fonts (`fdk_font_set_fallbacks`) and the system's fonts
  (`fdk_font_set_system_fallback`, on by default); `fdk_font_covers` and
  `fdk_font_for` tell what draws a character. See
  [font fallback](rendering.md#font-fallback).
- Lay text out in paragraphs: `fdk_paragraph_create` copies UTF-8 text
  and lays it out lazily at a wrap width (`fdk_paragraph_set_width`) —
  lines broken by the Unicode rules and ordered by bidi, justified or
  aligned (`fdk_paragraph_set_align`), with tab stops, elision and
  vertical writing; `fdk_paragraph_add_style` gives a run a font,
  colours, an underline, a strikeout or a rise. `fdk_canvas_draw_paragraph`
  draws it; `fdk_paragraph_line`, `fdk_paragraph_hit_test`,
  `fdk_paragraph_caret_rect`, `fdk_paragraph_selection_rects` and
  `fdk_paragraph_move_caret` answer where the lines, carets and
  selections are. See [paragraph.c](../examples/paragraph.c) and the
  [guide](rendering.md#rich-paragraphs).
- Colours and images described in another space come into the canvas's
  sRGB with `fdk_color_in` and `fdk_image_convert` (Display P3, Adobe RGB,
  Rec. 2020, linear sRGB, Rec. 2100 PQ tone mapped); `fdk_color_out` is
  the inverse for the non-HDR spaces. See [color_spaces.c](../examples/color_spaces.c).
- Put OpenGL inside a widget window with `fdk_gl_area_create` and
  `fdk_gl_area_set_render`; `fdk_widget_frame` renders the area into the
  canvas at its rectangle on CPU- and GL-presented windows. Get GL functions
  through `fdk_gl_area_proc`, render again with `fdk_gl_area_render` and
  check `fdk_gl_area_last_error`. See [gl_area.c](../examples/gl_area.c).
- Build vector geometry on an `fdk_path` (move/line/quadratic/cubic/
  close; every builder validates and reports through `fdk_last_error`)
  and draw it with `fdk_canvas_fill_path` under either fill rule or
  `fdk_canvas_stroke_path` with joins (miter/round/bevel, miter limit),
  caps (butt/round/square) and dash arrays and offsets. `fdk_path_stroke`
  appends a stroke's outline to another path for reuse (fill it with a
  gradient, measure it, transform it). The stroke output's contours all
  wind one way, so nonzero is the rule to fill them with. Zero-length
  open subpaths draw round-cap dots; all-zero dash arrays stroke solid;
  odd dash counts repeat, like SVG. See
  [path gallery](../examples/path_gallery.c) and
  [path regression](../tests/path_regression.c).
- `fdk_matrix` is a row-major affine matrix (`x' = a*x + c*y + e`,
  `y' = b*x + d*y + f`). `fdk_matrix_translation`, `_scaling`,
  `_rotation` (radians, clockwise on screen), `_multiply` (the result
  applies the second factor first), `_invert`, `_determinant`,
  `_transform_point` and `_transform_distance` are pure algebra. On a
  canvas `fdk_canvas_set_matrix`, `_translate`, `_scale`, `_rotate` and
  `_transform` (all post-multiplying), `_reset_matrix`, `_get_matrix`,
  `_user_to_device`, `_device_to_user`, and `_save`/`_restore` (up to 64
  nested states holding the transform, the clip rectangle and the
  compositing state) place drawing in user space. Every primitive honours
  the transform; `fdk_path_transform` maps a path in place. See
  [transform gallery](../examples/transform_gallery.c) and
  [transform regression](../tests/transform_regression.c).
- `fdk_blend_mode` lists source-over, the Porter-Duff modes (clear,
  source, destination, destination-over, source-in, destination-in,
  source-out, destination-out, source-atop, destination-atop, xor), the
  separable blend modes (multiply, screen, overlay, darken, lighten,
  color-dodge, color-burn, hard-light, soft-light, difference, exclusion,
  plus) and the non-separable ones (hue, saturation, color, luminosity).
  `fdk_canvas_set_blend` / `_get_blend` and `fdk_canvas_set_opacity` /
  `_get_opacity` are drawing state covered by save/restore and apply to
  every pixel a primitive writes. `fdk_canvas_push_layer` /
  `_pop_layer` / `_pop_layer_ex` (with an `fdk_composite`: blend,
  opacity, a borrowed `fdk_image` mask of `FDK_MASK_ALPHA` or
  `FDK_MASK_LUMINOSITY` placed at a user point) composite a group;
  `fdk_canvas_push_mask` / `_pop_mask` mask a group with a path;
  `fdk_image_blur` and `fdk_canvas_blur` are the standalone box blur. See
  [composite gallery](../examples/composite_gallery.c) and
  [composite regression](../tests/composite_regression.c).
- `fdk_canvas_draw_spans` draws a single baseline of independently shaped
  runs. A span supplies a font, UTF-8 string, foreground, background and
  decoration flags. Load a CBDT/CBLC font explicitly for bitmap emoji.
  `fdk_canvas_draw_svg` accepts a static icon with a viewBox and rect,
  circle, line or filled path elements. Paths use M, L, H, V, Q, C and Z
  (absolute or relative) with nonzero or evenodd fill. Keep path data
  within 4095 bytes and 1024 flattened edges. Use currentColor for symbolic icons. Unsupported
  elements fail the draw. See [typography.c](../examples/typography.c).
- `fdk_atspi_export` exposes one window's Accessible tree, basic actions and
  text queries on a supplied accessibility bus with a Unix path. The returned bus name is borrowed.
  Destruction stops the export. See [a11y_outline.c](../tests/clients/a11y_outline.c).

## Editing

Use `fdk_widget_textedit_selection` to get byte offsets. Pass complete UTF-8
to `fdk_widget_textedit_replace_selection` to replace the range as a single
edit. Use `fdk_widget_tabs_rename` to update the tab after saving under
a new name. See [text_editor.c](../examples/text_editor.c).

## Drag-and-drop file promises

X11 drag sources and drop targets can speak the X Direct Save protocol
through `fdk_drag_set_filename(name)` and `fdk_drop_set_save_dir(path)`.
The source filename must be a non-empty single-component basename of at
most 255 bytes without `/`, `\`, NUL/control bytes, `.` or `..`; NULL
clears it. The target directory must already exist and be writable with
search permission; the canonical path is retained and each drop
revalidates it. The target resolves the source's basename under that
directory, writes the percent-encoded canonical `file://` URI into the
source's `XdndDirectSave0` property, and requests the XdndSelection
`XdndDirectSave0` conversion. The source saves atomically with a
temporary file in the destination directory and responds with a
one-byte STRING/8 `S`, `F` or `E`; the target finishes successfully only
for `S`, falling back to `application/octet-stream` after `F` when the
source offered it (and clearing the URI property if not), while `E`
leaves the existing destination and URI property untouched for cleanup.
On failure or cancellation the source deletes the property and releases
the selection. Wayland has no XDS equivalent: `FDK_CAP_FILE_PROMISES` is
false and both calls return -1 naming the backend. See
[xds_probe.c](../tests/clients/xds_probe.c) and
[xds_peer.c](../tests/clients/xds_peer.c).

## Declaration index

[A](#a) [B](#b) [C](#c) [D](#d) [F](#f) [G](#g) [H](#h) [I](#i) [J](#j) [L](#l) [M](#m) [N](#n) [O](#o) [P](#p) [R](#r) [S](#s) [T](#t) [U](#u) [V](#v) [W](#w)

### A

- [`bool fdk_a11y_get(fdk_window *win, int index, fdk_a11y_node *out)`](../include/fdk/fdk.h#L2945)
- [`bool fdk_animation_start(fdk_animation *, double from, double to, unsigned duration_ms, fdk_curve curve, void (*update)(double, bool, void *), void *user)`](../include/fdk/fdk.h#L3670)
- [`bool fdk_font_covers(const fdk_font *font, uint32_t codepoint)`](../include/fdk/fdk.h#L2275)
- [`bool fdk_font_set_fallbacks(fdk_font *font, fdk_font *const *fallbacks, int count)`](../include/fdk/fdk.h#L2258)
- [`bool fdk_font_set_language(fdk_font *font, const char *language)`](../include/fdk/fdk.h#L2193)
- [`bool fdk_font_set_named_instance(fdk_font *font, int index)`](../include/fdk/fdk.h#L2230)
- [`bool fdk_font_set_system_fallback(fdk_font *font, bool on)`](../include/fdk/fdk.h#L2271)
- [`bool fdk_font_set_variation(fdk_font *font, uint32_t tag, double value)`](../include/fdk/fdk.h#L2214)
- [`bool fdk_font_system_fallback(const fdk_font *font)`](../include/fdk/fdk.h#L2272)
- [`char *fdk_arena_strdup(fdk_arena *a, const char *s)`](../include/fdk/fdk.h#L3582)
- [`const char *fdk_atspi_export(fdk_window *, const char *address)`](../include/fdk/fdk.h#L2942)
- [`const char *fdk_font_language(const fdk_font *font)`](../include/fdk/fdk.h#L2194)
- [`const fdk_font *fdk_font_for(const fdk_font *font, uint32_t codepoint)`](../include/fdk/fdk.h#L2279)
- [`const fdk_image *fdk_anim_image_render(fdk_anim_image *a, int frame)`](../include/fdk/fdk.h#L4193)
- [`double fdk_font_variation(const fdk_font *font, uint32_t tag)`](../include/fdk/fdk.h#L2217)
- [`fdk_anim_image *fdk_anim_image_load(const char *path)`](../include/fdk/fdk.h#L4182)
- [`fdk_arena *fdk_arena_create(size_t chunk)`](../include/fdk/fdk.h#L3580)
- [`int fdk_a11y_count(fdk_window *win)`](../include/fdk/fdk.h#L2943)
- [`int fdk_anim_image_frame_count(const fdk_anim_image *a)`](../include/fdk/fdk.h#L4186)
- [`int fdk_anim_image_frame_delay_ms(const fdk_anim_image *a, int frame)`](../include/fdk/fdk.h#L4189)
- [`int fdk_anim_image_height(const fdk_anim_image *a)`](../include/fdk/fdk.h#L4185)
- [`int fdk_anim_image_loop_count(const fdk_anim_image *a)`](../include/fdk/fdk.h#L4187)
- [`int fdk_anim_image_width(const fdk_anim_image *a)`](../include/fdk/fdk.h#L4184)
- [`int fdk_async_poll(void)`](../include/fdk/fdk.h#L3830)
- [`int fdk_font_fallback_count(const fdk_font *font)`](../include/fdk/fdk.h#L2264)
- [`int fdk_font_named_instances(const fdk_font *font, fdk_named_instance *out, int cap)`](../include/fdk/fdk.h#L2226)
- [`int fdk_font_variation_axes(const fdk_font *font, fdk_variation_axis *out, int cap)`](../include/fdk/fdk.h#L2210)
- [`void *fdk_arena_alloc(fdk_arena *a, size_t size, size_t align)`](../include/fdk/fdk.h#L3581)
- [`void fdk_anim_image_free(fdk_anim_image *a)`](../include/fdk/fdk.h#L4183)
- [`void fdk_animation_cancel(fdk_animation *)`](../include/fdk/fdk.h#L3673)
- [`void fdk_arena_destroy(fdk_arena *a)`](../include/fdk/fdk.h#L3585)
- [`void fdk_arena_reset(fdk_arena *a)`](../include/fdk/fdk.h#L3584)
- [`void fdk_async_wait_all(int timeout_ms)`](../include/fdk/fdk.h#L3833)

### B

- [`bool fdk_box_contains(fdk_round_box box, double x, double y)`](../include/fdk/fdk.h#L1700)
- [`const char *fdk_backend_name(void)`](../include/fdk/fdk.h#L113)
- [`fdk_binding *fdk_binding_new(fdk_object *source, const char *source_property, fdk_object *target, const char *target_property, bool bidirectional, fdk_binding_transform transform, void *user)`](../include/fdk/fdk.h#L599)
- [`int fdk_bidi_paragraph(const char *utf8);`](../include/fdk/fdk_unicode.h#L103)
- [`size_t fdk_bidi_reorder(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L117)
- [`size_t fdk_bidi_reorder_ex(const char *utf8, char *out, size_t cap, int base);`](../include/fdk/fdk_unicode.h#L112)
- [`void fdk_binding_unbind(fdk_binding *b)`](../include/fdk/fdk.h#L608)

### C

- [`bool fdk_canvas_draw_svg(fdk_canvas *, int x, int y, int size, const char *svg, fdk_color current_color)`](../include/fdk/fdk.h#L2484)
- [`bool fdk_canvas_draw_svg_symbolic(fdk_canvas *, int x, int y, int size, const char *svg, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error)`](../include/fdk/fdk.h#L2491)
- [`bool fdk_canvas_pop_clip(fdk_canvas *cv)`](../include/fdk/fdk.h#L1704)
- [`bool fdk_canvas_push_clip(fdk_canvas *cv, fdk_round_box box)`](../include/fdk/fdk.h#L1703)
- [`bool fdk_canvas_shadow(fdk_canvas *cv, fdk_round_box box, int dx, int dy, int blur, bool inner, fdk_color color)`](../include/fdk/fdk.h#L1718)
- [`bool fdk_color_out(fdk_color c, fdk_color_space space, double *r, double *g, double *b, double *a)`](../include/fdk/fdk.h#L894)
- [`bool fdk_color_space_name(fdk_color_space space, const char **name)`](../include/fdk/fdk.h#L890)
- [`char *fdk_clipboard_read_text(int timeout_ms)`](../include/fdk/fdk.h#L2601)
- [`const char *fdk_catalog_get(const fdk_catalog *c, const char *key);`](../include/fdk/fdk_i18n.h#L43)
- [`const char *fdk_catalog_getn(const fdk_catalog *c, const char *key, int n, char *buf, size_t cap);`](../include/fdk/fdk_i18n.h#L49)
- [`const char *fdk_cpu_features(void)`](../include/fdk/fdk.h#L3504)
- [`double fdk_curve_sample(fdk_curve curve, double progress)`](../include/fdk/fdk.h#L3674)
- [`fdk_canvas *fdk_canvas_create(int width, int height)`](../include/fdk/fdk.h#L1660)
- [`fdk_catalog *fdk_catalog_load(const char *path);`](../include/fdk/fdk_i18n.h#L33)
- [`fdk_color *fdk_canvas_pixels(fdk_canvas *cv)`](../include/fdk/fdk.h#L1668)
- [`fdk_color fdk_color_in(fdk_color_space space, double r, double g, double b, double a)`](../include/fdk/fdk.h#L891)
- [`fdk_compose *fdk_compose_open(uint32_t (*resolve)(const char *name));`](../include/fdk/fdk_compose.h#L25)
- [`int fdk_canvas_damage_count(const fdk_canvas *cv)`](../include/fdk/fdk.h#L3227)
- [`int fdk_canvas_draw_shaped(fdk_canvas *cv, const fdk_font *font, int x, int y, const fdk_shaped_glyph *glyphs, size_t n, fdk_color color)`](../include/fdk/fdk.h#L2282)
- [`int fdk_canvas_draw_shaped_266(fdk_canvas *cv, const fdk_font *font, int x266, int y, const fdk_shaped_glyph *glyphs, size_t n, fdk_color color)`](../include/fdk/fdk.h#L2285)
- [`int fdk_canvas_draw_spans(fdk_canvas *, int x, int baseline, const fdk_text_span *, size_t count)`](../include/fdk/fdk.h#L2303)
- [`int fdk_canvas_draw_text(fdk_canvas *cv, const fdk_font *font, int x, int y, const char *utf8, int len, fdk_color color)`](../include/fdk/fdk.h#L2139)
- [`int fdk_canvas_draw_text_266(fdk_canvas *cv, const fdk_font *font, int x266, int y, const char *utf8, int len, fdk_color color)`](../include/fdk/fdk.h#L2145)
- [`int fdk_canvas_height(const fdk_canvas *cv)`](../include/fdk/fdk.h#L1664)
- [`int fdk_canvas_width(const fdk_canvas *cv)`](../include/fdk/fdk.h#L1663)
- [`int fdk_canvas_write_ppm(const fdk_canvas *cv, const char *path)`](../include/fdk/fdk.h#L2033)
- [`int fdk_catalog_nplurals(const fdk_catalog *c);`](../include/fdk/fdk_i18n.h#L39)
- [`int fdk_clipboard_get_text(char *buf, size_t cap, int timeout_ms)`](../include/fdk/fdk.h#L2599)
- [`int fdk_clipboard_set_file_list(const char *const *paths, int n_paths)`](../include/fdk/fdk.h#L4299)
- [`int fdk_clipboard_set_formats(const char *const *mimes, int n_mimes, fdk_clipboard_provider provider, void *user)`](../include/fdk/fdk.h#L4286)
- [`int fdk_clipboard_set_image(const fdk_image *img)`](../include/fdk/fdk.h#L4297)
- [`int fdk_clipboard_set_text(const char *utf8)`](../include/fdk/fdk.h#L2595)
- [`int fdk_compose_feed(fdk_compose *c, uint32_t keysym, char *out, size_t cap);`](../include/fdk/fdk_compose.h#L38)
- [`size_t fdk_canvas_stride(const fdk_canvas *cv)`](../include/fdk/fdk.h#L1666)
- [`unsigned char *fdk_clipboard_get_file_list(char ***out_paths, int *out_n, int timeout_ms)`](../include/fdk/fdk.h#L4300)
- [`unsigned char *fdk_clipboard_get_format(const char *mime, size_t *out_len, int timeout_ms)`](../include/fdk/fdk.h#L4293)
- [`unsigned char *fdk_clipboard_get_image(fdk_image *out, int timeout_ms)`](../include/fdk/fdk.h#L4298)
- [`void fdk_canvas_clear(fdk_canvas *cv, fdk_color color)`](../include/fdk/fdk.h#L1671)
- [`void fdk_canvas_damage_rect(const fdk_canvas *cv, int index, int *x, int *y, int *w, int *h)`](../include/fdk/fdk.h#L3228)
- [`void fdk_canvas_destroy(fdk_canvas *cv)`](../include/fdk/fdk.h#L1661)
- [`void fdk_canvas_draw_circle(fdk_canvas *cv, int cx, int cy, int r, fdk_color color); /* 1 px outline */`](../include/fdk/fdk.h#L1680)
- [`void fdk_canvas_draw_image(fdk_canvas *cv, const fdk_image *img, int x, int y)`](../include/fdk/fdk.h#L4211)
- [`void fdk_canvas_draw_image_at(fdk_canvas *cv, const fdk_image *img, double x, double y, double w, double h)`](../include/fdk/fdk.h#L4209)
- [`void fdk_canvas_draw_image_scaled(fdk_canvas *cv, const fdk_image *img, int x, int y, int w, int h)`](../include/fdk/fdk.h#L4212)
- [`void fdk_canvas_draw_line(fdk_canvas *cv, int x0, int y0, int x1, int y1, fdk_color color)`](../include/fdk/fdk.h#L1678)
- [`void fdk_canvas_draw_paragraph(fdk_canvas *cv, const fdk_paragraph *p, int x266, int y266)`](../include/fdk/fdk.h#L2451)
- [`void fdk_canvas_draw_rect(fdk_canvas *cv, int x, int y, int w, int h, fdk_color color); /* 1 px outline */`](../include/fdk/fdk.h#L1676)
- [`void fdk_canvas_draw_ring(fdk_canvas *cv, double cx, double cy, double r, double stroke, fdk_color color)`](../include/fdk/fdk.h#L1725)
- [`void fdk_canvas_draw_round_rect(fdk_canvas *cv, double x, double y, double w, double h, double radius, double stroke, fdk_color color)`](../include/fdk/fdk.h#L1730)
- [`void fdk_canvas_fill_circle(fdk_canvas *cv, int cx, int cy, int r, fdk_color color)`](../include/fdk/fdk.h#L1682)
- [`void fdk_canvas_fill_disc(fdk_canvas *cv, double cx, double cy, double r, fdk_color color)`](../include/fdk/fdk.h#L1723)- [`void fdk_canvas_fill_path(fdk_canvas *cv, const fdk_path *path, fdk_fill_rule rule, fdk_color color)`](../include/fdk/fdk.h#L1777)
- [`void fdk_canvas_fill_rect(fdk_canvas *cv, int x, int y, int w, int h, fdk_color color)`](../include/fdk/fdk.h#L1674)
- [`void fdk_canvas_fill_round_rect(fdk_canvas *cv, double x, double y, double w, double h, double radius, fdk_color color)`](../include/fdk/fdk.h#L1727)
- [`void fdk_canvas_get_clip(fdk_canvas *cv, int *x, int *y, int *w, int *h)`](../include/fdk/fdk.h#L1835)
- [`void fdk_canvas_gradient(fdk_canvas *cv, fdk_round_box box, fdk_gradient gradient)`](../include/fdk/fdk.h#L1714)
- [`void fdk_canvas_invalidate(fdk_canvas *cv, int x, int y, int w, int h)`](../include/fdk/fdk.h#L3224)
- [`void fdk_canvas_paint_box(fdk_canvas *cv, fdk_round_box box, double stroke, fdk_color color)`](../include/fdk/fdk.h#L1698)
- [`void fdk_canvas_set_clip(fdk_canvas *cv, int x, int y, int w, int h)`](../include/fdk/fdk.h#L1834)
- [`void fdk_canvas_stroke_line(fdk_canvas *cv, double x0, double y0, double x1, double y1, double width, fdk_color color)`](../include/fdk/fdk.h#L1733)
- [`void fdk_canvas_stroke_path(fdk_canvas *cv, const fdk_path *path, const fdk_stroke_style *style, fdk_color color)`](../include/fdk/fdk.h#L1827)
- [`void fdk_catalog_destroy(fdk_catalog *c);`](../include/fdk/fdk_i18n.h#L35)
- [`void fdk_compose_close(fdk_compose *c);`](../include/fdk/fdk_compose.h#L27)

### D

- [`bool fdk_dialog_about(fdk_window *parent, const char *app, const char *version, const char *description, const char *link)`](../include/fdk/fdk.h#L4494)
- [`bool fdk_dialog_color(fdk_window *parent, const char *title, fdk_color initial, fdk_color *out)`](../include/fdk/fdk.h#L4497)
- [`bool fdk_dialog_confirm(fdk_window *parent, const char *title, const char *question)`](../include/fdk/fdk.h#L4492)
- [`bool fdk_dialog_font(fdk_window *parent, const char *title, int initial_size, char *family_out, size_t cap, int *size_out)`](../include/fdk/fdk.h#L4499)
- [`bool fdk_dialog_open_file(fdk_window *parent, const fdk_dialog_desc *desc, char *out, size_t cap)`](../include/fdk/fdk.h#L4515)
- [`bool fdk_dialog_save_file(fdk_window *parent, const fdk_dialog_desc *desc, char *out, size_t cap)`](../include/fdk/fdk.h#L4517)
- [`int fdk_design_load(fdk_design *out, const char *path)`](../include/fdk/fdk.h#L2694)
- [`int fdk_dialog_message(fdk_window *parent, const char *title, const char *text, fdk_dialog_icon icon)`](../include/fdk/fdk.h#L4490)
- [`int fdk_drag_set_filename(const char *name)`](../include/fdk/fdk.h#L4401)
- [`int fdk_drag_start(fdk_window *win, fdk_widget *source, const char *const *mimes, int n_mimes, fdk_clipboard_provider provider, void *user, fdk_drag_end_cb on_end)`](../include/fdk/fdk.h#L4345)
- [`int fdk_drop_set_save_dir(const char *path)`](../include/fdk/fdk.h#L4402)
- [`void fdk_design_current(fdk_design *out)`](../include/fdk/fdk.h#L2693)
- [`void fdk_design_init(fdk_design *out, fdk_style style, fdk_color accent)`](../include/fdk/fdk.h#L2692)

### F

- [`bool fdk_font_grid_fit(const fdk_font *font)`](../include/fdk/fdk.h#L2113)
- [`bool fdk_font_set_feature(fdk_font *font, uint32_t tag, uint32_t value)`](../include/fdk/fdk.h#L2180)
- [`bool fdk_utf8_grapheme_boundary(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2315)
- [`bool fdk_utf8_line_break_boundary(const char *utf8, int len, int at, int flags)`](../include/fdk/fdk.h#L2329)
- [`bool fdk_utf8_word_boundary(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2318)
- [`double fdk_font_pixel_height(const fdk_font *font)`](../include/fdk/fdk.h#L2106)
- [`fdk_font *fdk_font_load(const char *path, int face_index, int pixel_height)`](../include/fdk/fdk.h#L2082)
- [`fdk_font *fdk_font_load_default(int pixel_height)`](../include/fdk/fdk.h#L2094)
- [`fdk_font *fdk_font_load_default_px(double px)`](../include/fdk/fdk.h#L2095)
- [`fdk_font *fdk_font_load_px(const char *path, int face_index, double px)`](../include/fdk/fdk.h#L2086)
- [`int fdk_font_ascent(const fdk_font *font); /* px above the baseline */`](../include/fdk/fdk.h#L2115)
- [`int fdk_font_ascent_266(const fdk_font *font)`](../include/fdk/fdk.h#L2119)
- [`int fdk_font_descent(const fdk_font *font); /* px below the baseline */`](../include/fdk/fdk.h#L2116)
- [`int fdk_font_descent_266(const fdk_font *font)`](../include/fdk/fdk.h#L2120)
- [`int fdk_font_enumerate(fdk_font_info *out, int max_out)`](../include/fdk/fdk.h#L2077)
- [`int fdk_font_features(const fdk_font *font, uint32_t script, uint32_t *tags, int cap)`](../include/fdk/fdk.h#L2184)
- [`int fdk_font_line_height(const fdk_font *font)`](../include/fdk/fdk.h#L2117)
- [`int fdk_font_line_height_266(const fdk_font *font)`](../include/fdk/fdk.h#L2121)
- [`int fdk_font_set_size(fdk_font *font, int pixel_height)`](../include/fdk/fdk.h#L2104)
- [`int fdk_font_set_size_px(fdk_font *font, double px)`](../include/fdk/fdk.h#L2105)
- [`int fdk_utf8_next_grapheme(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2316)
- [`int fdk_utf8_next_line_break(const char *utf8, int len, int at, int flags)`](../include/fdk/fdk.h#L2330)
- [`int fdk_utf8_next_script_run(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2341)
- [`int fdk_utf8_next_word(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2319)
- [`int fdk_utf8_prev_grapheme(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2317)
- [`int fdk_utf8_prev_line_break(const char *utf8, int len, int at, int flags)`](../include/fdk/fdk.h#L2331)
- [`int fdk_utf8_prev_word(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2320)
- [`size_t fdk_font_shape(const fdk_font *font, const char *utf8, int len, fdk_shaped_glyph *out, size_t max, int flags)`](../include/fdk/fdk.h#L2168)
- [`uint32_t fdk_utf8_script(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2340)
- [`void fdk_font_destroy(fdk_font *font)`](../include/fdk/fdk.h#L2101)
- [`void fdk_font_get_info(const fdk_font *font, fdk_font_info *out)`](../include/fdk/fdk.h#L2099)
- [`void fdk_font_get_metrics(const fdk_font *font, fdk_font_metrics *out)`](../include/fdk/fdk.h#L2134)
- [`void fdk_font_set_grid_fit(fdk_font *font, bool on)`](../include/fdk/fdk.h#L2112)

### G

- [`fdk_shaper fdk_get_shaper(void)`](../include/fdk/fdk.h#L2245)
- [`bool fdk_gl_area_available(const fdk_widget *area)`](../include/fdk/fdk.h#L3291)
- [`fdk_widget *fdk_gl_area_create(fdk_widget *parent, int width, int height)`](../include/fdk/fdk.h#L3285)
- [`unsigned fdk_gl_area_last_error(const fdk_widget *area)`](../include/fdk/fdk.h#L3297)
- [`bool fdk_gl_area_make_current(fdk_widget *area)`](../include/fdk/fdk.h#L3294)
- [`fdk_gl_proc fdk_gl_area_proc(const fdk_widget *area, const char *name)`](../include/fdk/fdk.h#L3296)
- [`void fdk_gl_area_release(fdk_widget *area)`](../include/fdk/fdk.h#L3295)
- [`void fdk_gl_area_render(fdk_widget *area)`](../include/fdk/fdk.h#L3299)
- [`bool fdk_gl_area_set_input(fdk_widget *area, fdk_gl_area_input_fn input, void *user)`](../include/fdk/fdk.h#L3289)
- [`bool fdk_gl_area_set_render(fdk_widget *area, fdk_gl_area_render_fn render, void *user)`](../include/fdk/fdk.h#L3286)
- [`bool fdk_gpu_active(const fdk_window *win)`](../include/fdk/fdk.h#L3242)
- [`int fdk_group_add(fdk_group *group, fdk_player *player)`](../include/fdk/fdk.h#L3820)
- [`void fdk_group_cancel(fdk_group *group)`](../include/fdk/fdk.h#L3824)
- [`bool fdk_group_finished(const fdk_group *group)`](../include/fdk/fdk.h#L3825)
- [`void fdk_group_free(fdk_group *group)`](../include/fdk/fdk.h#L3827)
- [`fdk_group *fdk_group_new(fdk_window *win, bool sequential)`](../include/fdk/fdk.h#L3818)
- [`void fdk_group_play(fdk_group *group)`](../include/fdk/fdk.h#L3823)

### H

- [`bool fdk_harfbuzz_available(void)`](../include/fdk/fdk.h#L2291)

### I

- [`char *fdk_icon_lookup(const char *icon, int size)`](../include/fdk/fdk.h#L4251)
- [`char *fdk_icon_theme_lookup(const char *theme, const char *icon, int size)`](../include/fdk/fdk.h#L4240)
- [`fdk_anim_image *fdk_anim_image_load_mem(const void *data, size_t size)`](../include/fdk/fdk.h#L4118)
- [`fdk_font *fdk_font_load_mem(const void *data, size_t size, int face_index, double pixel_height)`](../include/fdk/fdk.h#L4115)
- [`fdk_image_request *fdk_image_load_async(const char *path, fdk_image_loaded_fn done, fdk_image_progress_fn progress, void *user)`](../include/fdk/fdk.h#L4156)
- [`int fdk_icon_load(const char *icon, int size, fdk_color current_color, fdk_image *out)`](../include/fdk/fdk.h#L4252)
- [`int fdk_icon_load_symbolic(const char *icon, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, fdk_image *out)`](../include/fdk/fdk.h#L4254)
- [`int fdk_icon_theme_load(const char *theme, const char *icon, int size, fdk_color current_color, fdk_image *out)`](../include/fdk/fdk.h#L4241)
- [`int fdk_icon_theme_load_symbolic(const char *theme, const char *icon, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, fdk_image *out)`](../include/fdk/fdk.h#L4248)
- [`int fdk_image_convert(struct fdk_image *img, fdk_color_space from)`](../include/fdk/fdk.h#L898)
- [`int fdk_image_load(const char *path, fdk_image *out)`](../include/fdk/fdk.h#L4109)
- [`int fdk_image_load_mem(const void *data, size_t size, fdk_image *out)`](../include/fdk/fdk.h#L4114)
- [`int fdk_image_save(const fdk_image *img, const char *path)`](../include/fdk/fdk.h#L4205)
- [`int fdk_init(fdk_platform preferred)`](../include/fdk/fdk.h#L107)
- [`void fdk_image_free(fdk_image *img)`](../include/fdk/fdk.h#L4110)
- [`void fdk_image_load_cancel(fdk_image_request *request)`](../include/fdk/fdk.h#L4158)
- [`void fdk_ime_disable(fdk_window *win)`](../include/fdk/fdk.h#L2764)
- [`void fdk_ime_enable(fdk_window *win)`](../include/fdk/fdk.h#L2742)

### J

- [`bool fdk_job_finished(const fdk_job *job)`](../include/fdk/fdk.h#L3642)
- [`bool fdk_job_free(fdk_job *job)`](../include/fdk/fdk.h#L3647)
- [`fdk_job *fdk_job_run(fdk_job_fn fn, fdk_job_done_fn done, void *user)`](../include/fdk/fdk.h#L3639)

### L

- [`const char *fdk_last_error(void)`](../include/fdk/fdk.h#L168)

### M

- [`bool fdk_map_remove(fdk_map *m, const char *key); /* true when it existed */`](../include/fdk/fdk.h#L3611)
- [`fdk_map *fdk_map_create(void)`](../include/fdk/fdk.h#L3607)
- [`fdk_widget *fdk_menu_context(fdk_window *win, int x, int y, fdk_widget *menu)`](../include/fdk/fdk.h#L4621)
- [`fdk_widget *fdk_menu_create(fdk_window *win)`](../include/fdk/fdk.h#L4620)
- [`int fdk_map_set(fdk_map *m, const char *key, void *value)`](../include/fdk/fdk.h#L3609)
- [`size_t fdk_map_count(const fdk_map *m)`](../include/fdk/fdk.h#L3612)
- [`void *fdk_map_get(const fdk_map *m, const char *key); /* NULL when absent */`](../include/fdk/fdk.h#L3610)
- [`void fdk_map_destroy(fdk_map *m)`](../include/fdk/fdk.h#L3608)
- [`void fdk_map_foreach(fdk_map *m, fdk_map_visit visit, void *user)`](../include/fdk/fdk.h#L3614)

### N

- [`bool fdk_next_event(fdk_event *out)`](../include/fdk/fdk.h#L1375)
- [`bool fdk_node_add(fdk_node *parent, fdk_node *child)`](../include/fdk/fdk.h#L3396)
- [`bool fdk_node_bounds(const fdk_node *node, double *x, double *y, double *w, double *h)`](../include/fdk/fdk.h#L3442)
- [`bool fdk_node_get_clip(const fdk_node *node, double *x, double *y, double *w, double *h)`](../include/fdk/fdk.h#L3418)
- [`bool fdk_node_is_layer(const fdk_node *node)`](../include/fdk/fdk.h#L3423)
- [`bool fdk_node_is_visible(const fdk_node *node)`](../include/fdk/fdk.h#L3421)
- [`bool fdk_node_set_blend(fdk_node *node, fdk_blend_mode mode)`](../include/fdk/fdk.h#L3414)
- [`bool fdk_node_set_circle(fdk_node *node, double cx, double cy, double radius, fdk_color fill)`](../include/fdk/fdk.h#L3427)
- [`bool fdk_node_set_clip(fdk_node *node, double x, double y, double w, double h)`](../include/fdk/fdk.h#L3417)
- [`bool fdk_node_set_image(fdk_node *node, const fdk_image *image, double x, double y, double w, double h)`](../include/fdk/fdk.h#L3437)
- [`bool fdk_node_set_layer(fdk_node *node, bool layer)`](../include/fdk/fdk.h#L3422)
- [`bool fdk_node_set_opacity(fdk_node *node, double opacity)`](../include/fdk/fdk.h#L3412)
- [`bool fdk_node_set_path(fdk_node *node, const fdk_path *path, fdk_color fill, fdk_color stroke, double stroke_width)`](../include/fdk/fdk.h#L3431)
- [`bool fdk_node_set_rect(fdk_node *node, double x, double y, double w, double h, double radius, fdk_color fill)`](../include/fdk/fdk.h#L3425)
- [`bool fdk_node_set_transform(fdk_node *node, fdk_matrix m)`](../include/fdk/fdk.h#L3409)
- [`bool fdk_node_set_visible(fdk_node *node, bool visible)`](../include/fdk/fdk.h#L3420)
- [`double fdk_node_get_opacity(const fdk_node *node)`](../include/fdk/fdk.h#L3413)
- [`fdk_blend_mode fdk_node_get_blend(const fdk_node *node)`](../include/fdk/fdk.h#L3415)
- [`fdk_matrix fdk_node_get_transform(const fdk_node *node)`](../include/fdk/fdk.h#L3410)
- [`fdk_node *fdk_node_create(fdk_scene *scene, fdk_node_kind kind)`](../include/fdk/fdk.h#L3388)
- [`fdk_node *fdk_node_create_child(fdk_node *parent, fdk_node_kind kind)`](../include/fdk/fdk.h#L3389)
- [`fdk_node *fdk_node_first_child(const fdk_node *node)`](../include/fdk/fdk.h#L3401)
- [`fdk_node *fdk_node_next(const fdk_node *node)`](../include/fdk/fdk.h#L3402)
- [`fdk_node *fdk_node_parent(const fdk_node *node)`](../include/fdk/fdk.h#L3400)
- [`fdk_node *fdk_node_previous(const fdk_node *node)`](../include/fdk/fdk.h#L3403)
- [`fdk_node_kind fdk_node_kind_of(const fdk_node *node)`](../include/fdk/fdk.h#L3405)
- [`fdk_scene *fdk_node_scene(const fdk_node *node)`](../include/fdk/fdk.h#L3407)
- [`int fdk_node_child_count(const fdk_node *node)`](../include/fdk/fdk.h#L3404)
- [`int fdk_notify(fdk_window *parent, const char *summary, const char *body, int timeout_ms)`](../include/fdk/fdk.h#L4551)
- [`void fdk_node_destroy(fdk_node *node)`](../include/fdk/fdk.h#L3392)
- [`void fdk_node_invalidate(fdk_node *node)`](../include/fdk/fdk.h#L3458)
- [`void fdk_node_remove(fdk_node *node)`](../include/fdk/fdk.h#L3399)

### O

- [`const fdk_object_class *fdk_object_get_class(const fdk_object *obj)`](../include/fdk/fdk.h#L323)
- [`fdk_object *fdk_object_cast(void *instance, fdk_type_id type)`](../include/fdk/fdk.h#L321)
- [`fdk_object *fdk_object_child(const fdk_object *obj, int index)`](../include/fdk/fdk.h#L346)
- [`fdk_object *fdk_object_new(fdk_type_id type)`](../include/fdk/fdk.h#L295)
- [`fdk_object *fdk_object_parent(const fdk_object *obj)`](../include/fdk/fdk.h#L341)
- [`fdk_object *fdk_object_ref(fdk_object *obj)`](../include/fdk/fdk.h#L300)
- [`fdk_type_id fdk_object_type(const fdk_object *obj)`](../include/fdk/fdk.h#L297)
- [`int fdk_object_freeze_notify(fdk_object *obj)`](../include/fdk/fdk.h#L577)
- [`int fdk_object_get_property(const fdk_object *obj, const char *name, fdk_value *out)`](../include/fdk/fdk.h#L569)
- [`int fdk_object_n_children(const fdk_object *obj)`](../include/fdk/fdk.h#L343)
- [`int fdk_object_set_data(fdk_object *obj, const char *key, void *data, fdk_destroy_notify destroy)`](../include/fdk/fdk.h#L371)
- [`int fdk_object_set_parent(fdk_object *child, fdk_object *parent)`](../include/fdk/fdk.h#L340)
- [`int fdk_object_set_property(fdk_object *obj, const char *name, const fdk_value *v)`](../include/fdk/fdk.h#L564)
- [`int fdk_object_thaw_notify(fdk_object *obj)`](../include/fdk/fdk.h#L578)
- [`int fdk_open_uri(const char *uri)`](../include/fdk/fdk.h#L4556)
- [`uint64_t fdk_object_add_destroy_notify(fdk_object *obj, fdk_destroy_notify fn, void *user)`](../include/fdk/fdk.h#L361)
- [`void *fdk_object_class_data(fdk_object *obj, fdk_type_id ancestor)`](../include/fdk/fdk.h#L328)
- [`void *fdk_object_get_data(const fdk_object *obj, const char *key)`](../include/fdk/fdk.h#L373)
- [`void *fdk_object_interface(fdk_object *obj, fdk_type_id iface)`](../include/fdk/fdk.h#L331)
- [`void fdk_object_remove_destroy_notify(fdk_object *obj, uint64_t id)`](../include/fdk/fdk.h#L364)
- [`void fdk_object_unref(fdk_object *obj)`](../include/fdk/fdk.h#L316)

### P

- [`int fdk_paragraph_add_style(fdk_paragraph *p, const fdk_run_style *style)`](../include/fdk/fdk.h#L2413)
- [`int fdk_paragraph_add_tab_stop(fdk_paragraph *p, int position266, fdk_tab_align align)`](../include/fdk/fdk.h#L2440)
- [`int fdk_paragraph_caret_line(const fdk_paragraph *p, int byte)`](../include/fdk/fdk.h#L2467)
- [`bool fdk_paragraph_caret_rect(const fdk_paragraph *p, int byte, fdk_caret_affinity affinity, fdk_rect_266 *out)`](../include/fdk/fdk.h#L2463)
- [`void fdk_paragraph_clear_styles(fdk_paragraph *p)`](../include/fdk/fdk.h#L2414)
- [`void fdk_paragraph_clear_tabs(fdk_paragraph *p)`](../include/fdk/fdk.h#L2441)
- [`fdk_paragraph *fdk_paragraph_create(const char *utf8, int len)`](../include/fdk/fdk.h#L2410)
- [`void fdk_paragraph_destroy(fdk_paragraph *p)`](../include/fdk/fdk.h#L2411)
- [`bool fdk_paragraph_ellipsized(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2447)
- [`const fdk_font *fdk_paragraph_font(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2416)
- [`int fdk_paragraph_height_266(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2446)
- [`int fdk_paragraph_hit_test(const fdk_paragraph *p, int x266, int y266, fdk_caret_affinity *affinity)`](../include/fdk/fdk.h#L2458)
- [`bool fdk_paragraph_line(const fdk_paragraph *p, int index, fdk_line_info *out)`](../include/fdk/fdk.h#L2448)
- [`int fdk_paragraph_line_count(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2443)
- [`int fdk_paragraph_move_caret(const fdk_paragraph *p, int byte, fdk_caret_affinity affinity, fdk_caret_move move, fdk_caret_affinity *out_affinity)`](../include/fdk/fdk.h#L2476)
- [`int fdk_paragraph_selection_rects(const fdk_paragraph *p, int start, int end, fdk_rect_266 *out, int cap)`](../include/fdk/fdk.h#L2472)
- [`void fdk_paragraph_set_align(fdk_paragraph *p, fdk_text_align align)`](../include/fdk/fdk.h#L2429)
- [`void fdk_paragraph_set_direction(fdk_paragraph *p, fdk_text_direction dir)`](../include/fdk/fdk.h#L2428)
- [`void fdk_paragraph_set_ellipsis(fdk_paragraph *p, const char *utf8)`](../include/fdk/fdk.h#L2427)
- [`void fdk_paragraph_set_font(fdk_paragraph *p, const fdk_font *font)`](../include/fdk/fdk.h#L2415)
- [`void fdk_paragraph_set_indent(fdk_paragraph *p, int indent266)`](../include/fdk/fdk.h#L2422)
- [`void fdk_paragraph_set_line_break_flags(fdk_paragraph *p, int flags)`](../include/fdk/fdk.h#L2435)
- [`void fdk_paragraph_set_line_height(fdk_paragraph *p, int height266)`](../include/fdk/fdk.h#L2420)
- [`void fdk_paragraph_set_max_lines(fdk_paragraph *p, int lines)`](../include/fdk/fdk.h#L2425)
- [`void fdk_paragraph_set_vertical(fdk_paragraph *p, bool vertical)`](../include/fdk/fdk.h#L2432)
- [`void fdk_paragraph_set_width(fdk_paragraph *p, int width266)`](../include/fdk/fdk.h#L2418)
- [`int fdk_paragraph_width_266(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2445)
- [`void fdk_path_bounds(const fdk_path *path, double *x, double *y, double *w, double *h)`](../include/fdk/fdk.h#L1765)
- [`bool fdk_path_close(fdk_path *path)`](../include/fdk/fdk.h#L1762)
- [`int fdk_path_command_count(const fdk_path *path)`](../include/fdk/fdk.h#L1768)
- [`fdk_path *fdk_path_create(void)`](../include/fdk/fdk.h#L1752)
- [`bool fdk_path_cubic_to(fdk_path *path, double c1x, double c1y, double c2x, double c2y, double x, double y)`](../include/fdk/fdk.h#L1760)
- [`void fdk_path_destroy(fdk_path *path)`](../include/fdk/fdk.h#L1753)
- [`bool fdk_path_line_to(fdk_path *path, double x, double y)`](../include/fdk/fdk.h#L1757)
- [`bool fdk_path_move_to(fdk_path *path, double x, double y)`](../include/fdk/fdk.h#L1756)
- [`bool fdk_path_quadratic_to(fdk_path *path, double cx, double cy, double x, double y)`](../include/fdk/fdk.h#L1758)
- [`void fdk_path_reset(fdk_path *path)`](../include/fdk/fdk.h#L1755)
- [`bool fdk_path_stroke(const fdk_path *path, const fdk_stroke_style *style, fdk_path *out)`](../include/fdk/fdk.h#L1821)
- [`void fdk_player_cancel(fdk_player *player)`](../include/fdk/fdk.h#L3802)
- [`bool fdk_player_finished(const fdk_player *player)`](../include/fdk/fdk.h#L3813)
- [`void fdk_player_free(fdk_player *player)`](../include/fdk/fdk.h#L3815)
- [`fdk_player *fdk_player_new(const fdk_track *track, fdk_window *win, fdk_player_fn fn, void *user)`](../include/fdk/fdk.h#L3796)
- [`void fdk_player_pause(fdk_player *player)`](../include/fdk/fdk.h#L3800)
- [`void fdk_player_play(fdk_player *player)`](../include/fdk/fdk.h#L3799)
- [`bool fdk_player_playing(const fdk_player *player)`](../include/fdk/fdk.h#L3812)
- [`int fdk_player_retarget(fdk_player *player, const double *to, int n_values, double duration_s, fdk_curve curve)`](../include/fdk/fdk.h#L3806)
- [`int fdk_player_reverse(fdk_player *player)`](../include/fdk/fdk.h#L3811)
- [`double fdk_player_time(const fdk_player *player)`](../include/fdk/fdk.h#L3814)
- [`int fdk_plural_index(const char *lang, int n);`](../include/fdk/fdk_i18n.h#L55)
- [`size_t fdk_png_encode(const fdk_image *img, unsigned char **out)`](../include/fdk/fdk.h#L4204)
- [`bool fdk_post(void (*fn)(void *), void *user)`](../include/fdk/fdk.h#L3629)
- [`int fdk_primary_get_text(char *buf, size_t cap, int timeout_ms)`](../include/fdk/fdk.h#L4445)
- [`int fdk_primary_set_text(const char *utf8)`](../include/fdk/fdk.h#L4444)

### R

- [`const char *fdk_render_backend_name(void)`](../include/fdk/fdk.h#L3549)
- [`const fdk_resource *fdk_resource_find(const fdk_resource *table, size_t count, const char *name)`](../include/fdk/fdk.h#L4133)
- [`void fdk_radio_group(fdk_widget *radio, int id)`](../include/fdk/fdk.h#L3061)
### S

- [`void fdk_scene_capabilities(const fdk_scene *scene, fdk_window *win, fdk_scene_caps *caps)`](../include/fdk/fdk.h#L3482)
- [`fdk_scene *fdk_scene_create(void)`](../include/fdk/fdk.h#L3384)
- [`int fdk_scene_damage(fdk_scene *scene, int width, int height, fdk_rect *rects, int n)`](../include/fdk/fdk.h#L3453)
- [`void fdk_scene_destroy(fdk_scene *scene)`](../include/fdk/fdk.h#L3385)
- [`bool fdk_scene_draw(fdk_scene *scene, fdk_canvas *cv)`](../include/fdk/fdk.h#L3467)
- [`bool fdk_scene_draw_window(fdk_scene *scene, fdk_window *win)`](../include/fdk/fdk.h#L3475)
- [`fdk_color fdk_scene_get_background(const fdk_scene *scene)`](../include/fdk/fdk.h#L3461)
- [`void fdk_scene_invalidate_all(fdk_scene *scene)`](../include/fdk/fdk.h#L3455)
- [`fdk_scene_path fdk_scene_last_path(const fdk_scene *scene)`](../include/fdk/fdk.h#L3481)
- [`bool fdk_scene_readback(const fdk_scene *scene, fdk_window *win, fdk_image *out)`](../include/fdk/fdk.h#L3480)
- [`fdk_node *fdk_scene_root(fdk_scene *scene)`](../include/fdk/fdk.h#L3386)
- [`bool fdk_scene_set_background(fdk_scene *scene, fdk_color color)`](../include/fdk/fdk.h#L3460)
- [`void fdk_set_gpu(int enable)`](../include/fdk/fdk.h#L3241)
- [`int fdk_set_render_backend(fdk_render_backend backend)`](../include/fdk/fdk.h#L3547)
- [`int fdk_set_render_threads(int threads)`](../include/fdk/fdk.h#L3514)
- [`int fdk_set_shaper(fdk_shaper shaper)`](../include/fdk/fdk.h#L2244)
- [`void fdk_settings_close(fdk_settings *s)`](../include/fdk/fdk.h#L4071)
- [`const char *fdk_settings_get(fdk_settings *s, const char *key, const char *def)`](../include/fdk/fdk.h#L4072)
- [`bool fdk_settings_get_bool(fdk_settings *s, const char *key, bool def)`](../include/fdk/fdk.h#L4076)
- [`double fdk_settings_get_double(fdk_settings *s, const char *key, double def)`](../include/fdk/fdk.h#L4075)
- [`int fdk_settings_get_int(fdk_settings *s, const char *key, int def)`](../include/fdk/fdk.h#L4074)
- [`fdk_settings *fdk_settings_open(const char *app_id); /* NULL on failure */`](../include/fdk/fdk.h#L4070)
- [`int fdk_settings_save(fdk_settings *s)`](../include/fdk/fdk.h#L4082)
- [`int fdk_settings_set(fdk_settings *s, const char *key, const char *value)`](../include/fdk/fdk.h#L4078)
- [`int fdk_settings_set_bool(fdk_settings *s, const char *key, bool value)`](../include/fdk/fdk.h#L4081)
- [`int fdk_settings_set_double(fdk_settings *s, const char *key, double value)`](../include/fdk/fdk.h#L4080)
- [`int fdk_settings_set_int(fdk_settings *s, const char *key, int value)`](../include/fdk/fdk.h#L4079)
- [`size_t fdk_shape_arabic(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L78)
- [`size_t fdk_shape_indic(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L88)
- [`fdk_shaper fdk_shaper_last(void)`](../include/fdk/fdk.h#L2247)
- [`void fdk_shutdown(void)`](../include/fdk/fdk.h#L110)
- [`uint64_t fdk_signal_connect(fdk_object *obj, const char *detailed_signal, fdk_signal_fn fn, void *user)`](../include/fdk/fdk.h#L386)
- [`void fdk_signal_disconnect(fdk_object *obj, uint64_t id)`](../include/fdk/fdk.h#L389)
- [`bool fdk_signal_emit(fdk_object *obj, const char *detailed_signal, void *event)`](../include/fdk/fdk.h#L396)
- [`int fdk_signal_handler_block(fdk_object *obj, uint64_t id)`](../include/fdk/fdk.h#L392)
- [`int fdk_signal_handler_unblock(fdk_object *obj, uint64_t id)`](../include/fdk/fdk.h#L393)
- [`bool fdk_signal_has_handler(fdk_object *obj, const char *detailed_signal)`](../include/fdk/fdk.h#L398)
- [`int fdk_signal_n_handlers(fdk_object *obj)`](../include/fdk/fdk.h#L401)
- [`uint64_t fdk_signal_scope_connect(fdk_signal_scope *scope, fdk_object *obj, const char *detailed_signal, fdk_signal_fn fn, void *user)`](../include/fdk/fdk.h#L415)
- [`void fdk_signal_scope_destroy(fdk_signal_scope *scope)`](../include/fdk/fdk.h#L411)
- [`int fdk_signal_scope_n(fdk_signal_scope *scope)`](../include/fdk/fdk.h#L423)
- [`fdk_signal_scope *fdk_signal_scope_new(void)`](../include/fdk/fdk.h#L410)
- [`void fdk_signal_scope_prune(fdk_signal_scope *scope)`](../include/fdk/fdk.h#L420)
- [`void fdk_spring_init(fdk_spring *s, double value)`](../include/fdk/fdk.h#L3733)
- [`bool fdk_spring_set_physical(fdk_spring *s, double mass, double stiffness, double damping)`](../include/fdk/fdk.h#L3735)
- [`bool fdk_spring_set_response(fdk_spring *s, double response_s, double damping_fraction)`](../include/fdk/fdk.h#L3742)
- [`bool fdk_spring_settled(const fdk_spring *s, double epsilon)`](../include/fdk/fdk.h#L3750)
- [`double fdk_spring_step(fdk_spring *s, double dt_s)`](../include/fdk/fdk.h#L3746)
- [`void fdk_spring_target(fdk_spring *s, double target)`](../include/fdk/fdk.h#L3734)
- [`int fdk_str_append(fdk_str *s, const char *utf8, size_t len)`](../include/fdk/fdk.h#L3569)
- [`int fdk_str_append_char(fdk_str *s, uint32_t cp)`](../include/fdk/fdk.h#L3573)
- [`int fdk_str_append_str(fdk_str *s, const fdk_str *other)`](../include/fdk/fdk.h#L3570)
- [`int fdk_str_appendf(fdk_str *s, const char *fmt, ...)`](../include/fdk/fdk.h#L3571)
- [`void fdk_str_clear(fdk_str *s)`](../include/fdk/fdk.h#L3565)
- [`bool fdk_str_erase(fdk_str *s, size_t pos, size_t len)`](../include/fdk/fdk.h#L3575)
- [`void fdk_str_free(fdk_str *s)`](../include/fdk/fdk.h#L3564)
- [`void fdk_str_init(fdk_str *s)`](../include/fdk/fdk.h#L3563)
- [`int fdk_str_insert(fdk_str *s, size_t pos, const char *utf8, size_t len)`](../include/fdk/fdk.h#L3576)
- [`int fdk_str_reserve(fdk_str *s, size_t cap)`](../include/fdk/fdk.h#L3566)
- [`int fdk_str_set(fdk_str *s, const char *utf8, size_t len)`](../include/fdk/fdk.h#L3568)
- [`bool fdk_svg_animation_draw(const fdk_svg_animation *a, fdk_canvas *, int x, int y, int size, fdk_color current_color, double seconds)`](../include/fdk/fdk.h#L2517)
- [`bool fdk_svg_animation_draw_symbolic(const fdk_svg_animation *a, fdk_canvas *, int x, int y, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, double seconds)`](../include/fdk/fdk.h#L2519)
- [`double fdk_svg_animation_duration(const fdk_svg_animation *a)`](../include/fdk/fdk.h#L2515)
- [`fdk_anim_image *fdk_svg_animation_frames(const fdk_svg_animation *a, int size, fdk_color current_color, int fps)`](../include/fdk/fdk.h#L2522)
- [`void fdk_svg_animation_free(fdk_svg_animation *a)`](../include/fdk/fdk.h#L2514)
- [`fdk_svg_animation *fdk_svg_animation_load(const char *svg)`](../include/fdk/fdk.h#L2513)
- [`bool fdk_svg_animation_loops(const fdk_svg_animation *a)`](../include/fdk/fdk.h#L2516)
- [`int fdk_svg_hit_test(const fdk_svg_animation *a, int x, int y, int size, int px, int py, double seconds)`](../include/fdk/fdk.h#L2532)
- [`int fdk_svg_shape_count(const fdk_svg_animation *a)`](../include/fdk/fdk.h#L2534)
- [`char *fdk_svg_shape_id(const fdk_svg_animation *a, int index)`](../include/fdk/fdk.h#L2535)
- [`fdk_system_theme fdk_system_theme_get(void)`](../include/fdk/fdk.h#L1148)

### T

- [`double fdk_text_contrast(void)`](../include/fdk/fdk.h#L2553)
- [`double fdk_text_gamma(void)`](../include/fdk/fdk.h#L2552)
- [`void fdk_text_set_contrast(double contrast)`](../include/fdk/fdk.h#L2551)
- [`void fdk_text_set_gamma(double gamma)`](../include/fdk/fdk.h#L2550)
- [`void fdk_text_set_subpixel(fdk_subpixel mode)`](../include/fdk/fdk.h#L2581)
- [`fdk_subpixel fdk_text_subpixel(void)`](../include/fdk/fdk.h#L2582)
- [`int fdk_text_width(const fdk_font *font, const char *utf8, int len)`](../include/fdk/fdk.h#L2294)
- [`int fdk_text_width_266(const fdk_font *font, const char *utf8, int len)`](../include/fdk/fdk.h#L2295)
- [`void fdk_theme_default(fdk_theme *t)`](../include/fdk/fdk.h#L2666)
- [`int fdk_theme_load(fdk_theme *t, const char *path); /* .fdktheme, 0 on ok */`](../include/fdk/fdk.h#L2667)
- [`uint64_t fdk_time_ms(void)`](../include/fdk/fdk.h#L171)
- [`uint64_t fdk_time_us(void)`](../include/fdk/fdk.h#L173)
- [`fdk_timer fdk_timer_after(int delay_ms, void (*fn)(void *user), void *user)`](../include/fdk/fdk.h#L3654)
- [`void fdk_timer_cancel(fdk_timer id)`](../include/fdk/fdk.h#L3657)
- [`fdk_timer fdk_timer_every(int interval_ms, void (*fn)(void *user), void *user)`](../include/fdk/fdk.h#L3655)
- [`double fdk_track_duration(const fdk_track *track)`](../include/fdk/fdk.h#L3785)
- [`void fdk_track_free(fdk_track *track)`](../include/fdk/fdk.h#L3783)
- [`int fdk_track_n_values(const fdk_track *track)`](../include/fdk/fdk.h#L3784)
- [`int fdk_track_sample(const fdk_track *track, double time_s, double *out)`](../include/fdk/fdk.h#L3788)
- [`fdk_track *fdk_track_timeline(const fdk_keyframe *keys, int n_keys, int n_values)`](../include/fdk/fdk.h#L3778)
- [`fdk_track *fdk_track_tween(const double *from, const double *to, int n_values, double duration_s, fdk_curve curve)`](../include/fdk/fdk.h#L3780)
- [`fdk_tray_icon *fdk_tray_icon_create(const fdk_canvas *icon, const char *tooltip, void (*on_activate)(void *user), void *user)`](../include/fdk/fdk.h#L4565)
- [`void fdk_tray_icon_destroy(fdk_tray_icon *tray)`](../include/fdk/fdk.h#L4569)
- [`void fdk_tray_icon_set_icon(fdk_tray_icon *tray, const fdk_canvas *icon)`](../include/fdk/fdk.h#L4568)
- [`void *fdk_type_class_data(fdk_type_id type, fdk_type_id ancestor)`](../include/fdk/fdk.h#L266)
- [`int fdk_type_find_property(fdk_type_id type, const char *name)`](../include/fdk/fdk.h#L548)
- [`bool fdk_type_implements(fdk_type_id type, fdk_type_id iface)`](../include/fdk/fdk.h#L263)
- [`int fdk_type_install_property(fdk_type_id type, const fdk_property_info *info)`](../include/fdk/fdk.h#L540)
- [`void *fdk_type_interface_data(fdk_type_id type, fdk_type_id iface)`](../include/fdk/fdk.h#L269)
- [`bool fdk_type_is_a(fdk_type_id type, fdk_type_id ancestor)`](../include/fdk/fdk.h#L261)
- [`int fdk_type_n_properties(fdk_type_id type)`](../include/fdk/fdk.h#L545)
- [`const char *fdk_type_name(fdk_type_id type)`](../include/fdk/fdk.h#L258)
- [`fdk_type_id fdk_type_parent(fdk_type_id type)`](../include/fdk/fdk.h#L259)
- [`const fdk_property_info *fdk_type_property(fdk_type_id type, int index)`](../include/fdk/fdk.h#L546)
- [`fdk_type_id fdk_type_register(const fdk_type_info *info)`](../include/fdk/fdk.h#L255)

### U

- [`bool fdk_utf8_is_rtl(uint32_t cp);`](../include/fdk/fdk_unicode.h#L61)
- [`int fdk_ucd_version(void);`](../include/fdk/fdk_unicode.h#L120)
- [`int fdk_utf8_width(uint32_t cp);`](../include/fdk/fdk_unicode.h#L69)
- [`size_t fdk_utf8_case(const char *utf8, char *out, size_t cap, int mode);`](../include/fdk/fdk_unicode.h#L58)
- [`size_t fdk_utf8_normalize(const char *utf8, char *out, size_t cap, int form);`](../include/fdk/fdk_unicode.h#L98)
- [`uint32_t fdk_utf8_grapheme_next(const char *s, size_t *i);`](../include/fdk/fdk_unicode.h#L66)
- [`uint32_t fdk_utf8_lower(uint32_t cp);`](../include/fdk/fdk_unicode.h#L42)
- [`uint32_t fdk_utf8_next(const char *s, size_t *i);`](../include/fdk/fdk_unicode.h#L37)
- [`uint32_t fdk_utf8_upper(uint32_t cp);`](../include/fdk/fdk_unicode.h#L41)

### V

- [`bool fdk_value_as_bool(const fdk_value *v)`](../include/fdk/fdk.h#L493)
- [`bool fdk_value_equal(const fdk_value *a, const fdk_value *b)`](../include/fdk/fdk.h#L468)
- [`bool fdk_value_get_bool(const fdk_value *v)`](../include/fdk/fdk.h#L483)
- [`const char *fdk_value_get_string(const fdk_value *v)`](../include/fdk/fdk.h#L486)
- [`const char *fdk_version_string(void)`](../include/fdk/fdk.h#L66)
- [`double fdk_value_as_double(const fdk_value *v)`](../include/fdk/fdk.h#L495)
- [`double fdk_value_get_double(const fdk_value *v)`](../include/fdk/fdk.h#L485)
- [`fdk_object *fdk_value_get_object(const fdk_value *v)`](../include/fdk/fdk.h#L487)
- [`int fdk_value_as_string(const fdk_value *v, char *buf, size_t cap)`](../include/fdk/fdk.h#L504)
- [`int fdk_value_copy(fdk_value *dst, const fdk_value *src)`](../include/fdk/fdk.h#L465)
- [`int fdk_value_parse(fdk_value_type type, const char *text, fdk_value *out)`](../include/fdk/fdk.h#L506)
- [`int fdk_value_set_object(fdk_value *v, fdk_object *obj)`](../include/fdk/fdk.h#L478)
- [`int fdk_value_set_string(fdk_value *v, const char *utf8)`](../include/fdk/fdk.h#L477)
- [`int fdk_vec_insert(fdk_vec *v, size_t index, const void *elem)`](../include/fdk/fdk.h#L3597)
- [`int fdk_vec_push(fdk_vec *v, const void *elem); /* copies elem_size bytes */`](../include/fdk/fdk.h#L3596)
- [`int fdk_vec_reserve(fdk_vec *v, size_t cap)`](../include/fdk/fdk.h#L3595)
- [`int64_t fdk_value_as_int(const fdk_value *v)`](../include/fdk/fdk.h#L494)
- [`int64_t fdk_value_get_int(const fdk_value *v)`](../include/fdk/fdk.h#L484)
- [`uint32_t fdk_version_number(void)`](../include/fdk/fdk.h#L68)
- [`void *fdk_vec_at(const fdk_vec *v, size_t index)`](../include/fdk/fdk.h#L3602)
- [`void fdk_value_clear(fdk_value *v)`](../include/fdk/fdk.h#L461)
- [`void fdk_value_set_bool(fdk_value *v, bool b)`](../include/fdk/fdk.h#L474)
- [`void fdk_value_set_double(fdk_value *v, double d)`](../include/fdk/fdk.h#L476)
- [`void fdk_value_set_int(fdk_value *v, int64_t i)`](../include/fdk/fdk.h#L475)
- [`void fdk_vec_clear(fdk_vec *v)`](../include/fdk/fdk.h#L3600)
- [`void fdk_vec_free(fdk_vec *v)`](../include/fdk/fdk.h#L3594)
- [`void fdk_vec_init(fdk_vec *v, size_t elem_size)`](../include/fdk/fdk.h#L3593)
- [`void fdk_vec_remove(fdk_vec *v, size_t index)`](../include/fdk/fdk.h#L3598)
- [`void fdk_vec_remove_range(fdk_vec *v, size_t index, size_t count)`](../include/fdk/fdk.h#L3599)
- [`void fdk_vec_sort(fdk_vec *v, int (*cmp)(const void *, const void *))`](../include/fdk/fdk.h#L3603)

### W

- [`int fdk_layout_child(fdk_widget *child, int x, int y, int width, int height)`](../include/fdk/fdk.h#L2930)
- [`fdk_layout_manager *fdk_layout_custom_new(const fdk_layout_vtable *vt, void *user)`](../include/fdk/fdk.h#L2909)
- [`void fdk_layout_manager_unref(fdk_layout_manager *m)`](../include/fdk/fdk.h#L2917)
- [`void fdk_layout_measure_child(fdk_widget *child, int *width, int *height)`](../include/fdk/fdk.h#L2935)
- [`bool fdk_wait_event(fdk_event *out, int timeout_ms)`](../include/fdk/fdk.h#L1382)
- [`void fdk_weak_destroy(fdk_weak *w); /* free the handle itself */`](../include/fdk/fdk.h#L355)
- [`fdk_object *fdk_weak_get(fdk_weak *w)`](../include/fdk/fdk.h#L354)
- [`fdk_weak *fdk_weak_new(fdk_object *obj)`](../include/fdk/fdk.h#L353)
- [`fdk_widget *fdk_widget_add(fdk_widget *parent, fdk_widget_type type)`](../include/fdk/fdk.h#L2722)
- [`int fdk_widget_calendar_day(const fdk_widget *cal)`](../include/fdk/fdk.h#L3193)
- [`void fdk_widget_calendar_get(const fdk_widget *cal, int *year, int *month)`](../include/fdk/fdk.h#L3202)
- [`void fdk_widget_calendar_set(fdk_widget *cal, int year, int month)`](../include/fdk/fdk.h#L3192)
- [`bool fdk_widget_checked(const fdk_widget *w)`](../include/fdk/fdk.h#L2947)
- [`fdk_widget *fdk_widget_child_at(fdk_widget *w, int index)`](../include/fdk/fdk.h#L2969)
- [`int fdk_widget_child_count(const fdk_widget *w)`](../include/fdk/fdk.h#L2968)
- [`void fdk_widget_combo_set_editable(fdk_widget *w, bool editable)`](../include/fdk/fdk.h#L3119)
- [`fdk_widget *fdk_widget_create(fdk_window *win)`](../include/fdk/fdk.h#L2720)
- [`void fdk_widget_destroy(fdk_widget *w); /* unlinks + frees the subtree */`](../include/fdk/fdk.h#L2723)
- [`bool fdk_widget_dispatch(fdk_window *win, const fdk_event *ev)`](../include/fdk/fdk.h#L3208)
- [`bool fdk_widget_enabled(const fdk_widget *w)`](../include/fdk/fdk.h#L2970)
- [`void fdk_widget_entry_clear_selection(fdk_widget *entry)`](../include/fdk/fdk.h#L3019)
- [`void fdk_widget_entry_select(fdk_widget *entry, int from, int to)`](../include/fdk/fdk.h#L3016)
- [`const char *fdk_widget_entry_selected_text(fdk_widget *entry)`](../include/fdk/fdk.h#L3018)
- [`bool fdk_widget_expanded(const fdk_widget *expander)`](../include/fdk/fdk.h#L3123)
- [`void fdk_widget_focus(fdk_widget *w)`](../include/fdk/fdk.h#L2736)
- [`void fdk_widget_frame(fdk_window *win)`](../include/fdk/fdk.h#L3210)
- [`const fdk_image *fdk_widget_get_image(const fdk_widget *w)`](../include/fdk/fdk.h#L4197)
- [`fdk_widget_type fdk_widget_get_type(const fdk_widget *w)`](../include/fdk/fdk.h#L2725)
- [`void *fdk_widget_get_user_data(const fdk_widget *w)`](../include/fdk/fdk.h#L2974)
- [`bool fdk_widget_has_focus(const fdk_widget *w)`](../include/fdk/fdk.h#L2972)
- [`const fdk_image *fdk_widget_image(const fdk_widget *w)`](../include/fdk/fdk.h#L4587)
- [`void fdk_widget_invalidate(fdk_widget *)`](../include/fdk/fdk.h#L2812)
- [`int fdk_widget_list_add(fdk_widget *w, const char *utf8)`](../include/fdk/fdk.h#L3054)
- [`int fdk_widget_list_clear(fdk_widget *list)`](../include/fdk/fdk.h#L3082)
- [`int fdk_widget_list_count(const fdk_widget *w)`](../include/fdk/fdk.h#L3063)
- [`void fdk_widget_list_ensure_visible(fdk_widget *list, int index)`](../include/fdk/fdk.h#L3087)
- [`int fdk_widget_list_insert(fdk_widget *list, int index, const char *utf8)`](../include/fdk/fdk.h#L3084)
- [`const char *fdk_widget_list_item(const fdk_widget *w, int index)`](../include/fdk/fdk.h#L3064)
- [`int fdk_widget_list_remove(fdk_widget *list, int index)`](../include/fdk/fdk.h#L3083)
- [`int fdk_widget_list_set_item(fdk_widget *list, int index, const char *utf8)`](../include/fdk/fdk.h#L3085)
- [`fdk_widget *fdk_widget_menu_add(fdk_widget *bar, const char *title)`](../include/fdk/fdk.h#L4594)
- [`int fdk_widget_menu_item(fdk_widget *menu, const char *label, const char *shortcut)`](../include/fdk/fdk.h#L4603)
- [`int fdk_widget_menu_item_check(fdk_widget *menu, const char *label, const char *shortcut, bool checked)`](../include/fdk/fdk.h#L4604)
- [`bool fdk_widget_menu_item_checked(fdk_widget *menu, int index)`](../include/fdk/fdk.h#L4613)
- [`int fdk_widget_menu_item_radio(fdk_widget *menu, const char *label, const char *shortcut)`](../include/fdk/fdk.h#L4606)
- [`int fdk_widget_menu_item_separator(fdk_widget *menu)`](../include/fdk/fdk.h#L4608)
- [`void fdk_widget_menu_item_set_checked(fdk_widget *menu, int index, bool checked)`](../include/fdk/fdk.h#L4614)
- [`int fdk_widget_menu_item_submenu(fdk_widget *menu, const char *label, fdk_widget *submenu)`](../include/fdk/fdk.h#L4609)
- [`fdk_widget *fdk_widget_parent(fdk_widget *w)`](../include/fdk/fdk.h#L2730)
- [`void fdk_widget_rect(const fdk_widget *w, int *x, int *y, int *width, int *height)`](../include/fdk/fdk.h#L2728)
- [`void fdk_widget_remove_all_children(fdk_widget *w)`](../include/fdk/fdk.h#L2975)
- [`int fdk_widget_scroll(fdk_widget *w)`](../include/fdk/fdk.h#L3042)
- [`int fdk_widget_scroll_max(fdk_widget *w)`](../include/fdk/fdk.h#L3046)
- [`int fdk_widget_selected(fdk_widget *w)`](../include/fdk/fdk.h#L3205)
- [`int fdk_widget_selected_at(const fdk_widget *list, int occurrence)`](../include/fdk/fdk.h#L3090)
- [`int fdk_widget_selected_count(const fdk_widget *list)`](../include/fdk/fdk.h#L3089)
- [`void fdk_widget_set_active(fdk_widget *w, bool active)`](../include/fdk/fdk.h#L3125)
- [`int fdk_widget_set_anim_image(fdk_widget *w, const fdk_anim_image *a)`](../include/fdk/fdk.h#L4585)
- [`void fdk_widget_set_built_in_hscrollbar(fdk_widget *w, bool on)`](../include/fdk/fdk.h#L3092)
- [`void fdk_widget_set_built_in_scrollbar(fdk_widget *w, bool on)`](../include/fdk/fdk.h#L3091)
- [`void fdk_widget_set_checked(fdk_widget *w, bool checked)`](../include/fdk/fdk.h#L2946)
- [`int fdk_widget_set_cursor(fdk_widget *w, fdk_cursor cursor)`](../include/fdk/fdk.h#L2958)
- [`void fdk_widget_set_custom(fdk_widget *, const fdk_custom_hooks *, void *)`](../include/fdk/fdk.h#L2811)
- [`void fdk_widget_set_drag_source(fdk_widget *w, const char *const *mimes, int n_mimes, fdk_clipboard_provider payload, void *user)`](../include/fdk/fdk.h#L4341)
- [`void fdk_widget_set_drop_mimes(fdk_widget *w, const char *const *mimes, int n_mimes, fdk_drop_cb on_drop, void *user)`](../include/fdk/fdk.h#L4329)
- [`void fdk_widget_set_enabled(fdk_widget *w, bool enabled)`](../include/fdk/fdk.h#L2948)
- [`void fdk_widget_set_expand(fdk_widget *w, bool expand)`](../include/fdk/fdk.h#L2981)
- [`void fdk_widget_set_expand_weight(fdk_widget *w, int weight)`](../include/fdk/fdk.h#L3002)
- [`void fdk_widget_set_expanded(fdk_widget *expander, bool expanded)`](../include/fdk/fdk.h#L3122)
- [`void fdk_widget_set_grid(fdk_widget *w, int cols, int pad, int spacing)`](../include/fdk/fdk.h#L3025)
- [`void fdk_widget_set_handlers(fdk_widget *w, const fdk_widget_handlers *h, void *user)`](../include/fdk/fdk.h#L2950)
- [`int fdk_widget_set_image(fdk_widget *w, const fdk_image *img)`](../include/fdk/fdk.h#L4580)
- [`void fdk_widget_set_image_scaled(fdk_widget *w, bool scaled)`](../include/fdk/fdk.h#L4586)
- [`void fdk_widget_set_indeterminate(fdk_widget *w, bool indeterminate)`](../include/fdk/fdk.h#L3117)
- [`void fdk_widget_set_label_align(fdk_widget *label, fdk_align align)`](../include/fdk/fdk.h#L3161)
- [`void fdk_widget_set_label_ellipsize(fdk_widget *label, bool ellipsize)`](../include/fdk/fdk.h#L3160)
- [`void fdk_widget_set_label_selectable(fdk_widget *label, bool selectable)`](../include/fdk/fdk.h#L3162)
- [`void fdk_widget_set_label_wrap(fdk_widget *label, bool wrap)`](../include/fdk/fdk.h#L3159)
- [`void fdk_widget_set_layout(fdk_widget *w, fdk_direction dir, fdk_align align, int pad, int spacing)`](../include/fdk/fdk.h#L3020)
- [`int fdk_widget_set_layout_manager(fdk_widget *container, fdk_layout_manager *m)`](../include/fdk/fdk.h#L2922)
- [`void fdk_widget_set_margin(fdk_widget *w, int pixels)`](../include/fdk/fdk.h#L2999)
- [`void fdk_widget_set_max_length(fdk_widget *entry, int bytes)`](../include/fdk/fdk.h#L3015)
- [`void fdk_widget_set_max_size(fdk_widget *w, int width, int height)`](../include/fdk/fdk.h#L3001)
- [`void fdk_widget_set_min_size(fdk_widget *w, int width, int height)`](../include/fdk/fdk.h#L3000)
- [`void fdk_widget_set_multiselect(fdk_widget *list, bool multi)`](../include/fdk/fdk.h#L3088)
- [`void fdk_widget_set_password_mode(fdk_widget *entry, bool password)`](../include/fdk/fdk.h#L3014)
- [`void fdk_widget_set_placeholder(fdk_widget *entry, const char *text)`](../include/fdk/fdk.h#L3013)
- [`void fdk_widget_set_popup(fdk_widget *w, bool popup)`](../include/fdk/fdk.h#L3031)
- [`void fdk_widget_set_pos(fdk_widget *w, int x, int y)`](../include/fdk/fdk.h#L3030)
- [`void fdk_widget_set_progress(fdk_widget *w, double fraction)`](../include/fdk/fdk.h#L3116)
- [`void fdk_widget_set_scale(fdk_window *win, double scale)`](../include/fdk/fdk.h#L3038)
- [`void fdk_widget_set_scroll(fdk_widget *w, int px)`](../include/fdk/fdk.h#L3041)
- [`void fdk_widget_set_scrolled(fdk_widget *container, bool scrolled)`](../include/fdk/fdk.h#L3003)
- [`void fdk_widget_set_selected(fdk_widget *list, int index)`](../include/fdk/fdk.h#L3086)
- [`void fdk_widget_set_size(fdk_widget *w, int width, int height)`](../include/fdk/fdk.h#L2978)
- [`void fdk_widget_set_split_position(fdk_widget *split, double fraction)`](../include/fdk/fdk.h#L3157)
- [`void fdk_widget_set_text(fdk_widget *w, const char *utf8)`](../include/fdk/fdk.h#L2731)
- [`void fdk_widget_set_theme(fdk_window *win, const fdk_theme *theme)`](../include/fdk/fdk.h#L3034)
- [`void fdk_widget_set_thumb(fdk_widget *w, double ratio)`](../include/fdk/fdk.h#L3051)
- [`void fdk_widget_set_tooltip(fdk_widget *w, const char *text)`](../include/fdk/fdk.h#L3124)
- [`void fdk_widget_set_user_data(fdk_widget *w, void *data)`](../include/fdk/fdk.h#L2973)
- [`void fdk_widget_set_value(fdk_widget *w, double value)`](../include/fdk/fdk.h#L3049)
- [`void fdk_widget_set_vertical(fdk_widget *w, bool vertical)`](../include/fdk/fdk.h#L3115)
- [`void fdk_widget_set_visible(fdk_widget *w, bool visible)`](../include/fdk/fdk.h#L2949)
- [`void fdk_widget_slider_set_range(fdk_widget *w, double min, double max)`](../include/fdk/fdk.h#L3114)
- [`void fdk_widget_spin_set_range(fdk_widget *w, double min, double max)`](../include/fdk/fdk.h#L3118)
- [`double fdk_widget_split_position(const fdk_widget *split)`](../include/fdk/fdk.h#L3158)
- [`int fdk_widget_tab_scroll(const fdk_widget *tabs)`](../include/fdk/fdk.h#L3200)
- [`void fdk_widget_tab_scroll_by(fdk_widget *tabs, int pixels)`](../include/fdk/fdk.h#L3201)
- [`int fdk_widget_table_add_column(fdk_widget *table, const char *title)`](../include/fdk/fdk.h#L3187)
- [`int fdk_widget_table_add_row(fdk_widget *table, ...)`](../include/fdk/fdk.h#L3188)
- [`const char *fdk_widget_table_cell(fdk_widget *table, int row, int col)`](../include/fdk/fdk.h#L3189)
- [`void fdk_widget_table_clear(fdk_widget *)`](../include/fdk/fdk.h#L3183)
- [`void fdk_widget_table_get_sort(fdk_widget *table, int *column, bool *descending)`](../include/fdk/fdk.h#L3190)
- [`bool fdk_widget_table_remove_row(fdk_widget *, int row)`](../include/fdk/fdk.h#L3182)
- [`bool fdk_widget_table_set_cell(fdk_widget *, int row, int col, const char *)`](../include/fdk/fdk.h#L3181)
- [`int fdk_widget_tabs_add(fdk_widget *tabs, const char *label, bool closable)`](../include/fdk/fdk.h#L4627)
- [`void fdk_widget_tabs_remove(fdk_widget *tabs, int index)`](../include/fdk/fdk.h#L4631)
- [`bool fdk_widget_tabs_rename(fdk_widget *tabs, int index, const char *label)`](../include/fdk/fdk.h#L4629)
- [`void fdk_widget_tabs_select(fdk_widget *tabs, int index)`](../include/fdk/fdk.h#L4630)
- [`int fdk_widget_tabs_selected(const fdk_widget *tabs)`](../include/fdk/fdk.h#L4632)
- [`void fdk_widget_tabs_set_page(fdk_widget *tabs, int index, fdk_widget *page)`](../include/fdk/fdk.h#L4634)
- [`const char *fdk_widget_text(fdk_widget *w)`](../include/fdk/fdk.h#L2732)
- [`void fdk_widget_textedit_caret(fdk_widget *edit, int *byte_pos, int *line, int *column)`](../include/fdk/fdk.h#L4651)
- [`bool fdk_widget_textedit_modified(const fdk_widget *edit)`](../include/fdk/fdk.h#L4654)
- [`bool fdk_widget_textedit_replace_selection(fdk_widget *edit, const char *utf8)`](../include/fdk/fdk.h#L4649)
- [`void fdk_widget_textedit_select(fdk_widget *edit, int start_byte, int end_byte)`](../include/fdk/fdk.h#L4650)
- [`bool fdk_widget_textedit_selection(const fdk_widget *edit, int *start, int *end)`](../include/fdk/fdk.h#L4648)
- [`void fdk_widget_textedit_set_modified(fdk_widget *edit, bool modified)`](../include/fdk/fdk.h#L4653)
- [`void fdk_widget_textedit_set_wrap(fdk_widget *edit, bool wrap)`](../include/fdk/fdk.h#L4644)
- [`const char *fdk_widget_textedit_text(fdk_widget *edit)`](../include/fdk/fdk.h#L4643)
- [`fdk_widget *fdk_widget_toolbar_item_add(fdk_widget *toolbar, const char *text)`](../include/fdk/fdk.h#L3120)
- [`void fdk_widget_tree_clear(fdk_widget *)`](../include/fdk/fdk.h#L3186)
- [`bool fdk_widget_tree_remove(fdk_widget *, int row)`](../include/fdk/fdk.h#L3185)
- [`bool fdk_widget_tree_rename(fdk_widget *, int row, const char *)`](../include/fdk/fdk.h#L3184)
- [`int fdk_widget_tree_row_add(fdk_widget *tree, int parent_row, const char *text)`](../include/fdk/fdk.h#L3174)
- [`bool fdk_widget_tree_row_expanded(fdk_widget *tree, int row)`](../include/fdk/fdk.h#L3177)
- [`const char *fdk_widget_tree_row_text(fdk_widget *tree, int row)`](../include/fdk/fdk.h#L3176)
- [`void fdk_widget_tree_set_expanded(fdk_widget *tree, int row, bool open)`](../include/fdk/fdk.h#L3178)
- [`double fdk_widget_value(fdk_widget *w)`](../include/fdk/fdk.h#L3050)
- [`bool fdk_widget_visible(const fdk_widget *w)`](../include/fdk/fdk.h#L2971)
- [`uint64_t fdk_window_add_frame_callback(fdk_window *win, fdk_frame_fn fn, void *user)`](../include/fdk/fdk.h#L3707)
- [`void fdk_window_cancel_close(fdk_window *win)`](../include/fdk/fdk.h#L1008)
- [`fdk_canvas *fdk_window_canvas(fdk_window *win)`](../include/fdk/fdk.h#L1180)
- [`void fdk_window_content_rect(const fdk_window *win, int *x, int *y, int *w, int *h)`](../include/fdk/fdk.h#L996)
- [`fdk_window *fdk_window_create(const fdk_window_desc *desc)`](../include/fdk/fdk.h#L969)
- [`bool fdk_window_csd(const fdk_window *win)`](../include/fdk/fdk.h#L987)
- [`void fdk_window_destroy(fdk_window *win)`](../include/fdk/fdk.h#L973)
- [`bool fdk_window_frame_pending(fdk_window *win)`](../include/fdk/fdk.h#L3500)
- [`int fdk_window_frame_times(const fdk_window *win, fdk_frame_times *out)`](../include/fdk/fdk.h#L3713)
- [`int fdk_window_fullscreen(fdk_window *win, bool fullscreen)`](../include/fdk/fdk.h#L1055)
- [`int fdk_window_get_position(const fdk_window *win, int *x, int *y)`](../include/fdk/fdk.h#L1062)
- [`fdk_scene *fdk_window_get_scene(const fdk_window *win)`](../include/fdk/fdk.h#L3490)
- [`void fdk_window_get_size(fdk_window *win, int *width, int *height)`](../include/fdk/fdk.h#L976)
- [`bool fdk_window_gl_make_current(fdk_window *)`](../include/fdk/fdk.h#L3246)
- [`fdk_gl_proc fdk_window_gl_proc(fdk_window *, const char *name)`](../include/fdk/fdk.h#L3247)
- [`bool fdk_window_gl_swap(fdk_window *)`](../include/fdk/fdk.h#L3248)
- [`bool fdk_window_is_fullscreen(const fdk_window *win)`](../include/fdk/fdk.h#L1056)
- [`unsigned long fdk_window_last_present_pixels(fdk_window *win)`](../include/fdk/fdk.h#L3232)
- [`bool fdk_window_maximized(const fdk_window *win)`](../include/fdk/fdk.h#L1018)
- [`void fdk_window_minimize(fdk_window *win)`](../include/fdk/fdk.h#L1016)
- [`int fdk_window_output_at(const fdk_window *win, int index, fdk_output *out)`](../include/fdk/fdk.h#L1080)
- [`int fdk_window_output_count(const fdk_window *win)`](../include/fdk/fdk.h#L1079)
- [`void fdk_window_present(fdk_window *win)`](../include/fdk/fdk.h#L1185)
- [`void fdk_window_remove_frame_callback(fdk_window *win, uint64_t id)`](../include/fdk/fdk.h#L3710)
- [`void fdk_window_request_close(fdk_window *win)`](../include/fdk/fdk.h#L1006)
- [`double fdk_window_scale(const fdk_window *win)`](../include/fdk/fdk.h#L1183)
- [`int fdk_window_set_always_on_top(fdk_window *win, bool on_top)`](../include/fdk/fdk.h#L1063)
- [`void fdk_window_set_csd(fdk_window *win, bool csd)`](../include/fdk/fdk.h#L986)
- [`int fdk_window_set_cursor(fdk_window *win, fdk_cursor cursor)`](../include/fdk/fdk.h#L1176)
- [`int fdk_window_set_icon(fdk_window *win, const uint32_t *argb, int width, int height)`](../include/fdk/fdk.h#L1057)
- [`int fdk_window_set_max_size(fdk_window *win, int width, int height)`](../include/fdk/fdk.h#L1060)
- [`void fdk_window_set_maximized(fdk_window *win, bool maximize)`](../include/fdk/fdk.h#L1017)
- [`int fdk_window_set_min_size(fdk_window *win, int width, int height)`](../include/fdk/fdk.h#L1059)
- [`int fdk_window_set_opacity(fdk_window *win, double opacity)`](../include/fdk/fdk.h#L1071)
- [`int fdk_window_set_position(fdk_window *win, int x, int y)`](../include/fdk/fdk.h#L1061)
- [`bool fdk_window_set_scene(fdk_window *win, fdk_scene *scene)`](../include/fdk/fdk.h#L3489)
- [`void fdk_window_set_should_close(fdk_window *win)`](../include/fdk/fdk.h#L1003)
- [`void fdk_window_set_title(fdk_window *win, const char *title)`](../include/fdk/fdk.h#L975)
- [`int fdk_window_set_transient_for(fdk_window *win, fdk_window *parent)`](../include/fdk/fdk.h#L1070)
- [`bool fdk_window_should_close(fdk_window *win)`](../include/fdk/fdk.h#L1000)
