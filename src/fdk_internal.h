/*
 * FDK — internal shared declarations. Not installed, not public API.
 */
#ifndef FDK_INTERNAL_H
#define FDK_INTERNAL_H

#include "fdk/fdk.h"

#include <stdarg.h>
#include <stddef.h>

/* ------------------------------------------------------------------ canvas */

/* one saved drawing state (fdk_canvas_save): transform, device clip
 * rectangle and the compositing state */
typedef struct {
    fdk_matrix ctm;
    int clip_x, clip_y, clip_w, clip_h;
    int blend;          /* fdk_blend_mode */
    double opacity;
    int layers;         /* open compositing layers at the save */
} fdk_saved_state;

struct fdk_layer;

struct fdk_canvas {
    int w, h;
    size_t stride;        /* bytes; always w * 4 */
    fdk_color *pixels;    /* ARGB8888, owned */
    int clip_x, clip_y, clip_w, clip_h; /* device pixels */
    fdk_matrix ctm;       /* user -> device, identity by default */
    fdk_saved_state *saved; /* fdk_canvas_save stack */
    int saved_n, saved_cap;
    int blend;            /* fdk_blend_mode, SOURCE_OVER by default */
    double opacity;       /* 0..1, applied to every source pixel */
    struct fdk_layer *layers; /* open compositing layers (composite.c) */
    int layer_n, layer_cap;
    /* the buffers of the last popped layer (its pixels, and the 16-bit
     * canvas's samples and view), kept for the next layer: a push that
     * mapped fresh pages would pay for them in faults every time. The
     * next layer takes a kept buffer when it is large enough. */
    void *layer_cache[3];
    size_t layer_cache_bytes[3];
    /* damage: what changed since the last present (Phase 5). The
     * primitives mark their rectangles; present() takes the list and
     * sends only those. At most 64 rectangles — more collapse into
     * their bounding box. */
    int dmg_n;
    bool dmg_all;         /* everything is damaged (alloc, clear...) */
    fdk_rect dmg[64];
    struct fdk_effects *effects;
    struct fdk_record *rec; /* borrowed: records every primitive (record.c) */
    int rec_guard;         /* a shape helper is drawing: its parts are not recorded */
    /* 16-bit storage (canvas16.c). `deep` is the 16-bit buffer of the
     * canvas or of the current layer (R, G, B, A samples of 16 bits,
     * straight), NULL on an 8-bit canvas. The rasterizers then draw
     * every primitive's source into `pixels` (the scratch) and the
     * damage mark promotes it into `deep` with the canvas's operator;
     * `view` is the 8-bit copy fdk_canvas_pixels returns, out of date
     * over `vdmg` since it was last read; `deep16` keeps the kind
     * through a resize. */
    uint16_t *deep;
    fdk_color *view;
    bool deep16;
    int vdmg_n;
    bool vdmg_all;
    fdk_rect vdmg[64];
    /* the space the samples are in (FDK_COLOR_SRGB unless the canvas
     * was made in another: colorspace.c converts every sRGB source into
     * it); `view_native` says which 8-bit copy `view` holds: the samples
     * rounded to 8 bits in their own space (what a colour-managed
     * compositor is shown) or the same converted to sRGB (fdk_canvas_pixels) */
    int cspace;
    bool view_native;
};

/* ---- 16-bit canvases (canvas16.c) ---- */
int fdk__deep_alloc(fdk_canvas *cv, int w, int h);
void fdk__deep_free(fdk_canvas *cv);
int fdk__deep_layer_buffers(int w, int h, uint16_t **deep, fdk_color **view);
void fdk__deep_promote(fdk_canvas *cv, int x, int y, int w, int h);
void fdk__deep_clear(fdk_canvas *cv, fdk_color color);
void fdk__deep_view_dirty(fdk_canvas *cv, int x, int y, int w, int h);
void fdk__deep_lcd(fdk_canvas *cv, int x, int y, uint32_t r, uint32_t g,
                   uint32_t b, unsigned ar, unsigned ag, unsigned ab);
void fdk__deep_gradient_edge(fdk_canvas *cv, int x, int y, fdk_color color,
                             double amount);
fdk_color *fdk__canvas_view(fdk_canvas *cv);
/* the view in the samples' own space (a wide canvas on a compositor that
 * knows the space); the same buffer as fdk__canvas_view */
fdk_color *fdk__canvas_view_native(fdk_canvas *cv);
/* a fill given as components of a space, on any canvas (render.c) */
bool fdk__canvas_fill16(fdk_canvas *cv, int x, int y, int w, int h,
                        fdk_color_space from, double r, double g, double b, double a);
/* ---- wide canvases (colorspace.c): 16-bit samples in a space and the
 * sRGB colours every source carries ---- */
void fdk__color_srgb8_to_space(fdk_color_space space, fdk_color c, uint16_t out[4]);
void fdk__color_srgb16_to_space(fdk_color_space space, const uint16_t in[4], uint16_t out[4]);
void fdk__color_space_to_srgb8(fdk_color_space space, const uint16_t in[4], fdk_color *out);
void fdk__color_space_to_space(fdk_color_space from, const uint16_t in[4],
                               fdk_color_space to, uint16_t out[4]);
void fdk__color_components_to_space(fdk_color_space from, double r, double g, double b,
                                    double a, fdk_color_space to, uint16_t out[4]);
double fdk__color_decode16(fdk_color_space space, double v);
double fdk__color_encode16(fdk_color_space space, double l);
/* the compositing formulas on 16-bit samples (composite.c) */
void fdk__deep_composite8(fdk_blend_mode mode, double opacity, uint16_t dst[4],
                          fdk_color src);
void fdk__deep_composite16(fdk_blend_mode mode, double opacity, uint16_t dst[4],
                           uint32_t r, uint32_t g, uint32_t b, uint32_t a);
unsigned fdk__unit16(double v);

/* ---- recording (record.c) ----
 * One recorded command: the public primitive's arguments. Owned
 * payloads (a copied path, its dash array, a copied image, copied
 * text) are released by the record. */
typedef enum {
    FDK_REC_CLEAR, FDK_REC_FILL_RECT, FDK_REC_DRAW_RECT, FDK_REC_DRAW_LINE,
    FDK_REC_DRAW_CIRCLE, FDK_REC_FILL_CIRCLE, FDK_REC_STROKE_LINE, FDK_REC_SET_CLIP,
    FDK_REC_FILL_PATH, FDK_REC_STROKE_PATH, FDK_REC_DRAW_IMAGE, FDK_REC_SET_MATRIX,
    FDK_REC_TRANSLATE, FDK_REC_SCALE, FDK_REC_ROTATE, FDK_REC_TRANSFORM,
    FDK_REC_RESET_MATRIX, FDK_REC_SAVE, FDK_REC_RESTORE, FDK_REC_SET_BLEND,
    FDK_REC_SET_OPACITY, FDK_REC_PUSH_LAYER, FDK_REC_POP_LAYER, FDK_REC_POP_LAYER_EX,
    FDK_REC_PUSH_MASK, FDK_REC_POP_MASK, FDK_REC_PUSH_CLIP, FDK_REC_POP_CLIP,
    FDK_REC_GRADIENT, FDK_REC_SHADOW, FDK_REC_DRAW_TEXT
} fdk_rec_cmd;

typedef struct {
    fdk_rec_cmd cmd;
    union {
        struct { int x, y, w, h; fdk_color color; } rect;
        struct { double x0, y0, x1, y1, width; fdk_color color; } line;
        struct { double x, y, w, h; } box4;
        struct { double x, y; } pt;
        struct {
            fdk_path *path;    /* owned copy */
            fdk_fill_rule rule;
            fdk_stroke_style style;
            double *dash;      /* owned copy of style.dash */
            fdk_color color;
        } path;
        struct { fdk_image img; int x, y, w, h; } image;
        struct { fdk_round_box box; fdk_color color; fdk_gradient grad;
                 struct { int dx, dy, blur; bool inner; } shadow; } box;
        struct { const fdk_font *font; char *text; int len, x, y; fdk_color color; } text;
        fdk_composite comp;
        fdk_matrix matrix;
        fdk_color color;
        double d;
        int i;
    } u;
} fdk_rec_item;

struct fdk_record {
    fdk_rec_item *items;
    int n, cap;
};

bool fdk__record(fdk_canvas *cv, fdk_rec_cmd cmd, const fdk_rec_item *item);
bool fdk__record_path(fdk_canvas *cv, fdk_rec_cmd cmd, const fdk_path *path,
                      fdk_fill_rule rule, const fdk_stroke_style *style, fdk_color color);
bool fdk__record_image(fdk_canvas *cv, const fdk_image *img, int x, int y, int w, int h);
bool fdk__record_text(fdk_canvas *cv, const fdk_font *font, int x, int y,
                      const char *utf8, int len, fdk_color color);
/* the primitives record their arguments when the canvas has a record */
#define FDK_REC(cv, cmd, member, ...)                                           \
    do {                                                                        \
        if ((cv) && (cv)->rec && !(cv)->rec_guard) {                           \
            fdk_rec_item it__;                                                  \
            memset(&it__, 0, sizeof it__);                                      \
            it__.u.member = (__typeof__(it__.u.member)){ __VA_ARGS__ };         \
            (void)fdk__record((cv), (cmd), &it__);                              \
        }                                                                       \
    } while (0)

/* checked product allocations (foundation.c): a wrapped byte count
 * silently under-allocates — see the Phase 7c audit */
void *fdk__mem_alloc(size_t n, size_t elem);
void *fdk__mem_grow(void *p, size_t n, size_t elem);

int fdk__canvas_alloc(fdk_canvas *cv, int w, int h);
void fdk__canvas_free(fdk_canvas *cv);
void fdk__effects_free(fdk_canvas *cv);
void fdk__clip_limit(fdk_canvas *cv);
int fdk__clip_depth(const fdk_canvas *cv);

/* ---- transforms (transform.c) ---- */
void fdk__canvas_state_free(fdk_canvas *cv);
bool fdk__matrix_finite(const fdk_matrix *m);
void fdk__matrix_map(const fdk_matrix *m, double *x, double *y);
bool fdk__ctm_identity(const fdk_canvas *cv);
/* true when the transform only moves drawing by whole pixels */
bool fdk__ctm_int_translation(const fdk_canvas *cv, int *tx, int *ty);
/* Under an integer translation (a layer's, or fdk_canvas_translate by
 * whole pixels) an axis-aligned primitive drawn at the shifted place
 * covers the same device pixels with the same coverage and composite
 * as the general transformed path, so the primitives shift their
 * coordinates and take their direct path. These helpers apply the
 * shift; they return false when the transform is anything else (the
 * caller draws through the transformed path) or when the shifted
 * value would leave the int range. */
static inline bool fdk__shift_doubles(fdk_canvas *cv, double *x, double *y)
{
    int tx, ty;
    if (!fdk__ctm_int_translation(cv, &tx, &ty))
        return false;
    double nx = *x + tx, ny = *y + ty;
    if (nx < -1e9 || nx > 1e9 || ny < -1e9 || ny > 1e9)
        return false;
    *x = nx;
    *y = ny;
    return true;
}
static inline bool fdk__shift_ints(fdk_canvas *cv, int *x, int *y)
{
    int tx, ty;
    if (!fdk__ctm_int_translation(cv, &tx, &ty))
        return false;
    int64_t nx = (int64_t)*x + tx, ny = (int64_t)*y + ty;
    if (nx < -(1 << 30) || nx > (1 << 30) || ny < -(1 << 30) || ny > (1 << 30))
        return false;
    *x = (int)nx;
    *y = (int)ny;
    return true;
}
/* the shape helpers under a non-identity transform: each builds user
 * geometry and draws it through the path engine */
void fdk__xform_fill_rect(fdk_canvas *cv, double x, double y, double w, double h,
                          fdk_color color);
void fdk__xform_stroke_rect(fdk_canvas *cv, double x, double y, double w, double h,
                            double width, fdk_color color);
void fdk__xform_line(fdk_canvas *cv, double x0, double y0, double x1, double y1,
                     double width, fdk_color color);
void fdk__xform_pixel_line(fdk_canvas *cv, double x0, double y0, double x1,
                           double y1, fdk_color color);
void fdk__xform_disc(fdk_canvas *cv, double cx, double cy, double r,
                     fdk_color color);
void fdk__xform_ring(fdk_canvas *cv, double cx, double cy, double r,
                     double stroke, fdk_color color);
void fdk__xform_paint_box(fdk_canvas *cv, fdk_round_box b, double stroke,
                          fdk_color color);
void fdk__xform_gradient(fdk_canvas *cv, fdk_round_box b, fdk_gradient g);
bool fdk__xform_shadow(fdk_canvas *cv, fdk_round_box b, int dx, int dy,
                       int blur, bool inner, fdk_color color);
/* a user-space rounded box as a closed path (radii clamped); false on
 * allocation failure */
bool fdk__path_round_box(fdk_path *p, fdk_round_box b);
/* command i (0 <= i < the command count): its kind (0 move, 1 line,
 * 2 quadratic, 3 cubic, 4 close) and up to six of its points */
void fdk__path_command(const fdk_path *p, int i, int *kind, double *pt);
bool fdk__pixels_orient(const void *pixels, int w, int h, int orientation, size_t pixel_size,
                        void **out_pixels, int *out_w, int *out_h);
size_t fdk_png_encode16(const fdk_image16 *img, unsigned char **out);
bool fdk__path_copy(fdk_path *dst, const fdk_path *src);
/* the device rectangle a transformed box touches, clipped to the
 * canvas clip (w == 0 when nothing is visible) */
fdk_rect fdk__xform_box_area(fdk_canvas *cv, fdk_round_box b);
/* the coverage of a transformed box for a rounded clip group: returns
 * a malloc'd w*h coverage buffer for `area` (device pixels) */
uint8_t *fdk__xform_clip_mask(fdk_canvas *cv, fdk_round_box b, fdk_rect area);
/* image drawing under a general linear transform (inverse mapping) */
void fdk__xform_image(fdk_canvas *cv, const fdk_image *img, double x, double y,
                      double w, double h);

/* the coverage of a path under the canvas transform, 0..255 per pixel
 * of the device rectangle `area` (x, y, w, h), clipped to the canvas
 * clip (path.c). False on a bad argument or allocation failure. */
bool fdk__path_alpha(fdk_canvas *cv, const fdk_path *p, fdk_fill_rule rule,
                     const int area[4], uint8_t *alpha);
/* the flattened subpaths (path.c) for the path operations of pathops.c:
 * fn receives the points of one subpath as x, y pairs (n of them) and
 * whether the source subpath was closed; false from fn stops the walk.
 * False on allocation failure. */
typedef bool (*fdk__polyline_fn)(void *user, int n, const double *xy, bool closed);
/* append every command of src to dst (no coordinate limit, unlike the
 * builders; the current point follows the source) */
bool fdk__path_append(fdk_path *dst, const fdk_path *src);
bool fdk__path_flatten(const fdk_path *p, fdk__polyline_fn fn, void *user);

/* effects.c kernels shared with transform.c */
bool fdk__soften(uint8_t *alpha, int w, int h, int blur);
/* the gradient colour at t as a straight source pixel (alpha = amount) */
fdk_color fdk__gradient_source(fdk_canvas *cv, fdk_color from, fdk_color to,
                               double t, double amount);
/* the gradient pixel composited onto dst with the canvas blend state */
fdk_color fdk__gradient_over_at(fdk_canvas *cv, fdk_color *dst, int x, int y,
                                fdk_color from, fdk_color to, double t,
                                double amount);
fdk_color fdk__gradient_over(fdk_canvas *cv, fdk_color dst, fdk_color from,
                             fdk_color to, double t, double amount);

/* ---- compositing (composite.c) ---- */
bool fdk__compositing(const fdk_canvas *cv);
/* the blend operators under which a fully transparent source pixel (or
 * one that opacity or a mask leaves with nothing) keeps the backdrop;
 * under the others (clear, source and the in/out forms) nothing drawn
 * still writes, so primitives must not skip those pixels */
bool fdk__transparent_source_keeps_backdrop(fdk_blend_mode mode);
bool fdk_blend_mode_is_valid(fdk_blend_mode m);
bool fdk__skips_transparent(const fdk_canvas *cv);
fdk_color fdk__composite_pixel(const fdk_canvas *cv, fdk_color dst,
                               fdk_color src);
fdk_color fdk__composite(fdk_blend_mode mode, double opacity, fdk_color dst,
                         fdk_color src);
void fdk__layers_abandon(fdk_canvas *cv);
void fdk__layers_free(fdk_canvas *cv);

/* Mark a rectangle damaged (clipped to the canvas; w or h <= 0 marks
 * everything). Overlapping rectangles merge. render.c. */
void fdk__canvas_damage(fdk_canvas *cv, int x, int y, int w, int h);
/* the process-wide GPU preference (fdk_set_gpu / FDK_GPU env): when
 * true, new windows try the OpenGL present path and fall back to the
 * CPU one silently if no context can be created */
bool fdk__gpu_requested(void);
#ifdef FDK_HAVE_XCB
bool fdk__xcb_direct_rendering(void);
void fdk__xcb_frame_swapped(fdk_window *win);
#endif

/* Take the queued damage for present: out gets the rectangles (a single
 * full-canvas rectangle when everything is damaged), the canvas resets to
 * clean. Returns the count (0 = nothing changed). */
int fdk__canvas_take_damage(fdk_canvas *cv, fdk_rect *out, int cap);

/* the worker-thread count behind fdk_set_render_threads (window.c) */
int fdk__render_threads(void);

/* "rgb", "bgr", "none"/"unknown" (any case; the vertical orders are
 * grayscale here): FDK_SUBPIXEL_RGB / _BGR / _NONE, -1 unrecognized */
int fdk__parse_rgba(const char *s);

/* the Bidi_Class of a code point (UAX #9; ucd tables) */
int fdk__bidi_class(uint32_t cp);
/* a combining mark (General_Category Mn, Mc, Me; ucd ranges): zero
 * advance by nature, it belongs to the character before it */
bool fdk__is_combining(uint32_t cp);
/* the mark category of a code point: 1 Mn, 2 Mc, 3 Me, 0 none; a
 * default-ignorable code point; the combining class the shaper orders
 * marks by; the side of its base a mark goes to in a font without mark
 * positioning (ucd.c) */
int fdk__mark_category(uint32_t cp);
bool fdk__is_ignorable(uint32_t cp);
/* a letter, mark, format character or unassigned code point (no
 * control, punctuation, symbol, number or separator) */
bool fdk__is_word_char(uint32_t cp);
/* a character of the word a Syriac stretch covers: a letter, a mark, a
 * number, a symbol, an unassigned or private-use code point (no
 * separator, control, punctuation, cased letter or format character) */
bool fdk__is_stretch_word(uint32_t cp);
/* the one-step canonical decomposition of a code point (ucd.c): false
 * when it has none; `b` is 0 for a single-character mapping */
bool fdk__decompose_pair(uint32_t cp, uint32_t *a, uint32_t *b);
int fdk__mark_order(uint32_t cp);
int fdk__mark_side(uint32_t cp, int order);
/* the simple lowercase mapping of a code point (ucd.c) */
uint32_t fdk_utf8_lower(uint32_t cp);
/* the system fallback fonts (font.c), released by fdk_shutdown */
void fdk__font_fallback_shutdown(void);

/* Text segmentation (textseg.c): one record per character of a string.
 * lb is the line break class after LB 1 and LB 9/10 (merged marks the
 * characters joined to their base), raw the class from the table;
 * script indexes fdk_script_codes (textseg_tables.inc). */
typedef struct {
    uint32_t cp;
    int off;
    uint8_t len, flags, script_pad, raw, lb, gcb, wb, merged;
    uint16_t script;
} fdk_seg_char;
#define FDK_SEG_EXTPICT 1
#define FDK_SEG_WIDE 2
#define FDK_SEG_PI 4
#define FDK_SEG_PF 8
#define FDK_SEG_MARK 16
#define FDK_SEG_UNASSIGNED 32
int fdk__seg_analyze(const char *utf8, int len, int flags, fdk_seg_char *out, int cap);
void fdk__seg_scripts(const fdk_seg_char *ch, int n, uint16_t *out);
/* brk[byte] = 1 where a line may break before the byte (per byte of the
 * string; len entries) */
bool fdk__line_breaks(const char *utf8, int len, int flags, uint8_t *brk);
/* the ISO 15924 code of a script index, packed big-endian */
#define FDK_SCRIPT_CODE(s) \
    ((uint32_t)(s)[0] << 24 | (uint32_t)(s)[1] << 16 | (uint32_t)(s)[2] << 8 | (uint32_t)(s)[3])
bool fdk__lb_break_before(const fdk_seg_char *ch, int n, int i);
/* a record's class is a letter (AL or HL) or a digit (NU) */
bool fdk__seg_letter(uint8_t lb);
bool fdk__seg_digit(uint8_t lb);
bool fdk__gcb_break_before(const fdk_seg_char *ch, int n, int i);
bool fdk__wb_break_before(const fdk_seg_char *ch, int n, int i);

/* The resolved embedding levels (UAX #9) of n code points; base 0 or 1,
 * -1 for the paragraph's own level (ucd.c). */
bool fdk__bidi_levels(const uint32_t *cps, int n, int base, uint8_t *levels);
int fdk__bidi_base(const uint32_t *cps, int n);
/* the ISO 15924 code of a script index (textseg.c) */
const char *fdk__script_code(int script);

/* Shape a logical-order run with the font's fallbacks (font.c): the
 * glyphs in order and, for each, the font that supplies it (borrowed).
 * Returns the glyph count, or -1 when out is too small. */
int fdk__shape_run(const fdk_font *font, const char *utf8, int len, fdk_shaped_glyph *out,
                   const fdk_font **font_of, size_t max);
/* the vertical writing form of one character (font.c); false when the
 * font has none, leaving the glyph and its advance unchanged */
bool fdk__font_vertical_form(const fdk_font *font, const char *utf8, int len, uint32_t *gid,
                             int *advance);

/* non-premultiplied "source over" blend (render.c; shared by font.c) */
fdk_color fdk__blend_pixel(fdk_color dst, fdk_color src);

/*
 * Blend an 8-bit coverage glyph (font.c's rasterizer output) in one
 * color at (gx, gy): `a8` is w*h bytes, clipped to the canvas and its
 * clip rect. `lut` remaps every coverage value first (the gamma/contrast
 * table of the text color; a 256-entry identity table keeps raw
 * coverage). render.c; this is the kernel the SIMD blitters specialize.
 */
void fdk__canvas_draw_glyph(fdk_canvas *cv, int gx, int gy, const uint8_t *a8,
                            int w, int h, fdk_color color,
                            const uint8_t *lut);
/* the same for an LCD glyph: rgb holds three coverages per pixel (r, g, b
 * of a pixel in turn) and every channel blends with its own */
void fdk__canvas_draw_glyph_lcd(fdk_canvas *cv, int gx, int gy,
                               const uint8_t *rgb, int w, int h,
                               fdk_color color, const uint8_t *lut);

/* ------------------------------------------------------------------ window */

struct fdk_window {
    fdk_window *prev, *next; /* global list, fdk__window_list */
    fdk_canvas canvas;
    const char *backend_name; /* the active backend's name (never
                               * NULL while the backend runs) */
    char *title;             /* owned copy, never NULL */
    bool should_close;
    unsigned state_flags;
    fdk_window *modal_parent, *popup_parent;
    struct cursor_frames *cursor_frames;
    bool resizable;
    int min_w, min_h;
    bool csd;                /* FDK draws the window chrome (deco.c) */
    bool maximized;          /* platform-confirmed maximized state */
    double pixel_scale;
    double ime_scale;
    int ime_x, ime_y, ime_w, ime_h;
    int buffer_scale;       /* Wayland wl_output scale (1 = none): the
                             * widget tree's metric scale starts at it */
    /* deco.c interaction state (chrome hover, press, drag, double click) */
    int deco_hover;          /* fdk__deco_zone under the pointer, 0 = none */
    int deco_pressed_btn;    /* pressed button zone while held, 0 = none */
    bool deco_press;         /* left button held inside the chrome */
    bool deco_dragging;      /* an interactive move/resize is running */
    uint64_t deco_last_click;/* fdk_time_ms of the last title press */
    int deco_last_x, deco_last_y;
    int deco_press_x, deco_press_y;
    int deco_press_zone;
    int deco_press_root_x, deco_press_root_y; /* X11/Win32: the press's
                             * root position — a manual drag's reference */
    int deco_drag_seen_w, deco_drag_seen_h; /* canvas size already
                             * presented during the running drag (0
                             * when no drag resized it yet) */
    uint32_t deco_sig;       /* the chrome look signature last painted */
    unsigned long last_present_pixels; /* what the last present sent */
    void *backend;           /* backend-private state */
    void *gl_ctx;            /* gl_backend.c state when the GPU path is
                              * active (Phase 6); NULL = CPU present */
    void *gl_area_ctx;       /* gl_backend.c state of the context GL
                              * areas made on a CPU-presented window */
    bool gpu;                /* the GL context actually came up */
    fdk_scene *scene;        /* the scene graph presented each frame
                              * (fdk_window_set_scene), or NULL */
    fdk_window *scene_next;  /* the scene's list of its windows */
    int scene_path;          /* FDK_SCENE_CPU or FDK_SCENE_GPU: how this
                              * window drew its last frame of its scene
                              * (-1 before it drew any): the canvas holds
                              * the picture after CPU frames, the GL
                              * frame buffer after GPU frames, so a
                              * change of path redraws everything */
    void *scene_gl;          /* scene_gl.c: the GPU resources of the scene */
    bool gl_lost;            /* the GL context was lost and is not made anew yet */
    bool gl_had_present, gl_had_area; /* what the window had before the loss */
    unsigned gl_generation;  /* counts the recoveries: GL objects of this
                              * window made before one are gone (GL areas
                              * compare their framebuffer's with it) */
    void *widgets;           /* widget.c: per-window tree state */
    void *frameclock;        /* frameclock.c: the window's frame clock */
};

/* frameclock.c: the platform reports a presented frame (monotonic
 * microseconds, 0 when it cannot tell when) and occlusion; the clock
 * is created on the first frame callback and freed with the window. */
void fdk__frameclock_presented(fdk_window *win, int64_t monotonic_us);
void fdk__frameclock_occluded(fdk_window *win, bool occluded);
void fdk__frameclock_destroy(fdk_window *win);

extern fdk_window *fdk__window_list;

/*
 * Called by backends when the window changed size. Reallocates the canvas
 * and queues FDK_EVENT_WINDOW_RESIZE. Returns 0 on success.
 */
int fdk__window_resized(fdk_window *win, int new_w, int new_h);

/* widget.c: force the root widget to relayout to the window's current
 * content rectangle (called when the chrome toggles) */
void fdk__widgets_relayout(fdk_window *win);
void fdk__widgets_destroy(fdk_window *win);
void fdk__widgets_resize(fdk_window *win);

/*
 * The window chrome (src/deco.c): FDK's own title bar and resize edges
 * drawn into the top strip of the canvas when win->csd is set. The
 * chrome is painted over the app's canvas on every present, so both
 * backends share one composition path; the widget root fills the
 * content rectangle below it.
 */

/* logical-px chrome metrics shared by both backends */
#define FDK_DECO_TITLE_PX 34 /* title bar height */
#define FDK_DECO_EDGE_PX 5   /* left/right/bottom edge strip (resizable)  */
#define FDK_DECO_EDGE_FIXED_PX 2 /* edge strip of a non-resizable window */
#define FDK_DECO_BTN_W_PX 42 /* width of each title-bar button            */

/* chrome geometry in device px: title bar height and edge thickness,
 * both 0 when the window has no CSD */
void fdk__deco_metrics(const fdk_window *win, int *title_h, int *edge_w);
/* the content rectangle in canvas coordinates (0,0,w,h without CSD) */
void fdk__deco_content_rect(const fdk_window *win, int *x, int *y, int *w,
                            int *h);
/* the chrome zone at a canvas position (fdk__deco_zone codes) */
int fdk__deco_zone_at(const fdk_window *win, int x, int y);

/* hit zones of the chrome */
enum {
    FDK__DECO_NONE = 0,
    FDK__DECO_TITLE,     /* the bar itself: drag moves the window       */
    FDK__DECO_BTN_CLOSE, /* right-most button                            */
    FDK__DECO_BTN_MAX,
    FDK__DECO_BTN_MIN,
    FDK__DECO_EDGE_NW, FDK__DECO_EDGE_N, FDK__DECO_EDGE_NE,
    FDK__DECO_EDGE_E, FDK__DECO_EDGE_SE, FDK__DECO_EDGE_S,
    FDK__DECO_EDGE_SW, FDK__DECO_EDGE_W,
};

/* what a pointer interaction asks the backend to do; MOVE/RESIZE_* are
 * the start of an interactive drag (the backend answers with its own
 * protocol move/resize and calls fdk__deco_drag_done() when it ends) */
typedef enum {
    FDK__DECO_ACT_NONE = 0,
    FDK__DECO_ACT_MOVE,
    FDK__DECO_ACT_RESIZE_NW,
    FDK__DECO_ACT_RESIZE_N,
    FDK__DECO_ACT_RESIZE_NE,
    FDK__DECO_ACT_RESIZE_E,
    FDK__DECO_ACT_RESIZE_SE,
    FDK__DECO_ACT_RESIZE_S,
    FDK__DECO_ACT_RESIZE_SW,
    FDK__DECO_ACT_RESIZE_W,
} fdk__deco_action;

/*
 * Feed one pointer event into the chrome. (x, y) are canvas
 * coordinates, `button` is an FDK_BUTTON_*, down says press/release.
 * Returns true when the chrome consumed the event (the backend must
 * not push it to the application); *act is set when the backend must
 * start an interactive move/resize right away.
 */
bool fdk__deco_pointer(fdk_window *win, int x, int y, bool down, int button,
                       fdk__deco_action *act);
/* Pointer motion over the chrome: hover states, zone cursors, the
 * title-bar drag threshold. Returns true when the motion is consumed;
 * *act is set when an interactive move must start now. */
bool fdk__deco_motion(fdk_window *win, int x, int y, fdk__deco_action *act);
/* The pointer left the window: hover states reset. */
void fdk__deco_leave(fdk_window *win);
/* The backend's move/resize grab ended (release, or the WM returned):
 * chrome state resets and the cursor follows the zone again. */
void fdk__deco_drag_done(fdk_window *win);
/* Paint the chrome over the window's canvas (called by present). */
void fdk__deco_paint(fdk_window *win);
/* The chrome look's signature (0 without CSD): present() repaints the
 * chrome only when it changes or the app drew over the chrome. */
uint32_t fdk__deco_signature(const fdk_window *win);
/* Whether any of the rectangles reaches into the chrome. */
bool fdk__deco_hits_chrome(const fdk_window *win, const fdk_rect *rects,
                           int n);
/* Free the chrome's font (called by fdk_shutdown). */
void fdk__deco_shutdown(void);

/* ------------------------------------------------------------- drag math ---
 * The shared geometry of an interactive CSD move/resize (src/drag.c):
 * both backends that drive frames themselves (X11 without a WM, Win32
 * always) compute the new rect from the same press-relative arithmetic
 * instead of a second hand-rolled switch each.
 */
typedef struct {
    fdk__deco_action act;
    int press_root_x, press_root_y; /* where the drag began, root space */
    int base_x, base_y;             /* the window's origin at the press */
    int base_w, base_h;             /* the window's size at the press */
    int min_w, min_h;               /* clamps (already chrome + frame) */
} fdk__drag;
/* Pin the reference geometry and the clamps; call once per drag. */
void fdk__drag_begin(fdk__drag *d, const fdk_window *win, fdk__deco_action act);
/* The rect the window should have now, given the pointer's root
 * position (motion or a poll); edges pinned to the opposite corner
 * keep it there when a clamp bites. */
void fdk__drag_rect(const fdk__drag *d, int ptr_root_x, int ptr_root_y,
                    int *x, int *y, int *w, int *h);
/* Repaint + present a window that resized while the backend owned the
 * pointer: the RESIZE event the app would have handled in its own loop
 * is delivered by the drag loop instead, so the content follows the
 * frame live instead of catching up on release. Returns true when the
 * window's canvas actually changed size. */
bool fdk__drag_reconfigured(fdk_window *win);

/* ------------------------------------------------------------------ simd ---
 * The render kernels (src/simd.c): runtime dispatch, chosen once at
 * fdk_init from the CPU (FDK_SIMD=sse2|avx2|neon|scalar pins one, for
 * tests). The fill is bit-exact; the glyph blend stays scalar (see
 * simd.c's header comment). */
void fdk__simd_init(void);
/* the CPU's dispatch name ("sse2", "avx2", "neon", "scalar") */
const char *fdk__simd_name(void);
/* an opaque solid-color span */
void fdk__fill_span(fdk_color *dst, fdk_color c, int n);

/* A span of a gradient whose stops are opaque and whose pixels are fully
 * covered: the colour at t (the two stops interpolated in linear light,
 * encoded through the 4097-entry srgb table) per pixel. The kernel forms
 * are the same double operations four pixels at a time (avx2) or one
 * (scalar), so the pixels are identical; the table is read four bytes at
 * an index (up to 4096) and must hold 4100. */
typedef struct fdk_grad_kernel {
    const uint8_t *srgb;
    const double *lf, *lt; /* the stops in linear light, three each */
    double x0, y0;         /* the gradient's origin */
    double dx, dy;         /* its direction */
    double length2;
    bool radial;
} fdk_grad_kernel;
void fdk__gradient_span(fdk_color *dst, int n, int x, int y, const fdk_grad_kernel *k);
void fdk__gradient_span_scalar(fdk_color *dst, int n, int x, int y, const fdk_grad_kernel *k);

/* ------------------------------------------------------------------ events */

bool fdk__png_decode(const unsigned char *, size_t, fdk_image *);
bool fdk__png_decode16(const unsigned char *, size_t, fdk_image16 *);
/* The EXIF orientation of an image file (1..8, 0 when it has none;
 * src/exif.c) and the turn that makes a loaded image upright. */
int fdk__image_orientation(const uint8_t *p, size_t n);
bool fdk__image_orient(fdk_image *img, int orientation);
/* The ICC profile of an image file's bytes (PNG, JPEG, WebP or TIFF):
 * a copy the caller frees, NULL without one. */
uint8_t *fdk__image_profile(const uint8_t *p, size_t n, size_t *len);
/* An ICC profile's header and tags (icc.c). */
bool fdk__icc_summary(const uint8_t *p, size_t n, fdk_icc_summary *out);
bool fdk__icc_description(const uint8_t *p, size_t n, char *out, size_t cap);
/* Is it a matrix/TRC RGB profile, one fdk__icc_apply converts through? */
bool fdk__icc_matrix_rgb(const uint8_t *p, size_t n);
/* Is it a profile fdk__icc_apply converts through (a matrix/TRC RGB, a
 * grey or a lookup-table RGB profile)? */
bool fdk__icc_applies(const uint8_t *p, size_t n);
/* The four inks of a CMYK picture (C, M, Y, K bytes per pixel) through
 * a CMYK lookup-table profile to an RGB picture. */
bool fdk__icc_apply_cmyk(const uint8_t *profile, size_t n, const uint8_t *cmyk, int w, int h,
                         fdk_image *out);
/* Convert an image's pixels from the profile to sRGB. */
bool fdk__icc_apply(const uint8_t *profile, size_t n, fdk_image *img);
bool fdk__jpeg_decode(const uint8_t *p, size_t n, fdk_image *out);

/* Animated pictures (src/anim_image.c): frames of straight ARGB pixels
 * composited onto a canvas. The GIF decoder (src/gif.c) fills one. */
#define FDK_ANIM_MAX_PIXELS (64u << 20) /* per logical screen or frame */
#define FDK_ANIM_MAX_FRAMES 4096
/* how a frame's pixels combine with the canvas */
#define FDK_ANIM_KEEP_TRANSPARENT 0 /* transparent pixels leave it (GIF) */
#define FDK_ANIM_REPLACE 1          /* every pixel replaces it (WebP, no blend) */
#define FDK_ANIM_BLEND 2            /* alpha blending over it (WebP, blend) */
struct fdk_anim_frame;
typedef struct fdk_anim_image {
    int w, h;
    int loop;           /* plays the file asks for, 0 for ever */
    struct fdk_anim_frame *frames;
    int n, cap;
    uint32_t *canvas;   /* the composited picture of frame `rendered` */
    uint32_t *saved;    /* the canvas as it was before a restore-previous frame */
    int rendered;       /* the frame on the canvas, -1 when it is empty */
    bool rendered_key;  /* that frame started a new picture (a key frame) */
    fdk_image view;     /* the canvas as an fdk_image */
} fdk_anim_image;
fdk_anim_image *fdk__anim_new(int w, int h);
fdk_anim_image *fdk__anim_copy(const fdk_anim_image *src);
void fdk__anim_set_loop(fdk_anim_image *a, int loop);
bool fdk__anim_add_frame(fdk_anim_image *a, int x, int y, int w, int h,
                         int disposal, int compose, bool alpha, int delay_ms, uint32_t *pixels);
fdk_anim_image *fdk__gif_decode(const uint8_t *p, size_t n);
fdk_anim_image *fdk__webp_decode_anim(const uint8_t *p, size_t n);
bool fdk__webp_decode(const uint8_t *p, size_t n, fdk_image *out);
bool fdk__tiff_decode(const uint8_t *p, size_t n, fdk_image *out);
bool fdk__tiff_decode16(const uint8_t *p, size_t n, fdk_image16 *out);
bool fdk__tiff_decode_inks(const uint8_t *p, size_t n, int *w, int *h, uint8_t **inks);
/* zlib streams (RFC 1950) for decoders outside src/image.c */
bool fdk__inflate_zlib(const unsigned char *in, size_t n, unsigned char **out, size_t *out_n);

/* Lossy WebP (src/vp8.c): a decoded key frame as 4:2:0 planes. The
 * planes carry a one-sample border (127 above, 129 on the left) so the
 * predictors and the loop filter never read outside them; y, u and v
 * point at the first sample. */
typedef struct fdk_vp8_frame {
    int w, h;
    int ystride, uvstride;
    uint8_t *y, *u, *v;
} fdk_vp8_frame;
bool fdk__vp8_decode(const uint8_t *p, size_t n, fdk_vp8_frame *out);
void fdk__vp8_frame_free(fdk_vp8_frame *);
/* 4:2:0 planes to straight ARGB with libwebp's chroma upsampling and
 * colour constants; alpha, when not NULL, is one byte per pixel */
bool fdk__y420_to_argb(const fdk_vp8_frame *frame, const uint8_t *alpha, uint32_t *pixels);
void fdk__atspi_close(fdk_window *);
void fdk__atspi_pump(void);
void fdk__push_event(const fdk_event *ev);
void fdk__events_forget(fdk_window *win);
/* Whether any event is queued (core.c's pump reports a tick when its
 * callbacks ran and queued none). */
bool fdk__events_pending(void);

/* the platform hook behind fdk_ime_enable/disable (window.c provides
 * the no-op default; platform_wayland overrides it) */
void fdk__wl_ime_rect(fdk_window *win);
void fdk__xcb_ime_rect(fdk_window *win);
bool fdk__ime_private(void);
void fdk__ime_notify(fdk_window *win, bool enable);
/* src/xim.c — the native XIM client the XCB backend speaks through
 * (raw C17, no Xlib, no xcb-imdkit). The root and focus handles are
 * the backend's X ids; the client keeps its own XCB connection so
 * its synchronous setup and per-key round trips never drain the
 * application's event queue. */
typedef struct fdk_xim fdk_xim;
fdk_xim *fdk__xim_open(fdk_window *win, uint32_t focus_xid,
                       uint32_t root_xid, int spot_x, int spot_y);
void fdk__xim_close(fdk_xim *);
void fdk__xim_focus(fdk_xim *, bool in);
void fdk__xim_set_spot(fdk_xim *, int x, int y);
bool fdk__xim_filter_key(fdk_xim *, const uint8_t raw_event[32]);
void fdk__xim_pump(fdk_xim *);
int fdk__xim_fd(const fdk_xim *);
bool fdk__xim_active(const fdk_xim *);
/* the XCB backend's ime hook, dispatched by event.c's weak default */
void fdk__xcb_ime_notify(fdk_window *win, bool enable);

/* ------------------------------------------------------------------ keymap */

/*
 * Built-in XKB keymap compiler (src/keymap.c) — parses the keymap text a
 * Wayland compositor delivers over wl_keyboard.keymap and resolves
 * keycode+modifier state to keysyms. No libxkbcommon.
 */
typedef struct fdk_keymap fdk_keymap;
uint32_t fdk__keymap_group(const fdk_keymap *, unsigned, unsigned, unsigned);
uint32_t fdk__keymap_resolve(const char *);
uint32_t fdk__keysym_unicode(uint32_t);
uint32_t fdk__keysym_key(uint32_t);
bool fdk__keymap_repeats(const fdk_keymap *, unsigned, unsigned);

fdk_keymap *fdk__keymap_parse(const char *text, size_t len);
fdk_keymap *fdk__keymap_xkb_map(const unsigned char *,size_t,unsigned,unsigned,unsigned);
fdk_keymap *fdk__keymap_xkb_symbols(const unsigned char *,size_t,unsigned,unsigned);
void fdk__keymap_free(fdk_keymap *km);
/* evdev keycode (the raw wl_keyboard.key value); keysym or 0 */
uint32_t fdk__keymap_lookup(const fdk_keymap *km, uint32_t evdev_keycode,
                            uint32_t mods_depressed, uint32_t mods_locked);
int fdk__keymap_key_count(const fdk_keymap *km);

/* ------------------------------------------------------------------ errors */

void fdk__set_error(const char *fmt, ...);

/* Run init once per process (threads) or once per run (no threads):
 * the lazily built tables of the decoders, which worker threads may
 * build at the same time. */
#ifdef FDK_HAVE_THREADS
#include <threads.h>
typedef once_flag fdk_once_flag;
#define FDK_ONCE_FLAG_INIT ONCE_FLAG_INIT
#define FDK_ONCE(flag, init) call_once((flag), (init))
#else
typedef bool fdk_once_flag;
#define FDK_ONCE_FLAG_INIT false
#define FDK_ONCE(flag, init) \
    do { \
        if (!*(flag)) { \
            *(flag) = true; \
            (init)(); \
        } \
    } while (0)
#endif

/* The progress of an image decode on the calling thread (src/image.c):
 * the decoders report the fraction of the input consumed or of the
 * rows decoded; fdk_image_load_async installs a hook on its worker. */
typedef bool (*fdk_image_progress_hook)(void *user, double fraction);
bool fdk__image_progress(double fraction);
void fdk__image_progress_begin(fdk_image_progress_hook fn, void *user);
void fdk__image_progress_end(void);

/* ------------------------------------------------------------------ backend */

typedef struct fdk_backend {
    const char *name;
    int (*init)(void);
    void (*shutdown)(void);
    int (*window_create)(fdk_window *win, const fdk_window_desc *desc);
    void (*window_destroy)(fdk_window *win);
    void (*window_set_title)(fdk_window *win, const char *title);
    void (*window_set_cursor)(fdk_window *win, fdk_cursor cursor);
    void (*present)(fdk_window *win);
    /*
     * Optional CSD helpers (deco.c buttons; no-ops when NULL):
     * minimize (X11 XIconifyWindow, Wayland set_minimized) and the
     * maximize toggle (EWMH client message, set/unset_maximized). The
     * platform confirms the new state back; win->maximized follows.
     */
    void (*window_minimize)(fdk_window *win);
    void (*window_maximize)(fdk_window *win, bool maximize);
    /*
     * Optional: resize the server-side window to (w, h) canvas pixels
     * (X11 XResizeWindow; Wayland has no client-side resize — NULL and
     * the compositor's next configure decides). Used by
     * fdk_window_set_csd() when the chrome toggles at run time.
     */
    void (*window_resize)(fdk_window *win, int w, int h);
    /*
     * Optional: present only the damaged rectangles (Phase 5 damage
     * tracking). The rects are canvas coordinates, already clipped;
     * the list is never empty. When NULL, present() (the whole canvas)
     * runs instead.
     */
    void (*present_damage)(fdk_window *win, const fdk_rect *rects, int n);
    /* Optional: whether the platform still owes a frame (Wayland's
     * frame callback is outstanding); NULL = never pending (X11). */
    bool (*frame_pending)(fdk_window *win);
    /*
     * Read pending platform input and queue FDK events. Blocks up to
     * timeout_ms (-1 forever, 0 non-blocking) when no data is ready.
     */
    void (*pump)(int timeout_ms);
    /*
     * Optional (core, async jobs): the read end of core's non-blocking
     * wake pipe. A backend that has the hook includes the fd in every
     * blocking poll of pump() and drains it with fdk__wake_drain() when
     * readable, so a job that finished on a worker interrupts a blocked
     * fdk_wait_event() at once instead of at the timeout. core owns the
     * fd and closes it after shutdown(); it is never -1.
     */
    void (*set_wake_fd)(int fd);
    /* clipboard (optional; NULL when the backend cannot do it) */
    int (*clipboard_set)(const char *utf8, size_t len);
    int (*clipboard_get)(char *buf, size_t cap, int timeout_ms);
    char *(*clipboard_read)(int timeout_ms);
    /* multi-format clipboard + primary selection (D3; NULL = not
     * supported: the public API reports it through fdk_last_error) */
    int (*clipboard_set_formats)(const char *const *mimes, int n_mimes);
    unsigned char *(*clipboard_get_format)(const char *mime,
                                            size_t *out_len,
                                            int timeout_ms);
    int (*clipboard_formats)(char *buf, size_t cap, int timeout_ms);
    int (*clipboard_offer_manager)(int timeout_ms);
    bool (*supports)(int cap); /* B10: the capability matrix */
    int (*input_seat_count)(void); /* B11: NULL = one seat */
    int (*pointer_grab)(fdk_window *win, bool grab); /* B11: NULL =
        the backend cannot grab (honest failure from the core) */
    int (*pointer_constraint)(fdk_window *win, int mode); /* B11:
        NULL = the backend has no constraints (honest failure) */
    int (*pointer_relative)(fdk_window *win, bool enable); /* B11:
        NULL = no relative protocol (honest failure) */
    int (*button_map)(unsigned char *buttons, int cap);
    int (*button_map_set)(const unsigned char *buttons, int n);
    int (*primary_set)(const char *utf8, size_t len);
    int (*primary_get)(char *buf, size_t cap, int timeout_ms);
    /* D3 drag and drop: NULL when the backend cannot do it */
    int (*drag_start)(fdk_window *win, const char *const *mimes,
                      int n_mimes);
    /*
     * Optional: the sub-pixel order of the output as the platform knows
     * it (the compositor's wl_output geometry, the Xft.rgba resource) —
     * the text antialiasing default when neither the app nor
     * FDK_TEXT_RGBA chose one. NULL or FDK_SUBPIXEL_NONE when unknown.
     */
    fdk_subpixel (*subpixel)(void);
    /* Optional: a GL context for GL areas on this window when it
     * presents on the CPU (gl_backend.c); false = none could be made */
    bool (*gl_area_init)(fdk_window *win);
    bool (*gl_reinit)(fdk_window *win); /* the presentation context again after
                                         * a loss (NULL: no GL presentation) */
    /* the compositor shows a canvas in this colour space (Wayland's colour
     * management; NULL or false: the window's canvas stays sRGB) */
    bool (*color_space_supported)(fdk_color_space space);
} fdk_backend;

extern const fdk_backend *fdk__backend;

/* clipboard_formats.c: the provider state both backends share */
void fdk__clipboard_formats_clear(void);
size_t fdk__clipboard_provide(const char *mime, unsigned char **out);
bool fdk__clipboard_mime_offered(const char *mime);

/* dnd.c: the drop-target hooks the backends call */
void fdk__dnd_deliver(fdk_widget *w, const char *mime,
                      const unsigned char *data, size_t len, int x, int y);
bool fdk__dnd_accepts(fdk_widget *w, const char *mime);
fdk_widget *fdk__widget_at(fdk_window *win, int x, int y);
bool fdk__dnd_maybe_start(fdk_window *win, fdk_widget *w, int x, int y);
/* B9: the drag-action glue (src/dnd.c): the declaration for the
 * next drag + the negotiated result of the last finished one */
extern unsigned fdk__dnd_allowed, fdk__dnd_preferred;
extern unsigned fdk__dnd_last_action;
const fdk_image *fdk__dnd_preview(void); /* NULL when unset */
/* B9: XDS source filename / target save-directory configuration,
 * owned by dnd.c and read by the X11 backend */
const char *fdk__dnd_filename(void); /* NULL when unset */
const char *fdk__dnd_save_dir_path(void); /* canonical, NULL when unset */
bool fdk__dnd_xds_name_ok(const char *name, size_t len);
/* B11: the compositor's own constraint state (set by the wl
 * backend's locked/confined events; read by the public query) */
void fdk__set_constraint_state(int state);
/* B11: seats seen by the backend (1 on X11/Win32, the registry's
 * count on Wayland) — a vtable entry, not a symbol, so the backends
 * coexist in one library */
int fdk__input_seat_count(void); /* core.c: dispatches through */
static inline void fdk__dnd_set_last_action(unsigned action)
{
    fdk__dnd_last_action = action;
}
bool fdk__dnd_press(fdk_window *win, fdk_widget *w, int x, int y);

/* Empty a non-blocking wake fd (the self-pipe core hands to the
 * backends): reads until EAGAIN, so one wake costs one poll return. */
void fdk__wake_drain(int fd);

/* ------------------------------------------------------------------ async */

/* Milliseconds until the earliest timer is due (0 = due now), -1 when no
 * timer is pending. Reads the clock only when a timer exists. */
int fdk__async_next_due(void);
/* true while a job is queued or running. */
bool fdk__async_busy(void);
/* The write end of the wake pipe (-1 = none): a worker writes one byte
 * to it after queuing a completion. */
void fdk__async_set_wake_fd(int fd);
/*
 * Stop the worker pool and free everything: running jobs are joined (they
 * finish), queued jobs are dropped, callbacks and timers still pending
 * never run. Called by fdk_shutdown() before anything a job might touch
 * goes away. The pool starts again on the next fdk_job_run().
 */
void fdk__async_shutdown(void);
/* fdk_post with a payload FDK must give back when the post is discarded
 * without running (a shutdown drops what still waits for the main
 * thread): release(user) then. */
bool fdk__post_release(void (*fn)(void *), void (*release)(void *), void *user);
/* Like fdk__post_release, but only when `session` is still the current
 * FDK session. The check is serialized with fdk__async_shutdown(), so a
 * post from a shut-down session is refused instead of being left in the
 * queue after shutdown cleaned it; false means the caller keeps the
 * payload and must release it. */
bool fdk__post_session_release(unsigned long session, void (*fn)(void *),
                               void (*release)(void *), void *user);
/* The number of the FDK session (fdk_init and fdk_shutdown advance it):
 * work started in one session is never delivered in another or after
 * shutdown. */
unsigned long fdk__session_id(void);
/* the asynchronous image decodes still running on their workers (the
 * tests wait for zero to know that every delivery is queued) */
unsigned fdk__image_async_decoding(void);

/* ------------------------------------------------------------- cursors ---
 * src/cursor.c — system cursor theme loading, shared by the backends. */

typedef struct {
    int width, height;
    int xhot, yhot;
    uint32_t *argb; /* straight (not premultiplied) ARGB, malloc'd */
} fdk_cursor_image;

/* The image for a shape from the current cursor theme (XCURSOR_THEME /
 * XCURSOR_SIZE), or NULL when the theme has none. Cached per shape. */
bool fdk__cursor_animated(const fdk_window *win);
const fdk_cursor_image *fdk__cursor_frame(fdk_window *win);
void fdk__cursor_stop(fdk_window *win);
void fdk__state(fdk_window *win, unsigned mask, unsigned value);
void fdk__clip_async_reset(void);
int fdk__clip_append(const void *data, size_t size);
int fdk__xcb_async_step(bool start,const char *mime);
void fdk__xcb_async_reset(void);
int fdk__wl_async_step(bool start,const char *mime);
void fdk__wl_async_reset(void);
const fdk_cursor_image *fdk__cursor_load(fdk_cursor shape);
/* Free the per-shape cache (called by fdk_shutdown). */
void fdk__cursor_shutdown(void);
/* the scene graph (src/scene.c, src/scene_gl.c) */
void fdk__node_changed(fdk_node *n);
void fdk__scene_present(fdk_window *win, fdk_scene *sc);
/* True (and an error) when the scene nests more layers than the canvas
 * can hold: the CPU drawing refuses it, GL hands the frame to the CPU. */
bool fdk__scene_layers_too_deep(fdk_scene *sc);
/* the CPU fallback of a GL window with a scene: the rectangles into the
 * canvas, for the GL present path to upload */
/* Draw the scene's changes into the window's canvas (the CPU path of a
 * window with a GL context). Returns true when it drew the whole
 * canvas, which the caller must then present whole. */
bool fdk__scene_cpu_draw(fdk_window *win, fdk_scene *sc, const fdk_rect *rects, int n);
void fdk__scene_frame_done(fdk_scene *sc);
/* the GPU's frame of the window into an image of the canvas's size */
bool fdk__scene_gl_readback(fdk_window *win, fdk_image *out);
/* the GL renderer of a scene: draws the changed rectangles into the
 * window's frame and presents it; false when the frame needs the CPU
 * (no context, or something the GPU path does not draw) */
bool fdk__scene_gl_present(fdk_window *win, const fdk_rect *rects, int n);
void fdk__scene_gl_capabilities(fdk_window *win, fdk_scene_caps *caps);
/* releases the window's GPU resources of its scene (GL objects while
 * the context can still be made current) */
void fdk__scene_gl_free(fdk_window *win);
void fdk__scene_gl_reset(fdk_window *win);
bool fdk__gl_sync(int timeout_ms);
void fdk__gl_simulate_loss_at(long at);
bool fdk__gl_recover(fdk_window *win); /* tests: the at-th context made current fails */
/* Drop whatever the window's GL caches hold for the node of this serial
 * (it is being destroyed). */
void fdk__scene_gl_forget_node(fdk_window *win, uint64_t serial);
void fdk__scene_frame_path(fdk_scene *sc, fdk_scene_path path);
uint64_t fdk__node_content_version(const fdk_node *n);
bool fdk__node_device_box(const fdk_scene *sc, const fdk_node *n, int width, int height,
                          fdk_rect *out);
fdk_color fdk__scene_background(const fdk_scene *sc);

/* the icon theme lookup's memory of the filesystem (src/icon_theme.c):
 * released at shutdown; the two counters tell how many stat calls and
 * icon file opens the lookups made (the regression watches them) */
void fdk__icon_theme_cache_free(void);
unsigned long fdk__icon_theme_stats(void);
unsigned long fdk__icon_theme_opens(void);

/* Pure 1-bit plane packing for the X11 readback test. */
void fdk__x11_pack_bitmap(uint8_t *dst, int dst_stride, int order,
                          const uint8_t *bits, int w, int h);

/* Registered by the backend translation units (weak stubs live in core.c so
 * the library links even when a backend is compiled out). */
const fdk_backend *fdk__x11_backend(void);
const fdk_backend *fdk__wayland_backend(void);
const fdk_backend *fdk__win32_backend(void); /* Windows builds only */
const fdk_backend *fdk__darwin_backend(void); /* macOS builds only */

typedef struct {
    fdk_system_theme scheme;
    fdk_color accent;
    int motion; /* 0 unknown, 1 reduced, 2 full */
    int dpi, scale;
} fdk_preferences;
void fdk__desktop_read(fdk_preferences *prefs);
bool fdk__xsettings(fdk_preferences *out, const unsigned char *data, size_t n);
/* in-memory Xcursor parse (fuzzer + OOM regression; frees as
 * free(img->argb); free(img)) */
fdk_cursor_image *fdk__cursor_parse_mem(const uint8_t *data, size_t n,
                                       int size);
#ifndef _WIN32
void fdk__portal_parse(fdk_preferences *prefs, unsigned *requests,
                       const unsigned char *data, size_t size);
#endif
void fdk__portal_read(fdk_preferences *prefs);
void fdk__portal_close(void);
bool fdk__design_refresh(void);
int fdk__theme_parse(fdk_theme *theme, fdk_design *design, const char *path);
fdk_color fdk__accent_ink(fdk_color accent);
void fdk__design_accent(fdk_design *d, fdk_color accent);


/* dialogs.c: the shared non-blocking dialog driver — the dialog runs
 * as a main-context source (default context when ctx is NULL); step
 * handles one event (true = concluded, result filled); on_done runs
 * on the context's thread with the still-valid step state, which the
 * driver frees right after. */
int fdk__dialog_async(fdk_window *win, fdk_main_context *ctx,
                      bool (*step)(fdk_window *, const fdk_event *,
                                   int *, void *),
                      void *step_user,
                      void (*state_free)(void *state),
                      void (*on_done)(int result, void *state,
                                      void *user),
                      void *on_user);

#endif /* FDK_INTERNAL_H */
