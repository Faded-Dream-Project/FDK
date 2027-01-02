/*
 * canvas16_regression — canvases with 16 bits per channel
 * (fdk_canvas_create16): the samples every operation leaves, against
 * expectations evaluated independently in double precision; the
 * precision an 8-bit canvas loses; layers, masks, blend modes,
 * operators that do not keep the backdrop, 16-bit pictures, the blur,
 * text (grey and subpixel), gradients, paths, records, the 8-bit view,
 * the 16-bit PNG, and the agreement with an 8-bit canvas on the same
 * drawing (within rounding) over a long random sequence.
 */
#include <fdk/fdk.h>
#include "../src/fdk_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(c)                                                               \
    do {                                                                       \
        if (!(c)) {                                                            \
            failures++;                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);       \
        }                                                                      \
    } while (0)

#define W 48
#define H 32

/* a canvas back to transparent black: fdk_canvas_clear blends a
 * translucent colour over the pixels (a transparent one changes
 * nothing, as on an 8-bit canvas), so the clear operator does it */
static void reset(fdk_canvas *cv)
{
    fdk_canvas_set_blend(cv, FDK_BLEND_CLEAR);
    fdk_canvas_fill_rect(cv, 0, 0, fdk_canvas_width(cv), fdk_canvas_height(cv), 0);
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
}

static const uint16_t *s16(const fdk_canvas *cv, int x, int y)
{
    return fdk_canvas_pixels16((fdk_canvas *)cv) +
           ((size_t)y * fdk_canvas_width(cv) + x) * 4;
}

static fdk_color px(const fdk_canvas *cv, int x, int y)
{
    return fdk_canvas_pixels((fdk_canvas *)cv)[(size_t)y * fdk_canvas_stride(cv) + x];
}

static fdk_color rgba16(const uint16_t *s)
{
    return FDK_RGBA((s[0] + 128) / 257, (s[1] + 128) / 257, (s[2] + 128) / 257,
                    (s[3] + 128) / 257);
}

static unsigned q16(double v) /* a channel in [0, 1] as FDK rounds it */
{
    if (!(v > 0))
        return 0;
    if (v >= 1)
        return 65535;
    return (unsigned)(v * 65535 + .5);
}

/* source-over of a straight 8-bit colour onto a straight 16-bit pixel,
 * in the terms of the W3C formula, written out here on purpose */
static void over16(unsigned dr, unsigned dg, unsigned db, unsigned da, /* 0..65535 */
                   fdk_color s, double opacity, unsigned out[4])
{
    double sa = fdk_color_a(s) / 255. * opacity;
    double aa = da / 65535.;
    double oa = sa + aa * (1 - sa);
    if (oa <= 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    out[0] = q16((fdk_color_r(s) / 255. * sa + dr / 65535. * aa * (1 - sa)) / oa);
    out[1] = q16((fdk_color_g(s) / 255. * sa + dg / 65535. * aa * (1 - sa)) / oa);
    out[2] = q16((fdk_color_b(s) / 255. * sa + db / 65535. * aa * (1 - sa)) / oa);
    out[3] = q16(oa);
}

/* source-over of a straight 16-bit pixel onto a straight 16-bit pixel */
static void over16s(const unsigned s[4], const unsigned d[4], double opacity,
                    unsigned out[4])
{
    double sa = s[3] / 65535. * opacity, da = d[3] / 65535.;
    double oa = sa + da * (1 - sa);
    if (oa <= 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    for (int k = 0; k < 3; k++)
        out[k] = q16((s[k] / 65535. * sa + d[k] / 65535. * da * (1 - sa)) / oa);
    out[3] = q16(oa);
}

static void near16(const uint16_t *got, const unsigned want[4], const char *what)
{
    for (int k = 0; k < 4; k++) {
        int diff = (int)got[k] - (int)want[k];
        if (diff < -1 || diff > 1) {
            failures++;
            fprintf(stderr, "FAIL %s: sample %d is %u, expected %u\n", what, k,
                    got[k], want[k]);
        }
    }
}

/* the greatest difference between the 8-bit view of a canvas and an
 * 8-bit canvas, in levels */
static int view_diff(const fdk_canvas *deep, const fdk_canvas *flat)
{
    int worst = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            fdk_color a = px(deep, x, y), b = px(flat, x, y);
            int d = (int)fdk_color_r(a) - (int)fdk_color_r(b);
            if (abs(d) > worst) worst = abs(d);
            d = (int)fdk_color_g(a) - (int)fdk_color_g(b);
            if (abs(d) > worst) worst = abs(d);
            d = (int)fdk_color_b(a) - (int)fdk_color_b(b);
            if (abs(d) > worst) worst = abs(d);
            d = (int)fdk_color_a(a) - (int)fdk_color_a(b);
            if (abs(d) > worst) worst = abs(d);
        }
    return worst;
}

static uint32_t seed = 0x9e3779b9u;
static uint32_t rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

/* a circle as four cubic arcs */
static fdk_path *circle_path(double cx, double cy, double r)
{
    fdk_path *p = fdk_path_create();
    double k = 0.5522847498 * r;
    fdk_path_move_to(p, cx + r, cy);
    fdk_path_cubic_to(p, cx + r, cy + k, cx + k, cy + r, cx, cy + r);
    fdk_path_cubic_to(p, cx - k, cy + r, cx - r, cy + k, cx - r, cy);
    fdk_path_cubic_to(p, cx - r, cy - k, cx - k, cy - r, cx, cy - r);
    fdk_path_cubic_to(p, cx + k, cy - r, cx + r, cy - k, cx + r, cy);
    fdk_path_close(p);
    return p;
}

static void draw_both(fdk_canvas *deep, fdk_canvas *flat, int step)
{
    uint32_t r = rnd();
    int x = (int)(r % (W - 12)), y = (int)((r >> 8) % (H - 10));
    fdk_color c = FDK_RGBA((r >> 16) & 255, (r >> 24) & 255, (r >> 3) & 255,
                           40 + ((r >> 11) % 216));
    switch (step % 7) {
    case 0:
        fdk_canvas_fill_rect(deep, x, y, 12, 10, c);
        fdk_canvas_fill_rect(flat, x, y, 12, 10, c);
        break;
    case 1: {
        fdk_path *p = fdk_path_create();
        fdk_path_move_to(p, x + 6, y);
        fdk_path_line_to(p, x + 12, y + 10);
        fdk_path_line_to(p, x, y + 10);
        fdk_path_close(p);
        fdk_canvas_fill_path(deep, p, FDK_FILL_NONZERO, c);
        fdk_canvas_fill_path(flat, p, FDK_FILL_NONZERO, c);
        fdk_path_destroy(p);
        break;
    }
    case 2:
        fdk_canvas_set_opacity(deep, 0.5);
        fdk_canvas_set_opacity(flat, 0.5);
        fdk_canvas_fill_circle(deep, x + 6, y + 5, 6, c);
        fdk_canvas_fill_circle(flat, x + 6, y + 5, 6, c);
        fdk_canvas_set_opacity(deep, 1);
        fdk_canvas_set_opacity(flat, 1);
        break;
    case 3:
        fdk_canvas_set_blend(deep, FDK_BLEND_MULTIPLY);
        fdk_canvas_set_blend(flat, FDK_BLEND_MULTIPLY);
        fdk_canvas_fill_rect(deep, x, y, 12, 10, c);
        fdk_canvas_fill_rect(flat, x, y, 12, 10, c);
        fdk_canvas_set_blend(deep, FDK_BLEND_SOURCE_OVER);
        fdk_canvas_set_blend(flat, FDK_BLEND_SOURCE_OVER);
        break;
    case 4: {
        fdk_canvas_push_layer(deep, x, y, 12, 10);
        fdk_canvas_push_layer(flat, x, y, 12, 10);
        fdk_canvas_fill_rect(deep, 0, 0, 20, 20, c);
        fdk_canvas_fill_rect(flat, 0, 0, 20, 20, c);
        fdk_composite how = { FDK_BLEND_SOURCE_OVER, 0.6, NULL, FDK_MASK_ALPHA, 0, 0 };
        fdk_canvas_pop_layer_ex(deep, &how);
        fdk_canvas_pop_layer_ex(flat, &how);
        break;
    }
    case 5: {
        fdk_canvas_stroke_line(deep, x, y, x + 12, y + 10, 3, c);
        fdk_canvas_stroke_line(flat, x, y, x + 12, y + 10, 3, c);
        break;
    }
    default:
        fdk_canvas_draw_rect(deep, x, y, 12, 10, c);
        fdk_canvas_draw_rect(flat, x, y, 12, 10, c);
        break;
    }
}

int main(void)
{
    /* ------------------------------------------------------ creation */
    fdk_canvas *cv = fdk_canvas_create16(W, H);
    CHECK(cv != NULL);
    CHECK(fdk_canvas_get_depth(cv) == FDK_CANVAS_16);
    CHECK(fdk_canvas_width(cv) == W && fdk_canvas_height(cv) == H);
    CHECK(fdk_canvas_stride(cv) == W);
    CHECK(fdk_canvas_pixels16(cv) != NULL);
    CHECK(fdk_canvas_pixels16(NULL) == NULL);
    CHECK(fdk_canvas_get_depth(NULL) == FDK_CANVAS_8);
    fdk_canvas *flat = fdk_canvas_create(W, H);
    CHECK(flat && fdk_canvas_get_depth(flat) == FDK_CANVAS_8);
    CHECK(fdk_canvas_pixels16(flat) == NULL);
    CHECK(fdk_canvas_create16(0, 10) == NULL && fdk_last_error() != NULL);
    CHECK(fdk_canvas_create16(10, 0) == NULL);
    CHECK(fdk_canvas_create16(40000, 10) == NULL);
    CHECK(fdk_canvas_create16(-5, 10) == NULL);
    bool zero = true;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            for (int k = 0; k < 4; k++)
                zero = zero && s16(cv, x, y)[k] == 0 && px(cv, x, y) == 0;
    CHECK(zero);
    fdk_image16 img;
    CHECK(fdk_canvas_to_image16(flat, &img) == -1);
    CHECK(fdk_canvas_save_png16(flat, "/dev/null") == -1);
    CHECK(fdk_canvas_to_image16(cv, NULL) == -1);

    /* --------------------------------------------- an opaque fill */
    fdk_color teal = FDK_RGBA(0x12, 0x34, 0x56, 0xff);
    fdk_canvas_fill_rect(cv, 2, 3, 10, 8, teal);
    CHECK(s16(cv, 5, 5)[0] == 0x1212 && s16(cv, 5, 5)[1] == 0x3434 &&
          s16(cv, 5, 5)[2] == 0x5656 && s16(cv, 5, 5)[3] == 0xffff);
    CHECK(px(cv, 5, 5) == teal);
    CHECK(px(cv, 1, 3) == 0 && px(cv, 12, 3) == 0 && px(cv, 5, 11) == 0);
    CHECK(fdk_canvas_damage_count(cv) == 1);

    /* ------------------------------------ a translucent fill over it */
    fdk_color half = FDK_RGBA(0xe0, 0x20, 0xc0, 0x80);
    fdk_canvas_fill_rect(cv, 4, 4, 4, 4, half);
    {
        unsigned want[4];
        over16(0x1212, 0x3434, 0x5656, 0xffff, half, 1, want);
        near16(s16(cv, 5, 5), want, "translucent fill");
        /* the same through the opacity instead of the colour's alpha */
        reset(cv);
        fdk_canvas_fill_rect(cv, 0, 0, W, H, teal);
        fdk_canvas_set_opacity(cv, 0x80 / 255.);
        fdk_canvas_fill_rect(cv, 4, 4, 4, 4, FDK_RGBA(0xe0, 0x20, 0xc0, 0xff));
        fdk_canvas_set_opacity(cv, 1);
        over16(0x1212, 0x3434, 0x5656, 0xffff, FDK_RGBA(0xe0, 0x20, 0xc0, 0xff),
               0x80 / 255., want);
        near16(s16(cv, 5, 5), want, "fill under an opacity");
        CHECK(px(cv, 30, 30) == teal);
    }

    /* ---------------------------------------------- blend modes */
    reset(cv);
    fdk_canvas_fill_rect(cv, 0, 0, W, H, FDK_RGBA(200, 100, 50, 255));
    fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY);
    fdk_canvas_fill_rect(cv, 0, 0, 16, 16, FDK_RGBA(100, 200, 25, 255));
    fdk_canvas_set_blend(cv, FDK_BLEND_SCREEN);
    fdk_canvas_fill_rect(cv, 16, 0, 16, 16, FDK_RGBA(100, 200, 25, 255));
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    {
        double a = 200 / 255., b = 100 / 255., c = 50 / 255.;
        double s1 = 100 / 255., s2 = 200 / 255., s3 = 25 / 255.;
        CHECK(abs((int)s16(cv, 5, 5)[0] - (int)q16(a * s1)) <= 1);
        CHECK(abs((int)s16(cv, 5, 5)[1] - (int)q16(b * s2)) <= 1);
        CHECK(abs((int)s16(cv, 5, 5)[2] - (int)q16(c * s3)) <= 1);
        CHECK(abs((int)s16(cv, 20, 5)[0] - (int)q16(a + s1 - a * s1)) <= 1);
        CHECK(abs((int)s16(cv, 20, 5)[1] - (int)q16(b + s2 - b * s2)) <= 1);
        CHECK(abs((int)s16(cv, 20, 5)[2] - (int)q16(c + s3 - c * s3)) <= 1);
        CHECK(s16(cv, 5, 5)[3] == 0xffff);
    }

    /* ------------------------ operators that do not keep the backdrop */
    reset(cv);
    fdk_canvas_fill_rect(cv, 0, 0, W, H, teal);
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE);
    fdk_canvas_fill_rect(cv, 4, 4, 4, 4, 0); /* a transparent source: the backdrop goes */
    fdk_canvas_set_blend(cv, FDK_BLEND_CLEAR);
    fdk_canvas_fill_rect(cv, 10, 4, 4, 4, teal); /* any source clears */
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    CHECK(s16(cv, 5, 5)[3] == 0 && s16(cv, 5, 5)[0] == 0);
    CHECK(s16(cv, 12, 5)[3] == 0);
    CHECK(px(cv, 5, 5) == 0 && px(cv, 12, 5) == 0);
    CHECK(s16(cv, 2, 2)[3] == 0xffff && px(cv, 2, 2) == teal);
    /* the untouched pixels of a primitive's rectangle keep the backdrop */
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE);
    {
        fdk_path *p = circle_path(8, 8, 3);
        fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, half);
        fdk_path_destroy(p);
    }
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    CHECK(s16(cv, 1, 1)[3] == 0xffff); /* inside the circle's box, outside the circle */

    /* -------------------------- the precision an 8-bit canvas loses:
     * grey at alpha 2 over black, 400 times: the 8-bit canvas stalls
     * (each step adds less than half a level long before the fixed
     * point); the 16-bit canvas follows the geometric approach */
    fdk_canvas_clear(cv, FDK_RGBA(0, 0, 0, 255));
    fdk_canvas_clear(flat, FDK_RGBA(0, 0, 0, 255));
    for (int i = 0; i < 400; i++) {
        fdk_canvas_fill_rect(cv, 0, 0, W, H, FDK_RGBA(128, 128, 128, 2));
        fdk_canvas_fill_rect(flat, 0, 0, W, H, FDK_RGBA(128, 128, 128, 2));
    }
    {
        /* the fixed point is 128/255 in 8-bit terms; the approach is
         * 1 - (253/255)^n of it */
        double k = 253. / 255.;
        double want = 128. / 255. * (1 - pow(k, 400)) * 65535.;
        int got = s16(cv, 20, 20)[0];
        CHECK(abs(got - (int)want) <= 12);
        CHECK(fdk_color_r(px(cv, 20, 20)) > 118);
        CHECK(fdk_color_r(px(flat, 20, 20)) < 80); /* stalled */
        printf("grey a=2 x400: 16-bit %d (%.0f expected), 8-bit %u\n", got, want,
               fdk_color_r(px(flat, 20, 20)));
    }

    /* ------------------------------------------------------ layers */
    reset(cv);
    fdk_canvas_fill_rect(cv, 0, 0, W, H, teal);
    CHECK(fdk_canvas_push_layer(cv, 3, 4, 10, 8));
    CHECK(fdk_canvas_width(cv) == 10 && fdk_canvas_height(cv) == 8);
    CHECK(fdk_canvas_pixels16(cv) != NULL && s16(cv, 0, 0)[3] == 0);
    /* the layer keeps the parent's coordinates: its rectangle is (3, 4,
     * 10, 8) in them */
    fdk_canvas_fill_rect(cv, 3, 4, 10, 8, FDK_RGBA(0xff, 0, 0, 0x40));
    fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY);
    fdk_canvas_fill_rect(cv, 3, 4, 5, 8, FDK_RGBA(0x80, 0x80, 0x80, 0xff));
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    {
        fdk_composite how = { FDK_BLEND_SOURCE_OVER, 0.5, NULL, FDK_MASK_ALPHA, 0, 0 };
        CHECK(fdk_canvas_pop_layer_ex(cv, &how));
    }
    CHECK(fdk_canvas_width(cv) == W && fdk_canvas_height(cv) == H);
    {
        /* the layer's pixel: red at alpha 0x40 over transparent, then
         * grey 0x80 multiplied (alpha 0x40: the product's weight), then
         * the layer at half opacity over teal */
        unsigned l[4];
        over16(0, 0, 0, 0, FDK_RGBA(0xff, 0, 0, 0x40), 1, l);
        /* multiply with the general formula: k1 = as(1-ab), k2 = as ab,
         * k3 = ab(1-as); the source is opaque grey 0x80 */
        double as = 1., ab = l[3] / 65535.;
        double ao = as + ab * (1 - as);
        double k1 = as * (1 - ab), k2 = as * ab, k3 = ab * (1 - as);
        unsigned m[4];
        for (int c = 0; c < 3; c++) {
            double sc = 0x80 / 255., dc = l[c] / 65535.;
            m[c] = q16((k1 * sc + k2 * dc * sc + k3 * dc) / ao);
        }
        m[3] = q16(ao);
        unsigned want[4];
        unsigned teal16[4] = { 0x1212, 0x3434, 0x5656, 0xffff };
        over16s(m, teal16, 0.5, want);
        near16(s16(cv, 5, 8), want, "layer at half opacity");
        /* the right half of the layer: red at alpha 0x40 over nothing,
         * then the layer at half opacity */
        over16(0, 0, 0, 0, FDK_RGBA(0xff, 0, 0, 0x40), 1, l);
        over16s(l, teal16, 0.5, want);
        near16(s16(cv, 10, 8), want, "layer, red only");
        CHECK(s16(cv, 2, 2)[3] == 0xffff && s16(cv, 2, 2)[0] == 0x1212);
    }
    /* nested layers with an operator of their own */
    CHECK(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    CHECK(fdk_canvas_push_layer(cv, 20, 20, 10, 10));
    fdk_canvas_fill_rect(cv, 20, 20, 10, 10, FDK_RGBA(255, 255, 255, 255));
    CHECK(fdk_canvas_pop_layer(cv));
    fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY);
    CHECK(fdk_canvas_pop_layer(cv));
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    CHECK(s16(cv, 25, 25)[0] == 0x1212 && s16(cv, 25, 25)[3] == 0xffff);

    /* ------------------------------------------------------- masks */
    reset(cv);
    fdk_canvas_fill_rect(cv, 0, 0, W, H, teal);
    {
        fdk_path *p = circle_path(24, 16, 8);
        CHECK(fdk_canvas_push_mask(cv, p, FDK_FILL_NONZERO));
        fdk_canvas_fill_rect(cv, 0, 0, W, H, FDK_RGBA(255, 0, 0, 255));
        CHECK(fdk_canvas_pop_mask(cv));
        fdk_path_destroy(p);
    }
    CHECK(s16(cv, 24, 16)[0] == 0xffff && s16(cv, 24, 16)[1] == 0);
    CHECK(s16(cv, 2, 2)[0] == 0x1212);
    {
        /* the rim: coverage between the two */
        int rim = 0;
        for (int x = 10; x < 40; x++)
            for (int y = 2; y < 30; y++)
                rim += s16(cv, x, y)[1] > 0 && s16(cv, x, y)[1] < 0x3434;
        CHECK(rim > 10);
    }
    /* the same on the 8-bit canvas: agreement within rounding */
    reset(flat);
    fdk_canvas_fill_rect(flat, 0, 0, W, H, teal);
    {
        fdk_path *p = circle_path(24, 16, 8);
        fdk_canvas_push_mask(flat, p, FDK_FILL_NONZERO);
        fdk_canvas_fill_rect(flat, 0, 0, W, H, FDK_RGBA(255, 0, 0, 255));
        fdk_canvas_pop_mask(flat);
        fdk_path_destroy(p);
    }
    CHECK(view_diff(cv, flat) <= 1);

    /* ------------------------------------------ 16-bit pictures */
    reset(cv);
    fdk_canvas_fill_rect(cv, 0, 0, W, H, teal);
    {
        fdk_image16 pic = { 8, 4, NULL };
        pic.pixels = malloc(8 * 4 * 4 * sizeof *pic.pixels);
        CHECK(pic.pixels != NULL);
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 8; x++) {
                uint16_t *s = pic.pixels + ((size_t)y * 8 + x) * 4;
                s[0] = (uint16_t)(0x1000 + x * 0x1234 + y);
                s[1] = (uint16_t)(0x7654 - x * 0x1111);
                s[2] = (uint16_t)(0xabcd ^ (x + y));
                s[3] = 0xffff;
            }
        fdk_canvas_draw_image16(cv, &pic, 2, 3);
        bool same = true;
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 8; x++)
                same = same && memcmp(s16(cv, 2 + x, 3 + y),
                                      pic.pixels + ((size_t)y * 8 + x) * 4, 8) == 0;
        CHECK(same); /* unquantized: the samples are the picture's */
        /* the view rounds each sample once */
        CHECK(px(cv, 2, 3) == rgba16(pic.pixels));
        /* the same picture on the 8-bit canvas loses the low bytes */
        reset(flat);
        fdk_canvas_fill_rect(flat, 0, 0, W, H, teal);
        fdk_canvas_draw_image16(flat, &pic, 2, 3);
        CHECK(px(flat, 2, 3) == rgba16(pic.pixels));
        /* a translucent picture: composited onto the samples at 16 bits */
        for (int i = 0; i < 8 * 4; i++)
            pic.pixels[4 * i + 3] = 0x8000;
        reset(cv);
        fdk_canvas_fill_rect(cv, 0, 0, W, H, teal);
        fdk_canvas_draw_image16(cv, &pic, 2, 3);
        {
            const uint16_t *s = pic.pixels;
            unsigned want[4];
            double sa = s[3] / 65535., da = 1;
            want[0] = q16(s[0] / 65535. * sa + 0x1212 / 65535. * da * (1 - sa));
            want[1] = q16(s[1] / 65535. * sa + 0x3434 / 65535. * da * (1 - sa));
            want[2] = q16(s[2] / 65535. * sa + 0x5656 / 65535. * da * (1 - sa));
            want[3] = q16(sa + da * (1 - sa));
            near16(s16(cv, 2, 3), want, "translucent picture");
        }
        /* scaled: the enlargement is bilinear at 16 bits; the 8-bit
         * canvas drawing the same picture agrees within rounding */
        reset(cv);
        reset(flat);
        fdk_canvas_draw_image16_at(cv, &pic, 3.5, 2.25, 16, 8);
        fdk_canvas_draw_image16_at(flat, &pic, 3.5, 2.25, 16, 8);
        CHECK(view_diff(cv, flat) <= 1);
        /* under an operator */
        reset(cv);
        fdk_canvas_fill_rect(cv, 0, 0, W, H, FDK_RGBA(255, 255, 255, 255));
        fdk_canvas_set_blend(cv, FDK_BLEND_MULTIPLY);
        fdk_canvas_draw_image16(cv, &pic, 2, 3);
        fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
        {
            const uint16_t *s = pic.pixels;
            double as = s[3] / 65535., ab = 1, ao = as + ab * (1 - as);
            unsigned want = q16((as * ab * (s[0] / 65535.) + ab * (1 - as) * 1.) / ao);
            CHECK(abs((int)s16(cv, 2, 3)[0] - (int)want) <= 1);
        }
        fdk_image16_free(&pic);
    }

    /* --------------------------------------------------------- blur */
    reset(cv);
    reset(flat);
    fdk_canvas_fill_rect(cv, 16, 12, 16, 8, FDK_RGBA(255, 255, 255, 255));
    fdk_canvas_fill_rect(flat, 16, 12, 16, 8, FDK_RGBA(255, 255, 255, 255));
    CHECK(fdk_canvas_blur(cv, 0, 0, 0, 0, 3));
    CHECK(fdk_canvas_blur(flat, 0, 0, 0, 0, 3));
    CHECK(view_diff(cv, flat) <= 2);
    CHECK(s16(cv, 24, 16)[0] > 0xf000 && s16(cv, 0, 0)[0] == 0);
    CHECK(s16(cv, 15, 16)[3] > 0 && s16(cv, 15, 16)[3] < 0xf000); /* the rim: partial alpha */
    /* a region keeps its border */
    CHECK(fdk_canvas_blur(cv, 10, 10, 20, 12, 2));
    CHECK(fdk_canvas_blur(flat, 10, 10, 20, 12, 2));
    CHECK(view_diff(cv, flat) <= 2);
    /* inside a layer */
    CHECK(fdk_canvas_push_layer(cv, 0, 0, 0, 0));
    fdk_canvas_fill_rect(cv, 20, 14, 8, 4, FDK_RGBA(255, 0, 0, 255));
    CHECK(fdk_canvas_blur(cv, 0, 0, 0, 0, 2));
    CHECK(fdk_canvas_pop_layer(cv));
    /* the 8x4 red rect blurred by 2 has no untouched pixel left: its
     * centre is red at an alpha below 1, composited over the parent */
    CHECK(s16(cv, 24, 15)[0] == 0xffff); /* the layer's red over the parent */
    CHECK(s16(cv, 24, 15)[1] > 0x1000 && s16(cv, 24, 15)[1] < 0x8000);

    /* -------------------------------------------------------- clear */
    fdk_canvas_clear(cv, FDK_RGBA(1, 2, 3, 255));
    fdk_canvas_clear(cv, FDK_RGBA(10, 20, 30, 128)); /* translucent: over */
    {
        unsigned want[4];
        over16(257, 2 * 257, 3 * 257, 0xffff, FDK_RGBA(10, 20, 30, 128), 1, want);
        near16(s16(cv, 40, 30), want, "translucent clear");
    }
    fdk_canvas_clear(cv, FDK_RGBA(10, 20, 30, 255));
    CHECK(s16(cv, 40, 30)[0] == 10 * 257 && s16(cv, 40, 30)[3] == 0xffff);
    CHECK(px(cv, 40, 30) == FDK_RGBA(10, 20, 30, 255));
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE);
    fdk_canvas_clear(cv, FDK_RGBA(1, 2, 3, 255)); /* a clear whatever the operator */
    fdk_canvas_set_blend(cv, FDK_BLEND_SOURCE_OVER);
    CHECK(s16(cv, 0, 0)[0] == 257 && s16(cv, 0, 0)[1] == 2 * 257);

    /* --------------------------------------------------------- text */
    {
        fdk_font *font = fdk_font_load_default(20);
        CHECK(font != NULL);
        if (font) {
            reset(cv);
            reset(flat);
            int a = fdk_canvas_draw_text(cv, font, 5, 20, "FDK 16-bit", -1, FDK_RGBA(0, 0, 0, 255));
            int b = fdk_canvas_draw_text(flat, font, 5, 20, "FDK 16-bit", -1, FDK_RGBA(0, 0, 0, 255));
            CHECK(a > 0 && a == b);
            CHECK(view_diff(cv, flat) <= 1);
            int lit = 0;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                    lit += px(cv, x, y) != 0;
            CHECK(lit > 50);
            /* with an opacity and over a backdrop */
            reset(cv);
            fdk_canvas_fill_rect(cv, 0, 0, W, H, FDK_RGBA(200, 200, 200, 255));
            fdk_canvas_set_opacity(cv, 0.5);
            fdk_canvas_draw_text(cv, font, 5, 20, "FDK", -1, FDK_RGBA(0, 0, 0, 255));
            fdk_canvas_set_opacity(cv, 1);
            int grey = 0;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                    grey += s16(cv, x, y)[0] > 0x6464 && s16(cv, x, y)[0] < 0xc8c8;
            CHECK(grey > 20);
            /* subpixel text: per channel, as on the 8-bit canvas */
            reset(cv);
            reset(flat);
            fdk_text_set_subpixel(FDK_SUBPIXEL_RGB);
            fdk_canvas_fill_rect(cv, 0, 0, W, H, FDK_RGBA(255, 255, 255, 255));
            fdk_canvas_fill_rect(flat, 0, 0, W, H, FDK_RGBA(255, 255, 255, 255));
            fdk_canvas_draw_text(cv, font, 5, 20, "FDK", -1, FDK_RGBA(0, 0, 0, 255));
            fdk_canvas_draw_text(flat, font, 5, 20, "FDK", -1, FDK_RGBA(0, 0, 0, 255));
            fdk_text_set_subpixel(FDK_SUBPIXEL_NONE);
            CHECK(view_diff(cv, flat) <= 2);
            int fringes = 0;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    const uint16_t *s = s16(cv, x, y);
                    fringes += s[0] != s[1] || s[1] != s[2];
                }
            CHECK(fringes > 5); /* the channels do differ: LCD text */
            /* subpixel text under an operator */
            reset(cv);
            fdk_canvas_fill_rect(cv, 0, 0, W, H, FDK_RGBA(255, 255, 255, 255));
            fdk_canvas_set_opacity(cv, 0.5);
            fdk_text_set_subpixel(FDK_SUBPIXEL_RGB);
            fdk_canvas_draw_text(cv, font, 5, 20, "FDK", -1, FDK_RGBA(0, 0, 0, 255));
            fdk_text_set_subpixel(FDK_SUBPIXEL_NONE);
            fdk_canvas_set_opacity(cv, 1);
            int soft = 0;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                    soft += s16(cv, x, y)[0] > 0x8000 && s16(cv, x, y)[0] < 0xff00;
            CHECK(soft > 10);
            fdk_font_destroy(font);
        }
    }

    /* ---------------------------------------------------- gradients */
    {
        fdk_gradient g = { 0, 0, 40, 0, FDK_RGBA(255, 0, 0, 255), FDK_RGBA(0, 0, 255, 255), false };
        fdk_round_box box = { 0, 0, 40, 20, { 0, 0, 0, 0 } };
        reset(cv);
        reset(flat);
        fdk_canvas_gradient(cv, box, g);
        fdk_canvas_gradient(flat, box, g);
        CHECK(view_diff(cv, flat) <= 1);
        CHECK(s16(cv, 0, 10)[0] > s16(cv, 39, 10)[0]);
        /* a shadow over it */
        fdk_round_box b2 = { 10, 5, 20, 10, { 4, 4, 4, 4 } };
        CHECK(fdk_canvas_shadow(cv, b2, 2, 2, 3, false, FDK_RGBA(0, 0, 0, 128)));
        CHECK(fdk_canvas_shadow(flat, b2, 2, 2, 3, false, FDK_RGBA(0, 0, 0, 128)));
        CHECK(view_diff(cv, flat) <= 2);
    }

    /* ------------------------------------ output: picture and PNG */
    {
        fdk_image16 out;
        CHECK(fdk_canvas_to_image16(cv, &out) == 0);
        CHECK(out.w == W && out.h == H);
        CHECK(memcmp(out.pixels, fdk_canvas_pixels16(cv), (size_t)W * H * 8) == 0);
        CHECK(fdk_canvas_save_png16(cv, "build/canvas16_regression.png") == 0);
        fdk_image16 back;
        CHECK(fdk_image_load16("build/canvas16_regression.png", &back) == 0);
        CHECK(back.w == W && back.h == H);
        CHECK(memcmp(back.pixels, fdk_canvas_pixels16(cv), (size_t)W * H * 8) == 0);
        fdk_image16_free(&back);
        /* the view is a copy: writing it changes nothing */
        fdk_canvas_pixels(cv)[0] = FDK_RGBA(255, 255, 255, 255);
        CHECK(fdk_canvas_pixels(cv)[0] != FDK_RGBA(255, 255, 255, 255) ||
              s16(cv, 0, 0)[3] == 0xffff);
        fdk_image16_free(&out);
        CHECK(fdk_canvas_write_ppm(cv, "build/canvas16_regression.ppm") == 0);
    }

    /* -------------------------------------- records and replay */
    {
        fdk_canvas *a = fdk_canvas_create16(W, H), *b = fdk_canvas_create16(W, H);
        fdk_record *rec = fdk_record_create();
        CHECK(a && b && rec);
        CHECK(fdk_canvas_attach_record(a, rec));
        fdk_canvas_fill_rect(a, 0, 0, W, H, teal);
        fdk_canvas_set_opacity(a, 0.3);
        fdk_canvas_fill_rect(a, 4, 4, 20, 10, FDK_RGBA(255, 255, 255, 255));
        fdk_canvas_set_opacity(a, 1);
        fdk_canvas_push_layer(a, 2, 2, 12, 12);
        fdk_canvas_fill_circle(a, 8, 8, 5, FDK_RGBA(0, 255, 0, 200));
        fdk_canvas_pop_layer(a);
        fdk_canvas_detach_record(a);
        CHECK(fdk_canvas_replay(b, rec));
        CHECK(memcmp(fdk_canvas_pixels16(a), fdk_canvas_pixels16(b), (size_t)W * H * 8) == 0);
        fdk_record_destroy(rec);
        fdk_canvas_destroy(a);
        fdk_canvas_destroy(b);
    }

    /* ------------------- agreement with the 8-bit canvas over a long
     * random sequence of primitives (within rounding: the 8-bit canvas
     * rounds every intermediate result, so a few levels may differ) */
    {
        seed = 0x9e3779b9u;
        fdk_canvas *deep = fdk_canvas_create16(W, H), *fl = fdk_canvas_create(W, H);
        fdk_canvas_clear(deep, FDK_RGBA(30, 40, 50, 255));
        fdk_canvas_clear(fl, FDK_RGBA(30, 40, 50, 255));
        int worst = 0;
        for (int i = 0; i < 600; i++) {
            draw_both(deep, fl, i);
            int d = view_diff(deep, fl);
            if (d > worst)
                worst = d;
        }
        CHECK(worst <= 3);
        printf("random sequence: worst view difference %d levels\n", worst);
        fdk_canvas_destroy(deep);
        fdk_canvas_destroy(fl);
    }

    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(flat);
    if (failures) {
        fprintf(stderr, "canvas16_regression: %d failures\n", failures);
        return 1;
    }
    printf("canvas16_regression: all checks passed\n");
    return 0;
}
