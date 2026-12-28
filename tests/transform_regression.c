/*
 * transform_regression — pixel checks for canvas affine transforms:
 * matrix algebra, the canvas transform and its save/restore stack,
 * paths and strokes under translation, rotation, nonuniform scaling
 * and arbitrary matrices, the shape helpers, gradients, images,
 * clipping and damage tracking, and the untouched identity output.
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

static bool lit(const fdk_canvas *cv, int x, int y)
{
    return (px(cv, x, y) & 0xff000000u) != 0;
}

static long count_alpha(const fdk_canvas *cv)
{
    long n = 0;
    for (int y = 0; y < fdk_canvas_height(cv); y++)
        for (int x = 0; x < fdk_canvas_width(cv); x++)
            n += (px(cv, x, y) >> 24) != 0;
    return n;
}

static bool same_pixels(const fdk_canvas *a, const fdk_canvas *b)
{
    return fdk_canvas_width(a) == fdk_canvas_width(b) &&
           fdk_canvas_height(a) == fdk_canvas_height(b) &&
           memcmp(fdk_canvas_pixels((fdk_canvas *)a),
                  fdk_canvas_pixels((fdk_canvas *)b),
                  (size_t)fdk_canvas_stride(a) * fdk_canvas_height(a) * 4) == 0;
}

static void rect_path(fdk_path *p, double x, double y, double w, double h)
{
    assert(fdk_path_move_to(p, x, y));
    assert(fdk_path_line_to(p, x + w, y));
    assert(fdk_path_line_to(p, x + w, y + h));
    assert(fdk_path_line_to(p, x, y + h));
    assert(fdk_path_close(p));
}

static bool near(double a, double b, double eps)
{
    return fabs(a - b) < eps;
}

static void test_matrix_algebra(void)
{
    fdk_matrix id = fdk_matrix_identity();
    assert(fdk_matrix_is_identity(id));
    assert(fdk_matrix_is_identity((fdk_matrix)FDK_MATRIX_IDENTITY));
    assert(!fdk_matrix_is_identity(fdk_matrix_translation(1, 0)));

    /* the row-major convention: x' = a*x + c*y + e, y' = b*x + d*y + f */
    fdk_matrix m = { 2, 3, 4, 5, 6, 7 };
    double x = 10, y = 100;
    fdk_matrix_transform_point(m, &x, &y);
    assert(x == 2 * 10 + 4 * 100 + 6 && y == 3 * 10 + 5 * 100 + 7);
    x = 10;
    y = 100;
    fdk_matrix_transform_distance(m, &x, &y);
    assert(x == 2 * 10 + 4 * 100 && y == 3 * 10 + 5 * 100);

    /* translate(3,4) then scale(2,10): the product applies the
     * translation first, so (0,0) lands on (6,40) */
    fdk_matrix t = fdk_matrix_translation(3, 4);
    fdk_matrix s = fdk_matrix_scaling(2, 10);
    fdk_matrix ts = fdk_matrix_multiply(s, t);
    x = 0;
    y = 0;
    fdk_matrix_transform_point(ts, &x, &y);
    assert(x == 6 && y == 40);
    /* the other order moves by scaled units */
    fdk_matrix st = fdk_matrix_multiply(t, s);
    x = 0;
    y = 0;
    fdk_matrix_transform_point(st, &x, &y);
    assert(x == 3 && y == 4);

    /* identity times anything is that thing */
    fdk_matrix it = fdk_matrix_multiply(id, t);
    assert(it.a == t.a && it.b == t.b && it.c == t.c && it.d == t.d &&
           it.e == t.e && it.f == t.f);
    fdk_matrix ti = fdk_matrix_multiply(t, id);
    assert(memcmp(&ti, &t, sizeof t) == 0);

    /* rotation by 90 degrees maps (1,0) to (0,1): clockwise on screen */
    fdk_matrix r = fdk_matrix_rotation(M_PI / 2);
    x = 1;
    y = 0;
    fdk_matrix_transform_point(r, &x, &y);
    assert(near(x, 0, 1e-12) && near(y, 1, 1e-12));
    assert(near(fdk_matrix_determinant(r), 1, 1e-12));

    /* inverses: every invertible matrix composed with its inverse is
     * the identity; a singular one is refused */
    fdk_matrix inv;
    assert(fdk_matrix_invert(m, &inv));
    fdk_matrix mm = fdk_matrix_multiply(m, inv);
    assert(near(mm.a, 1, 1e-12) && near(mm.b, 0, 1e-12) &&
           near(mm.c, 0, 1e-12) && near(mm.d, 1, 1e-12) &&
           near(mm.e, 0, 1e-12) && near(mm.f, 0, 1e-12));
    x = 10;
    y = 100;
    fdk_matrix_transform_point(m, &x, &y);
    fdk_matrix_transform_point(inv, &x, &y);
    assert(near(x, 10, 1e-9) && near(y, 100, 1e-9));
    assert(!fdk_matrix_invert(fdk_matrix_scaling(0, 1), &inv));
    assert(fdk_last_error() && fdk_last_error()[0]);
    assert(!fdk_matrix_invert(m, NULL));
    assert(fdk_matrix_determinant(fdk_matrix_scaling(0, 1)) == 0);
}

static void test_canvas_state(void)
{
    fdk_canvas *cv = fdk_canvas_create(32, 32);
    assert(fdk_matrix_is_identity(fdk_canvas_get_matrix(cv)));
    assert(fdk_canvas_save_depth(cv) == 0);
    assert(!fdk_canvas_restore(cv)); /* nothing to restore */
    assert(fdk_last_error() && fdk_last_error()[0]);

    /* the canvas operations post-multiply: translate then scale moves
     * by scaled units (the translation is applied first) */
    assert(fdk_canvas_translate(cv, 3, 4));
    assert(fdk_canvas_scale(cv, 2, 10));
    fdk_matrix m = fdk_canvas_get_matrix(cv);
    assert(m.a == 2 && m.d == 10 && m.e == 3 && m.f == 4);
    double dx, dy;
    fdk_canvas_user_to_device(cv, 0, 0, &dx, &dy);
    assert(dx == 3 && dy == 4);
    fdk_canvas_user_to_device(cv, 1, 1, &dx, &dy);
    assert(dx == 5 && dy == 14);
    double ux, uy;
    assert(fdk_canvas_device_to_user(cv, 5, 14, &ux, &uy));
    assert(near(ux, 1, 1e-12) && near(uy, 1, 1e-12));

    /* nested state: save, change, restore */
    assert(fdk_canvas_save(cv));
    assert(fdk_canvas_save_depth(cv) == 1);
    assert(fdk_canvas_rotate(cv, M_PI / 2));
    assert(!fdk_matrix_is_identity(fdk_canvas_get_matrix(cv)));
    fdk_canvas_set_clip(cv, 4, 5, 6, 7);
    assert(fdk_canvas_save(cv));
    assert(fdk_canvas_scale(cv, 0, 0));
    fdk_canvas_set_clip(cv, 0, 0, 1, 1);
    assert(fdk_canvas_restore(cv));
    int cx, cy, cw, ch;
    fdk_canvas_get_clip(cv, &cx, &cy, &cw, &ch);
    assert(cx == 4 && cy == 5 && cw == 6 && ch == 7);
    fdk_canvas_reset_matrix(cv);
    assert(fdk_matrix_is_identity(fdk_canvas_get_matrix(cv)));
    assert(fdk_canvas_restore(cv));
    assert(fdk_canvas_save_depth(cv) == 0);
    m = fdk_canvas_get_matrix(cv);
    /* back to translate(3,4) scale(2,10), the state before the rotation */
    assert(near(m.a, 2, 1e-12) && near(m.b, 0, 1e-12) &&
           near(m.c, 0, 1e-12) && near(m.d, 10, 1e-12) && m.e == 3 && m.f == 4);
    fdk_canvas_get_clip(cv, &cx, &cy, &cw, &ch);
    assert(cx == 0 && cy == 0 && cw == 32 && ch == 32);
    assert(!fdk_canvas_restore(cv));

    /* set_matrix replaces, including the identity */
    fdk_canvas_set_matrix(cv, fdk_matrix_translation(1, 2));
    m = fdk_canvas_get_matrix(cv);
    assert(m.a == 1 && m.d == 1 && m.e == 1 && m.f == 2);
    fdk_canvas_set_matrix(cv, fdk_matrix_identity());
    assert(fdk_matrix_is_identity(fdk_canvas_get_matrix(cv)));

    /* non-finite matrices never change the state */
    fdk_matrix bad = { NAN, 0, 0, 1, 0, 0 };
    fdk_canvas_set_matrix(cv, bad);
    assert(fdk_matrix_is_identity(fdk_canvas_get_matrix(cv)));
    assert(fdk_last_error() && fdk_last_error()[0]);
    assert(!fdk_canvas_translate(cv, INFINITY, 0));
    assert(!fdk_canvas_scale(cv, 0, NAN));
    assert(!fdk_canvas_rotate(cv, NAN));
    assert(!fdk_canvas_transform(cv, bad));
    assert(fdk_matrix_is_identity(fdk_canvas_get_matrix(cv)));
    fdk_canvas_set_matrix(cv, (fdk_matrix)FDK_MATRIX_IDENTITY);

    /* singular transforms: user_to_device still works, the inverse
     * does not, and drawing collapses to nothing without damage */
    assert(fdk_canvas_scale(cv, 0, 1));
    fdk_canvas_user_to_device(cv, 5, 5, &dx, &dy);
    assert(dx == 0 && dy == 5);
    assert(!fdk_canvas_device_to_user(cv, 5, 5, &ux, &uy));
    fdk_rect taken[4];
    assert(fdk__canvas_take_damage(cv, taken, 4) == 1);
    fdk_canvas_fill_rect(cv, 0, 0, 20, 20, 0xffffffff);
    assert(count_alpha(cv) == 0);
    assert(fdk_canvas_damage_count(cv) == 0);
    fdk_canvas_reset_matrix(cv);

    /* a full save stack refuses the 65th save and stays usable */
    int depth = 0;
    while (fdk_canvas_save(cv))
        depth++;
    assert(depth == 64);
    assert(fdk_last_error() && fdk_last_error()[0]);
    while (fdk_canvas_restore(cv))
        ;
    assert(fdk_canvas_save_depth(cv) == 0);

    /* NULL arguments never crash */
    fdk_canvas_reset_matrix(NULL);
    fdk_canvas_set_matrix(NULL, fdk_matrix_identity());
    assert(fdk_matrix_is_identity(fdk_canvas_get_matrix(NULL)));
    assert(!fdk_canvas_translate(NULL, 1, 1));
    assert(!fdk_canvas_save(NULL));
    assert(!fdk_canvas_restore(NULL));
    assert(fdk_canvas_save_depth(NULL) == 0);
    fdk_canvas_user_to_device(NULL, 1, 2, &dx, &dy);
    assert(dx == 1 && dy == 2);
    fdk_canvas_destroy(cv);
}

/* the identity output of every primitive is unchanged: the same
 * drawing with and without save/restore around it */
static void test_identity_preserved(void)
{
    fdk_canvas *a = fdk_canvas_create(80, 80);
    fdk_canvas *b = fdk_canvas_create(80, 80);
    fdk_canvas_clear(a, 0xff102030);
    fdk_canvas_clear(b, 0xff102030);
    fdk_path *p = fdk_path_create();
    rect_path(p, 10, 10, 30, 20);
    fdk_path *k = fdk_path_create();
    assert(fdk_path_move_to(k, 5, 60));
    assert(fdk_path_cubic_to(k, 20, 20, 50, 80, 70, 40));
    double dash[2] = { 6, 3 };
    fdk_stroke_style st = FDK_STROKE_STYLE_INIT;
    st.width = 5;
    st.dash = dash;
    st.dash_count = 2;
    st.cap = FDK_CAP_ROUND;
    for (int round = 0; round < 2; round++) {
        fdk_canvas *cv = round ? b : a;
        if (round) {
            assert(fdk_canvas_save(cv));
            assert(fdk_canvas_translate(cv, 0, 0));
            assert(fdk_canvas_restore(cv));
            assert(fdk_canvas_save(cv));
            assert(fdk_canvas_rotate(cv, 0));
            assert(fdk_canvas_restore(cv));
            assert(fdk_canvas_transform(cv, fdk_matrix_identity()));
        }
        fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, 0xffcccccc);
        fdk_canvas_fill_path(cv, k, FDK_FILL_EVEN_ODD, 0x80ff0000);
        fdk_canvas_stroke_path(cv, k, &st, 0xff00ff00);
        fdk_canvas_fill_rect(cv, 50, 5, 20, 10, 0xff0000ff);
        fdk_canvas_draw_rect(cv, 50, 20, 20, 10, 0xffffffff);
        fdk_canvas_draw_line(cv, 5, 50, 30, 55, 0xffff00ff);
        fdk_canvas_draw_line(cv, 5, 52, 30, 52, 0xffff00ff);
        fdk_canvas_draw_circle(cv, 60, 60, 10, 0xffffffff);
        fdk_canvas_fill_circle(cv, 20, 70, 5, 0xff00ffff);
        fdk_canvas_fill_round_rect(cv, 40, 40, 20, 10, 4, 0x80ffffff);
        fdk_canvas_draw_round_rect(cv, 42, 42, 16, 6, 3, 1.5, 0xff000000);
        fdk_canvas_fill_disc(cv, 70, 70, 4, 0xff00ff00);
        fdk_canvas_draw_ring(cv, 70, 70, 6, 1, 0xff00ff00);
        fdk_canvas_stroke_line(cv, 10, 5, 30, 8, 3, 0xff0088ff);
        fdk_canvas_gradient(cv, (fdk_round_box){ 2, 2, 6, 6, { 0 } },
                            (fdk_gradient){ 2, 2, 8, 8, 0xffff0000, 0xff0000ff, false });
        fdk_canvas_shadow(cv, (fdk_round_box){ 12, 12, 20, 10, { 3 } }, 2, 2, 2,
                          false, 0x80000000);
        fdk_image img = { 2, 2, (uint32_t[]){ 0xffff0000, 0x8000ff00, 0xff0000ff,
                                              0x00ffffff } };
        fdk_canvas_draw_image(cv, &img, 60, 30);
    }
    assert(same_pixels(a, b));
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);
    fdk_path_destroy(k);
    fdk_path_destroy(p);
}

static long ink(const fdk_canvas *cv)
{
    long n = 0;
    for (int y = 0; y < fdk_canvas_height(cv); y++)
        for (int x = 0; x < fdk_canvas_width(cv); x++)
            n += px(cv, x, y) >> 24;
    return n;
}

/* every channel of every pixel within `tol` of the other canvas, and
 * the total ink within half a percent */
static bool close_pixels(const fdk_canvas *a, const fdk_canvas *b, unsigned tol)
{
    if (fdk_canvas_width(a) != fdk_canvas_width(b) ||
        fdk_canvas_height(a) != fdk_canvas_height(b))
        return false;
    for (int y = 0; y < fdk_canvas_height(a); y++)
        for (int x = 0; x < fdk_canvas_width(a); x++) {
            fdk_color ca = px(a, x, y), cb = px(b, x, y);
            for (int shift = 0; shift <= 24; shift += 8) {
                unsigned da = (ca >> shift) & 0xff, db = (cb >> shift) & 0xff;
                unsigned d = da > db ? da - db : db - da;
                if (d > tol)
                    return false;
            }
        }
    long ia = ink(a), ib = ink(b);
    return labs(ia - ib) * 200L <= ia + 1;
}

/* the bounding box of the lit pixels; false when nothing is lit */
static bool lit_bounds(const fdk_canvas *cv, int *x0, int *y0, int *x1,
                       int *y1)
{
    bool any = false;
    for (int y = 0; y < fdk_canvas_height(cv); y++)
        for (int x = 0; x < fdk_canvas_width(cv); x++) {
            if (!lit(cv, x, y))
                continue;
            if (!any) {
                *x0 = *x1 = x;
                *y0 = *y1 = y;
                any = true;
                continue;
            }
            if (x < *x0) *x0 = x;
            if (x > *x1) *x1 = x;
            if (y < *y0) *y0 = y;
            if (y > *y1) *y1 = y;
        }
    return any;
}

/* one shape helper drawn at a target position (the analytic reference)
 * and under a translation from the original position (the path engine):
 * the lit bounds must agree exactly and the amount of ink within a few
 * percent (the anti-aliasing of a cubic arc differs from the exact
 * circle by a fraction of a pixel) */
static void check_helper(const char *name, double shift,
                         void (*draw)(fdk_canvas *, double x))
{
    fdk_canvas *ref = fdk_canvas_create(64, 64);
    fdk_canvas *cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(ref, 0);
    fdk_canvas_clear(cv, 0);
    draw(ref, shift); /* the helper's own x offset moved to the target */
    assert(fdk_canvas_translate(cv, shift, 0));
    draw(cv, 0);
    int ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
    assert(lit_bounds(ref, &ax0, &ay0, &ax1, &ay1));
    assert(lit_bounds(cv, &bx0, &by0, &bx1, &by1));
    if (!(ax0 == bx0 && ay0 == by0 && ax1 == bx1 && ay1 == by1))
        fprintf(stderr, "%s: bounds (%d,%d)-(%d,%d) vs (%d,%d)-(%d,%d)\n", name,
                ax0, ay0, ax1, ay1, bx0, by0, bx1, by1);
    assert(ax0 == bx0 && ay0 == by0 && ax1 == bx1 && ay1 == by1);
    long na = count_alpha(ref), nb = count_alpha(cv);
    long tol = na / 20 + 2;
    if (labs(nb - na) > tol) {
        fprintf(stderr, "%s: %ld vs %ld lit pixels\n", name, na, nb);
        assert(0);
    }
    fdk_canvas_destroy(ref);
    fdk_canvas_destroy(cv);
}

static void h_rect(fdk_canvas *c, double x) { fdk_canvas_fill_rect(c, (int)x, 4, 10, 8, 0xff0000ff); }
static void h_draw_rect(fdk_canvas *c, double x) { fdk_canvas_draw_rect(c, (int)x, 16, 10, 8, 0xffffffff); }
static void h_round(fdk_canvas *c, double x) { fdk_canvas_fill_round_rect(c, x, 36, 16, 12, 4, 0x80ffffff); }
static void h_ring_round(fdk_canvas *c, double x) { fdk_canvas_draw_round_rect(c, x, 36, 16, 12, 4, 2, 0xffffffff); }
static void h_disc(fdk_canvas *c, double x) { fdk_canvas_fill_disc(c, x, 40, 6, 0xffff8800); }
static void h_ring(fdk_canvas *c, double x) { fdk_canvas_draw_ring(c, x, 40, 9, 2, 0xffffffff); }
static void h_line(fdk_canvas *c, double x) { fdk_canvas_stroke_line(c, x - 12, 56, x + 20, 60, 4, 0xff00ffff); }
static void h_circle(fdk_canvas *c, double x) { fdk_canvas_draw_circle(c, (int)x, 40, 9, 0xffffffff); }
static void h_fill_circle(fdk_canvas *c, double x) { fdk_canvas_fill_circle(c, (int)x, 40, 5, 0xff00ffff); }
static void h_gradient(fdk_canvas *c, double x)
{
    fdk_canvas_gradient(c, (fdk_round_box){ x, 44, 12, 12, { 2 } },
                        (fdk_gradient){ x, 44, x + 12, 56, 0xffff0000, 0xff0000ff, false });
}
static void h_radial(fdk_canvas *c, double x)
{
    fdk_canvas_gradient(c, (fdk_round_box){ x, 44, 12, 12, { 0 } },
                        (fdk_gradient){ x + 6, 50, x + 12, 50, 0xffffffff, 0xff000000, true });
}
static void h_image(fdk_canvas *c, double x)
{
    uint32_t px[4] = { 0xffff0000, 0x8000ff00, 0xff0000ff, 0x00ffffff };
    fdk_image img = { 2, 2, px };
    fdk_canvas_draw_image_at(c, &img, x, 4, 8, 8);
}
static void h_shadow(fdk_canvas *c, double x)
{
    fdk_canvas_shadow(c, (fdk_round_box){ x, 10, 16, 10, { 3 } }, 2, 2, 2, false, 0x80000000);
}

/* translation by whole pixels: paths drawn under the translation equal
 * the same paths moved with fdk_path_transform (one engine, exactly),
 * and the analytic shape helpers agree with the path engine on their
 * bounds and, within a few percent, on their ink */
static void test_translation(void)
{
    fdk_canvas *a = fdk_canvas_create(64, 64);
    fdk_canvas *b = fdk_canvas_create(64, 64);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    fdk_path *p = fdk_path_create();
    rect_path(p, 4, 4, 10, 8);
    fdk_path *open = fdk_path_create();
    assert(fdk_path_move_to(open, 2, 20));
    assert(fdk_path_line_to(open, 20, 30));
    assert(fdk_path_line_to(open, 40, 26));
    fdk_path *curve = fdk_path_create();
    assert(fdk_path_move_to(curve, 2, 20));
    assert(fdk_path_quadratic_to(curve, 30, 40, 40, 26));
    double dash[3] = { 4, 2, 1 };
    fdk_stroke_style st = FDK_STROKE_STYLE_INIT;
    st.width = 3;
    st.dash = dash;
    st.dash_count = 3;
    st.cap = FDK_CAP_ROUND;
    st.join = FDK_JOIN_ROUND;

    /* the reference: the geometry moved by the path API itself */
    assert(fdk_path_transform(p, fdk_matrix_translation(20, 0)));
    assert(fdk_path_transform(open, fdk_matrix_translation(20, 0)));
    fdk_canvas_fill_path(a, p, FDK_FILL_NONZERO, 0xffffffff);
    assert(fdk_path_transform(p, fdk_matrix_translation(-20, 0)));
    assert(fdk_path_transform(open, fdk_matrix_translation(-20, 0)));

    /* the same drawing through a translation: the fill is exact; the
     * stroke offsets are added in another order, so a few edge pixels
     * may round one step differently */
    assert(fdk_canvas_translate(b, 20, 0));
    fdk_canvas_fill_path(b, p, FDK_FILL_NONZERO, 0xffffffff);
    assert(same_pixels(a, b));
    fdk_path_destroy(p);
    /* the stroke: the reference is the moved path at identity */
    assert(fdk_path_transform(open, fdk_matrix_translation(20, 0)));
    fdk_canvas_stroke_path(a, open, &st, 0xff00ff00);
    assert(fdk_path_transform(open, fdk_matrix_translation(-20, 0)));
    fdk_canvas_stroke_path(b, open, &st, 0xff00ff00);
    fdk_path_destroy(open);
    assert(close_pixels(a, b, 32));

    /* a curve flattens with rounding that a translation perturbs: the
     * ink stays within a fraction of a percent */
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);
    a = fdk_canvas_create(64, 64);
    b = fdk_canvas_create(64, 64);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    fdk_path *curve_moved = fdk_path_create();
    assert(fdk_path_transform(curve, fdk_matrix_translation(20, 0)));
    fdk_canvas_stroke_path(a, curve, &st, 0xff00ff00);
    assert(fdk_path_transform(curve, fdk_matrix_translation(-20, 0)));
    assert(fdk_canvas_translate(b, 20, 0));
    fdk_canvas_stroke_path(b, curve, &st, 0xff00ff00);
    fdk_path_destroy(curve);
    fdk_path_destroy(curve_moved);
    assert(close_pixels(a, b, 32));
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);

    check_helper("fill_rect", 30, h_rect);
    check_helper("draw_rect", 30, h_draw_rect);
    check_helper("fill_round_rect", 10, h_round);
    check_helper("draw_round_rect", 10, h_ring_round);
    check_helper("fill_disc", 40, h_disc);
    check_helper("draw_ring", 40, h_ring);
    check_helper("stroke_line", 8, h_line);
    check_helper("draw_circle", 40, h_circle);
    check_helper("fill_circle", 40, h_fill_circle);
    check_helper("gradient", 24, h_gradient);
    check_helper("radial gradient", 24, h_radial);
    check_helper("image", 30, h_image);
    check_helper("shadow", 14, h_shadow);
}

/* a quarter turn about the canvas centre moves a marked quadrant onto
 * its clockwise neighbour; scaling stretches; a shear skews */
static void test_rotation_scaling_shear(void)
{
    /* a square off-centre: rotating by 90 degrees about (32,32) maps
     * (x, y) to (32 - (y - 32), 32 + (x - 32)) = (64 - y, x) */
    fdk_canvas *cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_translate(cv, 32, 32));
    assert(fdk_canvas_rotate(cv, M_PI / 2));
    assert(fdk_canvas_translate(cv, -32, -32));
    fdk_canvas_fill_rect(cv, 4, 4, 8, 8, 0xffffffff);
    /* (4..12, 4..12) maps to x in (52..60), y in (4..12) */
    assert(lit(cv, 55, 8) && !lit(cv, 8, 8) && !lit(cv, 55, 55));
    long n = count_alpha(cv);
    assert(n >= 63 && n <= 65); /* 64 pixels, allow rounding */
    fdk_canvas_destroy(cv);

    /* a 45 degree rotation of a tall bar: the bar's ends land on the
     * diagonals; its centre stays put */
    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_translate(cv, 32, 32));
    assert(fdk_canvas_rotate(cv, M_PI / 4));
    assert(fdk_canvas_translate(cv, -32, -32));
    fdk_canvas_fill_rect(cv, 28, 12, 8, 40, 0xffffffff);
    assert(lit(cv, 32, 32));
    /* clockwise: the top end swings to the top right, so the bar runs
     * from the top right to the bottom left */
    assert(lit(cv, 44, 20) && lit(cv, 20, 44));
    assert(!lit(cv, 20, 20) && !lit(cv, 44, 44));
    fdk_canvas_destroy(cv);

    /* nonuniform scaling turns a square into a rectangle */
    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_scale(cv, 3, 0.5));
    fdk_canvas_fill_rect(cv, 4, 8, 8, 16, 0xffffffff);
    /* x: 12..36, y: 4..12 */
    assert(lit(cv, 13, 5) && lit(cv, 35, 11));
    assert(!lit(cv, 11, 8) && !lit(cv, 37, 8));
    assert(!lit(cv, 20, 3) && !lit(cv, 20, 13));
    assert(count_alpha(cv) == 24 * 8);
    fdk_canvas_destroy(cv);

    /* a horizontal shear slides rows: (x, y) -> (x + y/2, y) */
    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_transform(cv, (fdk_matrix){ 1, 0, .5, 1, 0, 0 }));
    fdk_canvas_fill_rect(cv, 8, 8, 8, 8, 0xffffffff);
    /* the top row starts at x=12 and the bottom row at x=16 */
    assert(lit(cv, 12, 8) && !lit(cv, 11, 8));
    assert(!lit(cv, 14, 15) && lit(cv, 15, 15) && lit(cv, 16, 15));
    fdk_canvas_destroy(cv);
}

/* strokes keep their width in user units: under a scale the stroke
 * grows with the geometry, so a stroked square equals the scaled
 * stroke of the square */
static void test_stroke_width_scaling(void)
{
    fdk_path *p = fdk_path_create();
    rect_path(p, 10, 10, 20, 20);
    fdk_stroke_style st = FDK_STROKE_STYLE_INIT;
    st.width = 4;
    fdk_canvas *a = fdk_canvas_create(96, 96);
    fdk_canvas *b = fdk_canvas_create(96, 96);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    fdk_canvas_stroke_path(a, p, &st, 0xffffffff);
    /* the stroked outline, scaled by 2, equals the stroke under a
     * 2x transform (dash lengths are user units too) */
    assert(fdk_canvas_scale(b, 2, 2));
    fdk_canvas_stroke_path(b, p, &st, 0xffffffff);
    /* the stroke spans [8, 32] in user units -> [16, 64] on b */
    assert(lit(b, 16, 16) && lit(b, 63, 50) && !lit(b, 15, 50) &&
           !lit(b, 64, 50));
    /* the inner edge: [12, 28] -> [24, 56] */
    assert(!lit(b, 24, 50) && lit(b, 23, 50));
    long na = count_alpha(a), nb = count_alpha(b);
    /* the 1x stroke covers 24*24 - 16*16 = 320 pixels */
    assert(na == 320);
    assert(nb == 48 * 48 - 32 * 32);
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);
    fdk_path_destroy(p);
}

/* gradients evaluate in user space: a rotated linear gradient keeps
 * its stops along the rotated axis */
static void test_gradient_transform(void)
{
    fdk_canvas *a = fdk_canvas_create(64, 64);
    fdk_canvas *b = fdk_canvas_create(64, 64);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    fdk_round_box box = { 8, 8, 48, 48, { 0 } };
    /* left to right: red at x=8, blue at x=56 */
    fdk_canvas_gradient(a, box, (fdk_gradient){ 8, 8, 56, 8, 0xffff0000, 0xff0000ff, false });
    /* the same box turned 90 degrees with the gradient axis turned
     * with it: red at the top edge, blue at the bottom */
    assert(fdk_canvas_translate(b, 32, 32));
    assert(fdk_canvas_rotate(b, M_PI / 2));
    assert(fdk_canvas_translate(b, -32, -32));
    fdk_canvas_gradient(b, box, (fdk_gradient){ 8, 8, 56, 8, 0xffff0000, 0xff0000ff, false });
    /* a point on the a canvas and its rotated image on b match */
    for (int i = 0; i < 48; i += 6) {
        fdk_color ca = px(a, 8 + i, 30);
        fdk_color cb = px(b, 32 - (30 - 32) - 1, 8 + i);
        assert(fdk_color_r(ca) == fdk_color_r(cb));
        assert(fdk_color_b(ca) == fdk_color_b(cb));
    }
    assert(fdk_color_r(px(b, 34, 8)) > 200 && fdk_color_b(px(b, 34, 8)) < 60);
    assert(fdk_color_b(px(b, 34, 55)) > 200 && fdk_color_r(px(b, 34, 55)) < 60);
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);
}

static void test_clip_and_damage(void)
{
    /* the clip rectangle is in device pixels and is saved and
     * restored with the state */
    fdk_canvas *cv = fdk_canvas_create(48, 48);
    fdk_canvas_clear(cv, 0);
    assert(fdk_canvas_save(cv));
    assert(fdk_canvas_translate(cv, 10, 10));
    /* the clip is in device pixels: it cuts the user square (0..30)
     * mapped to (10..40) down to the device square (10..18) */
    fdk_canvas_set_clip(cv, 10, 10, 8, 8);
    fdk_canvas_fill_rect(cv, 0, 0, 30, 30, 0xffffffff);
    assert(count_alpha(cv) == 64);
    assert(lit(cv, 17, 17) && !lit(cv, 18, 18) && !lit(cv, 9, 9));
    assert(fdk_canvas_restore(cv));
    fdk_canvas_fill_rect(cv, 0, 0, 30, 30, 0xffffffff);
    /* outside the device clip the fill still lands (clip restored) */
    assert(lit(cv, 20, 20));
    fdk_canvas_destroy(cv);

    /* damage is the device bounds of the transformed geometry */
    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_rect taken[8];
    assert(fdk__canvas_take_damage(cv, taken, 8) == 1);
    assert(fdk_canvas_translate(cv, 20, 20));
    assert(fdk_canvas_rotate(cv, M_PI / 2));
    fdk_canvas_fill_rect(cv, 0, 0, 10, 4, 0xffffffff);
    /* clockwise: (0..10, 0..4) -> x in (16..20), y in (20..30) */
    int n = fdk__canvas_take_damage(cv, taken, 8);
    assert(n == 1);
    assert(taken[0].x >= 15 && taken[0].x <= 16 && taken[0].y >= 19 &&
           taken[0].y <= 20);
    assert(taken[0].x + taken[0].w <= 21 && taken[0].y + taken[0].h <= 31);
    /* drawing outside the canvas damages nothing */
    assert(fdk_canvas_translate(cv, 1000, 0));
    fdk_canvas_fill_rect(cv, 0, 0, 10, 10, 0xffffffff);
    assert(fdk_canvas_damage_count(cv) == 0);
    fdk_canvas_destroy(cv);

    /* a rotated rounded clip masks the group at pop */
    fdk_canvas *ref = fdk_canvas_create(64, 64);
    cv = fdk_canvas_create(64, 64);
    fdk_canvas_clear(cv, 0);
    fdk_canvas_clear(ref, 0);
    assert(fdk_canvas_push_clip(cv, (fdk_round_box){ 16, 16, 32, 32, { 8, 8, 8, 8 } }));
    fdk_canvas_fill_rect(cv, 0, 0, 64, 64, 0xffffffff);
    fdk_canvas_pop_clip(cv);
    /* the same group through a 90 degree rotation about the centre:
     * a square with equal radii maps onto itself */
    assert(fdk_canvas_translate(ref, 32, 32));
    assert(fdk_canvas_rotate(ref, M_PI / 2));
    assert(fdk_canvas_translate(ref, -32, -32));
    assert(fdk_canvas_push_clip(ref, (fdk_round_box){ 16, 16, 32, 32, { 8, 8, 8, 8 } }));
    fdk_canvas_fill_rect(ref, 0, 0, 64, 64, 0xffffffff);
    fdk_canvas_pop_clip(ref);
    assert(lit(cv, 32, 32) && lit(ref, 32, 32));
    assert(!lit(cv, 17, 17) && !lit(ref, 17, 17)); /* the rounded corner */
    assert(lit(cv, 17, 32) && lit(ref, 17, 32));
    assert(!lit(cv, 15, 32) && !lit(ref, 15, 32));
    /* the cubic arcs of the path engine differ from the exact circle
     * by a few levels of coverage on the rounded corners */
    assert(close_pixels(cv, ref, 16));
    /* restore pairs with push/pop: the clip rectangle survives */
    assert(fdk_canvas_save(ref));
    assert(fdk_canvas_push_clip(ref, (fdk_round_box){ 0, 0, 8, 8, { 0, 0, 0, 0 } }));
    fdk_canvas_fill_rect(ref, 0, 0, 64, 64, 0xff00ff00);
    assert(fdk_canvas_pop_clip(ref));
    assert(fdk_canvas_restore(ref));
    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(ref);
}

static void test_path_transform(void)
{
    fdk_path *p = fdk_path_create();
    rect_path(p, 10, 10, 10, 10);
    double x, y, w, h;
    assert(fdk_path_transform(p, fdk_matrix_translation(5, -2)));
    fdk_path_bounds(p, &x, &y, &w, &h);
    assert(x == 15 && y == 8 && w == 10 && h == 10);
    assert(fdk_path_command_count(p) == 5);
    assert(fdk_path_transform(p, fdk_matrix_scaling(2, 2)));
    fdk_path_bounds(p, &x, &y, &w, &h);
    assert(x == 30 && y == 16 && w == 20 && h == 20);
    /* results beyond the builder range are accepted, like strokes */
    assert(fdk_path_transform(p, fdk_matrix_scaling(1e5, 1e5)));
    fdk_path_bounds(p, &x, &y, &w, &h);
    assert(x == 3e6);
    /* a non-finite matrix is refused and leaves the path unchanged */
    assert(!fdk_path_transform(p, (fdk_matrix){ NAN, 0, 0, 1, 0, 0 }));
    assert(!fdk_path_transform(p, (fdk_matrix){ 1, 0, 0, 1, INFINITY, 0 }));
    fdk_path_bounds(p, &x, &y, &w, &h);
    assert(x == 3e6);
    assert(!fdk_path_transform(NULL, fdk_matrix_identity()));
    fdk_path_destroy(p);

    /* the builder's current point follows a transform: a line after
     * it continues from the transformed current point */
    p = fdk_path_create();
    assert(fdk_path_move_to(p, 10, 10));
    assert(fdk_path_transform(p, fdk_matrix_translation(1, 1)));
    assert(fdk_path_line_to(p, 11, 11));
    fdk_path_bounds(p, &x, &y, &w, &h);
    assert(w == 0 && h == 0 && x == 11 && y == 11);
    fdk_path_destroy(p);

    /* an empty path transforms fine */
    p = fdk_path_create();
    assert(fdk_path_transform(p, fdk_matrix_rotation(1)));
    fdk_path_destroy(p);
}

/* images under a rotation: turning the drawing by 90 degrees about the
 * image centre turns the rendered pixels by the same 90 degrees */
static void test_image_transform(void)
{
    uint32_t pixels[4];
    for (int i = 0; i < 4; i++)
        pixels[i] = 0xff000000 | (unsigned)(i == 0 ? 0xff0000 : i == 1 ? 0x00ff00 : i == 3 ? 0xffffff : 0x0000ff);
    fdk_image img = { 2, 2, pixels };
    fdk_canvas *cv = fdk_canvas_create(32, 32);
    fdk_canvas_clear(cv, 0);
    /* a 2x2 image drawn into an 8x8 square at (12,12): the red texel
     * sits at the top left */
    fdk_canvas_draw_image_at(cv, &img, 12, 12, 8, 8);
    assert(fdk_color_r(px(cv, 13, 13)) == 255 && fdk_color_g(px(cv, 13, 13)) == 0);
    assert(fdk_color_b(px(cv, 18, 18)) > 200);
    /* turned 90 degrees about the image centre */
    fdk_canvas *rot = fdk_canvas_create(32, 32);
    fdk_canvas_clear(rot, 0);
    assert(fdk_canvas_translate(rot, 16, 16));
    assert(fdk_canvas_rotate(rot, M_PI / 2));
    assert(fdk_canvas_translate(rot, -16, -16));
    fdk_canvas_draw_image_at(rot, &img, 12, 12, 8, 8);
    /* pixel (x, y) maps to pixel (31 - y, x): the red texel is at the
     * top right, the blue one at the top left */
    assert(fdk_color_r(px(rot, 18, 13)) > 250 && fdk_color_g(px(rot, 18, 13)) < 10);
    assert(fdk_color_b(px(rot, 13, 13)) > 250);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            fdk_color a = px(cv, x, y), b = px(rot, 31 - y, x);
            for (int shift = 0; shift <= 24; shift += 8) {
                unsigned da = (a >> shift) & 0xff, db = (b >> shift) & 0xff;
                unsigned d = da > db ? da - db : db - da;
                assert(d <= 3);
            }
        }
    /* a scaled image drawn through a scale draws the same texels */
    fdk_canvas *scaled = fdk_canvas_create(32, 32);
    fdk_canvas_clear(scaled, 0);
    assert(fdk_canvas_scale(scaled, 2, 2));
    fdk_canvas_draw_image_at(scaled, &img, 6, 6, 4, 4);
    assert(fdk_color_r(px(scaled, 13, 13)) == 255);
    assert(lit(scaled, 19, 19) && !lit(scaled, 20, 20) && !lit(scaled, 11, 11));
    fdk_canvas_destroy(cv);
    fdk_canvas_destroy(rot);
    fdk_canvas_destroy(scaled);
}

/* text honours the transform: an integer translation keeps the hinted
 * glyphs exactly; a rotation, a scale and a shear rasterize the glyph
 * outlines in device space */
static void test_text_transform(void)
{
    fdk_font *font = fdk_font_load_default(20);
    if (!font) {
        fprintf(stderr, "transform_regression: no system font; text check skipped\n");
        return;
    }
    fdk_canvas *a = fdk_canvas_create(96, 96);
    fdk_canvas *b = fdk_canvas_create(96, 96);
    fdk_canvas_clear(a, 0);
    fdk_canvas_clear(b, 0);
    fdk_canvas_draw_text(a, font, 17, 45, "FDK", -1, 0xffffffff);
    long plain = count_alpha(a);
    assert(plain > 100);
    assert(fdk_canvas_translate(b, 7, 5));
    fdk_canvas_draw_text(b, font, 10, 40, "FDK", -1, 0xffffffff);
    assert(same_pixels(a, b));

    /* a quarter turn: the ink moves from a wide row to a tall column
     * (clear() blends, so every step starts a fresh canvas) */
    fdk_canvas_destroy(b);
    b = fdk_canvas_create(96, 96);
    fdk_canvas_clear(b, 0);
    assert(fdk_canvas_translate(b, 48, 48));
    assert(fdk_canvas_rotate(b, M_PI / 2));
    assert(fdk_canvas_translate(b, -48, -48));
    fdk_canvas_draw_text(b, font, 20, 30, "FDK", -1, 0xffffffff);
    int x0, y0, x1, y1;
    assert(lit_bounds(a, &x0, &y0, &x1, &y1));
    int wide = x1 - x0, tall = y1 - y0;
    assert(wide > tall * 2);
    int rx0, ry0, rx1, ry1;
    assert(lit_bounds(b, &rx0, &ry0, &rx1, &ry1));
    assert(ry1 - ry0 > (rx1 - rx0) * 2);
    long turned = count_alpha(b);
    /* unhinted grayscale coverage replaces the hinted rendering: the
     * lit pixel count stays within a third */
    assert(labs(turned - plain) * 3 < plain);

    /* a 2x scale roughly doubles the lit bounds */
    fdk_canvas_destroy(b);
    b = fdk_canvas_create(96, 96);
    fdk_canvas_clear(b, 0);
    assert(fdk_canvas_scale(b, 2, 2));
    fdk_canvas_draw_text(b, font, 8, 24, "FDK", -1, 0xffffffff);
    assert(lit_bounds(b, &rx0, &ry0, &rx1, &ry1));
    assert(labs((rx1 - rx0) - 2 * wide) <= 4);
    assert(labs((ry1 - ry0) - 2 * tall) <= 4);

    /* a shear keeps the baseline and slants the top to the right */
    fdk_canvas_destroy(b);
    b = fdk_canvas_create(96, 96);
    fdk_canvas_clear(b, 0);
    assert(fdk_canvas_transform(b, (fdk_matrix){ 1, 0, 0.3, 1, 0, 0 }));
    fdk_canvas_draw_text(b, font, 10, 60, "FDK", -1, 0xffffffff);
    assert(lit_bounds(b, &rx0, &ry0, &rx1, &ry1));
    assert(lit_bounds(a, &x0, &y0, &x1, &y1));
    /* both start at x=17..10+... the slanted top edge reaches further right */
    assert(rx1 > x1 - 7 + 8);
    assert(count_alpha(b) > plain * 0.9);
    fdk_canvas_destroy(a);
    fdk_canvas_destroy(b);
    fdk_font_destroy(font);
}

int main(void)
{
    test_matrix_algebra();
    test_canvas_state();
    test_identity_preserved();
    test_translation();
    test_rotation_scaling_shear();
    test_stroke_width_scaling();
    test_gradient_transform();
    test_clip_and_damage();
    test_path_transform();
    test_image_transform();
    test_text_transform();
    printf("transform_regression: all checks passed\n");
    return 0;
}
