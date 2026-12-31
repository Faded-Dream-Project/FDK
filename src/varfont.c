/*
 * varfont.c — variable fonts: the fvar axes and named instances, the
 * gvar outline deltas and the HVAR advance deltas at the coordinates
 * in effect. Every offset is checked against its table; a malformed
 * table leaves the default instance (the font's static outlines).
 *
 * A coordinate is normalized per axis to -1..1 (0 at the default) as
 * the OpenType variation tables expect it, then mapped through the
 * font's avar table when it has one (a piecewise-linear map per axis,
 * which the deltas assume). The outline deltas of a
 * glyph are applied to the points a tuple names; the interpolation of
 * unnamed points (IUP) is not done, so a font that leaves most points
 * of a glyph unnamed in its tuples interpolates less smoothly than it
 * should (Noto Serif SC names its points).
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
     * version 1 layout; version 2 keeps it and adds data after it) */
    uint32_t avar_len = 0;
    const uint8_t *avar = fdk__find_table(sf, 0x61766172u /* 'avar' */, &avar_len);
    if (avar && avar_len >= 8 && be16(avar) >= 1 && be16(avar) <= 2 &&
        be16(avar + 6) == n_axes) {
        uint32_t at = 8;
        for (int i = 0; i < n_axes && i < FDK_VAR_MAX_AXES; i++) {
            if (!in_table(avar, avar_len, at, 2))
                break;
            uint16_t pairs = be16(avar + at);
            if (!in_table(avar, avar_len, at + 2, 4u * pairs) || pairs < 2) {
                at += 2;
                continue;
            }
            v->axes[i].avar = avar + at + 2;
            v->axes[i].avar_pairs = pairs;
            at += 2 + 4u * pairs;
        }
    }

    v->gvar = fdk__find_table(sf, 0x67766172u /* 'gvar' */, &v->gvar_len);
    v->hvar = fdk__find_table(sf, 0x48564152u /* 'HVAR' */, &v->hvar_len);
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
    return true;
}

/* --------------------------------------------------------------- axes --- */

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
        a->norm = normalize(a, a->value * 65536.0);
        if (a->norm < -1)
            a->norm = -1;
        if (a->norm > 1)
            a->norm = 1;
        a->norm = avar_map(a, a->norm);
        v->active = false;
        for (int k = 0; k < v->n_axes; k++)
            v->active |= v->axes[k].norm != 0;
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

/* a packed point-number list: the point indices into pts (at most
 * cap); the count, or -1 when malformed or too large */
static int packed_points(const uint8_t *p, uint32_t len, uint16_t *pts, int cap)
{
    if (len < 1)
        return -1;
    uint32_t at = 1, n = p[0];
    if (n == 0)
        return -2; /* a zero count: every point, no numbers follow */
    if (n > (uint32_t)cap)
        return -1;
    uint32_t bytes = packed_size(p, len);
    if (!bytes || bytes > len)
        return -1;
    uint32_t dp = at + (n + 7) / 8;
    uint32_t point = 0;
    for (uint32_t i = 0; i < n; i++) {
        if ((p[at + i / 8] >> (i % 8)) & 1u) {
            point += be16(p + dp);
            dp += 2;
        } else {
            point += p[dp++];
        }
        if (point > 65535)
            return -1;
        pts[i] = (uint16_t)point;
    }
    return (int)n;
}

/* the bytes a packed point list occupies; 0 when malformed */
static uint32_t packed_size(const uint8_t *p, uint32_t len)
{
    if (len < 1)
        return 0;
    uint32_t at = 1, n = p[0];
    if (n == 0)
        return 1; /* every point: the one byte */
    uint32_t control = (n + 7) / 8;
    if (at + control > len)
        return 0;
    uint32_t wide = 0;
    for (uint32_t b = 0; b < control; b++)
        for (uint32_t k = 0; k < 8 && b * 8 + k < n; k++)
            wide += (p[at + b] >> k) & 1u;
    return at + control + wide * 2 + (n - wide);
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

bool fdk__var_gvar(const fdk_var *v, uint16_t gid, double *dx, double *dy, int n_points)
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
    uint16_t shared[2048], pts[2048];
    int n_shared = (header & 0x8000u)
                       ? packed_points(data, (uint32_t)(end - data), shared, 2048)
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
        if (index & 0x2000u) { /* private point numbers */
            n_pts = packed_points(next, (uint32_t)(end - next), pts, 2048);
            if (n_pts == -2)
                n_pts = n_points;
            if (n_pts < 0)
                break;
            which = n_pts == n_points ? NULL : pts;
            next += packed_size(next, (uint32_t)(end - next));
        } else if (index & 0x1000u) { /* shared point numbers */
            if (n_shared < 0)
                continue;
            n_pts = n_shared;
            which = n_shared == n_points ? NULL : shared;
        }
        double scalar = tuple_scalar(v, peak, (index & 0x4000u) ? start : NULL,
                                     (index & 0x4000u) ? fin : NULL);
        if (scalar != 0 && (uint32_t)(end - tdata) >= size && size >= 1) {
            int32_t *d2 = realloc(del, sizeof(int32_t) * 2u * (uint32_t)n_pts);
            if (!d2)
                break;
            del = d2;
            if (packed_deltas(tdata, size, del, 2u * (uint32_t)n_pts)) {
                /* the x deltas of the listed points, then their y deltas */
                for (int i = 0; i < n_pts; i++) {
                    int point = which ? which[i] : i;
                    if (point < n_points) {
                        dx[point] += scalar * del[i];
                        dy[point] += scalar * del[n_pts + i];
                    }
                }
                any = true;
            }
        }
        tdata += size;
        h = next;
    }
    free(del);
    return any;
}

/* --------------------------------------------------------------- HVAR --- */

/* the scalar of a variation region (axisCount axes, three F2DOT14 each) */
static double region_scalar(const fdk_var *v, const uint8_t *region, int axis_count)
{
    double scalar = 1;
    for (int i = 0; i < axis_count; i++, region += 6) {
        double n = i < v->n_axes ? v->axes[i].norm : 0;
        double s = bes16(region) / 16384.0, p = bes16(region + 2) / 16384.0,
               e = bes16(region + 4) / 16384.0;
        if (p == 0) {
            if (n < s || n > e)
                return 0;
            continue;
        }
        if (n == p)
            continue; /* 1 */
        if (n <= s || n >= e)
            return 0;
        double axis = n < p ? (p == s ? 1 : (n - s) / (p - s))
                            : (p == e ? 1 : (n - e) / (p - e));
        scalar *= axis;
    }
    return scalar;
}

double fdk__var_hvar(const fdk_var *v, uint16_t gid)
{
    if (!v || !v->hvar || !v->active)
        return 0;
    const uint8_t *h = v->hvar;
    uint32_t store_off = be32(h + 4), map_off = be32(h + 8);
    if (!in_table(h, v->hvar_len, store_off, 8))
        return 0;
    const uint8_t *st = h + store_off;
    uint32_t region_off = be32(st + 2);
    uint16_t n_data = be16(st + 6);
    uint32_t st_len = v->hvar_len - store_off;
    if (!n_data || !in_table(st, st_len, region_off, 4) ||
        !in_table(st, st_len, 8, 4u * n_data))
        return 0;
    /* the delta set index: through the index map, or the glyph id */
    uint32_t entry = gid, inner_bits = 16;
    if (map_off) {
        if (!in_table(h, v->hvar_len, map_off, 4))
            return 0;
        const uint8_t *m = h + map_off;
        /* entryFormat: bits 0–3 the inner index's bit count minus one,
         * bits 4–5 the entry size in bytes minus one */
        uint8_t fmt = m[1], entry_size = ((fmt >> 4) & 0x03u) + 1;
        uint16_t count = be16(m + 2);
        if (gid >= count || !in_table(m, v->hvar_len - map_off, 4 + (uint32_t)gid * entry_size,
                                      entry_size))
            return 0;
        uint32_t at = 4 + (uint32_t)gid * entry_size;
        entry = entry_size == 1 ? m[at] : entry_size == 2 ? be16(m + at) : be32(m + at);
        inner_bits = (fmt & 0x0Fu) + 1;
    }
    uint32_t outer = entry >> inner_bits, inner = entry & ((1u << inner_bits) - 1);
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
            double scalar = region_scalar(v, regions + 4 + 6u * ri * region_axes, region_axes);
            if (scalar != 0)
                sum += scalar * delta;
        }
    }
    return sum;
}
