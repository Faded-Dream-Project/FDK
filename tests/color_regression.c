/*
 * color_regression — colour spaces and their conversion into the
 * canvas's sRGB, against hand-computed and published values: the
 * identity for sRGB, the linear-light curve, Display P3 and Adobe RGB
 * primaries as CSS Color 4 lists their sRGB equivalents, gamut
 * clipping for Rec. 2020 primaries, white for every space, the diffuse
 * white of Rec. 2100 PQ and the knee above it, round trips, image
 * conversion with alpha preserved, and the refused arguments.
 */
#include <fdk/fdk.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int fails;

#define CHECK(cond, ...)                                       \
    do {                                                       \
        if (!(cond)) {                                         \
            fails++;                                           \
            printf("color_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
        }                                                      \
    } while (0)

/* every channel within `tol` of the expected byte */
static bool near(fdk_color got, unsigned r, unsigned g, unsigned b, unsigned a, int tol)
{
    return abs((int)fdk_color_r(got) - (int)r) <= tol &&
           abs((int)fdk_color_g(got) - (int)g) <= tol &&
           abs((int)fdk_color_b(got) - (int)b) <= tol &&
           abs((int)fdk_color_a(got) - (int)a) <= tol;
}

static void test_identity(void)
{
    /* sRGB is the canvas's space: nothing changes */
    fdk_color c = fdk_color_in(FDK_COLOR_SRGB, 128 / 255.0, 64 / 255.0, 1.0, 128 / 255.0);
    CHECK(c == FDK_RGBA(128, 64, 255, 128), "sRGB identity: %08x", c);
    /* linear light: 0.5 encodes to 0.7354 (188) */
    c = fdk_color_in(FDK_COLOR_LINEAR_SRGB, 0.5, 0.5, 0.5, 1.0);
    CHECK(c == FDK_RGB(188, 188, 188), "linear 0.5 -> %08x", c);
    /* inside the sRGB curve's linear toe: 0.002 encodes to 12.92 * 0.002 */
    c = fdk_color_in(FDK_COLOR_LINEAR_SRGB, 0.002, 1.0, 0.0, 1.0);
    CHECK(c == FDK_RGB(7, 255, 0), "the sRGB curve's linear toe -> %08x", c);
    /* components outside 0..1 clip; alpha clamps */
    c = fdk_color_in(FDK_COLOR_SRGB, 1.2, -0.5, 0.5, 2.0);
    CHECK(c == FDK_RGB(255, 0, 128), "clipping in sRGB: %08x", c);
    c = fdk_color_in(FDK_COLOR_SRGB, 0.5, 0.5, 0.5, -1.0);
    CHECK(fdk_color_a(c) == 0, "alpha clamps to 0");
}

static void test_primaries(void)
{
    /* every primary of Display P3, Adobe RGB and Rec. 2020 lies outside
     * the sRGB gamut (their matrices below 1 in no channel): each clips
     * to the sRGB primary of its own hue, channel by channel */
    struct { fdk_color_space space; fdk_color r, g, b; } wide[] = {
        { FDK_COLOR_DISPLAY_P3, FDK_RGB(255, 0, 0), FDK_RGB(0, 255, 0), FDK_RGB(0, 0, 255) },
        { FDK_COLOR_ADOBE_RGB, FDK_RGB(255, 0, 0), FDK_RGB(0, 255, 0), FDK_RGB(0, 0, 255) },
        { FDK_COLOR_REC2020, FDK_RGB(255, 0, 0), FDK_RGB(0, 255, 0), FDK_RGB(0, 0, 255) },
    };
    for (size_t i = 0; i < sizeof wide / sizeof wide[0]; i++) {
        fdk_color r = fdk_color_in(wide[i].space, 1.0, 0.0, 0.0, 1.0);
        fdk_color g = fdk_color_in(wide[i].space, 0.0, 1.0, 0.0, 1.0);
        fdk_color b = fdk_color_in(wide[i].space, 0.0, 0.0, 1.0, 1.0);
        CHECK(r == wide[i].r && g == wide[i].g && b == wide[i].b,
              "space %d primaries clip: %08x %08x %08x", (int)wide[i].space, r, g, b);
    }
    /* colours inside the sRGB gamut, against matrices computed
     * independently (numpy) from the published primaries and curves */
    fdk_color c = fdk_color_in(FDK_COLOR_DISPLAY_P3, 0.9, 0.5, 0.2, 1.0);
    CHECK(near(c, 245, 121, 13, 255, 1), "Display P3 (0.9, 0.5, 0.2) -> %08x", c);
    c = fdk_color_in(FDK_COLOR_ADOBE_RGB, 0.9, 0.5, 0.2, 1.0);
    CHECK(near(c, 255, 129, 40, 255, 1), "Adobe RGB (0.9, 0.5, 0.2) -> %08x", c);
    c = fdk_color_in(FDK_COLOR_REC2020, 0.9, 0.5, 0.2, 1.0);
    CHECK(near(c, 255, 96, 0, 255, 1), "Rec. 2020 (0.9, 0.5, 0.2) -> %08x", c);
    /* encoded mid grey in spaces whose curve differs from sRGB's is not
     * sRGB mid grey: Adobe RGB's gamma 2.199 and BT.1886's 2.4 against
     * the sRGB curve */
    c = fdk_color_in(FDK_COLOR_ADOBE_RGB, 0.5, 0.5, 0.5, 1.0);
    CHECK(near(c, 129, 129, 129, 255, 1), "Adobe RGB 0.5 grey -> %08x", c);
    c = fdk_color_in(FDK_COLOR_REC2020, 0.5, 0.5, 0.5, 1.0);
    CHECK(near(c, 120, 120, 120, 255, 1), "Rec. 2020 0.5 grey -> %08x", c);
    /* Display P3 shares sRGB's curve and white point: encoded grey is
     * the same encoded grey (the matrix rows sum to one) */
    c = fdk_color_in(FDK_COLOR_DISPLAY_P3, 0.5, 0.5, 0.5, 1.0);
    CHECK(near(c, 128, 128, 128, 255, 1), "Display P3 0.5 grey -> %08x", c);
    /* white is white in every space (all D65) */
    static const fdk_color_space all[] = { FDK_COLOR_SRGB, FDK_COLOR_LINEAR_SRGB,
                                           FDK_COLOR_DISPLAY_P3, FDK_COLOR_ADOBE_RGB,
                                           FDK_COLOR_REC2020 };
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        fdk_color w = fdk_color_in(all[i], 1.0, 1.0, 1.0, 1.0);
        CHECK(near(w, 255, 255, 255, 255, 0), "white in space %d -> %08x", (int)all[i], w);
        fdk_color k = fdk_color_in(all[i], 0.0, 0.0, 0.0, 1.0);
        CHECK(k == FDK_RGB(0, 0, 0), "black in space %d -> %08x", (int)all[i], k);
    }
    /* a half-strength Rec. 2020 green clips: (−0.111, 0.215, −0.019) */
    fdk_color half = fdk_color_in(FDK_COLOR_REC2020, 0.0, 0.5, 0.0, 1.0);
    CHECK(half == FDK_RGB(0, 128, 0), "Rec. 2020 half green -> %08x", half);
}

/* the PQ code (ST 2084 inverse EOTF) of a luminance in cd/m² */
static double pq_code(double nits)
{
    const double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0;
    const double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0, c3 = 2392.0 / 128.0;
    double yp = pow(nits / 10000.0, m1);
    return pow((c1 + c2 * yp) / (1.0 + c3 * yp), m2);
}

static void test_hdr(void)
{
    /* PQ codes from the ST 2084 EOTF inverted for the test's own values */
    double code = pq_code(203.0); /* ITU-R BT.2408 diffuse white, about 0.5806 */
    CHECK(fabs(code - 0.5806) < 0.0005, "the PQ code of diffuse white: %.6f", code);
    fdk_color w = fdk_color_in(FDK_COLOR_REC2100_PQ, code, code, code, 1.0);
    CHECK(w == FDK_RGB(255, 255, 255), "diffuse white -> %08x", w);
    fdk_color k = fdk_color_in(FDK_COLOR_REC2100_PQ, 0.0, 0.0, 0.0, 1.0);
    CHECK(k == FDK_RGB(0, 0, 0), "PQ black -> %08x", k);
    /* 100 cd/m² is 100/203 = 0.4926 linear: sRGB 186 */
    code = pq_code(100.0);
    fdk_color m = fdk_color_in(FDK_COLOR_REC2100_PQ, code, code, code, 1.0);
    CHECK(near(m, 186, 186, 186, 255, 2), "100 cd/m² -> %08x", m);
    /* anything above diffuse white clips to white */
    code = pq_code(1000.0);
    fdk_color h = fdk_color_in(FDK_COLOR_REC2100_PQ, code, code, code, 1.0);
    CHECK(h == FDK_RGB(255, 255, 255), "1,000 cd/m² -> %08x", h);
    /* a coloured HDR primary: BT.2020 red clips to sRGB red */
    fdk_color r = fdk_color_in(FDK_COLOR_REC2100_PQ, pq_code(203.0), 0.0, 0.0, 1.0);
    CHECK(r == FDK_RGB(255, 0, 0), "PQ red at diffuse white -> %08x", r);
    /* the tone map is not reversible */
    double r_, g_, b_, a_;
    CHECK(!fdk_color_out(w, FDK_COLOR_REC2100_PQ, &r_, &g_, &b_, &a_), "PQ has no inverse");
}

static void test_round_trips(void)
{
    static const fdk_color_space spaces[] = { FDK_COLOR_SRGB, FDK_COLOR_LINEAR_SRGB,
                                              FDK_COLOR_DISPLAY_P3, FDK_COLOR_ADOBE_RGB,
                                              FDK_COLOR_REC2020 };
    for (size_t i = 0; i < sizeof spaces / sizeof spaces[0]; i++) {
        double r, g, b, a;
        /* a colour inside the sRGB gamut in every one of these spaces */
        fdk_color c = fdk_color_in(spaces[i], 0.4, 0.3, 0.2, 1.0);
        CHECK(fdk_color_out(c, spaces[i], &r, &g, &b, &a), "out of space %d", (int)spaces[i]);
        CHECK(fabs(r - 0.4) < 0.012 && fabs(g - 0.3) < 0.012 && fabs(b - 0.2) < 0.012 && a == 1.0,
              "round trip in space %d: %.4f %.4f %.4f", (int)spaces[i], r, g, b);
        fdk_color back = fdk_color_in(spaces[i], r, g, b, a);
        CHECK(near(back, fdk_color_r(c), fdk_color_g(c), fdk_color_b(c), 255, 1),
              "the round trip returns the same colour in space %d: %08x vs %08x",
              (int)spaces[i], back, c);
    }
    double r, g, b, a;
    /* sRGB 188 decodes to 0.5029 linear (0.5 encodes to 0.7354, which
     * rounds to 188); the channels agree exactly */
    CHECK(fdk_color_out(FDK_RGB(188, 188, 188), FDK_COLOR_LINEAR_SRGB, &r, &g, &b, &a) &&
          fabs(r - 0.5029) < 1e-3 && r == g && g == b, "sRGB 188 is linear 0.5029: %.9f", r);
    /* sRGB red as Display P3: the published 0.9175 0.2003 0.1386 */
    CHECK(fdk_color_out(FDK_RGB(255, 0, 0), FDK_COLOR_DISPLAY_P3, &r, &g, &b, &a) &&
          fabs(r - 0.9175) < 0.0006 && fabs(g - 0.2003) < 0.0006 && fabs(b - 0.1386) < 0.0006 && a == 1.0,
          "sRGB red in Display P3: %.4f %.4f %.4f a %.4f", r, g, b, a);
    CHECK(fdk_color_out(FDK_RGBA(255, 0, 0, 128), FDK_COLOR_DISPLAY_P3, &r, &g, &b, &a) &&
          fabs(a - 128 / 255.0) < 1e-12, "alpha passes through: %.4f", a);
    /* sRGB red as Rec. 2020: 0.8235 0.3284 0.1803 */
    CHECK(fdk_color_out(FDK_RGB(255, 0, 0), FDK_COLOR_REC2020, &r, &g, &b, &a) &&
          fabs(r - 0.8235) < 0.0006 && fabs(g - 0.3284) < 0.0006 && fabs(b - 0.1803) < 0.0006,
          "sRGB red in Rec. 2020: %.4f %.4f %.4f", r, g, b);
}

static void test_images(void)
{
    /* two pixels: Display P3 red and green, half transparent */
    uint32_t pixels[2] = { FDK_RGBA(255, 0, 0, 128), FDK_RGBA(0, 255, 0, 255) };
    fdk_image img = { .w = 2, .h = 1, .pixels = pixels };
    CHECK(fdk_image_convert(&img, FDK_COLOR_DISPLAY_P3) == 0, "convert a Display P3 image");
    uint32_t want0 = (fdk_color_in(FDK_COLOR_DISPLAY_P3, 1.0, 0.0, 0.0, 1.0) & ~0xff000000u) |
                     0x80000000u;
    CHECK(pixels[0] == want0, "pixel 0: %08x", pixels[0]);
    CHECK(pixels[1] == fdk_color_in(FDK_COLOR_DISPLAY_P3, 0.0, 1.0, 0.0, 1.0) &&
          pixels[1] == FDK_RGB(0, 255, 0), "pixel 1: %08x", pixels[1]);
    /* sRGB conversion leaves the pixels alone */
    pixels[0] = FDK_RGBA(10, 20, 30, 40);
    CHECK(fdk_image_convert(&img, FDK_COLOR_SRGB) == 0 && pixels[0] == FDK_RGBA(10, 20, 30, 40),
          "an sRGB image is unchanged");
    /* a Rec. 2020 image clips */
    pixels[0] = FDK_RGB(255, 0, 0);
    CHECK(fdk_image_convert(&img, FDK_COLOR_REC2020) == 0 && pixels[0] == FDK_RGB(255, 0, 0),
          "Rec. 2020 red clips");
    /* refused arguments */
    CHECK(fdk_image_convert(NULL, FDK_COLOR_SRGB) == -1, "a NULL image");
    CHECK(fdk_image_convert(&img, (fdk_color_space)99) == -1, "an unknown space");
    fdk_image empty = { .w = 0, .h = 0, .pixels = NULL };
    CHECK(fdk_image_convert(&empty, FDK_COLOR_SRGB) == 0, "an empty image is fine");
    /* names */
    const char *name = NULL;
    CHECK(fdk_color_space_name(FDK_COLOR_DISPLAY_P3, &name) && !strcmp(name, "Display P3"),
          "the name of Display P3");
    CHECK(fdk_color_space_name(FDK_COLOR_REC2100_PQ, &name) && !strcmp(name, "Rec. 2100 PQ"),
          "the name of Rec. 2100 PQ");
    CHECK(!fdk_color_space_name((fdk_color_space)-1, &name), "no name for -1");
    CHECK(!fdk_color_space_name(FDK_COLOR_COUNT, &name), "no name for the count");
    CHECK(fdk_color_in((fdk_color_space)7, 1, 1, 1, 1) == 0, "an unknown space gives 0");
    double r, g, b, a;
    CHECK(!fdk_color_out(0, FDK_COLOR_SRGB, NULL, &g, &b, &a), "NULL outputs are refused");
    CHECK(!fdk_color_out(0, FDK_COLOR_SRGB, &r, NULL, &b, &a), "a NULL output is refused");
}

/* canvases in a colour space: the samples are in the space, an sRGB
 * source is converted into it, and the sRGB view converts back */
static void test_wide(void)
{
    /* a Display P3 canvas holds the P3 red that sRGB cannot */
    fdk_canvas *cv = fdk_canvas_create16_space(8, 4, FDK_COLOR_DISPLAY_P3);
    CHECK(cv && fdk_canvas_get_color_space(cv) == FDK_COLOR_DISPLAY_P3,
          "a canvas in Display P3");
    CHECK(cv && fdk_canvas_get_depth(cv) == FDK_CANVAS_16, "it stores 16 bits");
    CHECK(fdk_canvas_fill16(cv, 0, 0, 8, 4, FDK_COLOR_DISPLAY_P3, 1.0, 0.0, 0.0, 1.0),
          "fill with the P3 red");
    uint16_t *s = cv ? fdk_canvas_pixels16(cv) : NULL;
    CHECK(s && s[0] == 65535 && s[1] == 0 && s[2] == 0 && s[3] == 65535,
          "the P3 red as samples: %u %u %u %u", s ? s[0] : 0, s ? s[1] : 0, s ? s[2] : 0, s ? s[3] : 0);
    /* the sRGB view clips it channel by channel: red */
    fdk_color *v = cv ? fdk_canvas_pixels(cv) : NULL;
    CHECK(v && v[0] == FDK_RGB(255, 0, 0), "the sRGB view of the P3 red: %08x", v ? v[0] : 0);
    /* sRGB red drawn on the P3 canvas is display-p3(0.9175 0.2003 0.1386):
     * linear sRGB red mapped through the primaries' matrices to P3 gives
     * (0.8225, 0.0332, 0.0171), encoded with the sRGB curve */
    fdk_canvas_fill_rect(cv, 0, 0, 4, 4, FDK_RGB(255, 0, 0));
    s = fdk_canvas_pixels16(cv);
    CHECK(s && abs((int)s[0] - 60128) <= 2 && abs((int)s[1] - 13126) <= 2 && abs((int)s[2] - 9081) <= 2,
          "sRGB red as P3 samples: %u %u %u", s[0], s[1], s[2]);
    /* the same as fdk_color_out says for sRGB red in Display P3 */
    double r, g, b, a;
    fdk_color_out(FDK_RGB(255, 0, 0), FDK_COLOR_DISPLAY_P3, &r, &g, &b, &a);
    CHECK(s && labs((long)s[0] - (long)lround(r * 65535)) <= 1 &&
          labs((long)s[1] - (long)lround(g * 65535)) <= 1 &&
          labs((long)s[2] - (long)lround(b * 65535)) <= 1,
          "the canvas and fdk_color_out agree on sRGB red");
    /* every sRGB colour comes back from the sRGB view within a level,
     * drawn as a fill on a canvas in each wider space */
    static const fdk_color_space spaces[] = { FDK_COLOR_DISPLAY_P3, FDK_COLOR_ADOBE_RGB,
                                              FDK_COLOR_REC2020, FDK_COLOR_LINEAR_SRGB };
    static const fdk_color colours[] = { FDK_RGB(255, 0, 0), FDK_RGB(18, 200, 77),
                                         FDK_RGB(0, 0, 255), FDK_RGB(250, 250, 250),
                                         FDK_RGB(1, 2, 3), FDK_RGB(128, 128, 128) };
    for (size_t i = 0; i < sizeof spaces / sizeof spaces[0]; i++) {
        fdk_canvas *w = fdk_canvas_create16_space(6, 1, spaces[i]);
        CHECK(w && fdk_canvas_get_color_space(w) == spaces[i], "a canvas in space %d", (int)spaces[i]);
        if (!w)
            continue;
        for (size_t k = 0; k < sizeof colours / sizeof colours[0]; k++)
            fdk_canvas_fill_rect(w, (int)k, 0, 1, 1, colours[k]);
        fdk_color *view = fdk_canvas_pixels(w);
        for (size_t k = 0; k < sizeof colours / sizeof colours[0]; k++) {
            fdk_color got = view[k];
            CHECK(near(got, fdk_color_r(colours[k]), fdk_color_g(colours[k]),
                       fdk_color_b(colours[k]), 255, 1),
                  "sRGB %08x through space %d: %08x", colours[k], (int)spaces[i], got);
        }
        fdk_canvas_destroy(w);
    }
    /* a translucent sRGB fill over the opaque red: the backdrop keeps
     * it opaque and the colour is between the two reds */
    fdk_canvas_fill_rect(cv, 4, 0, 2, 1, FDK_RGBA(255, 0, 0, 128));
    s = fdk_canvas_pixels16(cv) + 4 * 4;
    CHECK(s && s[3] == 65535 && s[1] > 6000 && s[1] < 7000 && s[2] > 4000 && s[2] < 5000,
          "half-alpha sRGB red over the P3 red: %u %u %u %u", s[0], s[1], s[2], s[3]);
    /* an 8-bit picture drawn on the P3 canvas: its red is the P3 red */
    fdk_image img = { 1, 1, NULL };
    uint32_t px = FDK_RGB(255, 0, 0);
    img.pixels = &px;
    fdk_canvas_clear(cv, FDK_RGB(0, 0, 0));
    fdk_canvas_draw_image(cv, &img, 0, 0);
    s = fdk_canvas_pixels16(cv);
    CHECK(s && abs((int)s[0] - 60128) <= 2 && abs((int)s[1] - 13126) <= 2 && abs((int)s[2] - 9081) <= 2,
          "an sRGB picture's red on the P3 canvas: %u %u %u", s[0], s[1], s[2]);
    /* a picture in Display P3: its red stays the P3 red on the P3 canvas
     * and clips to red on an sRGB one; the same picture read as Rec. 2020
     * is outside P3 and clips to the P3 red */
    fdk_image16 p3 = { 1, 1, NULL };
    uint16_t red[4] = { 65535, 0, 0, 65535 };
    p3.pixels = red;
    fdk_canvas_draw_image16_as(cv, &p3, 1, 0, FDK_COLOR_DISPLAY_P3);
    s = fdk_canvas_pixels16(cv);
    CHECK(s && s[4] == 65535 && s[5] == 0 && s[6] == 0 && s[7] == 65535,
          "the P3 picture's red on the P3 canvas: %u %u %u %u", s[4], s[5], s[6], s[7]);
    fdk_canvas *srgb = fdk_canvas_create(4, 1);
    fdk_canvas_clear(srgb, FDK_RGB(0, 0, 0));
    fdk_canvas_draw_image16_as(srgb, &p3, 0, 0, FDK_COLOR_DISPLAY_P3);
    fdk_canvas_draw_image16_as(srgb, &p3, 1, 0, FDK_COLOR_REC2020);
    fdk_canvas_draw_image16_as(srgb, &p3, 2, 0, FDK_COLOR_SRGB);
    v = fdk_canvas_pixels(srgb);
    CHECK(v && v[0] == FDK_RGB(255, 0, 0) && v[1] == FDK_RGB(255, 0, 0) && v[2] == FDK_RGB(255, 0, 0),
          "P3, Rec. 2020 and sRGB reds on an sRGB canvas: %08x %08x %08x", v[0], v[1], v[2]);
    fdk_canvas_destroy(srgb);
    /* a fill given in a space on an 8-bit canvas is fdk_color_in */
    fdk_canvas *c8 = fdk_canvas_create(2, 1);
    CHECK(fdk_canvas_fill16(c8, 0, 0, 1, 1, FDK_COLOR_DISPLAY_P3, 1.0, 0.0, 0.0, 1.0), "fill16 on 8 bits");
    CHECK(fdk_canvas_fill16(c8, 1, 0, 1, 1, FDK_COLOR_SRGB, 0.5, 0.25, 0.75, 0.5), "a half-alpha fill");
    v = fdk_canvas_pixels(c8);
    CHECK(v && v[0] == fdk_color_in(FDK_COLOR_DISPLAY_P3, 1.0, 0.0, 0.0, 1.0), "P3 red clipped: %08x", v ? v[0] : 0);
    CHECK(v && v[1] == FDK_RGBA(128, 64, 191, 128), "sRGB components rounded: %08x", v ? v[1] : 0);
    CHECK(!fdk_canvas_fill16(c8, 0, 0, 1, 1, (fdk_color_space)99, 1, 1, 1, 1), "an unknown space is refused");
    fdk_canvas_destroy(c8);
    /* Rec. 2100 PQ: sRGB white is the PQ code of 203 cd/m² (0.58069),
     * and the view of that code is sRGB white; a brighter code clips */
    fdk_canvas *pq = fdk_canvas_create16_space(2, 1, FDK_COLOR_REC2100_PQ);
    CHECK(pq && fdk_canvas_get_color_space(pq) == FDK_COLOR_REC2100_PQ, "a PQ canvas");
    if (pq) {
        fdk_canvas_clear(pq, FDK_RGB(255, 255, 255));
        s = fdk_canvas_pixels16(pq);
        CHECK(s && abs((int)s[0] - 38055) <= 1 && s[0] == s[1] && s[1] == s[2],
              "sRGB white as PQ: %u %u %u", s[0], s[1], s[2]);
        CHECK(fdk_canvas_fill16(pq, 1, 0, 1, 1, FDK_COLOR_REC2100_PQ, 0.75, 0.75, 0.75, 1.0), "a PQ fill");
        s = fdk_canvas_pixels16(pq);
        CHECK(s && s[4] == (uint16_t)lround(0.75 * 65535), "the PQ code is the sample: %u", s[4]);
        v = fdk_canvas_pixels(pq);
        CHECK(v && v[0] == FDK_RGB(255, 255, 255) && v[1] == FDK_RGB(255, 255, 255),
              "the view: diffuse white and above are white: %08x %08x", v[0], v[1]);
    }
    fdk_canvas_destroy(pq);
    fdk_canvas_destroy(cv);
    /* the refused and the plain cases */
    CHECK(!fdk_canvas_create16_space(0, 4, FDK_COLOR_DISPLAY_P3), "a bad width");
    CHECK(!fdk_canvas_create16_space(8, 4, (fdk_color_space)99), "an unknown space");
    fdk_canvas *plain = fdk_canvas_create16_space(8, 4, FDK_COLOR_SRGB);
    CHECK(plain && fdk_canvas_get_color_space(plain) == FDK_COLOR_SRGB, "sRGB is the plain 16-bit canvas");
    fdk_canvas_destroy(plain);
    fdk_canvas *c = fdk_canvas_create(8, 4);
    CHECK(fdk_canvas_get_color_space(c) == FDK_COLOR_SRGB && fdk_canvas_get_color_space(NULL) == FDK_COLOR_SRGB,
          "an 8-bit canvas and NULL are sRGB");
    fdk_canvas_destroy(c);
}

int main(void)
{
    test_identity();
    test_primaries();
    test_hdr();
    test_round_trips();
    test_images();
    test_wide();
    if (!fails)
        printf("color_regression: all checks passed\n");
    return fails ? 1 : 0;
}
