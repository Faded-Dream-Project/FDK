/*
 * FDK — compositing: blend modes, opacity, layers, masks and blur.
 *
 * Pixels are straight (non-premultiplied) ARGB8888. With the default
 * source-over and full opacity every primitive keeps its fast paths;
 * any other state routes each written pixel through fdk__composite,
 * which applies the Porter-Duff and W3C compositing and blending
 * formulas in double precision on encoded channels.
 *
 * A layer is a transparent offscreen buffer that receives drawing in
 * place of the canvas. push_layer saves the drawing state and the
 * pixel buffer, pop_layer composites the buffer back with the blend
 * mode, opacity and mask given at pop time. Mask groups are layers
 * whose coverage comes from a path.
 *
 * A canvas with 16 bits per channel (canvas16.c) runs the same formulas
 * on 16-bit samples: fdk__composite_rgba is the formula itself, on
 * straight colours in [0, 1], and fdk__composite, fdk__deep_composite8
 * and fdk__deep_composite16 are its 8-bit and 16-bit packings. On such
 * a canvas the rasterizers see no operator and no opacity (they draw
 * each source into a transparent scratch; canvas16.c composites it), so
 * fdk__compositing is false there and fdk__composite_pixel leaves a
 * mark where a rasterizer writes a transparent source under an operator
 * that does not keep the backdrop.
 */
#include "fdk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void *take_buffer(void **cache, size_t *cache_bytes, size_t bytes);
static void keep_buffer(void **cache, size_t *cache_bytes, void *p, size_t bytes);

#define LAYER_MAX 16

/* the scratch mark of a transparent source written under an operator
 * that does not keep the backdrop (canvas16.c promotes it) */
#define DEEP_CLEAR_MARK 0x00000001u

/* ---------------------------------------------------------- blend maths */

typedef struct {
    double r, g, b, a;
} rgba;

/* c / 255 for every channel value, folded at compile time: the same
 * correctly rounded quotients the divisions produce, without a
 * division per channel */
#define R4(n) ((n) / 255.), ((n) + 1) / 255., ((n) + 2) / 255., ((n) + 3) / 255.
#define R16(n) R4(n), R4((n) + 4), R4((n) + 8), R4((n) + 12)
#define R64(n) R16(n), R16((n) + 16), R16((n) + 32), R16((n) + 48)
static const double over255[256] = { R64(0), R64(64), R64(128), R64(192) };

static rgba unpack(fdk_color c)
{
    return (rgba){ over255[fdk_color_r(c)], over255[fdk_color_g(c)],
                   over255[fdk_color_b(c)], over255[fdk_color_a(c)] };
}

static unsigned unit(double v)
{
    if (!(v > 0))
        return 0;
    if (v >= 1)
        return 255;
    return (unsigned)(v * 255 + .5);
}

static fdk_color pack(rgba c)
{
    return FDK_RGBA(unit(c.r), unit(c.g), unit(c.b), unit(c.a));
}

/* a colour channel in [0, 1] as a 16-bit sample */
unsigned fdk__unit16(double v)
{
    if (!(v > 0))
        return 0;
    if (v >= 1)
        return 65535;
    return (unsigned)(v * 65535 + .5);
}

static void pack16(uint16_t *out, rgba c)
{
    out[0] = (uint16_t)fdk__unit16(c.r);
    out[1] = (uint16_t)fdk__unit16(c.g);
    out[2] = (uint16_t)fdk__unit16(c.b);
    out[3] = (uint16_t)fdk__unit16(c.a);
}

static double over65535(uint32_t v)
{
    return v / 65535.;
}

static double b_multiply(double cb, double cs) { return cb * cs; }

static double b_screen(double cb, double cs) { return cb + cs - cb * cs; }

static double b_hard_light(double cb, double cs)
{
    return cs <= .5 ? b_multiply(cb, 2 * cs) : b_screen(cb, 2 * cs - 1);
}

static double b_overlay(double cb, double cs) { return b_hard_light(cs, cb); }

static double b_color_dodge(double cb, double cs)
{
    if (cb <= 0)
        return 0;
    if (cs >= 1)
        return 1;
    double v = cb / (1 - cs);
    return v > 1 ? 1 : v;
}

static double b_color_burn(double cb, double cs)
{
    if (cb >= 1)
        return 1;
    if (cs <= 0)
        return 0;
    double v = 1 - (1 - cb) / cs;
    return v < 0 ? 0 : v;
}

static double b_soft_light(double cb, double cs)
{
    double d = cb <= .25 ? ((16 * cb - 12) * cb + 4) * cb : sqrt(cb);
    return cs <= .5 ? cb - (1 - 2 * cs) * cb * (1 - cb)
                    : cb + (2 * cs - 1) * (d - cb);
}

typedef double (*blend_fn)(double cb, double cs);

static double channel_blend(fdk_blend_mode mode, double cb, double cs)
{
    switch (mode) {
    case FDK_BLEND_MULTIPLY: return cb * cs;
    case FDK_BLEND_SCREEN: return b_screen(cb, cs);
    case FDK_BLEND_OVERLAY: return b_overlay(cb, cs);
    case FDK_BLEND_DARKEN: return cb < cs ? cb : cs;
    case FDK_BLEND_LIGHTEN: return cb > cs ? cb : cs;
    case FDK_BLEND_COLOR_DODGE: return b_color_dodge(cb, cs);
    case FDK_BLEND_COLOR_BURN: return b_color_burn(cb, cs);
    case FDK_BLEND_HARD_LIGHT: return b_hard_light(cb, cs);
    case FDK_BLEND_SOFT_LIGHT: return b_soft_light(cb, cs);
    case FDK_BLEND_DIFFERENCE: return fabs(cb - cs);
    case FDK_BLEND_EXCLUSION: return cb + cs - 2 * cb * cs;
    case FDK_BLEND_PLUS: return cb + cs > 1 ? 1 : cb + cs;
    default: return cs;
    }
}

static double lum(rgba c)
{
    return .3 * c.r + .59 * c.g + .11 * c.b;
}

static rgba clip_color(rgba c)
{
    double l = lum(c);
    double n = fmin(c.r, fmin(c.g, c.b)), x = fmax(c.r, fmax(c.g, c.b));
    if (n < 0) {
        double k = l / (l - n);
        return (rgba){ l + (c.r - l) * k, l + (c.g - l) * k, l + (c.b - l) * k, c.a };
    }
    if (x > 1) {
        double k = (1 - l) / (x - l);
        return (rgba){ l + (c.r - l) * k, l + (c.g - l) * k, l + (c.b - l) * k, c.a };
    }
    return c;
}

static rgba set_lum(rgba c, double l)
{
    double d = l - lum(c);
    return clip_color((rgba){ c.r + d, c.g + d, c.b + d, c.a });
}

/* the W3C SetSat: the largest component becomes s, the smallest 0, the
 * middle one keeps its proportion between them */
static rgba set_sat(rgba c, double s)
{
    int lo = 0, mid = 1, hi = 2;
    double v[3] = { c.r, c.g, c.b };
    /* sort the indices by value (stable for equal values) */
    if (v[lo] > v[mid]) { int t = lo; lo = mid; mid = t; }
    if (v[mid] > v[hi]) { int t = mid; mid = hi; hi = t; }
    if (v[lo] > v[mid]) { int t = lo; lo = mid; mid = t; }
    double max = v[hi], min = v[lo], m = v[mid];
    double out[3];
    out[hi] = s;
    out[lo] = 0;
    out[mid] = max <= min ? 0 : (m - min) * s / (max - min);
    return (rgba){ out[0], out[1], out[2], c.a };
}

static double saturation(rgba c)
{
    return fmax(c.r, fmax(c.g, c.b)) - fmin(c.r, fmin(c.g, c.b));
}

/* the blend of whole colours for the non-separable modes */
static rgba colour_blend(fdk_blend_mode mode, rgba cb, rgba cs)
{
    switch (mode) {
    case FDK_BLEND_HUE: return set_lum(set_sat(cs, saturation(cb)), lum(cb));
    case FDK_BLEND_SATURATION: return set_lum(set_sat(cb, saturation(cs)), lum(cb));
    case FDK_BLEND_COLOR: return set_lum(cs, lum(cb));
    case FDK_BLEND_LUMINOSITY: return set_lum(cb, lum(cs));
    default: return cs;
    }
}

static bool is_nonseparable(fdk_blend_mode m)
{
    return m >= FDK_BLEND_HUE && m <= FDK_BLEND_LUMINOSITY;
}

bool fdk_blend_mode_is_valid(fdk_blend_mode m)
{
    return m >= FDK_BLEND_SOURCE_OVER && m <= FDK_BLEND_LUMINOSITY;
}

/* Porter-Duff factors (fa for the source, fb for the backdrop) of the
 * modes without a blend function */
static bool porter_duff(fdk_blend_mode m, double as, double ab, double *fa,
                        double *fb)
{
    switch (m) {
    case FDK_BLEND_CLEAR: *fa = 0; *fb = 0; return true;
    case FDK_BLEND_SOURCE: *fa = 1; *fb = 0; return true;
    case FDK_BLEND_DESTINATION: *fa = 0; *fb = 1; return true;
    case FDK_BLEND_SOURCE_OVER: *fa = 1; *fb = 1 - as; return true;
    case FDK_BLEND_DESTINATION_OVER: *fa = 1 - ab; *fb = 1; return true;
    case FDK_BLEND_SOURCE_IN: *fa = ab; *fb = 0; return true;
    case FDK_BLEND_DESTINATION_IN: *fa = 0; *fb = as; return true;
    case FDK_BLEND_SOURCE_OUT: *fa = 1 - ab; *fb = 0; return true;
    case FDK_BLEND_DESTINATION_OUT: *fa = 0; *fb = 1 - as; return true;
    case FDK_BLEND_SOURCE_ATOP: *fa = ab; *fb = 1 - as; return true;
    case FDK_BLEND_DESTINATION_ATOP: *fa = 1 - ab; *fb = as; return true;
    case FDK_BLEND_XOR: *fa = 1 - ab; *fb = 1 - as; return true;
    default: return false;
    }
}

/* The operators whose result is the unchanged backdrop wherever the
 * source is fully transparent (after opacity and masks): every blend
 * mode and the Porter-Duff forms that keep the destination (over,
 * destination, destination-out, source-atop, xor). Clear, source,
 * source-in, destination-in, source-out and destination-atop have a
 * result of their own for nothing (source clears the backdrop), so
 * their pixels go through the formula even where nothing is drawn. */
bool fdk__transparent_source_keeps_backdrop(fdk_blend_mode mode)
{
    switch (mode) {
    case FDK_BLEND_CLEAR:
    case FDK_BLEND_SOURCE:
    case FDK_BLEND_SOURCE_IN:
    case FDK_BLEND_DESTINATION_IN:
    case FDK_BLEND_SOURCE_OUT:
    case FDK_BLEND_DESTINATION_ATOP:
        return false;
    default:
        return true;
    }
}

bool fdk__skips_transparent(const fdk_canvas *cv)
{
    return fdk__transparent_source_keeps_backdrop((fdk_blend_mode)cv->blend);
}

/* The compositing and blending formulas on straight colours in [0, 1]:
 * `src` onto `dst` with `mode`, the source alpha scaled by `opacity`
 * (0..1). Pure; the result is straight and within [0, 1]. */
static rgba composite_rgba(fdk_blend_mode mode, double opacity, rgba d,
                           rgba s)
{
    if (isfinite(opacity) && opacity < 1)
        s.a *= opacity > 0 ? opacity : 0;
    double as = s.a, ab = d.a;
    double fa, fb;
    rgba o;
    if (porter_duff(mode, as, ab, &fa, &fb)) {
        double ao = as * fa + ab * fb;
        if (ao <= 0)
            return (rgba){ 0, 0, 0, 0 };
        o.r = (as * fa * s.r + ab * fb * d.r) / ao;
        o.g = (as * fa * s.g + ab * fb * d.g) / ao;
        o.b = (as * fa * s.b + ab * fb * d.b) / ao;
        o.a = ao;
        return o;
    }
    double ao = as + ab * (1 - as);
    if (ao <= 0)
        return (rgba){ 0, 0, 0, 0 };
    double k1 = as * (1 - ab), k2 = as * ab, k3 = ab * (1 - as);
    if (is_nonseparable(mode)) {
        rgba b = colour_blend(mode, d, s);
        o.r = (k1 * s.r + k2 * b.r + k3 * d.r) / ao;
        o.g = (k1 * s.g + k2 * b.g + k3 * d.g) / ao;
        o.b = (k1 * s.b + k2 * b.b + k3 * d.b) / ao;
    } else {
        o.r = (k1 * s.r + k2 * channel_blend(mode, d.r, s.r) + k3 * d.r) / ao;
        o.g = (k1 * s.g + k2 * channel_blend(mode, d.g, s.g) + k3 * d.g) / ao;
        o.b = (k1 * s.b + k2 * channel_blend(mode, d.b, s.b) + k3 * d.b) / ao;
    }
    o.a = ao;
    return o;
}

/* composite `src` onto `dst` (both straight) with `mode`, after scaling
 * the source alpha by `opacity` (0..1). Pure: no canvas state. */
fdk_color fdk__composite(fdk_blend_mode mode, double opacity, fdk_color dst,
                         fdk_color src)
{
    if (mode == FDK_BLEND_SOURCE_OVER && opacity >= 1)
        return fdk__blend_pixel(dst, src);
    /* An opaque source at full opacity over an opaque backdrop is the
     * blend function alone: the Porter-Duff factors k1 and k3 are 0,
     * k2 and the result alpha are exactly 1, so the general formula
     * below reduces to it without a change of value (k1*s + k2*b +
     * k3*d = b and b/1 = b in IEEE arithmetic). The Porter-Duff
     * operators keep their own factors and take the general path. */
    if (mode >= FDK_BLEND_MULTIPLY && opacity >= 1 && fdk_color_a(src) == 255 &&
        fdk_color_a(dst) == 255) {
        rgba s = unpack(src), d = unpack(dst);
        if (is_nonseparable(mode))
            return pack(colour_blend(mode, d, s));
        return FDK_RGBA(unit(channel_blend(mode, d.r, s.r)),
                        unit(channel_blend(mode, d.g, s.g)),
                        unit(channel_blend(mode, d.b, s.b)), 255);
    }
    return pack(composite_rgba(mode, opacity, unpack(dst), unpack(src)));
}

/* the same onto a 16-bit pixel (R, G, B, A samples) with an 8-bit source */
void fdk__deep_composite8(fdk_blend_mode mode, double opacity, uint16_t dst[4],
                          fdk_color src)
{
    rgba d = { over65535(dst[0]), over65535(dst[1]), over65535(dst[2]),
               over65535(dst[3]) };
    pack16(dst, composite_rgba(mode, opacity, d, unpack(src)));
}

/* the same with a 16-bit source (0..65535, straight) */
void fdk__deep_composite16(fdk_blend_mode mode, double opacity, uint16_t dst[4],
                           uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    rgba d = { over65535(dst[0]), over65535(dst[1]), over65535(dst[2]),
               over65535(dst[3]) };
    rgba s = { over65535(r), over65535(g), over65535(b), over65535(a) };
    pack16(dst, composite_rgba(mode, opacity, d, s));
}

/* ------------------------------------------------------- canvas state */

bool fdk__compositing(const fdk_canvas *cv)
{
    /* a 16-bit canvas applies the operator when it composites the
     * source the rasterizer leaves behind (canvas16.c): to the
     * rasterizer every state is plain source-over at full opacity */
    return !cv->deep && (cv->blend != FDK_BLEND_SOURCE_OVER || cv->opacity < 1);
}

fdk_color fdk__composite_pixel(const fdk_canvas *cv, fdk_color dst,
                               fdk_color src)
{
    if (!fdk__compositing(cv)) {
        if (cv->deep && !fdk_color_a(src) &&
            !fdk__transparent_source_keeps_backdrop((fdk_blend_mode)cv->blend))
            return DEEP_CLEAR_MARK; /* written, transparent: see canvas16.c */
        return fdk__blend_pixel(dst, src);
    }
    return fdk__composite((fdk_blend_mode)cv->blend, cv->opacity, dst, src);
}

bool fdk_canvas_set_blend(fdk_canvas *cv, fdk_blend_mode mode)
{
    FDK_REC(cv, FDK_REC_SET_BLEND, i, (int)mode);
    if (!cv)
        return false;
    if (!fdk_blend_mode_is_valid(mode)) {
        fdk__set_error("canvas_set_blend: unknown blend mode %d", (int)mode);
        return false;
    }
    cv->blend = (int)mode;
    return true;
}

fdk_blend_mode fdk_canvas_get_blend(const fdk_canvas *cv)
{
    return cv ? (fdk_blend_mode)cv->blend : FDK_BLEND_SOURCE_OVER;
}

bool fdk_canvas_set_opacity(fdk_canvas *cv, double opacity)
{
    FDK_REC(cv, FDK_REC_SET_OPACITY, d, opacity);
    if (!cv)
        return false;
    if (!isfinite(opacity)) {
        fdk__set_error("canvas_set_opacity: opacity is not finite");
        return false;
    }
    cv->opacity = opacity < 0 ? 0 : opacity > 1 ? 1 : opacity;
    return true;
}

double fdk_canvas_get_opacity(const fdk_canvas *cv)
{
    return cv ? cv->opacity : 1;
}

/* ------------------------------------------------------------ layers */

struct fdk_layer {
    fdk_color *pixels;   /* the layer buffer (w * h), or NULL when empty */
    int x, y, w, h;      /* device rectangle inside the parent buffer */
    uint8_t *mask;       /* path coverage over the rectangle, or NULL */
    /* the parent's drawing state, restored at pop */
    fdk_color *parent_pixels;
    size_t parent_stride;
    int parent_w, parent_h;
    int clip_x, clip_y, clip_w, clip_h;
    fdk_matrix ctm;
    int blend;
    double opacity;
    int clip_groups;     /* open fdk_canvas_push_clip groups at push */
    int saves;           /* open fdk_canvas_save levels at push */
    fdk_rect dmg[64];
    int dmg_n;
    bool dmg_all;
    /* a 16-bit canvas: the layer's 16-bit buffer (pixels is its
     * scratch) and 8-bit view, and the parent's, with the parent's
     * view damage */
    uint16_t *deep;
    fdk_color *view;
    uint16_t *parent_deep;
    fdk_color *parent_view;
    int p_vdmg_n;
    bool p_vdmg_all;
    fdk_rect p_vdmg[64];
};

bool fdk_canvas_push_layer(fdk_canvas *cv, double x, double y, double w,
                           double h)
{
    FDK_REC(cv, FDK_REC_PUSH_LAYER, box4, x, y, w, h);
    if (!cv || !cv->pixels) {
        fdk__set_error("push_layer: canvas is NULL");
        return false;
    }
    if (!isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h)) {
        fdk__set_error("push_layer: bounds are not finite");
        return false;
    }
    if (cv->layer_n >= LAYER_MAX) {
        fdk__set_error("push_layer: more than %d nested layers", LAYER_MAX);
        return false;
    }
    if (cv->layer_n == cv->layer_cap) {
        int cap = cv->layer_cap ? cv->layer_cap * 2 : 4;
        if (cap > LAYER_MAX)
            cap = LAYER_MAX;
        struct fdk_layer *l = fdk__mem_grow(cv->layers, (size_t)cap, sizeof *l);
        if (!l) {
            fdk__set_error("push_layer: out of memory");
            return false;
        }
        cv->layers = l;
        cv->layer_cap = cap;
    }
    /* the device rectangle: the transformed bounds, or the whole clip */
    fdk_rect r;
    if (w > 0 && h > 0) {
        fdk_matrix m = cv->ctm;
        double pt[8] = { x, y, x + w, y, x, y + h, x + w, y + h };
        double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
        for (int i = 0; i < 4; i++) {
            double px = pt[2 * i], py = pt[2 * i + 1];
            fdk__matrix_map(&m, &px, &py);
            if (!isfinite(px) || !isfinite(py)) {
                fdk__set_error("push_layer: bounds map outside the finite "
                               "range");
                return false;
            }
            x0 = fmin(x0, px);
            y0 = fmin(y0, py);
            x1 = fmax(x1, px);
            y1 = fmax(y1, py);
        }
        if (x0 < -1e9 || x1 > 1e9 || y0 < -1e9 || y1 > 1e9) {
            x0 = fmax(x0, -1e9);
            y0 = fmax(y0, -1e9);
            x1 = fmin(x1, 1e9);
            y1 = fmin(y1, 1e9);
        }
        r = (fdk_rect){ (int)floor(x0), (int)floor(y0),
                        (int)ceil(x1) - (int)floor(x0),
                        (int)ceil(y1) - (int)floor(y0) };
    } else {
        r = (fdk_rect){ 0, 0, cv->w, cv->h };
    }
    /* clip to the device clip rectangle and the buffer */
    int left = cv->clip_x < 0 ? 0 : cv->clip_x;
    int top = cv->clip_y < 0 ? 0 : cv->clip_y;
    int right = cv->clip_x + cv->clip_w, bottom = cv->clip_y + cv->clip_h;
    if (right > cv->w)
        right = cv->w;
    if (bottom > cv->h)
        bottom = cv->h;
    if (r.x < left) {
        r.w -= left - r.x;
        r.x = left;
    }
    if (r.y < top) {
        r.h -= top - r.y;
        r.y = top;
    }
    if (r.x + r.w > right)
        r.w = right - r.x;
    if (r.y + r.h > bottom)
        r.h = bottom - r.y;
    if (r.w <= 0 || r.h <= 0)
        r = (fdk_rect){ 0, 0, 0, 0 };
    if (r.w <= 0 || r.h <= 0)
        r = (fdk_rect){ 0, 0, 0, 0 };
    if ((uint64_t)r.w * (uint64_t)r.h > (uint64_t)SIZE_MAX / 16) {
        fdk__set_error("push_layer: layer %dx%d is too large", r.w, r.h);
        return false;
    }
    /* an empty layer still owns a buffer so that nothing inside it can
     * reach the parent (a 1-pixel dummy with a zero clip) */
    size_t count = r.w && r.h ? (size_t)r.w * r.h : 1;
    fdk_color *pixels = take_buffer(&cv->layer_cache[0], &cv->layer_cache_bytes[0], count * sizeof *pixels);
    if (!pixels) {
        fdk__set_error("push_layer: out of memory for %dx%d", r.w, r.h);
        return false;
    }
    uint16_t *deep = NULL;
    fdk_color *view = NULL;
    if (cv->deep) {
        deep = take_buffer(&cv->layer_cache[1], &cv->layer_cache_bytes[1], count * 4 * sizeof *deep);
        view = take_buffer(&cv->layer_cache[2], &cv->layer_cache_bytes[2], count * sizeof *view);
        if (!deep || !view) {
            free(pixels);
            free(deep);
            free(view);
            fdk__set_error("push_layer: out of memory for %dx%d", r.w, r.h);
            return false;
        }
    }
    struct fdk_layer *l = &cv->layers[cv->layer_n++];
    memset(l, 0, sizeof *l);
    l->pixels = pixels;
    l->deep = deep;
    l->view = view;
    l->x = r.x;
    l->y = r.y;
    l->w = r.w;
    l->h = r.h;
    l->parent_pixels = cv->pixels;
    l->parent_deep = cv->deep;
    l->parent_view = cv->view;
    l->p_vdmg_n = cv->vdmg_n;
    l->p_vdmg_all = cv->vdmg_all;
    memcpy(l->p_vdmg, cv->vdmg, sizeof l->p_vdmg);
    l->parent_stride = cv->stride;
    l->parent_w = cv->w;
    l->parent_h = cv->h;
    l->clip_x = cv->clip_x;
    l->clip_y = cv->clip_y;
    l->clip_w = cv->clip_w;
    l->clip_h = cv->clip_h;
    l->ctm = cv->ctm;
    l->blend = cv->blend;
    l->opacity = cv->opacity;
    l->clip_groups = fdk__clip_depth(cv);
    l->saves = cv->saved_n;
    l->dmg_all = cv->dmg_all;
    l->dmg_n = cv->dmg_n;
    memcpy(l->dmg, cv->dmg, sizeof l->dmg);
    /* drawing continues in the layer: the same device coordinates
     * (the transform moves the origin), a fresh clip, default
     * compositing and a clean damage list */
    cv->pixels = pixels;
    cv->deep = deep;
    cv->view = view;
    cv->vdmg_n = 0;
    cv->vdmg_all = false;
    cv->stride = (size_t)r.w * 4;
    cv->w = r.w;
    cv->h = r.h;
    cv->clip_x = cv->clip_y = 0;
    cv->clip_w = r.w;
    cv->clip_h = r.h;
    cv->ctm = fdk_matrix_multiply(fdk_matrix_translation(-(double)r.x, -(double)r.y), cv->ctm);
    cv->blend = FDK_BLEND_SOURCE_OVER;
    cv->opacity = 1;
    cv->dmg_all = false;
    cv->dmg_n = 0;
    return true;
}

/* the mask factor (0..1) for pixel (px, py) of the parent buffer. The
 * mask's origin is a user point mapped through the parent transform at
 * pop; the mask itself is neither rotated nor scaled. */
static double mask_factor(const fdk_composite *how, const fdk_matrix *ctm,
                          int px, int py)
{
    if (!how || !how->mask || !how->mask->pixels)
        return 1;
    const fdk_image *m = how->mask;
    double ox = how->mask_x, oy = how->mask_y;
    if (isfinite(ox) && isfinite(oy))
        fdk__matrix_map(ctm, &ox, &oy);
    else {
        ox = 0;
        oy = 0;
    }
    int mx = px - (int)lround(ox), my = py - (int)lround(oy);
    if (mx < 0 || my < 0 || mx >= m->w || my >= m->h)
        return 0;
    fdk_color c = m->pixels[(size_t)my * m->w + mx];
    if (how->mask_kind == FDK_MASK_LUMINOSITY) {
        double l = (.3 * fdk_color_r(c) + .59 * fdk_color_g(c) +
                    .11 * fdk_color_b(c)) / 255.;
        return l * fdk_color_a(c) / 255.;
    }
    return fdk_color_a(c) / 255.;
}

bool fdk_canvas_pop_layer_ex(fdk_canvas *cv, const fdk_composite *how)
{
    if (!cv || !cv->layer_n) {
        if (cv)
            fdk__set_error("pop_layer: no layer to pop");
        return false;
    }
    if (cv->rec && how) {
        fdk_rec_item it;
        memset(&it, 0, sizeof it);
        it.u.comp = *how;
        (void)fdk__record(cv, FDK_REC_POP_LAYER_EX, &it);
    }
    struct fdk_layer *l = &cv->layers[cv->layer_n - 1];
    if (fdk__clip_depth(cv) > l->clip_groups) {
        fdk__set_error("pop_layer: a clip group opened inside the layer "
                       "is still open");
        return false;
    }
    /* saves and layers nest: every save opened inside the layer is
     * closed before the pop, and none from before it was closed inside */
    if (cv->saved_n != l->saves) {
        fdk__set_error(cv->saved_n > l->saves
                           ? "pop_layer: a saved state opened inside the "
                             "layer is still open"
                           : "pop_layer: a saved state from before the layer "
                             "was restored inside it");
        return false;
    }
    fdk_composite defaults = { FDK_BLEND_SOURCE_OVER, 1, NULL, FDK_MASK_ALPHA, 0, 0 };
    if (!how) {
        defaults.blend = (fdk_blend_mode)cv->blend;
        defaults.opacity = cv->opacity;
        how = &defaults;
    }
    fdk_blend_mode mode = fdk_blend_mode_is_valid(how->blend) ? how->blend
                                                             : FDK_BLEND_SOURCE_OVER;
    double opacity = isfinite(how->opacity) ? how->opacity : 1;
    opacity = opacity < 0 ? 0 : opacity > 1 ? 1 : opacity;
    /* where nothing is drawn (a transparent layer pixel, or one the
     * opacity or a mask excludes) the pixel keeps its backdrop only
     * under the operators that say so; the others still write */
    bool keeps = fdk__transparent_source_keeps_backdrop(mode);
    /* Under the operators that keep the backdrop where the layer is
     * transparent, only the layer's damaged pixels can change: the pop
     * walks their bounding box (the whole layer otherwise, and when
     * everything in it is damaged) */
    int x0 = 0, y0 = 0, x1 = l->w, y1 = l->h;
    if (keeps && !cv->dmg_all) {
        x0 = l->w;
        y0 = l->h;
        x1 = y1 = 0;
        for (int i = 0; i < cv->dmg_n; i++) {
            fdk_rect d = cv->dmg[i];
            if (d.x < x0) x0 = d.x;
            if (d.y < y0) y0 = d.y;
            if (d.x + d.w > x1) x1 = d.x + d.w;
            if (d.y + d.h > y1) y1 = d.y + d.h;
        }
        if (x1 > l->w) x1 = l->w;
        if (y1 > l->h) y1 = l->h;
    }
    if (l->pixels && x0 < x1 && y0 < y1) {
        size_t prow = l->parent_stride / 4;
        bool image_mask = how->mask && how->mask->pixels;
        /* Source-over at a constant opacity below 1, without masks:
         * for an opaque layer pixel over an opaque backdrop the
         * source alpha (the opacity), the backdrop factor and the
         * result alpha of fdk__composite are the same for every pixel,
         * so they are computed once; the per-pixel arithmetic is the
         * general formula's, operation for operation, and the result
         * is identical. */
        bool uniform = mode == FDK_BLEND_SOURCE_OVER && opacity < 1 && !image_mask &&
                       !l->mask;
        double as_u = opacity, fb_u = 1 - as_u, ao_u = as_u * 1 + 1 * fb_u;
        bool unit_alpha = uniform && ao_u == 1.0;
        /* as * (c / 255) and fb * (c / 255) for every channel value:
         * the products the general formula forms per pixel, computed
         * once (the same IEEE operations, so the same values) */
        double pre_s[256], pre_d[256];
        if (uniform)
            for (int c = 0; c < 256; c++) {
                pre_s[c] = as_u * over255[c];
                pre_d[c] = fb_u * over255[c];
            }
        if (cv->deep) {
            /* the 16-bit layer over the 16-bit parent, the same way */
            uint16_t *parent = l->parent_deep;
            bool plain = mode == FDK_BLEND_SOURCE_OVER && opacity >= 1;
            for (int y = y0; y < y1; y++) {
                uint16_t *dst = parent + ((size_t)(l->y + y) * l->parent_w + l->x + x0) * 4;
                const uint16_t *src = l->deep + ((size_t)y * l->w + x0) * 4;
                for (int x = x0; x < x1; x++, dst += 4, src += 4) {
                    if (!src[3] && keeps)
                        continue;
                    double op = opacity;
                    if (image_mask)
                        op *= mask_factor(how, &l->ctm, l->x + x, l->y + y);
                    if (l->mask)
                        op *= l->mask[(size_t)y * l->w + x] / 255.;
                    if (!(op > 0) && keeps)
                        continue;
                    if (plain && op >= 1 && src[3] == 65535) {
                        dst[0] = src[0];
                        dst[1] = src[1];
                        dst[2] = src[2];
                        dst[3] = src[3];
                        continue;
                    }
                    fdk__deep_composite16(mode, op, dst, src[0], src[1], src[2], src[3]);
                }
            }
        } else
        for (int y = y0; y < y1; y++) {
            fdk_color *dst = l->parent_pixels + (size_t)(l->y + y) * prow + l->x;
            const fdk_color *src = l->pixels + (size_t)y * l->w;
            for (int x = x0; x < x1; x++) {
                fdk_color s = src[x];
                if (!fdk_color_a(s) && keeps)
                    continue;
                double op = opacity;
                if (image_mask)
                    op *= mask_factor(how, &l->ctm, l->x + x, l->y + y);
                if (l->mask)
                    op *= l->mask[(size_t)y * l->w + x] / 255.;
                if (!(op > 0) && keeps)
                    continue;
                fdk_color d = dst[x];
                if (uniform && fdk_color_a(s) == 255 && fdk_color_a(d) == 255) {
                    /* sc.a is 255/255 * opacity = opacity, dc.a is 1:
                     * as, fb and ao are the hoisted values */
                    double r = pre_s[fdk_color_r(s)] + pre_d[fdk_color_r(d)];
                    double g = pre_s[fdk_color_g(s)] + pre_d[fdk_color_g(d)];
                    double b = pre_s[fdk_color_b(s)] + pre_d[fdk_color_b(d)];
                    if (!unit_alpha) {
                        r /= ao_u;
                        g /= ao_u;
                        b /= ao_u;
                    }
                    dst[x] = FDK_RGBA(unit(r), unit(g), unit(b), unit(ao_u));
                } else {
                    dst[x] = fdk__composite(mode, op, d, s);
                }
            }
        }
    }
    /* the parent continues where it stopped */
    cv->pixels = l->parent_pixels;
    cv->stride = l->parent_stride;
    cv->w = l->parent_w;
    cv->h = l->parent_h;
    cv->clip_x = l->clip_x;
    cv->clip_y = l->clip_y;
    cv->clip_w = l->clip_w;
    cv->clip_h = l->clip_h;
    cv->ctm = l->ctm;
    cv->blend = l->blend;
    cv->opacity = l->opacity;
    cv->dmg_all = l->dmg_all;
    cv->dmg_n = l->dmg_n;
    memcpy(cv->dmg, l->dmg, sizeof cv->dmg);
    if (cv->deep) {
        /* the parent's buffer and view again; the view is out of date
         * where the layer was composited */
        cv->deep = l->parent_deep;
        cv->view = l->parent_view;
        cv->vdmg_n = l->p_vdmg_n;
        cv->vdmg_all = l->p_vdmg_all;
        memcpy(cv->vdmg, l->p_vdmg, sizeof cv->vdmg);
        if (l->w > 0)
            fdk__deep_view_dirty(cv, l->x, l->y, l->w, l->h);
        keep_buffer(&cv->layer_cache[1], &cv->layer_cache_bytes[1], l->deep,
                    (size_t)l->w * l->h * 4 * sizeof(uint16_t));
        keep_buffer(&cv->layer_cache[2], &cv->layer_cache_bytes[2], l->view, (size_t)l->w * l->h * sizeof(fdk_color));
    }
    keep_buffer(&cv->layer_cache[0], &cv->layer_cache_bytes[0], l->pixels,
                l->w && l->h ? (size_t)l->w * l->h * sizeof(fdk_color) : sizeof(fdk_color));
    free(l->mask);
    cv->layer_n--;
    if (l->w > 0)
        fdk__canvas_damage(cv, l->x, l->y, l->w, l->h);
    return true;
}

bool fdk_canvas_pop_layer(fdk_canvas *cv)
{
    FDK_REC(cv, FDK_REC_POP_LAYER, i, 0);
    return fdk_canvas_pop_layer_ex(cv, NULL);
}

int fdk_canvas_layer_depth(const fdk_canvas *cv)
{
    return cv ? cv->layer_n : 0;
}

bool fdk_canvas_push_mask(fdk_canvas *cv, const fdk_path *path,
                          fdk_fill_rule rule)
{
    (void)fdk__record_path(cv, FDK_REC_PUSH_MASK, path, rule, NULL, 0);
    if (!cv || !path || fdk_path_command_count(path) == 0 ||
        (rule != FDK_FILL_NONZERO && rule != FDK_FILL_EVEN_ODD)) {
        fdk__set_error("push_mask: invalid argument");
        return false;
    }
    int depth = cv->layer_n;
    if (!fdk_canvas_push_layer(cv, 0, 0, 0, 0))
        return false;
    struct fdk_layer *l = &cv->layers[depth];
    if (l->w > 0) {
        /* the coverage renders in the layer's own coordinates: its
         * transform already maps user space onto the layer buffer */
        uint8_t *mask = calloc((size_t)l->w * l->h, 1);
        int area[4] = { 0, 0, l->w, l->h };
        if (mask)
            fdk__path_alpha(cv, path, rule, area, mask);
        l->mask = mask;
        if (!mask) {
            fdk_canvas_pop_layer(cv);
            fdk__set_error("push_mask: out of memory");
            return false;
        }
    }
    return true;
}

bool fdk_canvas_pop_mask(fdk_canvas *cv)
{
    FDK_REC(cv, FDK_REC_POP_MASK, i, 0);
    return fdk_canvas_pop_layer(cv);
}

/* free every open layer and restore the root buffer (resize, destroy) */
void fdk__layers_abandon(fdk_canvas *cv)
{
    if (!cv->layer_n)
        return;
    struct fdk_layer *root = &cv->layers[0];
    for (int i = 0; i < cv->layer_n; i++) {
        free(cv->layers[i].pixels);
        free(cv->layers[i].mask);
        free(cv->layers[i].deep);
        free(cv->layers[i].view);
    }
    cv->layer_n = 0;
    cv->pixels = root->parent_pixels;
    if (root->parent_deep) {
        cv->deep = root->parent_deep;
        cv->view = root->parent_view;
        cv->vdmg_n = 0;
        cv->vdmg_all = true;
    }
    cv->stride = root->parent_stride;
    cv->w = root->parent_w;
    cv->h = root->parent_h;
    cv->ctm = root->ctm;
    cv->dmg_all = true;
    cv->dmg_n = 0;
}

void fdk__layers_free(fdk_canvas *cv)
{
    fdk__layers_abandon(cv);
    free(cv->layers);
    cv->layers = NULL;
    cv->layer_n = cv->layer_cap = 0;
    for (int i = 0; i < 3; i++) {
        free(cv->layer_cache[i]);
        cv->layer_cache[i] = NULL;
        cv->layer_cache_bytes[i] = 0;
    }
}

/* The buffers of a popped layer are kept for the next one. A push takes
 * a kept buffer when it is large enough (zeroed as a fresh one would
 * be); a buffer larger than what is kept replaces it. */
static void *take_buffer(void **cache, size_t *cache_bytes, size_t bytes)
{
    if (*cache && *cache_bytes >= bytes) {
        void *p = *cache;
        *cache = NULL;
        *cache_bytes = 0;
        memset(p, 0, bytes);
        return p;
    }
    return calloc(1, bytes ? bytes : 1);
}

static void keep_buffer(void **cache, size_t *cache_bytes, void *p, size_t bytes)
{
    if (!p)
        return;
    if (*cache && *cache_bytes >= bytes) {
        free(p);
        return;
    }
    free(*cache);
    *cache = p;
    *cache_bytes = bytes;
}

/* --------------------------------------------------------------- blur */

/* Three separable box passes over four premultiplied channels held as
 * floats (two planes of four floats per pixel: the sliding sums
 * ping-pong), zero outside the buffer. `radius` is the total support
 * radius in pixels. */
static void blur_planes(float *data, float *tmp, int w, int h, int radius)
{
    for (int j = 0; j < 3; j++) {
        int r = (radius + j) / 3;
        if (!r)
            continue;
        /* rows */
        for (int y = 0; y < h; y++)
            for (int k = 0; k < 4; k++) {
                float *row = data + 4 * (size_t)y * w + k;
                float *out = tmp + 4 * (size_t)y * w + k;
                double sum = 0;
                for (int t = -r; t <= r; t++)
                    sum += t >= 0 && t < w ? row[4 * t] : 0;
                for (int x = 0; x < w; x++) {
                    out[4 * x] = (float)(sum / (2 * r + 1));
                    int add = x + r + 1, sub = x - r;
                    if (add < w)
                        sum += row[4 * add];
                    if (sub >= 0)
                        sum -= row[4 * sub];
                }
            }
        /* columns */
        for (int x = 0; x < w; x++)
            for (int k = 0; k < 4; k++) {
                float *out = data + 4 * (size_t)x + k;
                double sum = 0;
                for (int t = -r; t <= r; t++)
                    sum += t >= 0 && t < h ? tmp[4 * ((size_t)t * w + x) + k] : 0;
                for (int y = 0; y < h; y++) {
                    out[4 * (size_t)y * w] = (float)(sum / (2 * r + 1));
                    int add = y + r + 1, sub = y - r;
                    if (add < h)
                        sum += tmp[4 * ((size_t)add * w + x) + k];
                    if (sub >= 0)
                        sum -= tmp[4 * ((size_t)sub * w + x) + k];
                }
            }
    }
}

/* The blur over straight 8-bit pixels: premultiplied into the planes,
 * blurred, divided back out. */
static bool blur_argb(fdk_color *pixels, int w, int h, int radius)
{
    size_t n = (size_t)w * h;
    float *data = fdk__mem_alloc(n, 8 * sizeof(float));
    float *tmp = data ? data + 4 * n : NULL;
    if (!data)
        return false;
    for (size_t i = 0; i < n; i++) {
        fdk_color c = pixels[i];
        double a = fdk_color_a(c) / 255.;
        data[4 * i] = (float)(fdk_color_r(c) * a);
        data[4 * i + 1] = (float)(fdk_color_g(c) * a);
        data[4 * i + 2] = (float)(fdk_color_b(c) * a);
        data[4 * i + 3] = (float)fdk_color_a(c);
    }
    blur_planes(data, tmp, w, h, radius);
    for (size_t i = 0; i < n; i++) {
        double a = data[4 * i + 3];
        if (a < .5) {
            pixels[i] = 0;
            continue;
        }
        unsigned a255 = (unsigned)(a + .5);
        unsigned r = (unsigned)(data[4 * i] * 255 / a + .5);
        unsigned g = (unsigned)(data[4 * i + 1] * 255 / a + .5);
        unsigned b = (unsigned)(data[4 * i + 2] * 255 / a + .5);
        pixels[i] = FDK_RGBA(r > 255 ? 255 : r, g > 255 ? 255 : g,
                             b > 255 ? 255 : b, a255);
    }
    free(data);
    return true;
}

/* The blur over 16-bit samples (straight R, G, B, A), at their depth. */
static bool blur_rgba16(uint16_t *pixels, int w, int h, int radius)
{
    size_t n = (size_t)w * h;
    float *data = fdk__mem_alloc(n, 8 * sizeof(float));
    float *tmp = data ? data + 4 * n : NULL;
    if (!data)
        return false;
    for (size_t i = 0; i < n; i++) {
        const uint16_t *c = pixels + 4 * i;
        double a = c[3] / 65535.;
        data[4 * i] = (float)(c[0] / 65535. * a);
        data[4 * i + 1] = (float)(c[1] / 65535. * a);
        data[4 * i + 2] = (float)(c[2] / 65535. * a);
        data[4 * i + 3] = (float)a;
    }
    blur_planes(data, tmp, w, h, radius);
    for (size_t i = 0; i < n; i++) {
        double a = data[4 * i + 3];
        uint16_t *p = pixels + 4 * i;
        if (a < .5 / 65535.) {
            p[0] = p[1] = p[2] = p[3] = 0;
            continue;
        }
        unsigned a16 = (unsigned)(a * 65535 + .5);
        for (int k = 0; k < 3; k++) {
            double v = data[4 * i + k] / a * 65535 + .5;
            p[k] = (uint16_t)(v > 65535 ? 65535 : v);
        }
        p[3] = (uint16_t)a16;
    }
    free(data);
    return true;
}

bool fdk_image_blur(fdk_image *img, int radius)
{
    if (!img || !img->pixels || img->w <= 0 || img->h <= 0 || radius < 0 ||
        radius > 128) {
        if (img)
            fdk__set_error("image_blur: radius %d is not within [0, 128]",
                           radius);
        return false;
    }
    if (!radius)
        return true;
    return blur_argb(img->pixels, img->w, img->h, radius);
}

bool fdk_canvas_blur(fdk_canvas *cv, int x, int y, int w, int h, int radius)
{
    if (!cv || !cv->pixels) {
        if (cv)
            fdk__set_error("canvas_blur: canvas is NULL");
        return false;
    }
    if (radius < 0 || radius > 128) {
        fdk__set_error("canvas_blur: radius %d is not within [0, 128]", radius);
        return false;
    }
    if (w <= 0 || h <= 0) {
        x = 0;
        y = 0;
        w = cv->w;
        h = cv->h;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > cv->w)
        w = cv->w - x;
    if (y + h > cv->h)
        h = cv->h - y;
    if (w <= 0 || h <= 0)
        return true;
    if (!radius) {
        fdk__canvas_damage(cv, x, y, w, h);
        return true;
    }
    if (cv->deep) {
        /* the 16-bit samples blur at their depth: the whole buffer like
         * an image, or a region with its border copied in and only the
         * region written back */
        bool ok;
        if (x == 0 && y == 0 && w == cv->w && h == cv->h) {
            ok = blur_rgba16(cv->deep, w, h, radius);
        } else {
            int ex = x - radius < 0 ? 0 : x - radius;
            int ey = y - radius < 0 ? 0 : y - radius;
            int ex1 = x + w + radius > cv->w ? cv->w : x + w + radius;
            int ey1 = y + h + radius > cv->h ? cv->h : y + h + radius;
            int ew = ex1 - ex, eh = ey1 - ey;
            uint16_t *region = fdk__mem_alloc((size_t)ew * eh, 4 * sizeof *region);
            ok = region != NULL;
            if (ok) {
                for (int yy = 0; yy < eh; yy++)
                    memcpy(region + (size_t)yy * ew * 4,
                           cv->deep + ((size_t)(ey + yy) * cv->w + ex) * 4,
                           (size_t)ew * 4 * sizeof *region);
                ok = blur_rgba16(region, ew, eh, radius);
                if (ok)
                    for (int yy = 0; yy < h; yy++)
                        memcpy(cv->deep + ((size_t)(y + yy) * cv->w + x) * 4,
                               region + ((size_t)(yy + y - ey) * ew + (x - ex)) * 4,
                               (size_t)w * 4 * sizeof *region);
                free(region);
            }
        }
        if (!ok) {
            fdk__set_error("canvas_blur: out of memory");
            return false;
        }
        cv->vdmg_all = true;
        cv->vdmg_n = 0;
        fdk__canvas_damage(cv, x, y, w, h);
        return true;
    }
    if (x == 0 && y == 0 && w == cv->w && h == cv->h) {
        /* the whole buffer (the canvas or the current layer) blurs with
         * zero outside it, like an image */
        return blur_argb(cv->pixels + 0, w, h, radius)
                   ? (fdk__canvas_damage(cv, x, y, w, h), true)
                   : (fdk__set_error("canvas_blur: out of memory"), false);
    }
    /* a region of a larger buffer keeps its border: the pixels around
     * the region (as far as they exist) are copied in, blurred with it
     * and only the region is written back */
    int ex = x - radius < 0 ? 0 : x - radius;
    int ey = y - radius < 0 ? 0 : y - radius;
    int ex1 = x + w + radius > cv->w ? cv->w : x + w + radius;
    int ey1 = y + h + radius > cv->h ? cv->h : y + h + radius;
    int ew = ex1 - ex, eh = ey1 - ey;
    fdk_color *region = fdk__mem_alloc((size_t)ew * eh, sizeof *region);
    if (!region) {
        fdk__set_error("canvas_blur: out of memory");
        return false;
    }
    size_t row = cv->stride / 4;
    for (int yy = 0; yy < eh; yy++)
        memcpy(region + (size_t)yy * ew,
               cv->pixels + (size_t)(ey + yy) * row + ex,
               (size_t)ew * sizeof *region);
    bool ok = blur_argb(region, ew, eh, radius);
    if (ok)
        for (int yy = 0; yy < h; yy++)
            memcpy(cv->pixels + (size_t)(y + yy) * row + x,
                   region + (size_t)(yy + y - ey) * ew + (x - ex),
                   (size_t)w * sizeof *region);
    free(region);
    if (!ok) {
        fdk__set_error("canvas_blur: out of memory");
        return false;
    }
    fdk__canvas_damage(cv, x, y, w, h);
    return true;
}
