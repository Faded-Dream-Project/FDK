# FDK API guide — the twelve common tasks

Raw C17, one header per topic: `fdk/fdk.h` (everything core), plus
`fdk/fdk_unicode.h`, `fdk/fdk_compose.h`, `fdk/fdk_i18n.h`. All code
below compiles with `-lfdk -lm` (see `fdk.pc`). Everything is
pull-based: you draw into a canvas, then present it.

## 1. Window

```c
#include <fdk/fdk.h>
fdk_init(FDK_PLATFORM_AUTO);            /* tries Wayland, then X11    */
fdk_window_desc d = { .width = 640, .height = 480, .title = "Hi" };
fdk_window *win = fdk_window_create(&d);
/* ... main loop (see 2) ... */
fdk_window_destroy(win);
fdk_shutdown();
```

`fdk_window_canvas(win)` is the framebuffer you draw into;
`fdk_window_present(win)` pushes it to the screen. `fdk_last_error()`
explains every NULL/−1. Sizes: `fdk_window_get_size`, fullscreen,
icon, position and per-output APIs are in `fdk.h` ("window
management").

## 2. Events

```c
fdk_event ev;
while (!fdk_window_should_close(win)) {
    /* draw, then present, then wait */
    fdk_window_present(win);
    if (!fdk_wait_event(&ev, 16))      /* ms; -1 blocks */
        continue;
    switch (ev.type) {
    case FDK_EVENT_KEY:        /* ev.as.key.sym / .codepoint / .down */
    case FDK_EVENT_POINTER_MOTION:
    case FDK_EVENT_POINTER_BUTTON:
    case FDK_EVENT_POINTER_WHEEL:
    case FDK_EVENT_IME:        /* check as.ime.kind for preedit or commit */
    case FDK_EVENT_WINDOW_CLOSE:      /* fdk_window_set_should_close(win) */
        break;
    default: break;
    }
}
```

## 3. Widgets

```c
fdk_widget *root = fdk_widget_create(win);      /* the tree root */
fdk_widget_set_layout(root, FDK_DIR_V, FDK_ALIGN_FILL, 8, 4);
fdk_widget *label = fdk_widget_add(root, FDK_W_LABEL);
fdk_widget_set_text(label, "Hello");
fdk_widget *btn = fdk_widget_add(root, FDK_W_BUTTON);
fdk_widget_set_text(btn, "Click me");
fdk_widget_handlers h = { .on_click = my_click_cb };
fdk_widget_set_handlers(btn, &h, my_user_ptr);
/* one frame lays out, paints and delivers events: */
fdk_widget_frame(win);
```

Types: LABEL, BUTTON, ENTRY, TEXTVIEW, LIST, TREE, TABLE, CONTAINER,
CHECK, RADIO, SLIDER, PROGRESS, SPIN, COMBO, MENU, SPLIT, STATUSBAR,
TOOLBAR, GROUPBOX, EXPANDER, LINK, IMAGE, SCROLLED, CALENDAR, the
display widgets LEVELBAR, LCD, INFOBAR and RICHTEXT, the button
family TOGGLE, MENUBUTTON, SPLITBUTTON, BUTTONBOX, COLORBUTTON,
FONTBUTTON and FILEBUTTON, the input widgets DIAL, RANGESLIDER and
KEYSEQ, and the containers STACK, REVEALER and FORM.

```c
/* a picture that keeps its aspect ratio inside its rect */
fdk_widget *pic = fdk_widget_add(root, FDK_W_IMAGE);
fdk_widget_set_image(pic, image);
fdk_widget_image_set_fit(pic, FDK_IMAGE_FIT_CONTAIN);

/* a level bar in blocks and a seven-segment number */
fdk_widget *level = fdk_widget_add(root, FDK_W_LEVELBAR);
fdk_widget_level_set_blocks(level, 4);
fdk_widget_level_set_value(level, 0.75);
fdk_widget *lcd = fdk_widget_add(root, FDK_W_LCD);
fdk_widget_lcd_set_digits(lcd, 4, 1);
fdk_widget_lcd_set_value(lcd, 21.5);

/* an info bar whose button and close box fire handlers */
fdk_widget *bar = fdk_widget_add(root, FDK_W_INFOBAR);
fdk_widget_set_text(bar, "The battery is low.");
fdk_widget_infobar_set_kind(bar, FDK_INFOBAR_WARNING);
fdk_widget_infobar_add_button(bar, "Charge", 1);       /* on_menu(bar, 1) */
fdk_widget_infobar_set_show_close_button(bar, true);   /* on_close(bar, 0) */

/* rich text with a link: on_menu(rich, link index) */
fdk_widget *rich = fdk_widget_add(root, FDK_W_RICHTEXT);
fdk_widget_richtext_set_markup(rich, "See the <a href=\"https://example.org\">guide</a>.");
```

```c
/* the button family */
fdk_widget *menu = fdk_widget_add(root, FDK_W_MENUBUTTON);
fdk_widget_set_text(menu, "Options");
fdk_widget_menu_button_add(menu, "First");     /* on_menu(menu, 0) */

fdk_widget *box = fdk_widget_add(root, FDK_W_BUTTONBOX);
fdk_widget_button_box_add(box, "Cancel", 2);   /* on_menu(box, 2) */
fdk_widget_button_box_add(box, "OK", 1);
fdk_widget_set_label_align(box, FDK_ALIGN_END);

fdk_widget *colour = fdk_widget_add(root, FDK_W_COLORBUTTON);
fdk_widget_color_button_set_color(colour, FDK_RGB(0x53, 0xE0, 0xD3));
/* a click opens the colour dialog; a choice fires on_change */
```

```c
/* the input widgets and the entry features */
fdk_widget *search = fdk_widget_search_field_new(root, "Search...");
fdk_widget_entry_set_completions(search, words, n_words);  /* a dropdown of matches */
fdk_widget_entry_set_validator(search, my_validator, NULL); /* an error border */
fdk_widget_entry_set_mask(search, "####-##-##");            /* a fixed shape */
fdk_widget *date = fdk_widget_date_entry_new(root);          /* the same, validated */
fdk_widget *dial = fdk_widget_add(root, FDK_W_DIAL);
fdk_widget_dial_set_value(dial, 0.4);
fdk_widget *range = fdk_widget_add(root, FDK_W_RANGESLIDER);
fdk_widget_range_set(range, 0.2, 0.6);
fdk_widget *shortcut = fdk_widget_add(root, FDK_W_KEYSEQ);
fdk_widget_keyseq_set(shortcut, FDK_MOD_CTRL, FDK_KEY_NONE, 'S');
```

```c
/* the editor's commands */
fdk_widget_textedit_set_line_numbers(edit, true);
int end;
int at = fdk_widget_textedit_find(edit, "colour", 0, &end, true);
if (at >= 0)
    fdk_widget_textedit_select(edit, at, end);
fdk_widget_textedit_replace_all(edit, "colour", "color"); /* one undo step */
fdk_widget_textedit_mark_set(edit, 1, at);  /* kept in place by later edits */
fdk_widget_textedit_undo(edit);
```

```c
/* the containers */
fdk_widget *stack = fdk_widget_add(root, FDK_W_STACK);      /* one page at a time */
fdk_widget_stack_set_current(stack, 1);                      /* a switcher's choice */
fdk_widget *revealer = fdk_widget_add(root, FDK_W_REVEALER);
fdk_widget_revealer_set_reveal_child(revealer, true);        /* the child's size or none */
fdk_widget *form = fdk_widget_add(root, FDK_W_FORM);
fdk_widget_form_add(form, "Name", fdk_widget_add(form, FDK_W_ENTRY)); /* a labelled row */
```

```c
/* the emoji chooser: a popup; on_menu(chooser, index) on a choice */
fdk_widget *emoji = fdk_emoji_chooser_popup(win, x, y);
fdk_widget_emoji_chooser_set_filter(emoji, "heart");
const char *text = fdk_widget_emoji_chooser_emoji(index); /* UTF-8 */
```

A spinner (`fdk_widget_add(root, FDK_W_SPINNER)` with
`fdk_widget_set_indeterminate(w, true)`) and an indeterminate progress
bar animate on the window's frame clock by themselves: the event loop
presents their frames while it waits, and reduced motion leaves the
spinner at rest. [examples/display_widgets.c](../examples/display_widgets.c)
shows every display widget, [examples/button_family.c](../examples/button_family.c)
the button family and [examples/input_widgets.c](../examples/input_widgets.c)
the input widgets and the entry features; the details are in
[fdk.h](../include/fdk/fdk.h).

## 4. Layout

```c
fdk_widget_set_layout(box, FDK_DIR_H, FDK_ALIGN_START, 4, 2);
fdk_widget_set_size(child, 120, 30);       /* fixed wins over layout */
fdk_widget_set_expand_weight(child, 2);         /* shares the free space  */
fdk_widget_set_margin(child, 6);
fdk_widget_set_min_size(child, 40, 20);
fdk_widget_set_max_size(child, 200, 40);
```

Use `FDK_DIR_V` or `FDK_DIR_H` to stack children. Enable scrolling
with `fdk_widget_set_scrolled(container, true)` and change the pixel
offset with `fdk_widget_set_scroll`.

## 5. Canvas paths and transforms

Explicit, reusable vector geometry: build once, fill or stroke anywhere.

```c
fdk_path *p = fdk_path_create();
fdk_path_move_to(p, 10, 10);
fdk_path_line_to(p, 50, 10);
fdk_path_quadratic_to(p, 30, 40, 50, 50);   /* control, end */
fdk_path_close(p);

fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, FDK_RGB(53, 224, 211));

fdk_stroke_style st = FDK_STROKE_STYLE_INIT;  /* width 2, miter/butt */
st.width = 5;
st.join = FDK_JOIN_ROUND;
st.cap = FDK_CAP_ROUND;
double dash[2] = { 6, 4 };                    /* on, off */
st.dash = dash;
st.dash_count = 2;
st.dash_offset = 2;                          /* phase */
fdk_canvas_stroke_path(cv, p, &st, FDK_RGB(224, 165, 63));

/* the stroke's outline as a path of its own (a reusable shape) */
fdk_path *ring = fdk_path_create();
fdk_path_stroke(p, &st, ring);                /* fill ring nonzero */
fdk_path_destroy(ring);
fdk_path_destroy(p);
```

Coordinates are fractional canvas pixels, y down, finite and within
±65536; a bad argument fails the call and explains itself through
`fdk_last_error()`, leaving the path unchanged. Both fill rules are
available on every fill. Zero-length open subpaths draw a dot with a
round cap (nothing otherwise); odd dash counts repeat; all-zero dash
arrays stroke solid. `fdk_path_stroke` output contours all wind one
way — fill them with `FDK_FILL_NONZERO`. After `fdk_path_stroke` the
output path continues fresh (call `fdk_path_move_to` to build on).

### Compositing

Every primitive combines with the canvas through the current blend mode
and opacity, and a layer composites a whole group at once.

```c
fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY);     /* like globalCompositeOperation */
fdk_canvas_set_opacity(cv, 0.8);                  /* like globalAlpha */
fdk_canvas_fill_rect(cv, 20, 20, 80, 40, ink);
fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
fdk_canvas_set_opacity(cv, 1);

/* a group drawn offscreen and combined once, at half opacity */
if (fdk_canvas_push_layer(cv, 20, 20, 80, 40)) {  /* user-space bounds */
    fdk_canvas_fill_rect(cv, 0, 0, 200, 200, ink);
    fdk_canvas_set_blend(cv, FDK_BLEND_SCREEN);  /* state inside stays inside */
    fdk_canvas_fill_rect(cv, 30, 30, 40, 40, ink);
    fdk_composite how = FDK_COMPOSITE_INIT;
    how.opacity = 0.5;
    fdk_canvas_pop_layer_ex(cv, &how);            /* the group lands here */
}
```

`fdk_canvas_pop_layer` composites with the state current at the pop;
`fdk_canvas_pop_layer_ex` takes an explicit `fdk_composite` with the
blend mode, the opacity and an optional `fdk_image` mask whose alpha or
luminance scales the group. `fdk_canvas_push_mask` masks a group with a
path instead. `fdk_image_blur` and `fdk_canvas_blur` blur without a
shadow. See the [composite gallery](../examples/composite_gallery.c)
and the [composite regression](../tests/composite_regression.c).

### Transforms

Every drawing call takes user coordinates. The canvas transform maps
them to pixels; it starts as the identity and `translate`, `scale`,
`rotate` and `transform` extend it, each applying in the user space that
existed before the call (the SVG and HTML canvas order). Wrap a group in
`fdk_canvas_save` / `fdk_canvas_restore` to keep the transform, the clip
rectangle and the compositing state of the surroundings.

```c
fdk_canvas_save(cv);
fdk_canvas_translate(cv, 100, 80);        /* the centre of the dial   */
for (int i = 0; i < 12; i++) {
    fdk_canvas_save(cv);
    fdk_canvas_rotate(cv, i * M_PI / 6);  /* positive: clockwise      */
    fdk_canvas_translate(cv, 60, 0);
    fdk_canvas_fill_rect(cv, -3, -3, 6, 6, ink);
    fdk_canvas_restore(cv);
}
fdk_canvas_restore(cv);                   /* back to plain pixels     */

fdk_matrix m = fdk_canvas_get_matrix(cv); /* inspect or store it      */
fdk_canvas_user_to_device(cv, 60, 0, &px, &py);
```

Strokes keep their width in user units and are then transformed, so a
scaled stroke grows with its shape. Gradients, shadows and clip boxes
are user geometry too; the clip rectangle (`fdk_canvas_set_clip`) stays
in device pixels. Damage is tracked in device pixels. A non-finite
matrix is rejected and a singular one (scale 0) draws nothing.
`fdk_path_transform` bakes a matrix into a path. See
[transform gallery](../examples/transform_gallery.c) and the
[transform regression](../tests/transform_regression.c).

### Retained scenes

When a window shows many things that move independently, build them once
as a scene graph and change the nodes instead of redrawing the whole
canvas per frame. Attach the scene with `fdk_window_set_scene`; every
`fdk_window_present` then redraws the places that changed, through GL
when the window has a context and through the canvas otherwise.

```c
fdk_scene *sc = fdk_scene_create();
fdk_scene_set_background(sc, FDK_RGB(0x14, 0x14, 0x1e));
fdk_node *card = fdk_node_create(sc, FDK_NODE_RECT);
fdk_node_set_rect(card, 40, 40, 200, 120, 16, FDK_RGB(0xe0, 0x53, 0x3f));
fdk_node *badge = fdk_node_create_child(card, FDK_NODE_CIRCLE);
fdk_node_set_circle(badge, 240, 40, 20, FDK_RGB(0x3f, 0xd0, 0x68));
fdk_node_set_layer(card, true);           /* the card and its badge    */
fdk_node_set_opacity(card, 0.8);          /* fade as one unit          */
fdk_window_set_scene(win, sc);

/* to move: change the node; the next present redraws its two places */
fdk_node_set_transform(card, fdk_matrix_translation(dx, dy));
fdk_window_present(win);
```

Nodes nest: a child's coordinates are its parent's, and its opacity is
multiplied by the ancestors'. A group with `fdk_node_set_blend` composites
its subtree as a unit with that mode. `fdk_scene_capabilities` says what
the window's GL can do and `fdk_scene_last_path` which path drew the last
frame; both paths give the same picture within the tolerances listed in
the [rendering guide](rendering.md#retained-scenes). The scene owns its
nodes; `fdk_scene_destroy` frees them and detaches the scene from every
window showing it. See [scene gallery](../examples/scene_gallery.c).

### GL areas

To draw one part of a widget window with OpenGL, add a GL area to the tree
and render into it: the area's pixels are composited like any widget's, on a
window that presents on the CPU or on GL.

```c
static void (*clear_color)(float, float, float, float);
static void (*clear)(unsigned);

static void render(fdk_widget *area, int w, int h, void *user)
{
    (void)w; (void)h; (void)user;
    if (!clear_color) {                  /* load the entry points once */
        fdk_gl_proc p = fdk_gl_area_proc(area, "glClearColor");
        memcpy(&clear_color, &p, sizeof p);
        p = fdk_gl_area_proc(area, "glClear");
        memcpy(&clear, &p, sizeof p);
    }
    clear_color(0.1f, 0.2f, 0.3f, 1.f);
    clear(0x4000u);                      /* GL_COLOR_BUFFER_BIT */
}

fdk_widget *area = fdk_gl_area_create(fdk_widget_create(win), 400, 280);
if (area) {
    fdk_gl_area_set_render(area, render, NULL);
    fdk_widget_set_expand(area, true);
}

/* in the frame loop */
fdk_gl_area_render(area);                /* or fdk_widget_invalidate(area) */
fdk_widget_frame(win);                   /* renders the area, then presents */
```

Render again by invalidating the area; an idle frame costs nothing. The
framebuffer starts transparent, with a depth/stencil buffer attached, and
the callback sets up its own blending, depth test and projection (FDK sets
only the viewport). GL functions come from `fdk_gl_area_proc`; the first GL
error of a render is reported by `fdk_gl_area_last_error` and cleared, so it
does not reach the window's present path. Without a GL context
(`fdk_gl_area_create` returns NULL) draw a fallback with a custom widget. See
[gl_area.c](../examples/gl_area.c) and the
[rendering guide](rendering.md#gl-areas).

### Colour spaces

Every `fdk_color` is sRGB. To use a colour known in another space — a
brand colour in Display P3, an image in Adobe RGB, an HDR frame in
Rec. 2100 PQ — convert it once:

```c
fdk_color p3 = fdk_color_in(FDK_COLOR_DISPLAY_P3, 0.9, 0.5, 0.2, 1.0);
fdk_color hdr = fdk_color_in(FDK_COLOR_REC2100_PQ, 0.58, 0.58, 0.58, 1.0);

fdk_image img;                          /* pixels in Adobe RGB */
if (fdk_image_load(&img, "photo.jpg") == 0)
    fdk_image_convert(&img, FDK_COLOR_ADOBE_RGB);   /* now in sRGB */
```

Colours outside the sRGB gamut clip channel by channel; PQ is tone
mapped with 203 cd/m² as white. `fdk_color_out` gives an sRGB colour's
components in another (non-HDR) space. See
[color_spaces.c](../examples/color_spaces.c) and the
[rendering guide](rendering.md#colour-spaces).

To keep such colours instead, make the canvas in their space: a window
created with `.color_space = FDK_COLOR_DISPLAY_P3` stores its samples
in Display P3 on a Wayland compositor that manages colour (and is an
ordinary sRGB window elsewhere — `fdk_window_color_space` says which),
and the same drawing code runs on both. Wide colours go in as
components:

```c
fdk_canvas *cv = fdk_window_canvas(win);
/* the P3 red, which fdk_color_in would clip to the sRGB red */
fdk_canvas_fill16(cv, 10, 10, 40, 40, FDK_COLOR_DISPLAY_P3, 1.0, 0.0, 0.0, 1.0);
fdk_canvas_fill_rect(cv, 60, 10, 40, 40, FDK_RGB(200, 30, 30));  /* an sRGB colour: converted */
```

`fdk_window_output_color` reports each output's colour space as the
compositor describes it. See [wide_canvas.c](../examples/wide_canvas.c)
and the [rendering guide](rendering.md#canvases-in-a-colour-space).

## 6. Text

```c
fdk_font *font = fdk_font_load("/path/app.ttf", 0, 16);
if (!font) font = fdk_font_load_default(16);
fdk_canvas_draw_text(cv, font, x, y, "héllo", -1, FDK_RGB(0,0,0));
fdk_canvas_draw_text(cv, font, x, y, sub, n_bytes, color); /* prefix */
int w = fdk_text_width(font, s, -1);
```

Unicode helpers (fdk_unicode.h): `fdk_utf8_next/upper/lower/width`,
full UAX#9 bidi (`fdk_bidi_reorder`, `fdk_bidi_reorder_ex`) and
Arabic shaping (`fdk_shape_arabic`). Long single-line labels:
`fdk_widget_set_label_ellipsize` (prefix + "...", whole code points);
`fdk_widget_set_label_wrap` for wrapping.

## 7. Images

```c
fdk_image img;
if (fdk_image_load("pic.jpg", &img) == 0) {   /* PNG/JPEG/GIF/WebP/TIFF/ICO/BMP/TGA/PPM/PGM */
    fdk_canvas_draw_image(cv, &img, x, y);
    unsigned char *png = NULL;
    size_t n = fdk_png_encode(&img, &png);
    if (n) free(png);
    fdk_image_free(&img);
}
fdk_canvas_write_ppm(cv, "dump.ppm");          /* screenshots */
```

The decoders are in-tree (own inflate; PNG all colour types/depths +
Adam7; own JPEG decoder for baseline and progressive Huffman coding with
grayscale, 4:4:4/4:2:2/4:2:0 sampling, restart markers and CMYK; own GIF
decoder; own decoders for WebP: lossless VP8L, lossy VP8 key frames,
the alpha chunk and animations, composited as libwebp does; TIFF strips
and tiles, uncompressed, PackBits, LZW, deflate or JPEG, either byte
order; ICO/CUR — AVIF is refused for now). Subsampled chroma is upsampled with the triangle filter libjpeg
uses, so the pixels match other JPEG software within IDCT rounding.
Malformed input is rejected, never trusted (see tests/gen_test_images.py
for the fixture set); a JPEG cut inside its coded data loads with the
decoded blocks kept and the rest grey.

An animated GIF is an `fdk_anim_image`: every image of the file is a frame
with its duration and disposal method, composited onto a canvas the size
of the logical screen. `fdk_image_load` on a GIF gives the first frame.

An image can be decoded on a worker thread, so the window never waits
for a large file:

```c
static void loaded(void *user, fdk_image *image, const char *error) {
    fdk_widget *w = user;
    if (image)
        fdk_widget_set_image(w, image);   /* copies it; the request frees its own */
    else
        fprintf(stderr, "%s\n", error);
}
fdk_image_request *req = fdk_image_load_async("photo.jpg", loaded, NULL, icon_widget);
/* the request handle may be dropped; keep it only to call
   fdk_image_load_cancel(req) before the picture arrived */
```

The callbacks run from the event loop on the main thread.

Pictures and fonts can be compiled into the program. `tools/fdkres`
writes a table from files (`build/fdkres out.c out.h logo.png=logo.png`),
which is linked in and read through the memory loaders:

```c
extern const fdk_resource fdk_resources[];   /* what fdkres wrote */
extern const size_t fdk_resource_count;

const fdk_resource *logo = fdk_resource_find(fdk_resources, fdk_resource_count, "logo.png");
fdk_image img;
if (logo && fdk_image_load_mem(logo->data, logo->size, &img) == 0) { /* as fdk_image_load */ }
```

Icons come from the installed freedesktop.org icon themes
(`fdk_icon_theme_lookup` finds the file, `fdk_icon_theme_load` decodes
it; `fdk_icon_lookup`/`fdk_icon_load` use the theme named by
`FDK_ICON_THEME`, or hicolor):

```c
fdk_image icon;
if (fdk_icon_load("edit-copy", 32, design.theme.text, &icon) == 0) {
    fdk_canvas_draw_image(cv, &icon, x, y);  /* a bitmap at its size, an SVG at 32 */
    fdk_image_free(&icon);
}
```

The lookup follows the theme's `index.theme` (directories by distance
from the size, then the inherited themes, then hicolor and the unthemed
directories); see docs/rendering.md. Lookups read the theme files every
time, so cache what you need often.

A symbolic icon takes the theme's colours instead of its own:

```c
/* "edit-copy" or "edit-copy-symbolic", recoloured; shapes of the class
   error, warning or success take the theme's colours of that meaning */
if (fdk_icon_load_symbolic("edit-copy", 16, design.theme.text, design.success,
                           design.warning, design.error, &icon) == 0) {
    fdk_canvas_draw_image(cv, &icon, x, y);
    fdk_image_free(&icon);
}
```

The same recolouring of an SVG string is
`fdk_canvas_draw_svg_symbolic`.

An animated SVG (a subset of SMIL: `animate`, `animateTransform`, `set`
inside a shape) is drawn at a time, or handed to the image widget as
frames:

```c
fdk_svg_animation *spin = fdk_svg_animation_load(spinner_svg);  /* NULL: refused */
if (spin) {
    /* either draw it yourself on every frame ... */
    fdk_svg_animation_draw(spin, fdk_window_canvas(win), x, y, 32, fg, seconds);
    /* ... or let the image widget play it (loops for ever here) */
    fdk_anim_image *frames = fdk_svg_animation_frames(spin, 64, fg, 30);
    fdk_widget_set_anim_image(icon_widget, frames);
    fdk_anim_image_free(frames);
    fdk_svg_animation_free(spin);
}
```

`fdk_svg_animation_duration` and `fdk_svg_animation_loops` tell the
document's length; see docs/rendering.md for the supported subset.

Shapes can be click targets by their `id`:

```c
/* on a pointer event at (x, y), for the icon drawn at (ix, iy, size) */
int shape = fdk_svg_hit_test(doc, ix, iy, size, x, y, seconds);
if (shape >= 0) {
    char *id = fdk_svg_shape_id(doc, shape);   /* the shape's id attribute */
    handle_click(id);
    free(id);
}
```

```c
fdk_anim_image *a = fdk_anim_image_load("spinner.gif");
if (a) {
    for (int i = 0; i < fdk_anim_image_frame_count(a); i++) {
        const fdk_image *frame = fdk_anim_image_render(a, i);
        /* frame->pixels: the composited picture, valid until the next render */
        int ms = fdk_anim_image_frame_delay_ms(a, i);
    }
    /* or let the image widget play it (copies the picture; the loop
     * count decides how often it repeats, 0 for ever; reduced motion
     * shows the first frame only) */
    fdk_widget_set_anim_image(img_w, a);
    fdk_anim_image_free(a);
}
```

Rendering frames in order composites one frame; rendering a frame out of
order replays the picture from the first frame.

## 8. Clipboard

```c
fdk_clipboard_set_text("copied text");
char *text = fdk_clipboard_read_text(2000);
if (text) {
    fdk_widget_set_text(entry, text);
    free(text);
}
```

Include `<stdlib.h>` for free. Keep the owner running and pumping events
while another process reads the selection. For fixed buffers
`fdk_clipboard_get_text(buf, sizeof buf, 2000)` returns bytes copied.
For multiple representations use `fdk_clipboard_set_formats`.

## 9. Drag and drop

```c
const char *types[] = {"text/plain;charset=utf-8"};
fdk_widget_set_drop_mimes(entry, types, 1, my_drop_cb, user);
fdk_widget_set_drag_source(source, types, 1, my_provider_cb, user);
```

See [the X11 widget probe](../tests/clients/dnd_widgets_probe.c) for text,
images and URI lists. The Wayland test exercises the receiving side.

On X11, the drag source can offer the X Direct Save protocol
(`XdndDirectSave0`) by naming a safe destination basename before the
drag (`fdk_drag_set_filename`) and supplying payload bytes through its
normal provider. A target opts in by choosing an existing writable
directory with `fdk_drop_set_save_dir`; the library appends the source's
validated basename, writes the canonical `file://` URI into the source
property, and requests the `XdndDirectSave0` selection. The source saves
atomically in that directory and replies `S` (saved), `F` (write failed)
or `E` (refused/invalid). Refused names (empty, over 255 bytes, `.`/`..`,
slash, backslash or control bytes) and unsafe URIs never escape the
chosen directory, and an existing destination is left untouched on
refusal or failure. Wayland has no XDS equivalent: `fdk_backend_supports
(FDK_CAP_FILE_PROMISES)` is false and both calls return -1 with
fdk_last_error() naming the backend. See
[xds_probe.c](../tests/clients/xds_probe.c) for a two-process example.

## 10. Dialogs and system integration

```c
char path[1024];
fdk_dialog_desc d = { .title = "Open", .start_dir = "." };
if (fdk_dialog_open_file(win, &d, path, sizeof path)) { /* use path */ }
fdk_dialog_message(win, "Hi", "Body", FDK_ICON_INFO);
bool ok = fdk_dialog_confirm(win, "Delete", "Really?");
fdk_notify(win, "Done", "It finished", 4000);
fdk_open_uri("https://example.com");       /* xdg-open, detached */
fdk_tray_icon *tray = fdk_tray_icon_create(icon_canvas, "tip",
                                           on_tray_click, user);
```

## 11. Async work off the main thread

```c
fdk_job *job = fdk_job_run(my_thread_fn, my_mainthread_cb, ctx);
fdk_timer timer = fdk_timer_every(500, my_tick_cb, user);
```

Check for a null job or a zero timer. The completion callback runs when
the UI loop polls. FDK releases a job with a completion callback when
that callback returns. Cancel the timer with `fdk_timer_cancel(timer)`.
An existing worker can submit a callback with `fdk_post(fn, user)`.
Join producers and drain posted work before destroying its UI context.

See the [public API reference](api-reference.md) for signatures and
the [project template](../templates/desktop/main.c) for a complete loop.

## 12. Your own object types

```c
typedef struct { fdk_object object; int level; } counter_obj;
typedef struct { void (*bump)(counter_obj *c, int by); } counter_class;

static fdk_type_id counter_t;

static void counter_class_init(void *class, void *user) {
    ((counter_class *)class)->bump = my_bump;
}
static void counter_finalize(fdk_object *obj, void *class) {
    /* release what the instance owns */
}

void register_counter(void) {
    counter_t = fdk_type_register(&(fdk_type_info){
        .abi_version = FDK_TYPE_INFO_VERSION,
        .name = "Counter",
        .parent = FDK_TYPE_OBJECT,
        .instance_size = sizeof(counter_obj),
        .class_size = sizeof(counter_class),
        .class_init = counter_class_init,
        .finalize = counter_finalize,
    });
}

fdk_object *o = fdk_object_new(counter_t);   /* one reference */
```

Register once (re-registering a name returns the same id), create
many. `fdk_object_cast(o, counter_t)` is the checked cast — NULL for
strangers. Virtual calls go through `fdk_object_class_data(o,
counter_t)` cast to your class struct; a subclass overrides by
filling the same slot in its own class area. Parent 0 in the
descriptor registers an **interface** instead: list it under
`implements` and read it back with `fdk_object_interface(o, iface)` —
the most-derived implementation wins.

The lifetime rules: take references with `fdk_object_ref`, hand
ownership over with `fdk_object_set_parent(child, parent)` and drop
your reference; unref what you keep. Weak handles
(`fdk_weak_new`/`fdk_weak_get`) work from worker threads and read
NULL once the object dies. Destroy notifications and per-object data
(`fdk_object_set_data`) run their callbacks during teardown. Signals
connect by name with GTK's detail syntax (`"changed::level"`), block
and unblock by id, and survive reentrancy: a handler may disconnect
itself, connect others (they fire next emission), emit again, or
unref the sender — the object outlives the emission. Group
connections across objects in an `fdk_signal_scope` and destroy the
scope to disconnect them all.

The whole layer works without `fdk_init()` and without a backend —
it is foundation, not display. Run `make build/clients/object_demo` then `build/clients/object_demo` for
the annotated tour and `tests/object_regression.c` for the contract
in asserts.

## 13. Properties and bindings

```c
/* once, before the first instance of the type */
fdk_type_install_property(level_t, &(fdk_property_info){
    .abi_version = FDK_PROPERTY_VERSION,
    .name = "level",
    .type = FDK_VALUE_INT,
    .flags = FDK_PROP_READ | FDK_PROP_WRITE,
    .def = { .type = FDK_VALUE_INT, .v = { .i = 10 } },
    .validate = clamp_to_100,          /* optional */
});

fdk_value v = { 0 };
fdk_value_set_int(&v, 55);
fdk_object_set_property(obj, "level", &v);
fdk_object_get_property(obj, "level", &out);  /* deep copy */
fdk_value_clear(&out);
```

An equal write is a no-op. Every change emits `"notify::name"` —
connect `"notify"` to hear all properties, `"notify::level"` for
one. Group a burst of writes with `fdk_object_freeze_notify` /
`fdk_object_thaw_notify`: one notify per changed property, in
first-change order. Values convert honestly
(`fdk_value_as_int` and friends) and serialize round-trip-safe
(`fdk_value_as_string` / `fdk_value_parse`); a value holding a
string or an object owns it — `fdk_value_copy` / `fdk_value_clear`
only, never assignment.

Keep two properties in sync with `fdk_binding_new(source, prop,
target, prop, bidirectional, transform, user)`: the initial sync
happens at creation, updates flow through the notify signals, and
either endpoint dying unbinds the binding automatically — unref it
exactly once when done. A transform function converts the value
(and may decline an update); without one the property types must
match.

### Input methods and tablet input

Rebuild clients against the updated header. The event union grew to hold
the XIM feedback array. Read `event.as.ime.feedback[i]` by character
index on a preedit event. The flags follow the
[XIM protocol](https://www.x.org/releases/current/doc/libX11/XIM/xim.html).
Surrounding text uses UTF-8 byte offsets. FDK retains up to 255 bytes
around the caret. An oversized selection collapses to the caret in the
context sent to the IM. PASSWORD and PIN send an empty context and zero
offsets. The entry and text editor update the candidate position when
they paint the caret. Custom editors call `fdk_ime_set_cursor_rect` in
canvas pixels. Wayland converts these to surface coordinates.

For an in-app keyboard, keep focus on the editor. Call
`fdk_ime_virtual_key(editor, FDK_KEY_NONE, "é")` for text or
`fdk_ime_virtual_key(editor, FDK_KEY_BACKSPACE, NULL)` for editing.
To reconvert a selection, call `fdk_ime_reconvert(editor)`. The original
selection remains until the next commit replaces it. Text commits and
reconversion previews accept up to 63 UTF-8 bytes per event.
`fdk_ime_handwrite` takes strokes with a start flag on the first point
of each stroke. Supply a synchronous recognizer that returns borrowed
UTF-8 or NULL. The toolkit handles delivery to the focused editor.
Applications supply the keyboard layout, candidate choices and recognition
engine. See [the editor input tests](../tests/input_regression.c).

On Linux, `fdk_input_devices(NULL, 0)` returns a snapshot count.
Pass a buffer and capacity to obtain node names and hardware identifiers.
The result can exceed capacity after hotplug. These identifiers describe
Linux input nodes. Wayland seats do not identify their underlying nodes.

Wayland reports pen and eraser frames through `FDK_EVENT_TABLET`.
Use `FDK_EVENT_TABLET_PAD` for buttons, group mode changes, ring angles
in degrees and strip positions from zero to one. The stopped flag marks
the end of ring or strip interaction. The contact regression drives these
listeners with synthetic input.

`fdk_window_on_output(win, index)` queries Wayland surface membership
using the current monitor list. A window that spans an output boundary
can belong to both outputs while its preferred scale stays unchanged.

## Desktop windows and input on Linux

Set `popup_parent` and the four `anchor_*` fields in a window descriptor
to open a separate popup at a parent-relative rectangle in logical pixels.
On Wayland the compositor can flip or slide the popup. On X11 FDK fits it
to the output containing the anchor. Destroying the parent destroys its
popups. For a dialog, call `fdk_window_set_modal(dialog, parent)` to
block input to the parent. Passing NULL releases the input restriction.

Read `fdk_window_state(win)` for the latest flags. A
`FDK_EVENT_WINDOW_STATE` carries the new flags and a changed-bit mask.
Wayland does not confirm minimization. A `FDK_EVENT_MONITORS_CHANGED`
applies to the whole display. Refresh output indices and geometry before
using them again. On X11 FDK uses RandR 1.5 and the monitor containing the
window centre. Set `FDK_SCALE` to override automatic scale changes.

Pass a logical rectangle to `fdk_window_set_blur` and present the next
frame to apply the effect. Pass zero width and height to clear it.
Handle an unsupported compositor by drawing an opaque background.
`fdk_window_set_cursor_frames` copies contiguous ARGB images with a
common hotspot. A single frame is static. A named cursor stops animation.
X11 converts the images to cursor masks.

Call `fdk_window_session_save(app, win)` before destroying the window
or in response to `FDK_EVENT_SESSION_SAVE` on X11. This replaces the
application's session string. Use `fdk_window_session_restore(app, &desc)`
at startup to create one window from that checkpoint. The descriptor
supplies defaults when no checkpoint exists. The app owns relaunch and
document recovery. Wayland placement belongs to the compositor.

Request a clipboard MIME type with
`fdk_clipboard_get_async(mime, timeout_ms, done, user)`. Keep dispatching
events. Only one request may be pending. A negative timeout selects five
seconds. The callback receives borrowed binary data and its byte count.
Copy it before returning. NULL signals failure, timeout or cancellation.
Call `fdk_clipboard_cancel()` to cancel. Shutdown discards pending reads.

Use `XMODIFIERS=@im=ibus` or `XMODIFIERS=@im=fcitx` with the corresponding
XIM server running. `build/clients/xim_bridge` opens an input context,
sets focus, moves the candidate spot and closes the context. The mock
server tests preedit and commit separately.

The X11 input path requires XI2 2.2 for touch and pressure valuators.
On Wayland a finger scroll ending with axis stop can start kinetic
scrolling in lists, text views and scroll containers. Widgets consuming
both scroll and wheel events should skip wheel events marked `smooth`
when they already handled the fractional distance.

For the optional live input-method checks, install IBus, Fcitx5, Xvfb,
xprop and dbus-run-session, build the clients and run
`sh tests/xim_bridges.sh`. Set `IBUS_X11` if ibus-x11 lives outside
`/usr/libexec`. The tests use isolated displays and configuration directories.
With RandR enabled, `make check-desktop` also uses xrandr to create two
virtual monitors, move a window between densities and send a screen
change after deleting the high-density monitor.
