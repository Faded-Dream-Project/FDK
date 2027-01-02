/*
 * FDK — canvas transforms.
 *
 * Matrix algebra, the canvas transform with its save/restore stack, and
 * the shape helpers under a non-identity transform. With the identity
 * every primitive keeps its exact pixel path; under a transform the
 * shape helpers build user-space geometry and draw it through the
 * anti-aliased path engine, gradients evaluate in user space through
 * the inverse matrix, shadows blur in device pixels, and images are
 * sampled by inverse mapping.
 */
#include "fdk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define XFORM_PI 3.14159265358979323846
#define XFORM_MAX_SAVE 64
#define XFORM_BLUR_MAX 1024   /* device-pixel blur radius cap */
#define XFORM_AREA_MAX (16u * 1024u * 1024u) /* pixels per mask */

bool fdk__matrix_finite(const fdk_matrix *m)
{
    return isfinite(m->a) && isfinite(m->b) && isfinite(m->c) &&
           isfinite(m->d) && isfinite(m->e) && isfinite(m->f);
}

void fdk__matrix_map(const fdk_matrix *m, double *x, double *y)
{
    double nx = m->a * *x + m->c * *y + m->e;
    double ny = m->b * *x + m->d * *y + m->f;
    *x = nx;
    *y = ny;
}

bool fdk_matrix_is_identity(fdk_matrix m)
{
    return m.a == 1 && m.b == 0 && m.c == 0 && m.d == 1 && m.e == 0 &&
           m.f == 0;
}

fdk_matrix fdk_matrix_identity(void)
{
    return (fdk_matrix)FDK_MATRIX_IDENTITY;
}

fdk_matrix fdk_matrix_translation(double tx, double ty)
{
    return (fdk_matrix){ 1, 0, 0, 1, tx, ty };
}

fdk_matrix fdk_matrix_scaling(double sx, double sy)
{
    return (fdk_matrix){ sx, 0, 0, sy, 0, 0 };
}

fdk_matrix fdk_matrix_rotation(double radians)
{
    double c = cos(radians), s = sin(radians);
    return (fdk_matrix){ c, s, -s, c, 0, 0 };
}

fdk_matrix fdk_matrix_multiply(fdk_matrix a, fdk_matrix b)
{
    return (fdk_matrix){
        a.a * b.a + a.c * b.b,       a.b * b.a + a.d * b.b,
        a.a * b.c + a.c * b.d,       a.b * b.c + a.d * b.d,
        a.a * b.e + a.c * b.f + a.e, a.b * b.e + a.d * b.f + a.f
    };
}

double fdk_matrix_determinant(fdk_matrix m)
{
    return m.a * m.d - m.b * m.c;
}

bool fdk_matrix_invert(fdk_matrix m, fdk_matrix *out)
{
    if (!out) {
        fdk__set_error("matrix_invert: output is NULL");
        return false;
    }
    double det = fdk_matrix_determinant(m);
    if (det == 0 || !isfinite(det)) {
        fdk__set_error("matrix_invert: matrix is singular");
        return false;
    }
    *out = (fdk_matrix){
        m.d / det,  -m.b / det,
        -m.c / det, m.a / det,
        (m.c * m.f - m.d * m.e) / det, (m.b * m.e - m.a * m.f) / det
    };
    return true;
}

void fdk_matrix_transform_point(fdk_matrix m, double *x, double *y)
{
    if (x && y)
        fdk__matrix_map(&m, x, y);
}

void fdk_matrix_transform_distance(fdk_matrix m, double *dx, double *dy)
{
    if (!dx || !dy)
        return;
    double nx = m.a * *dx + m.c * *dy;
    double ny = m.b * *dx + m.d * *dy;
    *dx = nx;
    *dy = ny;
}

bool fdk__ctm_identity(const fdk_canvas *cv)
{
    /* text measurement runs the glyph path with no canvas */
    return !cv || fdk_matrix_is_identity(cv->ctm);
}

bool fdk__ctm_int_translation(const fdk_canvas *cv, int *tx, int *ty)
{
    const fdk_matrix *m = &cv->ctm;
    if (m->a != 1 || m->b != 0 || m->c != 0 || m->d != 1 ||
        m->e != floor(m->e) || m->f != floor(m->f) ||
        m->e < -1e9 || m->e > 1e9 || m->f < -1e9 || m->f > 1e9)
        return false;
    *tx = (int)m->e;
    *ty = (int)m->f;
    return true;
}

/* ------------------------------------------------------ canvas state */

static bool ctm_multiply(fdk_canvas *cv, fdk_matrix m)
{
    if (!cv)
        return false;
    if (!fdk__matrix_finite(&m)) {
        fdk__set_error("canvas transform: matrix is not finite");
        return false;
    }
    cv->ctm = fdk_matrix_multiply(cv->ctm, m);
    return true;
}

void fdk_canvas_set_matrix(fdk_canvas *cv, fdk_matrix m)
{
    if (cv && cv->rec) {
        fdk_rec_item it;
        memset(&it, 0, sizeof it);
        it.u.matrix = m;
        (void)fdk__record(cv, FDK_REC_SET_MATRIX, &it);
    }
    if (!cv)
        return;
    if (!fdk__matrix_finite(&m)) {
        fdk__set_error("canvas_set_matrix: matrix is not finite");
        return;
    }
    cv->ctm = m;
}

fdk_matrix fdk_canvas_get_matrix(const fdk_canvas *cv)
{
    return cv ? cv->ctm : fdk_matrix_identity();
}

void fdk_canvas_reset_matrix(fdk_canvas *cv)
{
    FDK_REC(cv, FDK_REC_RESET_MATRIX, i, 0);
    if (cv)
        cv->ctm = fdk_matrix_identity();
}

bool fdk_canvas_translate(fdk_canvas *cv, double tx, double ty)
{
    FDK_REC(cv, FDK_REC_TRANSLATE, pt, tx, ty);
    return ctm_multiply(cv, fdk_matrix_translation(tx, ty));
}

bool fdk_canvas_scale(fdk_canvas *cv, double sx, double sy)
{
    FDK_REC(cv, FDK_REC_SCALE, pt, sx, sy);
    return ctm_multiply(cv, fdk_matrix_scaling(sx, sy));
}

bool fdk_canvas_rotate(fdk_canvas *cv, double radians)
{
    FDK_REC(cv, FDK_REC_ROTATE, d, radians);
    return ctm_multiply(cv, fdk_matrix_rotation(radians));
}

bool fdk_canvas_transform(fdk_canvas *cv, fdk_matrix m)
{
    if (cv && cv->rec) {
        fdk_rec_item it;
        memset(&it, 0, sizeof it);
        it.u.matrix = m;
        (void)fdk__record(cv, FDK_REC_TRANSFORM, &it);
    }
    return ctm_multiply(cv, m);
}

void fdk_canvas_user_to_device(fdk_canvas *cv, double x, double y,
                               double *out_x, double *out_y)
{
    if (!out_x || !out_y)
        return;
    if (!cv) {
        *out_x = x;
        *out_y = y;
        return;
    }
    *out_x = x;
    *out_y = y;
    fdk__matrix_map(&cv->ctm, out_x, out_y);
}

bool fdk_canvas_device_to_user(fdk_canvas *cv, double x, double y,
                               double *out_x, double *out_y)
{
    if (!out_x || !out_y)
        return false;
    fdk_matrix inv;
    if (!fdk_matrix_invert(cv ? cv->ctm : fdk_matrix_identity(), &inv))
        return false;
    *out_x = x;
    *out_y = y;
    fdk__matrix_map(&inv, out_x, out_y);
    return true;
}

bool fdk_canvas_save(fdk_canvas *cv)
{
    FDK_REC(cv, FDK_REC_SAVE, i, 0);
    if (!cv)
        return false;
    if (cv->saved_n >= XFORM_MAX_SAVE) {
        fdk__set_error("canvas_save: more than %d nested saves",
                       XFORM_MAX_SAVE);
        return false;
    }
    if (cv->saved_n == cv->saved_cap) {
        int cap = cv->saved_cap ? cv->saved_cap * 2 : 8;
        if (cap > XFORM_MAX_SAVE)
            cap = XFORM_MAX_SAVE;
        fdk_saved_state *s = fdk__mem_grow(cv->saved, (size_t)cap, sizeof *s);
        if (!s) {
            fdk__set_error("canvas_save: out of memory");
            return false;
        }
        cv->saved = s;
        cv->saved_cap = cap;
    }
    cv->saved[cv->saved_n].ctm = cv->ctm;
    cv->saved[cv->saved_n].clip_x = cv->clip_x;
    cv->saved[cv->saved_n].clip_y = cv->clip_y;
    cv->saved[cv->saved_n].clip_w = cv->clip_w;
    cv->saved[cv->saved_n].clip_h = cv->clip_h;
    cv->saved[cv->saved_n].blend = cv->blend;
    cv->saved[cv->saved_n].opacity = cv->opacity;
    cv->saved[cv->saved_n].layers = cv->layer_n;
    cv->saved_n++;
    return true;
}

bool fdk_canvas_restore(fdk_canvas *cv)
{
    FDK_REC(cv, FDK_REC_RESTORE, i, 0);
    if (!cv || !cv->saved_n) {
        if (cv)
            fdk__set_error("canvas_restore: no saved state");
        return false;
    }
    fdk_saved_state *s = &cv->saved[cv->saved_n - 1];
    if (s->layers != cv->layer_n) {
        fdk__set_error("canvas_restore: a layer opened after this save "
                       "is still open");
        return false;
    }
    cv->saved_n--;
    cv->ctm = s->ctm;
    cv->clip_x = s->clip_x;
    cv->clip_y = s->clip_y;
    cv->clip_w = s->clip_w;
    cv->clip_h = s->clip_h;
    cv->blend = s->blend;
    cv->opacity = s->opacity;
    if (cv->effects)
        fdk__clip_limit(cv);
    return true;
}

int fdk_canvas_save_depth(const fdk_canvas *cv)
{
    return cv ? cv->saved_n : 0;
}

void fdk__canvas_state_free(fdk_canvas *cv)
{
    free(cv->saved);
    cv->saved = NULL;
    cv->saved_n = cv->saved_cap = 0;
    cv->ctm = fdk_matrix_identity();
}

/* -------------------------------------------------------- user geometry */

/* one quarter turn (clockwise on screen) of radius r around (cx, cy)
 * starting at angle a0, as a single cubic */
static bool arc_to(fdk_path *p, double cx, double cy, double r, double a0)
{
    double a1 = a0 + XFORM_PI / 2;
    double k = 4.0 / 3.0 * tan(XFORM_PI / 8) * r;
    double x0 = cx + r * cos(a0), y0 = cy + r * sin(a0);
    double x1 = cx + r * cos(a1), y1 = cy + r * sin(a1);
    return fdk_path_cubic_to(p, x0 - k * sin(a0), y0 + k * cos(a0),
                             x1 + k * sin(a1), y1 - k * cos(a1), x1, y1);
}

bool fdk__path_round_box(fdk_path *p, fdk_round_box b)
{
    if (!p || !(b.w > 0) || !(b.h > 0) ||
        !isfinite(b.x) || !isfinite(b.y))
        return false;
    double limit = fmin(b.w, b.h) * .5, r[4];
    for (int i = 0; i < 4; i++)
        r[i] = fmin(limit, fmax(0, b.radius[i]));
    double x1 = b.x + b.w, y1 = b.y + b.h;
    bool ok = fdk_path_move_to(p, b.x + r[0], b.y);
    ok = ok && fdk_path_line_to(p, x1 - r[1], b.y);
    if (r[1])
        ok = ok && arc_to(p, x1 - r[1], b.y + r[1], r[1], -XFORM_PI / 2);
    ok = ok && fdk_path_line_to(p, x1, y1 - r[2]);
    if (r[2])
        ok = ok && arc_to(p, x1 - r[2], y1 - r[2], r[2], 0);
    ok = ok && fdk_path_line_to(p, b.x + r[3], y1);
    if (r[3])
        ok = ok && arc_to(p, b.x + r[3], y1 - r[3], r[3], XFORM_PI / 2);
    ok = ok && fdk_path_line_to(p, b.x, b.y + r[0]);
    if (r[0])
        ok = ok && arc_to(p, b.x + r[0], b.y + r[0], r[0], XFORM_PI);
    return ok && fdk_path_close(p);
}

static bool path_circle(fdk_path *p, double cx, double cy, double r)
{
    bool ok = fdk_path_move_to(p, cx + r, cy);
    for (int i = 0; i < 4 && ok; i++)
        ok = arc_to(p, cx, cy, r, i * XFORM_PI / 2);
    return ok && fdk_path_close(p);
}

static bool path_rect(fdk_path *p, double x, double y, double w, double h)
{
    return fdk_path_move_to(p, x, y) && fdk_path_line_to(p, x + w, y) &&
           fdk_path_line_to(p, x + w, y + h) && fdk_path_line_to(p, x, y + h) &&
           fdk_path_close(p);
}

/* stroke `p` with a solid style; the stroke is built in user space
 * (its width is in user units) and then transformed by the fill */
static void stroke_user(fdk_canvas *cv, const fdk_path *p, double width,
                        fdk_stroke_cap cap, fdk_color color)
{
    fdk_stroke_style s = FDK_STROKE_STYLE_INIT;
    s.width = width;
    s.cap = cap;
    fdk_canvas_stroke_path(cv, p, &s, color);
}

/* the device rectangle covered by `n` user points plus `pad` device
 * pixels, clipped to the canvas and its clip rectangle */
static fdk_rect device_area(fdk_canvas *cv, const double *pt, int n, int pad)
{
    double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (int i = 0; i < n; i++) {
        double x = pt[2 * i], y = pt[2 * i + 1];
        fdk__matrix_map(&cv->ctm, &x, &y);
        x0 = fmin(x0, x);
        y0 = fmin(y0, y);
        x1 = fmax(x1, x);
        y1 = fmax(y1, y);
    }
    int left = cv->clip_x < 0 ? 0 : cv->clip_x;
    int top = cv->clip_y < 0 ? 0 : cv->clip_y;
    int right = cv->clip_x + cv->clip_w, bottom = cv->clip_y + cv->clip_h;
    if (right > cv->w)
        right = cv->w;
    if (bottom > cv->h)
        bottom = cv->h;
    int ax0 = (int)floor(x0) - pad, ay0 = (int)floor(y0) - pad;
    int ax1 = (int)ceil(x1) + pad, ay1 = (int)ceil(y1) + pad;
    if (ax0 < left)
        ax0 = left;
    if (ay0 < top)
        ay0 = top;
    if (ax1 > right)
        ax1 = right;
    if (ay1 > bottom)
        ay1 = bottom;
    if (!isfinite(x0) || !isfinite(y0) || ax1 <= ax0 || ay1 <= ay0)
        return (fdk_rect){ 0, 0, 0, 0 };
    return (fdk_rect){ ax0, ay0, ax1 - ax0, ay1 - ay0 };
}

fdk_rect fdk__xform_box_area(fdk_canvas *cv, fdk_round_box b)
{
    double pt[8] = { b.x, b.y, b.x + b.w, b.y, b.x, b.y + b.h,
                     b.x + b.w, b.y + b.h };
    return device_area(cv, pt, 4, 1);
}

/* a coverage buffer for the path over `area`, zero-filled and
 * rasterized under the canvas transform; NULL on failure */
static uint8_t *path_mask(fdk_canvas *cv, const fdk_path *p, fdk_fill_rule rule,
                          fdk_rect area)
{
    if (area.w <= 0 || area.h <= 0 ||
        (uint64_t)area.w * (uint64_t)area.h > XFORM_AREA_MAX)
        return NULL;
    uint8_t *alpha = calloc((size_t)area.w * area.h, 1);
    if (!alpha)
        return NULL;
    int a[4] = { area.x, area.y, area.w, area.h };
    if (!fdk__path_alpha(cv, p, rule, a, alpha)) {
        /* nothing drawn is fine; a rejected path leaves a zero mask */
    }
    return alpha;
}

uint8_t *fdk__xform_clip_mask(fdk_canvas *cv, fdk_round_box b, fdk_rect area)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return NULL;
    uint8_t *mask = NULL;
    if (fdk__path_round_box(p, b))
        mask = path_mask(cv, p, FDK_FILL_NONZERO, area);
    fdk_path_destroy(p);
    return mask;
}

/* ------------------------------------------------------- shape helpers */

void fdk__xform_fill_rect(fdk_canvas *cv, double x, double y, double w,
                          double h, fdk_color color)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    if (path_rect(p, x, y, w, h))
        fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, color);
    fdk_path_destroy(p);
}

/* the ring [x, x+w] x [y, y+h], `width` units thick, lying inside the
 * rectangle: the one-pixel integer outline under a transform */
void fdk__xform_stroke_rect(fdk_canvas *cv, double x, double y, double w,
                            double h, double width, fdk_color color)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    double half = width / 2;
    if (path_rect(p, x + half, y + half, w - width, h - width))
        stroke_user(cv, p, width, FDK_CAP_BUTT, color);
    fdk_path_destroy(p);
}

void fdk__xform_line(fdk_canvas *cv, double x0, double y0, double x1,
                     double y1, double width, fdk_color color)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    /* a capsule: round caps, so both end points are inked */
    if (fdk_path_move_to(p, x0, y0) && fdk_path_line_to(p, x1, y1))
        stroke_user(cv, p, width, FDK_CAP_ROUND, color);
    fdk_path_destroy(p);
}

/* the one-unit integer line under a transform: axis-aligned lines
 * fill their pixel rows exactly like the Bresenham original */
void fdk__xform_pixel_line(fdk_canvas *cv, double x0, double y0, double x1,
                           double y1, fdk_color color)
{
    if (y0 == y1) {
        fdk__xform_fill_rect(cv, fmin(x0, x1), y0, fabs(x1 - x0) + 1, 1, color);
        return;
    }
    if (x0 == x1) {
        fdk__xform_fill_rect(cv, x0, fmin(y0, y1), 1, fabs(y1 - y0) + 1, color);
        return;
    }
    fdk__xform_line(cv, x0, y0, x1, y1, 1, color);
}

void fdk__xform_disc(fdk_canvas *cv, double cx, double cy, double r,
                     fdk_color color)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    if (r > 0 && path_circle(p, cx, cy, r))
        fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, color);
    fdk_path_destroy(p);
}

void fdk__xform_ring(fdk_canvas *cv, double cx, double cy, double r,
                     double stroke, fdk_color color)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    if (r > 0 && path_circle(p, cx, cy, r))
        stroke_user(cv, p, stroke, FDK_CAP_BUTT, color);
    fdk_path_destroy(p);
}

void fdk__xform_paint_box(fdk_canvas *cv, fdk_round_box b, double stroke,
                          fdk_color color)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    if (fdk__path_round_box(p, b) && stroke > 0) {
        /* the inner contour becomes a hole: the stroke ring. A hole
         * too small for the stroke leaves the solid box. */
        fdk_round_box hole = b;
        hole.x += stroke;
        hole.y += stroke;
        hole.w -= 2 * stroke;
        hole.h -= 2 * stroke;
        for (int i = 0; i < 4; i++)
            hole.radius[i] -= stroke;
        if (hole.w > 0 && hole.h > 0 && fdk__path_round_box(p, hole)) {
            fdk_canvas_fill_path(cv, p, FDK_FILL_EVEN_ODD, color);
            fdk_path_destroy(p);
            return;
        }
    }
    fdk_canvas_fill_path(cv, p, FDK_FILL_NONZERO, color);
    fdk_path_destroy(p);
}

void fdk__xform_gradient(fdk_canvas *cv, fdk_round_box b, fdk_gradient g)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return;
    if (!fdk__path_round_box(p, b)) {
        fdk_path_destroy(p);
        return;
    }
    fdk_rect area = fdk__xform_box_area(cv, b);
    uint8_t *alpha = area.w ? path_mask(cv, p, FDK_FILL_NONZERO, area) : NULL;
    fdk_path_destroy(p);
    if (!alpha)
        return;
    fdk_matrix inv;
    double dx = g.x1 - g.x0, dy = g.y1 - g.y0, length2 = dx * dx + dy * dy;
    if (!fdk_matrix_invert(cv->ctm, &inv) || !isfinite(length2) ||
        length2 <= 0) {
        free(alpha);
        return;
    }
    size_t row = cv->stride / 4;
    for (int y = area.y; y < area.y + area.h; y++) {
        fdk_color *line = cv->pixels + (size_t)y * row;
        for (int x = area.x; x < area.x + area.w; x++) {
            double amount = alpha[(size_t)(y - area.y) * area.w + x - area.x] / 255.;
            if (amount <= 0)
                continue;
            double u = x + .5, v = y + .5;
            fdk__matrix_map(&inv, &u, &v);
            u -= g.x0;
            v -= g.y0;
            double t = g.radial ? sqrt((u * u + v * v) / length2)
                                : (u * dx + v * dy) / length2;
            line[x] = fdk__gradient_over_at(cv, &line[x], x, y, g.from, g.to,
                                            fmin(1, fmax(0, t)), amount);
        }
    }
    free(alpha);
    if (cv->deep)
        fdk__deep_view_dirty(cv, area.x, area.y, area.w, area.h);
    fdk__canvas_damage(cv, area.x, area.y, area.w, area.h);
}

bool fdk__xform_shadow(fdk_canvas *cv, fdk_round_box b, int dx, int dy,
                       int blur, bool inner, fdk_color color)
{
    fdk_path *p = fdk_path_create();
    if (!p)
        return false;
    bool ok = fdk__path_round_box(p, b);
    if (!ok) {
        fdk_path_destroy(p);
        return false;
    }
    /* the offset and the blur radius are user lengths: the offset
     * becomes a device vector (rounded to whole pixels for the box
     * filter), the radius follows the area scale */
    double ox = dx, oy = dy;
    fdk_matrix_transform_distance(cv->ctm, &ox, &oy);
    int sx = (int)lround(ox), sy = (int)lround(oy);
    int r = 0;
    if (blur > 0) {
        double scale = sqrt(fabs(fdk_matrix_determinant(cv->ctm)));
        r = (int)lround(blur * scale);
        if (r > XFORM_BLUR_MAX)
            r = XFORM_BLUR_MAX;
    }
    fdk_rect area = device_area(cv, (double[]){ b.x, b.y, b.x + b.w, b.y,
                                                b.x, b.y + b.h, b.x + b.w,
                                                b.y + b.h },
                                4, r + 1);
    if (sx || sy) {
        /* the silhouette moves: cover both placements */
        fdk_rect moved = device_area(cv, (double[]){ b.x + dx, b.y + dy,
            b.x + dx + b.w, b.y + dy, b.x + dx, b.y + dy + b.h,
            b.x + dx + b.w, b.y + dy + b.h }, 4, r + 1);
        if (moved.w) {
            if (!area.w) {
                area = moved;
            } else {
                int x0 = area.x < moved.x ? area.x : moved.x;
                int y0 = area.y < moved.y ? area.y : moved.y;
                int x1 = area.x + area.w > moved.x + moved.w ? area.x + area.w
                                                             : moved.x + moved.w;
                int y1 = area.y + area.h > moved.y + moved.h ? area.y + area.h
                                                             : moved.y + moved.h;
                area = (fdk_rect){ x0, y0, x1 - x0, y1 - y0 };
            }
        }
    }
    uint8_t *alpha = area.w ? path_mask(cv, p, FDK_FILL_NONZERO, area) : NULL;
    fdk_path_destroy(p);
    if (!alpha)
        return area.w == 0;
    uint8_t *solid = NULL;
    if (inner) {
        solid = malloc((size_t)area.w * area.h);
        if (!solid) {
            free(alpha);
            return false;
        }
        memcpy(solid, alpha, (size_t)area.w * area.h);
    }
    if (r && !fdk__soften(alpha, area.w, area.h, r)) {
        free(alpha);
        free(solid);
        return false;
    }
    size_t row = cv->stride / 4;
    for (int y = area.y; y < area.y + area.h; y++) {
        fdk_color *line = cv->pixels + (size_t)y * row;
        for (int x = area.x; x < area.x + area.w; x++) {
            int mx = x - sx - area.x, my = y - sy - area.y;
            double amount = (mx >= 0 && my >= 0 && mx < area.w && my < area.h)
                ? alpha[(size_t)my * area.w + mx] / 255. : 0;
            if (inner)
                amount = (1 - amount) * solid[(size_t)(y - area.y) * area.w +
                                              x - area.x] / 255.;
            if (amount > 0)
                line[x] = fdk__gradient_over_at(cv, &line[x], x, y, color, color,
                                                0, amount);
        }
    }
    free(alpha);
    free(solid);
    if (cv->deep)
        fdk__deep_view_dirty(cv, area.x, area.y, area.w, area.h);
    fdk__canvas_damage(cv, area.x, area.y, area.w, area.h);
    return true;
}

/* ------------------------------------------------------------ images */

/* bilinear sample of a straight-ARGB image at (fx, fy) in source
 * pixels, interpolated premultiplied and divided back out */
static fdk_color sample_bilinear(const fdk_image *img, double fx, double fy)
{
    int w = img->w, h = img->h;
    fx = fmax(0, fmin(w - 1, fx));
    fy = fmax(0, fmin(h - 1, fy));
    int x0 = (int)fx, y0 = (int)fy;
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    double tx = fx - x0, ty = fy - y0;
    const fdk_color *row0 = img->pixels + (size_t)y0 * w;
    const fdk_color *row1 = img->pixels + (size_t)y1 * w;
    double c[4][4];
    const fdk_color px[4] = { row0[x0], row0[x1], row1[x0], row1[x1] };
    for (int i = 0; i < 4; i++) {
        double a = fdk_color_a(px[i]);
        c[i][0] = fdk_color_r(px[i]) * a;
        c[i][1] = fdk_color_g(px[i]) * a;
        c[i][2] = fdk_color_b(px[i]) * a;
        c[i][3] = a;
    }
    double wt[4] = { (1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty,
                     tx * ty };
    double acc[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 4; k++)
            acc[k] += c[i][k] * wt[i];
    if (acc[3] < .5)
        return 0;
    return FDK_RGBA((unsigned)(acc[0] / acc[3] + .5),
                    (unsigned)(acc[1] / acc[3] + .5),
                    (unsigned)(acc[2] / acc[3] + .5), (unsigned)(acc[3] + .5));
}

void fdk__xform_image(fdk_canvas *cv, const fdk_image *img, double x,
                      double y, double w, double h)
{
    if (!cv || !img || !img->pixels || img->w <= 0 || img->h <= 0 || !(w > 0) ||
        !(h > 0))
        return;
    fdk_matrix inv;
    if (!fdk_matrix_invert(cv->ctm, &inv))
        return;
    fdk_rect area = device_area(cv, (double[]){ x, y, x + w, y, x, y + h,
                                                x + w, y + h }, 4, 1);
    if (!area.w)
        return;
    size_t row = cv->stride / 4;
    bool skip_transparent = fdk__skips_transparent(cv);
    /* the user rectangle's edges: four sub-samples per axis */
    for (int py = area.y; py < area.y + area.h; py++) {
        fdk_color *line = cv->pixels + (size_t)py * row;
        for (int px = area.x; px < area.x + area.w; px++) {
            /* inside test at the pixel centre and the four corners */
            double cx = px + .5, cy = py + .5;
            double u0 = cx, v0 = cy;
            fdk__matrix_map(&inv, &u0, &v0);
            bool all_in = u0 >= x && u0 < x + w && v0 >= y && v0 < y + h;
            unsigned cover = 0;
            if (all_in) {
                /* also require the corners inside for full coverage */
                all_in = true;
                for (int k = 0; k < 4 && all_in; k++) {
                    double ux = px + (k & 1), uy = py + (k >> 1);
                    fdk__matrix_map(&inv, &ux, &uy);
                    all_in = ux >= x && ux < x + w && uy >= y && uy < y + h;
                }
            }
            if (all_in) {
                cover = 16;
            } else {
                for (int j = 0; j < 4; j++)
                    for (int i = 0; i < 4; i++) {
                        double ux = px + (i + .5) / 4, uy = py + (j + .5) / 4;
                        fdk__matrix_map(&inv, &ux, &uy);
                        if (ux >= x && ux < x + w && uy >= y && uy < y + h)
                            cover++;
                    }
            }
            if (!cover)
                continue;
            /* the centre, mapped back, picks the source texel */
            double u = cx, v = cy;
            fdk__matrix_map(&inv, &u, &v);
            double fx = (u - x) / w * img->w - .5;
            double fy = (v - y) / h * img->h - .5;
            fdk_color c = sample_bilinear(img, fx, fy);
            unsigned a = fdk_color_a(c);
            if (!a && skip_transparent)
                continue;
            if (cover < 16)
                a = (a * cover + 8) / 16;
            line[px] = fdk__composite_pixel(cv, line[px],
                                            (c & 0xffffff) | ((uint32_t)a << 24));
        }
    }
    fdk__canvas_damage(cv, area.x, area.y, area.w, area.h);
}
