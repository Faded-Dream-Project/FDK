/*
 * FDK — fonts and text, built in: no FreeType, no fontconfig.
 *
 * TrueType parsing (sfnt collections included), quadratic-outline
 * rasterization with 4x vertical supersampling and nonzero winding, glyph
 * caching, kerning (kern format 0), UTF-8 text layout and a self-reliant
 * system font discovery that walks the standard font directories and the
 * FDK_FONT_PATH override. FDK never bundles fonts — it uses whatever the
 * system already installed.
 *
 * Known limits (Phase 2): CFF/OTF outlines are detected and refused with a
 * clear error (most families ship TrueType outlines as well); kerning via
 * the legacy 'kern' table only (GPOS comes with the shaping phase).
 */
#include "fdk_internal.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ------------------------------------------------------------ sfnt types --- */

typedef struct {
    uint8_t *data;
    size_t size;
    size_t dir; /* table directory offset (non-zero for .ttc faces) */
    uint16_t units_per_em;
    uint16_t num_glyphs;
    uint16_t num_hmetrics;
    int16_t loca_long; /* indexToLocFormat */
    int16_t ascender, descender, line_gap;
    const uint8_t *glyf, *loca, *cmap, *hmtx, *kern;
    uint32_t glyf_len, loca_len, cmap_len, hmtx_len, kern_len;
} ttf_t;

/* TrueType data is big-endian. */
static uint32_t be_u32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static uint16_t be_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

static int16_t be_i16(const uint8_t *p)
{
    return (int16_t)be_u16(p);
}

static const uint8_t *find_table(ttf_t *t, uint32_t tag, uint32_t *len_out)
{
    if (t->size < t->dir + 12)
        return NULL;
    uint16_t num = be_u16(t->data + t->dir + 4);
    const uint8_t *d = t->data + t->dir + 12;
    if ((size_t)num * 16 > t->size - t->dir - 12)
        return NULL;
    for (uint16_t i = 0; i < num; i++) {
        const uint8_t *e = d + (size_t)i * 16;
        if (be_u32(e) == tag) {
            uint32_t off = be_u32(e + 8);
            uint32_t len = be_u32(e + 12);
            const uint8_t *p = t->data + off;
            if (off > t->size || len > t->size - off)
                return NULL;
            if (len_out)
                *len_out = len;
            return p;
        }
    }
    return NULL;
}

static int ttf_parse(ttf_t *t, uint8_t *data, size_t size, int face)
{
    memset(t, 0, sizeof(*t));
    t->data = data;
    t->size = size;

    uint32_t sfnt = be_u32(data);
    if (sfnt == 0x74746366u) { /* 'ttcf' collection */
        if (size < 12)
            goto bad;
        uint32_t faces = be_u32(data + 8);
        if (face < 0 || (uint32_t)face >= faces ||
            12 + 4 * (size_t)face + 4 > size)
            goto bad;
        uint32_t off = be_u32(data + 12 + 4 * (size_t)face);
        if (off >= size)
            goto bad;
        t->dir = off; /* the face's table directory */
        sfnt = be_u32(data + off);
    }
    if (sfnt == 0x4F54544Fu) { /* 'OTTO' — CFF outlines */
        fdk__set_error("font: CFF outlines are not supported yet (Phase 4); "
                       "use a TrueType-outline (.ttf) version of this font");
        return -1;
    }
    if (sfnt != 0x00010000u)
        goto bad;

    const uint8_t *head = find_table(t, 0x68656164u, NULL); /* 'head' */
    const uint8_t *maxp = find_table(t, 0x6D617870u, NULL); /* 'maxp' */
    const uint8_t *hhea = find_table(t, 0x68686561u, NULL); /* 'hhea' */
    if (!head || !maxp || !hhea)
        goto bad;

    t->units_per_em = be_u16(head + 18);
    t->loca_long = be_i16(head + 50);
    t->num_glyphs = be_u16(maxp + 4);
    t->num_hmetrics = be_u16(hhea + 34);
    t->ascender = be_i16(hhea + 4);
    t->descender = be_i16(hhea + 6);
    t->line_gap = be_i16(hhea + 8);
    if (t->units_per_em < 16 || t->units_per_em > 16384 || t->num_glyphs == 0)
        goto bad;
    if (t->num_hmetrics == 0 || t->num_hmetrics > t->num_glyphs)
        t->num_hmetrics = t->num_glyphs;

    t->glyf = find_table(t, 0x676C7966u, &t->glyf_len); /* 'glyf' */
    t->loca = find_table(t, 0x6C6F6361u, &t->loca_len); /* 'loca' */
    t->cmap = find_table(t, 0x636D6170u, &t->cmap_len); /* 'cmap' */
    t->hmtx = find_table(t, 0x686D7478u, &t->hmtx_len); /* 'hmtx' */
    t->kern = find_table(t, 0x6B65726Eu, &t->kern_len); /* 'kern' */
    if (!t->glyf || !t->loca || !t->cmap || !t->hmtx)
        goto bad;
    if (t->loca_len < (uint32_t)(t->num_glyphs + 1) * (t->loca_long ? 4 : 2))
        goto bad;
    if (t->hmtx_len < (uint32_t)t->num_hmetrics * 4)
        goto bad;
    return 0;

bad:
    fdk__set_error("font: not a usable TrueType file");
    return -1;
}

/* ---------------------------------------------------------------- cmap ----- */

static uint32_t fmt4_lookup(const uint8_t *sub, uint32_t len, uint32_t cp);
static uint32_t fmt12_lookup(const uint8_t *sub, uint32_t len, uint32_t cp);

static uint32_t cmap_lookup(const ttf_t *t, uint32_t cp)
{
    const uint8_t *cm = t->cmap;
    if (t->cmap_len < 4)
        return 0;
    uint16_t n = be_u16(cm + 2);
    if ((size_t)n * 8 + 4 > t->cmap_len)
        return 0;
    const uint8_t *bmp = NULL, *full = NULL;
    for (uint16_t i = 0; i < n; i++) {
        const uint8_t *rec = cm + 4 + (size_t)i * 8;
        uint16_t plat = be_u16(rec), enc = be_u16(rec + 2);
        uint32_t off = be_u32(rec + 4);
        if (off + 2 > t->cmap_len)
            continue;
        const uint8_t *sub = cm + off;
        uint16_t fmt = be_u16(sub);
        bool is_full = (plat == 3 && enc == 10) ||
                      (plat == 0 && (enc == 4 || enc == 5 || enc == 6));
        bool is_bmp = (plat == 3 && (enc == 1 || enc == 0)) ||
                      (plat == 0 && (enc == 3 || enc == 1 || enc == 0));
        if (is_full && fmt == 12 && !full)
            full = sub;
        else if (is_bmp && fmt == 4 && !bmp)
            bmp = sub;
    }
    if (full)
        return fmt12_lookup(full, t->cmap_len - (uint32_t)(full - cm), cp);
    if (bmp)
        return fmt4_lookup(bmp, t->cmap_len - (uint32_t)(bmp - cm), cp);
    return 0;
}

/* format 4: segmented maps for the BMP */
static uint32_t fmt4_lookup(const uint8_t *sub, uint32_t len, uint32_t cp)
{
    if (len < 14 || cp > 0xFFFF)
        return 0;
    uint16_t seg_count = be_u16(sub + 6) / 2;
    if (seg_count == 0 || 14 + (size_t)seg_count * 8 > len)
        return 0;
    const uint8_t *end_code = sub + 14;
    const uint8_t *start_code = end_code + (size_t)seg_count * 2 + 2;
    const uint8_t *id_delta = start_code + (size_t)seg_count * 2;
    const uint8_t *id_range = id_delta + (size_t)seg_count * 2;
    for (uint16_t i = 0; i < seg_count; i++) {
        uint16_t end = be_u16(end_code + (size_t)i * 2);
        if (cp > end)
            continue;
        uint16_t start = be_u16(start_code + (size_t)i * 2);
        if (cp < start)
            return 0; /* sorted segments: not present */
        uint16_t delta = be_u16(id_delta + (size_t)i * 2);
        uint16_t range = be_u16(id_range + (size_t)i * 2);
        if (range == 0)
            return (uint16_t)(cp + delta);
        const uint8_t *p = id_range + (size_t)i * 2 + range + (cp - start) * 2;
        if (p + 2 > sub + len)
            return 0;
        uint16_t gid = be_u16(p);
        if (gid == 0)
            return 0;
        return (uint16_t)(gid + delta);
    }
    return 0;
}

/* format 12: segmented coverage for full Unicode */
static uint32_t fmt12_lookup(const uint8_t *sub, uint32_t len, uint32_t cp)
{
    if (len < 16)
        return 0;
    uint32_t groups = be_u32(sub + 12);
    if (16 + (size_t)groups * 12 > len)
        return 0;
    uint32_t lo = 0, hi = groups;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const uint8_t *g = sub + 16 + (size_t)mid * 12;
        uint32_t start = be_u32(g), end = be_u32(g + 4);
        if (cp < start)
            hi = mid;
        else if (cp > end)
            lo = mid + 1;
        else
            return be_u32(g + 8) + (cp - start);
    }
    return 0;
}

/* --------------------------------------------------------------- outlines --- */

typedef struct {
    double x, y; /* font units, y-up */
    bool on;
} gpoint;

typedef struct {
    gpoint *pts;
    int n, cap;
} gcontour;

typedef struct {
    gcontour *c;
    int n, cap;
} outline_t;

static bool outline_reserve(gcontour *c, int n)
{
    if (n <= c->cap)
        return true;
    gpoint *p = realloc(c->pts, (size_t)n * sizeof(gpoint));
    if (!p)
        return false;
    c->pts = p;
    c->cap = n;
    return true;
}

static bool outline_push(outline_t *o, double x, double y, bool on)
{
    if (o->n == o->cap) {
        int cap = o->cap ? o->cap * 2 : 16;
        gcontour *c = realloc(o->c, (size_t)cap * sizeof(gcontour));
        if (!c)
            return false;
        memset(c + o->cap, 0, (size_t)(cap - o->cap) * sizeof(gcontour));
        o->c = c;
        o->cap = cap;
    }
    gcontour *ct = &o->c[o->n++];
    if (!outline_reserve(ct, 4))
        return false;
    ct->pts[0] = (gpoint){ x, y, on };
    ct->n = 1;
    return true;
}

/* append a point to the current contour */
static bool outline_pt(outline_t *o, double x, double y, bool on)
{
    if (o->n == 0)
        return false;
    gcontour *ct = &o->c[o->n - 1];
    if (ct->n == ct->cap && !outline_reserve(ct, ct->n + 1))
        return false;
    ct->pts[ct->n++] = (gpoint){ x, y, on };
    return true;
}

typedef struct {
    double a, b, c, d, e, f; /* x' = a*x + c*y + e; y' = b*x + d*y + f */
} affine_t;

#define AFFINE_ID ((affine_t){ 1.0, 0.0, 0.0, 1.0, 0.0, 0.0 })

static affine_t affine_mul(affine_t m, affine_t n)
{
    /* (m n)(x) — apply m, then n */
    return (affine_t){
        n.a * m.a + n.b * m.c,
        n.a * m.b + n.b * m.d,
        n.c * m.a + n.d * m.c,
        n.c * m.b + n.d * m.d,
        n.e * m.a + n.f * m.c + m.e,
        n.e * m.b + n.f * m.d + m.f,
    };
}

static gpoint affine_pt(affine_t m, gpoint p)
{
    return (gpoint){ m.a * p.x + m.c * p.y + m.e, m.b * p.x + m.d * p.y + m.f,
                     p.on };
}

/* parse one glyph (simple or composite) into contours */
static bool glyph_outlines(const ttf_t *t, uint16_t gid, affine_t m,
                           outline_t *o, int depth)
{
    if (depth > 4)
        return false;
    uint32_t off;
    if (t->loca_long) {
        if ((uint32_t)gid + 1 > t->num_glyphs)
            return false;
        const uint8_t *p = t->loca + (size_t)gid * 4;
        off = be_u32(p);
        uint32_t end = be_u32(p + 4);
        if (end < off || end > t->glyf_len)
            return false;
        if (end == off)
            return true; /* empty glyph */
    } else {
        if ((uint32_t)gid + 1 > t->num_glyphs)
            return false;
        const uint8_t *p = t->loca + (size_t)gid * 2;
        off = (uint32_t)be_u16(p) * 2u;
        uint32_t end = (uint32_t)be_u16(p + 2) * 2u;
        if (end < off || end > t->glyf_len)
            return false;
        if (end == off)
            return true;
    }
    const uint8_t *g = t->glyf + off;
    uint32_t avail = t->glyf_len - off;
    if (avail < 10)
        return false;
    int16_t ncont = be_i16(g);

    if (ncont < 0) {
        /* composite glyph: recursively bake each component */
        const uint8_t *p = g + 10;
        avail -= 10;
        uint16_t flags;
        do {
            if (avail < 4)
                return false;
            flags = be_u16(p);
            uint16_t comp = be_u16(p + 2);
            p += 4;
            avail -= 4;
            double a1 = 0, a2 = 0;
            if (flags & 0x0001u) { /* ARG_1_AND_2_ARE_WORDS */
                if (avail < 4)
                    return false;
                a1 = be_i16(p);
                a2 = be_i16(p + 2);
                p += 4;
                avail -= 4;
            } else {
                if (avail < 2)
                    return false;
                a1 = (int8_t)p[0];
                a2 = (int8_t)p[1];
                p += 2;
                avail -= 2;
            }
            if (!(flags & 0x0002u)) /* ARGS_ARE_XY_VALUES required here */
                return false;
            affine_t tm = AFFINE_ID;
            if (flags & 0x0008u) { /* WE_HAVE_A_SCALE */
                if (avail < 2)
                    return false;
                double s = be_i16(p) / 16384.0;
                tm.a = tm.d = s;
                p += 2;
                avail -= 2;
            } else if (flags & 0x0040u) { /* X_AND_Y_SCALE */
                if (avail < 4)
                    return false;
                tm.a = be_i16(p) / 16384.0;
                tm.d = be_i16(p + 2) / 16384.0;
                p += 4;
                avail -= 4;
            } else if (flags & 0x0080u) { /* TWO_BY_TWO */
                if (avail < 8)
                    return false;
                tm.a = be_i16(p) / 16384.0;
                tm.b = be_i16(p + 2) / 16384.0;
                tm.c = be_i16(p + 4) / 16384.0;
                tm.d = be_i16(p + 6) / 16384.0;
                p += 8;
                avail -= 8;
            }
            tm.e = a1;
            tm.f = a2;
            if (!glyph_outlines(t, comp, affine_mul(tm, m), o, depth + 1))
                return false;
        } while (flags & 0x0020u); /* MORE_COMPONENTS */
        return true;
    }

    if (ncont > 64)
        return false;
    /* simple glyph */
    const uint8_t *p = g + 10;
    avail -= 10;
    if ((uint32_t)ncont * 2 > avail)
        return false;
    uint16_t end_pt[64];
    int npts = 0;
    for (int i = 0; i < ncont; i++) {
        end_pt[i] = be_u16(p + (size_t)i * 2);
        if (end_pt[i] < npts)
            return false;
        npts = end_pt[i] + 1;
    }
    p += (size_t)ncont * 2;
    avail -= (uint32_t)ncont * 2;
    if (npts == 0)
        return true;
    if (avail < 2)
        return false;
    uint16_t instr_len = be_u16(p);
    p += 2 + instr_len;
    if (instr_len > avail - 2)
        return false;
    avail -= 2 + instr_len;
    /* flags */
    uint8_t *flags = malloc((size_t)npts);
    int32_t *xs = malloc((size_t)npts * sizeof(int32_t));
    int32_t *ys = malloc((size_t)npts * sizeof(int32_t));
    if (!flags || !xs || !ys) {
        free(flags);
        free(xs);
        free(ys);
        return false;
    }
    {
        int i = 0;
        while (i < npts) {
            if (avail < 1)
                goto fail;
            uint8_t f = *p++;
            avail--;
            flags[i++] = f;
            if (f & 0x08u) { /* REPEAT */
                if (avail < 1 || i >= npts)
                    goto fail;
                uint8_t rep = *p++;
                avail--;
                while (rep-- && i < npts)
                    flags[i++] = f;
            }
        }
        int32_t v = 0;
        for (int i2 = 0; i2 < npts; i2++) {
            uint8_t f = flags[i2];
            if (f & 0x02u) {
                if (avail < 1)
                    goto fail;
                uint8_t d = *p++;
                avail--;
                v += (f & 0x10u) ? (int32_t)d : -(int32_t)d;
            } else if (!(f & 0x10u)) {
                if (avail < 2)
                    goto fail;
                v += be_i16(p);
                p += 2;
                avail -= 2;
            }
            xs[i2] = v;
        }
        v = 0;
        for (int i2 = 0; i2 < npts; i2++) {
            uint8_t f = flags[i2];
            if (f & 0x04u) {
                if (avail < 1)
                    goto fail;
                uint8_t d = *p++;
                avail--;
                v += (f & 0x20u) ? (int32_t)d : -(int32_t)d;
            } else if (!(f & 0x20u)) {
                if (avail < 2)
                    goto fail;
                v += be_i16(p);
                p += 2;
                avail -= 2;
            }
            ys[i2] = v;
        }
    }
    /* emit contours (transformed) */
    {
        int start = 0;
        bool ok = true;
        for (int i = 0; i < ncont && ok; i++) {
            int end = end_pt[i];
            for (int j = start; j <= end && ok; j++) {
                gpoint q = affine_pt(
                    m, (gpoint){ (double)xs[j], (double)ys[j],
                                 (flags[j] & 0x01u) != 0 });
                if (j == start)
                    ok = outline_push(o, q.x, q.y, q.on); /* new contour */
                else
                    ok = outline_pt(o, q.x, q.y, q.on);
            }
            start = end + 1;
        }
        free(flags);
        free(xs);
        free(ys);
        return ok;
    }
fail:
    free(flags);
    free(xs);
    free(ys);
    return false;
}

static void outline_free(outline_t *o)
{
    for (int i = 0; i < o->n; i++)
        free(o->c[i].pts);
    free(o->c);
    o->c = NULL;
    o->n = o->cap = 0;
}

/* ----------------------------------------------------------- rasterizer --- */

typedef struct {
    uint8_t *bitmap; /* A8 coverage, w*h, y-down */
    int w, h;
    int xoff;  /* pen-relative left bearing, px */
    int yoff;  /* baseline-relative top (positive = above baseline), px */
    int advance;
} glyph_bit;

/*
 * Scanline rasterizer: quadratic Beziers are flattened adaptively, edges
 * are walked per sub-scanline (4x vertical supersampling), coverage is
 * accumulated per pixel with nonzero winding, and the result is clamped.
 */
static void rasterize(outline_t *o, double scale, glyph_bit *out)
{
    memset(out, 0, sizeof(*out));
    if (o->n == 0)
        return;

    /* scale + flip y, compute bounds */
    double xmin = 1e30, xmax = -1e30, ymin = 1e30, ymax = -1e30;
    for (int i = 0; i < o->n; i++) {
        for (int j = 0; j < o->c[i].n; j++) {
            gpoint q = { o->c[i].pts[j].x * scale,
                         o->c[i].pts[j].y * scale, o->c[i].pts[j].on };
            o->c[i].pts[j] = q;
            if (q.x < xmin) xmin = q.x;
            if (q.x > xmax) xmax = q.x;
            if (q.y < ymin) ymin = q.y;
            if (q.y > ymax) ymax = q.y;
        }
    }
    /* tiny floor/ceil (no libm) */
    int x0 = (int)xmin - (xmin < 0 && xmin != (double)(int)xmin) - 1;
    int y0 = (int)ymin - (ymin < 0 && ymin != (double)(int)ymin) - 1;
    int x1 = (int)xmax + (xmax > 0 && xmax != (double)(int)xmax) + 1;
    int y1 = (int)ymax + (ymax > 0 && ymax != (double)(int)ymax) + 1;
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096)
        return;

    uint8_t *cov = calloc((size_t)w * (size_t)h, 1);
    int *accum = calloc((size_t)w, sizeof(int));
    if (!cov || !accum) {
        free(cov);
        free(accum);
        return;
    }

    /* flatten contours to edges (y-down bitmap space). TrueType curves:
     * rotate each contour to start at an on-curve point (a contour may
     * legally start off-curve; if all points are off-curve, treat the
     * first as on-curve), then walk: on-curve -> line, off-curve -> quad
     * to the next on-curve point or the implied midpoint. */
    typedef struct {
        double x0, y0, x1, y1;
    } edge_t;
    edge_t *edges = NULL;
    size_t nedges = 0, cap_edges = 0;
    for (int i = 0; i < o->n; i++) {
        gcontour *ct = &o->c[i];
        if (ct->n < 3)
            continue;
        int first_on = -1;
        for (int j = 0; j < ct->n; j++)
            if (ct->pts[j].on) {
                first_on = j;
                break;
            }
        if (first_on < 0)
            first_on = 0; /* degenerate: all off-curve */

#define FDK_EDGE_PUSH(ax, ay, bx, by)                                        \
    do {                                                                     \
        if (nedges == cap_edges) {                                           \
            cap_edges = cap_edges ? cap_edges * 2 : 512;                     \
            edge_t *ne = realloc(edges, cap_edges * sizeof(edge_t));         \
            if (!ne)                                                         \
                goto done;                                                   \
            edges = ne;                                                       \
        }                                                                    \
        edges[nedges++] = (edge_t){ ax, ay, bx, by };                        \
    } while (0)
#define FDK_QUAD(ax, ay, cxx, cyy, bx, by)                                   \
    do {                                                                     \
        double ex_ = (ax), ey_ = (ay);                                        \
        /* adaptive flattening: steps from the max-norm distance */          \
        double dx_ = (bx) > (ax) ? (bx) - (ax) : (ax) - (bx);                 \
        double dy_ = (by) > (ay) ? (by) - (ay) : (ay) - (by);                 \
        int steps_ = (int)(dx_ > dy_ ? dx_ : dy_) / 2 + 2;                    \
        if (steps_ > 24)                                                      \
            steps_ = 24;                                                      \
        for (int s_ = 1; s_ <= steps_; s_++) {                               \
            double u_ = (double)s_ / steps_;                                  \
            double v_ = 1.0 - u_;                                             \
            double qx_ = v_ * v_ * ex_ + 2 * v_ * u_ * (cxx) + u_ * u_ * (bx); \
            double qy_ = v_ * v_ * ey_ + 2 * v_ * u_ * (cyy) + u_ * u_ * (by); \
            FDK_EDGE_PUSH(ex_, ey_, qx_, qy_);                                \
            ex_ = qx_;                                                        \
            ey_ = qy_;                                                        \
        }                                                                    \
    } while (0)

        {
            gpoint f = ct->pts[first_on];
            double sx = f.x - x0;
            double sy = (double)y1 - f.y;
            bool have_ctrl = false;
            double cx = 0, cy = 0;
            for (int k = 1; k <= ct->n; k++) {
                gpoint p = ct->pts[(first_on + k) % ct->n];
                double x = p.x - x0;
                double y = (double)y1 - p.y;
                if (p.on) {
                    if (have_ctrl)
                        FDK_QUAD(sx, sy, cx, cy, x, y);
                    else
                        FDK_EDGE_PUSH(sx, sy, x, y);
                    sx = x;
                    sy = y;
                    have_ctrl = false;
                } else if (!have_ctrl) {
                    cx = x;
                    cy = y;
                    have_ctrl = true;
                } else {
                    /* implied on-curve midpoint between two controls */
                    double mx = (cx + x) / 2.0, my = (cy + y) / 2.0;
                    FDK_QUAD(sx, sy, cx, cy, mx, my);
                    sx = mx;
                    sy = my;
                    cx = x;
                    cy = y;
                }
            }
        }
#undef FDK_QUAD
#undef FDK_EDGE_PUSH
    }

    /* scan: 16 sub-scanlines per pixel row (4 once left horizontal
     * edges with only four coverage levels — visibly banded) */
    for (int yy = 0; yy < h; yy++) {
        memset(accum, 0, (size_t)w * sizeof(int));
        for (int s = 0; s < 16; s++) {
            double y = (double)yy + (s + 0.5) / 16.0;
            /* crossings */
            double xs[512];
            int dirs[512];
            int n = 0;
            for (size_t e = 0; e < nedges && n < 510; e++) {
                double ya = edges[e].y0, yb = edges[e].y1;
                if ((ya <= y && y < yb) || (yb <= y && y < ya)) {
                    double t = (y - ya) / (yb - ya);
                    xs[n] = edges[e].x0 + t * (edges[e].x1 - edges[e].x0);
                    dirs[n] = (yb > ya) ? 1 : -1;
                    n++;
                }
            }
            /* sort by x (small n; insertion sort) */
            for (int i = 1; i < n; i++) {
                double xk = xs[i];
                int dk = dirs[i];
                int k = i - 1;
                while (k >= 0 && xs[k] > xk) {
                    xs[k + 1] = xs[k];
                    dirs[k + 1] = dirs[k];
                    k--;
                }
                xs[k + 1] = xk;
                dirs[k + 1] = dk;
            }
            /* nonzero winding: fill between winding transitions */
            int winding = 0;
            for (int i = 0; i + 1 < n; i++) {
                winding += dirs[i];
                if (winding == 0)
                    continue;
                double xa = xs[i], xb = xs[i + 1];
                if (xb <= 0 || xa >= w)
                    continue;
                int pa = (int)xa - (xa < 0 && xa != (double)(int)xa);
                int pb = (int)xb + (xb > 0 && xb != (double)(int)xb);
                if (pb < pa)
                    pb = pa;
                if (pa < 0)
                    pa = 0;
                if (pb > w)
                    pb = w;
                for (int p = pa; p < pb; p++) {
                    double left = p > xa ? p : xa;
                    double right = p + 1 < xb ? p + 1 : xb;
                    if (right > left)
                        accum[p] += (int)((right - left) * 16.0);
                }
            }
        }
        for (int p = 0; p < w; p++) {
            /* accum is out of 256 (16 sub-scanlines, each 0..16.0) */
            int c = (accum[p] * 255 + 128) / 256;
            if (c <= 0)
                continue;
            if (c > 255)
                c = 255;
            cov[(size_t)yy * w + p] = (uint8_t)c;
        }
    }
done:
    free(edges);
    free(accum);

    out->bitmap = cov;
    out->w = w;
    out->h = h;
    out->xoff = x0;
    out->yoff = y1; /* bitmap top edge, px above the baseline */
}

/* ------------------------------------------------------------ font object --- */

#define FDK_FONT_CACHE 1024

typedef struct {
    uint16_t gid; /* 0xFFFF = empty slot */
    uint8_t *bitmap;
    int w, h, xoff, yoff, advance;
} fdk_cached_glyph;

struct fdk_font {
    uint8_t *data;
    char family[96];
    char style[32];
    char path[512];
    ttf_t ttf;
    double px;
    double scale;
    int asc, desc, lineh;
    fdk_cached_glyph cache[FDK_FONT_CACHE];
};

static void cached_glyph_free(fdk_cached_glyph *g)
{
    free(g->bitmap);
    g->bitmap = NULL;
    g->gid = 0xFFFF;
}

static void font_clear_cache(fdk_font *f)
{
    for (int i = 0; i < FDK_FONT_CACHE; i++)
        cached_glyph_free(&f->cache[i]);
}

static int scaled_advance(const fdk_font *f, uint32_t gid)
{
    const ttf_t *t = &f->ttf;
    uint16_t idx = gid < t->num_hmetrics ? (uint16_t)gid : t->num_hmetrics - 1;
    uint16_t aw = be_u16(t->hmtx + (size_t)idx * 4);
    return (int)(f->scale * aw + 0.5);
}

static const fdk_cached_glyph *font_glyph(fdk_font *f, uint32_t gid)
{
    if (gid >= f->ttf.num_glyphs)
        gid = 0; /* .notdef */
    fdk_cached_glyph *slot = &f->cache[gid & (FDK_FONT_CACHE - 1)];
    if (slot->gid == (uint16_t)gid && slot->bitmap)
        return slot;

    cached_glyph_free(slot);
    slot->gid = (uint16_t)gid;
    slot->advance = scaled_advance(f, gid);

    outline_t o;
    memset(&o, 0, sizeof(o));
    if (gid != 0 && glyph_outlines(&f->ttf, (uint16_t)gid, AFFINE_ID, &o, 0)) {
        glyph_bit gb;
        rasterize(&o, f->scale, &gb);
        slot->bitmap = gb.bitmap;
        slot->w = gb.w;
        slot->h = gb.h;
        slot->xoff = gb.xoff;
        slot->yoff = gb.yoff;
    }
    outline_free(&o);
    return slot;
}

/* kerning: legacy 'kern' format 0 subtable (GPOS arrives with shaping) */
static int font_kern(const fdk_font *f, uint32_t left, uint32_t right)
{
    const ttf_t *t = &f->ttf;
    if (!t->kern || t->kern_len < 6)
        return 0;
    uint16_t ntables = be_u16(t->kern + 2);
    const uint8_t *kt = t->kern + 4;
    for (uint16_t i = 0; i < ntables; i++) {
        if ((size_t)(kt - t->kern) + 6 > t->kern_len)
            return 0;
        uint16_t length = be_u16(kt + 2);
        uint16_t coverage = be_u16(kt + 4);
        uint8_t format = (uint8_t)(coverage >> 8);
        if (format != 0) { /* only format 0 */
            kt += length ? length : 6;
            continue;
        }
        uint16_t npairs = be_u16(kt + 6);
        const uint8_t *pairs = kt + 14;
        if ((size_t)(kt - t->kern) + 14 + (size_t)npairs * 6 > t->kern_len)
            return 0;
        uint32_t key = left << 16 | right;
        uint32_t lo = 0, hi = npairs;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            const uint8_t *p = pairs + (size_t)mid * 6;
            uint32_t k = (uint32_t)be_u16(p) << 16 | be_u16(p + 2);
            if (k < key)
                lo = mid + 1;
            else if (k > key)
                hi = mid;
            else {
                double d = f->scale * (double)be_i16(p + 4);
                return (int)(d >= 0 ? d + 0.5 : d - 0.5);
            }
        }
        kt += length;
    }
    return 0;
}

/* --------------------------------------------------------------- layout --- */

/* UTF-8 decode; advances *p, returns one codepoint (0 on end, '?' on
 * malformed input) */
static uint32_t utf8_next(const char **p, const char *end)
{
    if (*p >= end)
        return 0;
    const uint8_t *s = (const uint8_t *)*p;
    uint8_t c = *s++;
    if (c < 0x80) {
        *p = (const char *)s;
        return c;
    }
    int extra = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) {
        extra = 1;
        cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        extra = 2;
        cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        extra = 3;
        cp = c & 0x07;
    } else {
        (*p)++;
        return '?';
    }
    if ((size_t)(end - *p) < (size_t)extra + 1) {
        *p = end;
        return '?';
    }
    for (int i = 0; i < extra; i++) {
        uint8_t cc = *s++;
        if ((cc & 0xC0) != 0x80) {
            *p = (const char *)s;
            return '?';
        }
        cp = cp << 6 | (cc & 0x3F);
    }
    *p = (const char *)s;
    return cp;
}

/* harfbuzz bridge (src/hbshape.c): full shaping when the library is
 * present; -1 = unavailable (fall back to the per-code-point path) */
int fdk__hb_shape(const void *data, size_t size, double px,
                  const char *utf8, int len, bool visual,
                  fdk_shaped_glyph *out, size_t max);

size_t fdk_font_shape(const fdk_font *font, const char *utf8, int len,
                      fdk_shaped_glyph *out, size_t max, int flags)
{
    if (!font || !utf8 || !out || max == 0)
        return 0;
    if (len < 0)
        len = (int)strlen(utf8);
    int n = fdk__hb_shape(font->ttf.data, font->ttf.size, font->px, utf8,
                          len, (flags & FDK_SHAPE_VISUAL) != 0, out, max);
    if (n >= 0)
        return (size_t)n;
    /* fallback: one glyph per code point, kern format-0 applied to
     * the predecessor's advance */
    size_t count = 0;
    uint32_t prev = 0xFFFFFFFFu;
    const char *p = utf8;
    const char *end = utf8 + len;
    while (count < max) {
        const char *cluster = p;
        uint32_t cp = utf8_next(&p, end);
        if (cp == 0)
            break;
        uint32_t gid = cmap_lookup(&font->ttf, cp);
        if (gid >= font->ttf.num_glyphs)
            gid = 0;
        if (prev != 0xFFFFFFFFu && count > 0)
            out[count - 1].x_advance += font_kern(font, prev, gid);
        out[count].gid = gid;
        out[count].x_advance = scaled_advance((fdk_font *)font, gid);
        out[count].x_offset = 0;
        out[count].y_offset = 0;
        out[count].cluster = (uint32_t)(cluster - utf8);
        prev = gid;
        count++;
    }
    return count;
}

int fdk_canvas_draw_shaped(fdk_canvas *cv, const fdk_font *font, int x,
                           int y, const fdk_shaped_glyph *glyphs,
                           size_t n, fdk_color color)
{
    if (!cv || !font || !glyphs)
        return x;
    int pen = x;
    for (size_t i = 0; i < n; i++) {
        const fdk_shaped_glyph *sg = &glyphs[i];
        const fdk_cached_glyph *g = font_glyph((fdk_font *)font, sg->gid);
        if (g->bitmap && g->w > 0 && g->h > 0) {
            int gx = pen + sg->x_offset + g->xoff;
            int gy = y - sg->y_offset - g->yoff;
            int x0 = gx > cv->clip_x ? gx : cv->clip_x;
            int y0 = gy > cv->clip_y ? gy : cv->clip_y;
            int x1 = gx + g->w, y1 = gy + g->h;
            if (x1 > cv->clip_x + cv->clip_w)
                x1 = cv->clip_x + cv->clip_w;
            if (y1 > cv->clip_y + cv->clip_h)
                y1 = cv->clip_y + cv->clip_h;
            if (x1 > cv->w)
                x1 = cv->w;
            if (y1 > cv->h)
                y1 = cv->h;
            size_t row = cv->stride / 4;
            uint8_t ca = fdk_color_a(color);
            for (int yy = y0; yy < y1; yy++) {
                const uint8_t *line = g->bitmap + (size_t)(yy - gy) * g->w;
                fdk_color *d = cv->pixels + (size_t)yy * row;
                for (int xx = x0; xx < x1; xx++) {
                    uint8_t a = line[xx - gx];
                    if (!a)
                        continue;
                    uint8_t a2 =
                        ca < 255 ? (uint8_t)((a * ca + 127) / 255) : a;
                    fdk_color src =
                        FDK_RGBA(fdk_color_r(color), fdk_color_g(color),
                                 fdk_color_b(color), a2);
                    d[xx] = fdk__blend_pixel(d[xx], src);
                }
            }
        }
        pen += sg->x_advance;
    }
    return pen;
}

int fdk_canvas_draw_text(fdk_canvas *cv, const fdk_font *font, int x, int y,
                         const char *utf8, int len, fdk_color color)
{
    if (!cv || !font || !utf8)
        return x;
    if (len < 0)
        len = (int)strlen(utf8);
    if (len == 0)
        return x;
    /* ASCII fast path: byte-wise drawing; anything else goes through
     * the shaper (harfbuzz when present, per-code-point fallback) —
     * the input is visual order by contract, so the direction is
     * pinned LTR and harfbuzz never reverses it again */
    bool ascii = true;
    for (const unsigned char *p = (const unsigned char *)utf8;
         p < (const unsigned char *)utf8 + len; p++)
        if (*p >= 0x80) {
            ascii = false;
            break;
        }
    if (!ascii) {
        fdk_shaped_glyph gs[256];
        size_t n = fdk_font_shape(font, utf8, len, gs, 256,
                                  FDK_SHAPE_VISUAL);
        if (n > 0)
            return fdk_canvas_draw_shaped(cv, font, x, y, gs, n, color);
        if (n == 0 && len == 0)
            return x;
        if (len == 0)
            return x;
    }
    const char *p = utf8;
    const char *end = utf8 + len;
    int pen = x;
    uint32_t prev = 0xFFFFFFFFu;
    for (;;) {
        uint32_t cp = utf8_next(&p, end);
        if (cp == 0)
            break;
        uint32_t gid = cmap_lookup(&font->ttf, cp);
        if (gid >= font->ttf.num_glyphs)
            gid = 0;
        if (prev != 0xFFFFFFFFu)
            pen += font_kern(font, prev, gid);
        const fdk_cached_glyph *g = font_glyph((fdk_font *)font, gid);
        if (g->bitmap && g->w > 0 && g->h > 0) {
            int gx = pen + g->xoff;
            int gy = y - g->yoff;
            int x0 = gx > cv->clip_x ? gx : cv->clip_x;
            int y0 = gy > cv->clip_y ? gy : cv->clip_y;
            int x1 = gx + g->w, y1 = gy + g->h;
            if (x1 > cv->clip_x + cv->clip_w)
                x1 = cv->clip_x + cv->clip_w;
            if (y1 > cv->clip_y + cv->clip_h)
                y1 = cv->clip_y + cv->clip_h;
            if (x1 > cv->w)
                x1 = cv->w;
            if (y1 > cv->h)
                y1 = cv->h;
            size_t row = cv->stride / 4;
            uint8_t ca = fdk_color_a(color);
            for (int yy = y0; yy < y1; yy++) {
                const uint8_t *line = g->bitmap + (size_t)(yy - gy) * g->w;
                fdk_color *d = cv->pixels + (size_t)yy * row;
                for (int xx = x0; xx < x1; xx++) {
                    uint8_t a = line[xx - gx];
                    if (!a)
                        continue;
                    uint8_t a2 =
                        ca < 255 ? (uint8_t)((a * ca + 127) / 255) : a;
                    fdk_color src =
                        FDK_RGBA(fdk_color_r(color), fdk_color_g(color),
                                 fdk_color_b(color), a2);
                    d[xx] = fdk__blend_pixel(d[xx], src);
                }
            }
        }
        pen += g->advance;
        prev = gid;
    }
    return pen;
}

int fdk_text_width(const fdk_font *font, const char *utf8, int len)
{
    if (!font || !utf8)
        return 0;
    if (len < 0)
        len = (int)strlen(utf8);
    const char *p = utf8;
    const char *end = utf8 + len;
    int pen = 0;
    uint32_t prev = 0xFFFFFFFFu;
    for (;;) {
        uint32_t cp = utf8_next(&p, end);
        if (cp == 0)
            break;
        uint32_t gid = cmap_lookup(&font->ttf, cp);
        if (gid >= font->ttf.num_glyphs)
            gid = 0;
        if (prev != 0xFFFFFFFFu)
            pen += font_kern(font, prev, gid);
        pen += scaled_advance(font, gid);
        prev = gid;
    }
    return pen;
}

/* ------------------------------------------------------------ name table --- */

/* decode a UTF-16BE name record into ASCII-ish (for family/style display) */
static void name_utf16be(const uint8_t *s, uint16_t len, char *out,
                         size_t cap)
{
    size_t o = 0;
    for (uint16_t i = 0; i + 1 < len && o + 1 < cap; i += 2) {
        uint16_t u = be_u16(s + i);
        char c = '?';
        if (u < 0x80)
            c = (char)u;
        else if (u >= 0xA0 && u < 0x100)
            c = (char)u; /* Latin-1 supplement */
        out[o++] = c;
    }
    while (o > 0 && out[o - 1] == ' ')
        o--;
    out[o] = '\0';
}

static void font_names(const uint8_t *data, size_t size, char *family,
                       size_t family_cap, char *style, size_t style_cap)
{
    ttf_t tmp = { .data = (uint8_t *)data, .size = size };
    family[0] = style[0] = '\0';
    uint32_t len = 0;
    int best_family = 0, best_style = 0;
    const uint8_t *nm = find_table(&tmp, 0x6E616D65u, &len); /* 'name' */
    if (!nm || len < 6)
        return;
    uint16_t count = be_u16(nm + 2);
    uint32_t str_off = be_u16(nm + 4);
    if ((size_t)count * 12 + 6 > len)
        return;
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t *rec = nm + 6 + (size_t)i * 12;
        uint16_t platform = be_u16(rec), enc = be_u16(rec + 2);
        uint16_t lang = be_u16(rec + 4), name_id = be_u16(rec + 6);
        uint16_t slen = be_u16(rec + 8), off = be_u16(rec + 10);
        if (name_id != 1 && name_id != 2 && name_id != 16 && name_id != 17)
            continue;
        /* prefer (3,1) Windows Unicode English, then (1,0) Mac; the
         * typographic IDs 16/17 win over 1/2 */
        int pref = 0;
        if (platform == 3 && enc == 1 && lang == 0x0409u)
            pref = 5; /* Windows Unicode, English: best */
        else if (platform == 3 && enc == 1)
            pref = 3; /* Windows Unicode, any language */
        else if (platform == 1 && enc == 0)
            pref = 2; /* Mac Roman */
        if (!pref)
            continue;
        if (name_id >= 16)
            pref += 4;
        bool want_family = (name_id == 1 || name_id == 16);
        if ((want_family && pref <= best_family) ||
            (!want_family && pref <= best_style))
            continue;
        if (str_off + (uint32_t)off + slen > len)
            continue;
        const uint8_t *str = nm + str_off + off;
        char *dst = want_family ? family : style;
        size_t dcap = want_family ? family_cap : style_cap;
        if (platform == 3)
            name_utf16be(str, slen, dst, dcap);
        else
            snprintf(dst, dcap, "%.*s", slen < dcap * 2 ? slen : 0,
                      (const char *)str);
        if (want_family)
            best_family = pref;
        else
            best_style = pref;
    }
    if (!family[0])
        snprintf(family, family_cap, "%s", "Unknown");
    if (!style[0])
        snprintf(style, style_cap, "%s", "Regular");
}

/* -------------------------------------------------------------- discovery --- */

typedef struct {
    char **paths;
    int n, cap;
} found_paths;

static void found_push(found_paths *f, const char *path)
{
    if (f->n == f->cap) {
        int cap = f->cap ? f->cap * 2 : 256;
        char **p = realloc(f->paths, (size_t)cap * sizeof(char *));
        if (!p)
            return;
        f->paths = p;
        f->cap = cap;
    }
    /* resolve symlinks first: the same face is often reachable through
     * /etc/alternatives and its real path, and counting it twice
     * inflates the font list */
    char *real = realpath(path, NULL);
    const char *want = real ? real : path;
    for (int i = 0; i < f->n; i++)
        if (strcmp(f->paths[i], want) == 0) {
            free(real);
            return;
        }
    char *copy = strdup(want);
    if (copy)
        f->paths[f->n++] = copy;
    free(real);
}

static bool font_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot)
        return false;
    return strcasecmp(dot, ".ttf") == 0 || strcasecmp(dot, ".ttc") == 0;
}

static void scan_dir(const char *dir, found_paths *f, int depth)
{
    if (depth > 6 || f->n >= 4096)
        return;
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    char path[1024];
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >=
            sizeof(path))
            continue;
        struct stat st;
        if (stat(path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            scan_dir(path, f, depth + 1);
        } else if (S_ISREG(st.st_mode) && font_ext(e->d_name)) {
            found_push(f, path);
        }
    }
    closedir(d);
}

static void discover(found_paths *f)
{
    memset(f, 0, sizeof(*f));
    /* FDK_FONT_PATH overrides first, then the standard locations */
    const char *env = getenv("FDK_FONT_PATH");
    if (env && *env) {
        char *copy = strdup(env);
        if (copy) {
            for (char *tok = copy, *next; tok; tok = next) {
                next = strchr(tok, ':');
                if (next)
                    *next++ = '\0';
                if (*tok)
                    scan_dir(tok, f, 0);
            }
            free(copy);
        }
    }
    const char *home = getenv("HOME");
    char dir[512];
    if (home && *home) {
        snprintf(dir, sizeof(dir), "%s/.fonts", home);
        scan_dir(dir, f, 0);
        snprintf(dir, sizeof(dir), "%s/.local/share/fonts", home);
        scan_dir(dir, f, 0);
    }
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        snprintf(dir, sizeof(dir), "%s/fonts", xdg);
        scan_dir(dir, f, 0);
    }
    scan_dir("/usr/share/fonts", f, 0);
    scan_dir("/usr/local/share/fonts", f, 0);
    const char *data_dirs = getenv("XDG_DATA_DIRS");
    if (data_dirs && *data_dirs) {
        char *copy = strdup(data_dirs);
        if (copy) {
            for (char *tok = copy, *next; tok; tok = next) {
                next = strchr(tok, ':');
                if (next)
                    *next++ = '\0';
                if (!*tok)
                    continue;
                snprintf(dir, sizeof(dir), "%s/fonts", tok);
                scan_dir(dir, f, 0);
            }
            free(copy);
        }
    }
}

/* weight and fsSelection from OS/2 (absent tables leave *weight 0) */
static void font_os2(const uint8_t *data, size_t size, int *weight,
                     bool *italic)
{
    *weight = 0;
    *italic = false;
    ttf_t tmp = { .data = (uint8_t *)data, .size = size };
    uint32_t len = 0;
    const uint8_t *os2 = find_table(&tmp, 0x4F532F32u /* 'OS/2' */, &len);
    if (!os2 || len < 64)
        return;
    *weight = (int)be_u16(os2 + 4);
    *italic = (be_u16(os2 + 62) & 0x0001u) != 0; /* ITALIC bit */
}

/* parse one font file into an info record (shared by the enumerate
 * walk and the default-font fast path) */
static bool font_info_from_path(const char *path, fdk_font_info *info)
{
    memset(info, 0, sizeof(*info));
    char family[96] = "", style[32] = "";
    FILE *fp = fopen(path, "rb");
    if (fp) {
        /* the name table can live far into the file (DejaVu's is at
         * ~680KB), so read the whole thing, not a prefix */
        uint8_t *buf = malloc(32u * 1024u * 1024u);
        if (buf) {
            size_t n = fread(buf, 1, 32u * 1024u * 1024u, fp);
            font_names(buf, n, family, sizeof(family), style,
                       sizeof(style));
            font_os2(buf, n, &info->weight, &info->italic_face);
            free(buf);
        }
        fclose(fp);
    }
    snprintf(info->path, sizeof(info->path), "%s", path);
    snprintf(info->family, sizeof(info->family), "%s",
             family[0] ? family : "Unknown");
    snprintf(info->style, sizeof(info->style), "%s",
             style[0] ? style : "Regular");
    return family[0] != '\0';
}

int fdk_font_enumerate(fdk_font_info *out, int max_out)
{
    found_paths f;
    discover(&f);
    int total = f.n;
    int fill = max_out < f.n ? max_out : f.n;
    for (int i = 0; i < fill; i++) {
        fdk_font_info *info = out ? &out[i] : NULL;
        if (info)
            font_info_from_path(f.paths[i], info);
    }
    for (int i = 0; i < f.n; i++)
        free(f.paths[i]);
    free(f.paths);
    return total;
}

/* ------------------------------------------------------------- public API --- */

static int font_apply_size(fdk_font *f, int pixel_height)
{
    if (pixel_height < 4 || pixel_height > 512) {
        fdk__set_error("font: pixel height %d out of range (4..512)",
                       pixel_height);
        return -1;
    }
    f->px = pixel_height;
    f->scale = (double)pixel_height / f->ttf.units_per_em;
    f->asc = (int)(f->scale * f->ttf.ascender + 0.5);
    f->desc = (int)(f->scale * -f->ttf.descender + 0.5);
    f->lineh = f->asc + f->desc +
               (int)(f->scale * f->ttf.line_gap + 0.5);
    if (f->lineh < pixel_height / 2)
        f->lineh = pixel_height; /* fonts with bad metrics */
    font_clear_cache(f);
    return 0;
}

fdk_font *fdk_font_load(const char *path, int face_index, int pixel_height)
{
    if (!path || !*path) {
        fdk__set_error("font: no path given");
        return NULL;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fdk__set_error("font: cannot open %s", path);
        return NULL;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size <= 0 || (unsigned long)size > 64u * 1024u * 1024u) {
        fdk__set_error("font: %s has a bad size", path);
        fclose(fp);
        return NULL;
    }
    uint8_t *data = malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, fp) != (size_t)size) {
        fdk__set_error("font: cannot read %s", path);
        free(data);
        fclose(fp);
        return NULL;
    }
    fclose(fp);

    fdk_font *f = calloc(1, sizeof(*f));
    if (!f) {
        fdk__set_error("font: out of memory");
        free(data);
        return NULL;
    }
    if (ttf_parse(&f->ttf, data, (size_t)size, face_index) != 0) {
        free(data);
        free(f);
        return NULL;
    }
    f->data = data;
    {
        char family[96] = "", style[32] = "";
        font_names(data, (size_t)size, family, sizeof(family), style,
                   sizeof(style));
        snprintf(f->family, sizeof(f->family), "%s", family);
        snprintf(f->style, sizeof(f->style), "%s", style);
    }
    snprintf(f->path, sizeof(f->path), "%s", path);
    for (int i = 0; i < FDK_FONT_CACHE; i++)
        f->cache[i].gid = 0xFFFF;
    if (font_apply_size(f, pixel_height) != 0) {
        fdk_font_destroy(f);
        return NULL;
    }
    return f;
}

/* Families that render symbols, not prose. Picked blindly by directory
 * order they once turned every letter into random glyphs. */
static const char *fdk_non_text_families[] = {
    "Emoji", "Symbol", "Dingbat", "Wingding", "Icon", "Ornament", "Music",
    "Chess", "Braille", "Sign", "Webding", "Ancient", "Aegean", NULL,
};

/* PANOSE family type from OS/2 (offset 32): 2 = text, 3-5 = pictorial,
 * 0/1 = unspecified. Returns true when the font is not a text font. */
static bool font_is_pictorial(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return true; /* cannot check: do not pick it */
    uint8_t hdr[512];
    size_t n = fread(hdr, 1, sizeof(hdr), fp);
    fclose(fp);
    if (n < 12)
        return true;
    uint16_t num = (uint16_t)((hdr[4] << 8) | hdr[5]);
    if ((size_t)num * 16 > n - 12)
        return true;
    for (uint16_t i = 0; i < num; i++) {
        const uint8_t *e = hdr + 12 + (size_t)i * 16;
        if (memcmp(e, "OS/2", 4) == 0) {
            uint32_t off = (uint32_t)e[8] << 24 | (uint32_t)e[9] << 16 |
                           (uint32_t)e[10] << 8 | e[11];
            /* panose sits at OS/2+32; the table is often past 512 bytes,
             * so read it with a second seek */
            FILE *f2 = fopen(path, "rb");
            if (!f2)
                return true;
            uint8_t panose[10];
            if (fseek(f2, (long)(off + 32), SEEK_SET) != 0 ||
                fread(panose, 1, 10, f2) != 10) {
                fclose(f2);
                return false; /* no usable panose: do not reject */
            }
            fclose(f2);
            return panose[0] >= 3 && panose[0] <= 5;
        }
    }
    return false; /* no OS/2: rely on the family name only */
}

static bool font_is_text_font(const fdk_font_info *info)
{
    for (int i = 0; fdk_non_text_families[i]; i++)
        if (strstr(info->family, fdk_non_text_families[i]) ||
            strstr(info->style, fdk_non_text_families[i]))
            return false;
    if (font_is_pictorial(info->path))
        return false;
    return true;
}

/* A regular, upright face — what a default font should be. OS/2
 * metadata decides; without OS/2 fall back to the style name. */
static bool info_is_regular(const fdk_font_info *i)
{
    if (i->weight > 0)
        return i->weight >= 350 && i->weight <= 450 && !i->italic_face;
    return strcasecmp(i->style, "Regular") == 0 ||
           strcasecmp(i->style, "Book") == 0 ||
           strcasecmp(i->style, "Normal") == 0 ||
           strcasecmp(i->style, "Roman") == 0;
}

/* the default font must actually render basic latin text */
static bool font_renders_latin(const fdk_font *f)
{
    static const char probe[] = "FDKaz09:!";
    for (const char *c = probe; *c; c++) {
        uint32_t gid = cmap_lookup(&f->ttf, (uint8_t)*c);
        if (gid == 0)
            return false;
    }
    return scaled_advance(f, cmap_lookup(&f->ttf, 'F')) > 0;
}

/* A candidate must be a text font (never a symbols/pictorial family)
 * and must actually render basic latin. Loads are attempted, so broken
 * files are skipped, not fatal. */
static fdk_font *try_text_font(const fdk_font_info *info, int pixel_height)
{
    if (!font_is_text_font(info))
        return NULL;
    fdk_font *f = fdk_font_load(info->path, 0, pixel_height);
    if (!f)
        return NULL;
    if (!font_renders_latin(f)) {
        fdk_font_destroy(f);
        return NULL;
    }
    return f;
}

fdk_font *fdk_font_load_default(int pixel_height)
{
    /* a degenerate size (0 from an unset scale once reached this and
     * the scaler never terminated); sizes below readable are clamped */
    if (pixel_height < 4)
        pixel_height = 4;
    /* well-known text families, sans first, then mono, then serif */
    static const char *preferred[] = {
        "DejaVu Sans", "Liberation Sans", "Noto Sans", "FreeSans",
        "Ubuntu", "Cantarell", "Roboto", "Arial", "Noto Sans Display",
        "Open Sans", "Source Sans", "Segoe UI",
        "Noto Sans Mono", "DejaVu Sans Mono", "Liberation Mono",
        "Noto Serif", "DejaVu Serif", "Liberation Serif", "FreeSerif",
        "Noto Serif Display", "Source Serif", "Times New Roman",
        NULL,
    };
    /* Fast path: the top preference (DejaVu Sans) is on virtually
     * every Linux and its files are named dejavu*. Parse only those
     * files instead of every font on the system — a full enumeration
     * opens and parses thousands of files, which once made every app
     * take seconds to open. With FDK_FONT_PATH set the search order
     * matters (tests craft directories whose fonts must win over the
     * system's), so the override always takes the full, ordered scan.
     * Missing or broken, the full scan below still decides. */
    if (!getenv("FDK_FONT_PATH")) {
        found_paths f;
        discover(&f);
        for (int i = 0; i < f.n; i++) {
            const char *base = strrchr(f.paths[i], '/');
            base = base ? base + 1 : f.paths[i];
            if (!strcasestr(base, "dejavu"))
                continue;
            fdk_font_info info;
            if (!font_info_from_path(f.paths[i], &info))
                continue;
            if (strcasecmp(info.family, preferred[0]) != 0
                || !info_is_regular(&info))
                continue;
            fdk_font *fast = try_text_font(&info, pixel_height);
            if (fast) {
                for (int k = 0; k < f.n; k++)
                    free(f.paths[k]);
                free(f.paths);
                return fast;
            }
        }
        for (int i = 0; i < f.n; i++)
            free(f.paths[i]);
        free(f.paths);
    }

    /* large systems carry thousands of faces; the Regular one is not
     * necessarily in the first 256 scan slots */
    enum { PICK_SCAN = 4096 };
    fdk_font_info *infos = malloc((size_t)PICK_SCAN * sizeof(*infos));
    if (!infos) {
        fdk__set_error("font: out of memory");
        return NULL;
    }
    int n = fdk_font_enumerate(infos, PICK_SCAN);
    if (n == 0) {
        free(infos);
        fdk__set_error("font: no fonts found on this system "
                       "(set FDK_FONT_PATH)");
        return NULL;
    }
    if (n > PICK_SCAN)
        n = PICK_SCAN;

    /* every tier prefers the family's Regular face: matching a family
     * used to return whichever face the directory walk hit first, and
     * an ExtraCondensed-Bold-Italic is not a default font */
    for (int p = 0; preferred[p]; p++) {
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < n; i++) {
                if (strcasecmp(infos[i].family, preferred[p]) != 0)
                    continue;
                if (pass == 0 && !info_is_regular(&infos[i]))
                    continue;
                fdk_font *f = try_text_font(&infos[i], pixel_height);
                if (f) {
                    free(infos);
                    return f;
                }
            }
        }
    }
    /* families that say they are text fonts; prefer Regular style */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            const char *hay = infos[i].family;
            if (!strstr(hay, "Sans") && !strstr(hay, "Serif") &&
                !strstr(hay, "Mono"))
                continue;
            if (pass == 0 && !info_is_regular(&infos[i]))
                continue;
            fdk_font *f = try_text_font(&infos[i], pixel_height);
            if (f) {
                free(infos);
                return f;
            }
        }
    }
    free(infos);
    /* Nothing text-like on the system: refuse with a clear message
     * instead of silently rendering garbage from an arbitrary font
     * (directory order once picked a symbols font and every letter
     * came out as random glyphs). */
    fdk__set_error("font: no text font found on this system — install "
                   "DejaVu, Liberation or Noto, or set FDK_FONT_PATH");
    return NULL;
}

void fdk_font_destroy(fdk_font *font)
{
    if (!font)
        return;
    font_clear_cache(font);
    free(font->data);
    free(font);
}

int fdk_font_set_size(fdk_font *font, int pixel_height)
{
    if (!font)
        return -1;
    return font_apply_size(font, pixel_height);
}

int fdk_font_ascent(const fdk_font *font)
{
    return font ? font->asc : 0;
}

int fdk_font_descent(const fdk_font *font)
{
    return font ? font->desc : 0;
}

int fdk_font_line_height(const fdk_font *font)
{
    return font ? font->lineh : 0;
}

void fdk_font_get_info(const fdk_font *font, fdk_font_info *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    if (!font)
        return;
    snprintf(out->path, sizeof(out->path), "%s", font->path);
    snprintf(out->family, sizeof(out->family), "%s", font->family);
    snprintf(out->style, sizeof(out->style), "%s", font->style);
}





