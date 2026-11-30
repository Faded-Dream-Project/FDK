/*
 * FDK — CPU 2D renderer. Pure C over an ARGB8888 buffer: no system
 * graphics calls, no SIMD yet (Phase 5), correct alpha blending first.
 */
#include "fdk_internal.h"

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
    size_t bytes = stride * (size_t)h;
    fdk_color *pixels = realloc(cv->pixels, bytes);
    if (!pixels && bytes) {
        fdk__set_error("canvas: out of memory for %dx%d", w, h);
        return -1; /* old buffer stays valid */
    }
    cv->pixels = pixels;
    cv->w = w;
    cv->h = h;
    cv->stride = stride;
    cv->clip_x = 0;
    cv->clip_y = 0;
    cv->clip_w = w;
    cv->clip_h = h;
    return 0;
}

void fdk__canvas_free(fdk_canvas *cv)
{
    free(cv->pixels);
    cv->pixels = NULL;
    cv->w = cv->h = 0;
    cv->stride = 0;
}

int fdk_canvas_width(const fdk_canvas *cv) { return cv ? cv->w : 0; }
int fdk_canvas_height(const fdk_canvas *cv) { return cv ? cv->h : 0; }
size_t fdk_canvas_stride(const fdk_canvas *cv) { return cv ? cv->stride / 4 : 0; }
fdk_color *fdk_canvas_pixels(fdk_canvas *cv) { return cv ? cv->pixels : NULL; }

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

void fdk__canvas_draw_glyph(fdk_canvas *cv, int gx, int gy, const uint8_t *a8,
                            int w, int h, fdk_color color,
                            const uint8_t *lut)
{
    if (!cv || !cv->pixels || !a8 || w <= 0 || h <= 0)
        return;
    /* the glyph box ∩ clip rect ∩ canvas */
    int64_t x0 = cv->clip_x, y0 = cv->clip_y;
    int64_t x1 = (int64_t)cv->clip_x + cv->clip_w;
    int64_t y1 = (int64_t)cv->clip_y + cv->clip_h;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > cv->w)
        x1 = cv->w;
    if (y1 > cv->h)
        y1 = cv->h;
    if (gx > x0)
        x0 = gx;
    if (gy > y0)
        y0 = gy;
    if ((int64_t)gx + w < x1)
        x1 = (int64_t)gx + w;
    if ((int64_t)gy + h < y1)
        y1 = (int64_t)gy + h;
    if (x0 >= x1 || y0 >= y1)
        return;
    uint32_t r = fdk_color_r(color), g = fdk_color_g(color),
             b = fdk_color_b(color);
    uint32_t ca = fdk_color_a(color);
    size_t row = cv->stride / 4;
    for (int64_t y = y0; y < y1; y++) {
        const uint8_t *src = a8 + (size_t)(y - gy) * (size_t)w + (size_t)(x0 - gx);
        fdk_color *d = cv->pixels + (size_t)y * row + (size_t)x0;
        for (int64_t x = x0; x < x1; x++, src++, d++) {
            unsigned a = lut[*src];
            if (a == 0)
                continue;
            unsigned a2 = ca < 255 ? (a * ca + 127u) / 255u : a;
            *d = a2 == 255u ? color
                           : fdk__blend_pixel(*d, FDK_RGBA(r, g, b, a2));
        }
    }
}

static inline void plot(fdk_canvas *cv, int x, int y, fdk_color c)
{
    if (x < cv->clip_x || y < cv->clip_y ||
        x >= cv->clip_x + cv->clip_w || y >= cv->clip_y + cv->clip_h ||
        x >= cv->w || y >= cv->h)
        return;
    size_t row = cv->stride / 4;
    cv->pixels[(size_t)y * row + (size_t)x] =
        (c >> 24) == 255 ? c : fdk__blend_pixel(cv->pixels[(size_t)y * row + (size_t)x], c);
}

/* -------------------------------------------------------------- primitives */

void fdk_canvas_clear(fdk_canvas *cv, fdk_color color)
{
    if (!cv || !cv->pixels)
        return;
    size_t n = cv->stride / 4 * (size_t)cv->h;
    if (fdk_color_a(color) == 255) {
        for (size_t i = 0; i < n; i++)
            cv->pixels[i] = color;
    } else {
        for (size_t i = 0; i < n; i++)
            cv->pixels[i] = fdk__blend_pixel(cv->pixels[i], color);
    }
}

void fdk_canvas_fill_rect(fdk_canvas *cv, int x, int y, int w, int h,
                          fdk_color color)
{
    if (!cv || !cv->pixels || w <= 0 || h <= 0)
        return;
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
    bool opaque = fdk_color_a(color) == 255;
    for (int yy = y0; yy < y1; yy++) {
        fdk_color *line = cv->pixels + (size_t)yy * row + (size_t)x0;
        size_t n = (size_t)(x1 - x0);
        if (opaque) {
            while (n--)
                *line++ = color;
        } else {
            for (size_t i = 0; i < n; i++)
                line[i] = fdk__blend_pixel(line[i], color);
        }
    }
}

void fdk_canvas_draw_rect(fdk_canvas *cv, int x, int y, int w, int h,
                          fdk_color color)
{
    if (!cv || w <= 0 || h <= 0)
        return;
    fdk_canvas_draw_line(cv, x, y, x + w - 1, y, color);
    fdk_canvas_draw_line(cv, x, y + h - 1, x + w - 1, y + h - 1, color);
    fdk_canvas_draw_line(cv, x, y, x, y + h - 1, color);
    fdk_canvas_draw_line(cv, x + w - 1, y, x + w - 1, y + h - 1, color);
}

void fdk_canvas_draw_line(fdk_canvas *cv, int x0, int y0, int x1, int y1,
                         fdk_color color)
{
    if (!cv)
        return;
    /* Bresenham, all octants */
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
}

void fdk_canvas_draw_circle(fdk_canvas *cv, int cx, int cy, int r,
                            fdk_color color)
{
    if (!cv || r < 0)
        return;
    /* midpoint circle, 8 octants */
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        plot(cv, cx + x, cy + y, color);
        plot(cv, cx - x, cy + y, color);
        plot(cv, cx + x, cy - y, color);
        plot(cv, cx - x, cy - y, color);
        plot(cv, cx + y, cy + x, color);
        plot(cv, cx - y, cy + x, color);
        plot(cv, cx + y, cy - x, color);
        plot(cv, cx - y, cy - x, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

void fdk_canvas_fill_circle(fdk_canvas *cv, int cx, int cy, int r,
                            fdk_color color)
{
    if (!cv || r < 0)
        return;
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        /* widest span: largest |dx| with dx*dx + dy*dy <= r*r */
        int dx = r;
        while (dx > 0 && dx * dx + dy * dy > r2)
            dx--;
        fdk_canvas_fill_rect(cv, cx - dx, cy + dy, dx * 2 + 1, 1, color);
    }
}

/* -------------------------------------------------------------------- clip */

void fdk_canvas_set_clip(fdk_canvas *cv, int x, int y, int w, int h)
{
    if (!cv)
        return;
    if (w <= 0 || h <= 0) {
        cv->clip_x = cv->clip_y = 0;
        cv->clip_w = cv->w;
        cv->clip_h = cv->h;
        return;
    }
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > cv->w) x1 = cv->w;
    if (y1 > cv->h) y1 = cv->h;
    cv->clip_x = x;
    cv->clip_y = y;
    cv->clip_w = x1 > x ? x1 - x : 0;
    cv->clip_h = y1 > y ? y1 - y : 0;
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
    size_t row = cv->stride / 4;
    for (int y = 0; y < cv->h; y++) {
        const fdk_color *line = cv->pixels + (size_t)y * row;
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
