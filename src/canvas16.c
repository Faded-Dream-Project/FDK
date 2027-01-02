/*
 * canvas16.c — canvases with 16 bits per channel.
 *
 * An 8-bit canvas stores its pixels as fdk_color. A 16-bit canvas
 * (fdk_canvas_create16) keeps R, G, B and A as 16-bit samples, straight
 * alpha, and composites everything at that depth. The rasterizers work
 * in 8 bits: on a 16-bit canvas they draw every primitive into a
 * transparent 8-bit scratch buffer with the canvas's blend mode and
 * opacity withheld from them, so what a primitive leaves behind is its
 * source alone. The damage mark that ends the primitive promotes the
 * scratch into the 16-bit buffer — the formulas of composite.c in
 * double precision, stored at 16 bits — and clears the scratch again.
 * So the precision is kept where an 8-bit canvas loses it: in the
 * backdrop. A translucent fill over a 16-bit backdrop keeps the
 * backdrop's low bits, a hundred layers at low opacity accumulate
 * without rounding to 8 bits each time, and a picture with 16-bit
 * samples (fdk_canvas_draw_image16) composites straight onto the
 * 16-bit buffer, unquantized.
 *
 * Layers of a 16-bit canvas have 16-bit buffers of their own and
 * composite at pop in 16 bits with the mask and opacity of the pop; the
 * blur runs over the 16-bit samples; the sources stay what they are
 * (an 8-bit fill or gradient is an 8-bit source; text is 8-bit).
 *
 * fdk_canvas_pixels() keeps its meaning for applications: on a 16-bit
 * canvas it returns an 8-bit view of the 16-bit buffer (each sample
 * rounded to v / 257) refreshed for the rectangles changed since it was
 * last read. The view is a copy: writes to it do not reach the canvas
 * (fdk_canvas_pixels16 returns the storage itself). A 16-bit canvas is
 * for offscreen rendering; a window's canvas is 8-bit, and the 8-bit
 * view or a 16-bit picture drawn through fdk_canvas_draw_image16 is what
 * an application shows of a 16-bit composition.
 */
#include "fdk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* What a rasterizer leaves where it writes a transparent source under
 * an operator whose result for "nothing drawn" is not the backdrop
 * (clear, source, source-in, ...): the 8-bit pixel of a transparent
 * colour is 0, which is also the untouched scratch, so composite.c
 * writes this mark instead and the promotion applies the operator to a
 * transparent source there. No rasterizer can produce it otherwise: it
 * has alpha 0, and a blend onto the transparent scratch with a source
 * of alpha above 0 yields a pixel of alpha above 0. */
#define DEEP_CLEAR 0x00000001u

/* ------------------------------------------------------------- buffers */

/* the three buffers of a 16-bit canvas or layer: the samples (w * h
 * pixels of 4 samples), the scratch the rasterizers draw into (zeroed)
 * and the 8-bit view; all zeroed, so the view starts in step with the
 * samples */
static int deep_buffers(int w, int h, uint16_t **deep, fdk_color **scratch,
                        fdk_color **view)
{
    size_t n = (size_t)w * (size_t)h;
    *deep = calloc(n ? n : 1, 4 * sizeof **deep);
    *scratch = calloc(n ? n : 1, sizeof **scratch);
    *view = calloc(n ? n : 1, sizeof **view);
    if (!*deep || !*scratch || !*view) {
        free(*deep);
        free(*scratch);
        free(*view);
        *deep = NULL;
        *scratch = NULL;
        *view = NULL;
        fdk__set_error("canvas: out of memory for a 16-bit %dx%d buffer", w, h);
        return -1;
    }
    return 0;
}

/* the 8-bit view of a pixel: each sample rounded to v / 257; an alpha
 * that rounds to 0 makes the pixel 0, as an 8-bit pixel of alpha 0 has
 * no colour of its own (the blur leaves such faint pixels behind) */
static fdk_color deep8(const uint16_t *s)
{
    if (s[3] < 128)
        return 0;
    return FDK_RGBA((s[0] + 128) / 257, (s[1] + 128) / 257, (s[2] + 128) / 257,
                    (s[3] + 128) / 257);
}

/* mark the view out of date over a rectangle of the current buffer */
void fdk__deep_view_dirty(fdk_canvas *cv, int x, int y, int w, int h)
{
    if (cv->vdmg_all)
        return;
    if (x <= 0 && y <= 0 && x + w >= cv->w && y + h >= cv->h) {
        cv->vdmg_all = true;
        cv->vdmg_n = 0;
        return;
    }
    if (cv->vdmg_n < (int)(sizeof cv->vdmg / sizeof cv->vdmg[0])) {
        cv->vdmg[cv->vdmg_n++] = (fdk_rect){ x, y, w, h };
        return;
    }
    cv->vdmg_all = true;
    cv->vdmg_n = 0;
}

static void refresh_view(fdk_canvas *cv)
{
    size_t row = cv->stride / 4;
    bool native = cv->view_native;
    fdk_color_space space = (fdk_color_space)cv->cspace;
    if (cv->vdmg_all) {
        for (size_t i = 0; i < row * (size_t)cv->h; i++) {
            const uint16_t *s = cv->deep + 4 * i;
            if (native)
                cv->view[i] = deep8(s);
            else
                fdk__color_space_to_srgb8(space, s, &cv->view[i]);
        }
    } else {
        for (int r = 0; r < cv->vdmg_n; r++) {
            fdk_rect d = cv->vdmg[r];
            for (int y = d.y; y < d.y + d.h; y++) {
                fdk_color *v = cv->view + (size_t)y * row + d.x;
                const uint16_t *s = cv->deep + ((size_t)y * cv->w + d.x) * 4;
                for (int x = 0; x < d.w; x++)
                    if (native)
                        v[x] = deep8(s + 4 * x);
                    else
                        fdk__color_space_to_srgb8(space, s + 4 * x, &v[x]);
            }
        }
    }
    cv->vdmg_all = false;
    cv->vdmg_n = 0;
}

/* the copy of the samples in the kind asked for; a canvas in sRGB has
 * one kind only, so the two never fight over the buffer */
static fdk_color *canvas_view(fdk_canvas *cv, bool native)
{
    if (!cv || !cv->pixels)
        return NULL;
    if (!cv->deep)
        return cv->pixels;
    if (cv->view_native != native && cv->cspace != FDK_COLOR_SRGB)
        cv->vdmg_all = true; /* the other kind: everything again */
    cv->view_native = native;
    if (cv->vdmg_all || cv->vdmg_n)
        refresh_view(cv);
    return cv->view;
}

fdk_color *fdk__canvas_view(fdk_canvas *cv)
{
    return canvas_view(cv, false);
}

fdk_color *fdk__canvas_view_native(fdk_canvas *cv)
{
    return canvas_view(cv, true);
}

/* the buffers of a fresh or resized 16-bit canvas (the layers are gone
 * by now; cv->deep is the root's). The samples that still fit are kept,
 * row by row; the scratch starts clean and the view is refreshed whole */
int fdk__deep_alloc(fdk_canvas *cv, int w, int h)
{
    uint16_t *deep;
    fdk_color *scratch, *view;
    if (deep_buffers(w, h, &deep, &scratch, &view) != 0)
        return -1;
    if (cv->deep && cv->w > 0 && cv->h > 0) {
        int cw = w < cv->w ? w : cv->w, ch = h < cv->h ? h : cv->h;
        for (int y = 0; y < ch; y++)
            memcpy(deep + (size_t)y * w * 4, cv->deep + (size_t)y * cv->w * 4,
                   (size_t)cw * 4 * sizeof *deep);
    }
    free(cv->deep);
    free(cv->pixels);
    free(cv->view);
    cv->deep = deep;
    cv->pixels = scratch;
    cv->view = view;
    cv->w = w;
    cv->h = h;
    cv->stride = (size_t)w * 4;
    cv->vdmg_all = true;
    cv->vdmg_n = 0;
    return 0;
}

/* the 16-bit buffer and the 8-bit view of a layer (its scratch is
 * allocated by the layer itself, with the rest of its state) */
int fdk__deep_layer_buffers(int w, int h, uint16_t **deep, fdk_color **view)
{
    fdk_color *scratch;
    if (deep_buffers(w, h, deep, &scratch, view) != 0)
        return -1;
    free(scratch);
    return 0;
}

void fdk__deep_free(fdk_canvas *cv)
{
    free(cv->deep);
    free(cv->view);
    cv->deep = NULL;
    cv->view = NULL;
    cv->vdmg_all = false;
    cv->vdmg_n = 0;
}

/* ------------------------------------------------------------ promotion */

/* an 8-bit sRGB source composited onto samples of the canvas's space: the
 * samples of the colour in that space (colorspace.c) go through the
 * 16-bit formula; in sRGB the 8-bit formula is the same value */
static void deep_source(fdk_canvas *cv, fdk_blend_mode mode, double opacity,
                        uint16_t dst[4], fdk_color c)
{
    if (cv->cspace == FDK_COLOR_SRGB) {
        fdk__deep_composite8(mode, opacity, dst, c);
        return;
    }
    uint16_t s[4];
    fdk__color_srgb8_to_space((fdk_color_space)cv->cspace, c, s);
    fdk__deep_composite16(mode, opacity, dst, s[0], s[1], s[2], s[3]);
}

/* The primitive that just marked (x, y, w, h) — or everything, for w or
 * h <= 0 — drew its source into the scratch. Composite it into the
 * 16-bit buffer with the canvas's blend mode and opacity, pixel by
 * pixel, and clear the scratch. An untouched scratch pixel (0) is a
 * pixel the primitive did not write: it keeps its backdrop under every
 * operator. A pixel of alpha 255 under plain source-over is the source
 * itself. */
void fdk__deep_promote(fdk_canvas *cv, int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) {
        x = 0;
        y = 0;
        w = cv->w;
        h = cv->h;
    }
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > cv->w ? cv->w : x + w;
    int y1 = y + h > cv->h ? cv->h : y + h;
    if (x0 >= x1 || y0 >= y1)
        return;
    fdk_color *scratch = cv->pixels;
    uint16_t *deep = cv->deep;
    fdk_blend_mode mode = (fdk_blend_mode)cv->blend;
    double opacity = cv->opacity;
    bool keeps = fdk__transparent_source_keeps_backdrop(mode);
    bool plain = mode == FDK_BLEND_SOURCE_OVER && opacity >= 1;
    bool nothing = !(opacity > 0) && keeps; /* nothing reaches the backdrop */
    size_t row = cv->stride / 4;
    bool any = false;
    bool wide = cv->cspace != FDK_COLOR_SRGB;
    for (int yy = y0; yy < y1; yy++) {
        fdk_color *s = scratch + (size_t)yy * row;
        uint16_t *d = deep + (size_t)yy * cv->w * 4;
        for (int xx = x0; xx < x1; xx++) {
            fdk_color c = s[xx];
            if (!c)
                continue;
            s[xx] = 0;
            if (c == DEEP_CLEAR) {
                if (keeps || nothing)
                    continue;
                any = true;
                fdk__deep_composite8(mode, opacity, d + 4 * xx, 0);
                continue;
            }
            if (nothing)
                continue;
            any = true;
            uint16_t *p = d + 4 * xx;
            if (plain && (c >> 24) == 255) {
                if (wide)
                    fdk__color_srgb8_to_space((fdk_color_space)cv->cspace, c, p);
                else {
                    p[0] = (uint16_t)(((c >> 16) & 255) * 257);
                    p[1] = (uint16_t)(((c >> 8) & 255) * 257);
                    p[2] = (uint16_t)((c & 255) * 257);
                    p[3] = 65535;
                }
                continue;
            }
            deep_source(cv, mode, opacity, p, c);
        }
    }
    if (any)
        fdk__deep_view_dirty(cv, x0, y0, x1 - x0, y1 - y0);
}

/* fdk_canvas_clear on a 16-bit canvas: the whole buffer takes the
 * colour, as the 8-bit clear blends it over every pixel (plain
 * source-over, whatever the canvas's operator: a clear is a clear) */
void fdk__deep_clear(fdk_canvas *cv, fdk_color color)
{
    size_t n = (size_t)cv->w * (size_t)cv->h;
    if (fdk_color_a(color) == 255) {
        uint16_t s[4] = { (uint16_t)(fdk_color_r(color) * 257),
                          (uint16_t)(fdk_color_g(color) * 257),
                          (uint16_t)(fdk_color_b(color) * 257), 65535 };
        if (cv->cspace != FDK_COLOR_SRGB)
            fdk__color_srgb8_to_space((fdk_color_space)cv->cspace, color, s);
        for (size_t i = 0; i < n; i++)
            memcpy(cv->deep + 4 * i, s, sizeof s);
    } else {
        for (size_t i = 0; i < n; i++)
            deep_source(cv, FDK_BLEND_SOURCE_OVER, 1, cv->deep + 4 * i, color);
    }
    memset(cv->pixels, 0, n * sizeof *cv->pixels);
    cv->vdmg_all = true;
    cv->vdmg_n = 0;
}

/* ---------------------------------------------------------- the LCD text */

/* Subpixel (LCD) text onto the 16-bit buffer: the coverage is one per
 * channel (ar, ag, ab: 0..255), so the source has no single alpha and
 * the scratch cannot hold it. Each channel blends on its own, as
 * fdk__canvas_draw_glyph_lcd's blend does over an opaque pixel; over a
 * translucent backdrop the premultiplied form of that blend is
 * evaluated in double precision. Under an operator other than
 * source-over, or an opacity below 1, the source is the colour
 * pre-blended per channel with the 8-bit view of the backdrop under
 * the average coverage, as the 8-bit rasterizer does, and goes through
 * the operator. */
void fdk__deep_lcd(fdk_canvas *cv, int x, int y, uint32_t r, uint32_t g,
                   uint32_t b, unsigned ar, unsigned ag, unsigned ab)
{
    uint16_t *p = cv->deep + ((size_t)y * cv->w + x) * 4;
    fdk_blend_mode mode = (fdk_blend_mode)cv->blend;
    if (mode != FDK_BLEND_SOURCE_OVER || cv->opacity < 1) {
        fdk_color d8 = deep8(p);
        unsigned a = (ar + ag + ab) / 3;
        fdk_color src = FDK_RGBA((r * ar + (255u - ar) * fdk_color_r(d8) + 127u) / 255u,
                                 (g * ag + (255u - ag) * fdk_color_g(d8) + 127u) / 255u,
                                 (b * ab + (255u - ab) * fdk_color_b(d8) + 127u) / 255u,
                                 a);
        deep_source(cv, mode, cv->opacity, p, src);
        return;
    }
    double da = p[3] / 65535.;
    double cr = r / 255., cg = g / 255., cb = b / 255.;
    if (cv->cspace != FDK_COLOR_SRGB) {
        /* the text colour in the canvas's space */
        fdk_color c = FDK_RGBA(r, g, b, 255);
        uint16_t s[4];
        fdk__color_srgb8_to_space((fdk_color_space)cv->cspace, c, s);
        cr = s[0] / 65535.;
        cg = s[1] / 65535.;
        cb = s[2] / 65535.;
    }
    double qr = cr * ar + (p[0] / 65535.) * da * (255 - ar);
    double qg = cg * ag + (p[1] / 65535.) * da * (255 - ag);
    double qb = cb * ab + (p[2] / 65535.) * da * (255 - ab);
    unsigned amax = ar > ag ? ar : ag;
    if (ab > amax)
        amax = ab;
    double oa = (amax + da * (255 - amax)) / 255.;
    p[0] = oa > 0 ? fdk__unit16(qr / 255. / oa) : 0;
    p[1] = oa > 0 ? fdk__unit16(qg / 255. / oa) : 0;
    p[2] = oa > 0 ? fdk__unit16(qb / 255. / oa) : 0;
    p[3] = fdk__unit16(oa);
}

/* ------------------------------------------------- gradients and shadows */

/* A gradient's or a shadow's edge on a 16-bit canvas: the colour, of
 * weight alpha * amount, blends onto the pixel in linear light — the
 * blend of the 8-bit gradient (effects.c's over), evaluated on the
 * samples at 16 bits instead of through the 8-bit tables, in the
 * canvas's space (an sRGB source colour is converted first). Under an
 * operator other than source-over, or an opacity below 1, the straight
 * source goes into the scratch and the promotion applies the operator,
 * as the 8-bit gradient composites its source under those states. */
void fdk__deep_gradient_edge(fdk_canvas *cv, int x, int y, fdk_color color,
                             double amount)
{
    size_t i = (size_t)y * cv->w + x;
    uint16_t *p = cv->deep + 4 * i;
    double a = fdk_color_a(color) / 255. * amount;
    if (cv->blend != FDK_BLEND_SOURCE_OVER || cv->opacity < 1) {
        unsigned al = (unsigned)(a * 255 + .5);
        fdk_color src = (color & 0xffffffu) | ((uint32_t)al << 24);
        cv->pixels[i] = fdk__composite_pixel(cv, cv->pixels[i], src);
        return;
    }
    double da = p[3] / 65535.;
    double oa = a + da * (1 - a);
    if (oa <= 0) {
        p[0] = p[1] = p[2] = p[3] = 0;
        return;
    }
    unsigned ch[3] = { fdk_color_r(color), fdk_color_g(color),
                       fdk_color_b(color) };
    if (cv->cspace != FDK_COLOR_SRGB) {
        uint16_t s[4];
        fdk__color_srgb8_to_space((fdk_color_space)cv->cspace, color, s);
        for (int k = 0; k < 3; k++)
            ch[k] = s[k];
    }
    for (int k = 0; k < 3; k++) {
        double v = fdk__color_decode16((fdk_color_space)cv->cspace, ch[k] / (cv->cspace == FDK_COLOR_SRGB ? 255. : 65535.)) * a +
                   fdk__color_decode16((fdk_color_space)cv->cspace, p[k] / 65535.) * da * (1 - a);
        p[k] = (uint16_t)fdk__unit16(fdk__color_encode16((fdk_color_space)cv->cspace, v / oa));
    }
    p[3] = (uint16_t)fdk__unit16(oa);
}

/* --------------------------------------------------------------- public */

fdk_canvas *fdk_canvas_create16(int width, int height)
{
    if (width < 1 || height < 1 || width > 32768 || height > 32768) {
        fdk__set_error("fdk_canvas_create16: bad size %dx%d", width, height);
        return NULL;
    }
    fdk_canvas *cv = calloc(1, sizeof(*cv));
    if (!cv) {
        fdk__set_error("fdk_canvas_create16: out of memory");
        return NULL;
    }
    cv->deep16 = true;
    if (fdk__canvas_alloc(cv, width, height) != 0) {
        free(cv);
        return NULL;
    }
    return cv;
}

fdk_canvas *fdk_canvas_create16_space(int width, int height, fdk_color_space space)
{
    if (space <= FDK_COLOR_SRGB || space >= FDK_COLOR_COUNT) {
        if (space == FDK_COLOR_SRGB)
            return fdk_canvas_create16(width, height);
        fdk__set_error("fdk_canvas_create16_space: unknown colour space %d", (int)space);
        return NULL;
    }
    fdk_canvas *cv = fdk_canvas_create16(width, height);
    if (cv)
        cv->cspace = (int)space;
    return cv;
}

fdk_color_space fdk_canvas_get_color_space(const fdk_canvas *cv)
{
    return cv && cv->cspace > 0 && cv->cspace < FDK_COLOR_COUNT
               ? (fdk_color_space)cv->cspace : FDK_COLOR_SRGB;
}

int fdk_canvas_get_depth(const fdk_canvas *cv)
{
    return cv && cv->deep16 ? FDK_CANVAS_16 : FDK_CANVAS_8;
}

uint16_t *fdk_canvas_pixels16(fdk_canvas *cv)
{
    return cv && cv->deep ? cv->deep : NULL;
}

int fdk_canvas_to_image16(fdk_canvas *cv, fdk_image16 *out)
{
    if (!cv || !cv->deep || !out) {
        fdk__set_error("fdk_canvas_to_image16: %s",
                       cv && !cv->deep ? "the canvas stores 8 bits per channel"
                                       : "bad argument");
        return -1;
    }
    size_t n = (size_t)cv->w * (size_t)cv->h;
    uint16_t *pixels = malloc(n * 4 * sizeof *pixels);
    if (!pixels) {
        fdk__set_error("fdk_canvas_to_image16: out of memory");
        return -1;
    }
    memcpy(pixels, cv->deep, n * 4 * sizeof *pixels);
    out->w = cv->w;
    out->h = cv->h;
    out->pixels = pixels;
    return 0;
}

int fdk_canvas_save_png16(fdk_canvas *cv, const char *path)
{
    if (!cv || !cv->deep || !path) {
        fdk__set_error("fdk_canvas_save_png16: %s",
                       cv && !cv->deep ? "the canvas stores 8 bits per channel"
                                       : "bad argument");
        return -1;
    }
    fdk_image16 img = { cv->w, cv->h, cv->deep };
    return fdk_image16_save_png(&img, path);
}
