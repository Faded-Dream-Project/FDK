/*
 * icc.c — ICC profiles of images: the header and the tags, and the
 * conversion of 8-bit pixels through a profile to sRGB — as
 * colour-managed viewers show an image — for the shapes a profile of a
 * stored picture takes:
 *
 *  - a matrix/TRC RGB profile (the shape of sRGB, Adobe RGB, Display
 *    P3, Rec. 2020 and nearly every display and camera RGB profile):
 *    the decode through the red, green and blue tone reproduction
 *    curves, the matrix to XYZ, a Bradford adaptation of the profile's
 *    white point to sRGB's, the inverse sRGB matrix and the sRGB
 *    encoding;
 *  - a grey profile: the grey curve (kTRC) scales the profile's white
 *    point to XYZ, then the same tail (or a lookup table of one input);
 *  - a lookup-table profile (an A2B0 tag of the lut8, lut16 or lutAtoB
 *    kind: input curves or tables, an optional pre-matrix, a colour
 *    lookup table interpolated as littlecms interpolates it — linearly
 *    over the leading inputs, tetrahedrally over the last three —, the
 *    M curves, an optional matrix, output curves or tables), whose
 *    output is XYZ or L*a*b* in the profile connection space;
 *  - a CMYK profile: a lookup-table profile with four inputs, applied
 *    to the four inks of a CMYK TIFF instead of their plain inversion.
 *
 * The XYZ of the profile connection space is adapted from the profile's
 * media white point (D50 for the lookup-table profiles, as they store
 * it) to sRGB's white with Bradford's matrix, then encoded as sRGB.
 */
#include "fdk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *p;
    size_t n;
    bool ok;
} icc;

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static bool tag(const icc *c, uint32_t sig, const uint8_t **at, size_t *len)
{
    if (c->n < 132)
        return false;
    uint32_t count = be32(c->p + 128);
    if (count > (c->n - 128) / 12)
        return false;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = c->p + 132 + 12 * i;
        if (be32(e) != sig)
            continue;
        uint64_t off = be32(e + 4), size = be32(e + 8);
        if (off > c->n || size > c->n - off)
            return false;
        *at = c->p + off;
        *len = (size_t)size;
        return true;
    }
    return false;
}

/* an XYZ tag: three s15Fixed16 numbers */
static bool xyz_tag(const icc *c, uint32_t sig, double out[3])
{
    const uint8_t *t;
    size_t n;
    if (!tag(c, sig, &t, &n) || n < 20 || be32(t) != 0x58595A20u /* XYZ */)
        return false;
    for (int i = 0; i < 3; i++)
        out[i] = (int32_t)be32(t + 8 + 4 * i) / 65536.0;
    return true;
}

/* the tone reproduction curve of a TRC tag: the linear light of every
 * 8-bit sample (the curve is the decode function) */
typedef struct {
    float y[256];
} trc;

static bool trc_parse(const uint8_t *t, size_t n, trc *out);

static double srgb_encode(double c)
{
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1 / 2.4) - 0.055;
}

static bool trc_tag(const icc *c, uint32_t sig, trc *out)
{
    const uint8_t *t;
    size_t n;
    if (!tag(c, sig, &t, &n))
        return false;
    return trc_parse(t, n, out);
}

/* the data of a curve tag (curv or para) as the curve */
static bool trc_parse(const uint8_t *t, size_t n, trc *out)
{
    if (n < 12)
        return false;
    uint32_t type = be32(t);
    if (type == 0x63757276u /* curv */) {
        uint32_t count = be32(t + 8);
        if (count > (n - 12) / 2)
            return false;
        if (count == 0) {
            for (int v = 0; v < 256; v++)
                out->y[v] = v / 255.0f;
            return true;
        }
        if (count == 1) {
            double g = be16(t + 12) / 256.0;
            if (g <= 0)
                return false;
            for (int v = 0; v < 256; v++)
                out->y[v] = (float)pow(v / 255.0, g);
            return true;
        }
        for (int v = 0; v < 256; v++) {
            double x = v / 255.0 * (count - 1);
            uint32_t i = (uint32_t)x;
            if (i >= count - 1) {
                out->y[v] = be16(t + 12 + 2 * (count - 1)) / 65535.0f;
                continue;
            }
            double f = x - i;
            double a = be16(t + 12 + 2 * i) / 65535.0;
            double b = be16(t + 12 + 2 * (i + 1)) / 65535.0;
            out->y[v] = (float)(a + (b - a) * f);
        }
        return true;
    }
    if (type == 0x70617261u /* para */) {
        if (n < 12)
            return false;
        uint16_t kind = be16(t + 8);
        if (kind > 4)
            return false;
        /* the parameters by function type: 0: X^g; 1: (aX+b)^g or 0;
         * 2: (aX+b)^g + c or c; 3: (aX+b)^g or cX; 4: (aX+b)^g + e or cX + f */
        static const uint8_t n_params[5] = { 1, 3, 4, 5, 7 };
        double pv[7] = { 0, 0, 0, 0, 0, 0, 0 };
        for (int i = 0; i < n_params[kind]; i++) {
            if (12u + 4u * (uint32_t)i + 4 > n)
                return false;
            pv[i] = (int32_t)be32(t + 12 + 4 * i) / 65536.0;
        }
        double g = pv[0], a = kind >= 1 ? pv[1] : 1, b = kind >= 1 ? pv[2] : 0;
        double cc = kind >= 2 ? pv[3] : 0, d = kind >= 3 ? pv[4] : 0;
        double e = kind == 4 ? pv[5] : 0, f = kind == 4 ? pv[6] : 0;
        if (g <= 0 || a == 0)
            return false;
        for (int v = 0; v < 256; v++) {
            double x = v / 255.0, base = a * x + b, y;
            if (kind == 0)
                y = pow(x, g);
            else if (kind == 1)
                y = base > 0 ? pow(base, g) : 0;
            else if (kind == 2)
                y = base > 0 ? pow(base, g) + cc : cc;
            else if (kind == 3)
                y = x >= d ? pow(base, g) : cc * x;
            else
                y = x >= d ? pow(base, g) + e : cc * x + f;
            out->y[v] = (float)y;
        }
        return true;
    }
    return false;
}

typedef struct {
    double m[3][3];
} mat3;

static bool mat3_inv(const mat3 *a, mat3 *out)
{
    const double(*m)[3] = a->m;
    double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                 m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                 m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (fabs(det) < 1e-12)
        return false;
    double inv = 1.0 / det;
    double(*o)[3] = out->m;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            int r1 = (r + 1) % 3, r2 = (r + 2) % 3, c1 = (c + 1) % 3, c2 = (c + 2) % 3;
            o[c][r] = (m[r1][c1] * m[r2][c2] - m[r1][c2] * m[r2][c1]) * inv;
        }
    return true;
}

static mat3 mul(const mat3 *a, const mat3 *b)
{
    mat3 o;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            double s = 0;
            for (int k = 0; k < 3; k++)
                s += a->m[r][k] * b->m[k][c];
            o.m[r][c] = s;
        }
    return o;
}

/* ------------------------------------------------------ lookup tables ---
 * A device-to-PCS pipeline of a lut8 (mft1), lut16 (mft2) or lutAtoB
 * (mAB) tag. Every curve is sampled into 256 entries at v / 255 (the
 * pixels are 8-bit, so the samples are exact at the inputs; the curves
 * after the colour lookup table are interpolated between them). The
 * colour lookup table is interpolated linearly between its grid points
 * in every dimension. */
#define ICC_MAX_CH 4

typedef struct {
    int in, out;              /* channels */
    float *a[ICC_MAX_CH];     /* the input stage: 256 entries a channel, or NULL */
    float *clut;              /* grid[0] * ... * grid[in - 1] * out entries, or NULL */
    int grid[ICC_MAX_CH];
    double pre[3][3];         /* the 3x3 matrix of lut8 and lut16, before the table */
    bool has_pre;
    double matrix[3][4];      /* the 3x4 matrix of lutAtoB, between the M and B curves */
    bool has_matrix;
    float *m[ICC_MAX_CH];     /* the M curves of lutAtoB, or NULL */
    float *b[ICC_MAX_CH];     /* the output stage: `n` entries a channel (the tables of
                               * lut8 and lut16, or 256 samples of the B curves), or NULL */
    int n;
    int pcs;                  /* 'XYZ ' or 'Lab ' */
    double xyz_scale;         /* an XYZ table entry as PCS units: 2 for 16 bits, 255/128 for 8 */
} icc_lut;

static void lut_free(icc_lut *l)
{
    for (int i = 0; i < ICC_MAX_CH; i++) {
        free(l->a[i]);
        free(l->m[i]);
        free(l->b[i]);
    }
    free(l->clut);
    free(l);
}

/* a curve tag (curv or para) sampled into 256 entries at v / 255 */
static bool curve256(const uint8_t *t, size_t n, float *out)
{
    trc tr;
    if (!trc_parse(t, n, &tr))
        return false;
    memcpy(out, tr.y, sizeof tr.y);
    return true;
}

/* the tables of a lut8 or lut16: `count` entries a channel, 8 or 16 bits */
static bool read_tables(const uint8_t *t, size_t n, size_t *pos, int ch, int count, int width,
                        float *out[ICC_MAX_CH])
{
    if (count < 2 || (uint64_t)ch * count * width > n - *pos)
        return false;
    for (int c = 0; c < ch; c++) {
        out[c] = malloc((size_t)count * sizeof **out);
        if (!out[c])
            return false;
        for (int i = 0; i < count; i++) {
            size_t at = *pos + ((size_t)c * count + i) * width;
            out[c][i] = width == 1 ? t[at] / 255.0f : (be16(t + at) / 65535.0f);
        }
    }
    *pos += (size_t)ch * count * width;
    return true;
}

static bool read_clut(const uint8_t *t, size_t n, size_t *pos, icc_lut *l, int width)
{
    size_t points = 1;
    for (int c = 0; c < l->in; c++)
        points *= (size_t)l->grid[c];
    if (points * (size_t)l->out * width > n - *pos)
        return false;
    l->clut = malloc(points * (size_t)l->out * sizeof *l->clut);
    if (!l->clut)
        return false;
    for (size_t i = 0; i < points * (size_t)l->out; i++) {
        size_t at = *pos + i * width;
        uint32_t v = width == 1 ? t[at] : width == 2 ? be16(t + at) : be16(t + at); /* 4: the high half */
        l->clut[i] = v / (width == 1 ? 255.0f : 65535.0f);
    }
    *pos += points * (size_t)l->out * width;
    return true;
}

/* linear interpolation of a table of `count` entries at x in [0, 1];
 * without a table the value itself */
static float table_at(const float *tab, int count, double x)
{
    if (!tab)
        return (float)x;
    double p = x <= 0 ? 0 : x >= 1 ? count - 1 : x * (count - 1);
    int i = (int)p;
    if (i >= count - 1)
        return tab[count - 1];
    double f = p - i;
    return (float)(tab[i] + (tab[i + 1] - tab[i]) * f);
}

/* a lut8 (mft1) or lut16 (mft2) tag */
static icc_lut *read_mft(const uint8_t *t, size_t n, bool eight)
{
    if (n < 48)
        return NULL;
    icc_lut *l = calloc(1, sizeof *l);
    if (!l)
        return NULL;
    l->in = t[8];
    l->out = t[9];
    l->grid[0] = t[10];
    if (l->in < 1 || l->in > ICC_MAX_CH || l->out < 3 || l->out > 3 || l->grid[0] < 2)
        goto bad;
    for (int c = 0; c < l->in; c++)
        l->grid[c] = l->grid[0];
    /* the 3x3 matrix of the tag sits between the input tables and the
     * table; it is the identity in every profile that matters here, and
     * only applies to three inputs */
    bool identity = true;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            l->pre[r][c] = (int32_t)be32(t + 12 + 4 * (3 * r + c)) / 65536.0;
            identity = identity && l->pre[r][c] == (r == c ? 1.0 : 0.0);
        }
    l->has_pre = !identity && l->in == 3;
    l->xyz_scale = eight ? 255.0 / 128 : 2;
    size_t pos = 48;
    int in_count, out_count, width = eight ? 1 : 2;
    if (eight) {
        in_count = out_count = 256;
    } else {
        if (n < 52)
            goto bad;
        in_count = be16(t + 48);
        out_count = be16(t + 50);
        pos = 52;
    }
    if (!read_tables(t, n, &pos, l->in, in_count, width, l->a))
        goto bad;
    if (!read_clut(t, n, &pos, l, width))
        goto bad;
    if (!read_tables(t, n, &pos, l->out, out_count, width, l->b))
        goto bad;
    l->n = out_count;
    return l;
bad:
    lut_free(l);
    return NULL;
}

/* a lutAtoB (mAB) tag: A curves, the table, M curves, a 3x4 matrix,
 * B curves — every stage but the curves may be absent */
static icc_lut *read_mab(const uint8_t *t, size_t n)
{
    if (n < 20)
        return NULL;
    icc_lut *l = calloc(1, sizeof *l);
    if (!l)
        return NULL;
    l->in = t[8];
    l->out = t[9];
    l->xyz_scale = 2;
    if (l->in < 1 || l->in > ICC_MAX_CH || l->out < 3 || l->out > 3)
        goto bad;
    uint32_t b_off = be16(t + 10), m_off = be16(t + 12), mat_off = be16(t + 14), clut_off = be16(t + 16),
             a_off = be16(t + 18);
    if (clut_off) {
        if (clut_off > n || n - clut_off < 33)
            goto bad;
        size_t points = 1;
        for (int c = 0; c < l->in; c++) {
            l->grid[c] = be16(t + clut_off + 2 * c);
            if (l->grid[c] < 2)
                goto bad;
            points *= (size_t)l->grid[c];
        }
        int width = t[clut_off + 32];
        if (width != 1 && width != 2 && width != 4)
            goto bad;
        size_t pos = clut_off + 33; /* the 16 grid points, the precision, the data */
        if (!read_clut(t, n, &pos, l, width))
            goto bad;
    }
    if (a_off) {
        if (a_off > n)
            goto bad;
        for (int c = 0; c < l->in; c++) {
            l->a[c] = malloc(256 * sizeof **l->a);
            if (!l->a[c] || !curve256(t + a_off, n - a_off, l->a[c]))
                goto bad;
        }
    }
    if (m_off) {
        if (m_off > n)
            goto bad;
        for (int c = 0; c < 3; c++) {
            l->m[c] = malloc(256 * sizeof **l->m);
            if (!l->m[c] || !curve256(t + m_off, n - m_off, l->m[c]))
                goto bad;
        }
    }
    if (mat_off) {
        if (mat_off > n || n - mat_off < 48)
            goto bad;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++)
                l->matrix[r][c] = (int32_t)be32(t + mat_off + 4 * (4 * r + c)) / 65536.0;
        l->has_matrix = true;
    }
    if (b_off) {
        if (b_off > n)
            goto bad;
        for (int c = 0; c < l->out; c++) {
            l->b[c] = malloc(256 * sizeof **l->b);
            if (!l->b[c] || !curve256(t + b_off, n - b_off, l->b[c]))
                goto bad;
        }
        l->n = 256;
    }
    return l;
bad:
    lut_free(l);
    return NULL;
}

/* the device values (0..1) through the pipeline to the PCS encoding
 * (0..1 per channel, as the tables hold it) */
static void lut_eval(const icc_lut *l, const double *dev, double *pcs)
{
    double v[ICC_MAX_CH];
    for (int c = 0; c < l->in; c++)
        v[c] = l->a[c] ? table_at(l->a[c], 256, dev[c]) : dev[c];
    if (l->has_pre) {
        double r[3];
        for (int k = 0; k < 3; k++)
            r[k] = l->pre[k][0] * v[0] + l->pre[k][1] * v[1] + l->pre[k][2] * v[2];
        v[0] = r[0];
        v[1] = r[1];
        v[2] = r[2];
    }
    if (l->clut) {
        /* the grid cell and the place in it, per dimension */
        int i0[ICC_MAX_CH];
        double f[ICC_MAX_CH];
        for (int c = 0; c < l->in; c++) {
            double p = v[c] <= 0 ? 0 : v[c] >= 1 ? l->grid[c] - 1 : v[c] * (l->grid[c] - 1);
            i0[c] = (int)p;
            if (i0[c] > l->grid[c] - 2)
                i0[c] = l->grid[c] - 2;
            f[c] = p - i0[c];
        }
        double out[3] = { 0, 0, 0 };
        /* As littlecms interpolates, the de-facto reading of the format:
         * linear over the leading inputs, and a tetrahedron over the last
         * three, its vertices the chain that adds those inputs in the
         * order of their place in the cell (the largest first). A table
         * whose corners are a linear map gives the same result as any
         * other scheme; a 2-point CMYK table does not. Fewer than three
         * inputs are linear throughout. */
        int last[3] = { 0, 1, 2 };
        if (l->in >= 3) {
            for (int k = 0; k < 3; k++)
                last[k] = l->in - 3 + k;
            for (int k = 0; k < 2; k++)
                for (int j = k + 1; j < 3; j++)
                    if (f[last[j]] > f[last[k]]) {
                        int t = last[k];
                        last[k] = last[j];
                        last[j] = t;
                    }
        }
        int lead = l->in >= 3 ? l->in - 3 : l->in;
        for (size_t corner = 0; corner < (size_t)1 << lead; corner++) {
            double w = 1;
            size_t base = 0;
            for (int c = 0; c < lead; c++) {
                bool hi = corner & ((size_t)1 << c);
                w *= hi ? f[c] : 1 - f[c];
                base = base * (size_t)l->grid[c] + (size_t)(i0[c] + hi);
            }
            for (int k = 0; k < (l->in >= 3 ? 4 : 1); k++) {
                /* the chain's k-th vertex: the first k of the sorted inputs
                 * are at the far side of the cell */
                double wk = l->in < 3 ? 1 : k == 0 ? 1 - f[last[0]] : k == 3 ? f[last[2]] : f[last[k - 1]] - f[last[k]];
                if (wk == 0)
                    continue;
                size_t index = base;
                for (int c = lead; c < l->in; c++) {
                    bool far = false;
                    for (int j = 0; j < k; j++)
                        far |= last[j] == c;
                    index = index * (size_t)l->grid[c] + (size_t)(i0[c] + far);
                }
                const float *e = l->clut + index * (size_t)l->out;
                for (int o = 0; o < l->out; o++)
                    out[o] += w * wk * e[o];
            }
        }
        if (l->m[0] || l->m[1] || l->m[2])
            for (int o = 0; o < 3 && o < l->out; o++)
                out[o] = table_at(l->m[o], 256, out[o]);
        if (l->has_matrix) {
            double r[3];
            for (int k = 0; k < 3; k++)
                r[k] = l->matrix[k][0] * out[0] + l->matrix[k][1] * out[1] + l->matrix[k][2] * out[2] +
                       l->matrix[k][3];
            out[0] = r[0];
            out[1] = r[1];
            out[2] = r[2];
        }
        for (int o = 0; o < l->out; o++)
            v[o] = out[o];
    }
    for (int o = 0; o < l->out; o++)
        pcs[o] = l->b[o] ? table_at(l->b[o], l->n, v[o]) : v[o];
}

/* the profile's description, UTF-8 (truncated to fit); false when none */
bool fdk__icc_description(const uint8_t *p, size_t n, char *out, size_t cap)
{
    icc c = { p, n, true };
    const uint8_t *t;
    size_t len;
    if (!tag(&c, 0x64657363u /* desc */, &t, &len) || len < 12)
        return false;
    uint32_t type = be32(t);
    if (type == 0x64657363u) {
        uint32_t count = be32(t + 8);
        if (count > len - 8)
            return false;
        /* the count includes the closing NUL */
        size_t m = count && t[11 + count] == 0 ? count - 1 : count;
        if (m > cap - 1)
            m = cap - 1;
        for (size_t i = 0; i < m; i++)
            out[i] = t[12 + i] >= 32 && t[12 + i] < 127 ? t[12 + i] : '?';
        out[m] = 0;
        return true;
    }
    if (type == 0x6D6C7563u /* mluc */) {
        if (len < 28)
            return false;
        uint32_t count = be32(t + 8);
        if (count > (len - 16) / 12)
            return false;
        /* the first record (the profile's first language) */
        uint32_t slen = be32(t + 20), soff = be32(t + 24);
        if (soff > len || slen > len - soff || slen % 2)
            return false;
        size_t m = 0;
        for (uint32_t i = 0; i < slen / 2 && m + 4 < cap; i++) {
            uint32_t u = be16(t + soff + 2 * i);
            if (!u)
                break;
            if (u < 0x80)
                out[m++] = (char)u;
            else if (u < 0x800) {
                out[m++] = (char)(0xC0 | (u >> 6));
                out[m++] = (char)(0x80 | (u & 0x3F));
            } else {
                out[m++] = (char)(0xE0 | (u >> 12));
                out[m++] = (char)(0x80 | ((u >> 6) & 0x3F));
                out[m++] = (char)(0x80 | (u & 0x3F));
            }
        }
        out[m] = 0;
        return true;
    }
    return false;
}

bool fdk__icc_summary(const uint8_t *p, size_t n, fdk_icc_summary *out)
{
    memset(out, 0, sizeof *out);
    icc c = { p, n, true };
    if (n < 132 || be32(p + 36) != 0x61637370u || be32(p) > n)
        return false;
    out->size = be32(p);
    out->version = be32(p + 8);
    out->device_class = be32(p + 12);
    out->colour_space = be32(p + 16);
    out->pcs = be32(p + 20);
    out->rendering_intent = be32(p + 64);
    fdk__icc_description(p, n, out->description, sizeof out->description);
    bool m = xyz_tag(&c, 0x7258595Au, out->red) && xyz_tag(&c, 0x6758595Au, out->green) &&
             xyz_tag(&c, 0x6258595Au, out->blue);
    out->has_primaries = m;
    if (xyz_tag(&c, 0x77747074u, out->white))
        out->has_white = true;
    else
        memcpy(out->white, (double[3]) { 0.95047, 1.0, 1.08883 }, sizeof out->white);
    /* matrix_rgb: a matrix/TRC RGB profile the loader converts through */
    out->matrix_rgb = m && out->colour_space == 0x52474220u && fdk__icc_matrix_rgb(p, n);
    return true;
}

typedef struct {
    float decode[3][256]; /* the sample to its linear light */
    float encode[4097];   /* linear sRGB to the 8-bit sample */
    mat3 to_srgb;         /* linear light of the profile to linear sRGB */
    bool identity;
    /* the other shapes: a grey curve scaling the white point, or a
     * lookup-table pipeline whose output is XYZ or L*a*b* in the
     * profile connection space, adapted from the white point */
    bool grey, grey_lut;
    icc_lut *lut;
    mat3 pcs_to_srgb;
    double white[3];         /* the profile's media white point */
} icc_transform;

static int icc_encode(const icc_transform *t, double lin);

/* Bradford's adaptation of a white point to sRGB's, as a matrix */
static bool adaptation(const double w[3], mat3 *adapt)
{
    static const mat3 bradford = { { { 0.8951, 0.2664, -0.1614 },
                                     { -0.7502, 1.7135, 0.0367 },
                                     { 0.0389, -0.0685, 1.0296 } } };
    mat3 inv_bradford;
    if (!mat3_inv(&bradford, &inv_bradford))
        return false;
    double sw[3] = { 0.95047, 1.0, 1.08883 };
    double cs[3], cd[3];
    for (int i = 0; i < 3; i++) {
        cs[i] = cd[i] = 0;
        for (int k = 0; k < 3; k++) {
            cs[i] += bradford.m[i][k] * w[k];
            cd[i] += bradford.m[i][k] * sw[k];
        }
        if (cs[i] == 0)
            return false;
    }
    mat3 scale = { { { 0 } } };
    for (int i = 0; i < 3; i++)
        scale.m[i][i] = cd[i] / cs[i];
    *adapt = mul(&inv_bradford, &scale);
    *adapt = mul(adapt, &bradford);
    return true;
}

/* the matrix from the profile connection space (XYZ, relative to a
 * white point) to linear sRGB: the adaptation and the inverse sRGB
 * matrix */
static bool pcs_matrix(const double w[3], mat3 *out)
{
    mat3 adapt;
    if (!adaptation(w, &adapt))
        return false;
    static const mat3 srgb_xyz = { { { 0.4124564, 0.3575761, 0.1804375 },
                                     { 0.2126729, 0.7151522, 0.0721750 },
                                     { 0.0193339, 0.1191920, 0.9503041 } } };
    mat3 xyz_srgb;
    if (!mat3_inv(&srgb_xyz, &xyz_srgb))
        return false;
    *out = mul(&xyz_srgb, &adapt);
    return true;
}

/* a grey or a lookup-table profile (RGB or CMYK device space) */
static icc_transform *icc_build_lut(const uint8_t *p, size_t n, uint32_t space)
{
    icc c = { p, n, true };
    const uint8_t *t;
    size_t len;
    double w[3] = { 0.9642, 1.0, 0.8249 }; /* the PCS illuminant, unless the profile says */
    xyz_tag(&c, 0x77747074u /* wtpt */, w);
    icc_transform *tr = calloc(1, sizeof *tr);
    if (!tr)
        return NULL;
    if (space == 0x47524159u /* GRAY */) {
        if (tag(&c, 0x6B545243u /* kTRC */, &t, &len) && curve256(t, len, tr->decode[0])) {
            tr->grey = true;
        } else {
            /* a grey profile given as a lookup table of one input */
            if (!tag(&c, 0x41324230u /* A2B0 */, &t, &len) || len < 8)
                goto bad;
            uint32_t type = be32(t);
            if (type == 0x6D667431u)
                tr->lut = read_mft(t, len, true);
            else if (type == 0x6D667432u)
                tr->lut = read_mft(t, len, false);
            else if (type == 0x6D414220u)
                tr->lut = read_mab(t, len);
            if (!tr->lut || tr->lut->in != 1)
                goto bad;
            tr->lut->pcs = be32(p + 20);
            if (tr->lut->pcs != 0x58595A20u && tr->lut->pcs != 0x4C616220u)
                goto bad;
            if (tr->lut->pcs == 0x4C616220u /* Lab */) {
                w[0] = 0.9642;
                w[1] = 1.0;
                w[2] = 0.8249;
            }
            tr->grey = true;
            tr->grey_lut = true;
        }
    } else {
        if (!tag(&c, 0x41324230u /* A2B0 */, &t, &len) || len < 8)
            goto bad;
        uint32_t type = be32(t);
        if (type == 0x6D667431u)
            tr->lut = read_mft(t, len, true);
        else if (type == 0x6D667432u)
            tr->lut = read_mft(t, len, false);
        else if (type == 0x6D414220u)
            tr->lut = read_mab(t, len);
        if (!tr->lut)
            goto bad;
        if ((space == 0x52474220u /* RGB */ && tr->lut->in != 3) ||
            (space == 0x434D594Bu /* CMYK */ && tr->lut->in != 4))
            goto bad;
        tr->lut->pcs = be32(p + 20);
        if (tr->lut->pcs != 0x58595A20u && tr->lut->pcs != 0x4C616220u)
            goto bad;
        if (tr->lut->pcs == 0x4C616220u /* Lab */) {
            /* L*a*b* is relative to the PCS illuminant whatever the
             * media white point says */
            w[0] = 0.9642;
            w[1] = 1.0;
            w[2] = 0.8249;
        }
    }
    if (!pcs_matrix(w, &tr->pcs_to_srgb))
        goto bad;
    memcpy(tr->white, w, sizeof tr->white);
    for (int k = 0; k <= 4096; k++)
        tr->encode[k] = (float)roundf(srgb_encode(k / 4096.0) * 255.0);
    return tr;
bad:
    if (tr->lut)
        lut_free(tr->lut);
    free(tr);
    return NULL;
}

static icc_transform *icc_build(const uint8_t *p, size_t n)
{
    icc c = { p, n, true };
    if (n < 132 || be32(p + 36) != 0x61637370u /* acsp */ || be32(p) > n ||
        be32(p + 12) != 0x6D6E7472u /* mntr */ || be32(p + 16) != 0x52474220u /* RGB */)
        return NULL;
    double r[3], g[3], b[3], w[3];
    trc rt, gt, bt;
    if (!xyz_tag(&c, 0x7258595Au, r) || !xyz_tag(&c, 0x6758595Au, g) || !xyz_tag(&c, 0x6258595Au, b) ||
        !trc_tag(&c, 0x72545243u, &rt) || !trc_tag(&c, 0x67545243u, &gt) ||
        !trc_tag(&c, 0x62545243u, &bt))
        return NULL;
    if (!xyz_tag(&c, 0x77747074u /* wtpt */, w)) {
        w[0] = 0.95047;
        w[1] = 1.0;
        w[2] = 1.08883;
    }
    /* the Bradford adaptation of the profile's white to sRGB's */
    static const mat3 bradford = { { { 0.8951, 0.2664, -0.1614 },
                                     { -0.7502, 1.7135, 0.0367 },
                                     { 0.0389, -0.0685, 1.0296 } } };
    mat3 inv_bradford;
    if (!mat3_inv(&bradford, &inv_bradford))
        return NULL;
    double sw[3] = { 0.95047, 1.0, 1.08883 };
    double cs[3], cd[3];
    for (int i = 0; i < 3; i++) {
        cs[i] = cd[i] = 0;
        for (int k = 0; k < 3; k++) {
            cs[i] += bradford.m[i][k] * w[k];
            cd[i] += bradford.m[i][k] * sw[k];
        }
        if (cs[i] == 0)
            return NULL;
    }
    mat3 scale = { { { 0 } } };
    for (int i = 0; i < 3; i++)
        scale.m[i][i] = cd[i] / cs[i];
    mat3 adapt = mul(&inv_bradford, &scale);
    adapt = mul(&adapt, &bradford);
    mat3 rgb_xyz = { { { r[0], g[0], b[0] }, { r[1], g[1], b[1] }, { r[2], g[2], b[2] } } };
    mat3 xyz_rgb;
    if (!mat3_inv(&rgb_xyz, &xyz_rgb))
        return NULL;
    static const mat3 srgb_xyz = { { { 0.4124564, 0.3575761, 0.1804375 },
                                     { 0.2126729, 0.7151522, 0.0721750 },
                                     { 0.0193339, 0.1191920, 0.9503041 } } };
    mat3 xyz_srgb;
    if (!mat3_inv(&srgb_xyz, &xyz_srgb))
        return NULL;
    mat3 to_srgb = mul(&xyz_srgb, &adapt);
    to_srgb = mul(&to_srgb, &rgb_xyz);
    icc_transform *t = malloc(sizeof *t);
    if (!t)
        return NULL;
    t->to_srgb = to_srgb;
    /* the decode tables are the curves themselves */
    const trc *curves[3] = { &rt, &gt, &bt };
    for (int ch = 0; ch < 3; ch++)
        memcpy(t->decode[ch], curves[ch]->y, sizeof t->decode[ch]);
    for (int k = 0; k <= 4096; k++)
        t->encode[k] = (float)roundf(srgb_encode(k / 4096.0) * 255.0);
    t->identity = false;
    return t;
}

static int icc_encode(const icc_transform *t, double lin)
{
    if (lin <= 0)
        return 0;
    double k = lin * 4096.0;
    if (k >= 4096.0)
        return 255;
    int i = (int)k;
    double f = k - i;
    return (int)(t->encode[i] + (t->encode[i + 1] - t->encode[i]) * f + 0.5);
}

bool fdk__icc_matrix_rgb(const uint8_t *p, size_t n)
{
    icc_transform *t = icc_build(p, n);
    if (!t)
        return false;
    free(t);
    return true;
}

bool fdk__icc_applies(const uint8_t *p, size_t n)
{
    if (n < 132 || be32(p) > n)
        return false;
    uint32_t space = be32(p + 16);
    if (space != 0x47524159u /* GRAY */ && space != 0x52474220u /* RGB */)
        return false; /* a CMYK profile applies to the inks of a CMYK picture, not to RGB pixels */
    if (space == 0x52474220u && fdk__icc_matrix_rgb(p, n))
        return true;
    icc_transform *t = icc_build_lut(p, n, space);
    if (!t)
        return false;
    if (t->lut)
        lut_free(t->lut);
    free(t);
    return true;
}

/* the inverse of the L*a*b* function */
static double lab_f_inv(double v)
{
    return v > 6.0 / 29.0 ? v * v * v : (v - 16.0 / 116.0) * 3 * (24.0 / 116.0) * (24.0 / 116.0);
}

/* an XYZ colour of the profile connection space (relative to the
 * profile's white point) to sRGB samples */
static void xyz_to_rgb(const icc_transform *t, double x, double y, double z, int *rgb)
{
    const mat3 *m = &t->pcs_to_srgb;
    double lr = m->m[0][0] * x + m->m[0][1] * y + m->m[0][2] * z;
    double lg = m->m[1][0] * x + m->m[1][1] * y + m->m[1][2] * z;
    double lb = m->m[2][0] * x + m->m[2][1] * y + m->m[2][2] * z;
    rgb[0] = icc_encode(t, lr);
    rgb[1] = icc_encode(t, lg);
    rgb[2] = icc_encode(t, lb);
}

/* the PCS encoding of a lookup table's output (0..1 per channel, XYZ
 * or L*a*b*) to sRGB samples */
static void pcs_to_rgb(const icc_transform *t, const double *pcs, int *rgb)
{
    if (t->lut->pcs == 0x4C616220u /* Lab */) {
        double L = pcs[0] * 100, a = pcs[1] * 255 - 128, b = pcs[2] * 255 - 128;
        double fx = (L + 16) / 116, fy = a / 500 + fx, fz = fx - b / 200;
        xyz_to_rgb(t, 0.9642 * lab_f_inv(fx), lab_f_inv(fy), 0.8249 * lab_f_inv(fz), rgb);
        return;
    }
    double sc = t->lut->xyz_scale;
    xyz_to_rgb(t, pcs[0] * sc, pcs[1] * sc, pcs[2] * sc, rgb);
}

/* the four inks of a CMYK picture (C, M, Y, K bytes per pixel) through
 * a CMYK lookup-table profile to an RGB picture */
bool fdk__icc_apply_cmyk(const uint8_t *profile, size_t n, const uint8_t *cmyk, int w, int h,
                         fdk_image *out)
{
    if (!profile || !cmyk || w <= 0 || h <= 0 || n < 132 || be32(profile + 16) != 0x434D594Bu)
        return false;
    icc_transform *t = icc_build_lut(profile, n, 0x434D594Bu);
    if (!t || !t->lut)
        return false;
    out->pixels = fdk__mem_alloc((size_t)w * h, sizeof *out->pixels);
    if (!out->pixels)
        return false;
    out->w = w;
    out->h = h;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        double dev[4] = { cmyk[4 * i] / 255.0, cmyk[4 * i + 1] / 255.0, cmyk[4 * i + 2] / 255.0,
                          cmyk[4 * i + 3] / 255.0 };
        double pcs[3];
        int rgb[3];
        lut_eval(t->lut, dev, pcs);
        pcs_to_rgb(t, pcs, rgb);
        out->pixels[i] = 0xFF000000u | ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) | (uint32_t)rgb[2];
    }
    lut_free(t->lut);
    free(t);
    return true;
}

/* the pixels through a grey or a lookup-table RGB profile */
static bool icc_apply_lut(const uint8_t *profile, size_t n, fdk_image *img, uint32_t space)
{
    icc_transform *t = icc_build_lut(profile, n, space);
    if (!t)
        return false;
    size_t count = (size_t)img->w * (size_t)img->h;
    if (t->grey) {
        /* a grey pixel (r = g = b) through the grey curve and the white
         * point; a coloured one (a profile that does not match its
         * picture) is reduced to its luma first, as Pillow and most
         * converters do */
        for (size_t i = 0; i < count; i++) {
            uint32_t px = img->pixels[i];
            uint32_t lum = (19595u * ((px >> 16) & 255) + 38470u * ((px >> 8) & 255) + 7471u * (px & 255) + 32768u) >> 16;
            int rgb[3];
            if (t->grey_lut) {
                double dev = lum / 255.0, pcs[3];
                lut_eval(t->lut, &dev, pcs);
                pcs_to_rgb(t, pcs, rgb);
            } else {
                double g = t->decode[0][lum];
                xyz_to_rgb(t, g * t->white[0], g * t->white[1], g * t->white[2], rgb);
            }
            img->pixels[i] = (px & 0xFF000000u) | ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) |
                             (uint32_t)rgb[2];
        }
    } else {
        for (size_t i = 0; i < count; i++) {
            uint32_t px = img->pixels[i];
            double dev[3] = { ((px >> 16) & 255) / 255.0, ((px >> 8) & 255) / 255.0, (px & 255) / 255.0 };
            double pcs[3];
            int rgb[3];
            lut_eval(t->lut, dev, pcs);
            pcs_to_rgb(t, pcs, rgb);
            img->pixels[i] = (px & 0xFF000000u) | ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) |
                             (uint32_t)rgb[2];
        }
    }
    if (t->lut)
        lut_free(t->lut);
    free(t);
    return true;
}

/* the pixels, straight or premultiplied alpha, through the profile */
bool fdk__icc_apply(const uint8_t *profile, size_t n, fdk_image *img)
{
    if (!img || !img->pixels)
        return false;
    icc_transform *t = icc_build(profile, n);
    if (!t) {
        if (n < 132)
            return false;
        uint32_t space = be32(profile + 16);
        if (space != 0x47524159u && space != 0x52474220u)
            return false;
        return icc_apply_lut(profile, n, img, space);
    }
    size_t count = (size_t)img->w * (size_t)img->h;
    for (size_t i = 0; i < count; i++) {
        uint32_t px = img->pixels[i];
        int a = (int)(px >> 24);
        double lr = t->decode[0][(px >> 16) & 255], lg = t->decode[1][(px >> 8) & 255],
               lb = t->decode[2][px & 255];
        double x = t->to_srgb.m[0][0] * lr + t->to_srgb.m[0][1] * lg + t->to_srgb.m[0][2] * lb;
        double y = t->to_srgb.m[1][0] * lr + t->to_srgb.m[1][1] * lg + t->to_srgb.m[1][2] * lb;
        double z = t->to_srgb.m[2][0] * lr + t->to_srgb.m[2][1] * lg + t->to_srgb.m[2][2] * lb;
        int r = icc_encode(t, x), g = icc_encode(t, y), b = icc_encode(t, z);
        img->pixels[i] = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
    free(t);
    return true;
}
