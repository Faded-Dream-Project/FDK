/*
 * FDK — general canvas paths.
 *
 * Explicit path objects with move/line/quadratic/cubic/close commands,
 * nonzero and even-odd fills, stroke joins (miter/round/bevel), caps
 * (butt/round/square) and dash patterns, all in canvas pixel
 * coordinates (y down).
 *
 * Fill engine: curves are flattened adaptively (the same step bound as
 * the static SVG rasterizer), then a scanline sweep samples four
 * sub-rows per pixel row, sorts the crossings and integrates the exact
 * horizontal coverage of every span — nonzero by winding sum, even-odd
 * by parity. Integer-aligned geometry renders pixel-exact, which the
 * regression tests rely on.
 *
 * Stroke engine: the stroke decomposes into positively wound closed
 * contours — one quad per segment, an inner wedge per vertex, an outer
 * join wedge (bevel/round/miter) per corner and a cap shape per open
 * end — whose nonzero union is the stroke's coverage. Dashes cut the
 * flattened polylines into runs first; a closed subpath keeps its
 * joins where the ink crosses its start vertex and a loop the dash
 * never leaves strokes as the solid ring. The decomposition is robust
 * for self-intersecting and reversing paths: every piece is simple on
 * its own and overlaps only ever add ink.
 */
#include "fdk_internal.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ limits */

#define PATH_MAX_CMD (1 << 20)    /* stored commands per path */
#define PATH_MAX_EDGES (1 << 22)  /* flattened edges per fill */
#define PATH_MAX_DASH 1024        /* dash array entries */
#define PATH_COORD_MAX 65536.0    /* like the SVG grammar */
#define PATH_FLAT_MAX 128         /* segments per curve (SVG flattener) */
#define PATH_WIDTH_MAX 4096.0

static bool coord_ok(double v)
{
    return isfinite(v) && fabs(v) <= PATH_COORD_MAX;
}

static int curve_steps(double length)
{
    int steps = (int)ceil(sqrt(4.0 * length)) + 1;
    return steps < 1 ? 1 : steps > PATH_FLAT_MAX ? PATH_FLAT_MAX : steps;
}

/* ------------------------------------------------------------------- path */

enum {
    P_MOVE,
    P_LINE,
    P_QUAD,  /* 4 doubles: cx cy x y */
    P_CUBIC, /* 6 doubles: c1x c1y c2x c2y x y */
    P_CLOSE
};

struct fdk_path {
    uint8_t *cmd;
    int cmd_n, cmd_cap;
    double *pt;
    int pt_n, pt_cap; /* doubles */
    double cx, cy; /* current point (after close: the subpath start) */
    double sx, sy; /* start of the open subpath */
    bool has_current;  /* a move (or close) set the current point */
    bool subpath_open; /* a move opened a subpath not yet closed */
};

/* make room for ncmd commands and npts doubles (atomically: on
 * failure nothing moved) */
static bool path_reserve(fdk_path *p, int ncmd, int npts)
{
    if (p->cmd_n + ncmd > p->cmd_cap) {
        int cap = p->cmd_cap ? p->cmd_cap : 32;
        while (cap < p->cmd_n + ncmd) {
            if (cap > PATH_MAX_CMD / 2) {
                cap = PATH_MAX_CMD;
                break;
            }
            cap *= 2;
        }
        if (p->cmd_n + ncmd > PATH_MAX_CMD) {
            fdk__set_error("path: command limit reached (%d)", PATH_MAX_CMD);
            return false;
        }
        uint8_t *cmd = fdk__mem_grow(p->cmd, (size_t)cap, 1);
        if (!cmd) {
            fdk__set_error("path: out of memory");
            return false;
        }
        p->cmd = cmd;
        p->cmd_cap = cap;
    }
    if (p->pt_n + npts > p->pt_cap) {
        int cap = p->pt_cap ? p->pt_cap : 64;
        while (cap < p->pt_n + npts) {
            if (cap > (int)(INT_MAX / 2)) {
                cap = p->pt_n + npts;
                break;
            }
            cap *= 2;
        }
        double *pt = fdk__mem_grow(p->pt, (size_t)cap, sizeof *p->pt);
        if (!pt) {
            fdk__set_error("path: out of memory");
            return false;
        }
        p->pt = pt;
        p->pt_cap = cap;
    }
    return true;
}

fdk_path *fdk_path_create(void)
{
    return calloc(1, sizeof(fdk_path));
}

void fdk_path_destroy(fdk_path *p)
{
    if (!p)
        return;
    free(p->cmd);
    free(p->pt);
    free(p);
}

void fdk_path_reset(fdk_path *p)
{
    if (!p)
        return;
    p->cmd_n = p->pt_n = 0;
    p->has_current = p->subpath_open = false;
    p->cx = p->cy = p->sx = p->sy = 0;
}

/* append every command of src to dst (the scene graph keeps copies of
 * the paths it is given); false, with dst unchanged, on failure */
bool fdk__path_copy(fdk_path *dst, const fdk_path *src)
{
    if (!dst || !src)
        return false;
    fdk_path *tmp = fdk_path_create();
    if (!tmp)
        return false;
    const double *pt = src->pt;
    bool ok = true;
    for (int i = 0; i < src->cmd_n && ok; i++) {
        switch (src->cmd[i]) {
        case P_MOVE:
            ok = fdk_path_move_to(tmp, pt[0], pt[1]);
            pt += 2;
            break;
        case P_LINE:
            ok = fdk_path_line_to(tmp, pt[0], pt[1]);
            pt += 2;
            break;
        case P_QUAD:
            ok = fdk_path_quadratic_to(tmp, pt[0], pt[1], pt[2], pt[3]);
            pt += 4;
            break;
        case P_CUBIC:
            ok = fdk_path_cubic_to(tmp, pt[0], pt[1], pt[2], pt[3], pt[4], pt[5]);
            pt += 6;
            break;
        case P_CLOSE:
            ok = fdk_path_close(tmp);
            break;
        default:
            ok = false;
            break;
        }
    }
    if (ok) {
        /* move the storage over */
        free(dst->cmd);
        free(dst->pt);
        *dst = *tmp;
        free(tmp);
    } else {
        fdk_path_destroy(tmp);
    }
    return ok;
}

/* a draw command on a subpath opened by a close records the implicit
 * move first, so the flatteners always see a fresh subpath (SVG keeps
 * drawing from the close point) */
static bool path_ensure_open(fdk_path *p)
{
    if (p->subpath_open)
        return true;
    if (!path_reserve(p, 1, 2))
        return false;
    p->cmd[p->cmd_n++] = P_MOVE;
    p->pt[p->pt_n++] = p->cx;
    p->pt[p->pt_n++] = p->cy;
    p->sx = p->cx;
    p->sy = p->cy;
    p->subpath_open = true;
    return true;
}

static bool point_arg(fdk_path *p, double x, double y, const char *what)
{
    (void)p;
    fdk__set_error("path: %s point (%g, %g) is not finite or within "
                   "+-%d", what, x, y, (int)PATH_COORD_MAX);
    return false;
}

bool fdk_path_move_to(fdk_path *p, double x, double y)
{
    if (!p)
        return false;
    if (!coord_ok(x) || !coord_ok(y))
        return point_arg(p, x, y, "move");
    if (!path_reserve(p, 1, 2))
        return false;
    p->cmd[p->cmd_n++] = P_MOVE;
    p->pt[p->pt_n++] = x;
    p->pt[p->pt_n++] = y;
    p->cx = p->sx = x;
    p->cy = p->sy = y;
    p->has_current = true;
    p->subpath_open = true;
    return true;
}

bool fdk_path_line_to(fdk_path *p, double x, double y)
{
    if (!p)
        return false;
    if (!coord_ok(x) || !coord_ok(y))
        return point_arg(p, x, y, "line");
    if (!p->has_current) {
        fdk__set_error("path: line before the first move");
        return false;
    }
    if (!path_ensure_open(p) || !path_reserve(p, 1, 2))
        return false;
    p->cmd[p->cmd_n++] = P_LINE;
    p->pt[p->pt_n++] = x;
    p->pt[p->pt_n++] = y;
    p->cx = x;
    p->cy = y;
    return true;
}

bool fdk_path_quadratic_to(fdk_path *p, double cx, double cy, double x,
                           double y)
{
    if (!p)
        return false;
    if (!coord_ok(cx) || !coord_ok(cy))
        return point_arg(p, cx, cy, "quadratic control");
    if (!coord_ok(x) || !coord_ok(y))
        return point_arg(p, x, y, "quadratic end");
    if (!p->has_current) {
        fdk__set_error("path: quadratic before the first move");
        return false;
    }
    if (!path_ensure_open(p) || !path_reserve(p, 1, 4))
        return false;
    p->cmd[p->cmd_n++] = P_QUAD;
    p->pt[p->pt_n++] = cx;
    p->pt[p->pt_n++] = cy;
    p->pt[p->pt_n++] = x;
    p->pt[p->pt_n++] = y;
    p->cx = x;
    p->cy = y;
    return true;
}

bool fdk_path_cubic_to(fdk_path *p, double c1x, double c1y, double c2x,
                       double c2y, double x, double y)
{
    if (!p)
        return false;
    if (!coord_ok(c1x) || !coord_ok(c1y) || !coord_ok(c2x) ||
        !coord_ok(c2y) || !coord_ok(x) || !coord_ok(y)) {
        fdk__set_error("path: cubic point is not finite or within "
                       "+-%d", (int)PATH_COORD_MAX);
        return false;
    }
    if (!p->has_current) {
        fdk__set_error("path: cubic before the first move");
        return false;
    }
    if (!path_ensure_open(p) || !path_reserve(p, 1, 6))
        return false;
    p->cmd[p->cmd_n++] = P_CUBIC;
    p->pt[p->pt_n++] = c1x;
    p->pt[p->pt_n++] = c1y;
    p->pt[p->pt_n++] = c2x;
    p->pt[p->pt_n++] = c2y;
    p->pt[p->pt_n++] = x;
    p->pt[p->pt_n++] = y;
    p->cx = x;
    p->cy = y;
    return true;
}

bool fdk_path_close(fdk_path *p)
{
    if (!p)
        return false;
    if (!p->subpath_open) {
        fdk__set_error("path: close without an open subpath");
        return false;
    }
    if (!path_reserve(p, 1, 0))
        return false;
    p->cmd[p->cmd_n++] = P_CLOSE;
    p->cx = p->sx;
    p->cy = p->sy;
    p->subpath_open = false;
    return true;
}

void fdk_path_bounds(const fdk_path *p, double *x, double *y, double *w,
                     double *h)
{
    if (x) *x = 0;
    if (y) *y = 0;
    if (w) *w = 0;
    if (h) *h = 0;
    if (!p || !x || !y || !w || !h || p->pt_n == 0)
        return;
    /* every stored double is a point that bounds the curve (control
     * points included: a curve never leaves its control hull) */
    double x0 = p->pt[0], x1 = x0;
    for (int i = 2; i < p->pt_n; i += 2) {
        if (p->pt[i] < x0) x0 = p->pt[i];
        if (p->pt[i] > x1) x1 = p->pt[i];
    }
    double y0 = p->pt[1], y1 = y0;
    for (int i = 3; i < p->pt_n; i += 2) {
        if (p->pt[i] < y0) y0 = p->pt[i];
        if (p->pt[i] > y1) y1 = p->pt[i];
    }
    *x = x0;
    *y = y0;
    *w = x1 - x0;
    *h = y1 - y0;
}

int fdk_path_command_count(const fdk_path *p)
{
    return p ? p->cmd_n : 0;
}

void fdk__path_command(const fdk_path *p, int i, int *kind, double *pt)
{
    static const uint8_t points[5] = { 2, 2, 4, 6, 0 };
    *kind = 0;
    if (!p || i < 0 || i >= p->cmd_n) {
        pt[0] = pt[1] = 0;
        return;
    }
    int at = 0;
    for (int k = 0; k < i; k++)
        at += points[p->cmd[k] < 5 ? p->cmd[k] : 4];
    *kind = p->cmd[i] < 5 ? p->cmd[i] : 4;
    int n = points[*kind];
    for (int k = 0; k < n && k < 6; k++)
        pt[k] = p->pt[at + k];
}

/* ------------------------------------------------------------- flattening */

typedef struct {
    double x0, y0, x1, y1;
} pedge;

typedef struct {
    pedge *e;
    int n, cap;
    bool overflow;
} edge_list;

static bool edges_push(edge_list *el, double x0, double y0, double x1,
                       double y1)
{
    if (y0 == y1)
        return true; /* a horizontal edge crosses no sample row */
    if (el->n == el->cap) {
        int cap = el->cap ? el->cap : 256;
        while (cap <= el->n) {
            if (cap > PATH_MAX_EDGES / 2) {
                cap = PATH_MAX_EDGES + 1;
                break;
            }
            cap *= 2;
        }
        if (el->n >= PATH_MAX_EDGES) {
            el->overflow = true;
            return false;
        }
        pedge *e = fdk__mem_grow(el->e, (size_t)cap, sizeof *el->e);
        if (!e)
            return false;
        el->e = e;
        el->cap = cap;
    }
    el->e[el->n].x0 = x0;
    el->e[el->n].y0 = y0;
    el->e[el->n].x1 = x1;
    el->e[el->n].y1 = y1;
    el->n++;
    return true;
}

/* flatten the stored commands to edges for filling. Open subpaths
 * close back to their start (a fill closes them). Returns false on
 * overflow or out-of-memory; the list may then hold partial edges and
 * the caller abandons it. */
static bool flatten_edges(const fdk_path *p, edge_list *el)
{
    const uint8_t *cmd = p->cmd;
    const double *pt = p->pt;
    int pi = 0;
    double sx = 0, sy = 0, cx = 0, cy = 0;
    bool ok = true;
    for (int i = 0; i < p->cmd_n && ok; i++) {
        switch (cmd[i]) {
        case P_MOVE:
            cx = sx = pt[pi];
            cy = sy = pt[pi + 1];
            pi += 2;
            break;
        case P_LINE:
            ok = edges_push(el, cx, cy, pt[pi], pt[pi + 1]);
            cx = pt[pi];
            cy = pt[pi + 1];
            pi += 2;
            break;
        case P_QUAD: {
            double qx = pt[pi], qy = pt[pi + 1];
            double ex = pt[pi + 2], ey = pt[pi + 3];
            pi += 4;
            double length = hypot(qx - cx, qy - cy) + hypot(ex - qx, ey - qy);
            int steps = curve_steps(length);
            double px = cx, py = cy;
            for (int j = 1; j <= steps; j++) {
                double t = (double)j / steps, u = 1 - t;
                double nx = u * u * cx + 2 * u * t * qx + t * t * ex;
                double ny = u * u * cy + 2 * u * t * qy + t * t * ey;
                if (j == steps) {
                    nx = ex;
                    ny = ey;
                }
                ok = edges_push(el, px, py, nx, ny);
                if (!ok)
                    break;
                px = nx;
                py = ny;
            }
            cx = ex;
            cy = ey;
            break;
        }
        case P_CUBIC: {
            double ax = pt[pi], ay = pt[pi + 1];
            double bx = pt[pi + 2], by = pt[pi + 3];
            double ex = pt[pi + 4], ey = pt[pi + 5];
            pi += 6;
            double length = hypot(ax - cx, ay - cy) + hypot(bx - ax, by - ay) +
                            hypot(ex - bx, ey - by);
            int steps = curve_steps(length);
            double px = cx, py = cy;
            for (int j = 1; j <= steps; j++) {
                double t = (double)j / steps, u = 1 - t;
                double abx = u * cx + t * ax, aby = u * cy + t * ay;
                double bcx = u * ax + t * bx, bcy = u * ay + t * by;
                double cdx = u * bx + t * ex, cdy = u * by + t * ey;
                double dxx = u * abx + t * bcx, dyy = u * aby + t * bcy;
                double nx = u * dxx + t * (u * bcx + t * cdx);
                double ny = u * dyy + t * (u * bcy + t * cdy);
                if (j == steps) {
                    nx = ex;
                    ny = ey;
                }
                ok = edges_push(el, px, py, nx, ny);
                if (!ok)
                    break;
                px = nx;
                py = ny;
            }
            cx = ex;
            cy = ey;
            break;
        }
        case P_CLOSE:
            ok = edges_push(el, cx, cy, sx, sy);
            cx = sx;
            cy = sy;
            break;
        }
    }
    /* a trailing open subpath closes implicitly */
    if (ok && p->cmd_n && p->cmd[p->cmd_n - 1] != P_CLOSE)
        ok = edges_push(el, cx, cy, sx, sy);
    return ok && !el->overflow;
}

/* ------------------------------------------------------------------- fill */

typedef struct {
    double x;
    int dir;
} pcross;

/* The scanline core of the fill. `area` (x, y, w, h in device pixels,
 * NULL for the whole clip) narrows the band. With `alpha` set nothing
 * is blended: the coverage of every pixel of `area` is stored there as
 * 0..255 instead (outside the clip it stays 0). Returns true when any
 * pixel received coverage. */
static bool fill_core(fdk_canvas *cv, const fdk_path *p, fdk_fill_rule rule,
                      fdk_color color, const int area[4], uint8_t *alpha)
{
    int left = cv->clip_x, top = cv->clip_y, w = cv->clip_w, h = cv->clip_h;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (left + w > cv->w) w = cv->w - left;
    if (top + h > cv->h) h = cv->h - top;
    if (area) {
        int ax1 = area[0] + area[2], ay1 = area[1] + area[3];
        if (area[0] > left) left = area[0];
        if (area[1] > top) top = area[1];
        if (ax1 < left + w) w = ax1 - left;
        if (ay1 < top + h) h = ay1 - top;
    }
    if (w <= 0 || h <= 0)
        return false;
    double bx, by, bw, bh;
    fdk_path_bounds(p, &bx, &by, &bw, &bh);

    /* intersect the clip with the path bounds plus one AA fringe row */
    int col0 = (int)floor(bx) - 1, row0 = (int)floor(by) - 1;
    int col1 = (int)ceil(bx + bw) + 1, row1 = (int)ceil(by + bh) + 1;
    if (col0 < left) col0 = left;
    if (row0 < top) row0 = top;
    if (col1 > left + w) col1 = left + w;
    if (row1 > top + h) row1 = top + h;
    if (col1 <= col0 || row1 <= row0)
        return false;

    edge_list el = { NULL, 0, 0, false };
    if (!flatten_edges(p, &el)) {
        int overflow = el.overflow;
        free(el.e);
        if (overflow)
            fdk__set_error("canvas_fill_path: path too complex (%d edges)",
                           PATH_MAX_EDGES);
        else
            fdk__set_error("canvas_fill_path: out of memory");
        return false;
    }
    if (el.n == 0) {
        free(el.e);
        return false;
    }

    pcross *cross = fdk__mem_alloc((size_t)el.n, sizeof *cross);
    double *cover = fdk__mem_alloc((size_t)(col1 - col0), sizeof *cover);
    if (!cross || !cover) {
        free(el.e);
        free(cross);
        free(cover);
        fdk__set_error("canvas_fill_path: out of memory");
        return false;
    }

    uint32_t ca = fdk_color_a(color);
    uint32_t cr = fdk_color_r(color), cg = fdk_color_g(color),
             cb = fdk_color_b(color);
    size_t stride = cv->stride / 4;
    bool any = false;
    bool skip = fdk__skips_transparent(cv);
    bool compositing = fdk__compositing(cv); /* one call per fill, not per pixel */

    /* The active edge table: the edges in the order their first sample
     * line comes up (counted into buckets of sample lines, one sample
     * line per quarter pixel), from which they join the active list as
     * the lines advance and leave it once a line has passed their lower
     * end. A line examines its active edges only; the crossings, their
     * sort and the spans are as before (the spans do not depend on the
     * order of crossings of equal x). */
    int lines = (row1 - row0) * 4;
    int *bucket = fdk__mem_alloc((size_t)lines + 1, sizeof *bucket);
    int *order = fdk__mem_alloc((size_t)el.n, sizeof *order);
    int *active = fdk__mem_alloc((size_t)el.n, sizeof *active);
    int *park = fdk__mem_alloc((size_t)el.n, sizeof *park);
    if (!bucket || !order || !active || !park) {
        free(el.e);
        free(cross);
        free(cover);
        free(bucket);
        free(order);
        free(active);
        free(park);
        fdk__set_error("canvas_fill_path: out of memory");
        return false;
    }
    memset(bucket, 0, ((size_t)lines + 1) * sizeof *bucket);
    for (int i = 0; i < el.n; i++) {
        const pedge *e = &el.e[i];
        double ymin = e->y0 < e->y1 ? e->y0 : e->y1;
        /* the first line that may reach the edge, rounded down: a line
         * too early finds the edge inactive */
        double first = floor((ymin - row0) * 4.0);
        bucket[first <= 0 ? 0 : first >= lines ? lines : (int)first]++;
    }
    for (int i = 1; i <= lines; i++)
        bucket[i] += bucket[i - 1];
    {
        /* bucket[s] is now the end of bucket s; fill from the ends */
        int *fill = fdk__mem_alloc((size_t)lines + 1, sizeof *fill);
        if (!fill) {
            free(el.e);
            free(cross);
            free(cover);
            free(bucket);
            free(order);
            free(active);
            free(park);
            fdk__set_error("canvas_fill_path: out of memory");
            return false;
        }
        memcpy(fill, bucket, ((size_t)lines + 1) * sizeof *fill);
        for (int i = 0; i < el.n; i++) {
            const pedge *e = &el.e[i];
            double ymin = e->y0 < e->y1 ? e->y0 : e->y1;
            double first = floor((ymin - row0) * 4.0);
            order[--fill[first <= 0 ? 0 : first >= lines ? lines : (int)first]] = i;
        }
        free(fill);
    }
    /* The active list stays sorted by the crossing of the line before:
     * edges come and go, their crossings move a little, and an insertion
     * sort puts the line's crossings in order in a few moves. */
    int na = 0;
    for (int s = 0; s < lines; s++) {
        int y = row0 + s / 4, sample = s % 4;
        if (sample == 0)
            memset(cover, 0, (size_t)(col1 - col0) * sizeof *cover);
        double sy = y + (sample + 0.5) / 4.0;
        /* the edges that cross this line, in the order of the line
         * before; those that start on a later line wait behind them */
        int n = 0, waiting = 0;
        for (int k = 0; k < na; k++) {
            int index = active[k];
            const pedge *e = &el.e[index];
            double ymax = e->y0 > e->y1 ? e->y0 : e->y1;
            if (ymax <= sy)
                continue;
            double ymin = e->y0 < e->y1 ? e->y0 : e->y1;
            if (ymin > sy) {
                park[waiting++] = index;
                continue;
            }
            active[n] = index;
            n++;
        }
        int from = s ? bucket[s - 1] : 0;
        for (int i = from; i < bucket[s]; i++) {
            int index = order[i];
            const pedge *e = &el.e[index];
            double ymax = e->y0 > e->y1 ? e->y0 : e->y1;
            if (ymax <= sy)
                continue; /* ended above the band */
            double ymin = e->y0 < e->y1 ? e->y0 : e->y1;
            if (ymin > sy) {
                park[waiting++] = index;
                continue;
            }
            active[n] = index;
            n++;
        }
        /* the parked edges follow the sorted crossings */
        for (int k = 0; k < waiting; k++)
            active[n + k] = park[k];
        /* the crossings of the line's edges, in the order of the line
         * before (the parked ones have none) */
        for (int k = 0; k < n; k++) {
            const pedge *e = &el.e[active[k]];
            double t = (sy - e->y0) / (e->y1 - e->y0);
            cross[k].x = e->x0 + t * (e->x1 - e->x0);
            cross[k].dir = e->y1 > e->y0 ? 1 : -1;
        }
        na = n + waiting;
        for (int i = 1; i < n; i++) {
            pcross c = cross[i];
            int a = active[i], j = i - 1;
            while (j >= 0 && cross[j].x > c.x) {
                cross[j + 1] = cross[j];
                active[j + 1] = active[j];
                j--;
            }
            cross[j + 1] = c;
            active[j + 1] = a;
        }
        int winding = 0;
        for (int i = 0; i + 1 < n; i++) {
            winding += cross[i].dir;
            bool inside = rule == FDK_FILL_NONZERO ? winding != 0
                                                   : (winding & 1) != 0;
            if (!inside)
                continue;
            double a = cross[i].x, b = cross[i + 1].x;
            if (b <= a)
                continue;
            if (a < col0) a = col0;
            if (b > col1) b = col1;
            int ja = (int)floor(a), jb = (int)ceil(b);
            if (jb > col1)
                jb = col1;
            if (ja >= jb)
                continue;
            /* the pixels the span covers wholly take a quarter each; the
             * first and the last take their covered part */
            for (int j = ja + 1; j + 1 < jb; j++)
                cover[j - col0] += 0.25;
            for (int e = 0; e < 2; e++) {
                int j = e ? jb - 1 : ja;
                if (e && j == ja)
                    break; /* a span of one pixel */
                double lo = j > a ? j : a;
                double hi = j + 1 < b ? j + 1 : b;
                if (hi > lo)
                    cover[j - col0] += (hi - lo) * 0.25;
            }
        }
        if (sample != 3)
            continue;
        if (alpha) {
            uint8_t *line = alpha + (size_t)(y - area[1]) * area[2];
            for (int x = col0; x < col1; x++) {
                double c = cover[x - col0];
                if (c <= 0)
                    continue;
                line[x - area[0]] = c >= 1 ? 255 : (uint8_t)lround(c * 255.0);
                any = true;
            }
            continue;
        }
        fdk_color *line = cv->pixels + (size_t)y * stride;
        for (int x = col0; x < col1; x++) {
            double c = cover[x - col0];
            if (c <= 0)
                continue;
            if (c > 1)
                c = 1;
            unsigned alpha = (unsigned)lround((double)ca * c);
            if (!alpha && skip)
                continue;
            line[x] = alpha == 255 && !compositing
                          ? color
                          : fdk__composite_pixel(cv, line[x],
                                                 FDK_RGBA(cr, cg, cb, alpha));
            any = true;
        }
    }
    free(bucket);
    free(order);
    free(active);
    free(park);
    free(el.e);
    free(cross);
    free(cover);
    if (any && !alpha)
        fdk__canvas_damage(cv, col0, row0, col1 - col0, row1 - row0);
    return any;
}

/* a device-space copy of `p` under matrix `m` (affine maps carry
 * lines, quadratics and cubics over exactly); false on allocation
 * failure or a non-finite result */
static bool path_transformed_copy(const fdk_path *p, const fdk_matrix *m,
                                  fdk_path *out)
{
    if (!path_reserve(out, p->cmd_n, p->pt_n))
        return false;
    memcpy(out->cmd, p->cmd, (size_t)p->cmd_n);
    for (int i = 0; i + 1 < p->pt_n; i += 2) {
        double x = p->pt[i], y = p->pt[i + 1];
        double nx = m->a * x + m->c * y + m->e;
        double ny = m->b * x + m->d * y + m->f;
        if (!isfinite(nx) || !isfinite(ny)) {
            fdk__set_error("path transform: result is not finite");
            return false;
        }
        out->pt[i] = nx;
        out->pt[i + 1] = ny;
    }
    out->cmd_n = p->cmd_n;
    out->pt_n = p->pt_n;
    return true;
}

/* fill or measure `p` under the canvas transform: the coverage of the
 * transformed path is blended with `color`, or stored in `alpha` for
 * the device rectangle `area` (see fill_core) */
static bool fill_under_ctm(fdk_canvas *cv, const fdk_path *p, fdk_fill_rule rule,
                           fdk_color color, const int area[4], uint8_t *alpha)
{
    if (fdk__ctm_identity(cv))
        return fill_core(cv, p, rule, color, area, alpha);
    fdk_path *copy = fdk_path_create();
    if (!copy) {
        fdk__set_error("canvas_fill_path: out of memory");
        return false;
    }
    bool ok = path_transformed_copy(p, &cv->ctm, copy);
    bool any = ok && fill_core(cv, copy, rule, color, area, alpha);
    fdk_path_destroy(copy);
    return any;
}

bool fdk__path_alpha(fdk_canvas *cv, const fdk_path *p, fdk_fill_rule rule,
                     const int area[4], uint8_t *alpha)
{
    if (!cv || !cv->pixels || !p || p->cmd_n == 0 || !area || !alpha ||
        area[2] <= 0 || area[3] <= 0 ||
        (rule != FDK_FILL_NONZERO && rule != FDK_FILL_EVEN_ODD))
        return false;
    return fill_under_ctm(cv, p, rule, 0xffffffff, area, alpha);
}

void fdk_canvas_fill_path(fdk_canvas *cv, const fdk_path *p, fdk_fill_rule rule,
                          fdk_color color)
{
    (void)fdk__record_path(cv, FDK_REC_FILL_PATH, p, rule, NULL, color);
    if (!cv || !cv->pixels || !p || p->cmd_n == 0 ||
        (rule != FDK_FILL_NONZERO && rule != FDK_FILL_EVEN_ODD))
        return;
    /* nothing drawn keeps the backdrop only under some operators */
    if (fdk_color_a(color) == 0 && fdk__skips_transparent(cv))
        return;
    fill_under_ctm(cv, p, rule, color, NULL, NULL);
}

bool fdk_path_transform(fdk_path *p, fdk_matrix m)
{
    if (!p) {
        fdk__set_error("path transform: path is NULL");
        return false;
    }
    if (!fdk__matrix_finite(&m)) {
        fdk__set_error("path transform: matrix is not finite");
        return false;
    }
    fdk_path *tmp = p->pt_n ? fdk_path_create() : NULL;
    if (p->pt_n && !tmp) {
        fdk__set_error("path transform: out of memory");
        return false;
    }
    bool ok = !p->pt_n || path_transformed_copy(p, &m, tmp);
    if (ok && tmp) {
        memcpy(p->pt, tmp->pt, (size_t)p->pt_n * sizeof *p->pt);
        double x = p->cx, y = p->cy;
        fdk__matrix_map(&m, &x, &y);
        p->cx = x;
        p->cy = y;
        x = p->sx;
        y = p->sy;
        fdk__matrix_map(&m, &x, &y);
        p->sx = x;
        p->sy = y;
    }
    fdk_path_destroy(tmp);
    return ok;
}

/* -------------------------------------------------------------- stroking */
static bool raw_append(fdk_path *p, uint8_t cmd, const double *pt, int npts);

typedef struct {
    double x, y;
} v2;

typedef struct {
    v2 *v;
    int n, cap;
    bool closed; /* the source subpath was closed */
    bool drawn;  /* it had draw commands (dot-eligible) */
} polyline;

typedef struct {
    polyline *pl;
    int n, cap;
    bool oom;
} poly_list;

static bool poly_push_new(poly_list *list, bool drawn)
{
    if (list->n == list->cap) {
        int cap = list->cap ? list->cap * 2 : 16;
        if (cap < 0 || cap > PATH_MAX_CMD) {
            list->oom = true;
            return false;
        }
        polyline *pl = fdk__mem_grow(list->pl, (size_t)cap, sizeof *pl);
        if (!pl) {
            list->oom = true;
            return false;
        }
        list->pl = pl;
        list->cap = cap;
    }
    polyline *p = &list->pl[list->n++];
    p->v = NULL;
    p->n = p->cap = 0;
    p->closed = false;
    p->drawn = drawn;
    return true;
}

static bool poly_add(polyline *p, double x, double y)
{
    if (p->n == p->cap) {
        int cap = p->cap ? p->cap * 2 : 8;
        if (cap < 0)
            return false;
        v2 *v = fdk__mem_grow(p->v, (size_t)cap, sizeof *v);
        if (!v)
            return false;
        p->v = v;
        p->cap = cap;
    }
    p->v[p->n].x = x;
    p->v[p->n].y = y;
    p->n++;
    return true;
}

static void poly_list_free(poly_list *list)
{
    for (int i = 0; i < list->n; i++)
        free(list->pl[i].v);
    free(list->pl);
}

/* Flatten to polylines: one per subpath, zero-length segments dropped,
 * a close recorded as a flag (the closing segment is appended). A
 * subpath that only moved is drawn == false; a subpath whose every
 * segment had zero length keeps a single point and drawn == true (a
 * dot with a round cap, like SVG). */
static bool flatten_polylines(const fdk_path *p, poly_list *out)
{
    const uint8_t *cmd = p->cmd;
    const double *pt = p->pt;
    int pi = 0;
    polyline *cur = NULL;
    double resume_x = 0, resume_y = 0;
    bool ok = true;
    for (int i = 0; i < p->cmd_n && ok; i++) {
        switch (cmd[i]) {
        case P_MOVE:
            if (!poly_push_new(out, false)) {
                ok = false;
                break;
            }
            cur = &out->pl[out->n - 1];
            ok = poly_add(cur, pt[pi], pt[pi + 1]);
            resume_x = pt[pi];
            resume_y = pt[pi + 1];
            pi += 2;
            break;
        case P_CLOSE:
            if (cur && cur->n > 0) {
                cur->closed = true;
                v2 s = cur->v[0];
                v2 e = cur->v[cur->n - 1];
                if (s.x != e.x || s.y != e.y)
                    ok = poly_add(cur, s.x, s.y);
                resume_x = s.x;
                resume_y = s.y;
            }
            cur = NULL;
            break;
        default: {
            if (!cur) { /* the implicit subpath after a close */
                if (!poly_push_new(out, true)) {
                    ok = false;
                    break;
                }
                cur = &out->pl[out->n - 1];
                if (!poly_add(cur, resume_x, resume_y)) {
                    ok = false;
                    break;
                }
            }
            /* every draw command marks the subpath as drawn: a
             * zero-length segment still renders a dot under a round
             * cap (SVG 2), while a bare move renders nothing */
            cur->drawn = true;
            double ex, ey;
            if (cmd[i] == P_LINE) {
                ex = pt[pi];
                ey = pt[pi + 1];
                pi += 2;
                v2 last = cur->v[cur->n - 1];
                if (last.x != ex || last.y != ey)
                    ok = poly_add(cur, ex, ey);
            } else {
                double qx = pt[pi], qy = pt[pi + 1];
                double bx = 0, by = 0, ex2 = 0, ey2 = 0;
                bool cubic = cmd[i] == P_CUBIC;
                if (cubic) {
                    bx = pt[pi + 2];
                    by = pt[pi + 3];
                    ex2 = pt[pi + 4];
                    ey2 = pt[pi + 5];
                    pi += 6;
                } else {
                    ex2 = pt[pi + 2];
                    ey2 = pt[pi + 3];
                    pi += 4;
                }
                v2 last = cur->v[cur->n - 1];
                double length = cubic
                    ? hypot(qx - last.x, qy - last.y) +
                          hypot(bx - qx, by - qy) +
                          hypot(ex2 - bx, ey2 - by)
                    : hypot(qx - last.x, qy - last.y) +
                          hypot(ex2 - qx, ey2 - qy);
                int steps = curve_steps(length);
                double px = last.x, py = last.y;
                for (int j = 1; j <= steps; j++) {
                    double t = (double)j / steps, u = 1 - t;
                    double nx, ny;
                    if (cubic) {
                        double abx = u * last.x + t * qx,
                               aby = u * last.y + t * qy;
                        double bcx = u * qx + t * bx, bcy = u * qy + t * by;
                        double cdx = u * bx + t * ex2, cdy = u * by + t * ey2;
                        double dxx = u * abx + t * bcx,
                               dyy = u * aby + t * bcy;
                        nx = u * dxx + t * (u * bcx + t * cdx);
                        ny = u * dyy + t * (u * bcy + t * cdy);
                    } else {
                        nx = u * u * last.x + 2 * u * t * qx + t * t * ex2;
                        ny = u * u * last.y + 2 * u * t * qy + t * t * ey2;
                    }
                    if (j == steps) {
                        nx = ex2;
                        ny = ey2;
                    }
                    if (nx != px || ny != py) {
                        if (!poly_add(cur, nx, ny)) {
                            ok = false;
                            break;
                        }
                    }
                    px = nx;
                    py = ny;
                }
            }
            break;
        }
        }
    }
    return ok && !out->oom;
}

/* ---- dashes ---- */

typedef struct {
    v2 *v;
    int n, cap;
    bool dot;    /* zero length: renders only with a round cap */
    bool closed; /* a solid (undashed) closed subpath */
} run_t;

typedef struct {
    run_t *r;
    int n, cap;
    bool oom;
} run_list;

static bool run_new(run_list *list)
{
    if (list->n == list->cap) {
        int cap = list->cap ? list->cap * 2 : 16;
        if (cap < 0 || cap > PATH_MAX_CMD) {
            list->oom = true;
            return false;
        }
        run_t *r = fdk__mem_grow(list->r, (size_t)cap, sizeof *r);
        if (!r) {
            list->oom = true;
            return false;
        }
        list->r = r;
        list->cap = cap;
    }
    run_t *r = &list->r[list->n++];
    r->v = NULL;
    r->n = r->cap = 0;
    r->dot = r->closed = false;
    return true;
}

static bool run_add(run_t *r, double x, double y)
{
    if (r->n == r->cap) {
        int cap = r->cap ? r->cap * 2 : 8;
        if (cap < 0)
            return false;
        v2 *v = fdk__mem_grow(r->v, (size_t)cap, sizeof *v);
        if (!v)
            return false;
        r->v = v;
        r->cap = cap;
    }
    r->v[r->n].x = x;
    r->v[r->n].y = y;
    r->n++;
    return true;
}

bool fdk__path_append(fdk_path *dst, const fdk_path *src)
{
    if (!dst || !src)
        return false;
    const double *pt = src->pt;
    static const int npts[] = { 2, 2, 4, 6, 0 };
    for (int i = 0; i < src->cmd_n; i++) {
        uint8_t cmd = src->cmd[i];
        if (cmd > P_CLOSE)
            return false;
        if (!raw_append(dst, cmd, pt, npts[cmd]))
            return false;
        pt += npts[cmd];
    }
    if (src->cmd_n) { /* the current point follows the source */
        dst->cx = src->cx;
        dst->cy = src->cy;
        dst->sx = src->sx;
        dst->sy = src->sy;
        dst->has_current = src->has_current;
        dst->subpath_open = src->subpath_open;
    }
    return true;
}

bool fdk__path_flatten(const fdk_path *p, fdk__polyline_fn fn, void *user)
{
    poly_list list = { NULL, 0, 0, false };
    if (!flatten_polylines(p, &list)) {
        poly_list_free(&list);
        fdk__set_error("path: out of memory");
        return false;
    }
    bool ok = true;
    for (int i = 0; i < list.n && ok; i++) {
        const polyline *pl = &list.pl[i];
        if (pl->n > 0 && !fn(user, pl->n, &pl->v[0].x, pl->closed))
            break;
    }
    poly_list_free(&list);
    return ok;
}

static void run_list_free(run_list *list)
{
    for (int i = 0; i < list->n; i++)
        free(list->r[i].v);
    free(list->r);
}

/* the run being stitched along the walk, or -1 while a gap runs */
typedef struct {
    run_list *out;
    int index;
} run_stitch;

static bool stitch_on(run_stitch *st, double x, double y)
{
    if (st->index < 0) {
        if (!run_new(st->out))
            return false;
        st->index = st->out->n - 1;
    }
    return run_add(&st->out->r[st->index], x, y);
}

static void stitch_off(run_stitch *st)
{
    st->index = -1;
}

/* leave the exhausted entry k and walk to the next nonzero one. A
 * zero-length on-entry met without an open run is a dot at (px, py)
 * (SVG renders zero-length dashes as dots under a round cap); one met
 * while a run is open just continues that dash. */
static bool dash_advance(int *k, double *rem, bool *on, const double *pat,
                         int npat, double px, double py, run_stitch *st)
{
    *k = (*k + 1) % npat;
    while (pat[*k] == 0) {
        if ((*k % 2) == 0 && st->index < 0) {
            if (!run_new(st->out))
                return false;
            run_t *r = &st->out->r[st->out->n - 1];
            r->dot = true;
            if (!run_add(r, px, py))
                return false;
        }
        *k = (*k + 1) % npat;
    }
    *rem = pat[*k];
    *on = (*k % 2) == 0;
    if (*on) {
        if (st->index < 0)
            return stitch_on(st, px, py);
    } else {
        stitch_off(st);
    }
    return true;
}

/* cut one polyline into dash runs. `pat` is the effective pattern (an
 * odd count already duplicated) and `phase` the position within the
 * cycle where the subpath starts.
 *
 * A closed subpath (the ring form repeats its start vertex at the end)
 * has no caps of its own: the dash walk keeps the seam in mind, so a
 * loop the dash never leaves strokes as a ring and ink that crosses the
 * start vertex continues through it. Only real gaps get caps. */
static bool dash_polyline(const polyline *pl, const double *pat, int npat,
                          double phase, run_list *out)
{
    if (pl->n < 2) {
        /* a zero-length subpath: an open one is a round-cap dot, a
         * closed one draws nothing, like the solid stroke */
        if (pl->n == 1 && pl->drawn && !pl->closed) {
            if (!run_new(out))
                return false;
            run_t *r = &out->r[out->n - 1];
            r->dot = true;
            return run_add(r, pl->v[0].x, pl->v[0].y);
        }
        return true;
    }
    /* walk into the pattern to the entry holding `phase`. A zero-length
     * on-entry is a dot at the start point only when the phase begins
     * exactly there; one the phase has already passed lies before the
     * subpath and draws nothing. */
    int k = 0;
    double pos = phase;
    run_stitch st = { out, -1 };
    while (pos >= pat[k] - 1e-9) {
        pos -= pat[k];
        if (pat[k] == 0 && (k % 2) == 0 && pos <= 1e-9) {
            if (!run_new(out))
                return false;
            run_t *r = &out->r[out->n - 1];
            r->dot = true;
            if (!run_add(r, pl->v[0].x, pl->v[0].y))
                return false;
        }
        k = (k + 1) % npat;
    }
    bool on = (k % 2) == 0;
    double rem = pat[k] - pos;
    int first = -1; /* the run opened at the start vertex */
    if (on) {
        if (!stitch_on(&st, pl->v[0].x, pl->v[0].y))
            return false;
        first = st.index;
    }
    /* the run whose last point is the closing vertex of a ring */
    int seam = -1;
    int last = pl->n - 1;
    for (int i = 1; i < pl->n; i++) {
        double ax = pl->v[i - 1].x, ay = pl->v[i - 1].y;
        double bx = pl->v[i].x, by = pl->v[i].y;
        double len = hypot(bx - ax, by - ay);
        double walked = 0;
        while (walked < len - 1e-12) {
            bool to_end = rem >= len - walked;
            double avail = to_end ? len - walked : rem;
            if (on) {
                double x = bx, y = by; /* the exact segment end */
                if (!to_end) {
                    double t = (walked + avail) / len;
                    x = ax + (bx - ax) * t;
                    y = ay + (by - ay) * t;
                }
                if (!stitch_on(&st, x, y))
                    return false;
                if (to_end && i == last)
                    seam = st.index;
            }
            walked += avail;
            rem -= avail;
            if (rem <= 1e-12) {
                double px, py;
                if (walked >= len - 1e-12) {
                    px = bx;
                    py = by;
                } else {
                    double t = walked / len;
                    px = ax + (bx - ax) * t;
                    py = ay + (by - ay) * t;
                }
                if (!dash_advance(&k, &rem, &on, pat, npat, px, py, &st))
                    return false;
                if (i == last && walked >= len - 1e-12 && st.index >= 0)
                    seam = st.index; /* ink continues past the seam */
            }
        }
    }
    stitch_off(&st);
    if (pl->closed && first >= 0 && seam >= 0) {
        if (seam == first) {
            /* one run from the start vertex around to it: a ring */
            out->r[seam].closed = true;
        } else {
            /* the ink reaching the seam continues into the ink leaving
             * it: join the two runs and drop the start cap */
            run_t *a = &out->r[seam], *b = &out->r[first];
            for (int i = 1; i < b->n; i++)
                if (!run_add(a, b->v[i].x, b->v[i].y))
                    return false;
            free(b->v);
            memmove(out->r + first, out->r + first + 1,
                    (size_t)(out->n - first - 1) * sizeof *out->r);
            out->n--;
        }
    }
    return true;
}

/* ---------------------------------------------------- stroke geometry ---- */

/* Stroke geometry appends through raw commands: the emitted points
 * stay within the input bounds plus half the stroke width times the
 * miter limit, which for a path built at the coordinate limit can
 * exceed the public +-65536 range. The raw append skips only the range
 * check — never the caps or the allocation. */
static bool raw_append(fdk_path *p, uint8_t cmd, const double *pt, int npts)
{
    if (!path_reserve(p, 1, npts))
        return false;
    p->cmd[p->cmd_n++] = cmd;
    for (int i = 0; i < npts; i++)
        p->pt[p->pt_n++] = pt[i];
    return true;
}

typedef struct {
    fdk_path *out;
    v2 *buf;
    int n, cap;
} stroke_ctx;

static bool ctx_add(stroke_ctx *c, double x, double y)
{
    if (c->n == c->cap) {
        int cap = c->cap ? c->cap * 2 : 32;
        v2 *b = fdk__mem_grow(c->buf, (size_t)cap, sizeof *b);
        if (!b)
            return false;
        c->buf = b;
        c->cap = cap;
    }
    c->buf[c->n].x = x;
    c->buf[c->n].y = y;
    c->n++;
    return true;
}

/* append samples of the arc from a0 to a1 (exclusive of a0) around
 * (cx, cy); every quarter turn gets at least four points */
static bool ctx_arc(stroke_ctx *c, double cx, double cy, double r,
                    double a0, double a1)
{
    double span = a1 - a0;
    int steps = (int)ceil(fabs(span) * (4.0 / M_PI));
    if (steps < 2)
        steps = 2;
    for (int i = 1; i <= steps; i++) {
        double a = a0 + span * (double)i / steps;
        if (!ctx_add(c, cx + r * cos(a), cy + r * sin(a)))
            return false;
    }
    return true;
}

/* emit the scratch polygon as one closed contour, wound positively so
 * every piece of the stroke unions under the nonzero rule */
static bool ctx_emit(stroke_ctx *c)
{
    int n = c->n;
    c->n = 0;
    if (n < 3)
        return true;
    double area2 = 0;
    for (int i = 0; i < n; i++) {
        const v2 *a = &c->buf[i];
        const v2 *b = &c->buf[(i + 1) % n];
        area2 += a->x * b->y - b->x * a->y;
    }
    if (area2 == 0) /* collinear: zero coverage */
        return true;
    bool ok;
    double p0[2] = { c->buf[0].x, c->buf[0].y };
    ok = raw_append(c->out, P_MOVE, p0, 2);
    if (!ok)
        return false;
    if (area2 > 0) {
        for (int i = 1; i < n && ok; i++) {
            double p[2] = { c->buf[i].x, c->buf[i].y };
            ok = raw_append(c->out, P_LINE, p, 2);
        }
    } else {
        for (int i = n - 1; i >= 1 && ok; i--) {
            double p[2] = { c->buf[i].x, c->buf[i].y };
            ok = raw_append(c->out, P_LINE, p, 2);
        }
    }
    if (ok)
        ok = raw_append(c->out, P_CLOSE, NULL, 0);
    return ok;
}

/* left normal of a unit direction in y-down coordinates: heading east
 * (1,0) gives north (0,-1) — the left side of travel */
static v2 left_normal(v2 d)
{
    return (v2){ d.y, -d.x };
}

static bool emit_segment_quad(stroke_ctx *c, v2 a, v2 b, v2 d, double h)
{
    v2 n = left_normal(d);
    v2 a1 = { a.x + h * n.x, a.y + h * n.y };
    v2 a2 = { b.x + h * n.x, b.y + h * n.y };
    v2 b2 = { b.x - h * n.x, b.y - h * n.y };
    v2 b1 = { a.x - h * n.x, a.y - h * n.y };
    return ctx_add(c, a1.x, a1.y) && ctx_add(c, a2.x, a2.y) &&
           ctx_add(c, b2.x, b2.y) && ctx_add(c, b1.x, b1.y) && ctx_emit(c);
}

/* the wedge between the two segment quads on the side the turn bends
 * toward; without it a sharp bend leaves a sliver gap */
static bool emit_inner_wedge(stroke_ctx *c, v2 v, v2 n1, v2 n2, double h,
                             bool inner_left)
{
    v2 i1, i2;
    if (inner_left) {
        i1.x = v.x + h * n1.x;
        i1.y = v.y + h * n1.y;
        i2.x = v.x + h * n2.x;
        i2.y = v.y + h * n2.y;
    } else {
        i1.x = v.x - h * n1.x;
        i1.y = v.y - h * n1.y;
        i2.x = v.x - h * n2.x;
        i2.y = v.y - h * n2.y;
    }
    return ctx_add(c, v.x, v.y) && ctx_add(c, i1.x, i1.y) &&
           ctx_add(c, i2.x, i2.y) && ctx_emit(c);
}

static bool emit_round_disc(stroke_ctx *c, v2 v, double r)
{
    for (int i = 0; i < 16; i++) {
        double a = (double)i / 16.0 * 6.283185307179586;
        if (!ctx_add(c, v.x + r * cos(a), v.y + r * sin(a)))
            return false;
    }
    return ctx_emit(c);
}

/* the join on the outer side of a corner between unit directions d1
 * and d2. o1/o2 are the outer offset corners of the segments. */
static bool emit_outer_join(stroke_ctx *c, v2 v, v2 d1, v2 d2, v2 o1, v2 o2,
                            double h, fdk_stroke_join join, double miter_limit)
{
    if (join == FDK_JOIN_ROUND)
        return emit_round_disc(c, v, h);
    if (join == FDK_JOIN_BEVEL)
        return ctx_add(c, o1.x, o1.y) && ctx_add(c, o2.x, o2.y) &&
               ctx_add(c, v.x, v.y) && ctx_emit(c);
    /* miter: intersect the two outer offset lines; fall back to a
     * bevel when the tip passes the miter limit */
    double cross = d1.x * d2.y - d1.y * d2.x;
    if (fabs(cross) < 1e-12)
        return ctx_add(c, o1.x, o1.y) && ctx_add(c, o2.x, o2.y) &&
               ctx_add(c, v.x, v.y) && ctx_emit(c);
    v2 w = { o2.x - o1.x, o2.y - o1.y };
    double t = (w.x * d2.y - w.y * d2.x) / cross;
    v2 m = { o1.x + t * d1.x, o1.y + t * d1.y };
    if (hypot(m.x - v.x, m.y - v.y) > miter_limit * h + 1e-9)
        return ctx_add(c, o1.x, o1.y) && ctx_add(c, o2.x, o2.y) &&
               ctx_add(c, v.x, v.y) && ctx_emit(c);
    return ctx_add(c, o1.x, o1.y) && ctx_add(c, m.x, m.y) &&
           ctx_add(c, o2.x, o2.y) && ctx_add(c, v.x, v.y) && ctx_emit(c);
}

/* a cap at v facing along `face` (the direction pointing AWAY from
 * the stroke body: -d at the start of an open run, +d at the end) */
static bool emit_cap(stroke_ctx *c, v2 v, v2 face, double h,
                     fdk_stroke_cap cap)
{
    if (cap == FDK_CAP_BUTT)
        return true; /* the segment quad's flat end is the butt cap */
    v2 n = left_normal(face);
    v2 a = { v.x + h * n.x, v.y + h * n.y };
    v2 b = { v.x - h * n.x, v.y - h * n.y };
    if (cap == FDK_CAP_SQUARE) {
        v2 a2 = { a.x + h * face.x, a.y + h * face.y };
        v2 b2 = { b.x + h * face.x, b.y + h * face.y };
        return ctx_add(c, a.x, a.y) && ctx_add(c, b.x, b.y) &&
               ctx_add(c, b2.x, b2.y) && ctx_add(c, a2.x, a2.y) && ctx_emit(c);
    }
    /* round: the half-disc bulging along +face */
    double a0 = atan2(a.y - v.y, a.x - v.x);
    double quarter = atan2(face.y, face.x) - a0;
    while (quarter > M_PI)
        quarter -= 2 * M_PI;
    while (quarter < -M_PI)
        quarter += 2 * M_PI;
    while (quarter > M_PI / 2)
        quarter -= 2 * M_PI;
    while (quarter < -M_PI / 2)
        quarter += 2 * M_PI;
    return ctx_add(c, a.x, a.y) &&
           ctx_arc(c, v.x, v.y, h, a0, a0 + 2 * quarter) &&
           ctx_add(c, b.x, b.y) && ctx_emit(c);
}

static bool unit_dir(v2 a, v2 b, v2 *out)
{
    double dx = b.x - a.x, dy = b.y - a.y;
    double len = hypot(dx, dy);
    if (len < 1e-12)
        return false;
    out->x = dx / len;
    out->y = dy / len;
    return true;
}

static bool stroke_open_run(stroke_ctx *c, const run_t *r, double h,
                            fdk_stroke_join join, fdk_stroke_cap cap,
                            double miter_limit)
{
    int m = r->n - 1; /* segments */
    v2 *d = fdk__mem_alloc((size_t)m, sizeof *d);
    if (!d)
        return false;
    bool ok = true;
    for (int i = 0; i < m; i++)
        if (!unit_dir(r->v[i], r->v[i + 1], &d[i])) {
            fdk__set_error("stroke: degenerate segment in the flattener");
            ok = false;
            break;
        }
    for (int i = 0; i < m && ok; i++)
        ok = emit_segment_quad(c, r->v[i], r->v[i + 1], d[i], h);
    /* joins and inner wedges at the interior vertices */
    for (int i = 1; i < m && ok; i++) {
        v2 v = r->v[i];
        v2 n1 = left_normal(d[i - 1]), n2 = left_normal(d[i]);
        double cross = d[i - 1].x * d[i].y - d[i - 1].y * d[i].x;
        double dot = d[i - 1].x * d[i].x + d[i - 1].y * d[i].y;
        if (fabs(cross) < 1e-12) {
            if (dot < 0 && join == FDK_JOIN_ROUND) /* a fold: a dot */
                ok = emit_round_disc(c, v, h);
            continue;
        }
        bool right_turn = cross > 0; /* the left side is outer */
        ok = emit_inner_wedge(c, v, n1, n2, h, right_turn);
        if (!ok)
            break;
        v2 o1, o2;
        if (right_turn) {
            o1.x = v.x + h * n1.x;
            o1.y = v.y + h * n1.y;
            o2.x = v.x + h * n2.x;
            o2.y = v.y + h * n2.y;
        } else {
            o1.x = v.x - h * n1.x;
            o1.y = v.y - h * n1.y;
            o2.x = v.x - h * n2.x;
            o2.y = v.y - h * n2.y;
        }
        ok = emit_outer_join(c, v, d[i - 1], d[i], o1, o2, h, join,
                             miter_limit);
    }
    if (ok) { /* the start cap faces backward along the run */
        v2 back = { -d[0].x, -d[0].y };
        ok = emit_cap(c, r->v[0], back, h, cap);
    }
    if (ok) { /* the end cap faces forward */
        ok = emit_cap(c, r->v[m], d[m - 1], h, cap);
    }
    free(d);
    return ok;
}

static bool stroke_closed_run(stroke_ctx *c, const run_t *r, double h,
                              fdk_stroke_join join, double miter_limit)
{
    /* the ring form repeats the first vertex at the end */
    int m = r->n - 1; /* segments and distinct vertices */
    v2 *d = fdk__mem_alloc((size_t)m, sizeof *d);
    if (!d)
        return false;
    bool ok = true;
    for (int i = 0; i < m; i++) {
        int j = (i + 1) % m;
        if (!unit_dir(r->v[i], r->v[j], &d[i])) {
            fdk__set_error("stroke: degenerate segment in the flattener");
            ok = false;
            break;
        }
    }
    for (int i = 0; i < m && ok; i++) {
        int j = (i + 1) % m;
        ok = emit_segment_quad(c, r->v[i], r->v[j], d[i], h);
    }
    /* joins and inner wedges at every vertex of the ring */
    for (int i = 0; i < m && ok; i++) {
        v2 v = r->v[i];
        v2 prev = d[(i - 1 + m) % m], next = d[i];
        v2 n1 = left_normal(prev), n2 = left_normal(next);
        double cross = prev.x * next.y - prev.y * next.x;
        double dot = prev.x * next.x + prev.y * next.y;
        if (fabs(cross) < 1e-12) {
            if (dot < 0 && join == FDK_JOIN_ROUND) /* a fold: a dot */
                ok = emit_round_disc(c, v, h);
            continue;
        }
        bool right_turn = cross > 0;
        ok = emit_inner_wedge(c, v, n1, n2, h, right_turn);
        if (!ok)
            break;
        v2 o1, o2;
        if (right_turn) {
            o1.x = v.x + h * n1.x;
            o1.y = v.y + h * n1.y;
            o2.x = v.x + h * n2.x;
            o2.y = v.y + h * n2.y;
        } else {
            o1.x = v.x - h * n1.x;
            o1.y = v.y - h * n1.y;
            o2.x = v.x - h * n2.x;
            o2.y = v.y - h * n2.y;
        }
        ok = emit_outer_join(c, v, prev, next, o1, o2, h, join, miter_limit);
    }
    free(d);
    return ok;
}

static bool stroke_run(stroke_ctx *c, const run_t *r, double h,
                       fdk_stroke_join join, fdk_stroke_cap cap,
                       double miter_limit)
{
    if (r->dot) {
        if (cap == FDK_CAP_ROUND)
            return emit_round_disc(c, r->v[0], h);
        return true;
    }
    if (r->n < 2)
        return true;
    if (r->closed)
        return stroke_closed_run(c, r, h, join, miter_limit);
    return stroke_open_run(c, r, h, join, cap, miter_limit);
}

/* ---------------------------------------------------- style and assembly */

static bool stroke_style_check(const fdk_stroke_style *s)
{
    if (!s) {
        fdk__set_error("stroke: style is NULL");
        return false;
    }
    if (!isfinite(s->width) || s->width <= 0 || s->width > PATH_WIDTH_MAX) {
        fdk__set_error("stroke: width %g is not within (0, %d]",
                       s->width, (int)PATH_WIDTH_MAX);
        return false;
    }
    if (s->join != FDK_JOIN_MITER && s->join != FDK_JOIN_ROUND &&
        s->join != FDK_JOIN_BEVEL) {
        fdk__set_error("stroke: bad join %d", (int)s->join);
        return false;
    }
    if (s->cap != FDK_CAP_BUTT && s->cap != FDK_CAP_ROUND &&
        s->cap != FDK_CAP_SQUARE) {
        fdk__set_error("stroke: bad cap %d", (int)s->cap);
        return false;
    }
    if (!isfinite(s->miter_limit) || s->miter_limit < 1 ||
        s->miter_limit > 1024) {
        fdk__set_error("stroke: miter limit %g is not within [1, 1024]",
                       s->miter_limit);
        return false;
    }
    if (s->dash_count < 0 || s->dash_count > PATH_MAX_DASH) {
        fdk__set_error("stroke: dash count %d is not within [0, %d]",
                       s->dash_count, PATH_MAX_DASH);
        return false;
    }
    if (s->dash_count > 0 && !s->dash) {
        fdk__set_error("stroke: dash array is NULL");
        return false;
    }
    for (int i = 0; i < s->dash_count; i++) {
        if (!isfinite(s->dash[i]) || s->dash[i] < 0 ||
            s->dash[i] > PATH_COORD_MAX) {
            fdk__set_error("stroke: dash length %g is not within [0, %d]",
                           s->dash[i], (int)PATH_COORD_MAX);
            return false;
        }
    }
    if (!isfinite(s->dash_offset)) {
        fdk__set_error("stroke: dash offset %g is not finite", s->dash_offset);
        return false;
    }
    return true;
}

/* the effective pattern: an odd count is used twice in a row, like
 * SVG. *out_n = 0 means solid (no dash or all entries zero). */
static bool build_dash_pattern(const fdk_stroke_style *s, double *buf,
                               int *out_n, double *total)
{
    *out_n = 0;
    *total = 0;
    if (s->dash_count <= 0)
        return true;
    int n = s->dash_count;
    int doubled = n % 2 ? 2 * n : n;
    for (int i = 0; i < doubled; i++)
        buf[i] = s->dash[i % n];
    double sum = 0;
    for (int i = 0; i < doubled; i++)
        sum += buf[i];
    if (sum <= 0) {
        *out_n = 0; /* all zeros: solid, like SVG 2 */
        return true;
    }
    *out_n = doubled;
    *total = sum;
    return true;
}

/* the builder bookkeeping of `out` cannot survive raw array appends;
 * stroke output is a set of complete closed contours, so building
 * afterwards starts fresh (documented: call move_to to continue) */
static void path_builder_state_reset(fdk_path *p)
{
    p->has_current = false;
    p->subpath_open = false;
    p->cx = p->cy = p->sx = p->sy = 0;
}

bool fdk_path_stroke(const fdk_path *p, const fdk_stroke_style *style,
                     fdk_path *out)
{
    if (!p || !out) {
        fdk__set_error("stroke: path or output is NULL");
        return false;
    }
    if (!stroke_style_check(style))
        return false;
    const fdk_stroke_style *s = style;

    poly_list polys = { NULL, 0, 0, false };
    run_list runs = { NULL, 0, 0, false };
    fdk_path *tmp = fdk_path_create();
    double pat[2 * PATH_MAX_DASH];
    int npat = 0;
    double total = 0;
    bool ok = tmp != NULL;
    if (ok)
        ok = flatten_polylines(p, &polys);
    if (ok)
        ok = build_dash_pattern(s, pat, &npat, &total);

    if (ok && npat == 0) {
        /* solid: every subpath is one run (a zero-length open one
         * keeps its point for the round-cap dot) */
        for (int i = 0; i < polys.n && ok; i++) {
            const polyline *pl = &polys.pl[i];
            if (!run_new(&runs)) {
                ok = false;
                break;
            }
            run_t *r = &runs.r[runs.n - 1];
            r->closed = pl->closed;
            if (pl->n == 1 && pl->drawn && !pl->closed) {
                r->dot = true;
                ok = run_add(r, pl->v[0].x, pl->v[0].y);
            } else {
                for (int k = 0; k < pl->n && ok; k++)
                    ok = run_add(r, pl->v[k].x, pl->v[k].y);
            }
        }
    } else if (ok) {
        double phase = fmod(s->dash_offset, total);
        if (phase < 0)
            phase += total;
        for (int i = 0; i < polys.n && ok; i++)
            ok = dash_polyline(&polys.pl[i], pat, npat, phase, &runs);
    }

    if (ok) {
        stroke_ctx ctx = { tmp, NULL, 0, 0 };
        double h = s->width / 2;
        for (int i = 0; i < runs.n && ok; i++)
            ok = stroke_run(&ctx, &runs.r[i], h, s->join, s->cap,
                            s->miter_limit);
        free(ctx.buf);
    } else {
        fdk__set_error("stroke: could not build the stroke geometry");
    }
    poly_list_free(&polys);
    run_list_free(&runs);
    if (!ok) {
        fdk_path_destroy(tmp);
        return false;
    }
    /* append the finished stroke geometry to `out` */
    if (tmp->cmd_n) {
        if (!path_reserve(out, tmp->cmd_n, tmp->pt_n)) {
            fdk_path_destroy(tmp);
            return false;
        }
        memcpy(out->cmd + out->cmd_n, tmp->cmd, (size_t)tmp->cmd_n);
        memcpy(out->pt + out->pt_n, tmp->pt,
               (size_t)tmp->pt_n * sizeof *tmp->pt);
        out->cmd_n += tmp->cmd_n;
        out->pt_n += tmp->pt_n;
    }
    path_builder_state_reset(out);
    fdk_path_destroy(tmp);
    return true;
}

static void stroke_path_body(fdk_canvas *cv, const fdk_path *p,
                             const fdk_stroke_style *style, fdk_color color);

void fdk_canvas_stroke_path(fdk_canvas *cv, const fdk_path *p,
                            const fdk_stroke_style *style, fdk_color color)
{
    if (cv && cv->rec) { /* the stroke's fill is not recorded again */
        (void)fdk__record_path(cv, FDK_REC_STROKE_PATH, p, FDK_FILL_NONZERO, style, color);
        cv->rec_guard++;
    }
    stroke_path_body(cv, p, style, color);
    if (cv && cv->rec)
        cv->rec_guard--;
}

static void stroke_path_body(fdk_canvas *cv, const fdk_path *p,
                             const fdk_stroke_style *style, fdk_color color)
{
    if (!cv || !cv->pixels || !p || !style || p->cmd_n == 0)
        return;
    if (!stroke_style_check(style))
        return;
    if (fdk_color_a(color) == 0 && fdk__skips_transparent(cv))
        return;
    fdk_path *tmp = fdk_path_create();
    if (!tmp) {
        fdk__set_error("canvas_stroke_path: out of memory");
        return;
    }
    if (!fdk_path_stroke(p, style, tmp)) {
        fdk_path_destroy(tmp);
        return;
    }
    fdk_canvas_fill_path(cv, tmp, FDK_FILL_NONZERO, color);
    fdk_path_destroy(tmp);
}
