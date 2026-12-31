/*
 * FDK — boolean operations on filled paths.
 *
 * Both paths are flattened to polygons. Every segment is cut at its
 * crossings with the other path's segments; each piece is then judged
 * by what lies on either side of it: the two sides are sampled a
 * little off the piece (so a piece lying on the other path's edge is
 * still decided), the fill rule says whether each side is inside a and
 * inside b, and the operation combines the two. A piece whose sides
 * differ is a boundary of the result; it is emitted with the inside on
 * its "+" side (the side the winding number counts up to), so the
 * output fills correctly with the nonzero rule whatever the inputs'
 * orientations. The pieces are stitched into contours by their shared
 * endpoints: a crossing is computed once and used for both paths, so
 * the coordinates match exactly.
 *
 * Limits: collinear overlaps are decided by sampling either side, which
 * is right unless the overlap is thinner than the sample distance; the
 * result is polygonal (the curves are flattened first).
 */
#include "fdk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define BOOL_MAX_SEGMENTS 65536
#define BOOL_SAMPLE 1e-7

typedef struct { double x, y; } bpt;

typedef struct {
    bpt *v;
    int n;
} bpoly;

typedef struct {
    bpoly *p;
    int n;
} bpolys;

typedef struct {
    bpt a, b;      /* directed */
    bool reverse;  /* emit b -> a so the inside is on the + side */
} piece;

typedef struct {
    piece *p;
    int n, cap;
} pieces;

static void bpolys_free(bpolys *ps)
{
    for (int i = 0; i < ps->n; i++)
        free(ps->p[i].v);
    free(ps->p);
}

static bool bcollect(void *user, int n, const double *xy, bool closed)
{
    (void)closed;
    bpolys *ps = user;
    bpoly *grown = fdk__mem_grow(ps->p, (size_t)(ps->n + 1), sizeof *grown);
    if (!grown)
        return false;
    ps->p = grown;
    bpoly *pl = &ps->p[ps->n];
    pl->v = fdk__mem_alloc((size_t)n, sizeof *pl->v);
    if (!pl->v)
        return false;
    for (int i = 0; i < n; i++) {
        pl->v[i].x = xy[2 * i];
        pl->v[i].y = xy[2 * i + 1];
    }
    pl->n = n;
    ps->n++;
    return true;
}

static bool bflatten(const fdk_path *path, bpolys *ps, int *segments)
{
    memset(ps, 0, sizeof *ps);
    if (!fdk__path_flatten(path, bcollect, ps)) {
        bpolys_free(ps);
        fdk__set_error("fdk_path_boolean: out of memory");
        return false;
    }
    *segments = 0;
    for (int i = 0; i < ps->n; i++)
        *segments += ps->p[i].n > 0 ? ps->p[i].n - 1 : 0;
    if (*segments > BOOL_MAX_SEGMENTS) {
        bpolys_free(ps);
        fdk__set_error("fdk_path_boolean: a path has more than %d flattened segments",
                       BOOL_MAX_SEGMENTS);
        return false;
    }
    return true;
}

/* the winding number of a point in the polygons */
static int winding_at(const bpolys *ps, double x, double y)
{
    int winding = 0;
    for (int i = 0; i < ps->n; i++) {
        const bpoly *p = &ps->p[i];
        for (int k = 1; k < p->n; k++) {
            double ax = p->v[k - 1].x, ay = p->v[k - 1].y;
            double bx = p->v[k].x, by = p->v[k].y;
            if ((ay > y) != (by > y)) {
                double cx = ax + (y - ay) * (bx - ax) / (by - ay);
                if (cx > x)
                    winding += by > ay ? 1 : -1;
            }
        }
    }
    return winding;
}

static bool inside(const bpolys *ps, double x, double y, fdk_fill_rule rule)
{
    int w = winding_at(ps, x, y);
    return rule == FDK_FILL_NONZERO ? w != 0 : (w & 1) != 0;
}

static bool combine(fdk_path_op op, bool in_a, bool in_b)
{
    switch (op) {
    case FDK_PATH_INTERSECTION: return in_a && in_b;
    case FDK_PATH_DIFFERENCE: return in_a && !in_b;
    case FDK_PATH_XOR: return in_a != in_b;
    default: return in_a || in_b;
    }
}


/* one polygon's segments: the crossings with the other path as
 * parameters along each segment, sorted */
typedef struct {
    double t;   /* the parameter along the segment */
    bpt at;     /* the crossing, the same doubles for both paths */
} tsplit;

typedef struct {
    tsplit **t; /* per segment */
    int *n, *cap;
    int nseg;
} splits;

static bool splits_init(splits *s, int nseg)
{
    s->nseg = nseg;
    s->t = calloc((size_t)(nseg ? nseg : 1), sizeof *s->t);
    s->n = calloc((size_t)(nseg ? nseg : 1), sizeof *s->n);
    s->cap = calloc((size_t)(nseg ? nseg : 1), sizeof *s->cap);
    return s->t && s->n && s->cap;
}

static void splits_free(splits *s)
{
    for (int i = 0; i < s->nseg; i++)
        free(s->t[i]);
    free(s->t);
    free(s->n);
    free(s->cap);
}

static int tsplit_cmp(const void *p, const void *q)
{
    double a = ((const tsplit *)p)->t, b = ((const tsplit *)q)->t;
    return a < b ? -1 : a > b ? 1 : 0;
}

static bool splits_add(splits *s, int seg, double t, bpt at)
{
    if (s->n[seg] == s->cap[seg]) {
        int cap = s->cap[seg] ? s->cap[seg] * 2 : 4;
        tsplit *grown = fdk__mem_grow(s->t[seg], (size_t)cap, sizeof **s->t);
        if (!grown)
            return false;
        s->t[seg] = grown;
        s->cap[seg] = cap;
    }
    s->t[seg][s->n[seg]].t = t;
    s->t[seg][s->n[seg]].at = at;
    s->n[seg]++;
    return true;
}

typedef struct { bpt a, b; } bseg;

/* the segments of the polygons in order */
static bseg *segs_of(const bpolys *ps, int n)
{
    bseg *segs = fdk__mem_alloc((size_t)(n ? n : 1), sizeof *segs);
    if (!segs)
        return NULL;
    int k = 0;
    for (int i = 0; i < ps->n; i++)
        for (int j = 1; j < ps->p[i].n; j++)
            segs[k++] = (bseg){ ps->p[i].v[j - 1], ps->p[i].v[j] };
    return segs;
}

/* every crossing of a's segments with b's: the parameter along each */
static bool find_crossings(const bpolys *pa, int na, const bpolys *pb, int nb,
                           splits *sa, splits *sb)
{
    bseg *sa_segs = segs_of(pa, na), *sb_segs = segs_of(pb, nb);
    if (!sa_segs || !sb_segs) {
        free(sa_segs);
        free(sb_segs);
        return false;
    }
    for (int i = 0; i < na; i++) {
        bpt a0 = sa_segs[i].a, a1 = sa_segs[i].b;
        double aminx = fmin(a0.x, a1.x), amaxx = fmax(a0.x, a1.x);
        double aminy = fmin(a0.y, a1.y), amaxy = fmax(a0.y, a1.y);
        for (int j = 0; j < nb; j++) {
            bpt b0 = sb_segs[j].a, b1 = sb_segs[j].b;
            if (fmax(b0.x, b1.x) < aminx || fmin(b0.x, b1.x) > amaxx ||
                fmax(b0.y, b1.y) < aminy || fmin(b0.y, b1.y) > amaxy)
                continue;
            double rx = a1.x - a0.x, ry = a1.y - a0.y;
            double sx = b1.x - b0.x, sy = b1.y - b0.y;
            double den = rx * sy - ry * sx;
            double qx = b0.x - a0.x, qy = b0.y - a0.y;
            if (den == 0)
                continue; /* parallel: the sides decide (an overlap) */
            double t = (qx * sy - qy * sx) / den;
            double u = (qx * ry - qy * rx) / den;
            bool t_in = t > 0 && t < 1, u_in = u > 0 && u < 1;
            if (!t_in && !u_in)
                continue; /* a vertex on a vertex: both are cut already */
            /* one crossing, one pair of doubles: each path cuts where the
             * crossing is inside its segment (a vertex of the other path
             * inside this one cuts this one only) */
            bpt at = { a0.x + rx * t, a0.y + ry * t };
            if (t_in && !splits_add(sa, i, t, at))
                return false;
            if (u_in && !splits_add(sb, j, u, at))
                return false;
        }
    }
    for (int i = 0; i < na; i++)
        if (sa->n[i])
            qsort(sa->t[i], (size_t)sa->n[i], sizeof **sa->t, tsplit_cmp);
    for (int j = 0; j < nb; j++)
        if (sb->n[j])
            qsort(sb->t[j], (size_t)sb->n[j], sizeof **sb->t, tsplit_cmp);
    free(sa_segs);
    free(sb_segs);
    return true;
}

static bool pieces_push(pieces *ps, bpt a, bpt b, bool reverse)
{
    if (ps->n == ps->cap) {
        int cap = ps->cap ? ps->cap * 2 : 64;
        piece *grown = fdk__mem_grow(ps->p, (size_t)cap, sizeof *grown);
        if (!grown)
            return false;
        ps->p = grown;
        ps->cap = cap;
    }
    ps->p[ps->n].a = a;
    ps->p[ps->n].b = b;
    ps->p[ps->n].reverse = reverse;
    ps->n++;
    return true;
}

/* cut the segments of `mine` at the crossings and judge every piece:
 * its two sides are sampled `eps` off its middle on either side; the
 * piece is a boundary of the result when the result differs across it,
 * and it is reversed when the result is on its - side. `other` is the
 * other path, `mine_first` tells which operand this is. */
static bool judge(const bpolys *mine, const bpolys *other, const splits *s,
                  fdk_path_op op, fdk_fill_rule rule, bool mine_first, pieces *out)
{
    int seg = 0;
    for (int pi = 0; pi < mine->n; pi++) {
        const bpoly *p = &mine->p[pi];
        for (int k = 1; k < p->n; k++, seg++) {
            bpt a = p->v[k - 1], b = p->v[k];
            double len = hypot(b.x - a.x, b.y - a.y);
            if (len <= 0)
                continue;
            /* the + side's unit normal: (dy, -dx) / len */
            double nx = (b.y - a.y) / len, ny = -(b.x - a.x) / len;
            double eps = len * 1e-6 + BOOL_SAMPLE;
            bpt prev = a;
            int count = s->n[seg];
            for (int i = 0; i <= count; i++) {
                bpt cur = b;
                if (i < count)
                    cur = s->t[seg][i].at;
                if (cur.x != prev.x || cur.y != prev.y) {
                    double mx = (prev.x + cur.x) / 2, my = (prev.y + cur.y) / 2;
                    bool in_mine_plus = inside(mine, mx + nx * eps, my + ny * eps, rule);
                    bool in_mine_minus = inside(mine, mx - nx * eps, my - ny * eps, rule);
                    bool in_other = inside(other, mx + nx * eps, my + ny * eps, rule);
                    /* the other path's boundary does not cross here
                     * (a crossing would have split the piece), so its
                     * side is the same on both sides */
                    bool plus = mine_first ? combine(op, in_mine_plus, in_other)
                                           : combine(op, in_other, in_mine_plus);
                    bool minus = mine_first ? combine(op, in_mine_minus, in_other)
                                            : combine(op, in_other, in_mine_minus);
                    if (plus != minus && !pieces_push(out, prev, cur, !plus))
                        return false;
                }
                prev = cur;
            }
        }
    }
    return true;
}

/* stitch the boundary pieces into closed contours by their endpoints:
 * the start of every piece is found through a hash table on the exact
 * coordinates (a crossing is one double pair shared by both paths) */
typedef struct { int piece; int next; } start_slot;

static unsigned long long pt_key(bpt p)
{
    union { double d; unsigned long long u; } x = { p.x }, y = { p.y };
    return x.u * 0x9E3779B97F4A7C15ull ^ (y.u + 0x632BE59BD9B4E019ull) * 0xBF58476D1CE4E5B9ull;
}

static int find_start(start_slot *table, int cap, const piece *ps, bpt p, bool *used)
{
    unsigned h = (unsigned)(pt_key(p) & (unsigned)(cap - 1));
    for (int probe = 0; probe < cap; probe++) {
        int slot = table[(h + (unsigned)probe) & (unsigned)(cap - 1)].piece;
        if (slot < 0)
            return -1;
        if (used[slot])
            continue;
        const piece *c = &ps[slot];
        bpt s = c->reverse ? c->b : c->a;
        if (s.x == p.x && s.y == p.y)
            return slot;
    }
    return -1;
}

bool fdk_path_boolean(fdk_path_op op, const fdk_path *a, const fdk_path *b,
                      fdk_fill_rule rule, fdk_path *out)
{
    if (!a || !b || !out || op < FDK_PATH_UNION || op > FDK_PATH_XOR) {
        fdk__set_error("fdk_path_boolean: bad argument");
        return false;
    }
    bpolys pa, pb;
    int na = 0, nb = 0;
    if (!bflatten(a, &pa, &na)) {
        fdk__set_error("fdk_path_boolean: out of memory");
        return false;
    }
    if (!bflatten(b, &pb, &nb)) {
        bpolys_free(&pa);
        return false;
    }
    if (na == 0 && nb == 0) {
        bpolys_free(&pa);
        bpolys_free(&pb);
        return true; /* nothing to do */
    }
    splits sa, sb;
    bool ok = splits_init(&sa, na) && splits_init(&sb, nb);
    if (ok)
        ok = find_crossings(&pa, na, &pb, nb, &sa, &sb);
    pieces ps = { NULL, 0, 0 };
    if (ok)
        ok = judge(&pa, &pb, &sa, op, rule, true, &ps) &&
             judge(&pb, &pa, &sb, op, rule, false, &ps);
    splits_free(&sa);
    splits_free(&sb);
    if (ok && ps.n > 0) {
        int n = ps.n, cap = 1;
        while (cap < 2 * n)
            cap <<= 1;
        start_slot *table = fdk__mem_alloc((size_t)cap, sizeof *table);
        bool *used = calloc((size_t)n, 1);
        fdk_path *result = fdk_path_create();
        ok = table && used && result;
        if (ok) {
            for (int i = 0; i < cap; i++)
                table[i].piece = -1;
            for (int i = 0; i < n; i++) {
                bpt s = ps.p[i].reverse ? ps.p[i].b : ps.p[i].a;
                unsigned h = (unsigned)(pt_key(s) & (unsigned)(cap - 1));
                int slot;
                for (slot = (int)h; table[slot].piece >= 0; slot = (slot + 1) & (cap - 1))
                    ;
                table[slot].piece = i;
            }
            for (int i = 0; i < n && ok; i++) {
                if (used[i])
                    continue;
                int cur = i;
                bpt start = ps.p[i].reverse ? ps.p[i].b : ps.p[i].a;
                ok = fdk_path_move_to(result, start.x, start.y);
                used[i] = true;
                bool closed = false;
                while (ok && !closed) {
                    const piece *c = &ps.p[cur];
                    bpt nxt = c->reverse ? c->a : c->b;
                    if (nxt.x == start.x && nxt.y == start.y) {
                        closed = true;
                        break;
                    }
                    ok = fdk_path_line_to(result, nxt.x, nxt.y);
                    cur = find_start(table, cap, ps.p, nxt, used);
                    if (cur < 0) {
                        ok = false; /* an open chain: the inputs were degenerate */
                        break;
                    }
                    used[cur] = true;
                }
                if (ok && closed)
                    ok = fdk_path_close(result);
            }
        }
        if (ok)
            ok = fdk__path_append(out, result);
        fdk_path_destroy(result);
        free(table);
        free(used);
    }
    free(ps.p);
    bpolys_free(&pa);
    bpolys_free(&pb);
    if (!ok) {
        if (strlen(fdk_last_error()) == 0)
            fdk__set_error("fdk_path_boolean: the pieces did not close into contours");
        return false;
    }
    return true;
}
