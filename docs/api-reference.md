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

[A](#a) [B](#b) [C](#c) [D](#d) [F](#f) [G](#g) [H](#h) [I](#i) [J](#j) [L](#l) [M](#m) [N](#n) [O](#o) [P](#p) [R](#r) [S](#s) [T](#t) [U](#u) [V](#v) [W](#w) [E](#e)

### A

- [`bool fdk_a11y_get(fdk_window *win, int index, fdk_a11y_node *out)`](../include/fdk/fdk.h#L3046)
- [`bool fdk_animation_start(fdk_animation *, double from, double to, unsigned duration_ms, fdk_curve curve, void (*update)(double, bool, void *), void *user)`](../include/fdk/fdk.h#L3958)
- [`bool fdk_font_covers(const fdk_font *font, uint32_t codepoint)`](../include/fdk/fdk.h#L2305)
- [`bool fdk_font_set_fallbacks(fdk_font *font, fdk_font *const *fallbacks, int count)`](../include/fdk/fdk.h#L2288)
- [`bool fdk_font_set_language(fdk_font *font, const char *language)`](../include/fdk/fdk.h#L2222)
- [`bool fdk_font_set_named_instance(fdk_font *font, int index)`](../include/fdk/fdk.h#L2259)
- [`bool fdk_font_set_system_fallback(fdk_font *font, bool on)`](../include/fdk/fdk.h#L2301)
- [`bool fdk_font_set_variation(fdk_font *font, uint32_t tag, double value)`](../include/fdk/fdk.h#L2243)
- [`bool fdk_font_system_fallback(const fdk_font *font)`](../include/fdk/fdk.h#L2302)
- [`char *fdk_arena_strdup(fdk_arena *a, const char *s)`](../include/fdk/fdk.h#L3870)
- [`const char *fdk_atspi_export(fdk_window *, const char *address)`](../include/fdk/fdk.h#L3043)
- [`const char *fdk_font_language(const fdk_font *font)`](../include/fdk/fdk.h#L2223)
- [`const fdk_font *fdk_font_for(const fdk_font *font, uint32_t codepoint)`](../include/fdk/fdk.h#L2309)
- [`const fdk_image *fdk_anim_image_render(fdk_anim_image *a, int frame)`](../include/fdk/fdk.h#L4716)
- [`double fdk_font_variation(const fdk_font *font, uint32_t tag)`](../include/fdk/fdk.h#L2246)
- [`fdk_anim_image *fdk_anim_image_load(const char *path)`](../include/fdk/fdk.h#L4705)
- [`fdk_arena *fdk_arena_create(size_t chunk)`](../include/fdk/fdk.h#L3868)
- [`int fdk_a11y_count(fdk_window *win)`](../include/fdk/fdk.h#L3044)
- [`int fdk_anim_image_frame_count(const fdk_anim_image *a)`](../include/fdk/fdk.h#L4709)
- [`int fdk_anim_image_frame_delay_ms(const fdk_anim_image *a, int frame)`](../include/fdk/fdk.h#L4712)
- [`int fdk_anim_image_height(const fdk_anim_image *a)`](../include/fdk/fdk.h#L4708)
- [`int fdk_anim_image_loop_count(const fdk_anim_image *a)`](../include/fdk/fdk.h#L4710)
- [`int fdk_anim_image_width(const fdk_anim_image *a)`](../include/fdk/fdk.h#L4707)
- [`int fdk_async_poll(void)`](../include/fdk/fdk.h#L4192)
- [`int fdk_font_fallback_count(const fdk_font *font)`](../include/fdk/fdk.h#L2294)
- [`int fdk_font_named_instances(const fdk_font *font, fdk_named_instance *out, int cap)`](../include/fdk/fdk.h#L2255)
- [`int fdk_font_variation_axes(const fdk_font *font, fdk_variation_axis *out, int cap)`](../include/fdk/fdk.h#L2239)
- [`void *fdk_arena_alloc(fdk_arena *a, size_t size, size_t align)`](../include/fdk/fdk.h#L3869)
- [`void fdk_anim_image_free(fdk_anim_image *a)`](../include/fdk/fdk.h#L4706)
- [`void fdk_animation_cancel(fdk_animation *)`](../include/fdk/fdk.h#L3961)
- [`void fdk_arena_destroy(fdk_arena *a)`](../include/fdk/fdk.h#L3873)
- [`void fdk_arena_reset(fdk_arena *a)`](../include/fdk/fdk.h#L3872)
- [`void fdk_async_wait_all(int timeout_ms)`](../include/fdk/fdk.h#L4195)

### B

- [`bool fdk_box_contains(fdk_round_box box, double x, double y)`](../include/fdk/fdk.h#L1714)
- [`const char *fdk_backend_name(void)`](../include/fdk/fdk.h#L113)
- [`fdk_binding *fdk_binding_new(fdk_object *source, const char *source_property, fdk_object *target, const char *target_property, bool bidirectional, fdk_binding_transform transform, void *user)`](../include/fdk/fdk.h#L599)
- [`int fdk_bidi_paragraph(const char *utf8);`](../include/fdk/fdk_unicode.h#L103)
- [`size_t fdk_bidi_reorder(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L117)
- [`size_t fdk_bidi_reorder_ex(const char *utf8, char *out, size_t cap, int base);`](../include/fdk/fdk_unicode.h#L112)
- [`void fdk_binding_unbind(fdk_binding *b)`](../include/fdk/fdk.h#L608)

### C

- [`bool fdk_canvas_attach_record(fdk_canvas *cv, fdk_record *record)`](../include/fdk/fdk.h#L5581)
- [`bool fdk_canvas_blit(fdk_canvas *dst, const fdk_canvas *src, int sx, int sy, int w, int h, int dx, int dy, fdk_raster_op op)`](../include/fdk/fdk.h#L5463)
- [`fdk_canvas *fdk_canvas_create16(int width, int height)`](../include/fdk/fdk.h#L4643)
- [`void fdk_canvas_detach_record(fdk_canvas *cv)`](../include/fdk/fdk.h#L5582)
- [`void fdk_canvas_draw_image16(fdk_canvas *cv, const fdk_image16 *img, int x, int y)`](../include/fdk/fdk.h#L4621)
- [`void fdk_canvas_draw_image16_at(fdk_canvas *cv, const fdk_image16 *img, double x, double y, double w, double h)`](../include/fdk/fdk.h#L4619)
- [`bool fdk_canvas_draw_image_projective(fdk_canvas *cv, const fdk_image *img, fdk_matrix3 m)`](../include/fdk/fdk.h#L5558)
- [`bool fdk_canvas_draw_svg(fdk_canvas *, int x, int y, int size, const char *svg, fdk_color current_color)`](../include/fdk/fdk.h#L2563)
- [`bool fdk_canvas_draw_svg_symbolic(fdk_canvas *, int x, int y, int size, const char *svg, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error)`](../include/fdk/fdk.h#L2570)
- [`bool fdk_canvas_fill_path_pattern(fdk_canvas *cv, const fdk_path *path, fdk_fill_rule rule, const fdk_pattern *pattern)`](../include/fdk/fdk.h#L5507)
- [`bool fdk_canvas_fill_rect_pattern(fdk_canvas *cv, int x, int y, int w, int h, const fdk_pattern *pattern)`](../include/fdk/fdk.h#L5509)
- [`int fdk_canvas_get_depth(const fdk_canvas *cv)`](../include/fdk/fdk.h#L4645)
- [`uint16_t *fdk_canvas_pixels16(fdk_canvas *cv)`](../include/fdk/fdk.h#L4651)
- [`bool fdk_canvas_pop_clip(fdk_canvas *cv)`](../include/fdk/fdk.h#L1718)
- [`bool fdk_canvas_push_clip(fdk_canvas *cv, fdk_round_box box)`](../include/fdk/fdk.h#L1717)
- [`bool fdk_canvas_replay(fdk_canvas *cv, const fdk_record *record)`](../include/fdk/fdk.h#L5583)
- [`int fdk_canvas_save_png16(fdk_canvas *cv, const char *path)`](../include/fdk/fdk.h#L4657)
- [`bool fdk_canvas_shadow(fdk_canvas *cv, fdk_round_box box, int dx, int dy, int blur, bool inner, fdk_color color)`](../include/fdk/fdk.h#L1732)
- [`void fdk_canvas_stroke_path_cosmetic(fdk_canvas *cv, const fdk_path *path, fdk_color color)`](../include/fdk/fdk.h#L5416)
- [`bool fdk_canvas_text_path(const fdk_font *font, const char *utf8, int len, double x, double y, fdk_path *out)`](../include/fdk/fdk.h#L5523)
- [`int fdk_canvas_to_image16(fdk_canvas *cv, fdk_image16 *out)`](../include/fdk/fdk.h#L4654)
- [`bool fdk_color_out(fdk_color c, fdk_color_space space, double *r, double *g, double *b, double *a)`](../include/fdk/fdk.h#L894)
- [`bool fdk_color_space_name(fdk_color_space space, const char **name)`](../include/fdk/fdk.h#L890)
- [`char *fdk_clipboard_read_text(int timeout_ms)`](../include/fdk/fdk.h#L2680)
- [`const char *fdk_catalog_get(const fdk_catalog *c, const char *key);`](../include/fdk/fdk_i18n.h#L43)
- [`const char *fdk_catalog_getn(const fdk_catalog *c, const char *key, int n, char *buf, size_t cap);`](../include/fdk/fdk_i18n.h#L49)
- [`const char *fdk_cpu_features(void)`](../include/fdk/fdk.h#L3792)
- [`double fdk_curve_sample(fdk_curve curve, double progress)`](../include/fdk/fdk.h#L3962)
- [`fdk_canvas *fdk_canvas_create(int width, int height)`](../include/fdk/fdk.h#L1674)
- [`fdk_catalog *fdk_catalog_load(const char *path);`](../include/fdk/fdk_i18n.h#L33)
- [`fdk_color *fdk_canvas_pixels(fdk_canvas *cv)`](../include/fdk/fdk.h#L1682)
- [`fdk_color fdk_color_in(fdk_color_space space, double r, double g, double b, double a)`](../include/fdk/fdk.h#L891)
- [`fdk_compose *fdk_compose_open(uint32_t (*resolve)(const char *name))`](../include/fdk/fdk_compose.h#L24)
- [`int fdk_canvas_damage_count(const fdk_canvas *cv)`](../include/fdk/fdk.h#L3478)
- [`int fdk_canvas_draw_shaped(fdk_canvas *cv, const fdk_font *font, int x, int y, const fdk_shaped_glyph *glyphs, size_t n, fdk_color color)`](../include/fdk/fdk.h#L2312)
- [`int fdk_canvas_draw_shaped_266(fdk_canvas *cv, const fdk_font *font, int x266, int y, const fdk_shaped_glyph *glyphs, size_t n, fdk_color color)`](../include/fdk/fdk.h#L2315)
- [`int fdk_canvas_draw_spans(fdk_canvas *, int x, int baseline, const fdk_text_span *, size_t count)`](../include/fdk/fdk.h#L2334)
- [`int fdk_canvas_draw_text(fdk_canvas *cv, const fdk_font *font, int x, int y, const char *utf8, int len, fdk_color color)`](../include/fdk/fdk.h#L2165)
- [`int fdk_canvas_draw_text_266(fdk_canvas *cv, const fdk_font *font, int x266, int y, const char *utf8, int len, fdk_color color)`](../include/fdk/fdk.h#L2171)
- [`int fdk_canvas_height(const fdk_canvas *cv)`](../include/fdk/fdk.h#L1678)
- [`int fdk_canvas_width(const fdk_canvas *cv)`](../include/fdk/fdk.h#L1677)
- [`int fdk_canvas_write_ppm(const fdk_canvas *cv, const char *path)`](../include/fdk/fdk.h#L2047)
- [`int fdk_catalog_nplurals(const fdk_catalog *c);`](../include/fdk/fdk_i18n.h#L39)
- [`int fdk_clipboard_get_text(char *buf, size_t cap, int timeout_ms)`](../include/fdk/fdk.h#L2678)
- [`int fdk_clipboard_set_file_list(const char *const *paths, int n_paths)`](../include/fdk/fdk.h#L4822)
- [`int fdk_clipboard_set_formats(const char *const *mimes, int n_mimes, fdk_clipboard_provider provider, void *user)`](../include/fdk/fdk.h#L4809)
- [`int fdk_clipboard_set_image(const fdk_image *img)`](../include/fdk/fdk.h#L4820)
- [`int fdk_clipboard_set_text(const char *utf8)`](../include/fdk/fdk.h#L2674)
- [`int fdk_compose_feed(fdk_compose *c, uint32_t keysym, char *out, size_t cap)`](../include/fdk/fdk_compose.h#L37)
- [`size_t fdk_canvas_stride(const fdk_canvas *cv)`](../include/fdk/fdk.h#L1680)
- [`unsigned char *fdk_clipboard_get_file_list(char ***out_paths, int *out_n, int timeout_ms)`](../include/fdk/fdk.h#L4823)
- [`unsigned char *fdk_clipboard_get_format(const char *mime, size_t *out_len, int timeout_ms)`](../include/fdk/fdk.h#L4816)
- [`unsigned char *fdk_clipboard_get_image(fdk_image *out, int timeout_ms)`](../include/fdk/fdk.h#L4821)
- [`void fdk_canvas_clear(fdk_canvas *cv, fdk_color color)`](../include/fdk/fdk.h#L1685)
- [`void fdk_canvas_damage_rect(const fdk_canvas *cv, int index, int *x, int *y, int *w, int *h)`](../include/fdk/fdk.h#L3479)
- [`void fdk_canvas_destroy(fdk_canvas *cv)`](../include/fdk/fdk.h#L1675)
- [`void fdk_canvas_draw_circle(fdk_canvas *cv, int cx, int cy, int r, fdk_color color) /* 1 px outline */`](../include/fdk/fdk.h#L1694)
- [`void fdk_canvas_draw_image(fdk_canvas *cv, const fdk_image *img, int x, int y)`](../include/fdk/fdk.h#L4734)
- [`void fdk_canvas_draw_image_at(fdk_canvas *cv, const fdk_image *img, double x, double y, double w, double h)`](../include/fdk/fdk.h#L4732)
- [`void fdk_canvas_draw_image_scaled(fdk_canvas *cv, const fdk_image *img, int x, int y, int w, int h)`](../include/fdk/fdk.h#L4735)
- [`void fdk_canvas_draw_line(fdk_canvas *cv, int x0, int y0, int x1, int y1, fdk_color color)`](../include/fdk/fdk.h#L1692)
- [`void fdk_canvas_draw_paragraph(fdk_canvas *cv, const fdk_paragraph *p, int x266, int y266)`](../include/fdk/fdk.h#L2530)
- [`void fdk_canvas_draw_rect(fdk_canvas *cv, int x, int y, int w, int h, fdk_color color) /* 1 px outline */`](../include/fdk/fdk.h#L1690)
- [`void fdk_canvas_draw_ring(fdk_canvas *cv, double cx, double cy, double r, double stroke, fdk_color color)`](../include/fdk/fdk.h#L1739)
- [`void fdk_canvas_draw_round_rect(fdk_canvas *cv, double x, double y, double w, double h, double radius, double stroke, fdk_color color)`](../include/fdk/fdk.h#L1744)
- [`void fdk_canvas_fill_circle(fdk_canvas *cv, int cx, int cy, int r, fdk_color color)`](../include/fdk/fdk.h#L1696)
- [`void fdk_canvas_fill_disc(fdk_canvas *cv, double cx, double cy, double r, fdk_color color)`](../include/fdk/fdk.h#L1737)
- [`void fdk_canvas_fill_path(fdk_canvas *cv, const fdk_path *path, fdk_fill_rule rule, fdk_color color)`](../include/fdk/fdk.h#L1791)
- [`void fdk_canvas_fill_rect(fdk_canvas *cv, int x, int y, int w, int h, fdk_color color)`](../include/fdk/fdk.h#L1688)
- [`void fdk_canvas_fill_round_rect(fdk_canvas *cv, double x, double y, double w, double h, double radius, fdk_color color)`](../include/fdk/fdk.h#L1741)
- [`void fdk_canvas_get_clip(fdk_canvas *cv, int *x, int *y, int *w, int *h)`](../include/fdk/fdk.h#L1849)
- [`void fdk_canvas_gradient(fdk_canvas *cv, fdk_round_box box, fdk_gradient gradient)`](../include/fdk/fdk.h#L1728)
- [`void fdk_canvas_invalidate(fdk_canvas *cv, int x, int y, int w, int h)`](../include/fdk/fdk.h#L3475)
- [`void fdk_canvas_paint_box(fdk_canvas *cv, fdk_round_box box, double stroke, fdk_color color)`](../include/fdk/fdk.h#L1712)
- [`void fdk_canvas_set_clip(fdk_canvas *cv, int x, int y, int w, int h)`](../include/fdk/fdk.h#L1848)
- [`void fdk_canvas_stroke_line(fdk_canvas *cv, double x0, double y0, double x1, double y1, double width, fdk_color color)`](../include/fdk/fdk.h#L1747)
- [`void fdk_canvas_stroke_path(fdk_canvas *cv, const fdk_path *path, const fdk_stroke_style *style, fdk_color color)`](../include/fdk/fdk.h#L1841)
- [`void fdk_catalog_destroy(fdk_catalog *c);`](../include/fdk/fdk_i18n.h#L35)
- [`void fdk_compose_close(fdk_compose *c)`](../include/fdk/fdk_compose.h#L26)

### D

- [`bool fdk_dialog_about(fdk_window *parent, const char *app, const char *version, const char *description, const char *link)`](../include/fdk/fdk.h#L5017)
- [`bool fdk_dialog_color(fdk_window *parent, const char *title, fdk_color initial, fdk_color *out)`](../include/fdk/fdk.h#L5020)
- [`bool fdk_dialog_confirm(fdk_window *parent, const char *title, const char *question)`](../include/fdk/fdk.h#L5015)
- [`bool fdk_dialog_font(fdk_window *parent, const char *title, int initial_size, char *family_out, size_t cap, int *size_out)`](../include/fdk/fdk.h#L5022)
- [`bool fdk_dialog_open_file(fdk_window *parent, const fdk_dialog_desc *desc, char *out, size_t cap)`](../include/fdk/fdk.h#L5038)
- [`bool fdk_dialog_save_file(fdk_window *parent, const fdk_dialog_desc *desc, char *out, size_t cap)`](../include/fdk/fdk.h#L5040)
- [`int fdk_design_load(fdk_design *out, const char *path)`](../include/fdk/fdk.h#L2795)
- [`int fdk_dialog_message(fdk_window *parent, const char *title, const char *text, fdk_dialog_icon icon)`](../include/fdk/fdk.h#L5013)
- [`int fdk_drag_set_filename(const char *name)`](../include/fdk/fdk.h#L4924)
- [`int fdk_drag_start(fdk_window *win, fdk_widget *source, const char *const *mimes, int n_mimes, fdk_clipboard_provider provider, void *user, fdk_drag_end_cb on_end)`](../include/fdk/fdk.h#L4868)
- [`int fdk_drop_set_save_dir(const char *path)`](../include/fdk/fdk.h#L4925)
- [`void fdk_design_current(fdk_design *out)`](../include/fdk/fdk.h#L2794)
- [`void fdk_design_init(fdk_design *out, fdk_style style, fdk_color accent)`](../include/fdk/fdk.h#L2793)

### E
- [`fdk_widget *fdk_emoji_chooser_popup(fdk_window *win, int x, int y)`](../include/fdk/fdk.h#L3239)

### F

- [`bool fdk_font_embedded_bitmaps(const fdk_font *font)`](../include/fdk/fdk.h#L2139)
- [`bool fdk_font_glyph_path(const fdk_font *font, uint32_t codepoint, fdk_path *out)`](../include/fdk/fdk.h#L5519)
- [`bool fdk_font_grid_fit(const fdk_font *font)`](../include/fdk/fdk.h#L2127)
- [`void fdk_font_set_embedded_bitmaps(fdk_font *font, bool on)`](../include/fdk/fdk.h#L2138)
- [`bool fdk_font_set_feature(fdk_font *font, uint32_t tag, uint32_t value)`](../include/fdk/fdk.h#L2209)
- [`bool fdk_utf8_grapheme_boundary(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2346)
- [`bool fdk_utf8_line_break_boundary(const char *utf8, int len, int at, int flags)`](../include/fdk/fdk.h#L2360)
- [`bool fdk_utf8_word_boundary(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2349)
- [`double fdk_font_pixel_height(const fdk_font *font)`](../include/fdk/fdk.h#L2120)
- [`fdk_font *fdk_font_load(const char *path, int face_index, int pixel_height)`](../include/fdk/fdk.h#L2096)
- [`fdk_font *fdk_font_load_default(int pixel_height)`](../include/fdk/fdk.h#L2108)
- [`fdk_font *fdk_font_load_default_px(double px)`](../include/fdk/fdk.h#L2109)
- [`fdk_font *fdk_font_load_px(const char *path, int face_index, double px)`](../include/fdk/fdk.h#L2100)
- [`int fdk_font_ascent(const fdk_font *font) /* px above the baseline */`](../include/fdk/fdk.h#L2141)
- [`int fdk_font_ascent_266(const fdk_font *font)`](../include/fdk/fdk.h#L2145)
- [`int fdk_font_descent(const fdk_font *font) /* px below the baseline */`](../include/fdk/fdk.h#L2142)
- [`int fdk_font_descent_266(const fdk_font *font)`](../include/fdk/fdk.h#L2146)
- [`int fdk_font_enumerate(fdk_font_info *out, int max_out)`](../include/fdk/fdk.h#L2091)
- [`int fdk_font_features(const fdk_font *font, uint32_t script, uint32_t *tags, int cap)`](../include/fdk/fdk.h#L2213)
- [`int fdk_font_line_height(const fdk_font *font)`](../include/fdk/fdk.h#L2143)
- [`int fdk_font_line_height_266(const fdk_font *font)`](../include/fdk/fdk.h#L2147)
- [`int fdk_font_set_size(fdk_font *font, int pixel_height)`](../include/fdk/fdk.h#L2118)
- [`int fdk_font_set_size_px(fdk_font *font, double px)`](../include/fdk/fdk.h#L2119)
- [`int fdk_utf8_next_grapheme(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2347)
- [`int fdk_utf8_next_line_break(const char *utf8, int len, int at, int flags)`](../include/fdk/fdk.h#L2361)
- [`int fdk_utf8_next_script_run(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2372)
- [`int fdk_utf8_next_word(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2350)
- [`int fdk_utf8_prev_grapheme(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2348)
- [`int fdk_utf8_prev_line_break(const char *utf8, int len, int at, int flags)`](../include/fdk/fdk.h#L2362)
- [`int fdk_utf8_prev_word(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2351)
- [`size_t fdk_font_shape(const fdk_font *font, const char *utf8, int len, fdk_shaped_glyph *out, size_t max, int flags)`](../include/fdk/fdk.h#L2197)
- [`uint32_t fdk_utf8_script(const char *utf8, int len, int at)`](../include/fdk/fdk.h#L2371)
- [`void fdk_font_destroy(fdk_font *font)`](../include/fdk/fdk.h#L2115)
- [`void fdk_font_get_info(const fdk_font *font, fdk_font_info *out)`](../include/fdk/fdk.h#L2113)
- [`void fdk_font_get_metrics(const fdk_font *font, fdk_font_metrics *out)`](../include/fdk/fdk.h#L2160)
- [`void fdk_font_set_grid_fit(fdk_font *font, bool on)`](../include/fdk/fdk.h#L2126)

### G

- [`fdk_shaper fdk_get_shaper(void)`](../include/fdk/fdk.h#L2275)
- [`bool fdk_gl_area_available(const fdk_widget *area)`](../include/fdk/fdk.h#L3549)
- [`fdk_widget *fdk_gl_area_create(fdk_widget *parent, int width, int height)`](../include/fdk/fdk.h#L3543)
- [`bool fdk_gl_area_image_from_texture(const fdk_widget *area, unsigned name, int w, int h, fdk_image *out)`](../include/fdk/fdk.h#L3570)
- [`unsigned fdk_gl_area_last_error(const fdk_widget *area)`](../include/fdk/fdk.h#L3555)
- [`bool fdk_gl_area_make_current(fdk_widget *area)`](../include/fdk/fdk.h#L3552)
- [`fdk_gl_proc fdk_gl_area_proc(const fdk_widget *area, const char *name)`](../include/fdk/fdk.h#L3554)
- [`void fdk_gl_area_release(fdk_widget *area)`](../include/fdk/fdk.h#L3553)
- [`void fdk_gl_area_render(fdk_widget *area)`](../include/fdk/fdk.h#L3557)
- [`bool fdk_gl_area_set_input(fdk_widget *area, fdk_gl_area_input_fn input, void *user)`](../include/fdk/fdk.h#L3547)
- [`bool fdk_gl_area_set_render(fdk_widget *area, fdk_gl_area_render_fn render, void *user)`](../include/fdk/fdk.h#L3544)
- [`bool fdk_gl_area_sync(const fdk_widget *area, int timeout_ms)`](../include/fdk/fdk.h#L3559)
- [`bool fdk_gl_area_texture_from_image(const fdk_widget *area, const fdk_image *img, unsigned *name)`](../include/fdk/fdk.h#L3568)
- [`bool fdk_gpu_active(const fdk_window *win)`](../include/fdk/fdk.h#L3493)
- [`int fdk_group_add(fdk_group *group, fdk_player *player)`](../include/fdk/fdk.h#L4108)
- [`void fdk_group_cancel(fdk_group *group)`](../include/fdk/fdk.h#L4112)
- [`bool fdk_group_finished(const fdk_group *group)`](../include/fdk/fdk.h#L4113)
- [`void fdk_group_free(fdk_group *group)`](../include/fdk/fdk.h#L4115)
- [`fdk_group *fdk_group_new(fdk_window *win, bool sequential)`](../include/fdk/fdk.h#L4106)
- [`void fdk_group_play(fdk_group *group)`](../include/fdk/fdk.h#L4111)

### H

- [`bool fdk_harfbuzz_available(void)`]
- [`void fdk_hyphenator_destroy(fdk_hyphenator *h)`](../include/fdk/fdk.h#L2400)
- [`fdk_hyphenator *fdk_hyphenator_load(const char *path)`](../include/fdk/fdk.h#L2398)
- [`fdk_hyphenator *fdk_hyphenator_load_mem(const void *data, size_t size)`](../include/fdk/fdk.h#L2399)
- [`void fdk_hyphenator_minima(const fdk_hyphenator *h, int *left, int *right)`](../include/fdk/fdk.h#L2405)
- [`int fdk_hyphenator_points(const fdk_hyphenator *h, const char *utf8, int len, int *out, int cap)`](../include/fdk/fdk.h#L2410)
- [`bool fdk_hyphenator_set_minima(fdk_hyphenator *h, int left, int right)`]
- [`bool fdk_hyphenator_stats(const fdk_hyphenator *h, int *patterns, int *exceptions)`](../include/fdk/fdk.h#L2379)(../include/fdk/fdk.h#L2381)(../include/fdk/fdk.h#L2299)

### I

- [`char *fdk_icon_lookup(const char *icon, int size)`](../include/fdk/fdk.h#L4774)
- [`char *fdk_icon_theme_lookup(const char *theme, const char *icon, int size)`](../include/fdk/fdk.h#L4763)
- [`fdk_anim_image *fdk_anim_image_load_mem(const void *data, size_t size)`](../include/fdk/fdk.h#L4533)
- [`fdk_font *fdk_font_load_mem(const void *data, size_t size, int face_index, double pixel_height)`](../include/fdk/fdk.h#L4530)
- [`void fdk_image16_free(fdk_image16 *img)`](../include/fdk/fdk.h#L4604)
- [`int fdk_image16_save_png(const fdk_image16 *img, const char *path)`](../include/fdk/fdk.h#L4610)
- [`int fdk_image16_to_image(const fdk_image16 *img, fdk_image *out)`](../include/fdk/fdk.h#L4608)
- [`void fdk_image_info_free(fdk_image_info *info)`](../include/fdk/fdk.h#L4517)
- [`const uint8_t *fdk_image_info_icc(const fdk_image_info *info, size_t *len)`](../include/fdk/fdk.h#L4520)
- [`bool fdk_image_info_icc_summary(const fdk_image_info *info, fdk_icc_summary *out)`](../include/fdk/fdk.h#L4522)
- [`fdk_image_info *fdk_image_info_load(const char *path)`](../include/fdk/fdk.h#L4516)
- [`bool fdk_image_info_text(const fdk_image_info *info, int index, const char **key, const char **value)`](../include/fdk/fdk.h#L4528)
- [`int fdk_image_info_text_count(const fdk_image_info *info)`](../include/fdk/fdk.h#L4527)
- [`int fdk_image_load16(const char *path, fdk_image16 *out)`](../include/fdk/fdk.h#L4602)
- [`fdk_image_request *fdk_image_load_async(const char *path, fdk_image_loaded_fn done, fdk_image_progress_fn progress, void *user)`](../include/fdk/fdk.h#L4679)
- [`int fdk_icon_load(const char *icon, int size, fdk_color current_color, fdk_image *out)`](../include/fdk/fdk.h#L4775)
- [`int fdk_icon_load_symbolic(const char *icon, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, fdk_image *out)`](../include/fdk/fdk.h#L4777)
- [`int fdk_icon_theme_load(const char *theme, const char *icon, int size, fdk_color current_color, fdk_image *out)`](../include/fdk/fdk.h#L4764)
- [`int fdk_icon_theme_load_symbolic(const char *theme, const char *icon, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, fdk_image *out)`](../include/fdk/fdk.h#L4771)
- [`int fdk_image_convert(struct fdk_image *img, fdk_color_space from)`](../include/fdk/fdk.h#L898)
- [`int fdk_image_load(const char *path, fdk_image *out)`](../include/fdk/fdk.h#L4473)
- [`int fdk_image_load_ex(const char *path, fdk_image *out, int flags)`](../include/fdk/fdk.h#L4482)
- [`int fdk_image_load_mem(const void *data, size_t size, fdk_image *out)`](../include/fdk/fdk.h#L4478)
- [`int fdk_image_load_mem16(const void *data, size_t size, fdk_image16 *out)`](../include/fdk/fdk.h#L4603)
- [`int fdk_image_load_mem_ex(const void *data, size_t size, fdk_image *out, int flags)`](../include/fdk/fdk.h#L4483)
- [`int fdk_image_save(const fdk_image *img, const char *path)`](../include/fdk/fdk.h#L4728)
- [`fdk_image_stream *fdk_image_stream_create(void)`](../include/fdk/fdk.h#L4571)
- [`void fdk_image_stream_destroy(fdk_image_stream *stream)`](../include/fdk/fdk.h#L4572)
- [`bool fdk_image_stream_finish(fdk_image_stream *stream)`](../include/fdk/fdk.h#L4578)
- [`const fdk_image *fdk_image_stream_image(const fdk_image_stream *stream)`](../include/fdk/fdk.h#L4584)
- [`bool fdk_image_stream_push(fdk_image_stream *stream, const void *data, size_t size)`](../include/fdk/fdk.h#L4575)
- [`fdk_stream_status fdk_image_stream_status(const fdk_image_stream *stream)`](../include/fdk/fdk.h#L4579)
- [`int fdk_init(fdk_platform preferred)`](../include/fdk/fdk.h#L107)
- [`void fdk_image_free(fdk_image *img)`](../include/fdk/fdk.h#L4474)
- [`void fdk_image_load_cancel(fdk_image_request *request)`](../include/fdk/fdk.h#L4681)
- [`void fdk_ime_disable(fdk_window *win)`](../include/fdk/fdk.h#L2865)
- [`void fdk_ime_enable(fdk_window *win)`](../include/fdk/fdk.h#L2843)

### J

- [`bool fdk_job_finished(const fdk_job *job)`](../include/fdk/fdk.h#L3930)
- [`bool fdk_job_free(fdk_job *job)`](../include/fdk/fdk.h#L3935)
- [`fdk_job *fdk_job_run(fdk_job_fn fn, fdk_job_done_fn done, void *user)`](../include/fdk/fdk.h#L3927)

### L

- [`const char *fdk_last_error(void)`](../include/fdk/fdk.h#L168)

### M

- [`bool fdk_map_remove(fdk_map *m, const char *key) /* true when it existed */`](../include/fdk/fdk.h#L3899)
- [`fdk_map *fdk_map_create(void)`](../include/fdk/fdk.h#L3895)
- [`double fdk_matrix3_determinant(fdk_matrix3 m)`](../include/fdk/fdk.h#L5543)
- [`fdk_matrix3 fdk_matrix3_from_affine(fdk_matrix a)`](../include/fdk/fdk.h#L5542)
- [`bool fdk_matrix3_from_quad(const double dst[8], fdk_matrix3 *out)`](../include/fdk/fdk.h#L5550)
- [`fdk_matrix3 fdk_matrix3_identity(void)`](../include/fdk/fdk.h#L5539)
- [`bool fdk_matrix3_invert(fdk_matrix3 m, fdk_matrix3 *out)`](../include/fdk/fdk.h#L5544)
- [`fdk_matrix3 fdk_matrix3_multiply(fdk_matrix3 a, fdk_matrix3 b)`](../include/fdk/fdk.h#L5541)
- [`bool fdk_matrix3_transform_point(fdk_matrix3 m, double *x, double *y)`](../include/fdk/fdk.h#L5547)
- [`fdk_widget *fdk_menu_context(fdk_window *win, int x, int y, fdk_widget *menu)`](../include/fdk/fdk.h#L5280)
- [`fdk_widget *fdk_menu_create(fdk_window *win)`](../include/fdk/fdk.h#L5279)
- [`int fdk_map_set(fdk_map *m, const char *key, void *value)`](../include/fdk/fdk.h#L3897)
- [`size_t fdk_map_count(const fdk_map *m)`](../include/fdk/fdk.h#L3900)
- [`void *fdk_map_get(const fdk_map *m, const char *key) /* NULL when absent */`](../include/fdk/fdk.h#L3898)
- [`void fdk_map_destroy(fdk_map *m)`](../include/fdk/fdk.h#L3896)
- [`void fdk_map_foreach(fdk_map *m, fdk_map_visit visit, void *user)`](../include/fdk/fdk.h#L3902)

### N

- [`bool fdk_next_event(fdk_event *out)`](../include/fdk/fdk.h#L1386)
- [`bool fdk_node_add(fdk_node *parent, fdk_node *child)`](../include/fdk/fdk.h#L3668)
- [`bool fdk_node_bounds(const fdk_node *node, double *x, double *y, double *w, double *h)`](../include/fdk/fdk.h#L3714)
- [`bool fdk_node_get_clip(const fdk_node *node, double *x, double *y, double *w, double *h)`](../include/fdk/fdk.h#L3690)
- [`bool fdk_node_is_layer(const fdk_node *node)`](../include/fdk/fdk.h#L3695)
- [`bool fdk_node_is_visible(const fdk_node *node)`](../include/fdk/fdk.h#L3693)
- [`bool fdk_node_set_blend(fdk_node *node, fdk_blend_mode mode)`](../include/fdk/fdk.h#L3686)
- [`bool fdk_node_set_circle(fdk_node *node, double cx, double cy, double radius, fdk_color fill)`](../include/fdk/fdk.h#L3699)
- [`bool fdk_node_set_clip(fdk_node *node, double x, double y, double w, double h)`](../include/fdk/fdk.h#L3689)
- [`bool fdk_node_set_image(fdk_node *node, const fdk_image *image, double x, double y, double w, double h)`](../include/fdk/fdk.h#L3709)
- [`bool fdk_node_set_layer(fdk_node *node, bool layer)`](../include/fdk/fdk.h#L3694)
- [`bool fdk_node_set_opacity(fdk_node *node, double opacity)`](../include/fdk/fdk.h#L3684)
- [`bool fdk_node_set_path(fdk_node *node, const fdk_path *path, fdk_color fill, fdk_color stroke, double stroke_width)`](../include/fdk/fdk.h#L3703)
- [`bool fdk_node_set_rect(fdk_node *node, double x, double y, double w, double h, double radius, fdk_color fill)`](../include/fdk/fdk.h#L3697)
- [`bool fdk_node_set_transform(fdk_node *node, fdk_matrix m)`](../include/fdk/fdk.h#L3681)
- [`bool fdk_node_set_visible(fdk_node *node, bool visible)`](../include/fdk/fdk.h#L3692)
- [`double fdk_node_get_opacity(const fdk_node *node)`](../include/fdk/fdk.h#L3685)
- [`fdk_blend_mode fdk_node_get_blend(const fdk_node *node)`](../include/fdk/fdk.h#L3687)
- [`fdk_matrix fdk_node_get_transform(const fdk_node *node)`](../include/fdk/fdk.h#L3682)
- [`fdk_node *fdk_node_create(fdk_scene *scene, fdk_node_kind kind)`](../include/fdk/fdk.h#L3660)
- [`fdk_node *fdk_node_create_child(fdk_node *parent, fdk_node_kind kind)`](../include/fdk/fdk.h#L3661)
- [`fdk_node *fdk_node_first_child(const fdk_node *node)`](../include/fdk/fdk.h#L3673)
- [`fdk_node *fdk_node_next(const fdk_node *node)`](../include/fdk/fdk.h#L3674)
- [`fdk_node *fdk_node_parent(const fdk_node *node)`](../include/fdk/fdk.h#L3672)
- [`fdk_node *fdk_node_previous(const fdk_node *node)`](../include/fdk/fdk.h#L3675)
- [`fdk_node_kind fdk_node_kind_of(const fdk_node *node)`](../include/fdk/fdk.h#L3677)
- [`fdk_scene *fdk_node_scene(const fdk_node *node)`](../include/fdk/fdk.h#L3679)
- [`int fdk_node_child_count(const fdk_node *node)`](../include/fdk/fdk.h#L3676)
- [`int fdk_notify(fdk_window *parent, const char *summary, const char *body, int timeout_ms)`](../include/fdk/fdk.h#L5074)
- [`void fdk_node_destroy(fdk_node *node)`](../include/fdk/fdk.h#L3664)
- [`void fdk_node_invalidate(fdk_node *node)`](../include/fdk/fdk.h#L3730)
- [`void fdk_node_remove(fdk_node *node)`](../include/fdk/fdk.h#L3671)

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
- [`int fdk_open_uri(const char *uri)`](../include/fdk/fdk.h#L5079)
- [`uint64_t fdk_object_add_destroy_notify(fdk_object *obj, fdk_destroy_notify fn, void *user)`](../include/fdk/fdk.h#L361)
- [`void *fdk_object_class_data(fdk_object *obj, fdk_type_id ancestor)`](../include/fdk/fdk.h#L328)
- [`void *fdk_object_get_data(const fdk_object *obj, const char *key)`](../include/fdk/fdk.h#L373)
- [`void *fdk_object_interface(fdk_object *obj, fdk_type_id iface)`](../include/fdk/fdk.h#L331)
- [`void fdk_object_remove_destroy_notify(fdk_object *obj, uint64_t id)`](../include/fdk/fdk.h#L364)
- [`void fdk_object_unref(fdk_object *obj)`](../include/fdk/fdk.h#L316)

### P

- [`int fdk_paragraph_add_style(fdk_paragraph *p, const fdk_run_style *style)`](../include/fdk/fdk.h#L2483)
- [`int fdk_paragraph_add_tab_stop(fdk_paragraph *p, int position266, fdk_tab_align align)`](../include/fdk/fdk.h#L2519)
- [`int fdk_paragraph_caret_line(const fdk_paragraph *p, int byte)`](../include/fdk/fdk.h#L2546)
- [`bool fdk_paragraph_caret_rect(const fdk_paragraph *p, int byte, fdk_caret_affinity affinity, fdk_rect_266 *out)`](../include/fdk/fdk.h#L2542)
- [`void fdk_paragraph_clear_styles(fdk_paragraph *p)`](../include/fdk/fdk.h#L2484)
- [`void fdk_paragraph_clear_tabs(fdk_paragraph *p)`](../include/fdk/fdk.h#L2520)
- [`fdk_paragraph *fdk_paragraph_create(const char *utf8, int len)`](../include/fdk/fdk.h#L2480)
- [`void fdk_paragraph_destroy(fdk_paragraph *p)`](../include/fdk/fdk.h#L2481)
- [`bool fdk_paragraph_ellipsized(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2526)
- [`const fdk_font *fdk_paragraph_font(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2486)
- [`int fdk_paragraph_height_266(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2525)
- [`int fdk_paragraph_hit_test(const fdk_paragraph *p, int x266, int y266, fdk_caret_affinity *affinity)`](../include/fdk/fdk.h#L2537)
- [`const fdk_hyphenator *fdk_paragraph_hyphenator(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2511)
- [`bool fdk_paragraph_line(const fdk_paragraph *p, int index, fdk_line_info *out)`](../include/fdk/fdk.h#L2527)
- [`int fdk_paragraph_line_count(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2522)
- [`int fdk_paragraph_move_caret(const fdk_paragraph *p, int byte, fdk_caret_affinity affinity, fdk_caret_move move, fdk_caret_affinity *out_affinity)`](../include/fdk/fdk.h#L2555)
- [`int fdk_paragraph_selection_rects(const fdk_paragraph *p, int start, int end, fdk_rect_266 *out, int cap)`](../include/fdk/fdk.h#L2551)
- [`void fdk_paragraph_set_align(fdk_paragraph *p, fdk_text_align align)`](../include/fdk/fdk.h#L2499)
- [`void fdk_paragraph_set_direction(fdk_paragraph *p, fdk_text_direction dir)`](../include/fdk/fdk.h#L2498)
- [`void fdk_paragraph_set_ellipsis(fdk_paragraph *p, const char *utf8)`](../include/fdk/fdk.h#L2497)
- [`void fdk_paragraph_set_font(fdk_paragraph *p, const fdk_font *font)`](../include/fdk/fdk.h#L2485)
- [`void fdk_paragraph_set_hyphenator(fdk_paragraph *p, const fdk_hyphenator *h)`](../include/fdk/fdk.h#L2510)
- [`void fdk_paragraph_set_indent(fdk_paragraph *p, int indent266)`](../include/fdk/fdk.h#L2492)
- [`void fdk_paragraph_set_line_break_flags(fdk_paragraph *p, int flags)`](../include/fdk/fdk.h#L2514)
- [`void fdk_paragraph_set_line_height(fdk_paragraph *p, int height266)`](../include/fdk/fdk.h#L2490)
- [`void fdk_paragraph_set_max_lines(fdk_paragraph *p, int lines)`](../include/fdk/fdk.h#L2495)
- [`void fdk_paragraph_set_vertical(fdk_paragraph *p, bool vertical)`](../include/fdk/fdk.h#L2505)
- [`void fdk_paragraph_set_width(fdk_paragraph *p, int width266)`](../include/fdk/fdk.h#L2488)
- [`int fdk_paragraph_width_266(const fdk_paragraph *p)`](../include/fdk/fdk.h#L2524)
- [`bool fdk_path_boolean(fdk_path_op op, const fdk_path *a, const fdk_path *b, fdk_fill_rule rule, fdk_path *out)`](../include/fdk/fdk.h#L5409)
- [`void fdk_path_bounds(const fdk_path *path, double *x, double *y, double *w, double *h)`](../include/fdk/fdk.h#L1779)
- [`bool fdk_path_bounds_exact(const fdk_path *path, double *x, double *y, double *w, double *h)`](../include/fdk/fdk.h#L5379)
- [`bool fdk_path_close(fdk_path *path)`](../include/fdk/fdk.h#L1776)
- [`int fdk_path_command_count(const fdk_path *path)`](../include/fdk/fdk.h#L1782)
- [`fdk_path *fdk_path_create(void)`](../include/fdk/fdk.h#L1766)
- [`bool fdk_path_cubic_to(fdk_path *path, double c1x, double c1y, double c2x, double c2y, double x, double y)`](../include/fdk/fdk.h#L1774)
- [`void fdk_path_destroy(fdk_path *path)`](../include/fdk/fdk.h#L1767)
- [`bool fdk_path_hit_test(const fdk_path *path, fdk_fill_rule rule, double x, double y)`](../include/fdk/fdk.h#L5381)
- [`int fdk_path_intersect(const fdk_path *a, const fdk_path *b, fdk_point *out, int max)`](../include/fdk/fdk.h#L5392)
- [`double fdk_path_length(const fdk_path *path)`](../include/fdk/fdk.h#L5370)
- [`bool fdk_path_line_to(fdk_path *path, double x, double y)`](../include/fdk/fdk.h#L1771)
- [`bool fdk_path_move_to(fdk_path *path, double x, double y)`](../include/fdk/fdk.h#L1770)
- [`bool fdk_path_point_at(const fdk_path *path, double distance, double *x, double *y, double *angle)`](../include/fdk/fdk.h#L5374)
- [`bool fdk_path_quadratic_to(fdk_path *path, double cx, double cy, double x, double y)`](../include/fdk/fdk.h#L1772)
- [`void fdk_path_reset(fdk_path *path)`](../include/fdk/fdk.h#L1769)
- [`bool fdk_path_stroke(const fdk_path *path, const fdk_stroke_style *style, fdk_path *out)`](../include/fdk/fdk.h#L1835)
- [`bool fdk_path_stroke_hit_test(const fdk_path *path, const fdk_stroke_style *style, double x, double y)`](../include/fdk/fdk.h#L5385)
- [`bool fdk_path_transform_projective(fdk_path *path, fdk_matrix3 m)`](../include/fdk/fdk.h#L5551)
- [`fdk_pattern *fdk_pattern_create_image(const fdk_image *image, fdk_pattern_extend extend)`](../include/fdk/fdk.h#L5502)
- [`fdk_pattern *fdk_pattern_create_linear(double x0, double y0, double x1, double y1, const fdk_pattern_stop *stops, int n_stops, fdk_pattern_extend extend)`](../include/fdk/fdk.h#L5494)
- [`fdk_pattern *fdk_pattern_create_radial(double cx0, double cy0, double r0, double cx1, double cy1, double r1, const fdk_pattern_stop *stops, int n_stops, fdk_pattern_extend extend)`](../include/fdk/fdk.h#L5497)
- [`fdk_pattern *fdk_pattern_create_solid(fdk_color color)`](../include/fdk/fdk.h#L5491)
- [`void fdk_pattern_destroy(fdk_pattern *pattern)`](../include/fdk/fdk.h#L5504)
- [`fdk_matrix fdk_pattern_get_matrix(const fdk_pattern *pattern)`](../include/fdk/fdk.h#L5506)
- [`bool fdk_pattern_set_matrix(fdk_pattern *pattern, fdk_matrix m)`](../include/fdk/fdk.h#L5505)
- [`void fdk_player_cancel(fdk_player *player)`](../include/fdk/fdk.h#L4090)
- [`bool fdk_player_finished(const fdk_player *player)`](../include/fdk/fdk.h#L4101)
- [`void fdk_player_free(fdk_player *player)`](../include/fdk/fdk.h#L4103)
- [`fdk_player *fdk_player_new(const fdk_track *track, fdk_window *win, fdk_player_fn fn, void *user)`](../include/fdk/fdk.h#L4084)
- [`void fdk_player_pause(fdk_player *player)`](../include/fdk/fdk.h#L4088)
- [`void fdk_player_play(fdk_player *player)`](../include/fdk/fdk.h#L4087)
- [`bool fdk_player_playing(const fdk_player *player)`](../include/fdk/fdk.h#L4100)
- [`int fdk_player_retarget(fdk_player *player, const double *to, int n_values, double duration_s, fdk_curve curve)`](../include/fdk/fdk.h#L4094)
- [`int fdk_player_reverse(fdk_player *player)`](../include/fdk/fdk.h#L4099)
- [`double fdk_player_time(const fdk_player *player)`](../include/fdk/fdk.h#L4102)
- [`int fdk_plural_index(const char *lang, int n);`](../include/fdk/fdk_i18n.h#L55)
- [`size_t fdk_png_encode(const fdk_image *img, unsigned char **out)`](../include/fdk/fdk.h#L4727)
- [`bool fdk_post(void (*fn)(void *), void *user)`](../include/fdk/fdk.h#L3917)
- [`int fdk_primary_get_text(char *buf, size_t cap, int timeout_ms)`](../include/fdk/fdk.h#L4968)
- [`int fdk_primary_set_text(const char *utf8)`](../include/fdk/fdk.h#L4967)

### R

- [`void fdk_record_clear(fdk_record *record)`](../include/fdk/fdk.h#L5577)
- [`int fdk_record_count(const fdk_record *record)`](../include/fdk/fdk.h#L5578)
- [`fdk_record *fdk_record_create(void)`](../include/fdk/fdk.h#L5575)
- [`void fdk_record_destroy(fdk_record *record)`](../include/fdk/fdk.h#L5576)
- [`bool fdk_record_export_svg(const fdk_record *record, int width, int height, const char *path)`](../include/fdk/fdk.h#L5610)
- [`char *fdk_record_to_svg(const fdk_record *record, int width, int height)`](../include/fdk/fdk.h#L5608)
- [`void fdk_region_bounds(const fdk_region *region, int *x, int *y, int *w, int *h)`](../include/fdk/fdk.h#L5443)
- [`bool fdk_region_contains_point(const fdk_region *region, int x, int y)`](../include/fdk/fdk.h#L5437)
- [`fdk_region *fdk_region_create(int x, int y, int w, int h)`](../include/fdk/fdk.h#L5424)
- [`fdk_region *fdk_region_create_empty(void)`](../include/fdk/fdk.h#L5425)
- [`void fdk_region_destroy(fdk_region *region)`](../include/fdk/fdk.h#L5426)
- [`bool fdk_region_equal(const fdk_region *a, const fdk_region *b)`](../include/fdk/fdk.h#L5445)
- [`bool fdk_region_intersect(fdk_region *dst, const fdk_region *src)`](../include/fdk/fdk.h#L5433)
- [`bool fdk_region_intersect_rect(fdk_region *region, int x, int y, int w, int h)`](../include/fdk/fdk.h#L5428)
- [`bool fdk_region_is_empty(const fdk_region *region)`](../include/fdk/fdk.h#L5438)
- [`int fdk_region_rect(const fdk_region *region, int index, int *x, int *y, int *w, int *h)`](../include/fdk/fdk.h#L5441)
- [`int fdk_region_rect_count(const fdk_region *region)`](../include/fdk/fdk.h#L5440)
- [`bool fdk_region_subtract(fdk_region *dst, const fdk_region *src)`](../include/fdk/fdk.h#L5434)
- [`bool fdk_region_subtract_rect(fdk_region *region, int x, int y, int w, int h)`](../include/fdk/fdk.h#L5429)
- [`void fdk_region_translate(fdk_region *region, int dx, int dy)`](../include/fdk/fdk.h#L5436)
- [`bool fdk_region_union(fdk_region *dst, const fdk_region *src)`](../include/fdk/fdk.h#L5432)
- [`bool fdk_region_union_rect(fdk_region *region, int x, int y, int w, int h)`](../include/fdk/fdk.h#L5427)
- [`bool fdk_region_xor(fdk_region *dst, const fdk_region *src)`](../include/fdk/fdk.h#L5435)
- [`const char *fdk_render_backend_name(void)`](../include/fdk/fdk.h#L3837)
- [`const fdk_resource *fdk_resource_find(const fdk_resource *table, size_t count, const char *name)`](../include/fdk/fdk.h#L4548)
- [`void fdk_radio_group(fdk_widget *radio, int id)`](../include/fdk/fdk.h#L3292)
### S

- [`void fdk_scene_capabilities(const fdk_scene *scene, fdk_window *win, fdk_scene_caps *caps)`](../include/fdk/fdk.h#L3754)
- [`fdk_scene *fdk_scene_create(void)`](../include/fdk/fdk.h#L3656)
- [`int fdk_scene_damage(fdk_scene *scene, int width, int height, fdk_rect *rects, int n)`](../include/fdk/fdk.h#L3725)
- [`void fdk_scene_destroy(fdk_scene *scene)`](../include/fdk/fdk.h#L3657)
- [`bool fdk_scene_draw(fdk_scene *scene, fdk_canvas *cv)`](../include/fdk/fdk.h#L3739)
- [`bool fdk_scene_draw_window(fdk_scene *scene, fdk_window *win)`](../include/fdk/fdk.h#L3747)
- [`fdk_color fdk_scene_get_background(const fdk_scene *scene)`](../include/fdk/fdk.h#L3733)
- [`bool fdk_scene_get_stats(const fdk_window *, fdk_scene_stats *out)`](../include/fdk/fdk.h#L3771)
- [`void fdk_scene_invalidate_all(fdk_scene *scene)`](../include/fdk/fdk.h#L3727)
- [`fdk_scene_path fdk_scene_last_path(const fdk_scene *scene)`](../include/fdk/fdk.h#L3753)
- [`bool fdk_scene_readback(const fdk_scene *scene, fdk_window *win, fdk_image *out)`](../include/fdk/fdk.h#L3752)
- [`fdk_node *fdk_scene_root(fdk_scene *scene)`](../include/fdk/fdk.h#L3658)
- [`bool fdk_scene_set_background(fdk_scene *scene, fdk_color color)`](../include/fdk/fdk.h#L3732)
- [`void fdk_set_gpu(int enable)`](../include/fdk/fdk.h#L3492)
- [`int fdk_set_render_backend(fdk_render_backend backend)`](../include/fdk/fdk.h#L3835)
- [`int fdk_set_render_threads(int threads)`](../include/fdk/fdk.h#L3802)
- [`int fdk_set_shaper(fdk_shaper shaper)`](../include/fdk/fdk.h#L2274)
- [`void fdk_settings_close(fdk_settings *s)`](../include/fdk/fdk.h#L4433)
- [`const char *fdk_settings_get(fdk_settings *s, const char *key, const char *def)`](../include/fdk/fdk.h#L4434)
- [`bool fdk_settings_get_bool(fdk_settings *s, const char *key, bool def)`](../include/fdk/fdk.h#L4438)
- [`double fdk_settings_get_double(fdk_settings *s, const char *key, double def)`](../include/fdk/fdk.h#L4437)
- [`int fdk_settings_get_int(fdk_settings *s, const char *key, int def)`](../include/fdk/fdk.h#L4436)
- [`fdk_settings *fdk_settings_open(const char *app_id) /* NULL on failure */`](../include/fdk/fdk.h#L4432)
- [`int fdk_settings_save(fdk_settings *s)`](../include/fdk/fdk.h#L4444)
- [`int fdk_settings_set(fdk_settings *s, const char *key, const char *value)`](../include/fdk/fdk.h#L4440)
- [`int fdk_settings_set_bool(fdk_settings *s, const char *key, bool value)`](../include/fdk/fdk.h#L4443)
- [`int fdk_settings_set_double(fdk_settings *s, const char *key, double value)`](../include/fdk/fdk.h#L4442)
- [`int fdk_settings_set_int(fdk_settings *s, const char *key, int value)`](../include/fdk/fdk.h#L4441)
- [`size_t fdk_shape_arabic(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L78)
- [`size_t fdk_shape_indic(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L88)
- [`fdk_shaper fdk_shaper_last(void)`](../include/fdk/fdk.h#L2277)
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
- [`void fdk_spring_init(fdk_spring *s, double value)`](../include/fdk/fdk.h#L4021)
- [`bool fdk_spring_set_physical(fdk_spring *s, double mass, double stiffness, double damping)`](../include/fdk/fdk.h#L4023)
- [`bool fdk_spring_set_response(fdk_spring *s, double response_s, double damping_fraction)`](../include/fdk/fdk.h#L4030)
- [`bool fdk_spring_settled(const fdk_spring *s, double epsilon)`](../include/fdk/fdk.h#L4038)
- [`double fdk_spring_step(fdk_spring *s, double dt_s)`](../include/fdk/fdk.h#L4034)
- [`void fdk_spring_target(fdk_spring *s, double target)`](../include/fdk/fdk.h#L4022)
- [`int fdk_state_machine_animate(fdk_state_machine *machine, const char *from, const char *event, double duration_s, fdk_curve curve, fdk_window *clock)`](../include/fdk/fdk.h#L4184)
- [`bool fdk_state_machine_animating(const fdk_state_machine *machine)`](../include/fdk/fdk.h#L4189)
- [`int fdk_state_machine_assign(fdk_state_machine *machine, const char *state, fdk_object *obj, const char *property, const fdk_value *value)`](../include/fdk/fdk.h#L4170)
- [`int fdk_state_machine_set_animation(fdk_state_machine *machine, double duration_s, fdk_curve curve, fdk_window *clock)`](../include/fdk/fdk.h#L4177)
- [`int fdk_str_append(fdk_str *s, const char *utf8, size_t len)`](../include/fdk/fdk.h#L3857)
- [`int fdk_str_append_char(fdk_str *s, uint32_t cp)`](../include/fdk/fdk.h#L3861)
- [`int fdk_str_append_str(fdk_str *s, const fdk_str *other)`](../include/fdk/fdk.h#L3858)
- [`int fdk_str_appendf(fdk_str *s, const char *fmt, ...)`](../include/fdk/fdk.h#L3859)
- [`void fdk_str_clear(fdk_str *s)`](../include/fdk/fdk.h#L3853)
- [`bool fdk_str_erase(fdk_str *s, size_t pos, size_t len)`](../include/fdk/fdk.h#L3863)
- [`void fdk_str_free(fdk_str *s)`](../include/fdk/fdk.h#L3852)
- [`void fdk_str_init(fdk_str *s)`](../include/fdk/fdk.h#L3851)
- [`int fdk_str_insert(fdk_str *s, size_t pos, const char *utf8, size_t len)`](../include/fdk/fdk.h#L3864)
- [`int fdk_str_reserve(fdk_str *s, size_t cap)`](../include/fdk/fdk.h#L3854)
- [`int fdk_str_set(fdk_str *s, const char *utf8, size_t len)`](../include/fdk/fdk.h#L3856)
- [`bool fdk_svg_animation_draw(const fdk_svg_animation *a, fdk_canvas *, int x, int y, int size, fdk_color current_color, double seconds)`](../include/fdk/fdk.h#L2596)
- [`bool fdk_svg_animation_draw_symbolic(const fdk_svg_animation *a, fdk_canvas *, int x, int y, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, double seconds)`](../include/fdk/fdk.h#L2598)
- [`double fdk_svg_animation_duration(const fdk_svg_animation *a)`](../include/fdk/fdk.h#L2594)
- [`fdk_anim_image *fdk_svg_animation_frames(const fdk_svg_animation *a, int size, fdk_color current_color, int fps)`](../include/fdk/fdk.h#L2601)
- [`void fdk_svg_animation_free(fdk_svg_animation *a)`](../include/fdk/fdk.h#L2593)
- [`fdk_svg_animation *fdk_svg_animation_load(const char *svg)`](../include/fdk/fdk.h#L2592)
- [`bool fdk_svg_animation_loops(const fdk_svg_animation *a)`](../include/fdk/fdk.h#L2595)
- [`int fdk_svg_hit_test(const fdk_svg_animation *a, int x, int y, int size, int px, int py, double seconds)`](../include/fdk/fdk.h#L2611)
- [`int fdk_svg_shape_count(const fdk_svg_animation *a)`](../include/fdk/fdk.h#L2613)
- [`char *fdk_svg_shape_id(const fdk_svg_animation *a, int index)`](../include/fdk/fdk.h#L2614)
- [`fdk_system_theme fdk_system_theme_get(void)`](../include/fdk/fdk.h#L1148)

### T

- [`double fdk_text_contrast(void)`](../include/fdk/fdk.h#L2632)
- [`double fdk_text_gamma(void)`](../include/fdk/fdk.h#L2631)
- [`void fdk_text_set_contrast(double contrast)`](../include/fdk/fdk.h#L2630)
- [`void fdk_text_set_gamma(double gamma)`](../include/fdk/fdk.h#L2629)
- [`void fdk_text_set_subpixel(fdk_subpixel mode)`](../include/fdk/fdk.h#L2660)
- [`fdk_subpixel fdk_text_subpixel(void)`](../include/fdk/fdk.h#L2661)
- [`int fdk_text_width(const fdk_font *font, const char *utf8, int len)`](../include/fdk/fdk.h#L2325)
- [`int fdk_text_width_266(const fdk_font *font, const char *utf8, int len)`](../include/fdk/fdk.h#L2326)
- [`void fdk_theme_default(fdk_theme *t)`](../include/fdk/fdk.h#L2767)
- [`int fdk_theme_load(fdk_theme *t, const char *path) /* .fdktheme, 0 on ok */`](../include/fdk/fdk.h#L2768)
- [`uint64_t fdk_time_ms(void)`](../include/fdk/fdk.h#L171)
- [`uint64_t fdk_time_us(void)`](../include/fdk/fdk.h#L173)
- [`fdk_timer fdk_timer_after(int delay_ms, void (*fn)(void *user), void *user)`](../include/fdk/fdk.h#L3942)
- [`void fdk_timer_cancel(fdk_timer id)`](../include/fdk/fdk.h#L3945)
- [`fdk_timer fdk_timer_every(int interval_ms, void (*fn)(void *user), void *user)`](../include/fdk/fdk.h#L3943)
- [`double fdk_track_duration(const fdk_track *track)`](../include/fdk/fdk.h#L4073)
- [`void fdk_track_free(fdk_track *track)`](../include/fdk/fdk.h#L4071)
- [`int fdk_track_n_values(const fdk_track *track)`](../include/fdk/fdk.h#L4072)
- [`int fdk_track_sample(const fdk_track *track, double time_s, double *out)`](../include/fdk/fdk.h#L4076)
- [`fdk_track *fdk_track_timeline(const fdk_keyframe *keys, int n_keys, int n_values)`](../include/fdk/fdk.h#L4066)
- [`fdk_track *fdk_track_tween(const double *from, const double *to, int n_values, double duration_s, fdk_curve curve)`](../include/fdk/fdk.h#L4068)
- [`fdk_tray_icon *fdk_tray_icon_create(const fdk_canvas *icon, const char *tooltip, void (*on_activate)(void *user), void *user)`](../include/fdk/fdk.h#L5088)
- [`void fdk_tray_icon_destroy(fdk_tray_icon *tray)`](../include/fdk/fdk.h#L5092)
- [`void fdk_tray_icon_set_icon(fdk_tray_icon *tray, const fdk_canvas *icon)`](../include/fdk/fdk.h#L5091)
- [`void fdk_tween_cancel(fdk_tween *tween)`](../include/fdk/fdk.h#L4148)
- [`int fdk_tween_count(const fdk_tween *tween)`](../include/fdk/fdk.h#L4152)
- [`bool fdk_tween_finished(const fdk_tween *tween)`](../include/fdk/fdk.h#L4151)
- [`void fdk_tween_free(fdk_tween *tween)`](../include/fdk/fdk.h#L4157)
- [`fdk_tween *fdk_tween_new(fdk_window *clock)`](../include/fdk/fdk.h#L4136)
- [`void fdk_tween_on_done(fdk_tween *tween, fdk_tween_fn done, void *user)`](../include/fdk/fdk.h#L4155)
- [`bool fdk_tween_playing(const fdk_tween *tween)`](../include/fdk/fdk.h#L4149)
- [`int fdk_tween_run(fdk_tween *tween, double duration_s, fdk_curve curve)`](../include/fdk/fdk.h#L4145)
- [`int fdk_tween_to(fdk_tween *tween, fdk_object *obj, const char *property, double to)`](../include/fdk/fdk.h#L4140)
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
- [`int fdk_vec_insert(fdk_vec *v, size_t index, const void *elem)`](../include/fdk/fdk.h#L3885)
- [`int fdk_vec_push(fdk_vec *v, const void *elem) /* copies elem_size bytes */`](../include/fdk/fdk.h#L3884)
- [`int fdk_vec_reserve(fdk_vec *v, size_t cap)`](../include/fdk/fdk.h#L3883)
- [`int64_t fdk_value_as_int(const fdk_value *v)`](../include/fdk/fdk.h#L494)
- [`int64_t fdk_value_get_int(const fdk_value *v)`](../include/fdk/fdk.h#L484)
- [`uint32_t fdk_version_number(void)`](../include/fdk/fdk.h#L68)
- [`void *fdk_vec_at(const fdk_vec *v, size_t index)`](../include/fdk/fdk.h#L3890)
- [`void fdk_value_clear(fdk_value *v)`](../include/fdk/fdk.h#L461)
- [`void fdk_value_set_bool(fdk_value *v, bool b)`](../include/fdk/fdk.h#L474)
- [`void fdk_value_set_double(fdk_value *v, double d)`](../include/fdk/fdk.h#L476)
- [`void fdk_value_set_int(fdk_value *v, int64_t i)`](../include/fdk/fdk.h#L475)
- [`void fdk_vec_clear(fdk_vec *v)`](../include/fdk/fdk.h#L3888)
- [`void fdk_vec_free(fdk_vec *v)`](../include/fdk/fdk.h#L3882)
- [`void fdk_vec_init(fdk_vec *v, size_t elem_size)`](../include/fdk/fdk.h#L3881)
- [`void fdk_vec_remove(fdk_vec *v, size_t index)`](../include/fdk/fdk.h#L3886)
- [`void fdk_vec_remove_range(fdk_vec *v, size_t index, size_t count)`](../include/fdk/fdk.h#L3887)
- [`void fdk_vec_sort(fdk_vec *v, int (*cmp)(const void *, const void *))`](../include/fdk/fdk.h#L3891)

### W

- [`int fdk_layout_child(fdk_widget *child, int x, int y, int width, int height)`](../include/fdk/fdk.h#L3031)
- [`fdk_layout_manager *fdk_layout_custom_new(const fdk_layout_vtable *vt, void *user)`](../include/fdk/fdk.h#L3010)
- [`void fdk_layout_manager_unref(fdk_layout_manager *m)`](../include/fdk/fdk.h#L3018)
- [`void fdk_layout_measure_child(fdk_widget *child, int *width, int *height)`](../include/fdk/fdk.h#L3036)
- [`bool fdk_wait_event(fdk_event *out, int timeout_ms)`](../include/fdk/fdk.h#L1393)
- [`void fdk_weak_destroy(fdk_weak *w); /* free the handle itself */`](../include/fdk/fdk.h#L355)
- [`fdk_object *fdk_weak_get(fdk_weak *w)`](../include/fdk/fdk.h#L354)
- [`fdk_weak *fdk_weak_new(fdk_object *obj)`](../include/fdk/fdk.h#L353)
- [`fdk_widget *fdk_widget_add(fdk_widget *parent, fdk_widget_type type)`](../include/fdk/fdk.h#L2823)
- [`int fdk_widget_button_box_add(fdk_widget *w, const char *label, int response)`](../include/fdk/fdk.h#L5236)
- [`int fdk_widget_calendar_day(const fdk_widget *cal)`](../include/fdk/fdk.h#L3429)
- [`void fdk_widget_calendar_get(const fdk_widget *cal, int *year, int *month)`](../include/fdk/fdk.h#L3438)
- [`void fdk_widget_calendar_set(fdk_widget *cal, int year, int month)`](../include/fdk/fdk.h#L3428)
- [`bool fdk_widget_checked(const fdk_widget *w)`](../include/fdk/fdk.h#L3048)
- [`fdk_widget *fdk_widget_child_at(fdk_widget *w, int index)`](../include/fdk/fdk.h#L3070)
- [`int fdk_widget_child_count(const fdk_widget *w)`](../include/fdk/fdk.h#L3069)
- [`fdk_color fdk_widget_color_button_color(const fdk_widget *w)`](../include/fdk/fdk.h#L5238)
- [`void fdk_widget_color_button_set_color(fdk_widget *w, fdk_color color)`](../include/fdk/fdk.h#L5237)
- [`void fdk_widget_combo_set_editable(fdk_widget *w, bool editable)`](../include/fdk/fdk.h#L3350)
- [`fdk_widget *fdk_widget_create(fdk_window *win)`](../include/fdk/fdk.h#L2821)
- [`fdk_widget *fdk_widget_date_entry_new(fdk_widget *parent)`](../include/fdk/fdk.h#L3158)
- [`void fdk_widget_destroy(fdk_widget *w) /* unlinks + frees the subtree */`](../include/fdk/fdk.h#L2824)
- [`void fdk_widget_dial_set_value(fdk_widget *w, double value)`](../include/fdk/fdk.h#L3178)
- [`double fdk_widget_dial_value(const fdk_widget *w)`](../include/fdk/fdk.h#L3179)
- [`bool fdk_widget_dispatch(fdk_window *win, const fdk_event *ev)`](../include/fdk/fdk.h#L3444)
- [`bool fdk_widget_emoji_chooser_choose(fdk_widget *w, int index)`](../include/fdk/fdk.h#L3245)
- [`int fdk_widget_emoji_chooser_count(const fdk_widget *w)`](../include/fdk/fdk.h#L3242)
- [`const char *fdk_widget_emoji_chooser_emoji(int index)`](../include/fdk/fdk.h#L3240)
- [`const char *fdk_widget_emoji_chooser_name(int index)`](../include/fdk/fdk.h#L3241)
- [`void fdk_widget_emoji_chooser_set_filter(fdk_widget *w, const char *text)`](../include/fdk/fdk.h#L3243)
- [`void fdk_widget_emoji_chooser_set_group(fdk_widget *w, int group)`](../include/fdk/fdk.h#L3244)
- [`int fdk_widget_emoji_count(void)`](../include/fdk/fdk.h#L3235)
- [`fdk_emoji_group fdk_widget_emoji_group_of(int index)`](../include/fdk/fdk.h#L3238)
- [`const char *fdk_widget_emoji_name(int index)`](../include/fdk/fdk.h#L3237)
- [`const char *fdk_widget_emoji_text(int index)`](../include/fdk/fdk.h#L3236)
- [`bool fdk_widget_enabled(const fdk_widget *w)`](../include/fdk/fdk.h#L3071)
- [`void fdk_widget_entry_clear_selection(fdk_widget *entry)`](../include/fdk/fdk.h#L3250)
- [`bool fdk_widget_entry_completing(const fdk_widget *entry)`](../include/fdk/fdk.h#L3156)
- [`const char *fdk_widget_entry_mask(const fdk_widget *entry)`](../include/fdk/fdk.h#L3149)
- [`bool fdk_widget_entry_mask_complete(const fdk_widget *entry)`](../include/fdk/fdk.h#L3150)
- [`void fdk_widget_entry_select(fdk_widget *entry, int from, int to)`](../include/fdk/fdk.h#L3247)
- [`const char *fdk_widget_entry_selected_text(fdk_widget *entry)`](../include/fdk/fdk.h#L3249)
- [`int fdk_widget_entry_set_completions(fdk_widget *entry, const char *const *items, int count)`](../include/fdk/fdk.h#L3154)
- [`int fdk_widget_entry_set_mask(fdk_widget *entry, const char *mask)`](../include/fdk/fdk.h#L3148)
- [`void fdk_widget_entry_set_validator(fdk_widget *entry, fdk_entry_validator validate, void *user)`](../include/fdk/fdk.h#L3151)
- [`bool fdk_widget_entry_valid(const fdk_widget *entry)`](../include/fdk/fdk.h#L3153)
- [`bool fdk_widget_expanded(const fdk_widget *expander)`](../include/fdk/fdk.h#L3354)
- [`const char *fdk_widget_file_button_path(const fdk_widget *w)`](../include/fdk/fdk.h#L5243)
- [`void fdk_widget_file_button_set_filters(fdk_widget *w, const char *filters)`](../include/fdk/fdk.h#L5244)
- [`void fdk_widget_file_button_set_path(fdk_widget *w, const char *path)`](../include/fdk/fdk.h#L5242)
- [`void fdk_widget_file_button_set_save(fdk_widget *w, bool save)`](../include/fdk/fdk.h#L5245)
- [`void fdk_widget_focus(fdk_widget *w)`](../include/fdk/fdk.h#L2837)
- [`bool fdk_widget_font_button_font(const fdk_widget *w, char *family, size_t cap, int *size)`](../include/fdk/fdk.h#L5240)
- [`void fdk_widget_font_button_set_font(fdk_widget *w, const char *family, int size)`](../include/fdk/fdk.h#L5239)
- [`int fdk_widget_form_add(fdk_widget *form, const char *label, fdk_widget *field)`](../include/fdk/fdk.h#L3213)
- [`int fdk_widget_form_add_row(fdk_widget *form, fdk_widget *widget)`](../include/fdk/fdk.h#L3214)
- [`void fdk_widget_frame(fdk_window *win)`](../include/fdk/fdk.h#L3446)
- [`const fdk_image *fdk_widget_get_image(const fdk_widget *w)`](../include/fdk/fdk.h#L4720)
- [`fdk_widget_type fdk_widget_get_type(const fdk_widget *w)`](../include/fdk/fdk.h#L2826)
- [`void *fdk_widget_get_user_data(const fdk_widget *w)`](../include/fdk/fdk.h#L3075)
- [`bool fdk_widget_has_focus(const fdk_widget *w)`](../include/fdk/fdk.h#L3073)
- [`const fdk_image *fdk_widget_image(const fdk_widget *w)`](../include/fdk/fdk.h#L5134)
- [`fdk_image_fit fdk_widget_image_fit(const fdk_widget *w)`](../include/fdk/fdk.h#L5133)
- [`int fdk_widget_image_set_fit(fdk_widget *w, fdk_image_fit fit)`](../include/fdk/fdk.h#L5132)
- [`int fdk_widget_infobar_add_button(fdk_widget *w, const char *label, int response)`](../include/fdk/fdk.h#L5176)
- [`fdk_infobar_kind fdk_widget_infobar_kind(const fdk_widget *w)`](../include/fdk/fdk.h#L5175)
- [`int fdk_widget_infobar_response(fdk_widget *w, int button)`](../include/fdk/fdk.h#L5177)
- [`bool fdk_widget_infobar_revealed(const fdk_widget *w)`](../include/fdk/fdk.h#L5181)
- [`void fdk_widget_infobar_set_kind(fdk_widget *w, fdk_infobar_kind kind)`](../include/fdk/fdk.h#L5174)
- [`void fdk_widget_infobar_set_revealed(fdk_widget *w, bool revealed)`](../include/fdk/fdk.h#L5180)
- [`void fdk_widget_infobar_set_show_close_button(fdk_widget *w, bool show)`](../include/fdk/fdk.h#L5178)
- [`bool fdk_widget_infobar_show_close_button(const fdk_widget *w)`](../include/fdk/fdk.h#L5179)
- [`void fdk_widget_invalidate(fdk_widget *)`](../include/fdk/fdk.h#L2913)
- [`void fdk_widget_keyseq_get(const fdk_widget *w, uint32_t *mods, fdk_key *key, uint32_t *codepoint)`](../include/fdk/fdk.h#L3184)
- [`bool fdk_widget_keyseq_recording(const fdk_widget *w)`](../include/fdk/fdk.h#L3186)
- [`void fdk_widget_keyseq_set(fdk_widget *w, uint32_t mods, fdk_key key, uint32_t codepoint)`](../include/fdk/fdk.h#L3182)
- [`int fdk_widget_lcd_digits(const fdk_widget *w, int *decimals)`](../include/fdk/fdk.h#L5157)
- [`int fdk_widget_lcd_set_digits(fdk_widget *w, int digits, int decimals)`](../include/fdk/fdk.h#L5156)
- [`void fdk_widget_lcd_set_value(fdk_widget *w, double value)`](../include/fdk/fdk.h#L5154)
- [`double fdk_widget_lcd_value(const fdk_widget *w)`](../include/fdk/fdk.h#L5155)
- [`int fdk_widget_level_blocks(const fdk_widget *w)`](../include/fdk/fdk.h#L5145)
- [`bool fdk_widget_level_inverted(const fdk_widget *w)`](../include/fdk/fdk.h#L5147)
- [`void fdk_widget_level_set_blocks(fdk_widget *w, int blocks)`](../include/fdk/fdk.h#L5144)
- [`void fdk_widget_level_set_inverted(fdk_widget *w, bool inverted)`](../include/fdk/fdk.h#L5146)
- [`void fdk_widget_level_set_range(fdk_widget *w, double min, double max)`](../include/fdk/fdk.h#L5143)
- [`void fdk_widget_level_set_value(fdk_widget *w, double value)`](../include/fdk/fdk.h#L5141)
- [`double fdk_widget_level_value(const fdk_widget *w)`](../include/fdk/fdk.h#L5142)
- [`int fdk_widget_list_add(fdk_widget *w, const char *utf8)`](../include/fdk/fdk.h#L3285)
- [`int fdk_widget_list_clear(fdk_widget *list)`](../include/fdk/fdk.h#L3313)
- [`int fdk_widget_list_count(const fdk_widget *w)`](../include/fdk/fdk.h#L3294)
- [`void fdk_widget_list_ensure_visible(fdk_widget *list, int index)`](../include/fdk/fdk.h#L3318)
- [`int fdk_widget_list_insert(fdk_widget *list, int index, const char *utf8)`](../include/fdk/fdk.h#L3315)
- [`const char *fdk_widget_list_item(const fdk_widget *w, int index)`](../include/fdk/fdk.h#L3295)
- [`int fdk_widget_list_remove(fdk_widget *list, int index)`](../include/fdk/fdk.h#L3314)
- [`int fdk_widget_list_set_item(fdk_widget *list, int index, const char *utf8)`](../include/fdk/fdk.h#L3316)
- [`fdk_widget *fdk_widget_menu_add(fdk_widget *bar, const char *title)`](../include/fdk/fdk.h#L5253)
- [`int fdk_widget_menu_button_add(fdk_widget *w, const char *label)`](../include/fdk/fdk.h#L5234)
- [`int fdk_widget_menu_item(fdk_widget *menu, const char *label, const char *shortcut)`](../include/fdk/fdk.h#L5262)
- [`int fdk_widget_menu_item_check(fdk_widget *menu, const char *label, const char *shortcut, bool checked)`](../include/fdk/fdk.h#L5263)
- [`bool fdk_widget_menu_item_checked(fdk_widget *menu, int index)`](../include/fdk/fdk.h#L5272)
- [`int fdk_widget_menu_item_radio(fdk_widget *menu, const char *label, const char *shortcut)`](../include/fdk/fdk.h#L5265)
- [`int fdk_widget_menu_item_separator(fdk_widget *menu)`](../include/fdk/fdk.h#L5267)
- [`void fdk_widget_menu_item_set_checked(fdk_widget *menu, int index, bool checked)`](../include/fdk/fdk.h#L5273)
- [`int fdk_widget_menu_item_submenu(fdk_widget *menu, const char *label, fdk_widget *submenu)`](../include/fdk/fdk.h#L5268)
- [`fdk_widget *fdk_widget_menu_popup(fdk_widget *menu)`](../include/fdk/fdk.h#L5285)
- [`fdk_widget *fdk_widget_parent(fdk_widget *w)`](../include/fdk/fdk.h#L2831)
- [`void fdk_widget_picker_set_title(fdk_widget *w, const char *title)`](../include/fdk/fdk.h#L5246)
- [`void fdk_widget_range_get(const fdk_widget *w, double *low, double *high)`](../include/fdk/fdk.h#L3181)
- [`void fdk_widget_range_set(fdk_widget *w, double low, double high)`](../include/fdk/fdk.h#L3180)
- [`void fdk_widget_rect(const fdk_widget *w, int *x, int *y, int *width, int *height)`](../include/fdk/fdk.h#L2829)
- [`void fdk_widget_remove_all_children(fdk_widget *w)`](../include/fdk/fdk.h#L3076)
- [`bool fdk_widget_revealer_reveal_child(const fdk_widget *revealer)`](../include/fdk/fdk.h#L3212)
- [`void fdk_widget_revealer_set_reveal_child(fdk_widget *revealer, bool reveal)`](../include/fdk/fdk.h#L3211)
- [`int fdk_widget_richtext_link_count(fdk_widget *w)`](../include/fdk/fdk.h#L5201)
- [`bool fdk_widget_richtext_link_range(fdk_widget *w, int index, int *start, int *end)`](../include/fdk/fdk.h#L5203)
- [`const char *fdk_widget_richtext_link_uri(fdk_widget *w, int index)`](../include/fdk/fdk.h#L5202)
- [`int fdk_widget_richtext_set_markup(fdk_widget *w, const char *markup)`](../include/fdk/fdk.h#L5200)
- [`int fdk_widget_scroll(fdk_widget *w)`](../include/fdk/fdk.h#L3273)
- [`int fdk_widget_scroll_max(fdk_widget *w)`](../include/fdk/fdk.h#L3277)
- [`fdk_widget *fdk_widget_search_field_new(fdk_widget *parent, const char *placeholder)`](../include/fdk/fdk.h#L3157)
- [`int fdk_widget_selected(fdk_widget *w)`](../include/fdk/fdk.h#L3441)
- [`int fdk_widget_selected_at(const fdk_widget *list, int occurrence)`](../include/fdk/fdk.h#L3321)
- [`int fdk_widget_selected_count(const fdk_widget *list)`](../include/fdk/fdk.h#L3320)
- [`void fdk_widget_set_active(fdk_widget *w, bool active)`](../include/fdk/fdk.h#L3356)
- [`int fdk_widget_set_anim_image(fdk_widget *w, const fdk_anim_image *a)`](../include/fdk/fdk.h#L5130)
- [`void fdk_widget_set_built_in_hscrollbar(fdk_widget *w, bool on)`](../include/fdk/fdk.h#L3323)
- [`void fdk_widget_set_built_in_scrollbar(fdk_widget *w, bool on)`](../include/fdk/fdk.h#L3322)
- [`void fdk_widget_set_checked(fdk_widget *w, bool checked)`](../include/fdk/fdk.h#L3047)
- [`int fdk_widget_set_cursor(fdk_widget *w, fdk_cursor cursor)`](../include/fdk/fdk.h#L3059)
- [`void fdk_widget_set_custom(fdk_widget *, const fdk_custom_hooks *, void *)`](../include/fdk/fdk.h#L2912)
- [`void fdk_widget_set_drag_source(fdk_widget *w, const char *const *mimes, int n_mimes, fdk_clipboard_provider payload, void *user)`](../include/fdk/fdk.h#L4864)
- [`void fdk_widget_set_drop_mimes(fdk_widget *w, const char *const *mimes, int n_mimes, fdk_drop_cb on_drop, void *user)`](../include/fdk/fdk.h#L4852)
- [`void fdk_widget_set_enabled(fdk_widget *w, bool enabled)`](../include/fdk/fdk.h#L3049)
- [`void fdk_widget_set_expand(fdk_widget *w, bool expand)`](../include/fdk/fdk.h#L3082)
- [`void fdk_widget_set_expand_weight(fdk_widget *w, int weight)`](../include/fdk/fdk.h#L3103)
- [`void fdk_widget_set_expanded(fdk_widget *expander, bool expanded)`](../include/fdk/fdk.h#L3353)
- [`void fdk_widget_set_grid(fdk_widget *w, int cols, int pad, int spacing)`](../include/fdk/fdk.h#L3256)
- [`void fdk_widget_set_handlers(fdk_widget *w, const fdk_widget_handlers *h, void *user)`](../include/fdk/fdk.h#L3051)
- [`int fdk_widget_set_image(fdk_widget *w, const fdk_image *img)`](../include/fdk/fdk.h#L5125)
- [`void fdk_widget_set_image_scaled(fdk_widget *w, bool scaled)`](../include/fdk/fdk.h#L5131)
- [`void fdk_widget_set_indeterminate(fdk_widget *w, bool indeterminate)`](../include/fdk/fdk.h#L3348)
- [`void fdk_widget_set_label_align(fdk_widget *label, fdk_align align)`](../include/fdk/fdk.h#L3392)
- [`void fdk_widget_set_label_ellipsize(fdk_widget *label, bool ellipsize)`](../include/fdk/fdk.h#L3391)
- [`void fdk_widget_set_label_selectable(fdk_widget *label, bool selectable)`](../include/fdk/fdk.h#L3393)
- [`void fdk_widget_set_label_wrap(fdk_widget *label, bool wrap)`](../include/fdk/fdk.h#L3390)
- [`void fdk_widget_set_layout(fdk_widget *w, fdk_direction dir, fdk_align align, int pad, int spacing)`](../include/fdk/fdk.h#L3251)
- [`int fdk_widget_set_layout_manager(fdk_widget *container, fdk_layout_manager *m)`](../include/fdk/fdk.h#L3023)
- [`void fdk_widget_set_margin(fdk_widget *w, int pixels)`](../include/fdk/fdk.h#L3100)
- [`void fdk_widget_set_max_length(fdk_widget *entry, int bytes)`](../include/fdk/fdk.h#L3116)
- [`void fdk_widget_set_max_size(fdk_widget *w, int width, int height)`](../include/fdk/fdk.h#L3102)
- [`void fdk_widget_set_min_size(fdk_widget *w, int width, int height)`](../include/fdk/fdk.h#L3101)
- [`void fdk_widget_set_multiselect(fdk_widget *list, bool multi)`](../include/fdk/fdk.h#L3319)
- [`void fdk_widget_set_password_mode(fdk_widget *entry, bool password)`](../include/fdk/fdk.h#L3115)
- [`void fdk_widget_set_placeholder(fdk_widget *entry, const char *text)`](../include/fdk/fdk.h#L3114)
- [`void fdk_widget_set_popup(fdk_widget *w, bool popup)`](../include/fdk/fdk.h#L3262)
- [`void fdk_widget_set_pos(fdk_widget *w, int x, int y)`](../include/fdk/fdk.h#L3261)
- [`void fdk_widget_set_progress(fdk_widget *w, double fraction)`](../include/fdk/fdk.h#L3347)
- [`void fdk_widget_set_scale(fdk_window *win, double scale)`](../include/fdk/fdk.h#L3269)
- [`void fdk_widget_set_scroll(fdk_widget *w, int px)`](../include/fdk/fdk.h#L3272)
- [`void fdk_widget_set_scrolled(fdk_widget *container, bool scrolled)`](../include/fdk/fdk.h#L3104)
- [`void fdk_widget_set_selected(fdk_widget *list, int index)`](../include/fdk/fdk.h#L3317)
- [`void fdk_widget_set_size(fdk_widget *w, int width, int height)`](../include/fdk/fdk.h#L3079)
- [`void fdk_widget_set_split_position(fdk_widget *split, double fraction)`](../include/fdk/fdk.h#L3388)
- [`void fdk_widget_set_text(fdk_widget *w, const char *utf8)`](../include/fdk/fdk.h#L2832)
- [`void fdk_widget_set_theme(fdk_window *win, const fdk_theme *theme)`](../include/fdk/fdk.h#L3265)
- [`void fdk_widget_set_thumb(fdk_widget *w, double ratio)`](../include/fdk/fdk.h#L3282)
- [`void fdk_widget_set_tooltip(fdk_widget *w, const char *text)`](../include/fdk/fdk.h#L3355)
- [`void fdk_widget_set_user_data(fdk_widget *w, void *data)`](../include/fdk/fdk.h#L3074)
- [`void fdk_widget_set_value(fdk_widget *w, double value)`](../include/fdk/fdk.h#L3280)
- [`void fdk_widget_set_vertical(fdk_widget *w, bool vertical)`](../include/fdk/fdk.h#L3346)
- [`void fdk_widget_set_visible(fdk_widget *w, bool visible)`](../include/fdk/fdk.h#L3050)
- [`void fdk_widget_slider_set_range(fdk_widget *w, double min, double max)`](../include/fdk/fdk.h#L3345)
- [`void fdk_widget_spin_set_range(fdk_widget *w, double min, double max)`](../include/fdk/fdk.h#L3349)
- [`int fdk_widget_split_button_add(fdk_widget *w, const char *label)`](../include/fdk/fdk.h#L5235)
- [`double fdk_widget_split_position(const fdk_widget *split)`](../include/fdk/fdk.h#L3389)
- [`int fdk_widget_stack_count(const fdk_widget *stack)`](../include/fdk/fdk.h#L3210)
- [`int fdk_widget_stack_current(const fdk_widget *stack)`](../include/fdk/fdk.h#L3209)
- [`bool fdk_widget_stack_set_current(fdk_widget *stack, int index)`](../include/fdk/fdk.h#L3208)
- [`int fdk_widget_tab_scroll(const fdk_widget *tabs)`](../include/fdk/fdk.h#L3436)
- [`void fdk_widget_tab_scroll_by(fdk_widget *tabs, int pixels)`](../include/fdk/fdk.h#L3437)
- [`int fdk_widget_table_add_column(fdk_widget *table, const char *title)`](../include/fdk/fdk.h#L3418)
- [`int fdk_widget_table_add_row(fdk_widget *table, ...)`](../include/fdk/fdk.h#L3424)
- [`const char *fdk_widget_table_cell(fdk_widget *table, int row, int col)`](../include/fdk/fdk.h#L3425)
- [`void fdk_widget_table_clear(fdk_widget *)`](../include/fdk/fdk.h#L3414)
- [`int fdk_widget_table_column_width(const fdk_widget *table, int col)`](../include/fdk/fdk.h#L3423)
- [`void fdk_widget_table_get_sort(fdk_widget *table, int *column, bool *descending)`](../include/fdk/fdk.h#L3426)
- [`bool fdk_widget_table_remove_row(fdk_widget *, int row)`](../include/fdk/fdk.h#L3413)
- [`bool fdk_widget_table_set_cell(fdk_widget *, int row, int col, const char *)`](../include/fdk/fdk.h#L3412)
- [`int fdk_widget_table_set_column_width(fdk_widget *table, int col, int px)`](../include/fdk/fdk.h#L3422)
- [`int fdk_widget_tabs_add(fdk_widget *tabs, const char *label, bool closable)`](../include/fdk/fdk.h#L5290)
- [`void fdk_widget_tabs_remove(fdk_widget *tabs, int index)`](../include/fdk/fdk.h#L5294)
- [`bool fdk_widget_tabs_rename(fdk_widget *tabs, int index, const char *label)`](../include/fdk/fdk.h#L5292)
- [`void fdk_widget_tabs_select(fdk_widget *tabs, int index)`](../include/fdk/fdk.h#L5293)
- [`int fdk_widget_tabs_selected(const fdk_widget *tabs)`](../include/fdk/fdk.h#L5295)
- [`void fdk_widget_tabs_set_page(fdk_widget *tabs, int index, fdk_widget *page)`](../include/fdk/fdk.h#L5297)
- [`const char *fdk_widget_text(fdk_widget *w)`](../include/fdk/fdk.h#L2833)
- [`bool fdk_widget_textedit_can_redo(const fdk_widget *edit)`](../include/fdk/fdk.h#L5345)
- [`bool fdk_widget_textedit_can_undo(const fdk_widget *edit)`](../include/fdk/fdk.h#L5344)
- [`void fdk_widget_textedit_caret(fdk_widget *edit, int *byte_pos, int *line, int *column)`](../include/fdk/fdk.h#L5314)
- [`int fdk_widget_textedit_find(const fdk_widget *edit, const char *needle, int from, int *end, bool wrap)`](../include/fdk/fdk.h#L5348)
- [`bool fdk_widget_textedit_line_numbers(const fdk_widget *edit)`](../include/fdk/fdk.h#L5347)
- [`int fdk_widget_textedit_mark(const fdk_widget *edit, int id)`](../include/fdk/fdk.h#L5355)
- [`bool fdk_widget_textedit_mark_set(fdk_widget *edit, int id, int byte)`](../include/fdk/fdk.h#L5354)
- [`bool fdk_widget_textedit_modified(const fdk_widget *edit)`](../include/fdk/fdk.h#L5317)
- [`bool fdk_widget_textedit_redo(fdk_widget *edit)`](../include/fdk/fdk.h#L5343)
- [`int fdk_widget_textedit_replace_all(fdk_widget *edit, const char *needle, const char *replacement)`](../include/fdk/fdk.h#L5352)
- [`bool fdk_widget_textedit_replace_range(fdk_widget *edit, int start, int end, const char *utf8)`](../include/fdk/fdk.h#L5350)
- [`bool fdk_widget_textedit_replace_selection(fdk_widget *edit, const char *utf8)`](../include/fdk/fdk.h#L5312)
- [`void fdk_widget_textedit_select(fdk_widget *edit, int start_byte, int end_byte)`](../include/fdk/fdk.h#L5313)
- [`bool fdk_widget_textedit_selection(const fdk_widget *edit, int *start, int *end)`](../include/fdk/fdk.h#L5311)
- [`void fdk_widget_textedit_set_line_numbers(fdk_widget *edit, bool on)`](../include/fdk/fdk.h#L5346)
- [`void fdk_widget_textedit_set_modified(fdk_widget *edit, bool modified)`](../include/fdk/fdk.h#L5316)
- [`void fdk_widget_textedit_set_wrap(fdk_widget *edit, bool wrap)`](../include/fdk/fdk.h#L5307)
- [`const char *fdk_widget_textedit_text(fdk_widget *edit)`](../include/fdk/fdk.h#L5306)
- [`bool fdk_widget_textedit_undo(fdk_widget *edit)`](../include/fdk/fdk.h#L5342)
- [`fdk_widget *fdk_widget_time_entry_new(fdk_widget *parent)`](../include/fdk/fdk.h#L3159)
- [`fdk_widget *fdk_widget_toolbar_item_add(fdk_widget *toolbar, const char *text)`](../include/fdk/fdk.h#L3351)
- [`void fdk_widget_tree_clear(fdk_widget *)`](../include/fdk/fdk.h#L3417)
- [`bool fdk_widget_tree_remove(fdk_widget *, int row)`](../include/fdk/fdk.h#L3416)
- [`bool fdk_widget_tree_rename(fdk_widget *, int row, const char *)`](../include/fdk/fdk.h#L3415)
- [`int fdk_widget_tree_row_add(fdk_widget *tree, int parent_row, const char *text)`](../include/fdk/fdk.h#L3405)
- [`bool fdk_widget_tree_row_expanded(fdk_widget *tree, int row)`](../include/fdk/fdk.h#L3408)
- [`const char *fdk_widget_tree_row_text(fdk_widget *tree, int row)`](../include/fdk/fdk.h#L3407)
- [`void fdk_widget_tree_set_expanded(fdk_widget *tree, int row, bool open)`](../include/fdk/fdk.h#L3409)
- [`double fdk_widget_value(fdk_widget *w)`](../include/fdk/fdk.h#L3281)
- [`bool fdk_widget_visible(const fdk_widget *w)`](../include/fdk/fdk.h#L3072)
- [`uint64_t fdk_window_add_frame_callback(fdk_window *win, fdk_frame_fn fn, void *user)`](../include/fdk/fdk.h#L3995)
- [`void fdk_window_cancel_close(fdk_window *win)`](../include/fdk/fdk.h#L1008)
- [`fdk_canvas *fdk_window_canvas(fdk_window *win)`](../include/fdk/fdk.h#L1180)
- [`void fdk_window_content_rect(const fdk_window *win, int *x, int *y, int *w, int *h)`](../include/fdk/fdk.h#L996)
- [`fdk_window *fdk_window_create(const fdk_window_desc *desc)`](../include/fdk/fdk.h#L969)
- [`bool fdk_window_csd(const fdk_window *win)`](../include/fdk/fdk.h#L987)
- [`void fdk_window_destroy(fdk_window *win)`](../include/fdk/fdk.h#L973)
- [`bool fdk_window_frame_pending(fdk_window *win)`](../include/fdk/fdk.h#L3788)
- [`int fdk_window_frame_times(const fdk_window *win, fdk_frame_times *out)`](../include/fdk/fdk.h#L4001)
- [`int fdk_window_fullscreen(fdk_window *win, bool fullscreen)`](../include/fdk/fdk.h#L1055)
- [`int fdk_window_get_position(const fdk_window *win, int *x, int *y)`](../include/fdk/fdk.h#L1062)
- [`fdk_scene *fdk_window_get_scene(const fdk_window *win)`](../include/fdk/fdk.h#L3778)
- [`void fdk_window_get_size(fdk_window *win, int *width, int *height)`](../include/fdk/fdk.h#L976)
- [`bool fdk_window_gl_make_current(fdk_window *)`](../include/fdk/fdk.h#L3497)
- [`fdk_gl_proc fdk_window_gl_proc(fdk_window *, const char *name)`](../include/fdk/fdk.h#L3498)
- [`bool fdk_window_gl_swap(fdk_window *)`](../include/fdk/fdk.h#L3499)
- [`bool fdk_window_gl_sync(fdk_window *, int timeout_ms)`](../include/fdk/fdk.h#L3506)
- [`bool fdk_window_is_fullscreen(const fdk_window *win)`](../include/fdk/fdk.h#L1056)
- [`unsigned long fdk_window_last_present_pixels(fdk_window *win)`](../include/fdk/fdk.h#L3483)
- [`bool fdk_window_layout_animating(fdk_window *win)`](../include/fdk/fdk.h#L3461)
- [`bool fdk_window_maximized(const fdk_window *win)`](../include/fdk/fdk.h#L1018)
- [`void fdk_window_minimize(fdk_window *win)`](../include/fdk/fdk.h#L1016)
- [`int fdk_window_output_at(const fdk_window *win, int index, fdk_output *out)`](../include/fdk/fdk.h#L1080)
- [`int fdk_window_output_count(const fdk_window *win)`](../include/fdk/fdk.h#L1079)
- [`void fdk_window_present(fdk_window *win)`](../include/fdk/fdk.h#L1185)
- [`void fdk_window_remove_frame_callback(fdk_window *win, uint64_t id)`](../include/fdk/fdk.h#L3998)
- [`void fdk_window_request_close(fdk_window *win)`](../include/fdk/fdk.h#L1006)
- [`double fdk_window_scale(const fdk_window *win)`](../include/fdk/fdk.h#L1183)
- [`int fdk_window_set_always_on_top(fdk_window *win, bool on_top)`](../include/fdk/fdk.h#L1063)
- [`void fdk_window_set_csd(fdk_window *win, bool csd)`](../include/fdk/fdk.h#L986)
- [`int fdk_window_set_cursor(fdk_window *win, fdk_cursor cursor)`](../include/fdk/fdk.h#L1176)
- [`int fdk_window_set_icon(fdk_window *win, const uint32_t *argb, int width, int height)`](../include/fdk/fdk.h#L1057)
- [`void fdk_window_set_layout_animation(fdk_window *win, unsigned duration_ms, fdk_curve curve)`](../include/fdk/fdk.h#L3457)
- [`int fdk_window_set_max_size(fdk_window *win, int width, int height)`](../include/fdk/fdk.h#L1060)
- [`void fdk_window_set_maximized(fdk_window *win, bool maximize)`](../include/fdk/fdk.h#L1017)
- [`int fdk_window_set_min_size(fdk_window *win, int width, int height)`](../include/fdk/fdk.h#L1059)
- [`int fdk_window_set_opacity(fdk_window *win, double opacity)`](../include/fdk/fdk.h#L1071)
- [`int fdk_window_set_position(fdk_window *win, int x, int y)`](../include/fdk/fdk.h#L1061)
- [`bool fdk_window_set_scene(fdk_window *win, fdk_scene *scene)`](../include/fdk/fdk.h#L3777)
- [`void fdk_window_set_should_close(fdk_window *win)`](../include/fdk/fdk.h#L1003)
- [`void fdk_window_set_title(fdk_window *win, const char *title)`](../include/fdk/fdk.h#L975)
- [`int fdk_window_set_transient_for(fdk_window *win, fdk_window *parent)`](../include/fdk/fdk.h#L1070)
- [`bool fdk_window_should_close(fdk_window *win)`](../include/fdk/fdk.h#L1000)
