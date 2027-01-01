/*
 * varfont.c — variable fonts: the fvar axes and named instances, the
 * gvar outline deltas and the HVAR advance deltas at the coordinates
 * in effect. Every offset is checked against its table; a malformed
 * table leaves the default instance (the font's static outlines).
 *
 * A coordinate is normalized per axis to -1..1 (0 at the default) as
 * the OpenType variation tables expect it, then mapped through the
 * font's avar table when it has one (a piecewise-linear map per axis,
 * which the deltas assume). The outline deltas of a glyph are applied
 * to the points a tuple names, and the points a tuple leaves unnamed
 * get the deltas they infer from the named points of their contour and
 * the original coordinates (the interpolation of unnamed points).
 * Composite glyphs have no contours to interpolate along: their
 * unnamed components keep their positions.
 */
#include "fdk_internal.h"
#include "fdk_font.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static int16_t bes16(const uint8_t *p)
{
    return (int16_t)(p[0] << 8 | p[1]);
}

/* 16.16 fixed to double */
static double fixed(const uint8_t *p)
{
    return (double)(int32_t)be32(p) / 65536.0;
}

static bool in_table(const uint8_t *t, uint32_t len, uint32_t off, uint32_t need)
{
    return t && off <= len && need <= len - off;
}

static void var_finish(fdk_var *v);

/* ------------------------------------------------------------ life cycle --- */

bool fdk__var_open(fdk_var *v, fdk_sfnt *sf)
{
    memset(v, 0, sizeof *v);
    uint32_t len = 0;
    const uint8_t *fvar = fdk__find_table(sf, 0x66766172u /* 'fvar' */, &len);
    if (!fvar || len < 16)
        return false;
    uint16_t n_axes = be16(fvar + 8), axis_size = be16(fvar + 10);
    uint16_t n_inst = be16(fvar + 12), inst_size = be16(fvar + 14);
    if (n_axes == 0 || n_axes > FDK_VAR_MAX_AXES || axis_size < 20 ||
        16u + (uint32_t)n_axes * axis_size > len)
        return false;
    v->n_axes = n_axes;
    for (int i = 0; i < n_axes; i++) {
        const uint8_t *a = fvar + 16 + (uint32_t)i * axis_size;
        fdk_var_axis *ax = &v->axes[i];
        ax->tag = be32(a);
        ax->min = (int32_t)be32(a + 4);
        ax->def = (int32_t)be32(a + 8);
        ax->max = (int32_t)be32(a + 12);
        /* a bad range collapses onto the default */
        if (ax->min > ax->def || ax->def > ax->max)
            ax->min = ax->max = ax->def;
        ax->value = ax->def / 65536.0;
        ax->norm = 0;
    }
    v->n_instances = 0;
    v->instances = fvar + 16 + (uint32_t)n_axes * axis_size;
    v->instance_size = inst_size;
    if (n_inst && inst_size >= 4u + 4u * n_axes &&
        16u + (uint32_t)n_axes * axis_size + (uint32_t)n_inst * inst_size <= len)
        v->n_instances = n_inst;

    /* avar: a piecewise-linear map of each normalized coordinate (the
     * version 1 layout; version 2 keeps it and adds an index map and a
     * variation store after the maps) */
    uint32_t avar_len = 0;
    const uint8_t *avar = fdk__find_table(sf, 0x61766172u /* 'avar' */, &avar_len);
    if (avar && avar_len >= 8 && be16(avar) >= 1 && be16(avar) <= 2 &&
        be16(avar + 6) == n_axes) {
        uint32_t at = 8;
        int i = 0;
        /* every map is walked, so that the version 2 data after the last
         * one is found; the maps of the first FDK_VAR_MAX_AXES axes are
         * kept */
        for (; i < n_axes; i++) {
            if (!in_table(avar, avar_len, at, 2))
                break;
            uint16_t pairs = be16(avar + at);
            if (!in_table(avar, avar_len, at + 2, 4u * pairs))
                break;
            if (i < FDK_VAR_MAX_AXES && pairs >= 2) {
                v->axes[i].avar = avar + at + 2;
                v->axes[i].avar_pairs = pairs;
            }
            at += 2 + 4u * pairs;
        }
        if (be16(avar) >= 2 && i == n_axes && in_table(avar, avar_len, at, 8)) {
            /* the version 2 tail: the offsets of the index map (the delta
             * set of each axis) and of the store, from the table's start */
            uint32_t map_off = be32(avar + at), store_off = be32(avar + at + 4);
            if (map_off && in_table(avar, avar_len, map_off, 4)) {
                v->avar_map2 = avar + map_off;
                v->avar_map2_len = avar_len - map_off;
            }
            if (store_off && in_table(avar, avar_len, store_off, 8)) {
                v->avar_store = avar + store_off;
                v->avar_store_len = avar_len - store_off;
            }
        }
    }

    v->gvar = fdk__find_table(sf, 0x67766172u /* 'gvar' */, &v->gvar_len);
    v->hvar = fdk__find_table(sf, 0x48564152u /* 'HVAR' */, &v->hvar_len);
    v->vvar = fdk__find_table(sf, 0x56564152u /* 'VVAR' */, &v->vvar_len);
    v->mvar = fdk__find_table(sf, 0x4D564152u /* 'MVAR' */, &v->mvar_len);
    if (v->mvar && (v->mvar_len < 12 || be16(v->mvar + 6) < 8))
        v->mvar = NULL;
    if (v->gvar) {
        uint16_t axes = be16(v->gvar + 4), glyphs = be16(v->gvar + 12);
        uint32_t shared_off = be32(v->gvar + 8), data_off = be32(v->gvar + 16);
        /* flags bit 0 set: 32-bit offsets; clear: 16-bit offsets halved */
        v->short_offsets = (be16(v->gvar + 14) & 1u) == 0;
        v->shared_count = be16(v->gvar + 6);
        v->shared = in_table(v->gvar, v->gvar_len, shared_off,
                             2u * v->shared_count * (uint32_t)v->n_axes)
                        ? v->gvar + shared_off
                        : NULL;
        v->data = in_table(v->gvar, v->gvar_len, data_off, 4) ? v->gvar + data_off : NULL;
        if (v->gvar_len < 20 || axes != v->n_axes || glyphs != sf->num_glyphs ||
            !v->data || !in_table(v->gvar, v->gvar_len, 20,
                                  ((uint32_t)glyphs + 1) * (v->short_offsets ? 2u : 4u)))
            v->gvar = NULL;
        v->glyph_count = glyphs;
    }
    if (v->hvar && v->hvar_len < 20)
        v->hvar = NULL;
    if (v->vvar && v->vvar_len < 20)
        v->vvar = NULL;
    /* the default coordinates: zero, unless a version 2 store moves them */
    var_finish(v);
    return true;
}

/* --------------------------------------------------------------- axes --- */

static double avar_map(const fdk_var_axis *a, double n);
static double store_delta(const fdk_var *v, const double *coords, const uint8_t *st,
                          uint32_t st_len, uint32_t outer, uint32_t inner);

/* an entry of a DeltaSetIndexMap (HVAR's maps, avar version 2's): the
 * packed index of a delta set, its low inner_bits bits the row and the
 * rest the data subtable. An index past the map takes its last entry; an
 * empty map maps an index to itself; false when the map is malformed.
 * The count follows the two header bytes, 16-bit in format 0 and
 * 32-bit in format 1, as the specification and HarfBuzz read it; the
 * entries are 1 to 4 bytes (entryFormat bits 4-5 their size minus one,
 * bits 0-3 the row index's bit count minus one) */
static bool index_map_entry(const uint8_t *m, uint32_t len, uint32_t index, uint32_t *entry,
                            uint32_t *inner_bits)
{
    if (!m || len < 4)
        return false;
    uint32_t size = ((m[1] >> 4) & 3u) + 1, count, at;
    *inner_bits = (m[1] & 0xFu) + 1;
    if (m[0] == 0) {
        count = be16(m + 2);
        at = 4;
    } else if (m[0] == 1) {
        if (len < 6)
            return false;
        count = be32(m + 2);
        at = 6;
    } else {
        return false;
    }
    if (count == 0) {
        *entry = index;
        return true;
    }
    if (index >= count)
        index = count - 1;
    if (index > (len - at) / size) {
        *entry = 0;
        return false;
    }
    uint32_t v = 0;
    for (uint32_t i = 0; i < size; i++)
        v = (v << 8) | m[at + index * size + i];
    *entry = v;
    return true;
}

/* the version 2 part of avar: a delta set per axis (through the index
 * map; the axis's own index without one) in a variation store, whose
 * delta at the mapped coordinates (in 2.14, as HarfBuzz evaluates it)
 * is added to the coordinate, which stays within -1..1 */
static void avar2_apply(fdk_var *v)
{
    if (!v->avar_store)
        return;
    double coords[FDK_VAR_MAX_AXES];
    for (int i = 0; i < v->n_axes; i++)
        coords[i] = round(v->axes[i].norm * 16384.0) / 16384.0;
    for (int i = 0; i < v->n_axes; i++) {
        uint32_t varidx = (uint32_t)i, inner_bits = 16;
        if (v->avar_map2)
            index_map_entry(v->avar_map2, v->avar_map2_len, (uint32_t)i, &varidx,
                            &inner_bits);
        double delta = store_delta(v, coords, v->avar_store, v->avar_store_len,
                                   varidx >> inner_bits,
                                   varidx & ((1u << inner_bits) - 1));
        double n = v->axes[i].norm + round(delta * 4.0) / 65536.0;
        v->axes[i].norm = n < -1 ? -1 : n > 1 ? 1 : n;
    }
}

/* the normalized coordinates after the avar maps (the version 1 map of
 * each axis, then the version 2 deltas), and whether any is away from
 * the default */
static void var_finish(fdk_var *v)
{
    for (int i = 0; i < v->n_axes; i++)
        v->axes[i].norm = avar_map(&v->axes[i], v->axes[i].norm_raw);
    avar2_apply(v);
    v->active = false;
    for (int k = 0; k < v->n_axes; k++)
        v->active |= v->axes[k].norm != 0;
}

/* the avar mapping of a normalized coordinate: linear between the
 * axis's pairs (F2DOT14 from and to values). Beyond the first and the
 * last pair the coordinate keeps its slope (the offset of that pair is
 * carried on), as HarfBuzz reads a map that does not reach -1 and 1. */
static double avar_map(const fdk_var_axis *a, double n)
{
    if (!a->avar || a->avar_pairs == 0)
        return n;
    const uint8_t *p = a->avar;
    double first_from = bes16(p) / 16384.0, first_to = bes16(p + 2) / 16384.0;
    uint32_t last = 4u * (uint32_t)(a->avar_pairs - 1);
    double last_from = bes16(p + last) / 16384.0, last_to = bes16(p + last + 2) / 16384.0;
    if (n <= first_from)
        return n - first_from + first_to;
    if (n >= last_from)
        return n - last_from + last_to;
    for (int i = 1; i < a->avar_pairs; i++, p += 4) {
        double from = bes16(p + 4) / 16384.0, to = bes16(p + 6) / 16384.0;
        if (n <= from) {
            double prev_from = bes16(p) / 16384.0, prev_to = bes16(p + 2) / 16384.0;
            if (from <= prev_from)
                return to;
            return prev_to + (to - prev_to) * (n - prev_from) / (from - prev_from);
        }
    }
    return n;
}

/* the normalized coordinate of a value on one axis */
static double normalize(const fdk_var_axis *a, double value)
{
    if (value > a->def && a->max > a->def)
        return (value - a->def) / (double)(a->max - a->def);
    if (value < a->def && a->def > a->min)
        return (value - a->def) / (double)(a->def - a->min);
    return 0;
}

int fdk__var_axes(const fdk_var *v, fdk_variation_axis *out, int cap)
{
    int n = 0;
    for (int i = 0; i < v->n_axes && n < cap; i++) {
        const fdk_var_axis *a = &v->axes[i];
        out[n].tag = a->tag;
        out[n].minimum = a->min / 65536.0;
        out[n].def = a->def / 65536.0;
        out[n].maximum = a->max / 65536.0;
        out[n].value = a->value;
        n++;
    }
    return n;
}

bool fdk__var_set(fdk_var *v, uint32_t tag, double value)
{
    for (int i = 0; i < v->n_axes; i++) {
        fdk_var_axis *a = &v->axes[i];
        if (a->tag != tag)
            continue;
        double lo = a->min / 65536.0, hi = a->max / 65536.0;
        if (!isfinite(value))
            value = a->def / 65536.0;
        a->value = value < lo ? lo : value > hi ? hi : value;
        /* the range is kept in 16.16, the value in design units */
        a->norm_raw = normalize(a, a->value * 65536.0);
        if (a->norm_raw < -1)
            a->norm_raw = -1;
        if (a->norm_raw > 1)
            a->norm_raw = 1;
        var_finish(v);
        return true;
    }
    return false;
}

int fdk__var_instances(const fdk_var *v, fdk_named_instance *out, int cap)
{
    int n = 0;
    for (uint16_t i = 0; i < v->n_instances && n < cap; i++) {
        const uint8_t *rec = v->instances + (uint32_t)i * v->instance_size;
        fdk_named_instance *inst = &out[n];
        memset(inst, 0, sizeof *inst);
        inst->n_coords = v->n_axes;
        for (int a = 0; a < v->n_axes && a < FDK_VAR_AXES_MAX; a++) {
            inst->tags[a] = v->axes[a].tag;
            inst->values[a] = fixed(rec + 4 + 4 * a);
        }
        n++;
    }
    return n;
}

/* the text of a name-table record, decoded to ASCII-ish (the family
 * naming elsewhere does the same) */
static void var_name(const fdk_sfnt *sf, uint16_t name_id, char *out, size_t cap)
{
    uint32_t len = 0;
    const uint8_t *nm = fdk__find_table((fdk_sfnt *)sf, 0x6E616D65u /* 'name' */, &len);
    out[0] = 0;
    if (!nm || len < 6)
        return;
    uint16_t count = be16(nm + 2), str_off = be16(nm + 4);
    if (6u + 12u * count > len || str_off > len)
        return;
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t *rec = nm + 6 + 12 * i;
        if (be16(rec + 6) != name_id)
            continue;
        uint16_t length = be16(rec + 8), off = be16(rec + 10);
        uint16_t platform = be16(rec), encoding = be16(rec + 2);
        if (off > len - str_off || length > len - str_off - off)
            continue;
        const uint8_t *s = nm + str_off + off;
        size_t o = 0;
        if (platform == 3 && (encoding == 1 || encoding == 10)) {
            for (uint16_t k = 0; k + 1 < length && o + 1 < cap; k += 2)
                out[o++] = be16(s + k) < 0x80 ? (char)be16(s + k) : '?';
        } else if (platform == 1 && encoding == 0) {
            for (uint16_t k = 0; k < length && o + 1 < cap; k++)
                out[o++] = s[k] < 0x80 ? (char)s[k] : '?';
        } else {
            continue;
        }
        out[o] = 0;
        return;
    }
}

void fdk__var_instance_name(const fdk_var *v, const fdk_sfnt *sf, int index,
                            char *out, size_t cap)
{
    out[0] = 0;
    if (index < 0 || index >= v->n_instances)
        return;
    var_name(sf, be16(v->instances + (uint32_t)index * v->instance_size), out, cap);
}

bool fdk__var_set_instance(fdk_var *v, int index)
{
    if (index < 0 || index >= v->n_instances)
        return false;
    const uint8_t *rec = v->instances + (uint32_t)index * v->instance_size;
    for (int a = 0; a < v->n_axes; a++)
        fdk__var_set(v, v->axes[a].tag, fixed(rec + 4 + 4 * a));
    return true;
}

/* --------------------------------------------------------------- gvar --- */

static uint32_t packed_size(const uint8_t *p, uint32_t len);

/* a packed point-number list: the count (one byte, or two with bit 7
 * of the first set; zero means every point), then runs of point
 * numbers — a control byte per run (bit 7: 16-bit numbers; bits 0–6:
 * the run's count minus one) and the numbers as deltas from the point
 * before. The point indices into pts (at most cap); the count, or -1
 * when malformed or too large, -2 for a zero count. */
static int packed_points(const uint8_t *p, uint32_t len, uint16_t *pts, int cap)
{
    if (len < 1)
        return -1;
    uint32_t at = 1, n = p[0];
    if (n & 0x80u) {
        if (len < 2)
            return -1;
        n = ((n & 0x7Fu) << 8) | p[1];
        at = 2;
    }
    if (n == 0)
        return -2; /* a zero count: every point, no numbers follow */
    if (n > (uint32_t)cap)
        return -1;
    uint32_t point = 0, i = 0;
    while (i < n) {
        if (at >= len)
            return -1;
        uint8_t control = p[at++];
        uint32_t run = (control & 0x7Fu) + 1, width = (control & 0x80u) ? 2 : 1;
        if (run > n - i || width * run > len - at)
            return -1;
        for (uint32_t k = 0; k < run; k++, at += width) {
            point += width == 2 ? be16(p + at) : p[at];
            if (point > 65535)
                return -1;
            pts[i++] = (uint16_t)point;
        }
    }
    return (int)n;
}

/* the bytes a packed point list occupies; 0 when malformed */
static uint32_t packed_size(const uint8_t *p, uint32_t len)
{
    if (len < 1)
        return 0;
    uint32_t at = 1, n = p[0];
    if (n & 0x80u) {
        if (len < 2)
            return 0;
        n = ((n & 0x7Fu) << 8) | p[1];
        at = 2;
    }
    if (n == 0)
        return at; /* every point */
    while (n > 0) {
        if (at >= len)
            return 0;
        uint8_t control = p[at++];
        uint32_t run = (control & 0x7Fu) + 1, width = (control & 0x80u) ? 2 : 1;
        if (run > n || width * run > len - at)
            return 0;
        at += width * run;
        n -= run;
    }
    return at;
}

/* packed deltas: runs of values — a run header holds the count minus
 * one (bits 0–5) and the kind (bits 6–7: 01 zero, 10 16-bit, 11 32-bit,
 * 00 8-bit); the first n values into d */
static bool packed_deltas(const uint8_t *p, uint32_t len, int32_t *d, uint32_t n)
{
    uint32_t at = 0, i = 0;
    while (i < n) {
        if (at >= len)
            return false;
        uint8_t header = p[at++];
        uint32_t count = (header & 0x3Fu) + 1, kind = header & 0xC0u;
        if (kind == 0x80u) { /* a run of zeros */
            uint32_t take = count < n - i ? count : n - i;
            for (uint32_t k = 0; k < take; k++)
                d[i++] = 0;
            continue;
        }
        uint32_t width = kind == 0x40u ? 2 : kind == 0xC0u ? 4 : 1;
        if (count > (len - at) / width)
            return false;
        for (uint32_t k = 0; k < count; k++) {
            int32_t v = width == 1 ? (int8_t)p[at] : width == 2 ? bes16(p + at)
                                                              : (int32_t)be32(p + at);
            at += width;
            if (i < n)
                d[i++] = v;
        }
    }
    return true;
}

/* the scalar of a tuple at the font's coordinates: 0 outside its region */
static double tuple_scalar(const fdk_var *v, const int16_t *peak, const int16_t *start,
                           const int16_t *end)
{
    double scalar = 1;
    for (int i = 0; i < v->n_axes; i++) {
        double n = v->axes[i].norm, p = peak[i] / 16384.0;
        if (p == 0) {
            if (start && end && (n < start[i] / 16384.0 || n > end[i] / 16384.0))
                return 0;
            continue;
        }
        double axis;
        if (start && end) {
            double s = start[i] / 16384.0, e = end[i] / 16384.0;
            if (n < s || n > e)
                return 0;
            if (n <= p)
                axis = p == s ? 1 : (n - s) / (p - s);
            else
                axis = p == e ? 1 : (n - e) / (p - e);
        } else {
            if (n == 0 || (n > 0) != (p > 0) || fabs(n) > fabs(p))
                return 0;
            axis = n / p;
        }
        if (axis <= 0)
            return 0;
        if (axis > 1)
            axis = 1;
        scalar *= axis;
    }
    return scalar;
}

/* the nearest named point before (dir -1) or after (dir 1) a point in
 * its contour, going round; -1 when the contour has none */
static int neighbour(const uint8_t *named, int start, int end, int p, int dir)
{
    for (int q = p + dir;; q += dir) {
        if (q < start)
            q = end;
        else if (q > end)
            q = start;
        if (q == p)
            return -1;
        if (named[q])
            return q;
    }
}

/* the delta a point infers along one axis from the named points a
 * (before it) and b (after it), per the OpenType gvar chapter: equal
 * coordinates give the shared delta, or zero when the deltas differ;
 * otherwise a coordinate at or beyond either neighbour takes that
 * neighbour's delta (the nearer one when outside both), and one between
 * them interpolates. One neighbour alone is both; none gives zero. */
static double inferred(int cp, const int32_t *coord, const int32_t *delta, int a, int b)
{
    if (a < 0 && b < 0)
        return 0;
    if (a < 0)
        a = b;
    if (b < 0)
        b = a;
    int ca = coord[a], cb = coord[b];
    double da = delta[a], db = delta[b];
    if (ca == cb)
        return da == db ? da : 0;
    if (cp <= (ca < cb ? ca : cb))
        return ca < cb ? da : db;
    if (cp >= (ca > cb ? ca : cb))
        return ca > cb ? da : db;
    return da + (db - da) * (cp - ca) / (double)(cb - ca);
}

/* the deltas of the points a tuple leaves unnamed (the interpolation
 * of unnamed points): every unnamed point of a contour with a named
 * point takes, along each axis, what the nearest named points before
 * and after it in the contour imply */
static void infer_contour(const uint8_t *named, int32_t *tdx, int32_t *tdy,
                          const int32_t *xs, const int32_t *ys, int start, int end)
{
    for (int p = start; p <= end; p++) {
        if (named[p])
            continue;
        int a = neighbour(named, start, end, p, -1), b = neighbour(named, start, end, p, 1);
        tdx[p] = (int32_t)inferred(xs[p], xs, tdx, a, b);
        tdy[p] = (int32_t)inferred(ys[p], ys, tdy, a, b);
    }
}

bool fdk__var_gvar(const fdk_var *v, uint16_t gid, double *dx, double *dy, int n_points,
                   const int32_t *xs, const int32_t *ys, const uint16_t *ends, int n_contours)
{
    memset(dx, 0, sizeof(double) * (size_t)n_points);
    memset(dy, 0, sizeof(double) * (size_t)n_points);
    if (!v || !v->gvar || !v->active || gid >= v->glyph_count || n_points <= 0)
        return false;
    const uint8_t *g = v->gvar;
    uint32_t off0, off1;
    if (v->short_offsets) {
        off0 = 2u * be16(g + 20 + 2u * gid);
        off1 = 2u * be16(g + 20 + 2u * (gid + 1));
    } else {
        off0 = be32(g + 20 + 4u * gid);
        off1 = be32(g + 20 + 4u * (gid + 1));
    }
    uint32_t data_len = v->gvar_len - (uint32_t)(v->data - g);
    if (off1 < off0 || off1 - off0 < 4 || !in_table(v->data, data_len, off0, off1 - off0))
        return false;
    const uint8_t *d = v->data + off0, *end = d + (off1 - off0);
    uint16_t header = be16(d);
    uint16_t n_tuples = header & 0x0FFFu;
    uint32_t data_off = be16(d + 2); /* bytes, from this table's start */
    if (!in_table(d, (uint32_t)(end - d), data_off, 1))
        return false;
    const uint8_t *data = d + data_off;
    /* the point numbers of the shared list and of a tuple's private
     * list; a list with more entries than the glyph has points repeats
     * a point and is not read (that tuple is skipped) */
    uint16_t *pts = malloc(sizeof(uint16_t) * (size_t)n_points);
    uint16_t *shared = malloc(sizeof(uint16_t) * (size_t)n_points);
    int n_shared = (header & 0x8000u) && pts && shared
                       ? packed_points(data, (uint32_t)(end - data), shared, n_points)
                       : -1;
    if (n_shared == -2) { /* every point */
        n_shared = n_points;
    }
    /* the serialized tuples follow the shared point numbers */
    const uint8_t *tdata = data;
    if (header & 0x8000u)
        tdata += packed_size(data, (uint32_t)(end - data));
    int16_t peak[FDK_VAR_MAX_AXES], start[FDK_VAR_MAX_AXES], fin[FDK_VAR_MAX_AXES];
    const uint8_t *h = d + 4;
    bool any = false;
    int32_t *del = NULL;
    /* a partially named tuple: the deltas per point, and which points
     * the tuple names */
    uint8_t *named = calloc((size_t)n_points, 1);
    int32_t *td = malloc(sizeof(int32_t) * 2u * (size_t)n_points);
    int32_t *tdx = td, *tdy = td ? td + n_points : NULL;
    for (uint16_t t = 0; t < n_tuples; t++) {
        if (h + 4 > end)
            break;
        uint16_t size = be16(h), index = be16(h + 2);
        const uint8_t *next = h + 4;
        if (index & 0x8000u) { /* the peak is embedded */
            if (next + 2u * (uint32_t)v->n_axes > end)
                break;
            for (int a = 0; a < v->n_axes; a++)
                peak[a] = bes16(next + 2 * a);
            next += 2u * (uint32_t)v->n_axes;
        } else { /* a shared tuple */
            uint32_t si = index & 0x0FFFu;
            if (!v->shared || si >= v->shared_count)
                continue;
            for (int a = 0; a < v->n_axes; a++)
                peak[a] = bes16(v->shared + 2 * (si * (uint32_t)v->n_axes + (uint32_t)a));
        }
        if (index & 0x4000u) { /* an intermediate region */
            if (next + 4u * (uint32_t)v->n_axes > end)
                break;
            for (int a = 0; a < v->n_axes; a++) {
                start[a] = bes16(next + 2 * a);
                fin[a] = bes16(next + 2 * (v->n_axes + a));
            }
            next += 4u * (uint32_t)v->n_axes;
        }
        int n_pts = n_points;
        const uint16_t *which = NULL;
        /* this tuple's serialized data: the private point numbers first
         * when it has them, then the x and y deltas */
        const uint8_t *data = tdata;
        uint32_t data_len = size;
        if (index & 0x2000u) { /* private point numbers */
            if (size > (uint32_t)(end - tdata))
                break;
            n_pts = pts ? packed_points(tdata, size, pts, n_points) : -1;
            if (n_pts == -2)
                n_pts = n_points;
            if (n_pts < 0)
                continue;
            which = n_pts == n_points ? NULL : pts;
            uint32_t points_bytes = packed_size(tdata, size);
            data = tdata + points_bytes;
            data_len = size - points_bytes;
        } else if (index & 0x1000u) { /* shared point numbers */
            if (n_shared < 0)
                continue;
            n_pts = n_shared;
            which = n_shared == n_points ? NULL : shared;
        }
        double scalar = tuple_scalar(v, peak, (index & 0x4000u) ? start : NULL,
                                     (index & 0x4000u) ? fin : NULL);
        if (scalar != 0 && (uint32_t)(end - tdata) >= size && data_len >= 1) {
            int32_t *d2 = realloc(del, sizeof(int32_t) * 2u * (uint32_t)n_pts);
            if (!d2)
                break;
            del = d2;
            if (packed_deltas(data, data_len, del, 2u * (uint32_t)n_pts)) {
                if (!which || !named || !td) {
                    /* every point is named (or the scratch is missing):
                     * the x deltas of the listed points, then their y deltas */
                    for (int i = 0; i < n_pts; i++) {
                        int point = which ? which[i] : i;
                        if (point < n_points) {
                            dx[point] += scalar * del[i];
                            dy[point] += scalar * del[n_pts + i];
                        }
                    }
                } else {
                    /* the named deltas, then the inferred ones of the
                     * unnamed contour points; the points after the last
                     * contour (the phantom points) stay at zero */
                    memset(named, 0, (size_t)n_points);
                    memset(td, 0, sizeof(int32_t) * 2u * (size_t)n_points);
                    for (int i = 0; i < n_pts; i++) {
                        int point = which[i];
                        if (point < n_points) {
                            named[point] = 1;
                            tdx[point] = del[i];
                            tdy[point] = del[n_pts + i];
                        }
                    }
                    if (xs && ys && ends) {
                        for (int c = 0, first = 0; c < n_contours && first < n_points; c++) {
                            if (ends[c] >= n_points || ends[c] < first - 1)
                                break;
                            infer_contour(named, tdx, tdy, xs, ys, first, (int)ends[c]);
                            first = (int)ends[c] + 1;
                        }
                    }
                    for (int i = 0; i < n_points; i++) {
                        dx[i] += scalar * tdx[i];
                        dy[i] += scalar * tdy[i];
                    }
                }
                any = true;
            }
        }
        tdata += size;
        h = next;
    }
    free(del);
    free(named);
    free(td);
    free(pts);
    free(shared);
    return any;
}

/* --------------------------------------------------------------- HVAR --- */

/* the scalar of a variation region (axisCount axes, three F2DOT14 each) */
static double region_scalar(const fdk_var *v, const double *coords, const uint8_t *region,
                            int axis_count)
{
    double scalar = 1;
    for (int i = 0; i < axis_count; i++, region += 6) {
        /* the coordinates: the given ones (avar version 2's store reads
         * the mapped ones) or the font's */
        double n = i < v->n_axes ? (coords ? coords[i] : v->axes[i].norm) : 0;
        double s = bes16(region) / 16384.0, p = bes16(region + 2) / 16384.0,
               e = bes16(region + 4) / 16384.0;
        /* an axis without a peak (start = peak = end = 0) leaves the
         * region alone whatever the coordinate, as in HarfBuzz and
         * FreeType; so does the coordinate at the peak */
        if (p == 0 || n == p)
            continue;
        if (n == 0)
            return 0;
        /* a malformed axis (the peak outside its span, or a span across
         * zero around a peak) counts for 1, as in HarfBuzz */
        if (s > p || p > e || (s < 0 && e > 0))
            continue;
        if (n <= s || n >= e)
            return 0;
        double axis = n < p ? (p == s ? 1 : (n - s) / (p - s))
                            : (p == e ? 1 : (n - e) / (p - e));
        scalar *= axis;
    }
    return scalar;
}

static double store_delta(const fdk_var *v, const double *coords, const uint8_t *st,
                          uint32_t st_len, uint32_t outer, uint32_t inner);

/* the delta of a glyph's metric from an HVAR or VVAR table: the store
 * follows the header, the index map at `map_off` from the table's start
 * names the delta set (the glyph id itself without a map) */
static double metrics_delta(const fdk_var *v, const uint8_t *h, uint32_t h_len, uint32_t map_off,
                            uint16_t gid)
{
    uint32_t store_off = be32(h + 4);
    if (!in_table(h, h_len, store_off, 8))
        return 0;
    const uint8_t *st = h + store_off;
    uint32_t region_off = be32(st + 2);
    uint16_t n_data = be16(st + 6);
    uint32_t st_len = h_len - store_off;
    if (!n_data || !in_table(st, st_len, region_off, 4) ||
        !in_table(st, st_len, 8, 4u * n_data))
        return 0;
    /* the delta set index: through the index map, or the glyph id */
    uint32_t entry = gid, inner_bits = 16;
    if (map_off) {
        if (!in_table(h, h_len, map_off, 4))
            return 0;
        if (!index_map_entry(h + map_off, h_len - map_off, gid, &entry, &inner_bits))
            return 0;
    }
    uint32_t outer = entry >> inner_bits, inner = entry & ((1u << inner_bits) - 1);
    if (outer >= n_data)
        return 0;
    return store_delta(v, NULL, st, st_len, outer, inner);
}

double fdk__var_hvar(const fdk_var *v, uint16_t gid)
{
    if (!v || !v->hvar || !v->active)
        return 0;
    return metrics_delta(v, v->hvar, v->hvar_len, be32(v->hvar + 8), gid);
}

double fdk__var_store_delta(const fdk_var *v, const uint8_t *store, uint32_t store_len,
                            uint32_t outer, uint32_t inner)
{
    if (!v || !store || store_len < 8 || !in_table(store, store_len, be32(store + 2), 4))
        return 0;
    return store_delta(v, NULL, store, store_len, outer, inner);
}

/* --------------------------------------------------------------- VVAR --- */

/* VVAR's header: the version, the store's offset, then the index maps of
 * the advance heights (offset 8), the top side bearings (12), the
 * bottom side bearings (16) and the vertical origins (20, in a table
 * of 24 bytes or more) */

double fdk__var_vvar_advance(const fdk_var *v, uint16_t gid)
{
    if (!v || !v->vvar || !v->active)
        return 0;
    return metrics_delta(v, v->vvar, v->vvar_len, be32(v->vvar + 8), gid);
}

double fdk__var_vvar_tsb(const fdk_var *v, uint16_t gid, bool *has)
{
    *has = false;
    if (!v || !v->vvar || !v->active)
        return 0;
    uint32_t map_off = be32(v->vvar + 12);
    if (!map_off)
        return 0; /* no map: no top side bearing deltas */
    *has = true;
    return metrics_delta(v, v->vvar, v->vvar_len, map_off, gid);
}

double fdk__var_vvar_vorg(const fdk_var *v, uint16_t gid, bool *has)
{
    *has = false;
    if (!v || !v->vvar || !v->active || v->vvar_len < 24)
        return 0;
    uint32_t map_off = be32(v->vvar + 20);
    if (!map_off)
        return 0;
    *has = true;
    return metrics_delta(v, v->vvar, v->vvar_len, map_off, gid);
}

/* the delta of a delta set of an item variation store (font units): the
 * row `inner` of the data subtable `outer`, each delta scaled by its
 * region's scalar at the coordinates (the font's, or `coords`) */
static double store_delta(const fdk_var *v, const double *coords, const uint8_t *st,
                          uint32_t st_len, uint32_t outer, uint32_t inner)
{
    uint32_t region_off = be32(st + 2);
    uint16_t n_data = be16(st + 6);
    if (outer >= n_data)
        return 0;
    uint32_t data_off = be32(st + 8 + 4 * outer);
    if (!in_table(st, st_len, data_off, 6))
        return 0;
    const uint8_t *d = st + data_off, *regions = st + region_off;
    uint16_t items = be16(d), words = be16(d + 2), n_regions = be16(d + 4);
    uint16_t region_axes = be16(regions), region_count = be16(regions + 2);
    uint32_t row_size = 2u * words + (n_regions - words);
    if (!in_table(d, st_len - data_off, 6, 2u * n_regions + (uint32_t)items * row_size) ||
        inner >= items || !in_table(regions, st_len - region_off, 4,
                                    6u * region_axes * region_count) ||
        words > n_regions)
        return 0;
    const uint8_t *row = d + 6 + 2u * n_regions + (uint32_t)inner * row_size;
    double sum = 0;
    for (uint16_t r = 0; r < n_regions; r++) {
        uint16_t ri = be16(d + 6 + 2 * r);
        int32_t delta;
        if (r < words) {
            delta = bes16(row);
            row += 2;
        } else {
            delta = (int8_t)*row++;
        }
        if (ri < region_count && delta) {
            double scalar = region_scalar(v, coords, regions + 4 + 6u * ri * region_axes,
                                          region_axes);
            if (scalar != 0)
                sum += scalar * delta;
        }
    }
    return sum;
}

/* the region scalars of an item variation store's data subtable `outer`,
 * one per region the subtable addresses, into out (at most cap): the
 * count, or -1 when the store is malformed or has more regions. The
 * scalars are 0 without a variable font state. Used by CFF2's blend. */
int fdk__var_store_scalars(const fdk_var *v, const uint8_t *st, uint32_t st_len, uint32_t outer,
                           double *out, int cap)
{
    if (st_len < 8 || !out)
        return -1;
    uint32_t region_off = be32(st + 2);
    uint16_t n_data = be16(st + 6);
    if (outer >= n_data)
        return -1;
    uint32_t data_off = be32(st + 8 + 4 * outer);
    if (!in_table(st, st_len, data_off, 6) || !in_table(st, st_len, region_off, 4))
        return -1;
    const uint8_t *d = st + data_off, *regions = st + region_off;
    uint16_t n_regions = be16(d + 4), region_axes = be16(regions), region_count = be16(regions + 2);
    if (!in_table(d, st_len - data_off, 6, 2u * n_regions) || n_regions > cap ||
        !in_table(regions, st_len - region_off, 4, 6u * region_axes * region_count))
        return -1;
    for (uint16_t r = 0; r < n_regions; r++) {
        uint16_t ri = be16(d + 6 + 2 * r);
        out[r] = v && ri < region_count
                     ? region_scalar(v, NULL, regions + 4 + 6u * ri * region_axes, region_axes)
                     : 0;
    }
    return n_regions;
}

/* --------------------------------------------------------------- MVAR --- */

/* the delta of a font-wide metric — 'hasc', 'hdsc', 'hlgp', 'xhgt',
 * 'cpht', 'undo', 'unds', 'strs', 'stro' — at the coordinates (font
 * units; 0 when the font has no MVAR table or no record for the tag) */
double fdk__var_metric(const fdk_var *v, uint32_t tag)
{
    if (!v || !v->mvar || !v->active)
        return 0;
    const uint8_t *m = v->mvar;
    uint16_t size = be16(m + 6), count = be16(m + 8);
    uint32_t store_off = be16(m + 10);
    if (!count || size < 8 || store_off < 12 ||
        !in_table(m, v->mvar_len, 12, (uint32_t)size * count) ||
        !in_table(m, v->mvar_len, store_off, 8))
        return 0;
    /* the records are in tag order: a binary search, a scan as the
     * fallback for a file that is not sorted */
    uint32_t lo = 0, hi = count;
    const uint8_t *rec = NULL;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t t = be32(m + 12 + size * mid);
        if (t < tag)
            lo = mid + 1;
        else if (t > tag)
            hi = mid;
        else {
            rec = m + 12 + size * mid;
            break;
        }
    }
    if (!rec) {
        for (uint32_t i = 0; i < count && !rec; i++)
            if (be32(m + 12 + size * i) == tag)
                rec = m + 12 + size * i;
    }
    if (!rec)
        return 0;
    return store_delta(v, NULL, m + store_off, v->mvar_len - store_off, be16(rec + 4),
                       be16(rec + 6));
}
