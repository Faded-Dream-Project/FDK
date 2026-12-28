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
- `fdk_window_scale` gives the pixel scale as a double. Use the current
  canvas dimensions for pixel operations. Re-evaluate the scale when the
  window changes monitors.
- Request GPU rendering before creating a dedicated window with CSD off.
  Check `fdk_window_gl_make_current` and each pointer from
  `fdk_window_gl_proc`. Use the correct C function type for each call and
  finish with `fdk_window_gl_swap`. Wait for the first Wayland configure
  before swapping. See [gl_surface.c](../examples/gl_surface.c).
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

- [`int fdk_a11y_count(fdk_window *win);`](../include/fdk/fdk.h#L1405)
- [`bool fdk_a11y_get(fdk_window *win, int index, fdk_a11y_node *out);`](../include/fdk/fdk.h#L1407)
- [`fdk_anim_image *fdk_anim_image_load(const char *path);`](../include/fdk/fdk.h#L3311)
- [`void fdk_anim_image_free(fdk_anim_image *a);`](../include/fdk/fdk.h#L3312)
- [`int fdk_anim_image_width(const fdk_anim_image *a);`](../include/fdk/fdk.h#L3313)
- [`int fdk_anim_image_height(const fdk_anim_image *a);`](../include/fdk/fdk.h#L3314)
- [`int fdk_anim_image_frame_count(const fdk_anim_image *a);`](../include/fdk/fdk.h#L3315)
- [`int fdk_anim_image_loop_count(const fdk_anim_image *a);`](../include/fdk/fdk.h#L3316)
- [`int fdk_anim_image_frame_delay_ms(const fdk_anim_image *a, int frame);`](../include/fdk/fdk.h#L3318)
- [`const fdk_image *fdk_anim_image_render(fdk_anim_image *a, int frame);`](../include/fdk/fdk.h#L3322)
- [`void fdk_animation_cancel(fdk_animation *);`](../include/fdk/fdk.h#L1893)
- [`bool fdk_animation_start(fdk_animation *, double from, double to, unsigned duration_ms, fdk_curve curve, void (*update)(double, bool, void *), void *user);`](../include/fdk/fdk.h#L1890)
- [`void *fdk_arena_alloc(fdk_arena *a, size_t size, size_t align);`](../include/fdk/fdk.h#L1801)
- [`fdk_arena *fdk_arena_create(size_t chunk);`](../include/fdk/fdk.h#L1800)
- [`void fdk_arena_destroy(fdk_arena *a);`](../include/fdk/fdk.h#L1805)
- [`void fdk_arena_reset(fdk_arena *a);`](../include/fdk/fdk.h#L1804)
- [`char *fdk_arena_strdup(fdk_arena *a, const char *s);`](../include/fdk/fdk.h#L1802)
- [`int fdk_async_poll(void);`](../include/fdk/fdk.h#L1897)
- [`void fdk_async_wait_all(int timeout_ms);`](../include/fdk/fdk.h#L1900)
- [`const char *fdk_atspi_export(fdk_window *, const char *address);`](../include/fdk/fdk.h#L1404)

### B

- [`const char *fdk_backend_name(void);`](../include/fdk/fdk.h#L113)
- [`fdk_binding *fdk_binding_new(fdk_object *source, const char *source_property, fdk_object *target, const char *target_property, bool bidirectional, fdk_binding_transform transform, void *user);`](../include/fdk/fdk.h#L545)
- [`void fdk_binding_unbind(fdk_binding *b);`](../include/fdk/fdk.h#L554)
- [`int fdk_bidi_paragraph(const char *utf8);`](../include/fdk/fdk_unicode.h#L103)
- [`size_t fdk_bidi_reorder(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L117)
- [`size_t fdk_bidi_reorder_ex(const char *utf8, char *out, size_t cap, int base);`](../include/fdk/fdk_unicode.h#L112)
- [`bool fdk_box_contains(fdk_round_box box, double x, double y);`](../include/fdk/fdk.h#L898)

### C

- [`void fdk_canvas_clear(fdk_canvas *cv, fdk_color color);`](../include/fdk/fdk.h#L874)
- [`fdk_canvas *fdk_canvas_create(int width, int height);`](../include/fdk/fdk.h#L863)
- [`int fdk_canvas_damage_count(const fdk_canvas *cv);`](../include/fdk/fdk.h#L1689)
- [`void fdk_canvas_damage_rect(const fdk_canvas *cv, int index, int *x, int *y, int *w, int *h);`](../include/fdk/fdk.h#L1690)
- [`void fdk_canvas_destroy(fdk_canvas *cv);`](../include/fdk/fdk.h#L864)
- [`void fdk_canvas_draw_circle(fdk_canvas *cv, int cx, int cy, int r, fdk_color color);`](../include/fdk/fdk.h#L883)
- [`void fdk_canvas_draw_image(fdk_canvas *cv, const fdk_image *img, int x, int y);`](../include/fdk/fdk.h#L1950)
- [`void fdk_canvas_draw_image_at(fdk_canvas *cv, const fdk_image *img, double x, double y, double w, double h);`](../include/fdk/fdk.h#L1948)
- [`void fdk_canvas_draw_image_scaled(fdk_canvas *cv, const fdk_image *img, int x, int y, int w, int h);`](../include/fdk/fdk.h#L1951)
- [`void fdk_canvas_draw_line(fdk_canvas *cv, int x0, int y0, int x1, int y1, fdk_color color);`](../include/fdk/fdk.h#L881)
- [`void fdk_canvas_draw_rect(fdk_canvas *cv, int x, int y, int w, int h, fdk_color color);`](../include/fdk/fdk.h#L879)
- [`void fdk_canvas_draw_ring(fdk_canvas *cv, double cx, double cy, double r, double stroke, fdk_color color);`](../include/fdk/fdk.h#L923)
- [`void fdk_canvas_draw_round_rect(fdk_canvas *cv, double x, double y, double w, double h, double radius, double stroke, fdk_color color);`](../include/fdk/fdk.h#L928)
- [`int fdk_canvas_draw_shaped(fdk_canvas *cv, const fdk_font *font, int x, int y, const fdk_shaped_glyph *glyphs, size_t n, fdk_color color);`](../include/fdk/fdk.h#L1068)
- [`int fdk_canvas_draw_shaped_266(fdk_canvas *cv, const fdk_font *font, int x266, int y, const fdk_shaped_glyph *glyphs, size_t n, fdk_color color);`](../include/fdk/fdk.h#L1071)
- [`int fdk_canvas_draw_spans(fdk_canvas *, int x, int baseline, const fdk_text_span *, size_t count);`](../include/fdk/fdk.h#L1089)
- [`bool fdk_canvas_draw_svg(fdk_canvas *, int x, int y, int size, const char *svg, fdk_color current_color);`](../include/fdk/fdk.h#L1093)
- [`bool fdk_canvas_draw_svg_symbolic(fdk_canvas *, int x, int y, int size, const char *svg, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error);`](../include/fdk/fdk.h#L2127)
- [`int fdk_canvas_draw_text(fdk_canvas *cv, const fdk_font *font, int x, int y, const char *utf8, int len, fdk_color color);`](../include/fdk/fdk.h#L1035)
- [`int fdk_canvas_draw_text_266(fdk_canvas *cv, const fdk_font *font, int x266, int y, const char *utf8, int len, fdk_color color);`](../include/fdk/fdk.h#L1041)
- [`void fdk_canvas_fill_circle(fdk_canvas *cv, int cx, int cy, int r, fdk_color color);`](../include/fdk/fdk.h#L885)
- [`void fdk_canvas_fill_disc(fdk_canvas *cv, double cx, double cy, double r, fdk_color color);`](../include/fdk/fdk.h#L921)- [`void fdk_canvas_fill_path(fdk_canvas *cv, const fdk_path *path, fdk_fill_rule rule, fdk_color color);`](../include/fdk/fdk.h#L1720)

- [`void fdk_canvas_fill_rect(fdk_canvas *cv, int x, int y, int w, int h, fdk_color color);`](../include/fdk/fdk.h#L877)
- [`void fdk_canvas_fill_round_rect(fdk_canvas *cv, double x, double y, double w, double h, double radius, fdk_color color);`](../include/fdk/fdk.h#L925)
- [`void fdk_canvas_get_clip(fdk_canvas *cv, int *x, int *y, int *w, int *h);`](../include/fdk/fdk.h#L938)
- [`void fdk_canvas_gradient(fdk_canvas *cv, fdk_round_box box, fdk_gradient gradient);`](../include/fdk/fdk.h#L912)
- [`int fdk_canvas_height(const fdk_canvas *cv);`](../include/fdk/fdk.h#L867)
- [`void fdk_canvas_invalidate(fdk_canvas *cv, int x, int y, int w, int h);`](../include/fdk/fdk.h#L1686)
- [`void fdk_canvas_paint_box(fdk_canvas *cv, fdk_round_box box, double stroke, fdk_color color);`](../include/fdk/fdk.h#L896)
- [`fdk_color *fdk_canvas_pixels(fdk_canvas *cv);`](../include/fdk/fdk.h#L871)
- [`bool fdk_canvas_pop_clip(fdk_canvas *cv);`](../include/fdk/fdk.h#L902)
- [`bool fdk_canvas_push_clip(fdk_canvas *cv, fdk_round_box box);`](../include/fdk/fdk.h#L901)
- [`void fdk_canvas_set_clip(fdk_canvas *cv, int x, int y, int w, int h);`](../include/fdk/fdk.h#L937)
- [`bool fdk_canvas_shadow(fdk_canvas *cv, fdk_round_box box, int dx, int dy, int blur, bool inner, fdk_color color);`](../include/fdk/fdk.h#L916)
- [`size_t fdk_canvas_stride(const fdk_canvas *cv);`](../include/fdk/fdk.h#L869)
- [`void fdk_canvas_stroke_line(fdk_canvas *cv, double x0, double y0, double x1, double y1, double width, fdk_color color);`](../include/fdk/fdk.h#L931)
- [`void fdk_canvas_stroke_path(fdk_canvas *cv, const fdk_path *path, const fdk_stroke_style *style, fdk_color color);`](../include/fdk/fdk.h#L1770)
- [`int fdk_canvas_width(const fdk_canvas *cv);`](../include/fdk/fdk.h#L866)
- [`int fdk_canvas_write_ppm(const fdk_canvas *cv, const char *path);`](../include/fdk/fdk.h#L942)
- [`void fdk_catalog_destroy(fdk_catalog *c);`](../include/fdk/fdk_i18n.h#L35)
- [`const char *fdk_catalog_get(const fdk_catalog *c, const char *key);`](../include/fdk/fdk_i18n.h#L43)
- [`const char *fdk_catalog_getn(const fdk_catalog *c, const char *key, int n, char *buf, size_t cap);`](../include/fdk/fdk_i18n.h#L49)
- [`fdk_catalog *fdk_catalog_load(const char *path);`](../include/fdk/fdk_i18n.h#L33)
- [`int fdk_catalog_nplurals(const fdk_catalog *c);`](../include/fdk/fdk_i18n.h#L39)
- [`unsigned char *fdk_clipboard_get_file_list(char ***out_paths, int *out_n, int timeout_ms);`](../include/fdk/fdk.h#L1992)
- [`unsigned char *fdk_clipboard_get_format(const char *mime, size_t *out_len, int timeout_ms);`](../include/fdk/fdk.h#L1985)
- [`unsigned char *fdk_clipboard_get_image(fdk_image *out, int timeout_ms);`](../include/fdk/fdk.h#L1990)
- [`int fdk_clipboard_get_text(char *buf, size_t cap, int timeout_ms);`](../include/fdk/fdk.h#L1158)
- [`char *fdk_clipboard_read_text(int timeout_ms);`](../include/fdk/fdk.h#L1160)
- [`int fdk_clipboard_set_file_list(const char *const *paths, int n_paths);`](../include/fdk/fdk.h#L1991)
- [`int fdk_clipboard_set_formats(const char *const *mimes, int n_mimes, fdk_clipboard_provider provider, void *user);`](../include/fdk/fdk.h#L1983)
- [`int fdk_clipboard_set_image(const fdk_image *img);`](../include/fdk/fdk.h#L1989)
- [`int fdk_clipboard_set_text(const char *utf8);`](../include/fdk/fdk.h#L1154)
- [`void fdk_compose_close(fdk_compose *c);`](../include/fdk/fdk_compose.h#L27)
- [`int fdk_compose_feed(fdk_compose *c, uint32_t keysym, char *out, size_t cap);`](../include/fdk/fdk_compose.h#L38)
- [`fdk_compose *fdk_compose_open(uint32_t (*resolve)(const char *name));`](../include/fdk/fdk_compose.h#L25)
- [`const char *fdk_cpu_features(void);`](../include/fdk/fdk.h#L1724)
- [`double fdk_curve_sample(fdk_curve curve, double progress);`](../include/fdk/fdk.h#L1894)

### D

- [`void fdk_design_current(fdk_design *out);`](../include/fdk/fdk.h#L1252)
- [`void fdk_design_init(fdk_design *out, fdk_style style, fdk_color accent);`](../include/fdk/fdk.h#L1251)
- [`int fdk_design_load(fdk_design *out, const char *path);`](../include/fdk/fdk.h#L1253)
- [`bool fdk_dialog_about(fdk_window *parent, const char *app, const char *version, const char *description, const char *link);`](../include/fdk/fdk.h#L2099)
- [`bool fdk_dialog_color(fdk_window *parent, const char *title, fdk_color initial, fdk_color *out);`](../include/fdk/fdk.h#L2102)
- [`bool fdk_dialog_confirm(fdk_window *parent, const char *title, const char *question);`](../include/fdk/fdk.h#L2097)
- [`bool fdk_dialog_font(fdk_window *parent, const char *title, int initial_size, char *family_out, size_t cap, int *size_out);`](../include/fdk/fdk.h#L2104)
- [`int fdk_dialog_message(fdk_window *parent, const char *title, const char *text, fdk_dialog_icon icon);`](../include/fdk/fdk.h#L2095)
- [`bool fdk_dialog_open_file(fdk_window *parent, const fdk_dialog_desc *desc, char *out, size_t cap);`](../include/fdk/fdk.h#L2120)
- [`bool fdk_dialog_save_file(fdk_window *parent, const fdk_dialog_desc *desc, char *out, size_t cap);`](../include/fdk/fdk.h#L2122)
- [`int fdk_drag_start(fdk_window *win, fdk_widget *source, const char *const *mimes, int n_mimes, fdk_clipboard_provider provider, void *user, fdk_drag_end_cb on_end);`](../include/fdk/fdk.h#L2037)
- [`int fdk_drag_set_filename(const char *name);`](../include/fdk/fdk.h#L3116)
- [`int fdk_drop_set_save_dir(const char *path);`](../include/fdk/fdk.h#L3117)

### F

- [`int fdk_font_ascent(const fdk_font *font);`](../include/fdk/fdk.h#L1024)
- [`int fdk_font_ascent_266(const fdk_font *font);`](../include/fdk/fdk.h#L1028)
- [`int fdk_font_descent(const fdk_font *font);`](../include/fdk/fdk.h#L1025)
- [`int fdk_font_descent_266(const fdk_font *font);`](../include/fdk/fdk.h#L1029)
- [`void fdk_font_destroy(fdk_font *font);`](../include/fdk/fdk.h#L1010)
- [`int fdk_font_enumerate(fdk_font_info *out, int max_out);`](../include/fdk/fdk.h#L986)
- [`void fdk_font_get_info(const fdk_font *font, fdk_font_info *out);`](../include/fdk/fdk.h#L1008)
- [`bool fdk_font_grid_fit(const fdk_font *font);`](../include/fdk/fdk.h#L1022)
- [`int fdk_font_line_height(const fdk_font *font);`](../include/fdk/fdk.h#L1026)
- [`int fdk_font_line_height_266(const fdk_font *font);`](../include/fdk/fdk.h#L1030)
- [`fdk_font *fdk_font_load(const char *path, int face_index, int pixel_height);`](../include/fdk/fdk.h#L991)
- [`fdk_font *fdk_font_load_default(int pixel_height);`](../include/fdk/fdk.h#L1003)
- [`fdk_font *fdk_font_load_default_px(double px);`](../include/fdk/fdk.h#L1004)
- [`fdk_font *fdk_font_load_px(const char *path, int face_index, double px);`](../include/fdk/fdk.h#L995)
- [`double fdk_font_pixel_height(const fdk_font *font);`](../include/fdk/fdk.h#L1015)
- [`void fdk_font_set_grid_fit(fdk_font *font, bool on);`](../include/fdk/fdk.h#L1021)
- [`int fdk_font_set_size(fdk_font *font, int pixel_height);`](../include/fdk/fdk.h#L1013)
- [`int fdk_font_set_size_px(fdk_font *font, double px);`](../include/fdk/fdk.h#L1014)
- [`size_t fdk_font_shape(const fdk_font *font, const char *utf8, int len, fdk_shaped_glyph *out, size_t max, int flags);`](../include/fdk/fdk.h#L1064)

### G

- [`bool fdk_gpu_active(const fdk_window *win);`](../include/fdk/fdk.h#L1704)

### H

- [`bool fdk_harfbuzz_available(void);`](../include/fdk/fdk.h#L1077)

### I

- [`void fdk_image_free(fdk_image *img);`](../include/fdk/fdk.h#L1933)
- [`int fdk_image_load(const char *path, fdk_image *out);`](../include/fdk/fdk.h#L1932)
- [`int fdk_image_save(const fdk_image *img, const char *path);`](../include/fdk/fdk.h#L1944)
- [`int fdk_image_load_mem(const void *data, size_t size, fdk_image *out);`](../include/fdk/fdk.h#L3356)
- [`fdk_font *fdk_font_load_mem(const void *data, size_t size, int face_index, double pixel_height);`](../include/fdk/fdk.h#L3357)
- [`fdk_anim_image *fdk_anim_image_load_mem(const void *data, size_t size);`](../include/fdk/fdk.h#L3360)
- [`fdk_image_request *fdk_image_load_async(const char *path, fdk_image_loaded_fn done, fdk_image_progress_fn progress, void *user);`](../include/fdk/fdk.h#L3371)
- [`void fdk_image_load_cancel(fdk_image_request *request);`](../include/fdk/fdk.h#L3373)
- [`char *fdk_icon_lookup(const char *icon, int size);`](../include/fdk/fdk.h#L3382)
- [`int fdk_icon_load(const char *icon, int size, fdk_color current_color, fdk_image *out);`](../include/fdk/fdk.h#L3383)
- [`int fdk_icon_load_symbolic(const char *icon, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, fdk_image *out);`](../include/fdk/fdk.h#L3400)
- [`int fdk_icon_theme_load(const char *theme, const char *icon, int size, fdk_color current_color, fdk_image *out);`](../include/fdk/fdk.h#L3380)
- [`int fdk_icon_theme_load_symbolic(const char *theme, const char *icon, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, fdk_image *out);`](../include/fdk/fdk.h#L3394)
- [`char *fdk_icon_theme_lookup(const char *theme, const char *icon, int size);`](../include/fdk/fdk.h#L3379)
- [`void fdk_ime_disable(fdk_window *win);`](../include/fdk/fdk.h#L1303)
- [`void fdk_ime_enable(fdk_window *win);`](../include/fdk/fdk.h#L1302)
- [`int fdk_init(fdk_platform preferred);`](../include/fdk/fdk.h#L107)

### J

- [`bool fdk_job_finished(const fdk_job *job);`](../include/fdk/fdk.h#L1862)
- [`bool fdk_job_free(fdk_job *job);`](../include/fdk/fdk.h#L1867)
- [`fdk_job *fdk_job_run(fdk_job_fn fn, fdk_job_done_fn done, void *user);`](../include/fdk/fdk.h#L1859)

### L

- [`const char *fdk_last_error(void);`](../include/fdk/fdk.h#L116)

### M

- [`size_t fdk_map_count(const fdk_map *m);`](../include/fdk/fdk.h#L1832)
- [`fdk_map *fdk_map_create(void);`](../include/fdk/fdk.h#L1827)
- [`void fdk_map_destroy(fdk_map *m);`](../include/fdk/fdk.h#L1828)
- [`void fdk_map_foreach(fdk_map *m, fdk_map_visit visit, void *user);`](../include/fdk/fdk.h#L1834)
- [`void *fdk_map_get(const fdk_map *m, const char *key);`](../include/fdk/fdk.h#L1830)
- [`bool fdk_map_remove(fdk_map *m, const char *key);`](../include/fdk/fdk.h#L1831)
- [`int fdk_map_set(fdk_map *m, const char *key, void *value);`](../include/fdk/fdk.h#L1829)
- [`fdk_widget *fdk_menu_context(fdk_window *win, int x, int y, fdk_widget *menu);`](../include/fdk/fdk.h#L2194)
- [`fdk_widget *fdk_menu_create(fdk_window *win);`](../include/fdk/fdk.h#L2193)

### N

- [`bool fdk_next_event(fdk_event *out);`](../include/fdk/fdk.h#L848)
- [`int fdk_notify(fdk_window *parent, const char *summary, const char *body, int timeout_ms);`](../include/fdk/fdk.h#L2129)

### O

- [`uint64_t fdk_object_add_destroy_notify(fdk_object *obj, fdk_destroy_notify fn, void *user);`](../include/fdk/fdk.h#L307)
- [`fdk_object *fdk_object_cast(void *instance, fdk_type_id type);`](../include/fdk/fdk.h#L267)
- [`fdk_object *fdk_object_child(const fdk_object *obj, int index);`](../include/fdk/fdk.h#L292)
- [`void *fdk_object_class_data(fdk_object *obj, fdk_type_id ancestor);`](../include/fdk/fdk.h#L274)
- [`int fdk_object_freeze_notify(fdk_object *obj);`](../include/fdk/fdk.h#L523)
- [`int fdk_object_get_property(const fdk_object *obj, const char *name, fdk_value *out);`](../include/fdk/fdk.h#L515)
- [`const fdk_object_class *fdk_object_get_class(const fdk_object *obj);`](../include/fdk/fdk.h#L269)
- [`void *fdk_object_get_data(const fdk_object *obj, const char *key);`](../include/fdk/fdk.h#L319)
- [`void *fdk_object_interface(fdk_object *obj, fdk_type_id iface);`](../include/fdk/fdk.h#L277)
- [`int fdk_object_n_children(const fdk_object *obj);`](../include/fdk/fdk.h#L289)
- [`fdk_object *fdk_object_new(fdk_type_id type);`](../include/fdk/fdk.h#L241)
- [`fdk_object *fdk_object_parent(const fdk_object *obj);`](../include/fdk/fdk.h#L287)
- [`fdk_object *fdk_object_ref(fdk_object *obj);`](../include/fdk/fdk.h#L246)
- [`void fdk_object_remove_destroy_notify(fdk_object *obj, uint64_t id);`](../include/fdk/fdk.h#L310)
- [`int fdk_object_set_property(fdk_object *obj, const char *name, const fdk_value *v);`](../include/fdk/fdk.h#L510)
- [`int fdk_object_thaw_notify(fdk_object *obj);`](../include/fdk/fdk.h#L524)
- [`int fdk_object_set_data(fdk_object *obj, const char *key, void *data, fdk_destroy_notify destroy);`](../include/fdk/fdk.h#L317)
- [`int fdk_object_set_parent(fdk_object *child, fdk_object *parent);`](../include/fdk/fdk.h#L286)
- [`fdk_type_id fdk_object_type(const fdk_object *obj);`](../include/fdk/fdk.h#L243)
- [`void fdk_object_unref(fdk_object *obj);`](../include/fdk/fdk.h#L262)
- [`int fdk_open_uri(const char *uri);`](../include/fdk/fdk.h#L2134)

### P

- [`int fdk_path_command_count(const fdk_path *path);`](../include/fdk/fdk.h#L1711)
- [`void fdk_path_bounds(const fdk_path *path, double *x, double *y, double *w, double *h);`](../include/fdk/fdk.h#L1708)
- [`bool fdk_path_close(fdk_path *path);`](../include/fdk/fdk.h#L1705)
- [`bool fdk_path_cubic_to(fdk_path *path, double c1x, double c1y, double c2x, double c2y, double x, double y);`](../include/fdk/fdk.h#L1703)
- [`fdk_path *fdk_path_create(void);`](../include/fdk/fdk.h#L1695)
- [`void fdk_path_destroy(fdk_path *path);`](../include/fdk/fdk.h#L1696)
- [`bool fdk_path_line_to(fdk_path *path, double x, double y);`](../include/fdk/fdk.h#L1700)
- [`bool fdk_path_move_to(fdk_path *path, double x, double y);`](../include/fdk/fdk.h#L1699)
- [`bool fdk_path_quadratic_to(fdk_path *path, double cx, double cy, double x, double y);`](../include/fdk/fdk.h#L1701)
- [`void fdk_path_reset(fdk_path *path);`](../include/fdk/fdk.h#L1698)
- [`bool fdk_path_stroke(const fdk_path *path, const fdk_stroke_style *style, fdk_path *out);`](../include/fdk/fdk.h#L1764)
- [`int fdk_plural_index(const char *lang, int n);`](../include/fdk/fdk_i18n.h#L55)
- [`size_t fdk_png_encode(const fdk_image *img, unsigned char **out);`](../include/fdk/fdk.h#L1943)
- [`bool fdk_post(void (*fn)(void *), void *user);`](../include/fdk/fdk.h#L1849)
- [`int fdk_primary_get_text(char *buf, size_t cap, int timeout_ms);`](../include/fdk/fdk.h#L2050)
- [`int fdk_primary_set_text(const char *utf8);`](../include/fdk/fdk.h#L2049)

### R

- [`void fdk_radio_group(fdk_widget *radio, int id);`](../include/fdk/fdk.h#L1523)
- [`const char *fdk_render_backend_name(void);`](../include/fdk/fdk.h#L1769)

- [`const fdk_resource *fdk_resource_find(const fdk_resource *table, size_t count, const char *name);`](../include/fdk/fdk.h#L3373)
### S

- [`void fdk_set_gpu(int enable);`](../include/fdk/fdk.h#L1703)
- [`int fdk_set_render_backend(fdk_render_backend backend);`](../include/fdk/fdk.h#L1767)
- [`int fdk_set_render_threads(int threads);`](../include/fdk/fdk.h#L1734)
- [`void fdk_settings_close(fdk_settings *s);`](../include/fdk/fdk.h#L1909)
- [`const char *fdk_settings_get(fdk_settings *s, const char *key, const char *def);`](../include/fdk/fdk.h#L1910)
- [`bool fdk_settings_get_bool(fdk_settings *s, const char *key, bool def);`](../include/fdk/fdk.h#L1914)
- [`double fdk_settings_get_double(fdk_settings *s, const char *key, double def);`](../include/fdk/fdk.h#L1913)
- [`int fdk_settings_get_int(fdk_settings *s, const char *key, int def);`](../include/fdk/fdk.h#L1912)
- [`fdk_settings *fdk_settings_open(const char *app_id);`](../include/fdk/fdk.h#L1908)
- [`int fdk_settings_save(fdk_settings *s);`](../include/fdk/fdk.h#L1920)
- [`int fdk_settings_set(fdk_settings *s, const char *key, const char *value);`](../include/fdk/fdk.h#L1916)
- [`int fdk_settings_set_bool(fdk_settings *s, const char *key, bool value);`](../include/fdk/fdk.h#L1919)
- [`int fdk_settings_set_double(fdk_settings *s, const char *key, double value);`](../include/fdk/fdk.h#L1918)
- [`int fdk_settings_set_int(fdk_settings *s, const char *key, int value);`](../include/fdk/fdk.h#L1917)
- [`size_t fdk_shape_arabic(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L78)
- [`size_t fdk_shape_indic(const char *utf8, char *out, size_t cap);`](../include/fdk/fdk_unicode.h#L88)
- [`void fdk_shutdown(void);`](../include/fdk/fdk.h#L110)
- [`uint64_t fdk_signal_connect(fdk_object *obj, const char *detailed_signal, fdk_signal_fn fn, void *user);`](../include/fdk/fdk.h#L332)
- [`void fdk_signal_disconnect(fdk_object *obj, uint64_t id);`](../include/fdk/fdk.h#L335)
- [`bool fdk_signal_emit(fdk_object *obj, const char *detailed_signal, void *event);`](../include/fdk/fdk.h#L342)
- [`bool fdk_signal_has_handler(fdk_object *obj, const char *detailed_signal);`](../include/fdk/fdk.h#L344)
- [`int fdk_signal_handler_block(fdk_object *obj, uint64_t id);`](../include/fdk/fdk.h#L338)
- [`int fdk_signal_handler_unblock(fdk_object *obj, uint64_t id);`](../include/fdk/fdk.h#L339)
- [`int fdk_signal_n_handlers(fdk_object *obj);`](../include/fdk/fdk.h#L347)
- [`uint64_t fdk_signal_scope_connect(fdk_signal_scope *scope, fdk_object *obj, const char *detailed_signal, fdk_signal_fn fn, void *user);`](../include/fdk/fdk.h#L361)
- [`void fdk_signal_scope_destroy(fdk_signal_scope *scope);`](../include/fdk/fdk.h#L357)
- [`int fdk_signal_scope_n(fdk_signal_scope *scope);`](../include/fdk/fdk.h#L369)
- [`fdk_signal_scope *fdk_signal_scope_new(void);`](../include/fdk/fdk.h#L356)
- [`void fdk_signal_scope_prune(fdk_signal_scope *scope);`](../include/fdk/fdk.h#L366)
- [`int fdk_str_append(fdk_str *s, const char *utf8, size_t len);`](../include/fdk/fdk.h#L1789)
- [`int fdk_str_append_char(fdk_str *s, uint32_t cp);`](../include/fdk/fdk.h#L1793)
- [`int fdk_str_append_str(fdk_str *s, const fdk_str *other);`](../include/fdk/fdk.h#L1790)
- [`int fdk_str_appendf(fdk_str *s, const char *fmt, ...);`](../include/fdk/fdk.h#L1791)
- [`void fdk_str_clear(fdk_str *s);`](../include/fdk/fdk.h#L1785)
- [`bool fdk_str_erase(fdk_str *s, size_t pos, size_t len);`](../include/fdk/fdk.h#L1795)
- [`void fdk_str_free(fdk_str *s);`](../include/fdk/fdk.h#L1784)
- [`void fdk_str_init(fdk_str *s);`](../include/fdk/fdk.h#L1783)
- [`int fdk_str_insert(fdk_str *s, size_t pos, const char *utf8, size_t len);`](../include/fdk/fdk.h#L1796)
- [`int fdk_str_reserve(fdk_str *s, size_t cap);`](../include/fdk/fdk.h#L1786)
- [`int fdk_str_set(fdk_str *s, const char *utf8, size_t len);`](../include/fdk/fdk.h#L1788)
- [`fdk_system_theme fdk_system_theme_get(void);`](../include/fdk/fdk.h#L701)

- [`fdk_svg_animation *fdk_svg_animation_load(const char *svg);`](../include/fdk/fdk.h#L2150)
- [`void fdk_svg_animation_free(fdk_svg_animation *a);`](../include/fdk/fdk.h#L2151)
- [`double fdk_svg_animation_duration(const fdk_svg_animation *a);`](../include/fdk/fdk.h#L2152)
- [`bool fdk_svg_animation_loops(const fdk_svg_animation *a);`](../include/fdk/fdk.h#L2153)
- [`bool fdk_svg_animation_draw(const fdk_svg_animation *a, fdk_canvas *, int x, int y, int size, fdk_color current_color, double seconds);`](../include/fdk/fdk.h#L2155)
- [`bool fdk_svg_animation_draw_symbolic(const fdk_svg_animation *a, fdk_canvas *, int x, int y, int size, fdk_color fg, fdk_color success, fdk_color warning, fdk_color error, double seconds);`](../include/fdk/fdk.h#L2156)
- [`fdk_anim_image *fdk_svg_animation_frames(const fdk_svg_animation *a, int size, fdk_color current_color, int fps);`](../include/fdk/fdk.h#L2159)
- [`int fdk_svg_hit_test(const fdk_svg_animation *a, int x, int y, int size, int px, int py, double seconds);`](../include/fdk/fdk.h#L2169)
- [`int fdk_svg_shape_count(const fdk_svg_animation *a);`](../include/fdk/fdk.h#L2171)
- [`char *fdk_svg_shape_id(const fdk_svg_animation *a, int index);`](../include/fdk/fdk.h#L2172)

### T

- [`double fdk_text_contrast(void);`](../include/fdk/fdk.h#L1112)
- [`double fdk_text_gamma(void);`](../include/fdk/fdk.h#L1111)
- [`void fdk_text_set_contrast(double contrast);`](../include/fdk/fdk.h#L1110)
- [`void fdk_text_set_gamma(double gamma);`](../include/fdk/fdk.h#L1109)
- [`void fdk_text_set_subpixel(fdk_subpixel mode);`](../include/fdk/fdk.h#L1140)
- [`fdk_subpixel fdk_text_subpixel(void);`](../include/fdk/fdk.h#L1141)
- [`int fdk_text_width(const fdk_font *font, const char *utf8, int len);`](../include/fdk/fdk.h#L1080)
- [`int fdk_text_width_266(const fdk_font *font, const char *utf8, int len);`](../include/fdk/fdk.h#L1081)
- [`void fdk_theme_default(fdk_theme *t);`](../include/fdk/fdk.h#L1225)
- [`int fdk_theme_load(fdk_theme *t, const char *path);`](../include/fdk/fdk.h#L1226)
- [`uint64_t fdk_time_ms(void);`](../include/fdk/fdk.h#L119)
- [`fdk_timer fdk_timer_after(int delay_ms, void (*fn)(void *user), void *user);`](../include/fdk/fdk.h#L1874)
- [`void fdk_timer_cancel(fdk_timer id);`](../include/fdk/fdk.h#L1877)
- [`fdk_timer fdk_timer_every(int interval_ms, void (*fn)(void *user), void *user);`](../include/fdk/fdk.h#L1875)
- [`fdk_tray_icon *fdk_tray_icon_create(const fdk_canvas *icon, const char *tooltip, void (*on_activate)(void *user), void *user);`](../include/fdk/fdk.h#L2143)
- [`void fdk_tray_icon_destroy(fdk_tray_icon *tray);`](../include/fdk/fdk.h#L2147)
- [`void fdk_tray_icon_set_icon(fdk_tray_icon *tray, const fdk_canvas *icon);`](../include/fdk/fdk.h#L2146)
- [`void *fdk_type_class_data(fdk_type_id type, fdk_type_id ancestor);`](../include/fdk/fdk.h#L212)
- [`bool fdk_type_implements(fdk_type_id type, fdk_type_id iface);`](../include/fdk/fdk.h#L209)
- [`void *fdk_type_interface_data(fdk_type_id type, fdk_type_id iface);`](../include/fdk/fdk.h#L215)
- [`bool fdk_type_is_a(fdk_type_id type, fdk_type_id ancestor);`](../include/fdk/fdk.h#L207)
- [`const char *fdk_type_name(fdk_type_id type);`](../include/fdk/fdk.h#L204)
- [`fdk_type_id fdk_type_parent(fdk_type_id type);`](../include/fdk/fdk.h#L205)
- [`fdk_type_id fdk_type_register(const fdk_type_info *info);`](../include/fdk/fdk.h#L201)
- [`int fdk_type_find_property(fdk_type_id type, const char *name);`](../include/fdk/fdk.h#L494)
- [`int fdk_type_install_property(fdk_type_id type, const fdk_property_info *info);`](../include/fdk/fdk.h#L486)
- [`int fdk_type_n_properties(fdk_type_id type);`](../include/fdk/fdk.h#L491)
- [`const fdk_property_info *fdk_type_property(fdk_type_id type, int index);`](../include/fdk/fdk.h#L492)

### U

- [`int fdk_ucd_version(void);`](../include/fdk/fdk_unicode.h#L120)
- [`size_t fdk_utf8_case(const char *utf8, char *out, size_t cap, int mode);`](../include/fdk/fdk_unicode.h#L58)
- [`uint32_t fdk_utf8_grapheme_next(const char *s, size_t *i);`](../include/fdk/fdk_unicode.h#L66)
- [`bool fdk_utf8_is_rtl(uint32_t cp);`](../include/fdk/fdk_unicode.h#L61)
- [`uint32_t fdk_utf8_lower(uint32_t cp);`](../include/fdk/fdk_unicode.h#L42)
- [`uint32_t fdk_utf8_next(const char *s, size_t *i);`](../include/fdk/fdk_unicode.h#L37)
- [`size_t fdk_utf8_normalize(const char *utf8, char *out, size_t cap, int form);`](../include/fdk/fdk_unicode.h#L98)
- [`uint32_t fdk_utf8_upper(uint32_t cp);`](../include/fdk/fdk_unicode.h#L41)
- [`int fdk_utf8_width(uint32_t cp);`](../include/fdk/fdk_unicode.h#L69)

### V

- [`bool fdk_value_as_bool(const fdk_value *v);`](../include/fdk/fdk.h#L439)
- [`int64_t fdk_value_as_int(const fdk_value *v);`](../include/fdk/fdk.h#L440)
- [`double fdk_value_as_double(const fdk_value *v);`](../include/fdk/fdk.h#L441)
- [`int fdk_value_as_string(const fdk_value *v, char *buf, size_t cap);`](../include/fdk/fdk.h#L450)
- [`void fdk_value_clear(fdk_value *v);`](../include/fdk/fdk.h#L407)
- [`int fdk_value_copy(fdk_value *dst, const fdk_value *src);`](../include/fdk/fdk.h#L411)
- [`bool fdk_value_equal(const fdk_value *a, const fdk_value *b);`](../include/fdk/fdk.h#L414)
- [`bool fdk_value_get_bool(const fdk_value *v);`](../include/fdk/fdk.h#L429)
- [`double fdk_value_get_double(const fdk_value *v);`](../include/fdk/fdk.h#L431)
- [`int64_t fdk_value_get_int(const fdk_value *v);`](../include/fdk/fdk.h#L430)
- [`fdk_object *fdk_value_get_object(const fdk_value *v);`](../include/fdk/fdk.h#L433)
- [`const char *fdk_value_get_string(const fdk_value *v);`](../include/fdk/fdk.h#L432)
- [`int fdk_value_parse(fdk_value_type type, const char *text, fdk_value *out);`](../include/fdk/fdk.h#L452)
- [`void fdk_value_set_bool(fdk_value *v, bool b);`](../include/fdk/fdk.h#L420)
- [`void fdk_value_set_double(fdk_value *v, double d);`](../include/fdk/fdk.h#L422)
- [`void fdk_value_set_int(fdk_value *v, int64_t i);`](../include/fdk/fdk.h#L421)
- [`int fdk_value_set_object(fdk_value *v, fdk_object *obj);`](../include/fdk/fdk.h#L424)
- [`int fdk_value_set_string(fdk_value *v, const char *utf8);`](../include/fdk/fdk.h#L423)
- [`void *fdk_vec_at(const fdk_vec *v, size_t index);`](../include/fdk/fdk.h#L1822)
- [`void fdk_vec_clear(fdk_vec *v);`](../include/fdk/fdk.h#L1820)
- [`void fdk_vec_free(fdk_vec *v);`](../include/fdk/fdk.h#L1814)
- [`void fdk_vec_init(fdk_vec *v, size_t elem_size);`](../include/fdk/fdk.h#L1813)
- [`int fdk_vec_insert(fdk_vec *v, size_t index, const void *elem);`](../include/fdk/fdk.h#L1817)
- [`int fdk_vec_push(fdk_vec *v, const void *elem);`](../include/fdk/fdk.h#L1816)
- [`void fdk_vec_remove(fdk_vec *v, size_t index);`](../include/fdk/fdk.h#L1818)
- [`void fdk_vec_remove_range(fdk_vec *v, size_t index, size_t count);`](../include/fdk/fdk.h#L1819)
- [`int fdk_vec_reserve(fdk_vec *v, size_t cap);`](../include/fdk/fdk.h#L1815)
- [`void fdk_vec_sort(fdk_vec *v, int (*cmp)(const void *, const void *));`](../include/fdk/fdk.h#L1823)
- [`uint32_t fdk_version_number(void);`](../include/fdk/fdk.h#L68)
- [`const char *fdk_version_string(void);`](../include/fdk/fdk.h#L66)

### W

- [`bool fdk_wait_event(fdk_event *out, int timeout_ms);`](../include/fdk/fdk.h#L855)
- [`void fdk_weak_destroy(fdk_weak *w);`](../include/fdk/fdk.h#L301)
- [`fdk_object *fdk_weak_get(fdk_weak *w);`](../include/fdk/fdk.h#L300)
- [`fdk_weak *fdk_weak_new(fdk_object *obj);`](../include/fdk/fdk.h#L299)
- [`fdk_widget *fdk_widget_add(fdk_widget *parent, fdk_widget_type type);`](../include/fdk/fdk.h#L1281)
- [`int fdk_widget_calendar_day(const fdk_widget *cal);`](../include/fdk/fdk.h#L1655)
- [`void fdk_widget_calendar_get(const fdk_widget *cal, int *year, int *month);`](../include/fdk/fdk.h#L1664)
- [`void fdk_widget_calendar_set(fdk_widget *cal, int year, int month);`](../include/fdk/fdk.h#L1654)
- [`bool fdk_widget_checked(const fdk_widget *w);`](../include/fdk/fdk.h#L1409)
- [`fdk_widget *fdk_widget_child_at(fdk_widget *w, int index);`](../include/fdk/fdk.h#L1431)
- [`int fdk_widget_child_count(const fdk_widget *w);`](../include/fdk/fdk.h#L1430)
- [`void fdk_widget_combo_set_editable(fdk_widget *w, bool editable);`](../include/fdk/fdk.h#L1581)
- [`fdk_widget *fdk_widget_create(fdk_window *win);`](../include/fdk/fdk.h#L1279)
- [`void fdk_widget_destroy(fdk_widget *w);`](../include/fdk/fdk.h#L1282)
- [`bool fdk_widget_dispatch(fdk_window *win, const fdk_event *ev);`](../include/fdk/fdk.h#L1670)
- [`bool fdk_widget_enabled(const fdk_widget *w);`](../include/fdk/fdk.h#L1432)
- [`void fdk_widget_entry_clear_selection(fdk_widget *entry);`](../include/fdk/fdk.h#L1481)
- [`void fdk_widget_entry_select(fdk_widget *entry, int from, int to);`](../include/fdk/fdk.h#L1478)
- [`const char *fdk_widget_entry_selected_text(fdk_widget *entry);`](../include/fdk/fdk.h#L1480)
- [`bool fdk_widget_expanded(const fdk_widget *expander);`](../include/fdk/fdk.h#L1585)
- [`void fdk_widget_focus(fdk_widget *w);`](../include/fdk/fdk.h#L1296)
- [`void fdk_widget_frame(fdk_window *win);`](../include/fdk/fdk.h#L1672)
- [`const fdk_image *fdk_widget_get_image(const fdk_widget *w);`](../include/fdk/fdk.h#L1936)
- [`fdk_widget_type fdk_widget_get_type(const fdk_widget *w);`](../include/fdk/fdk.h#L1284)
- [`void *fdk_widget_get_user_data(const fdk_widget *w);`](../include/fdk/fdk.h#L1436)
- [`bool fdk_widget_has_focus(const fdk_widget *w);`](../include/fdk/fdk.h#L1434)
- [`const fdk_image *fdk_widget_image(const fdk_widget *w);`](../include/fdk/fdk.h#L2160)
- [`void fdk_widget_invalidate(fdk_widget *);`](../include/fdk/fdk.h#L1342)
- [`int fdk_widget_list_add(fdk_widget *w, const char *utf8);`](../include/fdk/fdk.h#L1516)
- [`int fdk_widget_list_clear(fdk_widget *list);`](../include/fdk/fdk.h#L1544)
- [`int fdk_widget_list_count(const fdk_widget *w);`](../include/fdk/fdk.h#L1525)
- [`void fdk_widget_list_ensure_visible(fdk_widget *list, int index);`](../include/fdk/fdk.h#L1549)
- [`int fdk_widget_list_insert(fdk_widget *list, int index, const char *utf8);`](../include/fdk/fdk.h#L1546)
- [`const char *fdk_widget_list_item(const fdk_widget *w, int index);`](../include/fdk/fdk.h#L1526)
- [`int fdk_widget_list_remove(fdk_widget *list, int index);`](../include/fdk/fdk.h#L1545)
- [`int fdk_widget_list_set_item(fdk_widget *list, int index, const char *utf8);`](../include/fdk/fdk.h#L1547)
- [`fdk_widget *fdk_widget_menu_add(fdk_widget *bar, const char *title);`](../include/fdk/fdk.h#L2167)
- [`int fdk_widget_menu_item(fdk_widget *menu, const char *label, const char *shortcut);`](../include/fdk/fdk.h#L2176)
- [`int fdk_widget_menu_item_check(fdk_widget *menu, const char *label, const char *shortcut, bool checked);`](../include/fdk/fdk.h#L2177)
- [`bool fdk_widget_menu_item_checked(fdk_widget *menu, int index);`](../include/fdk/fdk.h#L2186)
- [`int fdk_widget_menu_item_radio(fdk_widget *menu, const char *label, const char *shortcut);`](../include/fdk/fdk.h#L2179)
- [`int fdk_widget_menu_item_separator(fdk_widget *menu);`](../include/fdk/fdk.h#L2181)
- [`void fdk_widget_menu_item_set_checked(fdk_widget *menu, int index, bool checked);`](../include/fdk/fdk.h#L2187)
- [`int fdk_widget_menu_item_submenu(fdk_widget *menu, const char *label, fdk_widget *submenu);`](../include/fdk/fdk.h#L2182)
- [`fdk_widget *fdk_widget_parent(fdk_widget *w);`](../include/fdk/fdk.h#L1289)
- [`void fdk_widget_rect(const fdk_widget *w, int *x, int *y, int *width, int *height);`](../include/fdk/fdk.h#L1287)
- [`void fdk_widget_remove_all_children(fdk_widget *w);`](../include/fdk/fdk.h#L1437)
- [`int fdk_widget_scroll(fdk_widget *w);`](../include/fdk/fdk.h#L1504)
- [`int fdk_widget_scroll_max(fdk_widget *w);`](../include/fdk/fdk.h#L1508)
- [`int fdk_widget_selected(fdk_widget *w);`](../include/fdk/fdk.h#L1667)
- [`int fdk_widget_selected_at(const fdk_widget *list, int occurrence);`](../include/fdk/fdk.h#L1552)
- [`int fdk_widget_selected_count(const fdk_widget *list);`](../include/fdk/fdk.h#L1551)
- [`void fdk_widget_set_active(fdk_widget *w, bool active);`](../include/fdk/fdk.h#L1587)
- [`void fdk_widget_set_built_in_hscrollbar(fdk_widget *w, bool on);`](../include/fdk/fdk.h#L1554)
- [`void fdk_widget_set_built_in_scrollbar(fdk_widget *w, bool on);`](../include/fdk/fdk.h#L1553)
- [`void fdk_widget_set_checked(fdk_widget *w, bool checked);`](../include/fdk/fdk.h#L1408)
- [`int fdk_widget_set_cursor(fdk_widget *w, fdk_cursor cursor);`](../include/fdk/fdk.h#L1420)
- [`void fdk_widget_set_custom(fdk_widget *, const fdk_custom_hooks *, void *);`](../include/fdk/fdk.h#L1341)
- [`void fdk_widget_set_drag_source(fdk_widget *w, const char *const *mimes, int n_mimes, fdk_clipboard_provider payload, void *user);`](../include/fdk/fdk.h#L2033)
- [`void fdk_widget_set_drop_mimes(fdk_widget *w, const char *const *mimes, int n_mimes, fdk_drop_cb on_drop, void *user);`](../include/fdk/fdk.h#L2021)
- [`void fdk_widget_set_enabled(fdk_widget *w, bool enabled);`](../include/fdk/fdk.h#L1410)
- [`void fdk_widget_set_expand(fdk_widget *w, bool expand);`](../include/fdk/fdk.h#L1443)
- [`void fdk_widget_set_expand_weight(fdk_widget *w, int weight);`](../include/fdk/fdk.h#L1464)
- [`void fdk_widget_set_expanded(fdk_widget *expander, bool expanded);`](../include/fdk/fdk.h#L1584)
- [`void fdk_widget_set_grid(fdk_widget *w, int cols, int pad, int spacing);`](../include/fdk/fdk.h#L1487)
- [`void fdk_widget_set_handlers(fdk_widget *w, const fdk_widget_handlers *h, void *user);`](../include/fdk/fdk.h#L1412)
- [`int fdk_widget_set_image(fdk_widget *w, const fdk_image *img);`](../include/fdk/fdk.h#L2158)
- [`int fdk_widget_set_anim_image(fdk_widget *w, const fdk_anim_image *a);`](../include/fdk/fdk.h#L3672)
- [`void fdk_widget_set_image_scaled(fdk_widget *w, bool scaled);`](../include/fdk/fdk.h#L2159)
- [`void fdk_widget_set_indeterminate(fdk_widget *w, bool indeterminate);`](../include/fdk/fdk.h#L1579)
- [`void fdk_widget_set_label_align(fdk_widget *label, fdk_align align);`](../include/fdk/fdk.h#L1623)
- [`void fdk_widget_set_label_ellipsize(fdk_widget *label, bool ellipsize);`](../include/fdk/fdk.h#L1622)
- [`void fdk_widget_set_label_selectable(fdk_widget *label, bool selectable);`](../include/fdk/fdk.h#L1624)
- [`void fdk_widget_set_label_wrap(fdk_widget *label, bool wrap);`](../include/fdk/fdk.h#L1621)
- [`void fdk_layout_measure_child(fdk_widget *child, int *width, int *height);`](../include/fdk/fdk.h#L1397)
- [`fdk_layout_manager *fdk_layout_custom_new(const fdk_layout_vtable *vt, void *user);`](../include/fdk/fdk.h#L1377)
- [`int fdk_layout_child(fdk_widget *child, int x, int y, int width, int height);`](../include/fdk/fdk.h#L1392)
- [`void fdk_layout_manager_unref(fdk_layout_manager *m);`](../include/fdk/fdk.h#L1379)
- [`int fdk_widget_set_layout_manager(fdk_widget *container, fdk_layout_manager *m);`](../include/fdk/fdk.h#L1384)
- [`void fdk_widget_set_layout(fdk_widget *w, fdk_direction dir, fdk_align align, int pad, int spacing);`](../include/fdk/fdk.h#L1482)
- [`void fdk_widget_set_margin(fdk_widget *w, int pixels);`](../include/fdk/fdk.h#L1461)
- [`void fdk_widget_set_max_length(fdk_widget *entry, int bytes);`](../include/fdk/fdk.h#L1477)
- [`void fdk_widget_set_max_size(fdk_widget *w, int width, int height);`](../include/fdk/fdk.h#L1463)
- [`void fdk_widget_set_min_size(fdk_widget *w, int width, int height);`](../include/fdk/fdk.h#L1462)
- [`void fdk_widget_set_multiselect(fdk_widget *list, bool multi);`](../include/fdk/fdk.h#L1550)
- [`void fdk_widget_set_password_mode(fdk_widget *entry, bool password);`](../include/fdk/fdk.h#L1476)
- [`void fdk_widget_set_placeholder(fdk_widget *entry, const char *text);`](../include/fdk/fdk.h#L1475)
- [`void fdk_widget_set_popup(fdk_widget *w, bool popup);`](../include/fdk/fdk.h#L1493)
- [`void fdk_widget_set_pos(fdk_widget *w, int x, int y);`](../include/fdk/fdk.h#L1492)
- [`void fdk_widget_set_progress(fdk_widget *w, double fraction);`](../include/fdk/fdk.h#L1578)
- [`void fdk_widget_set_scale(fdk_window *win, double scale);`](../include/fdk/fdk.h#L1500)
- [`void fdk_widget_set_scroll(fdk_widget *w, int px);`](../include/fdk/fdk.h#L1503)
- [`void fdk_widget_set_scrolled(fdk_widget *container, bool scrolled);`](../include/fdk/fdk.h#L1465)
- [`void fdk_widget_set_selected(fdk_widget *list, int index);`](../include/fdk/fdk.h#L1548)
- [`void fdk_widget_set_size(fdk_widget *w, int width, int height);`](../include/fdk/fdk.h#L1440)
- [`void fdk_widget_set_split_position(fdk_widget *split, double fraction);`](../include/fdk/fdk.h#L1619)
- [`void fdk_widget_set_text(fdk_widget *w, const char *utf8);`](../include/fdk/fdk.h#L1290)
- [`void fdk_widget_set_theme(fdk_window *win, const fdk_theme *theme);`](../include/fdk/fdk.h#L1496)
- [`void fdk_widget_set_thumb(fdk_widget *w, double ratio);`](../include/fdk/fdk.h#L1513)
- [`void fdk_widget_set_tooltip(fdk_widget *w, const char *text);`](../include/fdk/fdk.h#L1586)
- [`void fdk_widget_set_user_data(fdk_widget *w, void *data);`](../include/fdk/fdk.h#L1435)
- [`void fdk_widget_set_value(fdk_widget *w, double value);`](../include/fdk/fdk.h#L1511)
- [`void fdk_widget_set_vertical(fdk_widget *w, bool vertical);`](../include/fdk/fdk.h#L1577)
- [`void fdk_widget_set_visible(fdk_widget *w, bool visible);`](../include/fdk/fdk.h#L1411)
- [`void fdk_widget_slider_set_range(fdk_widget *w, double min, double max);`](../include/fdk/fdk.h#L1576)
- [`void fdk_widget_spin_set_range(fdk_widget *w, double min, double max);`](../include/fdk/fdk.h#L1580)
- [`double fdk_widget_split_position(const fdk_widget *split);`](../include/fdk/fdk.h#L1620)
- [`int fdk_widget_tab_scroll(const fdk_widget *tabs);`](../include/fdk/fdk.h#L1662)
- [`void fdk_widget_tab_scroll_by(fdk_widget *tabs, int pixels);`](../include/fdk/fdk.h#L1663)
- [`int fdk_widget_table_add_column(fdk_widget *table, const char *title);`](../include/fdk/fdk.h#L1649)
- [`int fdk_widget_table_add_row(fdk_widget *table, ...);`](../include/fdk/fdk.h#L1650)
- [`const char *fdk_widget_table_cell(fdk_widget *table, int row, int col);`](../include/fdk/fdk.h#L1651)
- [`void fdk_widget_table_clear(fdk_widget *);`](../include/fdk/fdk.h#L1645)
- [`void fdk_widget_table_get_sort(fdk_widget *table, int *column, bool *descending);`](../include/fdk/fdk.h#L1652)
- [`bool fdk_widget_table_remove_row(fdk_widget *, int row);`](../include/fdk/fdk.h#L1644)
- [`bool fdk_widget_table_set_cell(fdk_widget *, int row, int col, const char *);`](../include/fdk/fdk.h#L1643)
- [`int fdk_widget_tabs_add(fdk_widget *tabs, const char *label, bool closable);`](../include/fdk/fdk.h#L2200)
- [`void fdk_widget_tabs_remove(fdk_widget *tabs, int index);`](../include/fdk/fdk.h#L2204)
- [`bool fdk_widget_tabs_rename(fdk_widget *tabs, int index, const char *label);`](../include/fdk/fdk.h#L2202)
- [`void fdk_widget_tabs_select(fdk_widget *tabs, int index);`](../include/fdk/fdk.h#L2203)
- [`int fdk_widget_tabs_selected(const fdk_widget *tabs);`](../include/fdk/fdk.h#L2205)
- [`void fdk_widget_tabs_set_page(fdk_widget *tabs, int index, fdk_widget *page);`](../include/fdk/fdk.h#L2207)
- [`const char *fdk_widget_text(fdk_widget *w);`](../include/fdk/fdk.h#L1291)
- [`void fdk_widget_textedit_caret(fdk_widget *edit, int *byte_pos, int *line, int *column);`](../include/fdk/fdk.h#L2224)
- [`bool fdk_widget_textedit_modified(const fdk_widget *edit);`](../include/fdk/fdk.h#L2227)
- [`bool fdk_widget_textedit_replace_selection(fdk_widget *edit, const char *utf8);`](../include/fdk/fdk.h#L2222)
- [`void fdk_widget_textedit_select(fdk_widget *edit, int start_byte, int end_byte);`](../include/fdk/fdk.h#L2223)
- [`bool fdk_widget_textedit_selection(const fdk_widget *edit, int *start, int *end);`](../include/fdk/fdk.h#L2221)
- [`void fdk_widget_textedit_set_modified(fdk_widget *edit, bool modified);`](../include/fdk/fdk.h#L2226)
- [`void fdk_widget_textedit_set_wrap(fdk_widget *edit, bool wrap);`](../include/fdk/fdk.h#L2217)
- [`const char *fdk_widget_textedit_text(fdk_widget *edit);`](../include/fdk/fdk.h#L2216)
- [`fdk_widget *fdk_widget_toolbar_item_add(fdk_widget *toolbar, const char *text);`](../include/fdk/fdk.h#L1582)
- [`void fdk_widget_tree_clear(fdk_widget *);`](../include/fdk/fdk.h#L1648)
- [`bool fdk_widget_tree_remove(fdk_widget *, int row);`](../include/fdk/fdk.h#L1647)
- [`bool fdk_widget_tree_rename(fdk_widget *, int row, const char *);`](../include/fdk/fdk.h#L1646)
- [`int fdk_widget_tree_row_add(fdk_widget *tree, int parent_row, const char *text);`](../include/fdk/fdk.h#L1636)
- [`bool fdk_widget_tree_row_expanded(fdk_widget *tree, int row);`](../include/fdk/fdk.h#L1639)
- [`const char *fdk_widget_tree_row_text(fdk_widget *tree, int row);`](../include/fdk/fdk.h#L1638)
- [`void fdk_widget_tree_set_expanded(fdk_widget *tree, int row, bool open);`](../include/fdk/fdk.h#L1640)
- [`double fdk_widget_value(fdk_widget *w);`](../include/fdk/fdk.h#L1512)
- [`bool fdk_widget_visible(const fdk_widget *w);`](../include/fdk/fdk.h#L1433)
- [`void fdk_window_cancel_close(fdk_window *win);`](../include/fdk/fdk.h#L632)
- [`fdk_canvas *fdk_window_canvas(fdk_window *win);`](../include/fdk/fdk.h#L730)
- [`void fdk_window_content_rect(const fdk_window *win, int *x, int *y, int *w, int *h);`](../include/fdk/fdk.h#L620)
- [`fdk_window *fdk_window_create(const fdk_window_desc *desc);`](../include/fdk/fdk.h#L593)
- [`bool fdk_window_csd(const fdk_window *win);`](../include/fdk/fdk.h#L611)
- [`void fdk_window_destroy(fdk_window *win);`](../include/fdk/fdk.h#L597)
- [`bool fdk_window_frame_pending(fdk_window *win);`](../include/fdk/fdk.h#L1720)
- [`int fdk_window_fullscreen(fdk_window *win, bool fullscreen);`](../include/fdk/fdk.h#L679)
- [`int fdk_window_get_position(const fdk_window *win, int *x, int *y);`](../include/fdk/fdk.h#L686)
- [`void fdk_window_get_size(fdk_window *win, int *width, int *height);`](../include/fdk/fdk.h#L600)
- [`bool fdk_window_gl_make_current(fdk_window *);`](../include/fdk/fdk.h#L1708)
- [`fdk_gl_proc fdk_window_gl_proc(fdk_window *, const char *name);`](../include/fdk/fdk.h#L1709)
- [`bool fdk_window_gl_swap(fdk_window *);`](../include/fdk/fdk.h#L1710)
- [`bool fdk_window_is_fullscreen(const fdk_window *win);`](../include/fdk/fdk.h#L680)
- [`unsigned long fdk_window_last_present_pixels(fdk_window *win);`](../include/fdk/fdk.h#L1694)
- [`bool fdk_window_maximized(const fdk_window *win);`](../include/fdk/fdk.h#L642)
- [`void fdk_window_minimize(fdk_window *win);`](../include/fdk/fdk.h#L640)
- [`int fdk_window_output_at(const fdk_window *win, int index, fdk_output *out);`](../include/fdk/fdk.h#L695)
- [`int fdk_window_output_count(const fdk_window *win);`](../include/fdk/fdk.h#L694)
- [`void fdk_window_present(fdk_window *win);`](../include/fdk/fdk.h#L735)
- [`void fdk_window_request_close(fdk_window *win);`](../include/fdk/fdk.h#L630)
- [`double fdk_window_scale(const fdk_window *win);`](../include/fdk/fdk.h#L733)
- [`int fdk_window_set_always_on_top(fdk_window *win, bool on_top);`](../include/fdk/fdk.h#L687)
- [`void fdk_window_set_csd(fdk_window *win, bool csd);`](../include/fdk/fdk.h#L610)
- [`int fdk_window_set_cursor(fdk_window *win, fdk_cursor cursor);`](../include/fdk/fdk.h#L726)
- [`int fdk_window_set_icon(fdk_window *win, const uint32_t *argb, int width, int height);`](../include/fdk/fdk.h#L681)
- [`int fdk_window_set_max_size(fdk_window *win, int width, int height);`](../include/fdk/fdk.h#L684)
- [`void fdk_window_set_maximized(fdk_window *win, bool maximize);`](../include/fdk/fdk.h#L641)
- [`int fdk_window_set_min_size(fdk_window *win, int width, int height);`](../include/fdk/fdk.h#L683)
- [`int fdk_window_set_opacity(fdk_window *win, double opacity);`](../include/fdk/fdk.h#L689)
- [`int fdk_window_set_position(fdk_window *win, int x, int y);`](../include/fdk/fdk.h#L685)
- [`void fdk_window_set_should_close(fdk_window *win);`](../include/fdk/fdk.h#L627)
- [`void fdk_window_set_title(fdk_window *win, const char *title);`](../include/fdk/fdk.h#L599)
- [`int fdk_window_set_transient_for(fdk_window *win, fdk_window *parent);`](../include/fdk/fdk.h#L688)
- [`bool fdk_window_should_close(fdk_window *win);`](../include/fdk/fdk.h#L624)
