/*
 * path_regression — pixel checks for the public canvas path API: fill
 * rules (nonzero/even-odd), quadratic and cubic fills, stroke joins
 * (miter/round/bevel), caps (butt/round/square), dashes and offsets,
 * degenerate geometry, validation, clipping and damage tracking.
 *
 * The assertions use integer-aligned geometry wherever exact pixel
 * counts are compared: the scanline fill integrates exact horizontal
 * coverage, so aligned edges produce pixel-exact output.
 */
#include <fdk/fdk.h>
#include "../src/fdk_internal.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static fdk_color px(const fdk_canvas *cv, int x, int y)
{
    return fdk_canvas_pixels((fdk_canvas *)cv)[y * fdk_canvas_stride(cv) + x];
}

static bool lit(fdk_canvas *cv, int x, int y)
{
    return (px(cv, x, y) & 0xff000000u) != 0;
}

static long count_alpha(fdk_canvas *cv, unsigned char *max_alpha)
{
    long n = 0;
    if (max_alpha)
        *max_alpha = 0;
    for (int y = 0; y < fdk_canvas_height(cv); y++)
        for (int x = 0; x < fdk_canvas_width(cv); x++) {
            unsigned a = (px(cv, x, y) >> 24) & 0xff;
            if (a) {
                n++;
                if (max_alpha && a > *max_alpha)
                    *max_alpha = (unsigned char)a;
            }
        }
    return n;
}

/* two unit squares overlapping: [10,30) and [20,50) both clockwise */
static void build_overlap(fdk_path *p)
{
    assert(fdk_path_move_to(p, 10, 10));
    assert(fdk_path_line_to(p, 30, 10));
    assert(fdk_path_line_to(p, 30, 30));
    assert(fdk_path_line_to(p, 10, 30));
    assert(fdk_path_close(p));
    assert(fdk_path_move_to(p, 20, 10));
    assert(fdk_path_line_to(p, 50, 10));
    assert(fdk_path_line_to(p, 50, 30));
    assert(fdk_path_line_to(p, 20, 30));
    assert(fdk_path_close(p));
}

static void test_fill_rules(void)
{
    fdk_path *p = fdk_path_create();
    build_overlap(p);

    fdk_canvas *cv = fdk_canvas_create(64, 48);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    /* nonzero: the union [10,50) x [10,30) is fully covered */
    assert(lit(cv, 15, 20));
    assert(lit(cv, 25, 20)); /* the overlap */
    assert(lit(cv, 45, 20));
    assert(!lit(cv, 5, 20));
    assert(count_alpha(cv, NULL) == 40 * 20);
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(64, 48);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, 0xffffffff);
    /* even-odd: the overlap [20,30) is a hole */
    assert(lit(cv, 15, 20));
    assert(!lit(cv, 25, 20));
    assert(lit(cv, 45, 20));
    long n = count_alpha(cv, NULL);
    assert(n == 40 * 20 - 10 * 20); /* the hole removed */
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
}

static void test_self_intersection(void)
{
    /* a bowtie: two lobes meeting at one crossing point (winding never
     * reaches two, so both rules agree on the lobes) */
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 10, 10));
    assert(fdk_path_line_to(p, 40, 40));
    assert(fdk_path_line_to(p, 40, 10));
    assert(fdk_path_line_to(p, 10, 40));
    assert(fdk_path_close(p));

    fdk_canvas *cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    assert(lit(cv, 15, 20)); /* left lobe */
    assert(lit(cv, 35, 20)); /* right lobe */
    long nz = count_alpha(cv, NULL);
    assert(nz > 400);
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, 0xffffffff);
    assert(lit(cv, 15, 20));
    assert(lit(cv, 35, 20));
    long eo = count_alpha(cv, NULL);
    /* the lobes only touch, so both rules cover the same area (up to
     * the AA fringe on the shared seam) */
    assert(labs(nz - eo) < 40);
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);

    /* two overlapping same-orientation triangles: the overlap winds
     * twice — solid for nonzero, a hole for even-odd */
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 10, 10));
    assert(fdk_path_line_to(p, 40, 10));
    assert(fdk_path_line_to(p, 10, 40));
    assert(fdk_path_close(p));
    assert(fdk_path_move_to(p, 20, 20));
    assert(fdk_path_line_to(p, 50, 20));
    assert(fdk_path_line_to(p, 20, 50));
    assert(fdk_path_close(p));

    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    assert(lit(cv, 25, 22)); /* the overlap */
    assert(lit(cv, 12, 12)); /* triangle one only */
    assert(lit(cv, 45, 22)); /* triangle two only */
    nz = count_alpha(cv, NULL);
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, 0xffffffff);
    assert(!lit(cv, 25, 22)); /* the overlap became a hole */
    assert(lit(cv, 12, 12));
    assert(lit(cv, 45, 22));
    eo = count_alpha(cv, NULL);
    /* even-odd drops exactly the overlap (about 50 pixels) */
    assert(nz - eo > 30 && nz - eo < 70);
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
}

static void test_curves(void)
{
    /* quadratic arch: apex at (50,50), chord at y=100 */
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 0, 100));
    assert(fdk_path_quadratic_to(p, 50, 0, 100, 100));
    assert(fdk_path_close(p));
    fdk_canvas *cv = fdk_canvas_create(110, 130);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    assert(lit(cv, 50, 75));  /* deep under the arch */
    assert(!lit(cv, 50, 45)); /* above the apex */
    assert(!lit(cv, 25, 60)); /* above the curve at x=25 (curve y=62.5) */
    assert(lit(cv, 25, 65));  /* below it */
    fdk_canvas_destroy(cv);

    /* the same shape reversed fills identically (winding-safe fill) */
    fdk_path *r = fdk_path_create();
    assert(fdk_path_move_to(r, 100, 100));
    assert(fdk_path_quadratic_to(r, 50, 0, 0, 100));
    assert(fdk_path_close(r));
    cv = fdk_canvas_create(110, 130);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    long a = count_alpha(cv, NULL);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, r, FDK_FILL_NONZERO, 0xffffffff);
    long b = count_alpha(cv, NULL);
    assert(a == b);
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
    fdk_path_destroy(r);

    /* cubic arch: apex near y=25 */
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 0, 100));
    assert(fdk_path_cubic_to(p, 33, 0, 67, 0, 100, 100));
    assert(fdk_path_close(p));
    cv = fdk_canvas_create(110, 130);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    assert(lit(cv, 50, 50));
    assert(!lit(cv, 50, 20));
    assert(count_alpha(cv, NULL) > 4000);
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
}

static void test_caps(void)
{
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 40, 50));
    assert(fdk_path_line_to(p, 100, 50));

    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 10;

    fdk_canvas *cv = fdk_canvas_create(160, 120);
    fdk_canvas_clear(cv, 0);
    s.cap = FDK_CAP_BUTT;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(count_alpha(cv, NULL) == 60 * 10); /* exactly [40,100)x[45,55) */
    assert(!lit(cv, 39, 50) && !lit(cv, 100, 50));
    assert(lit(cv, 40, 50) && lit(cv, 99, 50));
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(160, 120);
    fdk_canvas_clear(cv, 0);
    s.cap = FDK_CAP_SQUARE;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    /* the square extends h=5: [35,105)x[45,55) */
    assert(count_alpha(cv, NULL) == 70 * 10);
    assert(lit(cv, 36, 45) && lit(cv, 104, 54));
    assert(!lit(cv, 34, 50) && !lit(cv, 105, 50));
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(160, 120);
    fdk_canvas_clear(cv, 0);
    s.cap = FDK_CAP_ROUND;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    long n = count_alpha(cv, NULL);
    /* 600 butt + two half-discs of area pi*25/2 ~ 39 each + AA fringe */
    assert(n > 650 && n < 700);
    assert(lit(cv, 102, 50) && lit(cv, 104, 50)); /* within h of the end */
    assert(!lit(cv, 106, 50) && !lit(cv, 103, 43)); /* beyond the arc */
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
}

static void test_joins(void)
{
    /* a right-angle elbow: east then north, corner at (80,80) */
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 40, 80));
    assert(fdk_path_line_to(p, 80, 80));
    assert(fdk_path_line_to(p, 80, 40));

    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 10;

    fdk_canvas *cv = fdk_canvas_create(128, 128);
    fdk_canvas_clear(cv, 0);
    s.join = FDK_JOIN_MITER;
    s.miter_limit = 4;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(lit(cv, 84, 84)); /* the miter tip reaches (85,85) */
    assert(lit(cv, 83, 83));
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(128, 128);
    fdk_canvas_clear(cv, 0);
    s.join = FDK_JOIN_BEVEL;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(!lit(cv, 84, 84)); /* the corner is cut across */
    assert(!lit(cv, 83, 83));
    assert(lit(cv, 82, 82));
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(128, 128);
    fdk_canvas_clear(cv, 0);
    s.join = FDK_JOIN_ROUND;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(!lit(cv, 84, 84)); /* the arc reaches only 83.54 diagonally */
    assert(lit(cv, 83, 83));  /* inside the radius-5 corner disc */
    fdk_canvas_destroy(cv);

    /* miter limit 1: every miter degenerates to a bevel */
    cv = fdk_canvas_create(128, 128);
    fdk_canvas_clear(cv, 0);
    s.join = FDK_JOIN_MITER;
    s.miter_limit = 1;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(!lit(cv, 84, 84));
    assert(lit(cv, 82, 82));
    fdk_canvas_destroy(cv);

    fdk_path_destroy(p);
}

static void test_dashes(void)
{
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 40, 60));
    assert(fdk_path_line_to(p, 140, 60));

    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 2;
    double dash[2] = { 10, 10 };
    s.dash = dash;
    s.dash_count = 2;

    fdk_canvas *cv = fdk_canvas_create(180, 120);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    /* on [40,50), off [50,60), ... five dashes of 10x2 */
    assert(count_alpha(cv, NULL) == 5 * 10 * 2);
    assert(lit(cv, 45, 60) && !lit(cv, 55, 60));
    assert(lit(cv, 65, 60) && !lit(cv, 75, 60));
    assert(lit(cv, 125, 60) && !lit(cv, 135, 60));
    fdk_canvas_destroy(cv);

    /* offset 5 shifts the phase: on [40,45), off [45,55), on [55,65) */
    cv = fdk_canvas_create(180, 120);
    fdk_canvas_clear(cv, 0);
    s.dash_offset = 5;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(!lit(cv, 47, 60));
    assert(lit(cv, 57, 60));
    assert(!lit(cv, 52, 60));
    fdk_canvas_destroy(cv);

    /* a negative offset wraps like a modulus: -5 == 15 for period 20 */
    fdk_canvas *a = fdk_canvas_create(180, 120);
    fdk_canvas *b = fdk_canvas_create(180, 120);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    s.dash_offset = -5;
    fdk_canvas_stroke_path(a, p, &s, 0xffffffff);
    s.dash_offset = 15;
    fdk_canvas_stroke_path(b, p, &s, 0xffffffff);
    assert(memcmp(fdk_canvas_pixels(a), fdk_canvas_pixels(b),
                  fdk_canvas_stride(a) * 120 * 4) == 0);
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);

    /* an odd count is used twice in a row, like SVG */
    double odd[3] = { 10, 4, 6 };
    double even[6] = { 10, 4, 6, 10, 4, 6 };
    a = fdk_canvas_create(180, 120);
    b = fdk_canvas_create(180, 120);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    s.dash = odd;
    s.dash_count = 3;
    s.dash_offset = 0;
    fdk_canvas_stroke_path(a, p, &s, 0xffffffff);
    s.dash = even;
    s.dash_count = 6;
    fdk_canvas_stroke_path(b, p, &s, 0xffffffff);
    assert(memcmp(fdk_canvas_pixels(a), fdk_canvas_pixels(b),
                  fdk_canvas_stride(a) * 120 * 4) == 0);
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);

    /* all-zero dash pattern strokes solid */
    double zero[2] = { 0, 0 };
    a = fdk_canvas_create(180, 120);
    b = fdk_canvas_create(180, 120);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    s.dash = zero;
    s.dash_count = 2;
    fdk_canvas_stroke_path(a, p, &s, 0xffffffff);
    s.dash = NULL;
    s.dash_count = 0;
    fdk_canvas_stroke_path(b, p, &s, 0xffffffff);
    assert(memcmp(fdk_canvas_pixels(a), fdk_canvas_pixels(b),
                  fdk_canvas_stride(a) * 120 * 4) == 0);
    assert(count_alpha(b, NULL) == 100 * 2);
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);

    /* a negative dash entry is rejected without drawing */
    double bad[2] = { 10, -4 };
    cv = fdk_canvas_create(180, 120);
    fdk_canvas_clear(cv, 0);
    s.dash = bad;
    s.dash_count = 2;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(count_alpha(cv, NULL) == 0);
    assert(fdk_last_error() && fdk_last_error()[0]);
    fdk_canvas_destroy(cv);

    /* fdk_path_stroke reports the same validation */
    fdk_path *out = fdk_path_create();
    assert(!fdk_path_stroke(p, &s, out));
    assert(fdk_path_command_count(out) == 0);
    fdk_path_destroy(out);
    fdk_path_destroy(p);
}

/* the 30x30 rectangle at (10,10), wound clockwise and closed, with its
 * start vertex `shift` units right of the top-left corner */
static void build_rect_from(fdk_path *p, double shift)
{
    assert(fdk_path_move_to(p, 10 + shift, 10));
    assert(fdk_path_line_to(p, 40, 10));
    assert(fdk_path_line_to(p, 40, 40));
    assert(fdk_path_line_to(p, 10, 40));
    assert(fdk_path_line_to(p, 10, 10));
    assert(fdk_path_close(p));
}

static bool same_pixels(const fdk_canvas *a, const fdk_canvas *b)
{
    return fdk_canvas_width(a) == fdk_canvas_width(b) &&
           fdk_canvas_height(a) == fdk_canvas_height(b) &&
           memcmp(fdk_canvas_pixels((fdk_canvas *)a),
                  fdk_canvas_pixels((fdk_canvas *)b),
                  (size_t)fdk_canvas_stride(a) * fdk_canvas_height(a) * 4) == 0;
}

/* dashed closed subpaths: a loop the dash never leaves strokes exactly
 * like the solid one, ink crossing the start vertex joins there instead
 * of butting two caps together, and only real gaps get caps */
static void test_dash_seams(void)
{
    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 6;
    s.join = FDK_JOIN_MITER;
    s.cap = FDK_CAP_BUTT;
    double ds[2] = { 200, 5 };
    s.dash = ds;
    s.dash_count = 2;

    /* the 120-unit perimeter fits inside the first 200-unit dash */
    fdk_path *p = fdk_path_create();
    build_rect_from(p, 0);
    fdk_canvas *solid = fdk_canvas_create(64, 64);
    fdk_canvas *dashed = fdk_canvas_create(64, 64);
    fdk_canvas_clear(solid, 0);
    fdk_canvas_clear(dashed, 0);
    fdk_stroke_style plain = s;
    plain.dash = NULL;
    plain.dash_count = 0;
    fdk_canvas_stroke_path(solid, p, &plain, 0xffffffff);
    fdk_canvas_stroke_path(dashed, p, &s, 0xffffffff);
    assert(count_alpha(solid, NULL) == 720);
    assert(lit(solid, 8, 8)); /* the miter tip at the start vertex */
    assert(same_pixels(solid, dashed));
    fdk_canvas_destroy(solid);
    fdk_canvas_destroy(dashed);

    /* a closed zero-length subpath draws nothing under a dash pattern
     * either; an open one next to it keeps its round-cap dot */
    fdk_path_destroy(p);
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 20, 20));
    assert(fdk_path_line_to(p, 20, 20));
    assert(fdk_path_close(p));
    assert(fdk_path_move_to(p, 40, 20));
    assert(fdk_path_line_to(p, 40, 20));
    fdk_path *dot = fdk_path_create();
    assert(fdk_path_move_to(dot, 40, 20));
    assert(fdk_path_line_to(dot, 40, 20));
    s.cap = FDK_CAP_ROUND;
    fdk_canvas *both = fdk_canvas_create(64, 64);
    fdk_canvas *one = fdk_canvas_create(64, 64);
    fdk_canvas_clear(both, 0);
    fdk_canvas_clear(one, 0);
    fdk_canvas_stroke_path(both, p, &s, 0xffffffff);
    fdk_canvas_stroke_path(one, dot, &s, 0xffffffff);
    assert(count_alpha(one, NULL) > 0);
    assert(!lit(both, 20, 20));
    assert(same_pixels(both, one));
    fdk_canvas_destroy(both);
    fdk_canvas_destroy(one);
    fdk_path_destroy(dot);
    fdk_path_destroy(p);

    /* zero-length dashes: the offset moves past the dot at the start
     * point instead of drawing it. Period 10: offsets 5, -5 and 15 place
     * the first dot at x=15; offsets 0 and 10 place it at x=10. */
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 10, 10));
    assert(fdk_path_line_to(p, 40, 10));
    double dots[2] = { 0, 10 };
    s.dash = dots;
    fdk_canvas *five = fdk_canvas_create(64, 64);
    fdk_canvas *zero = fdk_canvas_create(64, 64);
    fdk_canvas_clear(five, 0);
    fdk_canvas_clear(zero, 0);
    s.dash_offset = 5;
    fdk_canvas_stroke_path(five, p, &s, 0xffffffff);
    s.dash_offset = 0;
    fdk_canvas_stroke_path(zero, p, &s, 0xffffffff);
    assert(lit(zero, 10, 10) && lit(zero, 20, 10) && lit(zero, 30, 10));
    assert(!lit(zero, 15, 10) && !lit(zero, 25, 10) && !lit(zero, 35, 10));
    assert(!lit(five, 10, 10));
    assert(lit(five, 15, 10) && lit(five, 25, 10) && lit(five, 35, 10));
    assert(!lit(five, 20, 10) && !lit(five, 30, 10));
    fdk_canvas *other = fdk_canvas_create(64, 64);
    fdk_canvas_clear(other, 0);
    s.dash_offset = -5;
    fdk_canvas_stroke_path(other, p, &s, 0xffffffff);
    assert(same_pixels(five, other));
    fdk_canvas_destroy(other); /* clear() blends, so start fresh */
    other = fdk_canvas_create(64, 64);
    fdk_canvas_clear(other, 0);
    s.dash_offset = 15;
    fdk_canvas_stroke_path(other, p, &s, 0xffffffff);
    assert(same_pixels(five, other));
    fdk_canvas_destroy(other);
    other = fdk_canvas_create(64, 64);
    fdk_canvas_clear(other, 0);
    s.dash_offset = 10;
    fdk_canvas_stroke_path(other, p, &s, 0xffffffff);
    assert(same_pixels(zero, other));
    fdk_canvas_destroy(other);
    fdk_canvas_destroy(five);
    fdk_canvas_destroy(zero);

    /* partial wrap on the 120-unit perimeter with dash [30,10] (period
     * 40). A starts at (10,10) with offset 15, so ink crosses the start
     * vertex; B starts 15 units later at (25,10) with offset 30, which
     * anchors the identical dash placement with the start vertex inside
     * a gap. The two must render the same pixels. C and D do the same
     * with the roles exchanged: the gap sits at (10,10) for C. */
    double wrap[2] = { 30, 10 };
    s.dash = wrap;
    fdk_canvas *canvases[4];
    for (int style = 0; style < 2; style++) {
        s.join = style ? FDK_JOIN_ROUND : FDK_JOIN_MITER;
        s.cap = style ? FDK_CAP_ROUND : FDK_CAP_BUTT;
        for (int i = 0; i < 4; i++) {
            canvases[i] = fdk_canvas_create(64, 64);
            fdk_canvas_clear(canvases[i], 0);
            fdk_path *r = fdk_path_create();
            build_rect_from(r, i % 2 ? 15 : 0);
            s.dash_offset = i == 0 ? 15 : i == 1 ? 30 : i == 2 ? 30 : 5;
            fdk_canvas_stroke_path(canvases[i], r, &s, 0xffffffff);
            fdk_path_destroy(r);
        }
        assert(count_alpha(canvases[0], NULL) > 0);
        assert(same_pixels(canvases[0], canvases[1]));
        assert(same_pixels(canvases[2], canvases[3]));
        assert(!same_pixels(canvases[0], canvases[2]));
        for (int i = 0; i < 4; i++)
            fdk_canvas_destroy(canvases[i]);
    }

    /* multiple closed subpaths: the order of two rectangles with
     * different dash placements does not change the picture */
    fdk_path *ab = fdk_path_create();
    fdk_path *ba = fdk_path_create();
    build_rect_from(ab, 0);
    assert(fdk_path_move_to(ab, 50, 50));
    assert(fdk_path_line_to(ab, 90, 50));
    assert(fdk_path_line_to(ab, 90, 90));
    assert(fdk_path_line_to(ab, 50, 90));
    assert(fdk_path_close(ab));
    assert(fdk_path_move_to(ba, 50, 50));
    assert(fdk_path_line_to(ba, 90, 50));
    assert(fdk_path_line_to(ba, 90, 90));
    assert(fdk_path_line_to(ba, 50, 90));
    assert(fdk_path_close(ba));
    build_rect_from(ba, 0);
    fdk_canvas *cab = fdk_canvas_create(100, 100);
    fdk_canvas *cba = fdk_canvas_create(100, 100);
    fdk_canvas_clear(cab, 0);
    fdk_canvas_clear(cba, 0);
    s.join = FDK_JOIN_MITER;
    s.cap = FDK_CAP_BUTT;
    s.dash_offset = 15;
    fdk_canvas_stroke_path(cab, ab, &s, 0xffffffff);
    fdk_canvas_stroke_path(cba, ba, &s, 0xffffffff);
    assert(same_pixels(cab, cba));
    fdk_canvas_destroy(cab);
    fdk_canvas_destroy(cba);
    fdk_path_destroy(ab);
    fdk_path_destroy(ba);
    fdk_path_destroy(p);
}

static void test_degenerate(void)
{
    /* an empty path draws nothing and reports no damage */
    fdk_path *p = fdk_path_create();
    fdk_canvas *cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_rect taken[8];
    assert(fdk__canvas_take_damage(cv, taken, 8) == 1); /* the clear */
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    assert(count_alpha(cv, NULL) == 0);
    assert(fdk_canvas_damage_count(cv) == 0);
    fdk_path_destroy(p);

    /* move only: no ink, no damage */
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 10, 10));
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    fdk_canvas_stroke_path(cv, p, &(fdk_stroke_style)FDK_STROKE_STYLE_INIT,
                           0xffffffff);
    assert(count_alpha(cv, NULL) == 0);
    assert(fdk_canvas_damage_count(cv) == 0);
    fdk_path_destroy(p);

    /* close directly after move is legal but draws nothing */
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 20, 20));
    assert(fdk_path_close(p));
    fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, 0xffffffff);
    fdk_canvas_stroke_path(cv, p, &(fdk_stroke_style)FDK_STROKE_STYLE_INIT,
                           0xffffffff);
    assert(count_alpha(cv, NULL) == 0);
    assert(fdk_canvas_damage_count(cv) == 0);
    fdk_path_destroy(p);

    /* a zero-length segment is a dot with a round cap, nothing with
     * butt or square (note: clear() with a translucent color blends,
     * so each check starts a fresh canvas) */
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 30, 30));
    assert(fdk_path_line_to(p, 30, 30));
    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 8;
    s.cap = FDK_CAP_ROUND;
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(lit(cv, 30, 30));
    assert(lit(cv, 33, 30) && lit(cv, 30, 33));
    assert(!lit(cv, 35, 35)); /* beyond h=4 */
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(64, 64);
    s.cap = FDK_CAP_BUTT;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    s.cap = FDK_CAP_SQUARE;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(count_alpha(cv, NULL) == 0);
    fdk_canvas_destroy(cv);
    cv = fdk_canvas_create(64, 64);
    fdk_path_destroy(p);

    /* a closed zero-length subpath draws nothing even with round caps */
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 30, 30));
    assert(fdk_path_line_to(p, 30, 30));
    assert(fdk_path_close(p));
    s.cap = FDK_CAP_ROUND;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff); /* cv is still fresh */
    assert(count_alpha(cv, NULL) == 0);
    fdk_path_destroy(p);

    /* validation: NaN, infinity, out of range, wrong order */
    p = fdk_path_create();
    assert(!fdk_path_move_to(p, NAN, 10));
    assert(!fdk_path_move_to(p, 10, INFINITY));
    assert(!fdk_path_move_to(p, -70000, 0));
    assert(!fdk_path_move_to(p, 70000, 0));
    assert(fdk_path_command_count(p) == 0);
    assert(!fdk_path_line_to(p, 5, 5)); /* before any move */
    assert(!fdk_path_quadratic_to(p, 1, 1, 2, 2));
    assert(!fdk_path_cubic_to(p, 1, 1, 2, 2, 3, 3));
    assert(fdk_path_command_count(p) == 0);
    /* close without an open subpath */
    assert(!fdk_path_close(p));
    /* after the first valid move everything works again */
    assert(fdk_path_move_to(p, 1, 2));
    assert(fdk_path_line_to(p, 3, 4));
    assert(fdk_path_command_count(p) == 2);
    assert(fdk_last_error() && fdk_last_error()[0]);
    fdk_path_destroy(p);

    /* NULL arguments never crash */
    fdk_canvas_fill_path(NULL, NULL, FDK_FILL_NONZERO, 0xffffffff);
    fdk_canvas_fill_path(cv, NULL, FDK_FILL_NONZERO, 0xffffffff);
    fdk_canvas_stroke_path(NULL, NULL, NULL, 0xffffffff);
    fdk_canvas_stroke_path(cv, NULL, NULL, 0xffffffff);
    fdk_path_bounds(NULL, NULL, NULL, NULL, NULL);
    double x, y, w, h;
    fdk_path_bounds(NULL, &x, &y, &w, &h);
    assert(x == 0 && y == 0 && w == 0 && h == 0);
    fdk_path_command_count(NULL);
    fdk_path_reset(NULL);
    fdk_path_destroy(NULL);
    fdk_path_stroke(NULL, NULL, NULL);

    fdk_canvas_destroy(cv);
}

static void test_bounds(void)
{
    fdk_path *p = fdk_path_create();
    double x, y, w, h;
    fdk_path_bounds(p, &x, &y, &w, &h);
    assert(x == 0 && y == 0 && w == 0 && h == 0);
    assert(fdk_path_move_to(p, 10, 20));
    assert(fdk_path_line_to(p, 30, 20));
    assert(fdk_path_line_to(p, 30, 50));
    assert(fdk_path_line_to(p, 10, 50));
    fdk_path_bounds(p, &x, &y, &w, &h);
    assert(x == 10 && y == 20 && w == 20 && h == 30);
    /* a stroke extends by half the width plus the miter/caps */
    assert(fdk_path_close(p));
    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 4;
    fdk_path *out = fdk_path_create();
    assert(fdk_path_stroke(p, &s, out));
    fdk_path_bounds(out, &x, &y, &w, &h);
    /* the closed rectangle: h=2 outside each side; the corners are
     * right angles so the miter adds nothing beyond the offset box
     * (allow float dust from the line intersection) */
    assert(x >= 7.99 && x <= 8.01);
    assert(y >= 17.99 && y <= 18.01);
    assert(w >= 23.99 && w <= 24.01);
    assert(h >= 33.99 && h <= 34.01);
    fdk_path_destroy(out);
    fdk_path_destroy(p);
}

static void test_stroke_path_equivalence(void)
{
    /* fdk_canvas_stroke_path is the stroke outline filled nonzero */
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 20, 20));
    assert(fdk_path_quadratic_to(p, 60, 90, 100, 20));
    assert(fdk_path_line_to(p, 100, 60));
    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 7;
    s.cap = FDK_CAP_ROUND;
    s.join = FDK_JOIN_ROUND;
    double dash[2] = { 9, 5 };
    s.dash = dash;
    s.dash_count = 2;

    fdk_canvas *a = fdk_canvas_create(128, 128);
    fdk_canvas *b = fdk_canvas_create(128, 128);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    fdk_canvas_stroke_path(a, p, &s, 0xffc04020);
    fdk_path *out = fdk_path_create();
    assert(fdk_path_stroke(p, &s, out));
    fdk_canvas_fill_path(b, out, FDK_FILL_NONZERO, 0xffc04020);
    assert(memcmp(fdk_canvas_pixels(a), fdk_canvas_pixels(b),
                  fdk_canvas_stride(a) * 128 * 4) == 0);
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);
    fdk_path_destroy(out);
    fdk_path_destroy(p);
}

static void test_clip_and_damage(void)
{
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 10, 10));
    assert(fdk_path_line_to(p, 50, 10));
    assert(fdk_path_line_to(p, 50, 50));
    assert(fdk_path_line_to(p, 10, 50));
    assert(fdk_path_close(p));

    fdk_canvas *cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_rect taken[8];
    fdk__canvas_take_damage(cv, taken, 8);
    fdk_canvas_set_clip(cv, 20, 0, 64, 64); /* columns from 20 */
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffffffff);
    assert(!lit(cv, 15, 30)); /* left of the clip: untouched */
    assert(lit(cv, 25, 30));
    assert(lit(cv, 45, 45));
    assert(!lit(cv, 10, 45) && !lit(cv, 19, 45));
    /* the damage stays inside the clip */
    int n = fdk_canvas_damage_count(cv);
    assert(n >= 1);
    for (int i = 0; i < n; i++) {
        int dx, dy, dw, dh;
        fdk_canvas_damage_rect(cv, i, &dx, &dy, &dw, &dh);
        assert(dx >= 20 && dx + dw <= 64);
        assert(dy >= 0 && dy + dh <= 64);
    }
    /* a path fully outside the canvas damages nothing */
    fdk_canvas_clear(cv, 0);
    fdk__canvas_take_damage(cv, taken, 8);
    fdk_canvas_set_clip(cv, 0, 0, 0, 0);
    fdk_path *q = fdk_path_create();
    assert(fdk_path_move_to(q, 200, 200));
    assert(fdk_path_line_to(q, 260, 200));
    assert(fdk_path_line_to(q, 260, 260));
    assert(fdk_path_close(q));
    fdk_canvas_fill_path(cv, q, FDK_FILL_NONZERO, 0xffffffff);
    assert(fdk_canvas_damage_count(cv) == 0);
    fdk_path_destroy(q);
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
}

static void test_closed_stroke(void)
{
    /* a closed triangle strokes with joins at every corner and no
     * caps; the inside stays hollow */
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 30, 20));
    assert(fdk_path_line_to(p, 70, 20));
    assert(fdk_path_line_to(p, 30, 60));
    assert(fdk_path_close(p));

    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 6;
    s.join = FDK_JOIN_ROUND;
    fdk_canvas *cv = fdk_canvas_create(100, 100);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(lit(cv, 50, 22)); /* along the top edge */
    assert(!lit(cv, 38, 40)); /* inside the ring */
    assert(lit(cv, 30, 40));  /* the left edge */
    /* the corners are joined, not capped: the ring is continuous */
    assert(lit(cv, 30, 20));
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
}

static void test_reversal(void)
{
    /* an exact fold: round joins leave a dot at the fold, miter and
     * bevel do not */
    fdk_path *p = fdk_path_create();
    assert(fdk_path_move_to(p, 20, 50));
    assert(fdk_path_line_to(p, 80, 50));
    assert(fdk_path_line_to(p, 20, 50));

    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 10;
    fdk_canvas *cv = fdk_canvas_create(128, 128);
    fdk_canvas_clear(cv, 0);
    s.join = FDK_JOIN_ROUND;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(lit(cv, 80, 50)); /* the fold itself is inked either way */
    long round_n = count_alpha(cv, NULL);
    fdk_canvas_destroy(cv);

    cv = fdk_canvas_create(128, 128);
    fdk_canvas_clear(cv, 0);
    s.join = FDK_JOIN_BEVEL;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(lit(cv, 79, 50));  /* the retrace covers [20,80) x [45,55) */
    assert(!lit(cv, 80, 50)); /* nothing past the fold with a bevel */
    long bevel_n = count_alpha(cv, NULL);
    assert(bevel_n == 60 * 10); /* the retrace covers exactly the run */
    assert(round_n > bevel_n);   /* the fold dot adds its disc */
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
}

static void test_hammer(void)
{
    /* a large path exercises the dynamic arrays and stays correct */
    fdk_path *p = fdk_path_create();
    const int N = 20000;
    assert(fdk_path_move_to(p, 0, 0));
    for (int i = 1; i <= N; i++)
        assert(fdk_path_line_to(p, i % 300, (i % 17) * 5));
    fdk_canvas *cv = fdk_canvas_create(320, 240);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, 0xffffffff);
    assert(count_alpha(cv, NULL) > 1000);
    fdk_canvas_clear(cv, 0);
    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = 1.5;
    s.cap = FDK_CAP_ROUND;
    s.join = FDK_JOIN_ROUND;
    double dash[2] = { 5, 3 };
    s.dash = dash;
    s.dash_count = 2;
    fdk_canvas_stroke_path(cv, p, &s, 0xffffffff);
    assert(count_alpha(cv, NULL) > 1000);
    fdk_canvas_destroy(cv);
    fdk_path_destroy(p);
    assert(N == 20000);
}

int main(void)
{
    test_fill_rules();
    test_self_intersection();
    test_curves();
    test_caps();
    test_joins();
    test_dashes();
    test_dash_seams();
    test_degenerate();
    test_bounds();
    test_stroke_path_equivalence();
    test_clip_and_damage();
    test_closed_stroke();
    test_reversal();
    test_hammer();
    printf("path_regression: all checks passed\n");
    return 0;
}
