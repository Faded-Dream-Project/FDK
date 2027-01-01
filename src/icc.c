/*
 * icc.c — ICC profiles of images: the header and the tags of a matrix/TRC
 * RGB profile (the shape of sRGB, Adobe RGB, Display P3, Rec. 2020 and
 * nearly every display and camera RGB profile), and the conversion of
 * 8-bit RGB pixels through such a profile to sRGB — the decode through
 * the red, green and blue tone reproduction curves, the matrix to XYZ,
 * a Bradford adaptation of the profile's white point to sRGB's, the
 * inverse sRGB matrix and the sRGB encoding — as colour-managed viewers
 * show an image. Profiles of another shape (a lookup-table profile, a
 * CMYK or grey one) are reported but not applied.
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

static double srgb_encode(double c)
{
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1 / 2.4) - 0.055;
}

static bool trc_tag(const icc *c, uint32_t sig, trc *out)
{
    const uint8_t *t;
    size_t n;
    if (!tag(c, sig, &t, &n) || n < 12)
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
} icc_transform;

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

/* the pixels, straight or premultiplied alpha, through the profile */
bool fdk__icc_apply(const uint8_t *profile, size_t n, fdk_image *img)
{
    if (!img || !img->pixels)
        return false;
    icc_transform *t = icc_build(profile, n);
    if (!t)
        return false;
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
