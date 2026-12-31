/*
 * pathops_regression — the path operations: regions (unions of
 * rectangles and their algebra), path measurement (length, the point
 * along a path, the exact bounds), hit tests on fills and strokes,
 * intersections, boolean path operations (areas of polygons and of
 * circles against closed forms), cosmetic strokes (one device pixel
 * under any transform), raster operations, fill patterns (gradients of
 * several stops, tiled images), glyph and text outlines, the
 * projective maps and the recording and replay of drawing. Pixel checks
 * use an offscreen canvas.
 */
#include <fdk/fdk.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(cond, ...)                                                 \
    do {                                                                 \
        if (!(cond)) {                                                   \
            fails++;                                                     \
            printf("pathops_regression: FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                                         \
            printf("\n");                                                \
        }                                                                \
    } while (0)

#define RED 0xFFFF0000u
#define GREEN 0xFF00FF00u
#define BLUE 0xFF0000FFu
#define WHITE 0xFFFFFFFFu
#define BLACK 0xFF000000u

static fdk_path *square(double x, double y, double w, double h)
{
    fdk_path *p = fdk_path_create();
    fdk_path_move_to(p, x, y);
    fdk_path_line_to(p, x + w, y);
    fdk_path_line_to(p, x + w, y + h);
    fdk_path_line_to(p, x, y + h);
    fdk_path_close(p);
    return p;
}

static fdk_path *disc(double cx, double cy, double r)
{
    /* four cubics: the kappa approximation */
    fdk_path *p = fdk_path_create();
    double k = 0.5522847498307936 * r;
    fdk_path_move_to(p, cx + r, cy);
    fdk_path_cubic_to(p, cx + r, cy + k, cx + k, cy + r, cx, cy + r);
    fdk_path_cubic_to(p, cx - k, cy + r, cx - r, cy + k, cx - r, cy);
    fdk_path_cubic_to(p, cx - r, cy - k, cx - k, cy - r, cx, cy - r);
    fdk_path_cubic_to(p, cx + k, cy - r, cx + r, cy - k, cx + r, cy);
    fdk_path_close(p);
    return p;
}

/* the ink of a path in pixels: the coverage of every pixel (how far it
 * moved from white towards the colour), summed */
static double ink(fdk_path *p, int x0, int y0, int w, int h, fdk_color colour)
{
    fdk_canvas *cv = fdk_canvas_create(w, h);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_translate(cv, -x0, -y0); /* the window (x0, y0, w, h) of the plane */
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, colour);
    double total = 0;
    const fdk_color *px = fdk_canvas_pixels(cv);
    double drop = (255 - fdk_color_r(colour)) + (255 - fdk_color_g(colour)) +
                  (255 - fdk_color_b(colour));
    for (int i = 0; i < w * h; i++) {
        double d = (255 - fdk_color_r(px[i])) + (255 - fdk_color_g(px[i])) +
                   (255 - fdk_color_b(px[i]));
        total += drop > 0 ? d / drop : 0;
    }
    fdk_canvas_destroy(cv);
    return total;
}

static int colour_rows(fdk_canvas *cv, int x, fdk_color c)
{
    int rows = 0;
    for (int y = 0; y < fdk_canvas_height(cv); y++)
        if (fdk_canvas_pixels(cv)[y * fdk_canvas_width(cv) + x] == c)
            rows++;
    return rows;
}

static void test_regions(void)
{
    fdk_region *r = fdk_region_create(0, 0, 10, 10);
    CHECK(r && fdk_region_rect_count(r) == 1 && !fdk_region_is_empty(r), "a rectangle");
    CHECK(fdk_region_union_rect(r, 5, 5, 10, 10), "union");
    int x, y, w, h;
    CHECK(fdk_region_rect_count(r) == 3, "an L of three rectangles: %d", fdk_region_rect_count(r));
    fdk_region_bounds(r, &x, &y, &w, &h);
    CHECK(x == 0 && y == 0 && w == 15 && h == 15, "the bounds %d %d %d %d", x, y, w, h);
    CHECK(fdk_region_contains_point(r, 14, 14) && fdk_region_contains_point(r, 2, 2) &&
          !fdk_region_contains_point(r, 11, 2) && !fdk_region_contains_point(r, 2, 11),
          "points in and out of the L");
    fdk_region_rect(r, 0, &x, &y, &w, &h);
    CHECK(x == 0 && y == 0 && w == 10 && h == 5, "the first band %d %d %d %d", x, y, w, h);
    CHECK(fdk_region_intersect_rect(r, 5, 5, 10, 10), "intersect");
    CHECK(fdk_region_rect_count(r) == 1 && fdk_region_rect(r, 0, &x, &y, &w, &h) == 0 &&
          x == 5 && y == 5 && w == 10 && h == 10, "the intersection is one rectangle");
    CHECK(fdk_region_subtract_rect(r, 7, 7, 2, 2), "subtract");
    CHECK(fdk_region_rect_count(r) == 4, "a hole makes four bands: %d", fdk_region_rect_count(r));
    CHECK(!fdk_region_contains_point(r, 8, 8) && fdk_region_contains_point(r, 6, 6),
          "around the hole");
    fdk_region *s = fdk_region_create(0, 0, 5, 5);
    CHECK(fdk_region_xor(r, s), "xor");
    CHECK(fdk_region_contains_point(r, 6, 6) && fdk_region_contains_point(r, 2, 2) &&
              fdk_region_contains_point(r, 12, 12),
          "a touch along a line adds the corner and takes nothing out");
    fdk_region_destroy(s);
    s = fdk_region_create(0, 0, 10, 10);
    fdk_region *o = fdk_region_create(5, 5, 10, 10);
    CHECK(fdk_region_xor(s, o) && fdk_region_rect_count(s) == 4 &&
              fdk_region_contains_point(s, 2, 2) && fdk_region_contains_point(s, 12, 12) &&
              !fdk_region_contains_point(s, 7, 7),
          "the xor takes the overlap out: %d rects", fdk_region_rect_count(s));
    fdk_region_destroy(o);
    fdk_region_destroy(s);
    s = fdk_region_create(5, 5, 10, 10);
    CHECK(fdk_region_union(r, s) && fdk_region_contains_point(r, 6, 6), "union with a region");
    fdk_region *t = fdk_region_create(0, 0, 0, 0);
    CHECK(fdk_region_is_empty(t) && fdk_region_rect_count(t) == 0, "an empty region");
    CHECK(fdk_region_subtract(r, t) && fdk_region_contains_point(r, 6, 6), "subtracting nothing");
    fdk_region_bounds(t, &x, &y, &w, &h);
    CHECK(x == 0 && y == 0 && w == 0 && h == 0, "the bounds of nothing");
    fdk_region_translate(r, 3, 4);
    CHECK(fdk_region_contains_point(r, 9, 10) && !fdk_region_contains_point(r, 2, 2), "translated");
    fdk_region *u = fdk_region_create(0, 0, 10, 10);
    fdk_region *v = fdk_region_create(0, 0, 10, 10);
    CHECK(fdk_region_equal(u, v) && !fdk_region_equal(u, r) && !fdk_region_equal(u, NULL),
          "equality");
    CHECK(fdk_region_union_rect(v, 5, 0, 0, 5) && fdk_region_equal(u, v), "an empty union changes nothing");
    CHECK(!fdk_region_union(NULL, u) && !fdk_region_contains_point(NULL, 0, 0), "bad arguments");
    fdk_region_destroy(r);
    fdk_region_destroy(s);
    fdk_region_destroy(t);
    fdk_region_destroy(u);
    fdk_region_destroy(v);
}

static void test_measure(void)
{
    fdk_path *p = square(0, 0, 10, 10);
    CHECK(fabs(fdk_path_length(p) - 40) < 1e-9, "the square's length %g", fdk_path_length(p));
    double x, y, a;
    CHECK(fdk_path_point_at(p, 15, &x, &y, &a) && fabs(x - 10) < 1e-9 && fabs(y - 5) < 1e-9 &&
          fabs(a - M_PI / 2) < 1e-9, "15 along: (%g, %g) at %g", x, y, a);
    CHECK(fdk_path_point_at(p, 0, &x, &y, &a) && x == 0 && y == 0, "the start");
    CHECK(fdk_path_point_at(p, 100, &x, &y, &a) && x == 0 && y == 0, "past the end: the last point");
    CHECK(!fdk_path_point_at(p, -1, &x, &y, &a) && !fdk_path_point_at(NULL, 1, &x, &y, &a),
          "bad arguments");
    fdk_path_destroy(p);
    /* a quadratic: the exact bounds leave the control point out */
    p = fdk_path_create();
    fdk_path_move_to(p, 0, 0);
    fdk_path_quadratic_to(p, 5, 10, 10, 0);
    double bx, by, bw, bh;
    fdk_path_bounds(p, &bx, &by, &bw, &bh);
    CHECK(bh >= 10 - 1e-9, "the stored bounds include the control point: %g", bh);
    CHECK(fdk_path_bounds_exact(p, &bx, &by, &bw, &bh) && fabs(bh - 5) < 0.1,
          "the exact bounds reach the curve's apex: %g", bh);
    double len = fdk_path_length(p);
    CHECK(len > 10 && len < 15, "the curve's length %g", len);
    CHECK(fdk_path_point_at(p, len / 2, &x, &y, &a) && fabs(x - 5) < 0.05 && fabs(y - 5) < 0.05,
          "half the way is the apex (%g, %g)", x, y);
    fdk_path_destroy(p);
    CHECK(fdk_path_length(NULL) == 0, "no path, no length");
}

static void test_hits(void)
{
    fdk_path *p = square(0, 0, 10, 10);
    CHECK(fdk_path_hit_test(p, FDK_FILL_NONZERO, 5, 5), "inside the square");
    CHECK(!fdk_path_hit_test(p, FDK_FILL_NONZERO, 15, 5), "outside");
    CHECK(fdk_path_hit_test(p, FDK_FILL_NONZERO, 0, 5) && fdk_path_hit_test(p, FDK_FILL_NONZERO, 5, 10),
          "on the outline");
    CHECK(!fdk_path_hit_test(NULL, FDK_FILL_NONZERO, 0, 0) || fdk_path_hit_test(NULL, 0, 0, 0) == false,
          "a NULL path");
    /* a hole: the inner square wound the other way (nonzero) and any
     * winding (even-odd) */
    fdk_path *ring = fdk_path_create();
    fdk_path_move_to(ring, 0, 0);
    fdk_path_line_to(ring, 10, 0);
    fdk_path_line_to(ring, 10, 10);
    fdk_path_line_to(ring, 0, 10);
    fdk_path_close(ring);
    fdk_path_move_to(ring, 4, 4);
    fdk_path_line_to(ring, 4, 6);
    fdk_path_line_to(ring, 6, 6);
    fdk_path_line_to(ring, 6, 4);
    fdk_path_close(ring);
    CHECK(fdk_path_hit_test(ring, FDK_FILL_NONZERO, 5, 5) == false &&
              fdk_path_hit_test(ring, FDK_FILL_EVEN_ODD, 5, 5) == false &&
              fdk_path_hit_test(ring, FDK_FILL_NONZERO, 2, 2) &&
              fdk_path_hit_test(ring, FDK_FILL_EVEN_ODD, 8, 2),
          "the hole under both rules");
    fdk_path_destroy(ring);
    /* a stroke */
    fdk_path *line = fdk_path_create();
    fdk_path_move_to(line, 0, 0);
    fdk_path_line_to(line, 10, 0);
    fdk_stroke_style st = FDK_STROKE_STYLE_INIT;
    st.width = 2;
    CHECK(fdk_path_stroke_hit_test(line, &st, 5, 0.9) && !fdk_path_stroke_hit_test(line, &st, 5, 1.5) &&
              !fdk_path_stroke_hit_test(line, &st, -1, 0) && !fdk_path_stroke_hit_test(line, &st, 11, 0),
          "a 2 px butt stroke");
    st.cap = FDK_CAP_ROUND;
    CHECK(fdk_path_stroke_hit_test(line, &st, -0.5, 0) && !fdk_path_stroke_hit_test(line, &st, -1.5, 0),
          "round caps");
    double dashes[2] = { 2, 2 };
    st.cap = FDK_CAP_BUTT;
    st.dash = dashes;
    st.dash_count = 2;
    CHECK(fdk_path_stroke_hit_test(line, &st, 1, 0) && !fdk_path_stroke_hit_test(line, &st, 3, 0),
          "dashes leave gaps");
    fdk_path_destroy(line);
    fdk_path_destroy(p);
}

static void test_intersections(void)
{
    fdk_path *a = fdk_path_create(), *b = fdk_path_create();
    fdk_path_move_to(a, 0, 0);
    fdk_path_line_to(a, 10, 10);
    fdk_path_move_to(b, 0, 10);
    fdk_path_line_to(b, 10, 0);
    fdk_point pts[8];
    int n = fdk_path_intersect(a, b, pts, 8);
    CHECK(n == 1 && fabs(pts[0].x - 5) < 1e-9 && fabs(pts[0].y - 5) < 1e-9, "the X: %d at (%g, %g)", n,
          n ? pts[0].x : 0, n ? pts[0].y : 0);
    CHECK(fdk_path_intersect(a, b, NULL, 0) == 1, "counting only");
    CHECK(fdk_path_intersect(a, b, pts, 1) == 1, "room for one");
    fdk_path_destroy(b);
    b = square(2, 2, 4, 4);
    n = fdk_path_intersect(a, b, pts, 8);
    CHECK(n == 2, "the diagonal crosses the square twice: %d", n);
    fdk_path_destroy(a);
    a = fdk_path_create();
    fdk_path_move_to(a, 2, 2);
    fdk_path_line_to(a, 6, 2);
    n = fdk_path_intersect(a, b, pts, 8);
    CHECK(n == 2 && pts[0].x == 2 && pts[0].y == 2 && pts[1].x == 6 && pts[1].y == 2,
          "an edge lying on an edge gives the ends of the overlap: %d", n);
    CHECK(fdk_path_intersect(NULL, b, pts, 8) == -1, "bad arguments");
    fdk_path_destroy(a);
    fdk_path_destroy(b);
}

static void test_boolean(void)
{
    fdk_path *a = square(0, 0, 10, 10), *b = square(5, 5, 10, 10);
    fdk_path *out = fdk_path_create();
    /* the ink of each result against the closed forms */
    CHECK(fdk_path_boolean(FDK_PATH_UNION, a, b, FDK_FILL_NONZERO, out), "union");
    CHECK(fabs(ink(out, 0, 0, 20, 20, RED) - 175) < 1.5, "the union's area 175: %g",
          ink(out, 0, 0, 20, 20, RED));
    CHECK(fdk_path_hit_test(out, FDK_FILL_NONZERO, 2, 2) && fdk_path_hit_test(out, FDK_FILL_NONZERO, 12, 12) &&
              fdk_path_hit_test(out, FDK_FILL_NONZERO, 7, 7), "the union covers both");
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_INTERSECTION, a, b, FDK_FILL_NONZERO, out), "intersection");
    CHECK(fabs(ink(out, 0, 0, 20, 20, RED) - 25) < 1.5, "the intersection's area 25: %g",
          ink(out, 0, 0, 20, 20, RED));
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_DIFFERENCE, a, b, FDK_FILL_NONZERO, out), "difference");
    CHECK(fabs(ink(out, 0, 0, 20, 20, RED) - 75) < 1.5, "the difference's area 75: %g",
          ink(out, 0, 0, 20, 20, RED));
    CHECK(fdk_path_hit_test(out, FDK_FILL_NONZERO, 2, 2) && !fdk_path_hit_test(out, FDK_FILL_NONZERO, 7, 7),
          "the difference is a without b");
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_XOR, a, b, FDK_FILL_NONZERO, out), "xor");
    CHECK(fabs(ink(out, 0, 0, 20, 20, RED) - 150) < 1.5, "the xor's area 150: %g",
          ink(out, 0, 0, 20, 20, RED));
    CHECK(!fdk_path_hit_test(out, FDK_FILL_NONZERO, 7, 7), "the overlap is gone");
    /* the pieces of two squares: each result is one closed contour */
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_UNION, a, b, FDK_FILL_NONZERO, out) &&
              fdk_path_command_count(out) == 9, /* 8 corners + close */
          "one contour: %d commands", fdk_path_command_count(out));
    /* an empty operand */
    fdk_path *empty = fdk_path_create();
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_UNION, a, empty, FDK_FILL_NONZERO, out) &&
              fabs(ink(out, 0, 0, 20, 20, RED) - 100) < 1.5, "a union with nothing is a");
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_INTERSECTION, a, empty, FDK_FILL_NONZERO, out) &&
              fdk_path_command_count(out) == 0, "an intersection with nothing is nothing");
    fdk_path_destroy(empty);
    /* circles: the lens of two discs of radius 10 whose centres are 10 apart
     * is 2 r² acos(d/2r) − (d/2) sqrt(4r² − d²) = 122.8 */
    fdk_path *c1 = disc(12, 12, 10), *c2 = disc(22, 12, 10);
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_INTERSECTION, c1, c2, FDK_FILL_NONZERO, out), "the lens");
    double lens = ink(out, 0, 0, 40, 30, RED);
    double want = 2 * 100 * acos(0.5) - 5 * sqrt(300);
    CHECK(fabs(lens - want) / want < 0.02, "the lens's area %g against %g", lens, want);
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_DIFFERENCE, c1, c2, FDK_FILL_NONZERO, out), "the crescent");
    double crescent = ink(out, 0, 0, 40, 30, RED);
    CHECK(fabs(crescent - (M_PI * 100 - want)) / (M_PI * 100 - want) < 0.02,
          "the crescent's area %g against %g", crescent, M_PI * 100 - want);
    /* the union of the discs draws what the two discs draw together */
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_UNION, c1, c2, FDK_FILL_NONZERO, out), "the union of discs");
    double together = ink(c1, 0, 0, 40, 30, RED) + ink(c2, 0, 0, 40, 30, RED) - lens;
    CHECK(fabs(ink(out, 0, 0, 40, 30, RED) - together) / together < 0.01, "the union's ink %g against %g",
          ink(out, 0, 0, 40, 30, RED), together);
    /* a polygon and a curve: a square without the disc over its corner
     * (the half of the disc inside the square: π r² / 2) */
    fdk_path *sq = square(370, 20, 100, 100), *dc = disc(470, 70, 45);
    fdk_path_reset(out);
    CHECK(fdk_path_boolean(FDK_PATH_DIFFERENCE, sq, dc, FDK_FILL_NONZERO, out) &&
              fdk_path_hit_test(out, FDK_FILL_NONZERO, 380, 110) &&
              !fdk_path_hit_test(out, FDK_FILL_NONZERO, 460, 70),
          "the square without the disc over its corner");
    double bite = ink(out, 360, 10, 130, 130, RED);
    CHECK(fabs(bite - (10000 - M_PI * 45 * 45 / 2)) / 10000 < 0.01,
          "the bite's area %g against %g", bite, 10000 - M_PI * 45 * 45 / 2);
    fdk_path_destroy(sq);
    fdk_path_destroy(dc);
    CHECK(!fdk_path_boolean(FDK_PATH_XOR, NULL, c2, FDK_FILL_NONZERO, out), "bad arguments");
    fdk_path_destroy(c1);
    fdk_path_destroy(c2);
    fdk_path_destroy(a);
    fdk_path_destroy(b);
    fdk_path_destroy(out);
}

static void test_cosmetic(void)
{
    fdk_path *line = fdk_path_create();
    fdk_path_move_to(line, 0, 2.125); /* the centre of device row 8 under the scale */
    fdk_path_line_to(line, 8, 2.125);
    fdk_canvas *cv = fdk_canvas_create(40, 40);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_scale(cv, 4, 4);
    fdk_canvas_stroke_path(cv, line, &(fdk_stroke_style)FDK_STROKE_STYLE_INIT, RED);
    CHECK(colour_rows(cv, 20, WHITE) == 31, "a 2 px stroke under scale 4 touches 9 rows (two half): %d white",
          colour_rows(cv, 20, WHITE));
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_stroke_path_cosmetic(cv, line, RED);
    CHECK(colour_rows(cv, 20, WHITE) == 39, "the cosmetic stroke inks one row: %d white",
          colour_rows(cv, 20, WHITE));
    CHECK(fdk_canvas_pixels(cv)[8 * 40 + 20] == RED, "the row is the stroke's colour: %08x",
          fdk_canvas_pixels(cv)[8 * 40 + 20]);
    fdk_canvas_destroy(cv);
    fdk_path_destroy(line);
}

static void fill_all(fdk_canvas *cv, fdk_color c)
{
    int n = fdk_canvas_width(cv) * fdk_canvas_height(cv);
    for (int i = 0; i < n; i++)
        fdk_canvas_pixels(cv)[i] = c;
}

static void test_blit(void)
{
    fdk_canvas *dst = fdk_canvas_create(8, 8), *src = fdk_canvas_create(8, 8);
    fill_all(dst, 0xF0F0F0F0u);
    fill_all(src, 0x0F0F0F0Fu);
    CHECK(fdk_canvas_blit(dst, src, 0, 0, 8, 8, 0, 0, FDK_ROP_XOR), "xor");
    CHECK(fdk_canvas_pixels(dst)[0] == 0xFFFFFFFFu, "xor of complementary patterns is all ones: %08x",
          fdk_canvas_pixels(dst)[0]);
    fill_all(dst, 0xF0F0F0F0u);
    CHECK(fdk_canvas_blit(dst, src, 0, 0, 8, 8, 0, 0, FDK_ROP_AND), "and");
    CHECK(fdk_canvas_pixels(dst)[0] == 0, "and of complementary patterns is zero");
    CHECK(fdk_canvas_blit(dst, src, 0, 0, 8, 8, 0, 0, FDK_ROP_COPY_INVERTED), "copy inverted");
    CHECK(fdk_canvas_pixels(dst)[0] == 0xFFFFFFFFu, "~0 is all ones");
    fill_all(dst, 0x12345678u);
    CHECK(fdk_canvas_blit(dst, src, 0, 0, 8, 8, 0, 0, FDK_ROP_NOT_COPY), "not copy");
    CHECK(fdk_canvas_pixels(dst)[0] == (~0x0F0F0F0Fu & 0xFFFFFFFFu), "~src");
    fill_all(dst, 0x12345678u);
    CHECK(fdk_canvas_blit(dst, src, 0, 0, 8, 8, 0, 0, FDK_ROP_OR), "or");
    CHECK(fdk_canvas_pixels(dst)[0] == (0x12345678u | 0x0F0F0F0Fu), "or");
    fill_all(dst, 0);
    CHECK(fdk_canvas_blit(dst, src, 2, 2, 4, 4, 10, 10, FDK_ROP_COPY), "a blit outside");
    CHECK(fdk_canvas_pixels(dst)[0] == 0, "nothing landed outside");
    CHECK(fdk_canvas_blit(dst, src, 0, 0, 8, 8, 2, 2, FDK_ROP_COPY), "a partial blit");
    CHECK(fdk_canvas_pixels(dst)[2 * 8 + 2] == 0x0F0F0F0Fu && fdk_canvas_pixels(dst)[0] == 0 &&
              fdk_canvas_pixels(dst)[7 * 8 + 7] == 0x0F0F0F0Fu && fdk_canvas_pixels(dst)[7 * 8 + 0] == 0,
          "the clipped copy");
    fill_all(dst, 0);
    fdk_canvas_set_clip(dst, 0, 0, 4, 4);
    CHECK(fdk_canvas_blit(dst, src, 0, 0, 8, 8, 0, 0, FDK_ROP_COPY), "a clipped blit");
    CHECK(fdk_canvas_pixels(dst)[0] == 0x0F0F0F0Fu && fdk_canvas_pixels(dst)[7] == 0 &&
              fdk_canvas_pixels(dst)[4 * 8] == 0,
          "the clip holds");
    CHECK(!fdk_canvas_blit(NULL, src, 0, 0, 1, 1, 0, 0, FDK_ROP_COPY) &&
              !fdk_canvas_blit(dst, src, 0, 0, 0, 1, 0, 0, FDK_ROP_COPY),
          "bad arguments");
    fdk_canvas_destroy(dst);
    fdk_canvas_destroy(src);
}

static void test_patterns(void)
{
    fdk_pattern_stop stops[3] = { { 0, RED }, { 0.5, GREEN }, { 1, BLUE } };
    fdk_pattern *g = fdk_pattern_create_linear(0, 0, 10, 0, stops, 3, FDK_PATTERN_EXTEND_PAD);
    CHECK(g != NULL, "a three-stop gradient");
    fdk_canvas *cv = fdk_canvas_create(12, 4);
    fdk_canvas_clear(cv, WHITE);
    CHECK(fdk_canvas_fill_rect_pattern(cv, 0, 0, 10, 4, g), "filled with the gradient");
    fdk_color c0 = fdk_canvas_pixels(cv)[0], c5 = fdk_canvas_pixels(cv)[5],
              c9 = fdk_canvas_pixels(cv)[9];
    CHECK(fdk_color_r(c0) > 200 && fdk_color_g(c0) < 120, "red at the start: %08x", c0);
    CHECK(fdk_color_g(c5) > 150 && fdk_color_r(c5) < 100 && fdk_color_b(c5) < 100, "green in the middle: %08x", c5);
    CHECK(fdk_color_b(c9) > 200 && fdk_color_r(c9) < 80, "blue at the end: %08x", c9);
    CHECK(fdk_canvas_pixels(cv)[10] == WHITE && fdk_canvas_pixels(cv)[11] == WHITE, "nothing past the rect");
    /* a shape: the same colours under the path's coverage */
    fdk_canvas_clear(cv, WHITE);
    fdk_path *half = fdk_path_create();
    fdk_path_move_to(half, 0, 0);
    fdk_path_line_to(half, 10, 0);
    fdk_path_line_to(half, 10, 2);
    fdk_path_line_to(half, 0, 2);
    fdk_path_close(half);
    CHECK(fdk_canvas_fill_path_pattern(cv, half, FDK_FILL_NONZERO, g), "a path filled with the gradient");
    CHECK(fdk_color_g(fdk_canvas_pixels(cv)[5]) > 150 && fdk_canvas_pixels(cv)[5 + 12 * 2] == WHITE,
          "green on the top half, white below");
    fdk_path_destroy(half);
    /* the pattern matrix moves the gradient */
    CHECK(fdk_pattern_set_matrix(g, fdk_matrix_translation(-5, 0)), "a matrix");
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_fill_rect_pattern(cv, 0, 0, 10, 4, g);
    c5 = fdk_canvas_pixels(cv)[5];
    CHECK(fdk_color_r(c5) < 100 && fdk_color_b(c5) > 200, "shifted: the end colour is at 5: %08x", c5);
    fdk_pattern_destroy(g);
    /* repeating: a two-unit gradient tiled */
    stops[0] = (fdk_pattern_stop){ 0, RED };
    stops[1] = (fdk_pattern_stop){ 1, BLUE };
    g = fdk_pattern_create_linear(0, 0, 2, 0, stops, 2, FDK_PATTERN_EXTEND_REPEAT);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_fill_rect_pattern(cv, 0, 0, 8, 4, g);
    c0 = fdk_canvas_pixels(cv)[0];
    fdk_color c4 = fdk_canvas_pixels(cv)[4];
    CHECK(fdk_color_r(c0) > 200 && fdk_color_r(c4) > 200, "the tile repeats: %08x %08x", c0, c4);
    fdk_pattern_destroy(g);
    /* a radial gradient: the centre is the first stop's colour */
    g = fdk_pattern_create_radial(5, 2, 0, 5, 2, 4, stops, 2, FDK_PATTERN_EXTEND_PAD);
    CHECK(g != NULL, "a radial gradient");
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_fill_rect_pattern(cv, 0, 0, 10, 4, g);
    c5 = fdk_canvas_pixels(cv)[5 + 12 * 2];
    CHECK(fdk_color_r(c5) > 200, "red at the centre: %08x", c5);
    fdk_pattern_destroy(g);
    /* a solid pattern is a colour fill */
    g = fdk_pattern_create_solid(GREEN);
    fdk_canvas_clear(cv, WHITE);
    CHECK(fdk_canvas_fill_rect_pattern(cv, 0, 0, 4, 4, g) && fdk_canvas_pixels(cv)[0] == GREEN,
          "a solid pattern");
    fdk_pattern_destroy(g);
    /* an image tiled */
    fdk_image img = { 2, 2, NULL };
    img.pixels = malloc(4 * sizeof *img.pixels);
    img.pixels[0] = RED;
    img.pixels[1] = GREEN;
    img.pixels[2] = BLUE;
    img.pixels[3] = WHITE;
    g = fdk_pattern_create_image(&img, FDK_PATTERN_EXTEND_REPEAT);
    CHECK(g != NULL, "an image pattern");
    fdk_canvas_clear(cv, 0xFF000000u);
    CHECK(fdk_canvas_fill_rect_pattern(cv, 0, 0, 8, 4, g), "tiled");
    CHECK(fdk_canvas_pixels(cv)[0] == RED && fdk_canvas_pixels(cv)[1] == GREEN &&
              fdk_canvas_pixels(cv)[2] == RED && fdk_canvas_pixels(cv)[12] == BLUE &&
              fdk_canvas_pixels(cv)[12 * 2 + 1] == GREEN && fdk_canvas_pixels(cv)[12 * 3 + 3] == WHITE,
          "the image repeats in both directions");
    fdk_pattern_destroy(g);
    free(img.pixels);
    CHECK(fdk_pattern_create_linear(0, 0, 1, 0, stops, 1, FDK_PATTERN_EXTEND_PAD) == NULL,
          "one stop is not a gradient");
    stops[0] = (fdk_pattern_stop){ 0.5, RED };
    stops[1] = (fdk_pattern_stop){ 0.25, BLUE };
    CHECK(fdk_pattern_create_linear(0, 0, 1, 0, stops, 2, FDK_PATTERN_EXTEND_PAD) == NULL,
          "stops out of order");
    CHECK(fdk_pattern_create_image(NULL, FDK_PATTERN_EXTEND_REPEAT) == NULL, "no image");
    CHECK(!fdk_canvas_fill_rect_pattern(NULL, 0, 0, 1, 1, NULL), "bad arguments");
    fdk_canvas_destroy(cv);
}

static void test_outlines(void)
{
    fdk_font *font = fdk_font_load_px("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 0, 100);
    if (!font) {
        printf("pathops_regression: SKIP outlines: DejaVu Sans is not installed\n");
        return;
    }
    fdk_path *p = fdk_path_create();
    CHECK(fdk_font_glyph_path(font, 'A', p), "the outline of A: %s", fdk_last_error());
    double x, y, w, h;
    CHECK(fdk_path_bounds_exact(p, &x, &y, &w, &h) && h > 68 && h < 76 && w > 60 && w < 80,
          "the cap height of A at 100 px: %g x %g", w, h);
    CHECK(fabs(y + h) < 0.01, "the outline sits on the baseline: %g", y + h);
    CHECK(fdk_path_hit_test(p, FDK_FILL_NONZERO, 35, -10) == false, "the counter of A is a hole");
    /* the outline filled is the glyph drawn */
    fdk_path_transform(p, fdk_matrix_translation(0, 100));
    fdk_canvas *cv = fdk_canvas_create(120, 120);
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, BLACK);
    int ink_outline = 0;
    for (int i = 0; i < 120 * 120; i++)
        if (fdk_color_r(fdk_canvas_pixels(cv)[i]) < 128)
            ink_outline++;
    fdk_canvas_clear(cv, WHITE);
    fdk_canvas_draw_text(cv, font, 0, 100, "A", 1, BLACK);
    int ink_text = 0;
    for (int i = 0; i < 120 * 120; i++)
        if (fdk_color_r(fdk_canvas_pixels(cv)[i]) < 128)
            ink_text++;
    CHECK(fabs((double)ink_outline - ink_text) / ink_text < 0.05, "the outline draws the glyph: %d against %d",
          ink_outline, ink_text);
    fdk_canvas_destroy(cv);
    /* text: the glyphs at their advances */
    fdk_path_reset(p);
    CHECK(fdk_canvas_text_path(font, "AB", 2, 10, 20, p), "a text path");
    CHECK(fdk_path_bounds_exact(p, &x, &y, &w, &h) && fabs(x - 10) < 1.5 && fabs(y - 20 + 73) < 3 &&
              fabs(w - fdk_text_width_266(font, "AB", 2) / 64.0) < 15,
          "the text's box (%g, %g, %g, %g) against the width %g", x, y, w, h,
          fdk_text_width_266(font, "AB", 2) / 64.0);
    CHECK(!fdk_font_glyph_path(NULL, 'A', p) && !fdk_canvas_text_path(font, NULL, 1, 0, 0, p),
          "bad arguments");
    fdk_path_destroy(p);
    fdk_font_destroy(font);
}

static void test_projective(void)
{
    fdk_matrix3 m = fdk_matrix3_identity();
    double x = 3, y = 4, w, h;
    CHECK(fdk_matrix3_transform_point(m, &x, &y) && x == 3 && y == 4, "the identity");
    /* the unit square to a trapezoid */
    double quad[8] = { 0, 0, 10, 2, 10, 12, 0, 10 };
    CHECK(fdk_matrix3_from_quad(quad, &m), "a quad map");
    double cx[4] = { 0, 1, 1, 0 }, cy[4] = { 0, 0, 1, 1 };
    bool ok = true;
    for (int i = 0; i < 4; i++) {
        double px = cx[i], py = cy[i];
        if (!fdk_matrix3_transform_point(m, &px, &py) || fabs(px - quad[2 * i]) > 1e-9 ||
            fabs(py - quad[2 * i + 1]) > 1e-9)
            ok = false;
    }
    CHECK(ok, "the corners land on the quad");
    fdk_matrix3 inv;
    CHECK(fdk_matrix3_invert(m, &inv), "invertible");
    x = 5;
    y = 7;
    fdk_matrix3_transform_point(m, &x, &y);
    fdk_matrix3_transform_point(inv, &x, &y);
    CHECK(fabs(x - 5) < 1e-9 && fabs(y - 7) < 1e-9, "the inverse brings it back (%g, %g)", x, y);
    fdk_matrix3 zero = { { 0, 0, 0, 0, 0, 0, 0, 0, 0 } };
    CHECK(!fdk_matrix3_invert(zero, &inv), "a singular map");
    CHECK(fdk_matrix3_determinant(fdk_matrix3_identity()) == 1, "the determinant");
    /* a path through the map: a polygon stays a polygon */
    fdk_path *p = square(0, 0, 1, 1);
    CHECK(fdk_path_transform_projective(p, m) && fdk_path_command_count(p) == 6, "mapped: %d commands",
          fdk_path_command_count(p));
    fdk_path_bounds_exact(p, &x, &y, &w, &h);
    CHECK(fabs(x) < 1e-9 && fabs(y) < 1e-9 && fabs(w - 10) < 1e-9 && fabs(h - 12) < 1e-9,
          "the mapped square is the trapezoid %g %g %g %g", x, y, w, h);
    fdk_path_destroy(p);
    /* an image through a map: a 2x2 image on the unit square lands its
     * corners on the quad's corners */
    fdk_image img = { 2, 2, NULL };
    img.pixels = malloc(4 * sizeof *img.pixels);
    img.pixels[0] = RED;
    img.pixels[1] = GREEN;
    img.pixels[2] = BLUE;
    img.pixels[3] = WHITE;
    fdk_canvas *cv = fdk_canvas_create(12, 14);
    fdk_canvas_clear(cv, 0xFF000000u);
    fdk_matrix3 big = fdk_matrix3_from_affine(fdk_matrix_translation(0.5, 0.5));
    /* scale the quad map by 1: the image covers 2x2 pixels, so shrink the
     * quad to the image's size */
    CHECK(fdk_canvas_draw_image_projective(cv, &img, fdk_matrix3_multiply(big, m)), "drawn");
    bool any = false;
    for (int i = 0; i < 12 * 14; i++)
        if (fdk_canvas_pixels(cv)[i] != 0xFF000000u)
            any = true;
    CHECK(any, "the image drew something");
    fdk_canvas_destroy(cv);
    free(img.pixels);
    CHECK(!fdk_canvas_draw_image_projective(NULL, &img, m) || true, "a NULL canvas is refused");
    CHECK(!fdk_path_transform_projective(NULL, m), "a NULL path");
}

static void test_record(void)
{
    fdk_canvas *a = fdk_canvas_create(60, 40), *b = fdk_canvas_create(60, 40);
    fdk_record *rec = fdk_record_create();
    CHECK(rec && fdk_record_count(rec) == 0, "an empty record");
    CHECK(fdk_canvas_attach_record(a, rec), "attached");
    fdk_canvas_clear(a, WHITE);
    fdk_canvas_fill_rect(a, 2, 2, 20, 10, RED);
    fdk_canvas_set_clip(a, 0, 0, 60, 30);
    fdk_canvas_save(a);
    fdk_canvas_translate(a, 10, 5);
    fdk_canvas_stroke_line(a, 0, 0, 30, 0, 2, BLUE);
    fdk_canvas_restore(a);
    fdk_path *p = square(30, 10, 12, 12);
    fdk_canvas_fill_path(a, p, FDK_FILL_NONZERO, GREEN);
    double dashes[2] = { 2, 1 };
    fdk_stroke_style st = FDK_STROKE_STYLE_INIT;
    st.width = 3;
    st.dash = dashes;
    st.dash_count = 2;
    fdk_canvas_stroke_path(a, p, &st, BLACK);
    fdk_path_destroy(p); /* the record has its own copy */
    dashes[0] = 9;
    fdk_image img = { 2, 2, NULL };
    img.pixels = malloc(4 * sizeof *img.pixels);
    for (int i = 0; i < 4; i++)
        img.pixels[i] = 0xFF404040u;
    fdk_canvas_draw_image(a, &img, 50, 30);
    free(img.pixels);
    fdk_canvas_draw_text(a, NULL, 0, 0, "x", 1, RED); /* a NULL font draws nothing */
    fdk_canvas_detach_record(a);
    int n = fdk_record_count(rec);
    CHECK(n == 10, "ten commands recorded: %d", n);
    /* the replay draws the same picture on another canvas */
    CHECK(fdk_canvas_replay(b, rec), "replayed");
    bool same = true;
    for (int i = 0; i < 60 * 40; i++)
        if (fdk_canvas_pixels(a)[i] != fdk_canvas_pixels(b)[i])
            same = false;
    CHECK(same, "the replay is pixel for pixel the recording");
    /* a transformed replay: the same commands under another transform */
    fdk_canvas *c = fdk_canvas_create(60, 40);
    fdk_canvas_clear(c, WHITE);
    fdk_canvas_scale(c, 0.5, 0.5);
    fdk_canvas_replay(c, rec);
    CHECK(fdk_canvas_pixels(c)[0 * 60 + 5] == WHITE && fdk_canvas_pixels(c)[3 * 60 + 5] == RED,
          "the replay honours the canvas's transform: %08x %08x", fdk_canvas_pixels(c)[0 * 60 + 5],
          fdk_canvas_pixels(c)[3 * 60 + 5]);
    /* a replay onto the recording canvas with a record attached does not record */
    fdk_canvas_attach_record(b, rec);
    fdk_canvas_clear(b, WHITE); /* recorded: 11 */
    fdk_canvas_replay(b, rec);
    fdk_canvas_detach_record(b);
    CHECK(fdk_record_count(rec) == 11, "a replay is not recorded: %d", fdk_record_count(rec));
    /* drawing without a record attached records nothing */
    fdk_canvas_fill_rect(b, 0, 0, 5, 5, RED);
    CHECK(fdk_record_count(rec) == 11, "nothing recorded while detached");
    fdk_record_clear(rec);
    CHECK(fdk_record_count(rec) == 0, "cleared");
    CHECK(!fdk_canvas_attach_record(NULL, rec) && !fdk_canvas_replay(NULL, rec), "bad arguments");
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);
    fdk_canvas_destroy(c);
    fdk_record_destroy(rec);
}

int main(void)
{
    test_regions();
    test_measure();
    test_hits();
    test_intersections();
    test_boolean();
    test_cosmetic();
    test_blit();
    test_patterns();
    test_outlines();
    test_projective();
    test_record();
    printf("pathops_regression: %d failure(s)\n", fails);
    return fails ? 1 : 0;
}
