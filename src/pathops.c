/*
 * FDK — path operations and patterns: regions (unions of rectangles),
 * path measurement, intersections and hit tests on the flattened
 * geometry, cosmetic strokes, raster operations, fill patterns, glyph
 * and text outlines and projective (3x3) mappings.
 *
 * Everything here works on the path's flattened geometry (path.c's
 * flattener: the same step bound as the fill), so the answers agree
 * with what the canvas draws. Curves are never solved analytically.
 */
#include "fdk_internal.h"
#include "fdk_font.h"
#include "fdk/fdk_unicode.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- regions ---
 * A region is a list of horizontal bands (y ranges) that do not overlap,
 * each holding sorted, disjoint x spans. Every operation sweeps the y
 * breakpoints of both operands and combines the two span lists of each
 * y stretch with a boolean function of "inside A" and "inside B". */

typedef struct { int x0, x1; } span;
typedef struct { int y0, y1; span *s; int n; } band;

struct fdk_region {
    band *b;
    int n, cap;
};

static bool span_list_push(span **s, int *n, int *cap, int x0, int x1)
{
    if (*n > 0 && (*s)[*n - 1].x1 == x0) { /* adjacent: one span */
        (*s)[*n - 1].x1 = x1;
        return true;
    }
    if (*n == *cap) {
        int ncap = *cap ? *cap * 2 : 8;
        span *grown = fdk__mem_grow(*s, (size_t)ncap, sizeof **s);
        if (!grown)
            return false;
        *s = grown;
        *cap = ncap;
    }
    (*s)[*n].x0 = x0;
    (*s)[*n].x1 = x1;
    (*n)++;
    return true;
}

static bool region_push(fdk_region *r, int y0, int y1, span *s, int n)
{
    if (n == 0) {
        free(s);
        return true;
    }
    if (r->n > 0 && r->b[r->n - 1].y1 == y0 && r->b[r->n - 1].n == n &&
        memcmp(r->b[r->n - 1].s, s, (size_t)n * sizeof *s) == 0) {
        /* the band above is the same: extend it */
        r->b[r->n - 1].y1 = y1;
        free(s);
        return true;
    }
    if (r->n == r->cap) {
        int cap = r->cap ? r->cap * 2 : 8;
        band *grown = fdk__mem_grow(r->b, (size_t)cap, sizeof *grown);
        if (!grown)
            return false;
        r->b = grown;
        r->cap = cap;
    }
    r->b[r->n].y0 = y0;
    r->b[r->n].y1 = y1;
    r->b[r->n].s = s;
    r->b[r->n].n = n;
    r->n++;
    return true;
}

static void region_clear(fdk_region *r)
{
    for (int i = 0; i < r->n; i++)
        free(r->b[i].s);
    free(r->b);
    r->b = NULL;
    r->n = r->cap = 0;
}

/* the spans of the band containing y, or NULL */
static const span *region_spans(const fdk_region *r, int y, int *n)
{
    for (int i = 0; i < r->n; i++)
        if (y >= r->b[i].y0 && y < r->b[i].y1) {
            *n = r->b[i].n;
            return r->b[i].s;
        }
    *n = 0;
    return NULL;
}

/* combine two sorted disjoint span lists with f(in_a, in_b): the spans
 * are half open [x0, x1), so at one x the ends go before the starts */
typedef struct { int x, which; bool start; } sev;

static int sev_cmp(const void *a, const void *b)
{
    const sev *p = a, *q = b;
    if (p->x != q->x)
        return p->x < q->x ? -1 : 1;
    /* ends first, then starts; a before b */
    if (p->start != q->start)
        return p->start ? 1 : -1;
    return p->which - q->which;
}

static bool spans_combine(const span *a, int na, const span *b, int nb,
                          int (*f)(bool in_a, bool in_b), span **out, int *nout)
{
    int ne = 2 * (na + nb);
    sev *ev = fdk__mem_alloc((size_t)(ne ? ne : 1), sizeof *ev);
    if (!ev)
        return false;
    int n = 0;
    for (int i = 0; i < na; i++) {
        ev[n++] = (sev){ a[i].x0, 0, true };
        ev[n++] = (sev){ a[i].x1, 0, false };
    }
    for (int i = 0; i < nb; i++) {
        ev[n++] = (sev){ b[i].x0, 1, true };
        ev[n++] = (sev){ b[i].x1, 1, false };
    }
    qsort(ev, (size_t)n, sizeof *ev, sev_cmp);
    span *res = NULL;
    int rn = 0, cap = 0;
    bool in_a = false, in_b = false, ok = true;
    bool open = false;
    int cur = 0;
    for (int i = 0; i < n && ok; i++) {
        int x = ev[i].x;
        bool was = f(in_a, in_b);
        while (i < n && ev[i].x == x) {
            if (ev[i].which == 0)
                in_a = ev[i].start;
            else
                in_b = ev[i].start;
            i++;
        }
        i--;
        bool now = f(in_a, in_b);
        if (was && !now) {
            ok = span_list_push(&res, &rn, &cap, cur, x);
            open = false;
        } else if (!was && now) {
            cur = x;
            open = true;
        }
    }
    free(ev);
    if (!ok) {
        free(res);
        return false;
    }
    (void)open;
    *out = res;
    *nout = rn;
    return true;
}

static int f_or(bool a, bool b) { return a || b; }
static int f_and(bool a, bool b) { return a && b; }
static int f_not_b(bool a, bool b) { return a && !b; }
static int f_xor(bool a, bool b) { return a != b; }

static bool region_combine(const fdk_region *a, const fdk_region *b,
                           int (*f)(bool, bool), fdk_region *out)
{
    fdk_region r = { NULL, 0, 0 };
    /* every y breakpoint of either operand */
    int total = 2 * (a->n + b->n);
    int *ys = fdk__mem_alloc((size_t)(total ? total : 1), sizeof *ys);
    if (!ys) {
        fdk__set_error("region: out of memory");
        return false;
    }
    int ny = 0;
    for (int i = 0; i < a->n; i++) {
        ys[ny++] = a->b[i].y0;
        ys[ny++] = a->b[i].y1;
    }
    for (int i = 0; i < b->n; i++) {
        ys[ny++] = b->b[i].y0;
        ys[ny++] = b->b[i].y1;
    }
    /* sort (small lists) */
    for (int i = 1; i < ny; i++) {
        int v = ys[i], j = i;
        while (j > 0 && ys[j - 1] > v) {
            ys[j] = ys[j - 1];
            j--;
        }
        ys[j] = v;
    }
    bool ok = true;
    for (int i = 0; i < ny && ok; i++) {
        int y0 = ys[i];
        if (i > 0 && y0 == ys[i - 1])
            continue;
        int na = 0, nb = 0;
        const span *sa = region_spans(a, y0, &na);
        const span *sb = region_spans(b, y0, &nb);
        if (!sa && !sb)
            continue; /* past the last band */
        /* how far this stretch of spans holds */
        int y1 = INT_MAX;
        for (int k = 0; k < a->n; k++)
            if (a->b[k].y0 > y0 && a->b[k].y0 < y1)
                y1 = a->b[k].y0;
        for (int k = 0; k < b->n; k++)
            if (b->b[k].y0 > y0 && b->b[k].y0 < y1)
                y1 = b->b[k].y0;
        int ai = -1, bi = -1;
        for (int k = 0; k < a->n; k++)
            if (a->b[k].y0 <= y0 && a->b[k].y1 > y0)
                ai = k;
        for (int k = 0; k < b->n; k++)
            if (b->b[k].y0 <= y0 && b->b[k].y1 > y0)
                bi = k;
        if (ai >= 0 && a->b[ai].y1 < y1)
            y1 = a->b[ai].y1;
        if (bi >= 0 && b->b[bi].y1 < y1)
            y1 = b->b[bi].y1;
        if (y1 == INT_MAX)
            y1 = y0 + 1; /* a stretch that ends nowhere: one row */
        span *s = NULL;
        int n = 0;
        if (!spans_combine(sa, na, sb, nb, f, &s, &n)) {
            ok = false;
            break;
        }
        if (!region_push(&r, y0, y1, s, n)) {
            free(s);
            ok = false;
            break;
        }
    }
    free(ys);
    if (!ok) {
        region_clear(&r);
        fdk__set_error("region: out of memory");
        return false;
    }
    region_clear(out);
    *out = r;
    return true;
}

static fdk_region *region_rect(int x, int y, int w, int h)
{
    fdk_region *r = calloc(1, sizeof *r);
    if (!r) {
        fdk__set_error("region: out of memory");
        return NULL;
    }
    if (w <= 0 || h <= 0)
        return r;
    span *s = malloc(sizeof *s);
    if (!s || !region_push(r, y, y + h, s, 1)) {
        free(s);
        region_clear(r);
        free(r);
        fdk__set_error("region: out of memory");
        return NULL;
    }
    s[0].x0 = x;
    s[0].x1 = x + w;
    return r;
}

fdk_region *fdk_region_create(int x, int y, int w, int h)
{
    return region_rect(x, y, w, h);
}

fdk_region *fdk_region_create_empty(void)
{
    return region_rect(0, 0, 0, 0);
}

void fdk_region_destroy(fdk_region *r)
{
    if (!r)
        return;
    region_clear(r);
    free(r);
}

static bool region_rect_op(fdk_region *dst, int x, int y, int w, int h,
                           int (*f)(bool, bool))
{
    if (!dst) {
        fdk__set_error("region: bad argument");
        return false;
    }
    fdk_region *tmp = region_rect(x, y, w, h);
    if (!tmp)
        return false;
    bool ok = region_combine(dst, tmp, f, dst);
    fdk_region_destroy(tmp);
    return ok;
}

bool fdk_region_union_rect(fdk_region *r, int x, int y, int w, int h)
{
    return region_rect_op(r, x, y, w, h, f_or);
}

bool fdk_region_intersect_rect(fdk_region *r, int x, int y, int w, int h)
{
    return region_rect_op(r, x, y, w, h, f_and);
}

bool fdk_region_subtract_rect(fdk_region *r, int x, int y, int w, int h)
{
    return region_rect_op(r, x, y, w, h, f_not_b);
}

bool fdk_region_union(fdk_region *dst, const fdk_region *src)
{
    if (!dst || !src) {
        fdk__set_error("region: bad argument");
        return false;
    }
    return region_combine(dst, src, f_or, dst);
}

bool fdk_region_intersect(fdk_region *dst, const fdk_region *src)
{
    if (!dst || !src) {
        fdk__set_error("region: bad argument");
        return false;
    }
    return region_combine(dst, src, f_and, dst);
}

bool fdk_region_subtract(fdk_region *dst, const fdk_region *src)
{
    if (!dst || !src) {
        fdk__set_error("region: bad argument");
        return false;
    }
    return region_combine(dst, src, f_not_b, dst);
}

bool fdk_region_xor(fdk_region *dst, const fdk_region *src)
{
    if (!dst || !src) {
        fdk__set_error("region: bad argument");
        return false;
    }
    return region_combine(dst, src, f_xor, dst);
}

void fdk_region_translate(fdk_region *r, int dx, int dy)
{
    if (!r)
        return;
    for (int i = 0; i < r->n; i++) {
        r->b[i].y0 += dy;
        r->b[i].y1 += dy;
        for (int k = 0; k < r->b[i].n; k++) {
            r->b[i].s[k].x0 += dx;
            r->b[i].s[k].x1 += dx;
        }
    }
    /* the bands may be out of order now: sort them back */
    for (int i = 1; i < r->n; i++) {
        band b = r->b[i];
        int j = i;
        while (j > 0 && r->b[j - 1].y0 > b.y0) {
            r->b[j] = r->b[j - 1];
            j--;
        }
        r->b[j] = b;
    }
}

bool fdk_region_contains_point(const fdk_region *r, int x, int y)
{
    int n = 0;
    const span *s = r ? region_spans(r, y, &n) : NULL;
    for (int i = 0; i < n; i++)
        if (x >= s[i].x0 && x < s[i].x1)
            return true;
    return false;
}

bool fdk_region_is_empty(const fdk_region *r)
{
    return !r || r->n == 0;
}

int fdk_region_rect_count(const fdk_region *r)
{
    if (!r)
        return 0;
    int n = 0;
    for (int i = 0; i < r->n; i++)
        n += r->b[i].n;
    return n;
}

int fdk_region_rect(const fdk_region *r, int index, int *x, int *y, int *w, int *h)
{
    if (!r || index < 0)
        return -1;
    for (int i = 0; i < r->n; i++)
        for (int k = 0; k < r->b[i].n; k++)
            if (index-- == 0) {
                if (x) *x = r->b[i].s[k].x0;
                if (y) *y = r->b[i].y0;
                if (w) *w = r->b[i].s[k].x1 - r->b[i].s[k].x0;
                if (h) *h = r->b[i].y1 - r->b[i].y0;
                return 0;
            }
    return -1;
}

void fdk_region_bounds(const fdk_region *r, int *x, int *y, int *w, int *h)
{
    int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
    if (r)
        for (int i = 0; i < r->n; i++) {
            if (r->b[i].y0 < y0) y0 = r->b[i].y0;
            if (r->b[i].y1 > y1) y1 = r->b[i].y1;
            for (int k = 0; k < r->b[i].n; k++) {
                if (r->b[i].s[k].x0 < x0) x0 = r->b[i].s[k].x0;
                if (r->b[i].s[k].x1 > x1) x1 = r->b[i].s[k].x1;
            }
        }
    if (x0 > x1) {
        x0 = y0 = x1 = y1 = 0;
    }
    if (x) *x = x0;
    if (y) *y = y0;
    if (w) *w = x1 - x0;
    if (h) *h = y1 - y0;
}

bool fdk_region_equal(const fdk_region *a, const fdk_region *b)
{
    if (!a || !b)
        return a == b;
    if (a->n != b->n)
        return false;
    for (int i = 0; i < a->n; i++) {
        if (a->b[i].y0 != b->b[i].y0 || a->b[i].y1 != b->b[i].y1 ||
            a->b[i].n != b->b[i].n)
            return false;
        if (memcmp(a->b[i].s, b->b[i].s, (size_t)a->b[i].n * sizeof(span)) != 0)
            return false;
    }
    return true;
}

/* ------------------------------------------------- flattened geometry --- */

typedef struct { double x, y; } pt2;

typedef struct {
    pt2 *v;
    int n, cap;
    bool closed;
} poly;

typedef struct {
    poly *p;
    int n, cap;
} polys;

static void polys_free(polys *ps)
{
    for (int i = 0; i < ps->n; i++)
        free(ps->p[i].v);
    free(ps->p);
}

static bool poly_push_new(polys *ps)
{
    if (ps->n == ps->cap) {
        int cap = ps->cap ? ps->cap * 2 : 8;
        poly *grown = fdk__mem_grow(ps->p, (size_t)cap, sizeof *grown);
        if (!grown)
            return false;
        ps->p = grown;
        ps->cap = cap;
    }
    poly *p = &ps->p[ps->n++];
    p->v = NULL;
    p->n = p->cap = 0;
    p->closed = false;
    return true;
}

static bool poly_add(poly *p, double x, double y)
{
    if (p->n == p->cap) {
        int cap = p->cap ? p->cap * 2 : 16;
        pt2 *grown = fdk__mem_grow(p->v, (size_t)cap, sizeof *grown);
        if (!grown)
            return false;
        p->v = grown;
        p->cap = cap;
    }
    p->v[p->n].x = x;
    p->v[p->n].y = y;
    p->n++;
    return true;
}

static bool collect_poly(void *user, int n, const double *xy, bool closed)
{
    polys *ps = user;
    if (!poly_push_new(ps))
        return false;
    poly *p = &ps->p[ps->n - 1];
    p->closed = closed;
    for (int i = 0; i < n; i++)
        if (!poly_add(p, xy[2 * i], xy[2 * i + 1]))
            return false;
    return true;
}

/* false on allocation failure (ps freed) */
static bool flatten(const fdk_path *path, polys *ps)
{
    memset(ps, 0, sizeof *ps);
    if (!fdk__path_flatten(path, collect_poly, ps)) {
        polys_free(ps);
        return false;
    }
    return true;
}

/* the length of the closed polyline (the closing edge counts) */
static double poly_length(const poly *p)
{
    double len = 0;
    for (int i = 1; i < p->n; i++)
        len += hypot(p->v[i].x - p->v[i - 1].x, p->v[i].y - p->v[i - 1].y);
    return len;
}

double fdk_path_length(const fdk_path *path)
{
    if (!path)
        return 0;
    polys ps;
    if (!flatten(path, &ps)) {
        fdk__set_error("path: out of memory");
        return 0;
    }
    double len = 0;
    for (int i = 0; i < ps.n; i++)
        len += poly_length(&ps.p[i]);
    polys_free(&ps);
    return len;
}

bool fdk_path_point_at(const fdk_path *path, double distance, double *x,
                       double *y, double *angle)
{
    if (!path || !isfinite(distance) || distance < 0) {
        fdk__set_error("fdk_path_point_at: bad argument");
        return false;
    }
    polys ps;
    if (!flatten(path, &ps)) {
        fdk__set_error("path: out of memory");
        return false;
    }
    double left = distance;
    bool found = false;
    double px = 0, py = 0, ang = 0;
    for (int i = 0; i < ps.n && !found; i++) {
        const poly *p = &ps.p[i];
        for (int k = 1; k < p->n; k++) {
            double dx = p->v[k].x - p->v[k - 1].x, dy = p->v[k].y - p->v[k - 1].y;
            double len = hypot(dx, dy);
            if (len <= 0)
                continue;
            if (left > len) {
                left -= len;
                continue;
            }
            double t = left / len;
            px = p->v[k - 1].x + dx * t;
            py = p->v[k - 1].y + dy * t;
            ang = atan2(dy, dx);
            found = true;
            break;
        }
    }
    if (!found && ps.n > 0) { /* past the end: the last point */
        const poly *p = &ps.p[ps.n - 1];
        px = p->v[p->n - 1].x;
        py = p->v[p->n - 1].y;
        ang = 0;
    }
    polys_free(&ps);
    if (!found && ps.n == 0) {
        fdk__set_error("fdk_path_point_at: an empty path");
        return false;
    }
    if (x) *x = px;
    if (y) *y = py;
    if (angle) *angle = ang;
    return true;
}

bool fdk_path_bounds_exact(const fdk_path *path, double *x, double *y,
                           double *w, double *h)
{
    if (!path) {
        fdk__set_error("fdk_path_bounds_exact: bad argument");
        return false;
    }
    polys ps;
    if (!flatten(path, &ps)) {
        fdk__set_error("path: out of memory");
        return false;
    }
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool any = false;
    for (int i = 0; i < ps.n; i++)
        for (int k = 0; k < ps.p[i].n; k++) {
            pt2 v = ps.p[i].v[k];
            if (!any) {
                x0 = x1 = v.x;
                y0 = y1 = v.y;
                any = true;
                continue;
            }
            if (v.x < x0) x0 = v.x;
            if (v.x > x1) x1 = v.x;
            if (v.y < y0) y0 = v.y;
            if (v.y > y1) y1 = v.y;
        }
    polys_free(&ps);
    if (x) *x = x0;
    if (y) *y = y0;
    if (w) *w = any ? x1 - x0 : 0;
    if (h) *h = any ? y1 - y0 : 0;
    return true;
}

/* the winding number of a point in the flattened path (the ray to the
 * right crosses the edges; an edge passing exactly through the point
 * counts as a hit on the outline) */
static int winding_at(const polys *ps, double x, double y, bool *on_edge)
{
    int winding = 0;
    *on_edge = false;
    for (int i = 0; i < ps->n; i++) {
        const poly *p = &ps->p[i];
        for (int k = 1; k < p->n; k++) {
            double ax = p->v[k - 1].x, ay = p->v[k - 1].y;
            double bx = p->v[k].x, by = p->v[k].y;
            if ((ay > y) != (by > y)) {
                double cx = ax + (y - ay) * (bx - ax) / (by - ay);
                if (cx > x)
                    winding += by > ay ? 1 : -1;
                else if (cx == x)
                    *on_edge = true;
            }
            /* on the segment itself */
            double cross = (bx - ax) * (y - ay) - (by - ay) * (x - ax);
            if (cross == 0 && x >= fmin(ax, bx) && x <= fmax(ax, bx) &&
                y >= fmin(ay, by) && y <= fmax(ay, by))
                *on_edge = true;
        }
    }
    return winding;
}

bool fdk_path_hit_test(const fdk_path *path, fdk_fill_rule rule, double x, double y)
{
    if (!path || !isfinite(x) || !isfinite(y)) {
        fdk__set_error("fdk_path_hit_test: bad argument");
        return false;
    }
    polys ps;
    if (!flatten(path, &ps)) {
        fdk__set_error("path: out of memory");
        return false;
    }
    bool on_edge;
    int w = winding_at(&ps, x, y, &on_edge);
    polys_free(&ps);
    if (on_edge)
        return true;
    return rule == FDK_FILL_NONZERO ? w != 0 : (w & 1) != 0;
}

bool fdk_path_stroke_hit_test(const fdk_path *path, const fdk_stroke_style *style,
                              double x, double y)
{
    if (!path || !style || !isfinite(x) || !isfinite(y)) {
        fdk__set_error("fdk_path_stroke_hit_test: bad argument");
        return false;
    }
    fdk_path *stroke = fdk_path_create();
    if (!stroke)
        return false;
    bool ok = fdk_path_stroke(path, style, stroke);
    if (ok)
        ok = fdk_path_hit_test(stroke, FDK_FILL_NONZERO, x, y);
    fdk_path_destroy(stroke);
    return ok;
}

/* ------------------------------------------------------- intersections --- */

typedef struct {
    fdk_point *out; /* NULL: count only */
    int n, cap;
} hits;

static void hits_add(hits *h, double x, double y)
{
    if (!h->out || h->n >= h->cap) {
        h->n++;
        return;
    }
    h->out[h->n].x = x;
    h->out[h->n].y = y;
    h->n++;
}

/* the crossings of two polylines */
static void poly_cross(const poly *a, const poly *b, hits *h)
{
    for (int i = 1; i < a->n; i++) {
        double ax = a->v[i - 1].x, ay = a->v[i - 1].y;
        double bx = a->v[i].x, by = a->v[i].y;
        double aminx = fmin(ax, bx), amaxx = fmax(ax, bx);
        double aminy = fmin(ay, by), amaxy = fmax(ay, by);
        for (int j = 1; j < b->n; j++) {
            double cx = b->v[j - 1].x, cy = b->v[j - 1].y;
            double dx = b->v[j].x, dy = b->v[j].y;
            if (fmax(cx, dx) < aminx || fmin(cx, dx) > amaxx ||
                fmax(cy, dy) < aminy || fmin(cy, dy) > amaxy)
                continue;
            double rx = bx - ax, ry = by - ay, sx = dx - cx, sy = dy - cy;
            double den = rx * sy - ry * sx;
            double qpx = cx - ax, qpy = cy - ay;
            if (den == 0) {
                /* parallel: only a collinear piece can touch, and then
                 * the ends of the overlap are the crossings */
                if (qpx * ry - qpy * rx != 0)
                    continue;
                double rr = rx * rx + ry * ry;
                if (rr <= 0)
                    continue;
                double t0 = (qpx * rx + qpy * ry) / rr;
                double t1 = t0 + (sx * rx + sy * ry) / rr;
                double lo = fmax(0, fmin(t0, t1)), hi = fmin(1, fmax(t0, t1));
                if (lo > hi)
                    continue;
                hits_add(h, ax + rx * lo, ay + ry * lo);
                if (hi > lo)
                    hits_add(h, ax + rx * hi, ay + ry * hi);
                continue;
            }
            double t = (qpx * sy - qpy * sx) / den;
            double u = (qpx * ry - qpy * rx) / den;
            if (t < 0 || t > 1 || u < 0 || u > 1)
                continue;
            hits_add(h, ax + rx * t, ay + ry * t);
        }
    }
}

/* the crossings of two paths: every crossing once (crossings at a
 * shared vertex are found once per pair of edges, so a vertex touch
 * gives duplicates; the caller dedupes by proximity) */
int fdk_path_intersect(const fdk_path *a, const fdk_path *b, fdk_point *out,
                       int max)
{
    if (!a || !b || max < 0) {
        fdk__set_error("fdk_path_intersect: bad argument");
        return -1;
    }
    polys pa, pb;
    if (!flatten(a, &pa)) {
        fdk__set_error("path: out of memory");
        return -1;
    }
    if (!flatten(b, &pb)) {
        polys_free(&pa);
        fdk__set_error("path: out of memory");
        return -1;
    }
    hits h = { out, 0, max };
    for (int i = 0; i < pa.n; i++)
        for (int j = 0; j < pb.n; j++)
            poly_cross(&pa.p[i], &pb.p[j], &h);
    polys_free(&pa);
    polys_free(&pb);
    /* a vertex where edges touch is found once per pair of edges:
     * drop the duplicates */
    if (out)
        for (int i = 0; i < h.n; i++)
            for (int j = i + 1; j < h.n;) {
                if (fabs(out[i].x - out[j].x) < 1e-9 && fabs(out[i].y - out[j].y) < 1e-9) {
                    memmove(&out[j], &out[j + 1], (size_t)(h.n - j - 1) * sizeof *out);
                    h.n--;
                } else {
                    j++;
                }
            }
    return h.n;
}

/* ----------------------------------------------------- cosmetic strokes --- */

/* A one-device-pixel stroke whatever the transform: the path is mapped
 * to device space and stroked there with width 1 (joins miter, caps
 * butt), so the line never thickens under a scaled canvas. */
void fdk_canvas_stroke_path_cosmetic(fdk_canvas *cv, const fdk_path *path,
                                     fdk_color color)
{
    if (!cv || !path)
        return;
    fdk_path *tmp = fdk_path_create();
    fdk_path *stroke = fdk_path_create();
    fdk_stroke_style style = FDK_STROKE_STYLE_INIT;
    style.width = 1;
    if (tmp && stroke && fdk__path_copy(tmp, path) &&
        fdk_path_transform(tmp, cv->ctm) && fdk_path_stroke(tmp, &style, stroke)) {
        if (fdk_canvas_save(cv)) {
            fdk_canvas_set_matrix(cv, fdk_matrix_identity());
            fdk_canvas_fill_path(cv, stroke, FDK_FILL_NONZERO, color);
            fdk_canvas_restore(cv);
        }
    }
    fdk_path_destroy(tmp);
    fdk_path_destroy(stroke);
}

/* ---------------------------------------------------- raster operations --- */

static uint32_t raster_op(fdk_raster_op op, uint32_t d, uint32_t s)
{
    switch (op) {
    case FDK_ROP_AND: return d & s;
    case FDK_ROP_OR: return d | s;
    case FDK_ROP_XOR: return d ^ s;
    case FDK_ROP_NOT_AND: return ~(d & s);
    case FDK_ROP_NOT_OR: return ~(d | s);
    case FDK_ROP_NOT_XOR: return ~(d ^ s);
    case FDK_ROP_NOT_COPY: return ~s;
    case FDK_ROP_COPY_INVERTED: return ~d;
    case FDK_ROP_COPY:
    default: return s;
    }
}

bool fdk_canvas_blit(fdk_canvas *dst, const fdk_canvas *src, int sx, int sy,
                     int w, int h, int dx, int dy, fdk_raster_op op)
{
    if (!dst || !src || w <= 0 || h <= 0 || op < FDK_ROP_COPY || op > FDK_ROP_COPY_INVERTED) {
        fdk__set_error("fdk_canvas_blit: bad argument");
        return false;
    }
    /* the source rectangle, then the destination's clip */
    if (sx < 0) { dx -= sx; w += sx; sx = 0; }
    if (sy < 0) { dy -= sy; h += sy; sy = 0; }
    if (sx + w > src->w) w = src->w - sx;
    if (sy + h > src->h) h = src->h - sy;
    if (dx < dst->clip_x) { int d = dst->clip_x - dx; sx += d; w -= d; dx = dst->clip_x; }
    if (dy < dst->clip_y) { int d = dst->clip_y - dy; sy += d; h -= d; dy = dst->clip_y; }
    if (dx + w > dst->clip_x + dst->clip_w) w = dst->clip_x + dst->clip_w - dx;
    if (dy + h > dst->clip_y + dst->clip_h) h = dst->clip_y + dst->clip_h - dy;
    if (dx < 0) { int d = -dx; sx += d; w -= d; dx = 0; }
    if (dy < 0) { int d = -dy; sy += d; h -= d; dy = 0; }
    if (w <= 0 || h <= 0)
        return true;
    size_t ds = dst->stride / 4, ss = src->stride / 4;
    for (int y = 0; y < h; y++) {
        fdk_color *d = dst->pixels + (size_t)(dy + y) * ds + dx;
        const fdk_color *s = src->pixels + (size_t)(sy + y) * ss + sx;
        for (int x = 0; x < w; x++)
            d[x] = raster_op(op, d[x], s[x]);
    }
    fdk__canvas_damage(dst, dx, dy, w, h);
    return true;
}

/* ------------------------------------------------------------ patterns --- */

typedef struct {
    double offset;
    fdk_color color;
} pstop;

struct fdk_pattern {
    int kind; /* 0 solid, 1 linear, 2 radial, 3 image */
    fdk_color color;
    double p[6]; /* linear: x0 y0 x1 y1; radial: cx0 cy0 r0 cx1 cy1 r1 */
    pstop *stops;
    int n_stops;
    fdk_pattern_extend extend;
    fdk_image image; /* a copy of the pixels */
    fdk_matrix matrix; /* pattern space -> user space */
};

fdk_pattern *fdk_pattern_create_solid(fdk_color color)
{
    fdk_pattern *p = calloc(1, sizeof *p);
    if (!p) {
        fdk__set_error("pattern: out of memory");
        return NULL;
    }
    p->matrix = fdk_matrix_identity();
    p->color = color;
    return p;
}

static fdk_pattern *pattern_gradient(int kind, const fdk_pattern_stop *stops,
                                     int n_stops, fdk_pattern_extend extend)
{
    if (!stops || n_stops < 2 || extend < FDK_PATTERN_EXTEND_NONE ||
        extend > FDK_PATTERN_EXTEND_PAD) {
        fdk__set_error("pattern: a gradient needs two stops at least and a valid extend");
        return NULL;
    }
    for (int i = 0; i < n_stops; i++) {
        if (!isfinite(stops[i].offset) || stops[i].offset < 0 || stops[i].offset > 1 ||
            (i && stops[i].offset < stops[i - 1].offset)) {
            fdk__set_error("pattern: stops must be ordered within 0..1");
            return NULL;
        }
    }
    fdk_pattern *p = calloc(1, sizeof *p);
    if (!p) {
        fdk__set_error("pattern: out of memory");
        return NULL;
    }
    p->kind = kind;
    p->extend = extend;
    p->matrix = fdk_matrix_identity();
    p->stops = fdk__mem_alloc((size_t)n_stops, sizeof *p->stops);
    if (!p->stops) {
        free(p);
        fdk__set_error("pattern: out of memory");
        return NULL;
    }
    for (int i = 0; i < n_stops; i++) {
        p->stops[i].offset = stops[i].offset;
        p->stops[i].color = stops[i].color;
    }
    p->n_stops = n_stops;
    return p;
}

fdk_pattern *fdk_pattern_create_linear(double x0, double y0, double x1, double y1,
                                       const fdk_pattern_stop *stops, int n_stops,
                                       fdk_pattern_extend extend)
{
    if (!isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1)) {
        fdk__set_error("pattern: bad endpoints");
        return NULL;
    }
    fdk_pattern *p = pattern_gradient(1, stops, n_stops, extend);
    if (!p)
        return NULL;
    p->p[0] = x0;
    p->p[1] = y0;
    p->p[2] = x1;
    p->p[3] = y1;
    return p;
}

fdk_pattern *fdk_pattern_create_radial(double cx0, double cy0, double r0,
                                       double cx1, double cy1, double r1,
                                       const fdk_pattern_stop *stops, int n_stops,
                                       fdk_pattern_extend extend)
{
    if (!isfinite(cx0) || !isfinite(cy0) || !isfinite(r0) || !isfinite(cx1) ||
        !isfinite(cy1) || !isfinite(r1) || r0 < 0 || r1 < 0) {
        fdk__set_error("pattern: bad circles");
        return NULL;
    }
    fdk_pattern *p = pattern_gradient(2, stops, n_stops, extend);
    if (!p)
        return NULL;
    p->p[0] = cx0;
    p->p[1] = cy0;
    p->p[2] = r0;
    p->p[3] = cx1;
    p->p[4] = cy1;
    p->p[5] = r1;
    return p;
}

fdk_pattern *fdk_pattern_create_image(const fdk_image *image, fdk_pattern_extend extend)
{
    if (!image || !image->pixels || image->w <= 0 || image->h <= 0 ||
        extend < FDK_PATTERN_EXTEND_NONE || extend > FDK_PATTERN_EXTEND_PAD) {
        fdk__set_error("pattern: bad image");
        return NULL;
    }
    fdk_pattern *p = calloc(1, sizeof *p);
    if (!p) {
        fdk__set_error("pattern: out of memory");
        return NULL;
    }
    p->kind = 3;
    p->extend = extend;
    p->matrix = fdk_matrix_identity();
    size_t n = (size_t)image->w * (size_t)image->h;
    p->image.w = image->w;
    p->image.h = image->h;
    p->image.pixels = fdk__mem_alloc(n, sizeof *p->image.pixels);
    if (!p->image.pixels) {
        free(p);
        fdk__set_error("pattern: out of memory");
        return NULL;
    }
    memcpy(p->image.pixels, image->pixels, n * sizeof *p->image.pixels);
    return p;
}

void fdk_pattern_destroy(fdk_pattern *p)
{
    if (!p)
        return;
    free(p->stops);
    free(p->image.pixels);
    free(p);
}

bool fdk_pattern_set_matrix(fdk_pattern *p, fdk_matrix m)
{
    if (!p || !fdk__matrix_finite(&m)) {
        fdk__set_error("fdk_pattern_set_matrix: bad argument");
        return false;
    }
    p->matrix = m;
    return true;
}

fdk_matrix fdk_pattern_get_matrix(const fdk_pattern *p)
{
    return p ? p->matrix : fdk_matrix_identity();
}

/* where a pattern-space coordinate falls in 0..1: the extend decides */
static double extend_t(const fdk_pattern *p, double t, bool *inside)
{
    *inside = true;
    if (t >= 0 && t <= 1)
        return t;
    switch (p->extend) {
    case FDK_PATTERN_EXTEND_NONE:
        *inside = false;
        return 0;
    case FDK_PATTERN_EXTEND_REPEAT:
        t = fmod(t, 1.0);
        return t < 0 ? t + 1.0 : t;
    case FDK_PATTERN_EXTEND_REFLECT: {
        t = fmod(t, 2.0);
        if (t < 0)
            t += 2.0;
        return t > 1.0 ? 2.0 - t : t;
    }
    default:
        return t < 0 ? 0 : 1;
    }
}

static fdk_color stop_color(fdk_canvas *cv, const fdk_pattern *p, double t)
{
    for (int i = 0; i + 1 < p->n_stops; i++) {
        if (t > p->stops[i + 1].offset)
            continue;
        double span = p->stops[i + 1].offset - p->stops[i].offset;
        double u = span > 0 ? (t - p->stops[i].offset) / span : 1;
        return fdk__gradient_source(cv, p->stops[i].color, p->stops[i + 1].color, u, 1.0);
    }
    return p->stops[p->n_stops - 1].color;
}

static fdk_color image_texel(const fdk_image *img, int x, int y)
{
    return img->pixels[(size_t)y * (size_t)img->w + (size_t)x];
}

/* the pattern's colour at a pattern-space point, straight (alpha kept);
 * 0 (transparent) outside a gradient or an image that does not extend */
static fdk_color pattern_color(fdk_canvas *cv, const fdk_pattern *p, double qx,
                               double qy)
{
    bool inside = true;
    if (p->kind == 0)
        return p->color;
    if (p->kind == 1) {
        double dx = p->p[2] - p->p[0], dy = p->p[3] - p->p[1];
        double len2 = dx * dx + dy * dy;
        double t = len2 > 0 ? ((qx - p->p[0]) * dx + (qy - p->p[1]) * dy) / len2 : 0;
        t = extend_t(p, t, &inside);
        return inside ? stop_color(cv, p, t) : 0;
    }
    if (p->kind == 2) {
        /* the circle of the family through the point: |q - c(t)| = r(t) */
        double cdx = p->p[3] - p->p[0], cdy = p->p[4] - p->p[1];
        double rd = p->p[5] - p->p[2];
        double ux = qx - p->p[0], uy = qy - p->p[1];
        double a = cdx * cdx + cdy * cdy - rd * rd;
        double b = -2.0 * (ux * cdx + uy * cdy + p->p[2] * rd);
        double c = ux * ux + uy * uy - p->p[2] * p->p[2];
        double t;
        if (fabs(a) < 1e-12) {
            t = fabs(b) > 1e-12 ? -c / b : 0;
        } else {
            double disc = b * b - 4 * a * c;
            if (disc < 0) {
                /* outside both circles: before the start when inside the
                 * first circle, else past the end */
                t = ux * ux + uy * uy < p->p[2] * p->p[2] ? -1 : 2;
            } else {
                double s = sqrt(disc);
                double t1 = (-b - s) / (2 * a), t2 = (-b + s) / (2 * a);
                if (t1 >= 0 && t1 <= 1)
                    t = t1;
                else if (t2 >= 0 && t2 <= 1)
                    t = t2;
                else
                    t = fabs(t1 - 0.5) < fabs(t2 - 0.5) ? t1 : t2;
            }
        }
        t = extend_t(p, t, &inside);
        return inside ? stop_color(cv, p, t) : 0;
    }
    /* image: one pixel per pattern unit, nearest */
    int w = p->image.w, h = p->image.h;
    double ix = floor(qx), iy = floor(qy);
    bool in = ix >= 0 && ix < w && iy >= 0 && iy < h;
    if (in) {
        return image_texel(&p->image, (int)ix, (int)iy);
    }
    switch (p->extend) {
    case FDK_PATTERN_EXTEND_NONE:
        return 0;
    case FDK_PATTERN_EXTEND_REPEAT:
        return image_texel(&p->image, ((int)ix % w + w) % w, ((int)iy % h + h) % h);
    case FDK_PATTERN_EXTEND_REFLECT: {
        int px = (int)ix, py = (int)iy;
        int mx = px % (2 * w), my = py % (2 * h);
        if (mx < 0) mx += 2 * w;
        if (my < 0) my += 2 * h;
        return image_texel(&p->image, mx < w ? mx : 2 * w - 1 - mx, my < h ? my : 2 * h - 1 - my);
    }
    default: {
        int cx = ix < 0 ? 0 : ix >= w ? w - 1 : (int)ix;
        int cy = iy < 0 ? 0 : iy >= h ? h - 1 : (int)iy;
        return image_texel(&p->image, cx, cy);
    }
    }
}

/* fill a path with a pattern: the coverage comes from the path engine
 * (the same anti-aliasing as a colour fill), the colour from the
 * pattern at every covered pixel */
bool fdk_canvas_fill_path_pattern(fdk_canvas *cv, const fdk_path *path,
                                  fdk_fill_rule rule, const fdk_pattern *pattern)
{
    if (!cv || !path || !pattern) {
        fdk__set_error("fdk_canvas_fill_path_pattern: bad argument");
        return false;
    }
    if (pattern->kind == 0) {
        fdk_canvas_fill_path(cv, path, rule, pattern->color);
        return true;
    }
    double bx, by, bw, bh;
    fdk_path_bounds(path, &bx, &by, &bw, &bh);
    double x0 = bx, y0 = by, x1 = bx + bw, y1 = by + bh;
    double cx[4] = { x0, x1, x1, x0 }, cy[4] = { y0, y0, y1, y1 };
    double dx0 = 1e30, dy0 = 1e30, dx1 = -1e30, dy1 = -1e30;
    for (int i = 0; i < 4; i++) {
        double px = cx[i], py = cy[i];
        fdk__matrix_map(&cv->ctm, &px, &py);
        if (px < dx0) dx0 = px;
        if (px > dx1) dx1 = px;
        if (py < dy0) dy0 = py;
        if (py > dy1) dy1 = py;
    }
    int left = (int)floor(dx0), top = (int)floor(dy0);
    int right = (int)ceil(dx1), bottom = (int)ceil(dy1);
    if (left < cv->clip_x) left = cv->clip_x;
    if (top < cv->clip_y) top = cv->clip_y;
    if (right > cv->clip_x + cv->clip_w) right = cv->clip_x + cv->clip_w;
    if (bottom > cv->clip_y + cv->clip_h) bottom = cv->clip_y + cv->clip_h;
    if (right <= left || bottom <= top)
        return true;
    fdk_matrix ctm_inv, pm_inv;
    if (!fdk_matrix_invert(cv->ctm, &ctm_inv) || !fdk_matrix_invert(pattern->matrix, &pm_inv)) {
        fdk__set_error("fdk_canvas_fill_path_pattern: a singular transform");
        return false;
    }
    size_t n = (size_t)(right - left) * (size_t)(bottom - top);
    uint8_t *alpha = fdk__mem_alloc(n, 1);
    if (!alpha) {
        fdk__set_error("fdk_canvas_fill_path_pattern: out of memory");
        return false;
    }
    int area[4] = { left, top, right - left, bottom - top };
    if (!fdk__path_alpha(cv, path, rule, area, alpha)) {
        free(alpha);
        return false;
    }
    size_t stride = cv->stride / 4;
    bool any = false, comp = fdk__compositing(cv);
    for (int y = top; y < bottom; y++) {
        fdk_color *line = cv->pixels + (size_t)y * stride;
        const uint8_t *a = alpha + (size_t)(y - top) * (size_t)(right - left);
        for (int x = left; x < right; x++) {
            if (!a[x - left])
                continue;
            double px = x + 0.5, py = y + 0.5;
            fdk__matrix_map(&ctm_inv, &px, &py); /* user space */
            fdk__matrix_map(&pm_inv, &px, &py);  /* pattern space */
            fdk_color c = pattern_color(cv, pattern, px, py);
            unsigned ca = fdk_color_a(c);
            if (!ca)
                continue;
            unsigned al = (unsigned)(ca * a[x - left] / 255);
            fdk_color src = FDK_RGBA(fdk_color_r(c), fdk_color_g(c), fdk_color_b(c), al);
            line[x] = al == 255 && !comp ? src : fdk__composite_pixel(cv, line[x], src);
            any = true;
        }
    }
    free(alpha);
    if (any)
        fdk__canvas_damage(cv, left, top, right - left, bottom - top);
    return true;
}

bool fdk_canvas_fill_rect_pattern(fdk_canvas *cv, int x, int y, int w, int h,
                                  const fdk_pattern *pattern)
{
    if (!cv || !pattern || w <= 0 || h <= 0) {
        fdk__set_error("fdk_canvas_fill_rect_pattern: bad argument");
        return false;
    }
    if (pattern->kind == 0) {
        fdk_canvas_fill_rect(cv, x, y, w, h, pattern->color);
        return true;
    }
    fdk_path *p = fdk_path_create();
    if (!p)
        return false;
    bool ok = fdk_path_move_to(p, x, y) && fdk_path_line_to(p, x + w, y) &&
              fdk_path_line_to(p, x + w, y + h) && fdk_path_line_to(p, x, y + h) &&
              fdk_path_close(p) &&
              fdk_canvas_fill_path_pattern(cv, p, FDK_FILL_NONZERO, pattern);
    fdk_path_destroy(p);
    return ok;
}

/* -------------------------------------------------------- text outlines --- */

/* Append one glyph's outline to `out` (in font units scaled to the
 * font's pixel size, y flipped to the canvas's y-down convention, the
 * origin at (0, 0) on the baseline). Un-hinted: the outline as stored,
 * without grid fitting or subpixel placement. */
bool fdk__outline_to_path(const fdk_outline *o, double scale, fdk_path *out)
{
    for (int ci = 0; ci < o->n; ci++) {
        const fdk_contour *c = &o->c[ci];
        int n = c->n;
        if (n < 1)
            continue;
        /* the walk starts on an on-curve point (glyph.c's rule) */
        int first = -1;
        for (int i = 0; i < n; i++)
            if (c->pts[i].on) {
                first = i;
                break;
            }
        double sx, sy;
        int k;
        if (first >= 0) {
            sx = c->pts[first].x * scale;
            sy = -c->pts[first].y * scale;
            k = 1;
        } else {
            first = 0;
            sx = (c->pts[n - 1].x + c->pts[0].x) / 2 * scale;
            sy = -(c->pts[n - 1].y + c->pts[0].y) / 2 * scale;
            k = 0;
        }
        if (!fdk_path_move_to(out, sx, sy))
            return false;
#define PT(k) ((first + (k)) % n)
        while (k < n) {
            int i = PT(k);
            if (c->pts[i].on) {
                double ex = c->pts[i].x * scale, ey = -c->pts[i].y * scale;
                if (!fdk_path_line_to(out, ex, ey))
                    return false;
                k++;
                continue;
            }
            int start = k;
            while (k < n && !c->pts[PT(k)].on)
                k++;
            int cnt = k - start;
            int endi = k < n ? PT(k) : -1;
            int s = 0;
            while (s < cnt) {
                int i1 = PT(start + s);
                double x1 = c->pts[i1].x * scale, y1 = -c->pts[i1].y * scale;
                double ex, ey;
                if (endi >= 0) {
                    ex = c->pts[endi].x * scale;
                    ey = -c->pts[endi].y * scale;
                } else {
                    ex = sx;
                    ey = sy;
                }
                if (o->cubic && s + 1 < cnt) {
                    int i2 = PT(start + s + 1);
                    double x2 = c->pts[i2].x * scale, y2 = -c->pts[i2].y * scale;
                    if (s + 2 < cnt) { /* implied on-curve midpoint between cubics */
                        int i3 = PT(start + s + 2);
                        ex = (x2 + c->pts[i3].x * scale) / 2;
                        ey = (y2 - c->pts[i3].y * scale) / 2;
                    }
                    if (!fdk_path_cubic_to(out, x1, y1, x2, y2, ex, ey))
                        return false;
                    s += 2;
                } else {
                    if (s + 1 < cnt) { /* implied on-curve midpoint */
                        int i2 = PT(start + s + 1);
                        ex = (x1 + c->pts[i2].x * scale) / 2;
                        ey = (y1 - c->pts[i2].y * scale) / 2;
                    }
                    if (!fdk_path_quadratic_to(out, x1, y1, ex, ey))
                        return false;
                    s += 1;
                }
            }
        }
        if (!fdk_path_close(out))
            return false;
#undef PT
    }
    return true;
}

/* ------------------------------------------------------ projective maps --- */

fdk_matrix3 fdk_matrix3_identity(void)
{
    fdk_matrix3 m = { { 1, 0, 0, 0, 1, 0, 0, 0, 1 } };
    return m;
}

fdk_matrix3 fdk_matrix3_multiply(fdk_matrix3 a, fdk_matrix3 b)
{
    fdk_matrix3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double v = 0;
            for (int k = 0; k < 3; k++)
                v += a.m[i * 3 + k] * b.m[k * 3 + j];
            r.m[i * 3 + j] = v;
        }
    return r;
}

fdk_matrix3 fdk_matrix3_from_affine(fdk_matrix a)
{
    fdk_matrix3 m = fdk_matrix3_identity();
    m.m[0] = a.a;
    m.m[1] = a.b;
    m.m[2] = 0;
    m.m[3] = a.c;
    m.m[4] = a.d;
    m.m[5] = 0;
    m.m[6] = a.e;
    m.m[7] = a.f;
    return m;
}

double fdk_matrix3_determinant(fdk_matrix3 m)
{
    return m.m[0] * (m.m[4] * m.m[8] - m.m[5] * m.m[7]) -
           m.m[1] * (m.m[3] * m.m[8] - m.m[5] * m.m[6]) +
           m.m[2] * (m.m[3] * m.m[7] - m.m[4] * m.m[6]);
}

bool fdk_matrix3_invert(fdk_matrix3 m, fdk_matrix3 *out)
{
    double det = fdk_matrix3_determinant(m);
    if (!out || !isfinite(det) || fabs(det) < 1e-300) {
        fdk__set_error("fdk_matrix3_invert: a singular matrix");
        return false;
    }
    double inv[9];
    inv[0] = (m.m[4] * m.m[8] - m.m[5] * m.m[7]) / det;
    inv[1] = (m.m[2] * m.m[7] - m.m[1] * m.m[8]) / det;
    inv[2] = (m.m[1] * m.m[5] - m.m[2] * m.m[4]) / det;
    inv[3] = (m.m[5] * m.m[6] - m.m[3] * m.m[8]) / det;
    inv[4] = (m.m[0] * m.m[8] - m.m[2] * m.m[6]) / det;
    inv[5] = (m.m[2] * m.m[3] - m.m[0] * m.m[5]) / det;
    inv[6] = (m.m[3] * m.m[7] - m.m[4] * m.m[6]) / det;
    inv[7] = (m.m[1] * m.m[6] - m.m[0] * m.m[7]) / det;
    inv[8] = (m.m[0] * m.m[4] - m.m[1] * m.m[3]) / det;
    fdk_matrix3 r;
    for (int i = 0; i < 9; i++) {
        if (!isfinite(inv[i])) {
            fdk__set_error("fdk_matrix3_invert: a singular matrix");
            return false;
        }
        r.m[i] = inv[i];
    }
    *out = r;
    return true;
}

bool fdk_matrix3_transform_point(fdk_matrix3 m, double *x, double *y)
{
    if (!x || !y)
        return false;
    double px = *x, py = *y;
    double w = m.m[6] * px + m.m[7] * py + m.m[8];
    if (w == 0 || !isfinite(w))
        return false; /* a point at infinity */
    *x = (m.m[0] * px + m.m[1] * py + m.m[2]) / w;
    *y = (m.m[3] * px + m.m[4] * py + m.m[5]) / w;
    return isfinite(*x) && isfinite(*y);
}

/* The projective map that carries the unit square's corners (0,0),
 * (1,0), (1,1), (0,1) to dst (the same order): the square-to-quad map
 * solved from the two vanishing points (Heckbert's algorithm). */
bool fdk_matrix3_from_quad(const double dst[8], fdk_matrix3 *out)
{
    if (!dst || !out)
        return false;
    for (int i = 0; i < 8; i++)
        if (!isfinite(dst[i])) {
            fdk__set_error("fdk_matrix3_from_quad: a corner is not finite");
            return false;
        }
    double x0 = dst[0], y0 = dst[1], x1 = dst[2], y1 = dst[3];
    double x2 = dst[4], y2 = dst[5], x3 = dst[6], y3 = dst[7];
    double dx1 = x1 - x2, dx2 = x3 - x2, sx = x0 - x1 + x2 - x3;
    double dy1 = y1 - y2, dy2 = y3 - y2, sy = y0 - y1 + y2 - y3;
    double den = dx1 * dy2 - dx2 * dy1;
    fdk_matrix3 m = fdk_matrix3_identity();
    if (den == 0) {
        /* affine (the quad is a parallelogram) */
        m.m[0] = x1 - x0;
        m.m[3] = y1 - y0;
        m.m[1] = x3 - x0;
        m.m[4] = y3 - y0;
        m.m[6] = x0;
        m.m[7] = y0;
        m.m[2] = m.m[5] = 0;
        m.m[8] = 1;
    } else {
        double g = (sx * dy2 - sy * dx2) / den;
        double h = (sy * dx1 - sx * dy1) / den;
        double a = x1 - x0 + g * x1;
        double b = x3 - x0 + h * x3;
        double c = x0;
        double d = y1 - y0 + g * y1;
        double e = y3 - y0 + h * y3;
        double f = y0;
        m.m[0] = a;
        m.m[1] = b;
        m.m[2] = c;
        m.m[3] = d;
        m.m[4] = e;
        m.m[5] = f;
        m.m[6] = g;
        m.m[7] = h;
        m.m[8] = 1;
    }
    if (!isfinite(m.m[0]) || !isfinite(m.m[4]) || !isfinite(m.m[8])) {
        fdk__set_error("fdk_matrix3_from_quad: a degenerate quad");
        return false;
    }
    *out = m;
    return true;
}

/* map every point of the path through a projective map: the curves are
 * flattened first (a homography does not carry Bézier curves over to
 * Bézier curves), so the result is a polygon */
bool fdk_path_transform_projective(fdk_path *path, fdk_matrix3 m)
{
    if (!path) {
        fdk__set_error("fdk_path_transform_projective: bad argument");
        return false;
    }
    for (int i = 0; i < 9; i++)
        if (!isfinite(m.m[i])) {
            fdk__set_error("fdk_path_transform_projective: a non-finite matrix");
            return false;
        }
    polys ps;
    if (!flatten(path, &ps)) {
        fdk__set_error("path: out of memory");
        return false;
    }
    fdk_path *out = fdk_path_create();
    if (!out) {
        polys_free(&ps);
        return false;
    }
    bool ok = true;
    for (int i = 0; i < ps.n && ok; i++) {
        const poly *p = &ps.p[i];
        for (int k = 0; k < p->n && ok; k++) {
            double x = p->v[k].x, y = p->v[k].y;
            if (!fdk_matrix3_transform_point(m, &x, &y)) {
                x = 0;
                y = 0; /* a point at infinity: dropped with its subpath */
                ok = false;
                break;
            }
            ok = k == 0 ? fdk_path_move_to(out, x, y) : fdk_path_line_to(out, x, y);
        }
        if (ok && p->closed && !fdk_path_close(out))
            ok = false;
    }
    polys_free(&ps);
    if (ok)
        ok = fdk__path_copy(path, out);
    fdk_path_destroy(out);
    return ok;
}

/* draw an image through a projective map: the image's corners (0,0),
 * (w,0), (w,h), (0,h) land where m puts them (in user space), and every
 * destination pixel takes the bilinear sample of the image point its
 * centre maps back to. Clipped like every primitive; the edges are not
 * anti-aliased; the canvas's blend state applies. */
bool fdk_canvas_draw_image_projective(fdk_canvas *cv, const fdk_image *img, fdk_matrix3 m)
{
    if (!cv || !img || !img->pixels || img->w <= 0 || img->h <= 0) {
        fdk__set_error("fdk_canvas_draw_image_projective: bad argument");
        return false;
    }
    for (int i = 0; i < 9; i++)
        if (!isfinite(m.m[i])) {
            fdk__set_error("fdk_canvas_draw_image_projective: a non-finite matrix");
            return false;
        }
    double cx[4] = { 0, (double)img->w, (double)img->w, 0 };
    double cy[4] = { 0, 0, (double)img->h, (double)img->h };
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    for (int i = 0; i < 4; i++) {
        double px = cx[i], py = cy[i];
        if (!fdk_matrix3_transform_point(m, &px, &py))
            return false;
        fdk__matrix_map(&cv->ctm, &px, &py);
        if (px < x0) x0 = px;
        if (px > x1) x1 = px;
        if (py < y0) y0 = py;
        if (py > y1) y1 = py;
    }
    int left = (int)floor(x0), top = (int)floor(y0);
    int right = (int)ceil(x1), bottom = (int)ceil(y1);
    if (left < cv->clip_x) left = cv->clip_x;
    if (top < cv->clip_y) top = cv->clip_y;
    if (right > cv->clip_x + cv->clip_w) right = cv->clip_x + cv->clip_w;
    if (bottom > cv->clip_y + cv->clip_h) bottom = cv->clip_y + cv->clip_h;
    if (right <= left || bottom <= top)
        return true;
    fdk_matrix ctm_inv;
    fdk_matrix3 minv;
    if (!fdk_matrix_invert(cv->ctm, &ctm_inv) || !fdk_matrix3_invert(m, &minv)) {
        fdk__set_error("fdk_canvas_draw_image_projective: a singular transform");
        return false;
    }
    double opacity = cv->opacity;
    size_t stride = cv->stride / 4;
    bool any = false, comp = fdk__compositing(cv);
    for (int y = top; y < bottom; y++) {
        fdk_color *line = cv->pixels + (size_t)y * stride;
        for (int x = left; x < right; x++) {
            double px = x + 0.5, py = y + 0.5;
            fdk__matrix_map(&ctm_inv, &px, &py);
            if (!fdk_matrix3_transform_point(minv, &px, &py))
                continue;
            if (px < 0 || py < 0 || px > img->w || py > img->h)
                continue;
            /* bilinear sample, the edge pixels repeated outward */
            double fx = px - 0.5, fy = py - 0.5;
            int ix = (int)floor(fx), iy = (int)floor(fy);
            double tx = fx - ix, ty = fy - iy;
            int x00 = ix < 0 ? 0 : ix >= img->w ? img->w - 1 : ix;
            int x01 = ix + 1 < 0 ? 0 : ix + 1 >= img->w ? img->w - 1 : ix + 1;
            int y00 = iy < 0 ? 0 : iy >= img->h ? img->h - 1 : iy;
            int y01 = iy + 1 < 0 ? 0 : iy + 1 >= img->h ? img->h - 1 : iy + 1;
            fdk_color c00 = img->pixels[(size_t)y00 * (size_t)img->w + (size_t)x00];
            fdk_color c10 = img->pixels[(size_t)y00 * (size_t)img->w + (size_t)x01];
            fdk_color c01 = img->pixels[(size_t)y01 * (size_t)img->w + (size_t)x00];
            fdk_color c11 = img->pixels[(size_t)y01 * (size_t)img->w + (size_t)x01];
            /* premultiplied interpolation, straight output */
            double a00 = fdk_color_a(c00), a10 = fdk_color_a(c10);
            double a01 = fdk_color_a(c01), a11 = fdk_color_a(c11);
            double wa = (1 - tx) * (1 - ty), wb = tx * (1 - ty);
            double wc = (1 - tx) * ty, wd = tx * ty;
            double A = a00 * wa + a10 * wb + a01 * wc + a11 * wd;
            if (A <= 0)
                continue;
            unsigned out[4];
            for (int k = 0; k < 3; k++) {
                int sh = k == 0 ? 16 : k == 1 ? 8 : 0;
                double v = ((c00 >> sh & 255) * a00 * wa + (c10 >> sh & 255) * a10 * wb +
                            (c01 >> sh & 255) * a01 * wc + (c11 >> sh & 255) * a11 * wd) /
                           A;
                out[k] = (unsigned)(v + 0.5);
            }
            unsigned al = (unsigned)(A * opacity + 0.5);
            fdk_color src = FDK_RGBA(out[0], out[1], out[2], al);
            line[x] = al == 255 && !comp ? src : fdk__composite_pixel(cv, line[x], src);
            any = true;
        }
    }
    if (any)
        fdk__canvas_damage(cv, left, top, right - left, bottom - top);
    return true;
}
