/*
 * FDK — CPU 2D renderer. Pure C over an ARGB8888 buffer: no system
 * graphics calls, no SIMD yet (Phase 5), correct alpha blending first.
 */
#include "fdk_internal.h"
#include "fdk_font.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ canvas */

fdk_canvas *fdk_canvas_create(int width, int height)
{
    if (width < 1 || height < 1 || width > 32768 || height > 32768) {
        fdk__set_error("fdk_canvas_create: bad size %dx%d", width, height);
        return NULL;
    }
    fdk_canvas *cv = calloc(1, sizeof(*cv));
    if (!cv) {
        fdk__set_error("fdk_canvas_create: out of memory");
        return NULL;
    }
    if (fdk__canvas_alloc(cv, width, height) != 0) {
        free(cv);
        return NULL;
    }
    return cv;
}

void fdk_canvas_destroy(fdk_canvas *cv)
{
    if (!cv)
        return;
    fdk__canvas_free(cv);
    free(cv);
}

int fdk__canvas_alloc(fdk_canvas *cv, int w, int h)
{
    size_t stride = (size_t)w * 4;
    if ((size_t)w > SIZE_MAX / 4 || (size_t)h > SIZE_MAX / stride) {
        fdk__set_error("canvas: %dx%d too large", w, h);
        return -1;
    }
    if (cv->deep16) {
        /* the 16-bit buffers (canvas16.c): the samples, the scratch and
         * the view; the overflow check covers the samples (8 bytes a
         * pixel) */
        if ((size_t)w > SIZE_MAX / 8 || (size_t)h > SIZE_MAX / ((size_t)w * 8)) {
            fdk__set_error("canvas: %dx%d too large", w, h);
            return -1;
        }
        fdk__effects_free(cv);
        fdk__layers_abandon(cv);
        fdk__canvas_state_free(cv);
        cv->blend = FDK_BLEND_SOURCE_OVER;
        cv->opacity = 1;
        if (fdk__deep_alloc(cv, w, h) != 0)
            return -1;
        cv->clip_x = 0;
        cv->clip_y = 0;
        cv->clip_w = w;
        cv->clip_h = h;
        cv->dmg_all = true;
        cv->dmg_n = 0;
        return 0;
    }
    size_t bytes = stride * (size_t)h;
    /* A resize must not reinterpret the old rows with the new stride:
     * realloc preserves the byte block, so every row after the first
     * would shift and the whole picture would shear. Copy the rows
     * that still fit into a fresh buffer instead (row by row, old and
     * new strides differ); the rest starts black and everything is
     * marked damaged so the next present repairs the window. */
    fdk_color *old = cv->pixels;
    int old_w = cv->w, old_h = cv->h;
    size_t old_stride = cv->stride;
    fdk_color *pixels = bytes ? calloc(1, bytes) : NULL;
    if (!pixels && bytes) {
        fdk__set_error("canvas: out of memory for %dx%d", w, h);
        return -1; /* old buffer stays valid */
    }
    if (old && old_w > 0 && old_h > 0) {
        int cw = w < old_w ? w : old_w;
        int ch = h < old_h ? h : old_h;
        for (int y = 0; y < ch; y++)
            memcpy((uint8_t *)pixels + (size_t)y * stride,
                   (uint8_t *)old + (size_t)y * old_stride,
                   (size_t)cw * 4);
    }
    fdk__effects_free(cv);
    fdk__layers_abandon(cv);
    fdk__canvas_state_free(cv);
    cv->blend = FDK_BLEND_SOURCE_OVER;
    cv->opacity = 1;
    free(old);
    cv->pixels = pixels;
    cv->w = w;
    cv->h = h;
    cv->stride = stride;
    cv->clip_x = 0;
    cv->clip_y = 0;
    cv->clip_w = w;
    cv->clip_h = h;
    cv->dmg_all = true; /* a fresh or resized buffer: everything goes */
    cv->dmg_n = 0;
    return 0;
}

void fdk__canvas_free(fdk_canvas *cv)
{
    fdk__effects_free(cv);
    fdk__layers_free(cv);
    fdk__canvas_state_free(cv);
    fdk__deep_free(cv);
    free(cv->pixels);
    cv->pixels = NULL;
    cv->w = cv->h = 0;
    cv->stride = 0;
}

int fdk_canvas_width(const fdk_canvas *cv) { return cv ? cv->w : 0; }
int fdk_canvas_height(const fdk_canvas *cv) { return cv ? cv->h : 0; }
size_t fdk_canvas_stride(const fdk_canvas *cv) { return cv ? cv->stride / 4 : 0; }
fdk_color *fdk_canvas_pixels(fdk_canvas *cv) { return fdk__canvas_view(cv); }

/* ---------------------------------------------------------------- blending */

/* Divide by 255 with rounding: (x + 127) / 255 in fixed point. */
#define FDK_DIV255(x) (((x) + 127u) / 255u)

fdk_color fdk__blend_pixel(fdk_color dst, fdk_color src)
{
    uint32_t sa = fdk_color_a(src);
    if (sa == 255)
        return src;
    if (sa == 0)
        return dst;
    uint32_t ia = 255u - sa;
    uint32_t da = fdk_color_a(dst);
    /* Opaque destinations stay opaque. The inner division cancels
     * exactly and the outer one becomes a constant divisor. */
    if (da == 255) {
        uint32_t r = FDK_DIV255(fdk_color_r(src) * sa + fdk_color_r(dst) * ia);
        uint32_t g = FDK_DIV255(fdk_color_g(src) * sa + fdk_color_g(dst) * ia);
        uint32_t b = FDK_DIV255(fdk_color_b(src) * sa + fdk_color_b(dst) * ia);
        return FDK_RGB(r, g, b);
    }
    uint32_t oa = sa + FDK_DIV255(da * ia);
    if (oa == 0)
        return 0;
    /* non-premultiplied "source over": out = (s*sa + d*da*ia/255) / oa,
     * final division rounded */
    uint32_t r = (fdk_color_r(src) * sa + FDK_DIV255(fdk_color_r(dst) * da * ia) + oa / 2) / oa;
    uint32_t g = (fdk_color_g(src) * sa + FDK_DIV255(fdk_color_g(dst) * da * ia) + oa / 2) / oa;
    uint32_t b = (fdk_color_b(src) * sa + FDK_DIV255(fdk_color_b(dst) * da * ia) + oa / 2) / oa;
    return FDK_RGBA(r, g, b, oa);
}

/* the glyph box ∩ clip rect ∩ canvas; false when that is empty */
static bool glyph_clip(const fdk_canvas *cv, int gx, int gy, int w, int h,
                       int64_t *x0, int64_t *y0, int64_t *x1, int64_t *y1)
{
    *x0 = cv->clip_x;
    *y0 = cv->clip_y;
    *x1 = (int64_t)cv->clip_x + cv->clip_w;
    *y1 = (int64_t)cv->clip_y + cv->clip_h;
    if (*x0 < 0)
        *x0 = 0;
    if (*y0 < 0)
        *y0 = 0;
    if (*x1 > cv->w)
        *x1 = cv->w;
    if (*y1 > cv->h)
        *y1 = cv->h;
    if (gx > *x0)
        *x0 = gx;
    if (gy > *y0)
        *y0 = gy;
    if ((int64_t)gx + w < *x1)
        *x1 = (int64_t)gx + w;
    if ((int64_t)gy + h < *y1)
        *y1 = (int64_t)gy + h;
    return *x0 < *x1 && *y0 < *y1;
}

void fdk__canvas_draw_glyph(fdk_canvas *cv, int gx, int gy, const uint8_t *a8,
                            int w, int h, fdk_color color,
                            const uint8_t *lut)
{
    if (!cv || !cv->pixels || !a8 || w <= 0 || h <= 0)
        return;
    int64_t x0, y0, x1, y1;
    if (!glyph_clip(cv, gx, gy, w, h, &x0, &y0, &x1, &y1))
        return;
    uint32_t r = fdk_color_r(color), g = fdk_color_g(color),
             b = fdk_color_b(color);
    uint32_t ca = fdk_color_a(color);
    bool compositing = fdk__compositing(cv);
    size_t row = cv->stride / 4;
    for (int64_t y = y0; y < y1; y++) {
        const uint8_t *src = a8 + (size_t)(y - gy) * (size_t)w + (size_t)(x0 - gx);
        fdk_color *d = cv->pixels + (size_t)y * row + (size_t)x0;
        for (int64_t x = x0; x < x1; x++, src++, d++) {
            unsigned a = lut[*src];
            if (a == 0)
                continue;
            unsigned a2 = ca < 255 ? (a * ca + 127u) / 255u : a;
            *d = a2 == 255u && !compositing
                     ? color
                     : fdk__composite_pixel(cv, *d, FDK_RGBA(r, g, b, a2));
        }
    }
    fdk__canvas_damage(cv, (int)x0, (int)y0, (int)(x1 - x0),
                       (int)(y1 - y0));
}

/* source-over with a coverage of its own per channel. Over an opaque
 * pixel each channel blends on its own; otherwise the result is built
 * premultiplied (its alpha is the largest of the three channel alphas) and
 * divided back out, as fdk__blend_pixel does with one coverage. */
static fdk_color blend_lcd(fdk_color dst, uint32_t r, uint32_t g, uint32_t b,
                           unsigned ar, unsigned ag, unsigned ab)
{
    uint32_t da = fdk_color_a(dst);
    uint32_t dr = fdk_color_r(dst), dg = fdk_color_g(dst),
             db = fdk_color_b(dst);
    if (da == 255) {
        return FDK_RGBA((r * ar + (255u - ar) * dr + 127u) / 255u,
                        (g * ag + (255u - ag) * dg + 127u) / 255u,
                        (b * ab + (255u - ab) * db + 127u) / 255u, 255);
    }
    uint32_t pr = FDK_DIV255(dr * da), pg = FDK_DIV255(dg * da),
             pb = FDK_DIV255(db * da);
    uint32_t qr = (r * ar + pr * (255u - ar) + 127u) / 255u;
    uint32_t qg = (g * ag + pg * (255u - ag) + 127u) / 255u;
    uint32_t qb = (b * ab + pb * (255u - ab) + 127u) / 255u;
    uint32_t oar = ar + FDK_DIV255(da * (255u - ar));
    uint32_t oag = ag + FDK_DIV255(da * (255u - ag));
    uint32_t oab = ab + FDK_DIV255(da * (255u - ab));
    uint32_t oa = oar > oag ? oar : oag;
    if (oab > oa)
        oa = oab;
    if (oa == 0)
        return 0;
    uint32_t or_ = (qr * 255u + oa / 2) / oa;
    uint32_t og = (qg * 255u + oa / 2) / oa;
    uint32_t ob = (qb * 255u + oa / 2) / oa;
    return FDK_RGBA(or_ > 255u ? 255u : or_, og > 255u ? 255u : og,
                    ob > 255u ? 255u : ob, oa);
}

void fdk__canvas_draw_glyph_lcd(fdk_canvas *cv, int gx, int gy,
                                const uint8_t *rgb, int w, int h,
                                fdk_color color, const uint8_t *lut)
{
    if (!cv || !cv->pixels || !rgb || w <= 0 || h <= 0)
        return;
    int64_t x0, y0, x1, y1;
    if (!glyph_clip(cv, gx, gy, w, h, &x0, &y0, &x1, &y1))
        return;
    uint32_t r = fdk_color_r(color), g = fdk_color_g(color),
             b = fdk_color_b(color);
    uint32_t ca = fdk_color_a(color);
    bool compositing = fdk__compositing(cv);
    size_t row = cv->stride / 4;
    for (int64_t y = y0; y < y1; y++) {
        const uint8_t *src = rgb +
            ((size_t)(y - gy) * (size_t)w + (size_t)(x0 - gx)) * 3;
        fdk_color *d = cv->pixels + (size_t)y * row + (size_t)x0;
        for (int64_t x = x0; x < x1; x++, src += 3, d++) {
            unsigned ar = lut[src[0]], ag = lut[src[1]], ab = lut[src[2]];
            if (!(ar | ag | ab))
                continue;
            if (ca < 255) {
                ar = (ar * ca + 127u) / 255u;
                ag = (ag * ca + 127u) / 255u;
                ab = (ab * ca + 127u) / 255u;
            }
            if (cv->deep) {
                /* per-channel coverage has no single alpha: onto the
                 * 16-bit samples directly (canvas16.c) */
                fdk__deep_lcd(cv, (int)x, (int)y, r, g, b, ar, ag, ab);
                continue;
            }
            if ((ar & ag & ab) == 255u && !compositing)
                *d = color;
            else if (compositing)
                *d = fdk__composite_pixel(cv, *d, FDK_RGBA(
                    (r * ar + (255u - ar) * fdk_color_r(*d) + 127u) / 255u,
                    (g * ag + (255u - ag) * fdk_color_g(*d) + 127u) / 255u,
                    (b * ab + (255u - ab) * fdk_color_b(*d) + 127u) / 255u,
                    (ar + ag + ab) / 3));
            else
                *d = blend_lcd(*d, r, g, b, ar, ag, ab);
        }
    }
    if (cv->deep)
        fdk__deep_view_dirty(cv, (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0));
    fdk__canvas_damage(cv, (int)x0, (int)y0, (int)(x1 - x0),
                       (int)(y1 - y0));
}

static inline void plot(fdk_canvas *cv, int x, int y, fdk_color c)
{
    if (x < cv->clip_x || y < cv->clip_y ||
        x >= cv->clip_x + cv->clip_w || y >= cv->clip_y + cv->clip_h ||
        x >= cv->w || y >= cv->h)
        return;
    size_t row = cv->stride / 4;
    fdk_color *d = &cv->pixels[(size_t)y * row + (size_t)x];
    *d = (c >> 24) == 255 && !fdk__compositing(cv)
             ? c
             : fdk__composite_pixel(cv, *d, c);
}

/* -------------------------------------------------------------- damage --- */

/* Mark a rectangle damaged (clipped to the canvas; w or h <= 0 marks
 * everything). Overlapping rectangles merge; the list caps at 64 and
 * then collapses into its bounding box (the common worst case — text
 * glyph boxes — merges heavily anyway). */
void fdk__canvas_damage(fdk_canvas *cv, int x, int y, int w, int h)
{
    if (!cv)
        return;
    if (cv->deep)
        fdk__deep_promote(cv, x, y, w, h); /* the primitive's source, into the samples */
    if (w <= 0 || h <= 0 || cv->dmg_all) {
        cv->dmg_all = true;
        cv->dmg_n = 0;
        return;
    }
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > cv->w ? cv->w : x + w;
    int y1 = y + h > cv->h ? cv->h : y + h;
    if (x0 >= x1 || y0 >= y1)
        return;
    if (x0 <= 0 && y0 <= 0 && x1 >= cv->w && y1 >= cv->h) {
        cv->dmg_all = true;
        cv->dmg_n = 0;
        return;
    }

    /* merge into any rectangle that OVERLAPS this one (strict: the CSD
     * border ring is four touching-but-not-overlapping strips — merging
     * by adjacency would collapse their union's bounding box into the
     * whole canvas every frame) */
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < cv->dmg_n; i++) {
            fdk_rect *r = &cv->dmg[i];
            if (x0 < r->x + r->w && r->x < x1 &&
                y0 < r->y + r->h && r->y < y1) {
                int nx0 = r->x < x0 ? r->x : x0;
                int ny0 = r->y < y0 ? r->y : y0;
                int nx1 = r->x + r->w > x1 ? r->x + r->w : x1;
                int ny1 = r->y + r->h > y1 ? r->y + r->h : y1;
                x0 = nx0;
                y0 = ny0;
                x1 = nx1;
                y1 = ny1;
                /* remove i and re-scan (the grown rect may hit more) */
                cv->dmg[i] = cv->dmg[--cv->dmg_n];
                merged = true;
                break;
            }
        }
    }
    if (cv->dmg_n >= (int)(sizeof(cv->dmg) / sizeof(cv->dmg[0]))) {
        /* the cap: everything collapses into one bounding box */
        int bx0 = x0, by0 = y0, bx1 = x1, by1 = y1;
        for (int i = 0; i < cv->dmg_n; i++) {
            fdk_rect *r = &cv->dmg[i];
            if (r->x < bx0)
                bx0 = r->x;
            if (r->y < by0)
                by0 = r->y;
            if (r->x + r->w > bx1)
                bx1 = r->x + r->w;
            if (r->y + r->h > by1)
                by1 = r->y + r->h;
        }
        cv->dmg[0] = (fdk_rect){ bx0, by0, bx1 - bx0, by1 - by0 };
        cv->dmg_n = 1;
        return;
    }
    cv->dmg[cv->dmg_n++] = (fdk_rect){ x0, y0, x1 - x0, y1 - y0 };
}

int fdk__canvas_take_damage(fdk_canvas *cv, fdk_rect *out, int cap)
{
    if (!cv)
        return 0;
    int n;
    if (cv->dmg_all) {
        if (cap > 0)
            out[0] = (fdk_rect){ 0, 0, cv->w, cv->h };
        n = cap > 0 ? 1 : 0;
    } else {
        n = cv->dmg_n < cap ? cv->dmg_n : cap;
        for (int i = 0; i < n; i++)
            out[i] = cv->dmg[i];
    }
    cv->dmg_n = 0;
    cv->dmg_all = false;
    return n;
}

void fdk_canvas_invalidate(fdk_canvas *cv, int x, int y, int w, int h)
{
    fdk__canvas_damage(cv, x, y, w, h);
}

int fdk_canvas_damage_count(const fdk_canvas *cv)
{
    if (!cv)
        return 0;
    return cv->dmg_all ? 1 : cv->dmg_n;
}

void fdk_canvas_damage_rect(const fdk_canvas *cv, int index, int *x, int *y,
                            int *w, int *h)
{
    if (!cv || index < 0 || index >= (cv->dmg_all ? 1 : cv->dmg_n)) {
        if (x)
            *x = 0;
        if (y)
            *y = 0;
        if (w)
            *w = 0;
        if (h)
            *h = 0;
        return;
    }
    fdk_rect r = cv->dmg_all ? (fdk_rect){ 0, 0, cv->w, cv->h }
                             : cv->dmg[index];
    if (x)
        *x = r.x;
    if (y)
        *y = r.y;
    if (w)
        *w = r.w;
    if (h)
        *h = r.h;
}

/* -------------------------------------------------------------- primitives */

void fdk_canvas_clear(fdk_canvas *cv, fdk_color color)
{
    FDK_REC(cv, FDK_REC_CLEAR, color, color);
    if (!cv || !cv->pixels)
        return;
    if (cv->deep) {
        fdk__deep_clear(cv, color);
        cv->dmg_all = true;
        cv->dmg_n = 0;
        return;
    }
    size_t n = cv->stride / 4 * (size_t)cv->h;
    if (fdk_color_a(color) == 255 && !fdk__compositing(cv)) {
        fdk__fill_span(cv->pixels, color, (int)n);
    } else {
        for (size_t i = 0; i < n; i++)
            cv->pixels[i] = fdk__blend_pixel(cv->pixels[i], color);
    }
    cv->dmg_all = true;
    cv->dmg_n = 0;
}

/* the direct path: device coordinates, an identity or already-shifted
 * transform (the public entry points shift, then call these) */
static inline void fill_rect_direct(fdk_canvas *cv, int x, int y, int w, int h,
                                    fdk_color color)
{
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < cv->clip_x) x0 = cv->clip_x;
    if (y0 < cv->clip_y) y0 = cv->clip_y;
    if (x1 > cv->clip_x + cv->clip_w) x1 = cv->clip_x + cv->clip_w;
    if (y1 > cv->clip_y + cv->clip_h) y1 = cv->clip_y + cv->clip_h;
    if (x1 > cv->w) x1 = cv->w;
    if (y1 > cv->h) y1 = cv->h;
    if (x0 >= x1 || y0 >= y1)
        return;

    size_t row = cv->stride / 4;
    bool opaque = fdk_color_a(color) == 255 && !fdk__compositing(cv);
    for (int yy = y0; yy < y1; yy++) {
        fdk_color *line = cv->pixels + (size_t)yy * row + (size_t)x0;
        size_t n = (size_t)(x1 - x0);
        if (opaque) {
            fdk__fill_span(line, color, (int)n);
        } else {
            for (size_t i = 0; i < n; i++)
                line[i] = fdk__composite_pixel(cv, line[i], color);
        }
    }
    fdk__canvas_damage(cv, x0, y0, x1 - x0, y1 - y0);
}

/* the shape helpers record themselves; their parts (a path fill under a
 * transform) are not recorded again (record.c) */
static void fill_rect_body(fdk_canvas *cv, int x, int y, int w, int h, fdk_color color);
static void draw_rect_body(fdk_canvas *cv, int x, int y, int w, int h, fdk_color color);
static void draw_line_body(fdk_canvas *cv, int x0, int y0, int x1, int y1, fdk_color color);
static void draw_circle_body(fdk_canvas *cv, int cx, int cy, int r, fdk_color color);
static void fill_circle_body(fdk_canvas *cv, int cx, int cy, int r, fdk_color color);
static void stroke_line_body(fdk_canvas *cv, double x0, double y0, double x1, double y1,
                             double width, fdk_color color);

void fdk_canvas_fill_rect(fdk_canvas *cv, int x, int y, int w, int h,
                          fdk_color color)
{
    if (cv && cv->rec) {
        FDK_REC(cv, FDK_REC_FILL_RECT, rect, x, y, w, h, color);
        cv->rec_guard++;
    }
    fill_rect_body(cv, x, y, w, h, color);
    if (cv && cv->rec)
        cv->rec_guard--;
}


bool fdk_canvas_fill16(fdk_canvas *cv, int x, int y, int w, int h,
                       fdk_color_space from, double r, double g, double b, double a)
{
    return fdk__canvas_fill16(cv, x, y, w, h, from, r, g, b, a);
}

/* a fill given as components of a colour space (fdk_canvas_fill16): the
 * samples of the colour in the canvas's space go onto a 16-bit canvas
 * directly, under its operator; an 8-bit canvas (sRGB) or a transform
 * other than a translation takes the colour rounded to 8 bits, as a
 * record does */
bool fdk__canvas_fill16(fdk_canvas *cv, int x, int y, int w, int h,
                        fdk_color_space from, double r, double g, double b, double a)
{
    if (!cv || !cv->pixels) {
        fdk__set_error("fdk_canvas_fill16: bad canvas");
        return false;
    }
    if (from < 0 || from >= FDK_COLOR_COUNT) {
        fdk__set_error("fdk_canvas_fill16: unknown colour space %d", (int)from);
        return false;
    }
    if (isnan(a))
        a = 0.0;
    fdk_color_space space = fdk_canvas_get_color_space(cv);
    uint16_t s[4];
    fdk__color_components_to_space(from, r, g, b, a, space, s);
    /* the colour as an 8-bit sRGB fill: the record and the 8-bit paths */
    fdk_color c8;
    fdk__color_space_to_srgb8(space, s, &c8);
    if (cv->rec) {
        FDK_REC(cv, FDK_REC_FILL_RECT, rect, x, y, w, h, c8);
        cv->rec_guard++;
    }
    bool deep = cv->deep && (fdk__ctm_identity(cv) || fdk__shift_ints(cv, &x, &y));
    if (!deep) {
        fill_rect_body(cv, x, y, w, h, c8);
        if (cv->rec)
            cv->rec_guard--;
        return true;
    }
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < cv->clip_x) x0 = cv->clip_x;
    if (y0 < cv->clip_y) y0 = cv->clip_y;
    if (x1 > cv->clip_x + cv->clip_w) x1 = cv->clip_x + cv->clip_w;
    if (y1 > cv->clip_y + cv->clip_h) y1 = cv->clip_y + cv->clip_h;
    if (x1 > cv->w) x1 = cv->w;
    if (y1 > cv->h) y1 = cv->h;
    if (x0 < x1 && y0 < y1) {
        fdk__deep_promote(cv, 0, 0, 0, 0); /* what the primitives before left in the scratch */
        fdk_blend_mode mode = (fdk_blend_mode)cv->blend;
        double opacity = cv->opacity;
        bool plain = mode == FDK_BLEND_SOURCE_OVER && opacity >= 1 && s[3] == 65535;
        bool nothing = !(opacity > 0) && fdk__transparent_source_keeps_backdrop(mode);
        if (!nothing)
            for (int yy = y0; yy < y1; yy++) {
                uint16_t *line = cv->deep + ((size_t)yy * cv->w + (size_t)x0) * 4;
                for (int xx = x0; xx < x1; xx++, line += 4) {
                    if (plain) {
                        line[0] = s[0];
                        line[1] = s[1];
                        line[2] = s[2];
                        line[3] = s[3];
                    } else {
                        fdk__deep_composite16(mode, opacity, line, s[0], s[1], s[2], s[3]);
                    }
                }
            }
        fdk__deep_view_dirty(cv, x0, y0, x1 - x0, y1 - y0);
        fdk__canvas_damage(cv, x0, y0, x1 - x0, y1 - y0);
    }
    if (cv->rec)
        cv->rec_guard--;
    return true;
}


void fdk_canvas_draw_rect(fdk_canvas *cv, int x, int y, int w, int h,
                          fdk_color color)
{
    if (cv && cv->rec) {
        FDK_REC(cv, FDK_REC_DRAW_RECT, rect, x, y, w, h, color);
        cv->rec_guard++;
    }
    draw_rect_body(cv, x, y, w, h, color);
    if (cv && cv->rec)
        cv->rec_guard--;
}


void fdk_canvas_draw_line(fdk_canvas *cv, int x0, int y0, int x1, int y1,
                         fdk_color color)
{
    if (cv && cv->rec) {
        FDK_REC(cv, FDK_REC_DRAW_LINE, line, x0, y0, x1, y1, 0.0, color);
        cv->rec_guard++;
    }
    draw_line_body(cv, x0, y0, x1, y1, color);
    if (cv && cv->rec)
        cv->rec_guard--;
}


void fdk_canvas_draw_circle(fdk_canvas *cv, int cx, int cy, int r,
                            fdk_color color)
{
    if (cv && cv->rec) {
        FDK_REC(cv, FDK_REC_DRAW_CIRCLE, rect, cx, cy, r, 0, color);
        cv->rec_guard++;
    }
    draw_circle_body(cv, cx, cy, r, color);
    if (cv && cv->rec)
        cv->rec_guard--;
}


void fdk_canvas_fill_circle(fdk_canvas *cv, int cx, int cy, int r,
                            fdk_color color)
{
    if (cv && cv->rec) {
        FDK_REC(cv, FDK_REC_FILL_CIRCLE, rect, cx, cy, r, 0, color);
        cv->rec_guard++;
    }
    fill_circle_body(cv, cx, cy, r, color);
    if (cv && cv->rec)
        cv->rec_guard--;
}


void fdk_canvas_stroke_line(fdk_canvas *cv, double x0, double y0,
                            double x1, double y1, double width,
                            fdk_color color)
{
    if (cv && cv->rec) {
        FDK_REC(cv, FDK_REC_STROKE_LINE, line, x0, y0, x1, y1, width, color);
        cv->rec_guard++;
    }
    stroke_line_body(cv, x0, y0, x1, y1, width, color);
    if (cv && cv->rec)
        cv->rec_guard--;
}


static void fill_rect_body(fdk_canvas *cv, int x, int y, int w, int h,
                          fdk_color color)
{
    if (!cv || !cv->pixels || w <= 0 || h <= 0)
        return;
    if (!fdk__ctm_identity(cv) && !fdk__shift_ints(cv, &x, &y)) {
        fdk__xform_fill_rect(cv, x, y, w, h, color);
        return;
    }
    fill_rect_direct(cv, x, y, w, h, color);
}

static void line_direct(fdk_canvas *cv, int x0, int y0, int x1, int y1,
                        fdk_color color)
{
    if (y0 == y1) {
        /* Bound the inclusive endpoints before computing width, even
         * when the original coordinates span the entire int range. */
        if (y0 < 0 || y0 >= cv->h)
            return;
        int left = x0 < x1 ? x0 : x1;
        int right = x0 < x1 ? x1 : x0;
        if (left < 0) left = 0;
        if (right >= cv->w) right = cv->w - 1;
        if (right >= left)
            fill_rect_direct(cv, left, y0, right - left + 1, 1, color);
        return;
    }
    /* Bresenham, all octants (the endpoints are the box to damage) */
    int ox0 = x0, oy0 = y0, ox1 = x1, oy1 = y1;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        plot(cv, x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx)  { err += dx; y0 += sy; }
    }
    int bx0 = ox0 < ox1 ? ox0 : ox1, bx1 = ox0 < ox1 ? ox1 : ox0;
    int by0 = oy0 < oy1 ? oy0 : oy1, by1 = oy0 < oy1 ? oy1 : oy0;
    fdk__canvas_damage(cv, bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
}

static void draw_line_body(fdk_canvas *cv, int x0, int y0, int x1, int y1,
                         fdk_color color)
{
    if (!cv)
        return;
    if (!fdk__ctm_identity(cv) &&
        !(fdk__shift_ints(cv, &x0, &y0) && fdk__shift_ints(cv, &x1, &y1))) {
        fdk__xform_pixel_line(cv, x0, y0, x1, y1, color);
        return;
    }
    line_direct(cv, x0, y0, x1, y1, color);
}

static void draw_rect_body(fdk_canvas *cv, int x, int y, int w, int h,
                          fdk_color color)
{
    if (!cv || w <= 0 || h <= 0)
        return;
    if (!fdk__ctm_identity(cv) && !fdk__shift_ints(cv, &x, &y)) {
        fdk__xform_stroke_rect(cv, x, y, w, h, 1, color);
        return;
    }
    line_direct(cv, x, y, x + w - 1, y, color);
    line_direct(cv, x, y + h - 1, x + w - 1, y + h - 1, color);
    line_direct(cv, x, y, x, y + h - 1, color);
    line_direct(cv, x + w - 1, y, x + w - 1, y + h - 1, color);
}

/* ---------------------------------------------------------- vector shapes */

/* The round-capped line path uses the glyph outline rasterizer.
 * Circular and rounded box coverage is integrated in effects.c. */
#define FDK_PI 3.14159265358979323846
#define HALF_PI (FDK_PI / 2)

static const uint8_t *coverage_table(void)
{
    static uint8_t t[256];
    static bool ready;
    if (!ready) {
        for (int i = 0; i < 256; i++)
            t[i] = (uint8_t)i;
        ready = true;
    }
    return t;
}

/* the points of one closed outline in canvas coordinates, before they
 * are added to an fdk_outline in one direction or the other */
typedef struct {
    fdk_gpoint p[96];
    int n;
} shape_pts;

static void shape_put(shape_pts *s, double x, double y, bool on)
{
    if (s->n < (int)(sizeof(s->p) / sizeof(s->p[0])))
        s->p[s->n++] = (fdk_gpoint){ x, y, on };
}

/* one cubic arc of a circle from angle a0 to a1 (radians; in y-down
 * coordinates the angle turns clockwise on screen as it grows). The two
 * differ by less than a quarter turn. The arc's end point is added; its
 * start point is the previous one, or added when `first` is set. */
static void shape_arc(shape_pts *s, double cx, double cy, double r,
                      double a0, double a1, bool first)
{
    double k = 4.0 / 3.0 * tan((a1 - a0) / 4.0) * r;
    double x0 = cx + r * cos(a0), y0 = cy + r * sin(a0);
    double x1 = cx + r * cos(a1), y1 = cy + r * sin(a1);
    if (first)
        shape_put(s, x0, y0, true);
    shape_put(s, x0 - k * sin(a0), y0 + k * cos(a0), false);
    shape_put(s, x1 + k * sin(a1), y1 - k * cos(a1), false);
    shape_put(s, x1, y1, true);
}

/* add the points to an outline as a new cubic contour, forwards or
 * backwards (reversing keeps every control point between its on-curve
 * points, so the curves survive) */
static bool shape_contour(fdk_outline *o, const shape_pts *s, int dir)
{
    o->cubic = true;
    bool ok = true;
    for (int k = 0; k < s->n && ok; k++) {
        const fdk_gpoint *p = &s->p[dir > 0 ? k : s->n - 1 - k];
        ok = k == 0 ? fdk__outline_push(o, p->x, -p->y, p->on)
                    : fdk__outline_pt(o, p->x, -p->y, p->on);
    }
    return ok;
}

/* a segment of width w with round ends: the back half-circle around the
 * start, the two long sides, the front half-circle around the end */
static void shape_capsule(shape_pts *s, double x0, double y0, double x1,
                          double y1, double w)
{
    s->n = 0;
    double r = w / 2, a = atan2(y1 - y0, x1 - x0);
    shape_arc(s, x0, y0, r, a + HALF_PI, a + FDK_PI, true);
    shape_arc(s, x0, y0, r, a + FDK_PI, a + FDK_PI + HALF_PI, false);
    shape_put(s, x1 + r * cos(a - HALF_PI), y1 + r * sin(a - HALF_PI), true);
    shape_arc(s, x1, y1, r, a - HALF_PI, a, false);
    shape_arc(s, x1, y1, r, a, a + HALF_PI, false);
}

/* rasterize an outline built in canvas coordinates and blend it */
static void blend_shape(fdk_canvas *cv, fdk_outline *o, fdk_color color)
{
    fdk_glyph_bit gb;
    fdk__glyph_render(o, NULL, 1.0, 0.0, &gb);
    fdk__outline_free(o);
    if (!gb.bitmap)
        return;
    fdk__canvas_draw_glyph(cv, gb.xoff, -gb.yoff, gb.bitmap, gb.w, gb.h,
                           color, coverage_table());
    free(gb.bitmap);
}

static void fill_shape(fdk_canvas *cv, const shape_pts *s, fdk_color color)
{
    fdk_outline o = { NULL, 0, 0, false };
    if (shape_contour(&o, s, 1))
        blend_shape(cv, &o, color);
    else
        fdk__outline_free(&o);
}

static void stroke_line_body(fdk_canvas *cv, double x0, double y0,
                            double x1, double y1, double width,
                            fdk_color color)
{
    if (!cv || width <= 0)
        return;
    if (!fdk__ctm_identity(cv) &&
        !(fdk__shift_doubles(cv, &x0, &y0) && fdk__shift_doubles(cv, &x1, &y1))) {
        fdk__xform_line(cv, x0, y0, x1, y1, width, color);
        return;
    }
    shape_pts s;
    shape_capsule(&s, x0, y0, x1, y1, width);
    fill_shape(cv, &s, color);
}

/* The integer API keeps its meaning: the ring runs through the pixel
 * centres r away from (cx, cy); the disc covers every pixel whose centre
 * is at most r away. */
static void draw_circle_body(fdk_canvas *cv, int cx, int cy, int r,
                            fdk_color color)
{
    if (!cv || r < 0)
        return;
    if (r == 0) {
        if (!fdk__ctm_identity(cv) && !fdk__shift_ints(cv, &cx, &cy)) {
            fdk__xform_disc(cv, cx + .5, cy + .5, .5, color);
            return;
        }
        plot(cv, cx, cy, color);
        return;
    }
    fdk_canvas_draw_ring(cv, cx + 0.5, cy + 0.5, r, 1.0, color);
}

static void fill_circle_body(fdk_canvas *cv, int cx, int cy, int r,
                            fdk_color color)
{
    if (!cv || r < 0)
        return;
    if (r == 0) {
        if (!fdk__ctm_identity(cv) && !fdk__shift_ints(cv, &cx, &cy)) {
            fdk__xform_disc(cv, cx + .5, cy + .5, .5, color);
            return;
        }
        plot(cv, cx, cy, color);
        return;
    }
    fdk_canvas_fill_disc(cv, cx + 0.5, cy + 0.5, r + 0.5, color);
}

/* -------------------------------------------------------------------- clip */

void fdk_canvas_set_clip(fdk_canvas *cv, int x, int y, int w, int h)
{
    FDK_REC(cv, FDK_REC_SET_CLIP, rect, x, y, w, h, 0);
    if (!cv)
        return;
    if (w <= 0 || h <= 0) {
        x = y = 0;
        w = cv->w;
        h = cv->h;
    }
    int x1 = x > cv->w - w ? cv->w : x + w;
    int y1 = y > cv->h - h ? cv->h : y + h;
    cv->clip_x = x < 0 ? 0 : x > cv->w ? cv->w : x;
    cv->clip_y = y < 0 ? 0 : y > cv->h ? cv->h : y;
    cv->clip_w = x1 > cv->clip_x ? x1 - cv->clip_x : 0;
    cv->clip_h = y1 > cv->clip_y ? y1 - cv->clip_y : 0;
    if (cv->effects)
        fdk__clip_limit(cv);
}

void fdk_canvas_get_clip(fdk_canvas *cv, int *x, int *y, int *w, int *h)
{
    if (!cv)
        return;
    if (x) *x = cv->clip_x;
    if (y) *y = cv->clip_y;
    if (w) *w = cv->clip_w;
    if (h) *h = cv->clip_h;
}

/* ------------------------------------------------------------------ output */

int fdk_canvas_write_ppm(const fdk_canvas *cv, const char *path)
{
    if (!cv || !cv->pixels || !path)
        return -1;
    FILE *f = fopen(path, "wb");
    if (!f) {
        fdk__set_error("write_ppm: cannot open %s", path);
        return -1;
    }
    if (fprintf(f, "P6\n%d %d\n255\n", cv->w, cv->h) < 0)
        goto fail;
    const fdk_color *pixels = fdk__canvas_view((fdk_canvas *)cv);
    size_t row = cv->stride / 4;
    for (int y = 0; y < cv->h; y++) {
        const fdk_color *line = pixels + (size_t)y * row;
        for (int x = 0; x < cv->w; x++) {
            unsigned char rgb[3] = {
                fdk_color_r(line[x]), fdk_color_g(line[x]),
                fdk_color_b(line[x]),
            };
            if (fwrite(rgb, 1, 3, f) != 3)
                goto fail;
        }
    }
    fclose(f);
    return 0;
fail:
    fdk__set_error("write_ppm: write failed on %s", path);
    fclose(f);
    return -1;
}
