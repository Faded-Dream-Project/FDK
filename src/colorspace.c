/* colorspace.c — colour spaces and their conversion into the canvas's
 * sRGB. See the colour space section of fdk.h for the contract. Every
 * computation runs in double precision; the matrices are derived from
 * each space's primaries and white point (all D65) the standard way. */

#include "fdk_internal.h"

#include <math.h>
#include <string.h>

typedef struct {
    double xy[3][2];        /* the primaries' x and y */
    double gamma;           /* 0 = the sRGB curve; otherwise a pure power */
    bool pq;                /* SMPTE ST 2084 */
} space_def;

/* ITU-R BT.709 / IEC 61966-2-1, DCI-P3 D65, Adobe RGB (1998), BT.2020 */
static const space_def spaces[FDK_COLOR_COUNT] = {
    { { { 0.64, 0.33 }, { 0.30, 0.60 }, { 0.15, 0.06 } }, 0, false },
    { { { 0.64, 0.33 }, { 0.30, 0.60 }, { 0.15, 0.06 } }, 1.0, false },
    { { { 0.680, 0.320 }, { 0.265, 0.690 }, { 0.150, 0.060 } }, 0, false },
    { { { 0.64, 0.33 }, { 0.21, 0.71 }, { 0.15, 0.06 } }, 2.19921875, false },
    { { { 0.708, 0.292 }, { 0.170, 0.797 }, { 0.131, 0.046 } }, 2.4, false },
    { { { 0.708, 0.292 }, { 0.170, 0.797 }, { 0.131, 0.046 } }, 0, true },
};

#define WHITE_X 0.3127
#define WHITE_Y 0.3290
/* ITU-R BT.2408: the reference diffuse white of an HDR reference monitor */
#define DIFFUSE_WHITE_NITS 203.0
#define PQ_MAX_NITS 10000.0

/* the matrix taking RGB in a space to XYZ (columns: the scaled primaries) */
static bool primaries_to_xyz(const space_def *sp, double m[3][3])
{
    double p[3][3]; /* columns: X, Y, Z of each primary at full output */
    for (int i = 0; i < 3; i++) {
        double x = sp->xy[i][0], y = sp->xy[i][1];
        if (!(y > 0.0) || x < 0.0 || x + y > 1.0)
            return false;
        p[0][i] = x / y;
        p[1][i] = 1.0;
        p[2][i] = (1.0 - x - y) / y;
    }
    /* the white point's XYZ */
    double w[3] = { WHITE_X / WHITE_Y, 1.0, (1.0 - WHITE_X - WHITE_Y) / WHITE_Y };
    /* scale each primary so that full output reproduces white: P s = w */
    double det = p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1])
               - p[0][1] * (p[1][0] * p[2][2] - p[1][2] * p[2][0])
               + p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0]);
    if (fabs(det) < 1e-12)
        return false;
    double inv[3][3];
    inv[0][0] = (p[1][1] * p[2][2] - p[1][2] * p[2][1]) / det;
    inv[0][1] = (p[0][2] * p[2][1] - p[0][1] * p[2][2]) / det;
    inv[0][2] = (p[0][1] * p[1][2] - p[0][2] * p[1][1]) / det;
    inv[1][0] = (p[1][2] * p[2][0] - p[1][0] * p[2][2]) / det;
    inv[1][1] = (p[0][0] * p[2][2] - p[0][2] * p[2][0]) / det;
    inv[1][2] = (p[0][2] * p[1][0] - p[0][0] * p[1][2]) / det;
    inv[2][0] = (p[1][0] * p[2][1] - p[1][1] * p[2][0]) / det;
    inv[2][1] = (p[0][1] * p[2][0] - p[0][0] * p[2][1]) / det;
    inv[2][2] = (p[0][0] * p[1][1] - p[0][1] * p[1][0]) / det;
    double s[3];
    for (int i = 0; i < 3; i++) {
        s[i] = inv[i][0] * w[0] + inv[i][1] * w[1] + inv[i][2] * w[2];
        if (!(s[i] > 0.0))
            return false;
    }
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            m[r][c] = p[r][c] * s[c];
    return true;
}

static bool matrix_between(const space_def *from, const space_def *to, double m[3][3])
{
    double a[3][3], b[3][3];
    if (!primaries_to_xyz(from, a) || !primaries_to_xyz(to, b))
        return false;
    /* m = b^-1 a */
    double det = b[0][0] * (b[1][1] * b[2][2] - b[1][2] * b[2][1])
               - b[0][1] * (b[1][0] * b[2][2] - b[1][2] * b[2][0])
               + b[0][2] * (b[1][0] * b[2][1] - b[1][1] * b[2][0]);
    if (fabs(det) < 1e-12)
        return false;
    double inv[3][3];
    inv[0][0] = (b[1][1] * b[2][2] - b[1][2] * b[2][1]) / det;
    inv[0][1] = (b[0][2] * b[2][1] - b[0][1] * b[2][2]) / det;
    inv[0][2] = (b[0][1] * b[1][2] - b[0][2] * b[1][1]) / det;
    inv[1][0] = (b[1][2] * b[2][0] - b[1][0] * b[2][2]) / det;
    inv[1][1] = (b[0][0] * b[2][2] - b[0][2] * b[2][0]) / det;
    inv[1][2] = (b[0][2] * b[1][0] - b[0][0] * b[1][2]) / det;
    inv[2][0] = (b[1][0] * b[2][1] - b[1][1] * b[2][0]) / det;
    inv[2][1] = (b[0][1] * b[2][0] - b[0][0] * b[2][1]) / det;
    inv[2][2] = (b[0][0] * b[1][1] - b[0][1] * b[1][0]) / det;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            m[r][c] = inv[r][0] * a[0][c] + inv[r][1] * a[1][c] + inv[r][2] * a[2][c];
    return true;
}

/* ------------------------------------------------------------ transfer --
 * encoded value in 0..1 to linear light (0..1 for SDR spaces; for PQ the
 * return is the normalised luminance 0..1 = 0..10,000 cd/m²) */
static double decode(const space_def *sp, double v)
{
    if (!(v > 0.0))
        return 0.0;
    if (sp->pq) {
        /* SMPTE ST 2084 EOTF */
        const double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0;
        const double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0, c3 = 2392.0 / 128.0;
        if (v >= 1.0)
            return 1.0;
        double vp = pow(v, 1.0 / m2);
        double n = vp - c1;
        if (n <= 0.0)
            return 0.0;
        double x = n / (c2 - c3 * vp);
        return x > 0.0 ? pow(x, 1.0 / m1) : 0.0;
    }
    if (sp->gamma > 0.0)
        return pow(v, sp->gamma);
    if (v <= 0.04045)
        return v / 12.92;
    return pow((v + 0.055) / 1.055, 2.4);
}

/* linear sRGB to the encoded value */
static double encode_srgb(double e)
{
    if (!(e > 0.0))
        return 0.0;
    if (e >= 1.0)
        return 1.0;
    if (e <= 0.0031308)
        return 12.92 * e;
    return 1.055 * pow(e, 1.0 / 2.4) - 0.055;
}

static bool convert(double rgb[3], const space_def *from)
{
    for (int i = 0; i < 3; i++) {
        if (isnan(rgb[i]))
            return false;
        rgb[i] = decode(from, rgb[i]);
    }
    if (from->pq) {
        /* nits to the diffuse-white scale: 203 cd/m² is 1.0; anything
         * brighter clips when the channels are encoded */
        for (int i = 0; i < 3; i++)
            rgb[i] *= PQ_MAX_NITS / DIFFUSE_WHITE_NITS;
    }
    double m[3][3];
    if (!matrix_between(from, &spaces[FDK_COLOR_SRGB], m))
        return false;
    double out[3];
    for (int r = 0; r < 3; r++)
        out[r] = m[r][0] * rgb[0] + m[r][1] * rgb[1] + m[r][2] * rgb[2];
    for (int r = 0; r < 3; r++)
        rgb[r] = out[r];
    return true;
}

static unsigned byte_of(double linear)
{
    /* clip to the sRGB gamut channel by channel, then encode */
    if (linear < 0.0)
        linear = 0.0;
    if (linear > 1.0)
        linear = 1.0;
    double v = encode_srgb(linear) * 255.0 + 0.5;
    return v > 255.0 ? 255u : (unsigned)v;
}

bool fdk_color_space_name(fdk_color_space space, const char **name)
{
    static const char *const names[FDK_COLOR_COUNT] = {
        "sRGB", "linear sRGB", "Display P3", "Adobe RGB", "Rec. 2020", "Rec. 2100 PQ"
    };
    if (space < 0 || space >= FDK_COLOR_COUNT || !name)
        return false;
    *name = names[space];
    return true;
}

fdk_color fdk_color_in(fdk_color_space space, double r, double g, double b, double a)
{
    if (space < 0 || space >= FDK_COLOR_COUNT)
        return 0;
    double rgb[3] = { r, g, b };
    if (!convert(rgb, &spaces[space]))
        return 0;
    if (!(a > 0.0))
        a = 0.0;
    if (a > 1.0)
        a = 1.0;
    unsigned alpha = (unsigned)(a * 255.0 + 0.5);
    return (uint32_t)(alpha > 255 ? 255u : alpha) << 24 | byte_of(rgb[0]) << 16 |
           byte_of(rgb[1]) << 8 | byte_of(rgb[2]);
}

bool fdk_color_out(fdk_color c, fdk_color_space space, double *r, double *g,
                   double *b, double *a)
{
    if (space < 0 || space >= FDK_COLOR_COUNT || space == FDK_COLOR_REC2100_PQ ||
        !r || !g || !b || !a)
        return false;
    /* decode sRGB to linear, map to the space's primaries, encode with
     * its transfer function */
    double lin[3];
    const unsigned char v[3] = { fdk_color_r(c), fdk_color_g(c), fdk_color_b(c) };
    for (int i = 0; i < 3; i++)
        lin[i] = decode(&spaces[FDK_COLOR_SRGB], v[i] / 255.0);
    double m[3][3];
    if (!matrix_between(&spaces[FDK_COLOR_SRGB], &spaces[space], m))
        return false;
    double out[3];
    for (int i = 0; i < 3; i++)
        out[i] = m[i][0] * lin[0] + m[i][1] * lin[1] + m[i][2] * lin[2];
    const space_def *sp = &spaces[space];
    for (int i = 0; i < 3; i++) {
        /* out-of-gamut components clip before the curve (a negative
         * base has no power) */
        double e = out[i] < 0.0 ? 0.0 : out[i] > 1.0 ? 1.0 : out[i];
        if (sp->gamma > 0.0)
            out[i] = pow(e, 1.0 / sp->gamma);
        else
            out[i] = encode_srgb(e);
    }
    *r = out[0];
    *g = out[1];
    *b = out[2];
    *a = fdk_color_a(c) / 255.0;
    return true;
}

int fdk_image_convert(fdk_image *img, fdk_color_space from)
{
    if (!img || from < 0 || from >= FDK_COLOR_COUNT)
        return -1;
    if (img->w < 1 || img->h < 1)
        return 0;
    if (!img->pixels)
        return -1;
    const space_def *sp = &spaces[from];
    double m[3][3];
    /* every pixel goes through the same chain; the matrix is computed once */
    if (!matrix_between(sp, &spaces[FDK_COLOR_SRGB], m))
        return -1;
    size_t n = (size_t)img->w * (size_t)img->h;
    for (size_t i = 0; i < n; i++) {
        uint32_t px = img->pixels[i];
        double rgb[3] = { fdk_color_r(px) / 255.0, fdk_color_g(px) / 255.0,
                          fdk_color_b(px) / 255.0 };
        for (int k = 0; k < 3; k++)
            rgb[k] = decode(sp, rgb[k]);
        if (sp->pq)
            for (int k = 0; k < 3; k++)
                rgb[k] *= PQ_MAX_NITS / DIFFUSE_WHITE_NITS;
        double out[3];
        for (int r = 0; r < 3; r++)
            out[r] = m[r][0] * rgb[0] + m[r][1] * rgb[1] + m[r][2] * rgb[2];
        img->pixels[i] = (px & 0xff000000u) | byte_of(out[0]) << 16 | byte_of(out[1]) << 8 |
                         byte_of(out[2]);
    }
    return 0;
}
