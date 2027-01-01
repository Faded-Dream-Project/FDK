/*
 * FDK — glyph engine: TrueType outline loading, outline scaling, grid
 * fitting (stems and horizontal features to the pixel grid) and the
 * rasterizer.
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
#include "fdk_internal.h"
#include "fdk_font.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef FDK_GLYPH_DEBUG
#include <stdio.h>
#endif

/* ------------------------------------------------------------ tiny math --- */

static int div266(int v, int n)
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
        fdk_contour *c = fdk__mem_grow(o->c, (size_t)cap, sizeof(*c));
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
        fdk_gpoint *p = fdk__mem_grow(ct->pts, (size_t)cap, sizeof(*p));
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
/* the left side bearing shift of the top-level glyph: the delta of its
 * first phantom point (the point that carries the shift's variation) */
typedef struct {
    double pp1_dx;
    bool has_pp1;
} bearing_t;

static bool glyf_outline_rec(const fdk_sfnt *t, uint16_t gid, affine_t m, fdk_outline *o,
                             int depth, bearing_t *bearing)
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
        /* a variable font's deltas for the component offsets (up to 64
         * components and the four phantom points) */
        double cdx[68], cdy[68];
        int n_comp = 0;
        bool has_comp_deltas =
            t->var && t->var->active && fdk__var_gvar(t->var, gid, cdx, cdy, 68, NULL, NULL, NULL, 0);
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
                /* a variable font moves the component's offset */
                if (has_comp_deltas && n_comp < 64) {
                    dx += cdx[n_comp];
                    dy += cdy[n_comp];
                }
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
            n_comp++;
            if (!glyf_outline_rec(t, comp, affine_mul(local, m), o, depth + 1, NULL))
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
        /* the phantom points follow the component offsets */
        if (depth == 0 && has_comp_deltas) {
            bearing->pp1_dx = cdx[n_comp];
            bearing->has_pp1 = true;
        }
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
    int32_t *xs = fdk__mem_alloc((size_t)npts, sizeof(int32_t));
    int32_t *ys = fdk__mem_alloc((size_t)npts, sizeof(int32_t));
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
    /* a variable font's deltas for this glyph (its points and the four
     * phantom points that follow them) */
    double *px = NULL, *py = NULL;
    if (t->var && t->var->active && npts > 0) {
        double *d = malloc(sizeof(double) * 2 * ((size_t)npts + 4));
        if (d) {
            if (fdk__var_gvar(t->var, gid, d, d + npts + 4, npts + 4, xs, ys, end_pt, ncont)) {
                if (depth == 0) {
                    bearing->pp1_dx = d[npts];
                    bearing->has_pp1 = true;
                }
                px = malloc(sizeof(double) * 2 * (size_t)npts);
                if (px) {
                    py = px + npts;
                    for (int j = 0; j < npts; j++) {
                        px[j] = xs[j] + d[j];
                        py[j] = ys[j] + d[npts + 4 + j];
                    }
                }
            }
            free(d);
        }
    }
    /* emit contours (transformed) */
    {
        int start = 0;
        bool ok = true;
        for (int c = 0; c < ncont && ok; c++) {
            int end = end_pt[c];
            for (int j = start; j <= end && ok; j++) {
                fdk_gpoint q = affine_pt(m, px ? px[j] : (double)xs[j],
                                         py ? py[j] : (double)ys[j], (flags[j] & 0x01u) != 0);
                if (j == start)
                    ok = fdk__outline_push(o, q.x, q.y, q.on);
                else
                    ok = fdk__outline_pt(o, q.x, q.y, q.on);
            }
            start = end + 1;
        }
        free(px);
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

/* the left side bearing of a glyph: the hmtx table holds
 * leftSideBearing entries next to the advances of its first
 * numberOfHMetrics glyphs and, for the rest, as bare entries after
 * them (their advance repeats the last one); false when out of range */
static bool hmtx_lsb(const fdk_sfnt *t, uint16_t gid, int16_t *lsb)
{
    uint32_t nh = (uint32_t)t->num_hmetrics, at;
    if (t->num_hmetrics <= 0 || !t->hmtx)
        return false;
    at = gid < nh ? (uint32_t)gid * 4 + 2 : nh * 4 + ((uint32_t)gid - nh) * 2;
    if (at + 2 > t->hmtx_len)
        return false;
    *lsb = fdk__be_i16(t->hmtx + at);
    return true;
}

/* the x of the glyph header's box, 0 for an empty or bad glyph */
static int glyf_xmin(const fdk_sfnt *t, uint16_t gid)
{
    uint32_t off, end;
    if (t->loca_long) {
        if ((size_t)gid * 4 + 8 > t->loca_len)
            return 0;
        off = fdk__be_u32(t->loca + (size_t)gid * 4);
        end = fdk__be_u32(t->loca + (size_t)gid * 4 + 4);
    } else {
        if ((size_t)gid * 2 + 4 > t->loca_len)
            return 0;
        off = (uint32_t)fdk__be_u16(t->loca + (size_t)gid * 2) * 2u;
        end = (uint32_t)fdk__be_u16(t->loca + (size_t)gid * 2 + 2) * 2u;
    }
    if (end < off || end > t->glyf_len || end == off || t->glyf_len - off < 10)
        return 0;
    return fdk__be_i16(t->glyf + off + 2);
}

bool fdk__outline_point(const fdk_sfnt *sf, uint16_t gid, uint16_t index, int32_t *x, int32_t *y)
{
    if (!sf->glyf || !sf->loca)
        return false;
    fdk_outline o;
    memset(&o, 0, sizeof o);
    bool found = false;
    if (fdk__outline_load((fdk_sfnt *)sf, gid, &o)) {
        int at = 0;
        for (int c = 0; c < o.n && !found; c++)
            for (int k = 0; k < o.c[c].n; k++, at++)
                if (at == index) {
                    *x = (int32_t)llround(o.c[c].pts[k].x);
                    *y = (int32_t)llround(o.c[c].pts[k].y);
                    found = true;
                    break;
                }
    }
    fdk__outline_free(&o);
    return found;
}

bool fdk__glyf_outline(const fdk_sfnt *t, uint16_t gid, fdk_outline *o)
{
    if (!t->glyf || !t->loca)
        return false;
    bearing_t bearing = { 0, false };
    if (!glyf_outline_rec(t, gid, AFFINE_ID, o, 0, &bearing))
        return false;
    /* Every renderer places a TrueType glyph by its left side bearing: the
     * points move by the hmtx bearing minus the x of the glyph header's box
     * (the "undocumented rasterizer behaviour" FreeType and HarfBuzz
     * follow), so the ink starts at the bearing whatever the header says.
     * In a variable font the first phantom point carries that shift's own
     * deltas. The shift is applied once, to the whole glyph. */
    if (o->n > 0 && t->hmtx && t->num_hmetrics > 0) {
        int16_t lsb;
        if (hmtx_lsb(t, gid, &lsb)) {
            double shift = (double)glyf_xmin(t, gid) - lsb +
                           (bearing.has_pp1 ? bearing.pp1_dx : 0.0);
            if (shift != 0)
                for (int c = 0; c < o->n; c++)
                    for (int i = 0; i < o->c[c].n; i++)
                        o->c[c].pts[i].x -= shift;
        }
    }
    return true;
}

bool fdk__outline_load(const fdk_sfnt *t, uint16_t gid, fdk_outline *o)
{
    if (t->is_cff)
        return fdk__cff_outline(t, gid, o);
    return fdk__glyf_outline(t, gid, o);
}

/* the box of a TrueType glyph as HarfBuzz reports its extents, in font
 * units (xmin, ymin, xmax, ymax): the header's box, its left edge at
 * the left side bearing of hmtx (an empty glyph has the box of zero,
 * the way every renderer shifts the points). False when the font has
 * no 'glyf' outlines or the glyph is out of range. */
bool fdk__glyf_header_box(const fdk_sfnt *t, uint16_t gid, int32_t box[4])
{
    if (!t->glyf || !t->loca || gid >= t->num_glyphs)
        return false;
    uint32_t off, end;
    if (t->loca_long) {
        if ((size_t)gid * 4 + 8 > t->loca_len)
            return false;
        off = fdk__be_u32(t->loca + (size_t)gid * 4);
        end = fdk__be_u32(t->loca + (size_t)gid * 4 + 4);
    } else {
        if ((size_t)gid * 2 + 4 > t->loca_len)
            return false;
        off = (uint32_t)fdk__be_u16(t->loca + (size_t)gid * 2) * 2u;
        end = (uint32_t)fdk__be_u16(t->loca + (size_t)gid * 2 + 2) * 2u;
    }
    box[0] = box[1] = box[2] = box[3] = 0;
    if (end < off || end > t->glyf_len || end == off || t->glyf_len - off < 10)
        return true;
    const uint8_t *h = t->glyf + off;
    if (fdk__be_i16(h) == 0)
        return true; /* no contours: an empty glyph */
    int16_t xmin = fdk__be_i16(h + 2), ymin = fdk__be_i16(h + 4);
    int16_t xmax = fdk__be_i16(h + 6), ymax = fdk__be_i16(h + 8);
    int16_t lsb = xmin < xmax ? xmin : xmax;
    (void)hmtx_lsb(t, gid, &lsb);
    /* as HarfBuzz reports a TrueType glyph: from its left side bearing,
     * as wide as its ink is */
    box[0] = lsb;
    box[1] = ymin < ymax ? ymin : ymax;
    box[2] = xmin < xmax ? lsb + (xmax - xmin) : lsb;
    box[3] = ymin < ymax ? ymax : ymin;
    return true;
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
    int ex1 = div266(xa, PONE), ex2 = div266(xb, PONE);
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
    int ey0 = div266(y0, PONE), ey1 = div266(y1, PONE);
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

static double face_width(const fdk_sfnt *sf, double scale,
                         const uint32_t *cps, int n, bool vertical);
static double standard_px(double std);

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
    /* inside the line, features of the same height differ a little by
     * design tolerance; further in is another feature — the inner edge of
     * a stroke — which keeps a place of its own */
    zf->under = 0.15 + 0.008 * ppem;

    zf->ppem = ppem;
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
    /* the face's stem and stroke widths (stroke_width_px) */
    static const uint32_t stems[] = { 'H', 'l', 'n', 'u', 'm' };
    static const uint32_t bars[] = { 'H', 'E', 'e', 'f' };
    zf->stem = face_width(sf, scale, stems, 5, true);
    zf->bar = face_width(sf, scale, bars, 4, false);
    zf->stem_snap = standard_px(zf->stem);
    zf->bar_snap = standard_px(zf->bar);
#ifdef FDK_GLYPH_DEBUG
    fprintf(stderr, "face: stem %.3f -> %.3f bar %.3f -> %.3f (ppem %.2f)\n",
            zf->stem, zf->stem_snap, zf->bar, zf->bar_snap, ppem);
#endif
}

/* Snapped position for an edge inside a zone band, INT_MIN when it is in
 * none (the nearest zone wins when bands overlap). The band reaches
 * `overshoot` beyond the flat line — round letters overshoot it by 1–2%
 * of the em — and `under` inside it, where a feature of the same height
 * may sit within design tolerance. It is deliberately narrow: the inner
 * edge of a stroke at a zone is a feature of its own, and snapping it
 * onto the zone would close the stroke. */
static int zone_target(const fdk_zones *zf, double py)
{
    int best = INT_MIN;
    double bestd = 1e30;
    for (int i = 0; i < zf->n; i++) {
        const fdk_zone *z = &zf->z[i];
        double d = py - z->center;        /* +: below the center */
        double out = z->bottom ? d : -d;  /* +: beyond the flat line */
        if (out > zf->overshoot || -out > zf->under)
            continue;
        /* an overshoot of half a pixel or more is kept, a row of its own */
        int target = z->target + (out >= 0.5 ? (z->bottom ? 1 : -1) : 0);
        if (fabs(d) < bestd) {
            bestd = fabs(d);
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

/* the narrowest width treated as a stroke (px); under it a line is a
 * hairline and is never widened */
#define STEM_MIN 0.45

/*
 * The points between two moved neighbours follow by interpolation along
 * the contour (TrueType's IUP rule): with the same shift when both moved
 * alike, else a blend of their shifts — by distance when they share a
 * position, by position in between. A point beyond both takes the shift
 * of the nearer one, so nothing is left behind.
 */
static void iup_contour(int n, const double *org, const double *cur,
                        double *shift, int *moved)
{
    int nmv = 0;
    for (int i = 0; i < n; i++)
        nmv += moved[i] != 0;
    if (nmv == 0 || nmv == n)
        return;
    bool again = true;
    while (again) {
        again = false;
        for (int k = 0; k < n; k++) {
            if (!moved[k])
                continue;
            int m = 0;
            while (!moved[(k + m + 1) % n])
                m++;
            int j = (k + m + 1) % n;
            if (!m)
                continue;
            double ok = org[k], oj = org[j];
            double dk = cur[k] - ok, dj = cur[j] - oj;
            for (int t = 1; t <= m; t++) {
                int p = (k + t) % n;
                double op = org[p], nx;
                if (dk == dj) /* both moved alike: the stretch follows */
                    nx = op + dk;
                else if (ok == oj) /* same position: blend by distance */
                    nx = op + dk + (dj - dk) * t / (m + 1);
                else {
                    double r = (op - ok) / (oj - ok);
                    if (r < 0)
                        nx = op + dk;
                    else if (r > 1)
                        nx = op + dj;
                    else
                        nx = op + dk + (dj - dk) * r;
                }
                shift[p] = nx - op;
                moved[p] = 1;
                again = true;
            }
        }
    }
}

/* the side the inside of a contour is on relative to its directed edges
 * (y-down coordinates): +1 when it is to the right of the direction of
 * travel */
static int contour_side(const fdk_contour *ct)
{
    double a = 0;
    for (int i = 0; i < ct->n; i++) {
        const fdk_gpoint *p = &ct->pts[i], *q = &ct->pts[(i + 1) % ct->n];
        a += p->x * q->y - q->x * p->y;
    }
    return a >= 0 ? 1 : -1;
}

/* winding number bookkeeping of one line segment for the point (x, y) */
static int wind_seg(int wn, double x0, double y0, double x1, double y1,
                    double x, double y)
{
    if (y0 <= y ? y1 <= y : y1 > y)
        return wn; /* does not cross the scanline through y */
    if (x0 + (y - y0) * (x1 - x0) / (y1 - y0) <= x)
        return wn; /* crosses it to the left of the point */
    return y0 <= y ? wn + 1 : wn - 1;
}

static int wind_quad(int wn, double x0, double y0, double x1, double y1,
                     double x2, double y2, double x, double y)
{
    double px = x0, py = y0;
    for (int i = 1; i <= 8; i++) {
        double t = i / 8.0, u = 1.0 - t;
        double qx = u * u * x0 + 2 * u * t * x1 + t * t * x2;
        double qy = u * u * y0 + 2 * u * t * y1 + t * t * y2;
        wn = wind_seg(wn, px, py, qx, qy, x, y);
        px = qx;
        py = qy;
    }
    return wn;
}

static int wind_cubic(int wn, double x0, double y0, double x1, double y1,
                      double x2, double y2, double x3, double y3,
                      double x, double y)
{
    double px = x0, py = y0;
    for (int i = 1; i <= 12; i++) {
        double t = i / 12.0, u = 1.0 - t;
        double qx = u * u * u * x0 + 3 * u * u * t * x1 +
                    3 * u * t * t * x2 + t * t * t * x3;
        double qy = u * u * u * y0 + 3 * u * u * t * y1 +
                    3 * u * t * t * y2 + t * t * t * y3;
        wn = wind_seg(wn, px, py, qx, qy, x, y);
        px = qx;
        py = qy;
    }
    return wn;
}

/*
 * Is (x, y) inside the outline (non-zero winding)? The same contour walk
 * as the rasterizer, with the curves flattened coarsely — enough to tell
 * ink from paper in the middle of a stroke.
 */
static bool outline_inside(const fdk_outline *o, double x, double y)
{
    int wn = 0;
    for (int c = 0; c < o->n; c++) {
        const fdk_contour *ct = &o->c[c];
        int n = ct->n;
        if (n < 3)
            continue;
        const fdk_gpoint *P = ct->pts;
        int first = -1;
        for (int i = 0; i < n; i++) {
            if (P[i].on) {
                first = i;
                break;
            }
        }
        double sx, sy;
        int k;
        if (first >= 0) {
            sx = P[first].x;
            sy = P[first].y;
            k = 1;
        } else {
            first = 0;
            sx = (P[n - 1].x + P[0].x) / 2;
            sy = (P[n - 1].y + P[0].y) / 2;
            k = 0;
        }
        double cx = sx, cy = sy;
        while (k < n) {
            int i = (first + k) % n;
            if (P[i].on) {
                wn = wind_seg(wn, cx, cy, P[i].x, P[i].y, x, y);
                cx = P[i].x;
                cy = P[i].y;
                k++;
                continue;
            }
            int run = k;
            while (k < n && !P[(first + k) % n].on)
                k++;
            int cnt = k - run;
            int endi = k < n ? (first + k) % n : -1;
            int s = 0;
            while (s < cnt) {
                int i1 = (first + run + s) % n;
                double ex = endi >= 0 ? P[endi].x : sx;
                double ey = endi >= 0 ? P[endi].y : sy;
                if (o->cubic && s + 1 < cnt) {
                    int i2 = (first + run + s + 1) % n;
                    if (s + 2 < cnt) { /* implied midpoint between cubics */
                        int i3 = (first + run + s + 2) % n;
                        ex = (P[i2].x + P[i3].x) / 2;
                        ey = (P[i2].y + P[i3].y) / 2;
                    }
                    wn = wind_cubic(wn, cx, cy, P[i1].x, P[i1].y, P[i2].x,
                                    P[i2].y, ex, ey, x, y);
                    s += 2;
                } else {
                    if (s + 1 < cnt) { /* implied on-curve midpoint */
                        int i2 = (first + run + s + 1) % n;
                        ex = (P[i1].x + P[i2].x) / 2;
                        ey = (P[i1].y + P[i2].y) / 2;
                    }
                    wn = wind_quad(wn, cx, cy, P[i1].x, P[i1].y, ex, ey, x, y);
                    s += 1;
                }
                cx = ex;
                cy = ey;
            }
        }
        if (cx != sx || cy != sy)
            wn = wind_seg(wn, cx, cy, sx, sy, x, y);
    }
    return wn != 0;
}

/* A horizontal feature: a flat on-curve segment, a stretch of points at
 * one height, or an on-curve point at a local top or bottom of a curve (a
 * round letter's extremum). */
typedef struct {
    double y;        /* the edge's position (a flat segment's mean) */
    double x0, x1;   /* its x range */
    int side;        /* +1: ink below (a stroke's top edge), -1: above */
    int c;           /* the contour it is on */
    int a, len;      /* its points: `len` from `a` on, wrapping the contour */
    double target;   /* where it goes */
    bool zoned;      /* its target is a zone's */
    int partner;     /* the edge of its stroke it follows, or that follows
                      * it; -1 while the edge is in no stroke */
    double width;    /* a follower's: the stroke's width */
    bool follows;    /* its target is its partner's, minus or plus width */
} hedge;

/* how far apart (px) the points of a plateau may lie in y: designers put
 * them at the same height, this only allows for rounding */
#define PLATEAU 0.04

static bool edge_before(const hedge *a, const hedge *b, int ia, int ib)
{
    if (a->y != b->y)
        return a->y < b->y;
    if (a->side != b->side)
        return a->side < b->side;
    return ia < ib;
}

/* The edge a follower's chain is placed against in the end. Only edges
 * without a stroke ever become followers, so chains cannot close into a
 * ring; the bound is a guard (a loop here would hang a GUI). */
static hedge *anchor_of(hedge *e, hedge *x, int ne)
{
    for (int i = 0; x->follows && i < ne; i++)
        x = &e[x->partner];
    return x;
}

/* Every follower goes a stroke width from the edge it follows; a chain
 * settles in as many passes as it is long */
static void place_all(hedge *e, int ne)
{
    for (int pass = 0; pass < ne; pass++) {
        bool changed = false;
        for (int i = 0; i < ne; i++) {
            hedge *x = &e[i];
            if (!x->follows)
                continue;
            double t = e[x->partner].target +
                       (x->side > 0 ? -x->width : x->width);
            if (t != x->target) {
                x->target = t;
                changed = true;
            }
        }
        if (!changed)
            return;
    }
#ifdef FDK_GLYPH_DEBUG
    fprintf(stderr, "stroke chain did not settle\n");
#endif
}

/*
 * Vertical grid fitting of a scaled outline (y-down, baseline at 0). The
 * horizontal features of a glyph — flat strokes, the extrema of round
 * ones, the flat stretches a curve is drawn with — are its edges: those
 * at a zone (baseline, x-height, ...) go to
 * the zone's row, the others to the nearest pixel row. Two edges with
 * ink between them are a stroke; one is the anchor and keeps its row,
 * the other is placed a stroke width away (the width is kept, but a
 * stroke of 0.75 px or more is at least one pixel wide). Neighbouring
 * edges that end up closer than a pixel are pushed apart again, and
 * every other point is interpolated between the edges around it.
 */
/* ------------------------------------------------- stroke widths on the grid ---
 * stroke_width_px: the width a stroke takes on the pixel grid */

/*
 * The width strokes of the face's standard width `std` (px: the median over
 * reference letters) take on the pixel grid; 0 when they keep their exact
 * widths.
 *
 * A face's strokes are one width by design, but not exactly: a bold face at
 * 16 px has 2.8 px stems and 3.0 px ones in its H, drawn as 2 + 0.8 and as
 * 3 solid — an 80% column at the end of most letters and a full one at the
 * end of some, the uneven look of hinted bold text. So strokes of the
 * standard width (within 0.35 px of it) all take the same width: the
 * nearest whole pixel when that changes the weight by at most a fifth
 * (those stems: three solid pixels); otherwise the standard width itself
 * (the same face at 13 px: bars of 1.5 to 1.85 px are all 1.625 px), so
 * the fringe at the end of a stroke is the same in every letter.
 *
 * Only for strokes of two pixels or more (std >= 1.5). A stroke that rounds
 * to one pixel is the thinnest the face has at this size, and taking weight
 * from it (a fifth of 1.2 px bars) lightens the whole face: the regular
 * face's 1.2 px bars and 1.4 px stems stay as they are.
 */
static double standard_px(double std)
{
    if (std < 1.5)
        return 0.0;
    double r = floor(std + 0.5);
    return fabs(r - std) <= 0.2 * std ? r : std;
}

/*
 * The width a stroke of `w` px takes on the pixel grid. A stroke of 0.75
 * px or more is at least one pixel wide. Otherwise the exact width — the
 * weight — is kept, unless the stroke has the face's standard width (`std`,
 * the median over reference glyphs, 0 when unknown; strokes within 0.35 px
 * of it count) and that width has a common form (`snap`, see standard_px;
 * 0 when it has none).
 */
static double stroke_width_px(double w, double std, double snap)
{
    if (w >= 0.75 && w < 1.0)
        return 1.0;
    if (snap > 0 && fabs(w - std) <= 0.35)
        return snap;
    return w;
}

/*
 * The horizontal edges of a glyph — flat segments, plateaus and extrema —
 * with the side their stroke is on; start[c] is contour c's first point
 * index. Returns the edge count.
 */
static int collect_hedges(fdk_outline *o, hedge *e, int *start)
{
    int ne = 0, base = 0;
    for (int c = 0; c < o->n; c++) {
        fdk_contour *ct = &o->c[c];
        int n = ct->n;
        start[c] = base;
        int ori = n >= 3 ? contour_side(ct) : 0;
        for (int i = 0; i < n; i++, base++) {
            if (n < 3 || !ct->pts[i].on)
                continue;
            const fdk_gpoint *p = &ct->pts[i];
            const fdk_gpoint *q = &ct->pts[(i + 1) % n];
            const fdk_gpoint *r = &ct->pts[(i + n - 1) % n];
            e[ne].partner = -1;
            e[ne].follows = false;
            e[ne].width = 0;
            if (q->on && is_flat(q->y - p->y, q->x - p->x)) {
                e[ne].y = (p->y + q->y) / 2.0;
                e[ne].x0 = p->x < q->x ? p->x : q->x;
                e[ne].x1 = p->x < q->x ? q->x : p->x;
                e[ne].side = q->x > p->x ? ori : -ori;
                e[ne].c = c;
                e[ne].a = base;
                e[ne].len = 2;
                ne++;
                continue;
            }
            /* a plateau: a stretch of points at one height, off-curve ones
             * included — the flat top of a bowl that is drawn as a curve.
             * It is an edge as a whole and moves as one piece to stay flat;
             * its first on-curve point stands for it */
            if (fabs(r->y - p->y) <= PLATEAU && fabs(q->y - p->y) <= PLATEAU) {
                int ia = i, len = 1;
                for (int k = (i + n - 1) % n;
                     len < n && fabs(ct->pts[k].y - p->y) <= PLATEAU;
                     k = (k + n - 1) % n) {
                    ia = k;
                    len++;
                }
                for (int k = (i + 1) % n;
                     len < n && k != ia && fabs(ct->pts[k].y - p->y) <= PLATEAU;
                     k = (k + 1) % n)
                    len++;
                bool first = true;
                for (int k = ia; k != i && first; k = (k + 1) % n)
                    first = !ct->pts[k].on;
                if (!first)
                    continue;
                double x0 = p->x, x1 = p->x;
                for (int k = ia, t = 0; t < len; k = (k + 1) % n, t++) {
                    x0 = fmin(x0, ct->pts[k].x);
                    x1 = fmax(x1, ct->pts[k].x);
                }
                int side = 0;
                if (outline_inside(o, (x0 + x1) / 2.0, p->y + 0.225))
                    side = 1;
                else if (outline_inside(o, (x0 + x1) / 2.0, p->y - 0.225))
                    side = -1;
                if (!side)
                    continue;
                e[ne].y = p->y;
                e[ne].x0 = x0;
                e[ne].x1 = x1;
                e[ne].side = side;
                e[ne].c = c;
                e[ne].a = start[c] + ia;
                e[ne].len = len;
                ne++;
                continue;
            }
            /* an extremum: the neighbours are both below or both above */
            bool ext = (r->y > p->y && q->y > p->y) ||
                       (r->y < p->y && q->y < p->y);
            if (!ext)
                continue;
            int side = 0;
            if (outline_inside(o, p->x, p->y + 0.225))
                side = 1; /* ink below: a stroke's top edge */
            else if (outline_inside(o, p->x, p->y - 0.225))
                side = -1;
            if (!side)
                continue;
            e[ne].y = p->y;
            e[ne].x0 = fmin(r->x, fmin(p->x, q->x));
            e[ne].x1 = fmax(r->x, fmax(p->x, q->x));
            e[ne].side = side;
            e[ne].c = c;
            e[ne].a = base;
            e[ne].len = 1;
            ne++;
        }
    }

    return ne;
}

/* Strokes of a glyph: the pairs (top edge, bottom edge) with only ink
 * between them, thinnest first. pk holds the edge pairs, pw their widths
 * in px; strokes maxw px wide or wider are not strokes. Returns the
 * stroke count. */
static int pair_strokes(const fdk_outline *o, const hedge *e, int ne,
                        double ppem, int *pk, double *pw)
{
    /* strokes: a top edge and the nearest bottom edge below it that
     * shares some x and has only ink in between — looked up from both
     * sides, so an edge split in pieces is found from every piece */
    double maxw = 2.0 + 0.12 * ppem;
    int np = 0;
    for (int i = 0; i < ne; i++) {
        int best = -1;
        double bestd = maxw;
        for (int j = 0; j < ne; j++) {
            if (e[j].side == e[i].side)
                continue;
            double d = e[i].side > 0 ? e[j].y - e[i].y : e[i].y - e[j].y;
            if (d < STEM_MIN || d >= bestd)
                continue;
            double x0 = fmax(e[i].x0, e[j].x0), x1 = fmin(e[i].x1, e[j].x1);
            if (x1 - x0 < 0.4)
                continue;
            if (!outline_inside(o, (x0 + x1) / 2.0, (e[i].y + e[j].y) / 2.0))
                continue;
            /* another horizontal feature inside, over the shared stretch
             * — a dot sitting on a bar — makes two strokes, not one */
            double y0 = fmin(e[i].y, e[j].y), y1 = fmax(e[i].y, e[j].y);
            bool inner = false;
            for (int m = 0; m < ne && !inner; m++) {
                if (e[m].y <= y0 || e[m].y >= y1)
                    continue;
                double mx0 = fmax(e[m].x0, x0), mx1 = fmin(e[m].x1, x1);
                inner = mx1 - mx0 >= 0.4;
            }
            if (inner)
                continue;
            bestd = d;
            best = j;
        }
        if (best < 0)
            continue;
        int t = e[i].side > 0 ? i : best, b = e[i].side > 0 ? best : i;
        bool dup = false;
        for (int k = 0; k < np && !dup; k++)
            dup = pk[2 * k] == t && pk[2 * k + 1] == b;
        if (dup)
            continue;
        pk[2 * np] = t;
        pk[2 * np + 1] = b;
        pw[np] = e[b].y - e[t].y;
        np++;
    }
    /* thinnest first: a crossbar is the stroke that owns its edges, the
     * bowl it sits in is not */
    for (int k = 1; k < np; k++) {
        double w = pw[k];
        int t = pk[2 * k], b = pk[2 * k + 1], j = k;
        while (j > 0 && pw[j - 1] > w) {
            pw[j] = pw[j - 1];
            pk[2 * j] = pk[2 * j - 2];
            pk[2 * j + 1] = pk[2 * j - 1];
            j--;
        }
        pw[j] = w;
        pk[2 * j] = t;
        pk[2 * j + 1] = b;
    }
    return np;
}

static void grid_fit(fdk_outline *o, const fdk_zones *zf)
{
    int npts = 0;
    for (int c = 0; c < o->n; c++)
        npts += o->c[c].n;
    if (npts == 0)
        return;
    hedge *e = malloc((size_t)npts * sizeof(*e));
    double *org = malloc((size_t)npts * sizeof(*org));
    double *cur = malloc((size_t)npts * sizeof(*cur));
    double *shift = calloc((size_t)npts, sizeof(*shift));
    int *moved = calloc((size_t)npts, sizeof(*moved));
    int *start = malloc((size_t)o->n * sizeof(*start));
    int *ord = malloc((size_t)npts * sizeof(*ord));
    int *pk = malloc((size_t)npts * 2 * sizeof(*pk)); /* stroke pairs */
    double *pw = malloc((size_t)npts * sizeof(*pw));
    if (!e || !org || !cur || !shift || !moved || !start || !ord || !pk || !pw)
        goto done;

    /* the edges */
    int ne = collect_hedges(o, e, start);
    int base = 0;
    for (int c = 0; c < o->n; c++)
        for (int p = 0; p < o->c[c].n; p++, base++)
            org[base] = o->c[c].pts[p].y;

    for (int i = 0; i < ne; i++) {
        int t = zone_target(zf, e[i].y);
        e[i].zoned = t != INT_MIN;
        e[i].target = e[i].zoned ? t : iround(e[i].y);
    }

    int np = pair_strokes(o, e, ne, zf->ppem, pk, pw);

    /* One edge of a stroke is the anchor and keeps its row, the other
     * follows it a stroke width away; an edge already in a stroke is
     * placed against, never made to follow, so the chains stay open. A
     * zone is the strongest feature: a zoned bottom edge anchors its
     * stroke (the baseline holds a bowl's bottom, its top goes a stroke
     * above it), and a zoned edge that could only follow stays free. */
    for (int k = 0; k < np; k++) {
        hedge *t = &e[pk[2 * k]], *b = &e[pk[2 * k + 1]];
        bool tfree = t->partner < 0, bfree = b->partner < 0;
        if (!tfree && !bfree)
            continue;
        hedge *f;
        if (tfree && bfree) {
            if (t->zoned && b->zoned)
                continue;
            f = b->zoned ? t : b;
        } else {
            f = tfree ? t : b;
            if (f->zoned)
                continue;
        }
        hedge *a = f == t ? b : t;
        double w = stroke_width_px(pw[k], zf->bar, zf->bar_snap);
        f->width = w;
        f->partner = a - e;
        f->follows = true;
        f->target = a->target + (f->side > 0 ? -w : w);
        if (!a->follows) /* a follower's partner is the edge it follows */
            a->partner = f - e;
    }
    place_all(e, ne);

    /* neighbours keep a pixel between them: an edge that rounds onto the
     * one above is pushed down with the stroke it anchors, unless a zone
     * holds it — then the one above moves up instead */
    for (int i = 0; i < ne; i++)
        ord[i] = i;
    for (int i = 1; i < ne; i++) {
        int v = ord[i], j = i;
        while (j > 0 && edge_before(&e[v], &e[ord[j - 1]], v, ord[j - 1])) {
            ord[j] = ord[j - 1];
            j--;
        }
        ord[j] = v;
    }
    for (int pass = 0; pass < ne; pass++) {
        bool changed = false;
        for (int k = 1; k < ne; k++) {
            hedge *a = &e[ord[k - 1]], *b = &e[ord[k]];
            if (b->y - a->y < STEM_MIN)
                continue;
            hedge *aa = anchor_of(e, a, ne), *ab = anchor_of(e, b, ne);
            if (aa == ab) /* two edges of one stroke */
                continue;
            if (b->target - a->target >= 1.0)
                continue;
            hedge *an;
            if (!ab->zoned) {
                an = ab;
                an->target += a->target + 1.0 - b->target;
            } else if (!aa->zoned) {
                an = aa;
                an->target += b->target - 1.0 - a->target;
            } else {
                continue;
            }
            place_all(e, ne);
            changed = true;
        }
        if (!changed)
            break;
    }
#ifdef FDK_GLYPH_DEBUG
    for (int k = 0; k < ne; k++) {
        const hedge *h = &e[ord[k]];
        fprintf(stderr, "edge %c y %.3f x %.1f..%.1f -> %.3f%s%s%s w %.3f\n",
                h->side > 0 ? 'T' : 'B', h->y, h->x0, h->x1, h->target,
                h->zoned ? " zone" : "", h->partner >= 0 ? " stroke" : "",
                h->follows ? " follows" : "", h->follows ? h->width : 0.0);
    }
#endif

    /* the edges' points move; the rest follows by interpolation */
    for (int p = 0; p < base; p++)
        cur[p] = org[p];
    for (int i = 0; i < ne; i++) {
        int s = start[e[i].c], n = o->c[e[i].c].n;
        for (int p = e[i].a - s, t = 0; t < e[i].len; p = (p + 1) % n, t++) {
            cur[s + p] = e[i].target;
            moved[s + p] = 1;
        }
    }
    for (int c = 0; c < o->n; c++) {
        int s = start[c], n = o->c[c].n;
        iup_contour(n, org + s, cur + s, shift + s, moved + s);
        for (int i = 0; i < n; i++)
            o->c[c].pts[i].y = cur[s + i] + shift[s + i];
    }
done:
    free(e);
    free(org);
    free(cur);
    free(shift);
    free(moved);
    free(start);
    free(ord);
    free(pk);
    free(pw);
}

/* ------------------------------------------------------- vertical stems --- */

/* How far from vertical a straight edge may slant (|dx| / |dy|) and still
 * bound a stroke: the diagonals of V, W, M and y are within this, those of
 * A, N, X and Z are not. */
#define SLANT_MAX 0.5

typedef struct {
    double x, y0, y1; /* mean x and y range of a straight edge */
    double xa, xb;   /* x at y0 and at y1 (the edge's lower and upper end) */
    double slope;    /* dx / dy along the edge, 0 for a vertical one */
    int side;         /* +1: the stroke is at larger x (a stem's left
                       * edge), -1: at smaller x */
    int a, b;         /* the edge's endpoints (global point indices) */
    bool diag;        /* a steep diagonal edge, not a vertical one */
} vedge;

/* the edge's x at height y (within its range) */
static double edge_x_at(const vedge *e, double y)
{
    if (e->y1 <= e->y0)
        return e->x;
    return e->xa + (e->xb - e->xa) * (y - e->y0) / (e->y1 - e->y0);
}

typedef struct {
    double left, right; /* x of the two edges (means over the pieces) */
    double shift, widen;
    bool diag;          /* a diagonal stroke: widened, not aligned */
    double cos;         /* the cosine of a diagonal's angle from vertical:
                        * its width across the stroke is w * cos */
    int n;
} vstem;

/*
 * Vertical stems to pixel columns: the x half of grid fitting, and what
 * makes text sharp at text sizes. A glyph's straight vertical edges are
 * paired across the stroke they bound — a left edge looking right, a
 * right edge looking left, a stem's width apart, sharing a stretch of
 * height with only ink in between — and every pair is moved as a whole
 * so that its left edge lies on a pixel boundary. The width is kept (but
 * a stem of 0.75 px or more is at least one pixel wide); stems under
 * STEM_MIN are hairlines and stay. The points between two stems follow
 * by interpolation, so curves and diagonals bend instead of tearing; a
 * contour without a stem (the dot of an i) keeps its place relative to
 * the stems it sits over.
 *
 * Steep diagonals (within SLANT_MAX of vertical) pair the same way, but
 * are only widened or thinned to the width the face's stems take at this
 * size, each edge giving way by half: a stroke whose width along a row is
 * a whole number of pixels shows the same fringe pattern in every row,
 * where one of, say, 2.45 px alternates between a fringe on the left and
 * one on the right down its length — the "waves" of a bold V. The width
 * across the stroke is what compares to the stems (a slanted stroke is
 * wider along a row), and the stroke's edges must be parallel: a wedge
 * is no stroke of one width. A diagonal is not moved into a column (no
 * row of it is vertical); one that shares a point with a vertical stem
 * keeps its exact width so the stem stays sharp, and so does one meeting
 * a curve (the leg of an R), which would bend between the moved points.
 * Only where the face's stems have a common width (stem_snap): the
 * regular face's thin diagonals keep theirs.
 */
/*
 * The vertical stems of a glyph: every straight vertical edge paired with
 * the nearest opposite edge across its stroke (only ink between them,
 * the two sharing a stretch of height), collinear pairs (a stem's edge
 * split in pieces) joined into one stem with the mean x of each side.
 * pl/pr/ps record the edges and stem of every pair. Returns the stem
 * count; stems maxw px wide or wider are not stems.
 */
static int find_vstems(fdk_outline *o, double ppem, vedge *e, vstem *st,
                       int *start, int *pl, int *pr, int *ps, int *npairs)
{
    int ne = 0, base = 0;
    for (int c = 0; c < o->n; c++) {
        fdk_contour *ct = &o->c[c];
        start[c] = base;
        int ori = ct->n >= 3 ? contour_side(ct) : 0;
        for (int i = 0; i < ct->n; i++, base++) {
            int j = (i + 1) % ct->n;
            const fdk_gpoint *p = &ct->pts[i], *q = &ct->pts[j];
            if (ori == 0 || !p->on || !q->on)
                continue;
            double dx = q->x - p->x, dy = q->y - p->y;
            if (fabs(dy) < 0.6 || fabs(dx) > 0.08 + SLANT_MAX * fabs(dy))
                continue;
            e[ne].x = (p->x + q->x) / 2.0;
            e[ne].y0 = p->y < q->y ? p->y : q->y;
            e[ne].y1 = p->y < q->y ? q->y : p->y;
            e[ne].xa = p->y < q->y ? p->x : q->x;
            e[ne].xb = p->y < q->y ? q->x : p->x;
            e[ne].side = dy > 0 ? -ori : ori;
            e[ne].diag = fabs(dx) > 0.08 + 0.06 * fabs(dy);
            e[ne].slope = e[ne].diag ? dx / dy : 0.0;
            e[ne].a = base;
            e[ne].b = start[c] + j;
            ne++;
        }
    }

    /* every edge with the nearest opposite edge across its stroke, the
     * width measured where the two share height (the middle of that
     * stretch: a diagonal's edges end at different heights) */
    double *pwl = malloc((size_t)(ne ? ne : 1) * sizeof(*pwl));
    double *pwr = malloc((size_t)(ne ? ne : 1) * sizeof(*pwr));
    double *pwc = malloc((size_t)(ne ? ne : 1) * sizeof(*pwc));
    if (!pwl || !pwr || !pwc) {
        free(pwl);
        free(pwr);
        free(pwc);
        *npairs = 0;
        return 0;
    }
    double maxw = 2.0 + 0.12 * ppem;
    int np = 0;
    for (int i = 0; i < ne; i++) {
        int best = -1;
        double bestd = maxw, bestl = 0, bestr = 0, bestcos = 1.0;
        for (int j = 0; j < ne; j++) {
            if (e[j].side == e[i].side || e[j].diag != e[i].diag)
                continue;
            /* the two must share a stretch of height */
            double y0 = e[i].y0 > e[j].y0 ? e[i].y0 : e[j].y0;
            double y1 = e[i].y1 < e[j].y1 ? e[i].y1 : e[j].y1;
            double need = e[i].y1 - e[i].y0;
            if (e[j].y1 - e[j].y0 < need)
                need = e[j].y1 - e[j].y0;
            if (need > 2.5)
                need = 2.5;
            if (y1 - y0 < 1.0 || y1 - y0 < 0.4 * need)
                continue;
            double ym = (y0 + y1) / 2.0;
            double xi = edge_x_at(&e[i], ym), xj = edge_x_at(&e[j], ym);
            double d = e[i].side > 0 ? xj - xi : xi - xj;
            if (d < STEM_MIN || d >= bestd)
                continue;
            /* a diagonal stroke has parallel edges; a wedge (the leg of
             * an A) is not one stroke of one width */
            double slope = (e[i].slope + e[j].slope) / 2.0;
            if (e[i].diag && fabs(e[i].slope - e[j].slope) > 0.1)
                continue;
            /* and only ink between them: the middle of the shared
             * stretch lies inside the glyph. This rejects, say, a bowl's
             * outer wall paired with the far side of its counter. */
            if (!outline_inside(o, (xi + xj) / 2.0, ym))
                continue;
            bestd = d;
            best = j;
            bestl = e[i].side > 0 ? xi : xj;
            bestr = e[i].side > 0 ? xj : xi;
            bestcos = 1.0 / sqrt(1.0 + slope * slope);
        }
        if (best < 0)
            continue;
        /* found from both ends: one pair */
        bool dup = false;
        for (int k = 0; k < np && !dup; k++)
            dup = (pl[k] == i && pr[k] == best) ||
                  (pl[k] == best && pr[k] == i);
        if (dup)
            continue;
        pl[np] = e[i].side > 0 ? i : best;
        pr[np] = e[i].side > 0 ? best : i;
        pwl[np] = bestl;
        pwr[np] = bestr;
        pwc[np] = bestcos;
        np++;
    }

    /* collinear pairs (a stem's edge split in pieces) form one stem */
    int ns = 0;
    for (int k = 0; k < np; k++) {
        int s = -1;
        for (int t = 0; t < ns; t++) {
            if (fabs(st[t].left / st[t].n - pwl[k]) <= 0.25 &&
                fabs(st[t].right / st[t].n - pwr[k]) <= 0.25) {
                s = t;
                break;
            }
        }
        if (s < 0) {
            s = ns++;
            st[s].left = st[s].right = 0;
            st[s].n = 0;
            st[s].diag = e[pl[k]].diag;
            st[s].cos = 0.0;
        }
        st[s].left += pwl[k];
        st[s].right += pwr[k];
        st[s].cos += pwc[k];
        st[s].n++;
        ps[k] = s;
    }
    for (int s = 0; s < ns; s++) {
        st[s].left /= st[s].n;
        st[s].right /= st[s].n;
        st[s].cos /= st[s].n;
    }
    free(pwl);
    free(pwr);
    free(pwc);
    *npairs = np;
    return ns;
}

/* whether straight segments meet at point p (global index): both of its
 * neighbours on the contour are on-curve */
static bool straight_neighbours(const fdk_outline *o, const int *start, int p)
{
    for (int c = 0; c < o->n; c++) {
        int s = start[c], n = o->c[c].n;
        if (p < s || p >= s + n)
            continue;
        const fdk_contour *ct = &o->c[c];
        int i = p - s;
        return ct->pts[(i + n - 1) % n].on && ct->pts[(i + 1) % n].on;
    }
    return false;
}

static void stem_fit(fdk_outline *o, const fdk_zones *zf)
{
    int npts = 0;
    for (int c = 0; c < o->n; c++)
        npts += o->c[c].n;
    if (npts == 0)
        return;
    vedge *e = malloc((size_t)npts * sizeof(*e));
    vstem *st = malloc((size_t)npts * sizeof(*st));
    int *start = malloc((size_t)o->n * sizeof(*start));
    int *pl = malloc((size_t)npts * sizeof(*pl)); /* pair k: left edge */
    int *pr = malloc((size_t)npts * sizeof(*pr)); /* pair k: right edge */
    int *ps = malloc((size_t)npts * sizeof(*ps)); /* pair k: its stem */
    double *orgx = malloc((size_t)npts * sizeof(*orgx));
    double *cur = malloc((size_t)npts * sizeof(*cur));
    double *shift = calloc((size_t)npts, sizeof(*shift));
    int *cnt = calloc((size_t)npts, sizeof(*cnt));
    bool *held = calloc((size_t)npts, sizeof(*held)); /* a vertical stem's
                                                       * endpoints */
    int *dend = calloc((size_t)npts, sizeof(*dend)); /* diagonal edges at
                                                        a point */
    if (!e || !st || !start || !pl || !pr || !ps || !orgx || !cur || !shift ||
        !cnt || !held || !dend)
        goto out;

    int np;
    int ns = find_vstems(o, zf->ppem, e, st, start, pl, pr, ps, &np);
    int base = 0;
    for (int c = 0; c < o->n; c++)
        for (int i = 0; i < o->c[c].n; i++, base++)
            orgx[base] = o->c[c].pts[i].x;
    for (int s = 0; s < ns; s++) {
        double w = st[s].right - st[s].left;
        if (!st[s].diag) {
            st[s].shift = floor(st[s].left + 0.5) - st[s].left;
            st[s].widen = stroke_width_px(w, zf->stem, zf->stem_snap) - w;
            continue;
        }
        /* a diagonal keeps the weight its angle gives it: the width
         * across the stroke (its horizontal width times the cosine) is
         * what compares to the stems, and what takes their common width */
        st[s].shift = 0.0;
        st[s].widen = 0.0;
        if (zf->stem_snap > 0) {
            double target = stroke_width_px(w * st[s].cos, zf->stem,
                                            zf->stem_snap);
            st[s].widen = target / st[s].cos - w;
        }
    }
#ifdef FDK_GLYPH_DEBUG
    for (int s = 0; s < ns; s++)
        fprintf(stderr, "stem %s %g..%g shift %+.3f width %.3f -> %.3f\n",
                st[s].diag ? "diag" : "vert", st[s].left, st[s].right,
                st[s].shift, st[s].right - st[s].left,
                st[s].right - st[s].left + st[s].widen);
#endif

    /* the vertical stems' endpoints; a point shared by stems takes the
     * mean */
    for (int k = 0; k < np; k++) {
        if (st[ps[k]].diag)
            continue;
        int la = e[pl[k]].a, lb = e[pl[k]].b, ra = e[pr[k]].a, rb = e[pr[k]].b;
        double s = st[ps[k]].shift, r = s + st[ps[k]].widen;
        shift[la] += s;
        shift[lb] += s;
        shift[ra] += r;
        shift[rb] += r;
        cnt[la]++;
        cnt[lb]++;
        cnt[ra]++;
        cnt[rb]++;
        held[la] = held[lb] = held[ra] = held[rb] = true;
    }
    /* how many diagonal edges end at each point: two means a vertex
     * where strokes meet (the bottom of a V) */
    for (int k = 0; k < np; k++) {
        if (!st[ps[k]].diag)
            continue;
        dend[e[pl[k]].a]++;
        dend[e[pl[k]].b]++;
        dend[e[pr[k]].a]++;
        dend[e[pr[k]].b]++;
    }
    /* a diagonal stroke takes its width when no vertical stem holds any
     * of its four points and straight segments meet at each (a curve
     * between moved points would bend). An edge that ends at a vertex
     * shared with another stroke stays where it is, or the vertex (which
     * takes the mean of both strokes' shifts) would make the two edges
     * taper; the other edge moves by the whole width, which keeps the
     * stroke one width down its length. A stroke whose two edges both
     * end at shared vertices (the middle of a W) keeps its width, and
     * one with neither moves each edge by half. */
    for (int k = 0; k < np; k++) {
        if (!st[ps[k]].diag || st[ps[k]].widen == 0.0)
            continue;
        int la = e[pl[k]].a, lb = e[pl[k]].b, ra = e[pr[k]].a, rb = e[pr[k]].b;
        if (held[la] || held[lb] || held[ra] || held[rb])
            continue;
        if (!straight_neighbours(o, start, la) ||
            !straight_neighbours(o, start, lb) ||
            !straight_neighbours(o, start, ra) ||
            !straight_neighbours(o, start, rb))
            continue;
        bool lshared = dend[la] > 1 || dend[lb] > 1;
        bool rshared = dend[ra] > 1 || dend[rb] > 1;
        if (lshared && rshared)
            continue;
        double ls = 0.0, rs = 0.0;
        if (lshared)
            rs = st[ps[k]].widen;
        else if (rshared)
            ls = -st[ps[k]].widen;
        else
            ls = -(rs = st[ps[k]].widen / 2.0);
        shift[la] += ls;
        shift[lb] += ls;
        shift[ra] += rs;
        shift[rb] += rs;
        cnt[la]++;
        cnt[lb]++;
        cnt[ra]++;
        cnt[rb]++;
    }
    for (int p = 0; p < npts; p++) {
        if (cnt[p])
            shift[p] /= cnt[p];
        cur[p] = orgx[p] + shift[p];
    }

    /* the points in between follow (IUP) */
    for (int c = 0; c < o->n; c++)
        iup_contour(o->c[c].n, orgx + start[c], cur + start[c],
                    shift + start[c], cnt + start[c]);

    /* a contour without a stem keeps its place relative to the stems it
     * sits over: it takes their mean shift */
    for (int c = 0; c < o->n; c++) {
        int s = start[c], n = o->c[c].n, nmv = 0;
        for (int i = 0; i < n; i++)
            nmv += cnt[s + i] != 0;
        if (nmv || n == 0)
            continue;
        double x0 = o->c[c].pts[0].x, x1 = x0, sum = 0;
        int hits = 0;
        for (int i = 1; i < n; i++) {
            if (o->c[c].pts[i].x < x0)
                x0 = o->c[c].pts[i].x;
            if (o->c[c].pts[i].x > x1)
                x1 = o->c[c].pts[i].x;
        }
        for (int t = 0; t < ns; t++) {
            if (st[t].diag || st[t].right < x0 - 0.75 || st[t].left > x1 + 0.75)
                continue;
            sum += st[t].shift;
            hits++;
        }
        if (hits)
            for (int i = 0; i < n; i++)
                shift[s + i] = sum / hits;
    }

    for (int c = 0; c < o->n; c++)
        for (int i = 0; i < o->c[c].n; i++)
            o->c[c].pts[i].x = orgx[start[c] + i] + shift[start[c] + i];
out:
    free(e);
    free(st);
    free(start);
    free(pl);
    free(pr);
    free(ps);
    free(orgx);
    free(cur);
    free(shift);
    free(cnt);
    free(held);
    free(dend);
}

/*
 * The face's stem width (vertical) or stroke width in px at this size:
 * the median over reference letters with straight stems (H l n u m) or
 * with bars (H E e f). A face's stems are one width by design — heavier
 * faces have wider ones — and the median passes over the odd one (H's
 * stems are a little heavier than the lowercase stems). 0 when the font
 * has no such letters: italic and symbol fonts keep exact widths.
 */
static double face_width(const fdk_sfnt *sf, double scale,
                         const uint32_t *cps, int n, bool vertical)
{
    double v[64];
    int m = 0;
    double ppem = scale * sf->units_per_em;
    for (int i = 0; i < n && m < 64; i++) {
        uint32_t gid = fdk__cmap_lookup(sf, cps[i]);
        if (gid == 0 || gid >= sf->num_glyphs)
            continue;
        fdk_outline o;
        memset(&o, 0, sizeof(o));
        if (!fdk__outline_load(sf, (uint16_t)gid, &o) || o.n == 0) {
            fdk__outline_free(&o);
            continue;
        }
        /* font units to px, y-down: the scale the renderer fits at */
        int npts = 0;
        for (int c = 0; c < o.n; c++) {
            for (int k = 0; k < o.c[c].n; k++) {
                o.c[c].pts[k].x *= scale;
                o.c[c].pts[k].y *= -scale;
            }
            npts += o.c[c].n;
        }
        int *start = malloc((size_t)(o.n + 1) * sizeof(*start));
        int *pl = malloc((size_t)npts * sizeof(*pl));
        int *pr = malloc((size_t)npts * sizeof(*pr));
        int *ps = malloc((size_t)npts * sizeof(*ps));
        if (!start || !pl || !pr || !ps || npts == 0)
            goto next;
        if (vertical) {
            vedge *e = fdk__mem_alloc((size_t)npts, sizeof(*e));
            vstem *st = fdk__mem_alloc((size_t)npts, sizeof(*st));
            if (e && st) {
                int pairs;
                int ns = find_vstems(&o, ppem, e, st, start, pl, pr, ps,
                                    &pairs);
                for (int k = 0; k < ns && m < 64; k++)
                    if (!st[k].diag)
                        v[m++] = st[k].right - st[k].left;
            }
            free(e);
            free(st);
        } else {
            hedge *e = fdk__mem_alloc((size_t)npts, sizeof(*e));
            int *pk = fdk__mem_alloc((size_t)npts * 2, sizeof(*pk));
            double *pw = fdk__mem_alloc((size_t)npts, sizeof(*pw));
            if (e && pk && pw) {
                int ne = collect_hedges(&o, e, start);
                int np = pair_strokes(&o, e, ne, ppem, pk, pw);
                for (int k = 0; k < np && m < 64; k++)
                    v[m++] = pw[k];
            }
            free(e);
            free(pk);
            free(pw);
        }
next:
        free(start);
        free(pl);
        free(pr);
        free(ps);
        fdk__outline_free(&o);
    }
#ifdef FDK_GLYPH_DEBUG
    fprintf(stderr, "face widths (%s):", vertical ? "stems" : "bars");
    for (int k = 0; k < m; k++)
        fprintf(stderr, " %.3f", v[k]);
    fprintf(stderr, "\n");
#endif
    return median(v, m);
}

/* ------------------------------------------------------------- rendering --- */

/* FreeType's default LCD filter (FT_LCD_FILTER_DEFAULT), in 256ths: a
 * 5-tap FIR over a sub-sample of the 3x render and its neighbours that
 * turns the coverage of the three sub-pixels into the coverage of the
 * three colour channels. It spreads a stem's edge over about a third
 * of a pixel, which keeps the colour fringes fine enough to fuse. */
static const int lcd_fir[5] = {8, 77, 86, 77, 8};

/* Scale, fit and rasterize an outline into a new bitmap: 8-bit coverage
 * per pixel, or with lcd = 1 (rgb panel) or 2 (bgr) three coverages per
 * pixel (r, g, b): the outline is sampled three times per pixel in x,
 * the rows pass through the LCD filter, and the box carries one pixel
 * of margin on each side for the filter's taps. The box is returned in
 * *w, *h and its top-left corner (*x0, *y0). NULL when there is nothing
 * to draw (or far too much). */
static uint8_t *render_bitmap(const fdk_outline *o, const fdk_zones *zf,
                              double scale, double dx, int lcd, int *w,
                              int *h, int *x0, int *y0)
{
    uint8_t *bitmap = NULL;
    int npts = 0;
    for (int c = 0; c < o->n; c++)
        npts += o->c[c].n;
    if (npts == 0)
        return NULL;

    /* scaled copies of the points, y-down, shifted by the subpixel phase */
    double *px = fdk__mem_alloc((size_t)npts, sizeof(double));
    double *py = fdk__mem_alloc((size_t)npts, sizeof(double));
    bool *on = malloc((size_t)npts);
    int *cstart = fdk__mem_alloc((size_t)o->n, sizeof(int));
    int *ccount = fdk__mem_alloc((size_t)o->n, sizeof(int));
    int *X = fdk__mem_alloc((size_t)npts, sizeof(int));
    int *Y = fdk__mem_alloc((size_t)npts, sizeof(int));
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
        tmp.cubic = o->cubic;
        tmp.c = fdk__mem_alloc((size_t)ncont, sizeof(fdk_contour));
        if (!tmp.c)
            goto out;
        tmp.n = ncont;
        for (int c = 0; c < ncont; c++) {
            tmp.c[c].n = ccount[c];
            tmp.c[c].cap = ccount[c];
            tmp.c[c].pts = fdk__mem_alloc((size_t)ccount[c],
                                         sizeof(fdk_gpoint));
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
        stem_fit(&tmp, zf);
        grid_fit(&tmp, zf);
        for (int c = 0; c < ncont; c++)
            for (int i = 0; i < ccount[c]; i++) {
                int k = cstart[c] + i;
                px[k] = tmp.c[c].pts[i].x;
                py[k] = tmp.c[c].pts[i].y;
            }
        fdk__outline_free(&tmp);
        minx = maxx = px[0];
        miny = maxy = py[0];
        for (int k = 0; k < base; k++) {
            if (px[k] < minx) minx = px[k];
            if (px[k] > maxx) maxx = px[k];
            if (py[k] < miny) miny = py[k];
            if (py[k] > maxy) maxy = py[k];
        }
    }
#ifdef FDK_GLYPH_DEBUG
    for (int k = 0; k < base; k++)
        fprintf(stderr, "pt %d: %.3f %.3f %s\n", k, px[k], py[k],
                on[k] ? "on" : "off");
#endif

    {
        int xa = ifloor(minx), xb = ifloor(maxx) + 1;
        int ya = ifloor(miny), yb = ifloor(maxy) + 1;
        if (lcd) {
            xa--;
            xb++;
        }
        int bw = xb - xa, bh = yb - ya;
        if (bw < 1 || bh < 1 || bw > 4096 || bh > 4096 ||
            (int64_t)bw * bh > 4 * 1024 * 1024)
            goto out;
        int xs = lcd ? 3 : 1; /* samples per pixel in x */
        int rw = bw * xs;
        for (int k = 0; k < base; k++) {
            X[k] = iround((px[k] - xa) * xs * PONE);
            Y[k] = iround((py[k] - ya) * PONE);
        }
        uint8_t *cov = calloc((size_t)rw * (size_t)bh, 1);
        if (!cov)
            goto out;
        rasterize(X, Y, on, cstart, ccount, ncont, o->cubic, rw, bh, cov);
        if (!lcd) {
            bitmap = cov;
        } else {
            bitmap = fdk__mem_alloc((size_t)bw * (size_t)bh, 3);
            if (bitmap) {
                for (int y = 0; y < bh; y++) {
                    const uint8_t *srow = cov + (size_t)y * (size_t)rw;
                    uint8_t *drow = bitmap + (size_t)y * (size_t)bw * 3;
                    for (int x = 0; x < bw; x++) {
                        for (int c = 0; c < 3; c++) {
                            /* the taps centred on the pixel's sub-sample
                             * of this channel: red is the leftmost of a
                             * pixel's three on an rgb panel and the
                             * rightmost on a bgr one; a tap over the
                             * margin reads empty */
                            int cs = lcd == 2 ? 2 - c : c;
                            int sum = 0;
                            for (int k = 0; k < 5; k++) {
                                int i = 3 * x + cs + k - 2;
                                if (i >= 0 && i < rw)
                                    sum += lcd_fir[k] * srow[i];
                            }
                            drow[x * 3 + c] = (uint8_t)((sum + 128) >> 8);
                        }
                    }
                }
            }
            free(cov);
        }
        *w = bw;
        *h = bh;
        *x0 = xa;
        *y0 = ya;
    }
out:
    free(px);
    free(py);
    free(on);
    free(cstart);
    free(ccount);
    free(X);
    free(Y);
    return bitmap;
}

void fdk__glyph_render(const fdk_outline *o, const fdk_zones *zf,
                       double scale, double dx, fdk_glyph_bit *out)
{
    int x0 = 0, y0 = 0;
    memset(out, 0, sizeof(*out));
    out->bitmap = render_bitmap(o, zf, scale, dx, 0, &out->w, &out->h, &x0,
                                &y0);
    out->xoff = x0;
    out->yoff = -y0;
}

void fdk__glyph_render_lcd(const fdk_outline *o, const fdk_zones *zf,
                           double scale, double dx, int mode,
                           fdk_glyph_bit *out)
{
    int x0 = 0, y0 = 0;
    memset(out, 0, sizeof(*out));
    if (mode != FDK_SUBPIXEL_RGB && mode != FDK_SUBPIXEL_BGR)
        return;
    out->bitmap = render_bitmap(o, zf, scale, dx, mode, &out->w, &out->h,
                                &x0, &y0);
    out->xoff = x0;
    out->yoff = -y0;
}
