/*
 * FDK — glyph engine: TrueType outline loading, outline scaling, vertical
 * grid fitting and the rasterizer.
 *
 * Rasterizer: an analytic area-coverage scanline filler (the "cell"
 * algorithm). Every outline edge is split at pixel-row boundaries and the
 * signed area it encloses between itself and the right edge of each pixel
 * cell is accumulated; sweeping a row left to right turns those cells into
 * exact coverage values. There is no sampling: a 0.5 px stem is 50% gray,
 * not 8 of 16, and a straight diagonal edge has no banding. The nonzero
 * winding rule fills reversed contours as holes and lets overlapping
 * contours (composite accents) add up instead of cancelling.
 *
 * Grid fitting: see fdk_font.h (fdk_zones).
 */
#include "fdk_font.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ tiny math --- */

static int fdiv(int v, int n)
{
    int q = v / n;
    if (v % n != 0 && ((v < 0) != (n < 0)))
        q--;
    return q;
}

static int iround(double v)
{
    return (int)(v >= 0 ? v + 0.5 : v - 0.5);
}

static int ifloor(double v)
{
    int i = (int)v;
    return i > v ? i - 1 : i;
}

/* ------------------------------------------------------------ outlines --- */

bool fdk__outline_push(fdk_outline *o, double x, double y, bool on)
{
    if (o->n == o->cap) {
        int cap = o->cap ? o->cap * 2 : 8;
        fdk_contour *c = realloc(o->c, (size_t)cap * sizeof(*c));
        if (!c)
            return false;
        memset(c + o->cap, 0, (size_t)(cap - o->cap) * sizeof(*c));
        o->c = c;
        o->cap = cap;
    }
    fdk_contour *ct = &o->c[o->n++];
    ct->pts = NULL;
    ct->n = ct->cap = 0;
    return fdk__outline_pt(o, x, y, on);
}

bool fdk__outline_pt(fdk_outline *o, double x, double y, bool on)
{
    if (o->n == 0)
        return false;
    fdk_contour *ct = &o->c[o->n - 1];
    if (ct->n == ct->cap) {
        int cap = ct->cap ? ct->cap * 2 : 8;
        fdk_gpoint *p = realloc(ct->pts, (size_t)cap * sizeof(*p));
        if (!p)
            return false;
        ct->pts = p;
        ct->cap = cap;
    }
    ct->pts[ct->n++] = (fdk_gpoint){ x, y, on };
    return true;
}

void fdk__outline_free(fdk_outline *o)
{
    for (int i = 0; i < o->n; i++)
        free(o->c[i].pts);
    free(o->c);
    memset(o, 0, sizeof(*o));
}

/* --------------------------------------------------------- TrueType glyf --- */

typedef struct {
    double a, b, c, d, e, f; /* x' = a*x + c*y + e; y' = b*x + d*y + f */
} affine_t;

#define AFFINE_ID ((affine_t){ 1.0, 0.0, 0.0, 1.0, 0.0, 0.0 })

static affine_t affine_mul(affine_t m, affine_t n)
{
    /* n∘m — apply m first, then n, in affine_pt's column convention
     * (a point-matching or rotated component nested inside another
     * composed with the row-vector formula once put accents at
     * x = -offset) */
    return (affine_t){
        n.a * m.a + n.c * m.b,
        n.b * m.a + n.d * m.b,
        n.a * m.c + n.c * m.d,
        n.b * m.c + n.d * m.d,
        n.a * m.e + n.c * m.f + n.e,
        n.b * m.e + n.d * m.f + n.f,
    };
}

static fdk_gpoint affine_pt(affine_t m, double x, double y, bool on)
{
    return (fdk_gpoint){ m.a * x + m.c * y + m.e, m.b * x + m.d * y + m.f,
                         on };
}

/* the index-th on-/off-curve point of the contours [c0, c1) */
static bool outline_point(const fdk_outline *o, int c0, int c1, int index,
                          double *x, double *y)
{
    for (int c = c0; c < c1; c++) {
        if (index < o->c[c].n) {
            *x = o->c[c].pts[index].x;
            *y = o->c[c].pts[index].y;
            return true;
        }
        index -= o->c[c].n;
    }
    return false;
}

/* one glyph (simple or composite) appended to o as font-unit contours */
static bool glyf_outline_rec(const fdk_sfnt *t, uint16_t gid, affine_t m,
                             fdk_outline *o, int depth)
{
    if (depth > 16 || (uint32_t)gid + 1 > t->num_glyphs)
        return false;
    uint32_t off, end;
    if (t->loca_long) {
        const uint8_t *p = t->loca + (size_t)gid * 4;
        off = fdk__be_u32(p);
        end = fdk__be_u32(p + 4);
    } else {
        const uint8_t *p = t->loca + (size_t)gid * 2;
        off = (uint32_t)fdk__be_u16(p) * 2u;
        end = (uint32_t)fdk__be_u16(p + 2) * 2u;
    }
    if (end < off || end > t->glyf_len)
        return false;
    if (end == off)
        return true; /* empty glyph */

    const uint8_t *g = t->glyf + off;
    uint32_t avail = t->glyf_len - off;
    if (avail < 10)
        return false;
    int16_t ncont = fdk__be_i16(g);
    const uint8_t *p = g + 10;
    avail -= 10;

    if (ncont < 0) {
        /* composite glyph: bake every component with its transform.
         * local maps the component's font units into this glyph's, m is
         * what the parents accumulated so far, so a point goes local→m. */
        uint16_t flags;
        do {
            if (avail < 4)
                return false;
            flags = fdk__be_u16(p);
            uint16_t comp = fdk__be_u16(p + 2);
            p += 4;
            avail -= 4;
            bool xy = (flags & 0x0002u) != 0; /* ARGS_ARE_XY_VALUES */
            int a1, a2;
            if (flags & 0x0001u) { /* ARG_1_AND_2_ARE_WORDS */
                if (avail < 4)
                    return false;
                a1 = fdk__be_i16(p);
                a2 = fdk__be_i16(p + 2);
                p += 4;
                avail -= 4;
            } else {
                if (avail < 2)
                    return false;
                a1 = xy ? (int8_t)p[0] : p[0];
                a2 = xy ? (int8_t)p[1] : p[1];
                p += 2;
                avail -= 2;
            }
            affine_t local = AFFINE_ID;
            if (flags & 0x0008u) { /* WE_HAVE_A_SCALE */
                if (avail < 2)
                    return false;
                double s = fdk__be_i16(p) / 16384.0;
                local.a = local.d = s;
                p += 2;
                avail -= 2;
            } else if (flags & 0x0040u) { /* X_AND_Y_SCALE */
                if (avail < 4)
                    return false;
                local.a = fdk__be_i16(p) / 16384.0;
                local.d = fdk__be_i16(p + 2) / 16384.0;
                p += 4;
                avail -= 4;
            } else if (flags & 0x0080u) { /* TWO_BY_TWO */
                if (avail < 8)
                    return false;
                /* x' = xscale*x + scale10*y, y' = scale01*x + yscale*y */
                local.a = fdk__be_i16(p) / 16384.0;      /* xscale  */
                local.b = fdk__be_i16(p + 2) / 16384.0;  /* scale01 */
                local.c = fdk__be_i16(p + 4) / 16384.0;  /* scale10 */
                local.d = fdk__be_i16(p + 6) / 16384.0;  /* yscale  */
                p += 8;
                avail -= 8;
            }
            if (xy) {
                double dx = a1, dy = a2;
                /* SCALED_COMPONENT_OFFSET: the offset lives in the
                 * component's space and goes through its transform. The
                 * default (neither bit, like every platform does) and
                 * UNSCALED_COMPONENT_OFFSET leave it alone. */
                if ((flags & 0x0800u) && !(flags & 0x1000u)) {
                    double sx = local.a * dx + local.c * dy;
                    double sy = local.b * dx + local.d * dy;
                    dx = sx;
                    dy = sy;
                }
                local.e = dx;
                local.f = dy;
            }
            int c0 = o->n;
            if (!glyf_outline_rec(t, comp, affine_mul(local, m), o, depth + 1))
                return false;
            if (!xy) {
                /* point matching: argument1 numbers a point of the parent
                 * (the contours incorporated so far), argument2 one of the
                 * component just appended; slide the component so both
                 * coincide. Unknown point numbers leave it in place. */
                double x1, y1, x2, y2;
                if (outline_point(o, 0, c0, a1, &x1, &y1) &&
                    outline_point(o, c0, o->n, a2, &x2, &y2)) {
                    for (int c = c0; c < o->n; c++)
                        for (int i = 0; i < o->c[c].n; i++) {
                            o->c[c].pts[i].x += x1 - x2;
                            o->c[c].pts[i].y += y1 - y2;
                        }
                }
            }
        } while (flags & 0x0020u); /* MORE_COMPONENTS */
        return true;
    }

    if (ncont == 0)
        return true;
    if (ncont > 64 || (uint32_t)ncont * 2 > avail)
        return false;
    uint16_t end_pt[64];
    int npts = 0;
    for (int i = 0; i < ncont; i++) {
        end_pt[i] = fdk__be_u16(p + (size_t)i * 2);
        if (end_pt[i] < npts)
            return false;
        npts = end_pt[i] + 1;
    }
    p += (size_t)ncont * 2;
    avail -= (uint32_t)ncont * 2;
    if (avail < 2)
        return false;
    uint16_t instr_len = fdk__be_u16(p);
    p += 2;
    avail -= 2;
    if (instr_len > avail)
        return false;
    p += instr_len;
    avail -= instr_len;

    uint8_t *flags = malloc((size_t)npts);
    int32_t *xs = malloc((size_t)npts * sizeof(int32_t));
    int32_t *ys = malloc((size_t)npts * sizeof(int32_t));
    if (!flags || !xs || !ys)
        goto fail;

    int i = 0;
    while (i < npts) {
        if (avail < 1)
            goto fail;
        uint8_t f = *p++;
        avail--;
        flags[i++] = f;
        if (f & 0x08u) { /* REPEAT */
            if (avail < 1)
                goto fail;
            uint8_t rep = *p++;
            avail--;
            while (rep-- && i < npts)
                flags[i++] = f;
        }
    }
    if (i != npts)
        goto fail;
    for (int pass = 0; pass < 2; pass++) {
        int32_t *out = pass ? ys : xs;
        uint8_t same = (uint8_t)(pass ? 0x04u : 0x02u);   /* SHORT_VECTOR */
        uint8_t pos = (uint8_t)(pass ? 0x20u : 0x10u);    /* same sign */
        int32_t v = 0;
        for (int k = 0; k < npts; k++) {
            uint8_t f = flags[k];
            if (f & same) {
                if (avail < 1)
                    goto fail;
                uint8_t d = *p++;
                avail--;
                v += (f & pos) ? (int32_t)d : -(int32_t)d;
            } else if (!(f & pos)) {
                if (avail < 2)
                    goto fail;
                v += fdk__be_i16(p);
                p += 2;
                avail -= 2;
            }
            out[k] = v;
        }
    }
    /* emit contours (transformed) */
    {
        int start = 0;
        bool ok = true;
        for (int c = 0; c < ncont && ok; c++) {
            int end = end_pt[c];
            for (int j = start; j <= end && ok; j++) {
                fdk_gpoint q = affine_pt(m, (double)xs[j], (double)ys[j],
                                         (flags[j] & 0x01u) != 0);
                if (j == start)
                    ok = fdk__outline_push(o, q.x, q.y, q.on);
                else
                    ok = fdk__outline_pt(o, q.x, q.y, q.on);
            }
            start = end + 1;
        }
        if (!ok) {
            /* allocation failure: keep what was appended */
            free(flags);
            free(xs);
            free(ys);
            return false;
        }
    }
    free(flags);
    free(xs);
    free(ys);
    return true;
fail:
    free(flags);
    free(xs);
    free(ys);
    return false;
}

bool fdk__glyf_outline(const fdk_sfnt *t, uint16_t gid, fdk_outline *o)
{
    if (!t->glyf || !t->loca)
        return false;
    return glyf_outline_rec(t, gid, AFFINE_ID, o, 0);
}

bool fdk__outline_load(const fdk_sfnt *t, uint16_t gid, fdk_outline *o)
{
    if (t->is_cff)
        return fdk__cff_outline(t, gid, o);
    return fdk__glyf_outline(t, gid, o);
}

/* ----------------------------------------------------------- rasterizer --- */

/* fixed point: PB fractional bits per pixel */
#define PB 8
#define PONE (1 << PB)
#define COVERAGE_FULL (2 * PONE * PONE) /* doubled area of a whole pixel */
#define FLAT_TOL (PONE / 32)            /* curve flattening tolerance, px */

typedef struct {
    int w, h;
    int32_t *cover; /* signed height of the edge pieces in a cell */
    int32_t *area;  /* sum of (x_in + x_out) * dy over the pieces */
} raster;

static inline void cell_add(raster *r, int ex, int ey, int xa, int xb, int dy)
{
    if (dy == 0 || ex < 0 || ex >= r->w)
        return;
    size_t i = (size_t)ey * (size_t)r->w + (size_t)ex;
    r->cover[i] += dy;
    r->area[i] += (int32_t)((xa + xb) * dy);
}

/* a piece that stays inside pixel row ey; it may cross columns. `sign`
 * is the edge's direction (+1 downward) and turns the accumulated
 * height into a winding contribution. (x0,y0)-(x1,y1) is the WHOLE
 * segment the piece belongs to: every crossing is computed from it, so
 * the 1/512 px rounding of one crossing never feeds the next (an
 * incremental DDA flattens a 48 px edge that drifts 0.1 px into a
 * perfectly horizontal one, because each step rounds its own tiny
 * slope to zero). */
static inline int cross_x(int x0, int y0, int dx, int dy, int y)
{
    int64_t num = (int64_t)dx * (y - y0);
    return x0 + (int)((num >= 0 ? num + dy / 2 : num - dy / 2) / dy);
}

static inline int cross_y(int x0, int y0, int dx, int dy, int x)
{
    int64_t num = (int64_t)dy * (x - x0);
    if (dx < 0)
        num = -num, dx = -dx;
    return y0 + (int)((num >= 0 ? num + dx / 2 : num - dx / 2) / dx);
}

static void render_scanline(raster *r, int ey, int x0, int y0, int dx,
                            int dy, int ya, int yb, int sign)
{
    int xa = cross_x(x0, y0, dx, dy, ya);
    int xb = cross_x(x0, y0, dx, dy, yb);
    int ex1 = fdiv(xa, PONE), ex2 = fdiv(xb, PONE);
    if (ex1 == ex2) {
        cell_add(r, ex1, ey, xa - ex1 * PONE, xb - ex1 * PONE,
                 (yb - ya) * sign);
        return;
    }
    int step = ex2 > ex1 ? 1 : -1;
    int ex = ex1, fx = xa, fy = ya;
    while (ex != ex2) {
        /* where the line crosses the column boundary */
        int xe = (ex + (step > 0)) * PONE;
        int ye = cross_y(x0, y0, dx, dy, xe);
        cell_add(r, ex, ey, fx - ex * PONE, xe - ex * PONE, (ye - fy) * sign);
        fx = xe;
        fy = ye;
        ex += step;
    }
    cell_add(r, ex2, ey, fx - ex2 * PONE, xb - ex2 * PONE, (yb - fy) * sign);
}

/* a line, split at pixel-row boundaries; the winding direction is kept
 * (an upward edge cancels a downward one) */
static void render_line(raster *r, int x0, int y0, int x1, int y1)
{
    if (y0 == y1)
        return; /* horizontal: no winding change */
    int sign = 1;
    if (y0 > y1) {
        int t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        sign = -1;
    }
    int dx = x1 - x0, dy = y1 - y0;
    int ey0 = fdiv(y0, PONE), ey1 = fdiv(y1, PONE);
    for (int ey = ey0; ; ey++) {
        int ya = ey == ey0 ? y0 : ey * PONE;
        int yb = ey < ey1 ? (ey + 1) * PONE : y1;
        render_scanline(r, ey, x0, y0, dx, dy, ya, yb, sign);
        if (ey >= ey1)
            break;
    }
}

static int imax3(int a, int b, int c)
{
    int m = a > b ? a : b;
    return m > c ? m : c;
}

static int iabs(int v)
{
    return v < 0 ? -v : v;
}

/* quadratic and cubic Bezier flattening by recursive halving; the
 * subdivision stops when the curve is within FLAT_TOL of its chord */
static void flat_quad(raster *r, int x0, int y0, int x1, int y1, int x2,
                      int y2, int depth)
{
    /* max deviation of a quad from its chord = |2c - a - b| / 2 */
    int dev = imax3(iabs(2 * x1 - x0 - x2), iabs(2 * y1 - y0 - y2), 0);
    if (depth >= 14 || dev <= 2 * FLAT_TOL) {
        render_line(r, x0, y0, x2, y2);
        return;
    }
    int ax = (x0 + x1) >> 1, ay = (y0 + y1) >> 1;
    int bx = (x1 + x2) >> 1, by = (y1 + y2) >> 1;
    int cx = (ax + bx) >> 1, cy = (ay + by) >> 1;
    flat_quad(r, x0, y0, ax, ay, cx, cy, depth + 1);
    flat_quad(r, cx, cy, bx, by, x2, y2, depth + 1);
}

static void flat_cubic(raster *r, int x0, int y0, int x1, int y1, int x2,
                       int y2, int x3, int y3, int depth)
{
    /* deviation from the chord <= max distance of the control points
     * from their thirds-of-the-way positions */
    int dx = x3 - x0, dy = y3 - y0;
    int e1x = 3 * (x1 - x0) - dx, e1y = 3 * (y1 - y0) - dy;
    int e2x = 3 * (x2 - x0) - 2 * dx, e2y = 3 * (y2 - y0) - 2 * dy;
    int dev = imax3(iabs(e1x), iabs(e1y), imax3(iabs(e2x), iabs(e2y), 0));
    if (depth >= 14 || dev <= 3 * FLAT_TOL) {
        render_line(r, x0, y0, x3, y3);
        return;
    }
    int x01 = (x0 + x1) >> 1, y01 = (y0 + y1) >> 1;
    int x12 = (x1 + x2) >> 1, y12 = (y1 + y2) >> 1;
    int x23 = (x2 + x3) >> 1, y23 = (y2 + y3) >> 1;
    int x012 = (x01 + x12) >> 1, y012 = (y01 + y12) >> 1;
    int x123 = (x12 + x23) >> 1, y123 = (y12 + y23) >> 1;
    int xm = (x012 + x123) >> 1, ym = (y012 + y123) >> 1;
    flat_cubic(r, x0, y0, x01, y01, x012, y012, xm, ym, depth + 1);
    flat_cubic(r, xm, ym, x123, y123, x23, y23, x3, y3, depth + 1);
}

/* walk one contour in 26.8 pixel space (y-down) and emit its edges */
static void emit_contour(raster *r, const int *X, const int *Y,
                         const bool *on, int n, bool cubic)
{
    if (n < 3)
        return;
    /* start on an on-curve point so the runs below run from on to on. A
     * TrueType contour may legally start off-curve: when it has on-curve
     * points the walk is rotated to the first of them; a contour of only
     * off-curve points (circles are usually drawn that way) starts at the
     * implied on-curve midpoint between its last and first point. */
    int first = -1;
    for (int i = 0; i < n; i++) {
        if (on[i]) {
            first = i;
            break;
        }
    }
    int sx, sy, k;
    if (first >= 0) {
        sx = X[first];
        sy = Y[first];
        k = 1;
    } else {
        first = 0;
        sx = (X[n - 1] + X[0]) >> 1;
        sy = (Y[n - 1] + Y[0]) >> 1;
        k = 0;
    }
#define PT(k) ((first + (k)) % n)
    int cx = sx, cy = sy;
    while (k < n) {
        int i = PT(k);
        if (on[i]) {
            render_line(r, cx, cy, X[i], Y[i]);
            cx = X[i];
            cy = Y[i];
            k++;
            continue;
        }
        /* a run of off-curve points: TrueType takes them one at a time
         * (quadratics with implied on-curve midpoints), CFF in pairs
         * (cubics). The run ends at the next on-curve point or, when it
         * reaches the end of the contour, at the start point. */
        int start = k;
        while (k < n && !on[PT(k)])
            k++;
        int cnt = k - start;
        int endi = k < n ? PT(k) : -1;
        int s = 0;
        while (s < cnt) {
            int i1 = PT(start + s);
            int ex = endi >= 0 ? X[endi] : sx;
            int ey = endi >= 0 ? Y[endi] : sy;
            if (cubic && s + 1 < cnt) {
                int i2 = PT(start + s + 1);
                if (s + 2 < cnt) { /* implied midpoint between cubics */
                    int i3 = PT(start + s + 2);
                    ex = (X[i2] + X[i3]) >> 1;
                    ey = (Y[i2] + Y[i3]) >> 1;
                }
                flat_cubic(r, cx, cy, X[i1], Y[i1], X[i2], Y[i2], ex, ey, 0);
                s += 2;
            } else {
                if (s + 1 < cnt) { /* implied on-curve midpoint */
                    int i2 = PT(start + s + 1);
                    ex = (X[i1] + X[i2]) >> 1;
                    ey = (Y[i1] + Y[i2]) >> 1;
                }
                flat_quad(r, cx, cy, X[i1], Y[i1], ex, ey, 0);
                s += 1;
            }
            cx = ex;
            cy = ey;
        }
    }
    if (cx != sx || cy != sy)
        render_line(r, cx, cy, sx, sy);
#undef PT
}

static void rasterize(const int *X, const int *Y, const bool *on,
                      const int *start, const int *count, int ncontours,
                      bool cubic, int w, int h, uint8_t *bitmap)
{
    size_t cells = (size_t)w * (size_t)h;
    raster r = { w, h, NULL, NULL };
    r.cover = calloc(cells, sizeof(int32_t));
    r.area = calloc(cells, sizeof(int32_t));
    if (!r.cover || !r.area) {
        free(r.cover);
        free(r.area);
        return;
    }
    for (int c = 0; c < ncontours; c++)
        emit_contour(&r, X + start[c], Y + start[c], on + start[c],
                     count[c], cubic);
    for (int ey = 0; ey < h; ey++) {
        const int32_t *cv = r.cover + (size_t)ey * (size_t)w;
        const int32_t *ar = r.area + (size_t)ey * (size_t)w;
        uint8_t *row = bitmap + (size_t)ey * (size_t)w;
        int32_t run = 0; /* winding accumulated so far in this row */
        for (int ex = 0; ex < w; ex++) {
            int32_t cov = 2 * PONE * (run + cv[ex]) - ar[ex];
            run += cv[ex];
            if (cov < 0)
                cov = -cov;
            int alpha;
            if (cov >= COVERAGE_FULL)
                alpha = 255;
            else
                alpha = (int)(((int64_t)cov * 255 + COVERAGE_FULL / 2) /
                              COVERAGE_FULL);
            if (alpha)
                row[ex] = (uint8_t)alpha;
        }
    }
    free(r.cover);
    free(r.area);
}

/* ------------------------------------------------------- vertical fitting --- */

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static double median(double *v, int n)
{
    if (n <= 0)
        return 0.0;
    qsort(v, (size_t)n, sizeof(double), cmp_double);
    return n & 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

/* scaled extreme (top: the smallest y-down position, bottom: the largest)
 * of a glyph over its points; false when the glyph has no outline */
static bool glyph_extreme(const fdk_sfnt *sf, uint32_t cp, double scale,
                          bool top, double *out)
{
    uint32_t gid = fdk__cmap_lookup(sf, cp);
    if (gid == 0 || gid >= sf->num_glyphs)
        return false;
    fdk_outline o;
    memset(&o, 0, sizeof(o));
    if (!fdk__outline_load(sf, (uint16_t)gid, &o) || o.n == 0) {
        fdk__outline_free(&o);
        return false;
    }
    double ext = top ? 1e30 : -1e30;
    for (int i = 0; i < o.n; i++) {
        for (int j = 0; j < o.c[i].n; j++) {
            double py = -o.c[i].pts[j].y * scale; /* y-down */
            if (top ? py < ext : py > ext)
                ext = py;
        }
    }
    fdk__outline_free(&o);
    *out = ext;
    return ext < 1e29 && ext > -1e29;
}

/* the median extreme of a set of reference characters; false when the
 * font maps none of them */
static bool refs_extreme(const fdk_sfnt *sf, const uint32_t *cps, int n,
                         double scale, bool top, double *out)
{
    double v[16];
    int m = 0;
    for (int i = 0; i < n && m < 16; i++) {
        if (glyph_extreme(sf, cps[i], scale, top, &v[m]))
            m++;
    }
    *out = median(v, m);
    return m > 0;
}

static void add_zone(fdk_zones *zf, double center, bool bottom)
{
    if (zf->n >= FDK_ZONES_MAX)
        return;
    zf->z[zf->n].center = center;
    zf->z[zf->n].target = iround(center);
    zf->z[zf->n].bottom = bottom;
    zf->n++;
}

void fdk__zones_init(fdk_zones *zf, const fdk_sfnt *sf, double scale)
{
    memset(zf, 0, sizeof(*zf));
    static const uint32_t caps[] = { 'H', 'E', 'I', 'L', 'T', 'F', 'Z' };
    static const uint32_t xheight[] = { 'x', 'z', 'v', 'w', 'n', 'm', 'u', 'r' };
    static const uint32_t ascenders[] = { 'l', 'd', 'b', 'h', 'k' };
    static const uint32_t descenders[] = { 'p', 'q', 'g', 'y', 'j' };
    static const uint32_t cjk[] = { 0x56FD, 0x65E5, 0x672C, 0x4E2D, 0x4E0A };
    double v;
    double ppem = scale * sf->units_per_em;
    /* round letters overshoot the flat line by 1-2% of the em: small
     * enough to pull onto the line at text sizes, kept (rounded up to
     * a pixel) once it is visible */
    zf->overshoot = 0.28 + 0.012 * ppem;
    if (zf->overshoot > 0.75)
        zf->overshoot = 0.75;

    add_zone(zf, 0.0, true); /* baseline */
    /* x-height and cap height are declared by OS/2 when present */
    double xh = 0, cap = 0;
    bool have_xh = false, have_cap = false;
    fdk_sfnt *mut = (fdk_sfnt *)sf;
    uint32_t len = 0;
    const uint8_t *os2 = fdk__find_table(mut, 0x4F532F32u /* 'OS/2' */, &len);
    if (os2 && len >= 90 && fdk__be_u16(os2) >= 2) {
        uint16_t sx = fdk__be_u16(os2 + 86), sc = fdk__be_u16(os2 + 88);
        if (sx) {
            xh = -(double)sx * scale;
            have_xh = true;
        }
        if (sc) {
            cap = -(double)sc * scale;
            have_cap = true;
        }
    }
    if (!have_xh && refs_extreme(sf, xheight, 8, scale, true, &v))
        xh = v;
    if (!have_cap && refs_extreme(sf, caps, 7, scale, true, &v))
        cap = v;
    if (xh)
        add_zone(zf, xh, false);
    if (cap)
        add_zone(zf, cap, false);
    if (refs_extreme(sf, ascenders, 5, scale, true, &v))
        add_zone(zf, v, false);
    if (refs_extreme(sf, descenders, 5, scale, false, &v))
        add_zone(zf, v, true);
    /* the Han body: flat top and bottom of a few box-like characters */
    if (refs_extreme(sf, cjk, 5, scale, true, &v))
        add_zone(zf, v, false);
    if (refs_extreme(sf, cjk, 5, scale, false, &v))
        add_zone(zf, v, true);
}

/* snapped position for a point inside a zone band; INT_MIN when it is
 * in none (the nearest zone wins when bands overlap) */
static int zone_target(const fdk_zones *zf, double py)
{
    int best = INT_MIN;
    double bestd = 1e30;
    for (int i = 0; i < zf->n; i++) {
        const fdk_zone *z = &zf->z[i];
        int target;
        double d;
        if (z->bottom) {
            if (py < z->target - 0.5 || py > z->center + zf->overshoot)
                continue;
            d = py - z->center;
            target = z->target + (d >= 0.5 ? 1 : 0);
        } else {
            if (py > z->target + 0.5 || py < z->center - zf->overshoot)
                continue;
            d = z->center - py;
            target = z->target - (d >= 0.5 ? 1 : 0);
        }
        d = py - z->center;
        if (d < 0)
            d = -d;
        if (d < bestd) {
            bestd = d;
            best = target;
        }
    }
    return best;
}

/* a horizontal stroke: a straight on-curve segment that is flat at this
 * size (designers draw flat joins flat, so anything steeper than ~3%
 * slope is a diagonal) */
static bool is_flat(double dy, double dx)
{
    if (dy < 0)
        dy = -dy;
    if (dx < 0)
        dx = -dx;
    return dy <= 0.05 + 0.05 * dx;
}

typedef struct {
    double y;  /* the stroke's position */
    int target;
    int ci, a, b; /* contour and its two endpoints */
    bool keep;     /* a hairline: leave it where it is */
} hstroke;

static int cmp_stroke(const void *pa, const void *pb)
{
    const hstroke *a = pa, *b = pb;
    return a->y < b->y ? -1 : a->y > b->y;
}

/*
 * Vertical grid fitting of a scaled outline (y-down, baseline at 0).
 * Points inside a zone band move to the zone's snapped position, flat
 * strokes snap to whole pixels (a stroke thinner than one pixel keeps
 * one), and every other point of the contour is shifted in proportion to
 * its position between the two nearest moved points around the loop.
 */
static void grid_fit(fdk_outline *o, const fdk_zones *zf)
{
    int npts = 0;
    for (int c = 0; c < o->n; c++)
        npts += o->c[c].n;
    if (npts == 0)
        return;
    double *tgt = malloc((size_t)npts * sizeof(double));
    bool *touched = calloc((size_t)npts, 1);
    if (!tgt || !touched) {
        free(tgt);
        free(touched);
        return;
    }
    int *start = malloc((size_t)o->n * sizeof(int));
    if (!start) {
        free(tgt);
        free(touched);
        return;
    }

    /* pass 1: zones */
    int base = 0;
    for (int c = 0; c < o->n; c++) {
        start[c] = base;
        fdk_contour *ct = &o->c[c];
        for (int i = 0; i < ct->n; i++, base++) {
            tgt[base] = ct->pts[i].y;
            if (!ct->pts[i].on)
                continue;
            int t = zone_target(zf, ct->pts[i].y);
            if (t != INT_MIN) {
                tgt[base] = t;
                touched[base] = true;
            }
        }
    }

    /* pass 2: flat strokes outside the zones */
    hstroke *st = NULL;
    int nst = 0, capst = 0;
    for (int c = 0; c < o->n; c++) {
        fdk_contour *ct = &o->c[c];
        for (int i = 0; i < ct->n; i++) {
            int j = (i + 1) % ct->n;
            const fdk_gpoint *a = &ct->pts[i], *b = &ct->pts[j];
            if (!a->on || !b->on || ct->n < 3)
                continue;
            if (!is_flat(b->y - a->y, b->x - a->x))
                continue;
            if (nst == capst) {
                capst = capst ? capst * 2 : 16;
                hstroke *ns = realloc(st, (size_t)capst * sizeof(*st));
                if (!ns)
                    goto done;
                st = ns;
            }
            st[nst].y = (a->y + b->y) / 2.0;
            st[nst].ci = c;
            st[nst].a = start[c] + i;
            st[nst].b = start[c] + j;
            st[nst].keep = false;
            nst++;
        }
    }
    if (nst) {
        qsort(st, (size_t)nst, sizeof(*st), cmp_stroke);
        /* collinear segments at the same height are one stroke */
        int *grp = malloc((size_t)nst * sizeof(int));
        int ngrp = 0;
        if (!grp)
            goto done;
        for (int k = 0; k < nst; k++) {
            if (k == 0 || st[k].y - st[k - 1].y >= 0.1)
                ngrp++;
            grp[k] = ngrp - 1;
        }
        double *gy = malloc((size_t)ngrp * sizeof(double));
        int *gt = malloc((size_t)ngrp * sizeof(int));
        int *members = calloc((size_t)ngrp, sizeof(int));
        bool *gkeep = calloc((size_t)ngrp, 1);
        if (!gy || !gt || !members || !gkeep) {
            free(grp);
            free(gy);
            free(gt);
            free(members);
            free(gkeep);
            goto done;
        }
        for (int k = 0; k < nst; k++) {
            int g = grp[k];
            members[g]++;
            gy[g] += st[k].y;
        }
        for (int k = 0; k < ngrp; k++) {
            gy[k] /= members[k];
            int t = zone_target(zf, gy[k]);
            gt[k] = t != INT_MIN ? t : iround(gy[k]);
        }
        /* strokes thinner than 0.35 px are hairlines: snapping them to
         * one pixel would double their weight, so they stay unsnapped */
        for (int k = 0; k + 1 < ngrp; k++) {
            if (gy[k + 1] - gy[k] < 0.35)
                gkeep[k] = gkeep[k + 1] = true;
        }
        for (int k = 0; k < ngrp; k++) {
            if (gkeep[k])
                continue;
            /* the stroke below another one: keep at least one pixel
             * between them when they are less than 1.5 px apart */
            if (k > 0 && !gkeep[k - 1] && gy[k] - gy[k - 1] < 1.5 &&
                gt[k] <= gt[k - 1])
                gt[k] = gt[k - 1] + 1;
        }
        for (int k = 0; k < nst; k++) {
            int g = grp[k];
            if (gkeep[g])
                continue;
            if (!touched[st[k].a]) {
                tgt[st[k].a] = gt[g];
                touched[st[k].a] = true;
            }
            if (!touched[st[k].b]) {
                tgt[st[k].b] = gt[g];
                touched[st[k].b] = true;
            }
        }
        free(grp);
        free(gy);
        free(gt);
        free(members);
        free(gkeep);
    }

    /* pass 3: move every other point with its neighbours around the
     * contour loop */
    for (int c = 0; c < o->n; c++) {
        fdk_contour *ct = &o->c[c];
        int n = ct->n, s = start[c];
        if (n < 2)
            continue;
        int first = -1, last = -1;
        for (int i = 0; i < n; i++) {
            if (touched[s + i]) {
                if (first < 0)
                    first = i;
                last = i;
            }
        }
        if (first < 0)
            continue;
        for (int i = 0; i < n; i++) {
            if (touched[s + i]) {
                ct->pts[i].y = tgt[s + i];
                continue;
            }
            /* the previous and next moved points, cyclically */
            int pi = -1, qi = -1;
            for (int k = i - 1; k >= 0; k--) {
                if (touched[s + k]) {
                    pi = k;
                    break;
                }
            }
            if (pi < 0)
                pi = last;
            for (int k = i + 1; k < n; k++) {
                if (touched[s + k]) {
                    qi = k;
                    break;
                }
            }
            if (qi < 0)
                qi = first;
            double yp = ct->pts[pi].y, yq = ct->pts[qi].y;
            double sp = tgt[s + pi] - yp, sq = tgt[s + qi] - yq;
            double t = yq != yp ? (ct->pts[i].y - yp) / (yq - yp) : 0.0;
            ct->pts[i].y += sp + (sq - sp) * t;
        }
    }
done:
    free(st);
    free(start);
    free(tgt);
    free(touched);
}

/* ------------------------------------------------------------- rendering --- */

void fdk__glyph_render(const fdk_outline *o, const fdk_zones *zf,
                       double scale, double dx, fdk_glyph_bit *out)
{
    memset(out, 0, sizeof(*out));
    int npts = 0;
    for (int c = 0; c < o->n; c++)
        npts += o->c[c].n;
    if (npts == 0)
        return;

    /* scaled copies of the points, y-down, shifted by the subpixel phase */
    double *px = malloc((size_t)npts * sizeof(double));
    double *py = malloc((size_t)npts * sizeof(double));
    bool *on = malloc((size_t)npts);
    int *cstart = malloc((size_t)o->n * sizeof(int));
    int *ccount = malloc((size_t)o->n * sizeof(int));
    int *X = malloc((size_t)npts * sizeof(int));
    int *Y = malloc((size_t)npts * sizeof(int));
    if (!px || !py || !on || !cstart || !ccount || !X || !Y)
        goto out;

    int base = 0, ncont = 0;
    double minx = 1e30, maxx = -1e30, miny = 1e30, maxy = -1e30;
    for (int c = 0; c < o->n; c++) {
        const fdk_contour *ct = &o->c[c];
        if (ct->n < 3)
            continue; /* nothing to fill */
        cstart[ncont] = base;
        ccount[ncont] = ct->n;
        ncont++;
        for (int i = 0; i < ct->n; i++, base++) {
            double x = ct->pts[i].x * scale + dx;
            double y = -ct->pts[i].y * scale;
            px[base] = x;
            py[base] = y;
            on[base] = ct->pts[i].on;
            if (x < minx) minx = x;
            if (x > maxx) maxx = x;
            if (y < miny) miny = y;
            if (y > maxy) maxy = y;
        }
    }
    if (ncont == 0)
        goto out;

    if (zf) {
        /* grid fitting works on an fdk_outline; wrap the scaled points */
        fdk_outline tmp = { NULL, 0, 0, false };
        tmp.c = malloc((size_t)ncont * sizeof(fdk_contour));
        if (!tmp.c)
            goto out;
        tmp.n = ncont;
        for (int c = 0; c < ncont; c++) {
            tmp.c[c].n = ccount[c];
            tmp.c[c].cap = ccount[c];
            tmp.c[c].pts = malloc((size_t)ccount[c] * sizeof(fdk_gpoint));
            if (!tmp.c[c].pts) {
                tmp.n = c;
                fdk__outline_free(&tmp);
                goto out;
            }
            for (int i = 0; i < ccount[c]; i++) {
                int k = cstart[c] + i;
                tmp.c[c].pts[i] = (fdk_gpoint){ px[k], py[k], on[k] };
            }
        }
        grid_fit(&tmp, zf);
        for (int c = 0; c < ncont; c++)
            for (int i = 0; i < ccount[c]; i++)
                py[cstart[c] + i] = tmp.c[c].pts[i].y;
        fdk__outline_free(&tmp);
        miny = maxy = py[0];
        for (int k = 0; k < base; k++) {
            if (py[k] < miny) miny = py[k];
            if (py[k] > maxy) maxy = py[k];
        }
    }

    {
        int x0 = ifloor(minx), x1 = ifloor(maxx) + 1;
        int y0 = ifloor(miny), y1 = ifloor(maxy) + 1;
        int w = x1 - x0, h = y1 - y0;
        if (w < 1 || h < 1 || w > 4096 || h > 4096 ||
            (int64_t)w * h > 4 * 1024 * 1024)
            goto out;
        for (int k = 0; k < base; k++) {
            X[k] = iround((px[k] - x0) * PONE);
            Y[k] = iround((py[k] - y0) * PONE);
        }
        uint8_t *bitmap = calloc((size_t)w * (size_t)h, 1);
        if (!bitmap)
            goto out;
        rasterize(X, Y, on, cstart, ccount, ncont, o->cubic, w, h, bitmap);
        out->bitmap = bitmap;
        out->w = w;
        out->h = h;
        out->xoff = x0;
        out->yoff = -y0;
    }
out:
    free(px);
    free(py);
    free(on);
    free(cstart);
    free(ccount);
    free(X);
    free(Y);
}
