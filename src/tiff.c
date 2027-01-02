/*
 * FDK — TIFF decoder: the baseline strip layout of TIFF 6.0 (either byte
 * order), the common extensions (tiles, deflate, planar configuration)
 * and the JPEG-in-TIFF case of a single strip.
 *
 * A TIFF file is a header (the byte order, the magic 42 and the offset
 * of the first image directory), the data, and image directories. A
 * directory is a list of entries (tag, field type, count, value or the
 * offset of the values) describing one image; only the first is read.
 * The pixels of an image come in strips (rows_per_strip rows each) or in
 * tiles (tile_width by tile_length pixels each), compressed
 * independently: uncompressed, PackBits, LZW or deflate; a strip that
 * holds a complete JPEG stream is decoded by the JPEG decoder.
 *
 * Each strip or tile is unpacked into a sample buffer (one byte per
 * sample for up to 8 bits, two for 16, all the samples of a pixel side
 * by side, or every sample of the image in its own plane for the planar
 * configuration). The horizontal differencing predictor is undone there,
 * and a final pass turns the samples into ARGB pixels by the
 * photometric interpretation: grey (black or white zero), palette, RGB,
 * CMYK or YCbCr, with an extra sample as the alpha channel.
 *
 * Not read: BigTIFF, fax and other legacy compressions, floating point
 * and signed samples, subsampled YCbCr outside JPEG, packed samples with
 * several samples per pixel, orientation, ICC profiles and other
 * metadata.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TIFF_MAX_PIXELS (64u << 20)
#define TIFF_MAX_SAMPLES 16

typedef struct {
    const unsigned char *p;
    size_t n;
    bool big; /* "MM": big-endian values */
} tiff;

typedef struct {
    uint16_t tag, type;
    uint32_t count;
    size_t pos; /* where the values are (inside the file) */
} entry;

static bool fail(const char *why)
{
    fdk__set_error("tiff: %s", why);
    return false;
}

static uint16_t rd16(const tiff *t, size_t pos)
{
    return t->big ? (uint16_t)(t->p[pos] << 8 | t->p[pos + 1])
                  : (uint16_t)(t->p[pos + 1] << 8 | t->p[pos]);
}

static uint32_t rd32(const tiff *t, size_t pos)
{
    return t->big ? (uint32_t)t->p[pos] << 24 | (uint32_t)t->p[pos + 1] << 16 |
                        (uint32_t)t->p[pos + 2] << 8 | t->p[pos + 3]
                  : (uint32_t)t->p[pos + 3] << 24 | (uint32_t)t->p[pos + 2] << 16 |
                        (uint32_t)t->p[pos + 1] << 8 | t->p[pos];
}

static bool in_range(const tiff *t, size_t pos, size_t len)
{
    return pos <= t->n && len <= t->n - pos;
}

/* the first image directory */
static bool read_ifd(const tiff *t, entry **out, int *out_n)
{
    if (!in_range(t, 0, 8) || memcmp(t->p, t->big ? "MM" : "II", 2) != 0 || rd16(t, 2) != 42)
        return fail("not a TIFF image");
    size_t ifd = rd32(t, 4);
    if (!in_range(t, ifd, 2))
        return fail("image directory outside the file");
    int n = rd16(t, ifd);
    if (!in_range(t, ifd + 2, (size_t)n * 12))
        return fail("truncated image directory");
    entry *e = calloc(n ? (size_t)n : 1, sizeof *e);
    if (!e)
        return fail("out of memory");
    static const uint8_t type_size[13] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };
    for (int i = 0; i < n; i++) {
        size_t at = ifd + 2 + (size_t)i * 12;
        e[i].tag = rd16(t, at);
        e[i].type = rd16(t, at + 2);
        e[i].count = rd32(t, at + 4);
        size_t size = e[i].type <= 12 ? (size_t)type_size[e[i].type] * e[i].count : 0;
        e[i].pos = size && size <= 4 ? at + 8 : rd32(t, at + 8);
        if (size && !in_range(t, e[i].pos, size)) {
            free(e);
            return fail("values outside the file");
        }
    }
    *out = e;
    *out_n = n;
    return true;
}

static const entry *find(const entry *e, int n, int tag)
{
    for (int i = 0; i < n; i++)
        if (e[i].tag == tag)
            return &e[i];
    return NULL;
}

/* the `i`th unsigned integer of an entry (BYTE, SHORT, LONG and their
 * signed forms, which wrap around) */
static bool get_uint(const tiff *t, const entry *e, uint32_t i, uint32_t *v)
{
    static const uint8_t sizes[13] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };
    if (!e || e->type > 12 || i >= e->count || !in_range(t, e->pos, ((size_t)i + 1) * sizes[e->type]))
        return false;
    switch (e->type) {
    case 1:
    case 6:
        *v = t->p[e->pos + i];
        return true;
    case 3:
    case 8:
        *v = rd16(t, e->pos + (size_t)i * 2);
        return true;
    case 4:
    case 9:
        *v = rd32(t, e->pos + (size_t)i * 4);
        return true;
    default:
        return false;
    }
}

static bool get_one(const tiff *t, const entry *e, uint32_t *v)
{
    return get_uint(t, e, 0, v);
}

/* ----------------------------------------------------------- strips ---- */

/* PackBits: a signed count n followed by n + 1 literal bytes (n = 0 to
 * 127), or a byte repeated 1 - n times (n = -1 to -127); -128 does
 * nothing. */
static size_t unpack_bits(const unsigned char *in, size_t n, unsigned char *out, size_t cap)
{
    size_t ip = 0, op = 0;
    while (ip < n && op < cap) {
        int count = (int8_t)in[ip++];
        if (count >= 0) {
            size_t len = (size_t)count + 1;
            if (len > n - ip)
                len = n - ip;
            if (len > cap - op)
                len = cap - op;
            memcpy(out + op, in + ip, len);
            ip += len;
            op += len;
            /* a literal run cut short by the output ends the strip */
            if (len != (size_t)count + 1)
                break;
        } else if (count != -128) {
            if (ip >= n)
                break;
            size_t len = (size_t)(1 - count); /* 2 to 128 */
            if (len > cap - op)
                len = cap - op;
            memset(out + op, in[ip++], len);
            op += len;
            if (len != (size_t)(1 - count))
                break;
        }
    }
    return op;
}

/* TIFF LZW: codes most significant first, 9 to 12 bits wide, 256 clears
 * the table and 257 ends the strip; the width grows one code earlier
 * than the table needs (the TIFF convention). Decoding stops when the
 * output is full or the data runs out; what is missing stays zero. */
static size_t unpack_lzw(const unsigned char *in, size_t n, unsigned char *out, size_t cap)
{
    uint16_t prefix[4096];
    uint8_t suffix[4096];
    uint8_t string[4097]; /* the string of a code, built from its last byte */
    int next = 258, width = 9, prev = -1;
    uint32_t acc = 0;
    int bits = 0;
    size_t ip = 0, op = 0;
    while (op < cap) {
        while (bits < width) {
            if (ip >= n)
                return op; /* the strip ends without the end code */
            acc = acc << 8 | in[ip++];
            bits += 8;
        }
        int code = (int)(acc >> (bits - width) & ((1u << width) - 1));
        bits -= width;
        if (code == 257)
            break;
        if (code == 256) {
            next = 258;
            width = 9;
            prev = -1;
            continue;
        }
        if (code > next || (prev < 0 && code >= next))
            return op; /* a code the table does not hold yet */
        /* the string of `code`; when code == next it is the previous
         * string followed by that string's first byte */
        int cur = code == next ? prev : code;
        int root = cur;
        while (root >= 256)
            root = prefix[root];
        size_t len = 0;
        if (code == next)
            string[len++] = (uint8_t)root; /* the appended first byte */
        while (cur >= 256) {
            string[len++] = suffix[cur];
            cur = prefix[cur];
        }
        string[len++] = (uint8_t)cur;
        if (prev >= 0 && next < 4096) {
            prefix[next] = (uint16_t)prev;
            suffix[next] = (uint8_t)root;
            next++;
            if (next + 1 >= (1 << width) && width < 12)
                width++;
        }
        if (len > cap - op)
            len = cap - op;
        for (size_t i = 0; i < len; i++)
            out[op + i] = string[len - 1 - i];
        op += len;
        prev = code;
    }
    return op;
}

/* --------------------------------------------------------- samples ---- */

typedef struct {
    int w, h;
    int bits;     /* bits per sample: 1, 2, 4, 8 or 16 */
    int spp;      /* samples per pixel, 1 to 4 */
    bool planar;  /* every sample in its own plane */
    uint8_t *data;
} samples;

/* the byte offset of sample `c` of pixel (x, y) */
static size_t sample_pos(const samples *s, int x, int y, int c)
{
    size_t bb = s->bits == 16 ? 2 : 1;
    if (s->planar)
        return ((size_t)c * s->h + y) * (size_t)s->w * bb + (size_t)x * bb;
    return ((size_t)y * s->w + x) * (size_t)s->spp * bb + (size_t)c * bb;
}

static uint32_t sample_get(const samples *s, size_t pos, bool big)
{
    if (s->bits != 16)
        return s->data[pos];
    return big ? (uint32_t)s->data[pos] << 8 | s->data[pos + 1]
               : (uint32_t)s->data[pos + 1] << 8 | s->data[pos];
}

/* Copy the rows of an unpacked strip or tile into the sample buffer.
 * `bw` and `bh` are its encoded size (a tile is encoded whole, even at
 * the edge of the image), (x0, y0) where it goes; the bytes of a row
 * in the block are `row_bytes` for up to 8 bits (packed samples, most
 * significant first) or `bw` 16-bit words. */
static void put_block(samples *s, const uint8_t *block, int x0, int y0, int bw, int bh,
                      int plane)
{
    int w = s->w, h = s->h;
    int cols = x0 + bw < w ? bw : w - x0;
    int rows = y0 + bh < h ? bh : h - y0;
    if (cols <= 0 || rows <= 0)
        return;
    int samples_per_px = s->planar ? 1 : s->spp;
    if (s->bits == 16) {
        size_t row_bytes = (size_t)bw * samples_per_px * 2;
        for (int y = 0; y < rows; y++) {
            const uint8_t *src = block + (size_t)y * row_bytes;
            for (int x = 0; x < cols; x++)
                for (int c = 0; c < samples_per_px; c++) {
                    const uint8_t *v = src + ((size_t)x * samples_per_px + c) * 2;
                    size_t dst = sample_pos(s, x0 + x, y0 + y, plane + c);
                    s->data[dst] = v[0];
                    s->data[dst + 1] = v[1];
                }
        }
        return;
    }
    if (s->bits == 8) {
        size_t row_bytes = (size_t)bw * samples_per_px;
        for (int y = 0; y < rows; y++) {
            const uint8_t *src = block + (size_t)y * row_bytes;
            for (int x = 0; x < cols; x++)
                for (int c = 0; c < samples_per_px; c++)
                    s->data[sample_pos(s, x0 + x, y0 + y, plane + c)] = src[(size_t)x * samples_per_px + c];
        }
        return;
    }
    /* 1, 2 or 4 bits packed in bytes, one sample per pixel */
    int per_byte = 8 / s->bits;
    size_t row_bytes = ((size_t)bw + per_byte - 1) / per_byte;
    uint32_t mask = (1u << s->bits) - 1;
    for (int y = 0; y < rows; y++) {
        const uint8_t *src = block + (size_t)y * row_bytes;
        for (int x = 0; x < cols; x++) {
            uint8_t byte = src[x / per_byte];
            int shift = 8 - s->bits - (x % per_byte) * s->bits;
            s->data[sample_pos(s, x0 + x, y0 + y, 0)] = (uint8_t)((byte >> shift) & mask);
        }
    }
}

/* Undo the horizontal differencing predictor (predictor 2) over the
 * rows of one block for one channel: every sample adds the sample before
 * it, starting from zero at the block's left edge (a strip or a tile,
 * never the image). Only 8 and 16 bit samples get here. */
static void unpredict_plane(samples *s, int c, int x0, int y0, int cols, int rows, bool big)
{

        for (int y = y0; y < y0 + rows; y++) {
            uint32_t prev = 0;
            for (int x = x0; x < x0 + cols; x++) {
                size_t pos = sample_pos(s, x, y, c);
                uint32_t v = sample_get(s, pos, big) + prev;
                prev = s->bits == 16 ? v & 0xffff : v & 0xff;
                if (s->bits == 16) {
                    if (big) {
                        s->data[pos] = (uint8_t)(prev >> 8);
                        s->data[pos + 1] = (uint8_t)prev;
                    } else {
                        s->data[pos] = (uint8_t)prev;
                        s->data[pos + 1] = (uint8_t)(prev >> 8);
                    }
                } else {
                    s->data[pos] = (uint8_t)prev;
                }
            }
        }
}

/* ----------------------------------------------------------- colour ---- */

/* set while a CMYK picture decodes to its inks (fdk__tiff_decode_inks)
 * instead of the inverted RGB */
static bool inks_out;

static uint8_t gray8(uint32_t v, int bits)
{
    switch (bits) {
    case 1:
        return (uint8_t)(v ? 255 : 0);
    case 2:
        return (uint8_t)(v * 85);
    case 4:
        return (uint8_t)(v * 17);
    case 16:
        return (uint8_t)(v >> 8);
    default:
        return (uint8_t)v;
    }
}

/* a sample as 16 bits: 16-bit samples as they are, smaller ones scaled
 * (each value v becomes v * 257 at 8 bits, and its 8-bit expansion at
 * fewer bits) */
static uint16_t gray16(uint32_t v, int bits)
{
    switch (bits) {
    case 1:
        return v ? 65535 : 0;
    case 2:
        return (uint16_t)(v * 85 * 257);
    case 4:
        return (uint16_t)(v * 17 * 257);
    case 16:
        return (uint16_t)v;
    default:
        return (uint16_t)(v * 257);
    }
}

/* the colour tables of a palette image, scaled to 8 bits and kept at
 * the 16 bits of the file */
static bool read_cmap(const tiff *t, const entry *e, int bits, uint8_t cmap[3][256],
                      uint16_t cmap16[3][256])
{
    if (!e || e->type != 3 || e->count != 3u << bits)
        return false;
    for (int i = 0; i < 3 << bits; i++) {
        uint32_t v;
        if (!get_uint(t, e, i, &v))
            return false;
        cmap[i >> bits][i & ((1u << bits) - 1)] = (uint8_t)(v >> 8);
        cmap16[i >> bits][i & ((1u << bits) - 1)] = (uint16_t)v;
    }
    return true;
}

static uint32_t pixel(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | b;
}

static uint8_t clamp8(int v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static uint32_t clamp16(int64_t v)
{
    return (uint32_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
}

/* the alpha sample as a byte (255 without an alpha channel) */
static uint8_t alpha8(const samples *s, int x, int y, int alpha_sample, int bits, bool big)
{
    if (alpha_sample < 0)
        return 255;
    return gray8(sample_get(s, sample_pos(s, x, y, alpha_sample), big), bits);
}

/* A colour byte under an alpha sample: a premultiplied colour (associated
 * alpha) is scaled back up; an unassociated one is kept as it is. */
static uint8_t unassociate(uint8_t c, uint32_t alpha_sample, int bits, bool associated)
{
    if (!associated)
        return c;
    uint8_t a = gray8(alpha_sample, bits);
    if (a == 255)
        return c;
    unsigned v = (unsigned)c * 255 / (a ? a : 1);
    return (uint8_t)(v > 255 ? 255 : v);
}

/* The samples of one pixel as ARGB. `alpha_sample` is -1 when the image
 * has no alpha channel; `associated` says the colour is premultiplied. */
static uint32_t to_pixel(const samples *s, int x, int y, int photo, int alpha_sample,
                         bool associated, const uint8_t cmap[3][256], bool big)
{
    int bits = s->bits;
    if (photo == 0 || photo == 1) {
        uint32_t v = sample_get(s, sample_pos(s, x, y, 0), big);
        uint8_t g = gray8(v, bits);
        if (photo == 0)
            g = (uint8_t)(255 - g);
        if (alpha_sample >= 0)
            g = unassociate(g, sample_get(s, sample_pos(s, x, y, alpha_sample), big), bits, associated);
        return pixel(g, g, g, alpha8(s, x, y, alpha_sample, bits, big));
    }
    if (photo == 3) {
        uint32_t v = sample_get(s, sample_pos(s, x, y, 0), big);
        if (v >= 256)
            v = 255;
        return pixel(cmap[0][v], cmap[1][v], cmap[2][v], 255);
    }
    if (photo == 2 || photo == 5 || photo == 6) {
        uint32_t c[4];
        for (int i = 0; i < s->spp; i++)
            c[i] = sample_get(s, sample_pos(s, x, y, i), big);
        uint8_t rgb[3];
        if (photo == 5) {
            /* CMYK: the ink coverage times the black plate */
            uint32_t k = bits == 16 ? c[3] >> 8 : c[3];
            for (int i = 0; i < 3; i++) {
                uint32_t v = bits == 16 ? c[i] >> 8 : c[i];
                uint32_t ink = v * k / 255;
                rgb[i] = (uint8_t)(255 - ink);
            }
        } else if (photo == 6) {
            /* YCbCr with the JFIF ranges, as the JPEG decoder converts */
            int cb = (int)gray8(c[1], bits) - 128, cr = (int)gray8(c[2], bits) - 128;
            int yv = (int)gray8(c[0], bits);
            rgb[0] = clamp8((yv * 65536 + 91881 * cr + 32768) >> 16);
            rgb[1] = clamp8((yv * 65536 - 22554 * cb - 46802 * cr + 32768) >> 16);
            rgb[2] = clamp8((yv * 65536 + 116130 * cb + 32768) >> 16);
        } else {
            for (int i = 0; i < 3; i++)
                rgb[i] = bits == 16 ? (uint8_t)(c[i] >> 8) : (uint8_t)c[i];
        }
        if (alpha_sample >= 0)
            for (int i = 0; i < 3; i++)
                rgb[i] = unassociate(rgb[i], sample_get(s, sample_pos(s, x, y, alpha_sample), big), bits,
                                     associated);
        return pixel(rgb[0], rgb[1], rgb[2], alpha8(s, x, y, alpha_sample, bits, big));
    }
    return 0;
}

/* The samples of one pixel as 16-bit R, G, B, A (straight), at the
 * depth of the file: the 16-bit form of to_pixel. */
static void to_pixel16(const samples *s, int x, int y, int photo, int alpha_sample,
                       bool associated, const uint16_t cmap16[3][256], bool big,
                       uint16_t out[4])
{
    int bits = s->bits;
    uint32_t a = alpha_sample >= 0 ? gray16(sample_get(s, sample_pos(s, x, y, alpha_sample), big), bits)
                                   : 65535;
    if (photo == 0 || photo == 1) {
        uint32_t g = gray16(sample_get(s, sample_pos(s, x, y, 0), big), bits);
        if (photo == 0)
            g = 65535 - g;
        if (alpha_sample >= 0 && associated && a != 65535) {
            uint64_t v = (uint64_t)g * 65535 / (a ? a : 1);
            g = v > 65535 ? 65535 : (uint32_t)v;
        }
        out[0] = out[1] = out[2] = (uint16_t)g;
        out[3] = (uint16_t)a;
        return;
    }
    if (photo == 3) {
        uint32_t v = sample_get(s, sample_pos(s, x, y, 0), big);
        if (v >= 256)
            v = 255;
        out[0] = cmap16[0][v];
        out[1] = cmap16[1][v];
        out[2] = cmap16[2][v];
        out[3] = 65535;
        return;
    }
    if (photo == 5 && inks_out) {
        /* the inks themselves, for a CMYK profile to convert */
        for (int i = 0; i < 4; i++)
            out[i] = i < s->spp ? gray16(sample_get(s, sample_pos(s, x, y, i), big), bits) : 0;
        return;
    }
    if (photo == 2 || photo == 5 || photo == 6) {
        uint32_t c[4];
        for (int i = 0; i < s->spp && i < 4; i++)
            c[i] = sample_get(s, sample_pos(s, x, y, i), big);
        uint32_t rgb[3] = { 0, 0, 0 };
        if (photo == 5) {
            /* CMYK: the ink coverage times the black plate */
            uint32_t k = gray16(c[3], bits);
            for (int i = 0; i < 3; i++) {
                uint32_t ink = (uint32_t)((uint64_t)gray16(c[i], bits) * k / 65535);
                rgb[i] = 65535 - ink;
            }
        } else if (photo == 6) {
            /* YCbCr with the JFIF ranges, the matrix of the 8-bit
             * conversion on the 16-bit samples */
            int64_t cb = (int64_t)gray16(c[1], bits) - 32768, cr = (int64_t)gray16(c[2], bits) - 32768;
            int64_t yv = gray16(c[0], bits);
            rgb[0] = clamp16((yv * 65536 + 91881 * cr + 32768) >> 16);
            rgb[1] = clamp16((yv * 65536 - 22554 * cb - 46802 * cr + 32768) >> 16);
            rgb[2] = clamp16((yv * 65536 + 116130 * cb + 32768) >> 16);
        } else {
            for (int i = 0; i < 3; i++)
                rgb[i] = gray16(c[i], bits);
        }
        if (alpha_sample >= 0 && associated && a != 65535)
            for (int i = 0; i < 3; i++) {
                uint64_t v = (uint64_t)rgb[i] * 65535 / (a ? a : 1);
                rgb[i] = v > 65535 ? 65535 : (uint32_t)v;
            }
        out[0] = (uint16_t)rgb[0];
        out[1] = (uint16_t)rgb[1];
        out[2] = (uint16_t)rgb[2];
        out[3] = (uint16_t)a;
        return;
    }
    out[0] = out[1] = out[2] = out[3] = 0;
}

/* The JPEG stream of one block, with the shared tables (if any) in
 * front of it, decoded by the JPEG decoder */
static bool decode_jpeg_block(const unsigned char *data, size_t len, const unsigned char *tables,
                              size_t tables_len, fdk_image *out)
{
    unsigned char *joined = NULL;
    bool ok;
    if (tables_len) {
        if (len >= 2 && data[0] == 0xff && data[1] == 0xd8) {
            data += 2; /* the block's SOI: the tables bring one */
            len -= 2;
        }
        joined = malloc(tables_len + len);
        if (!joined)
            return fail("out of memory");
        memcpy(joined, tables, tables_len);
        memcpy(joined + tables_len, data, len);
        data = joined;
        len += tables_len;
    }
    ok = fdk__jpeg_decode(data, len, out);
    if (!ok) {
        char reason[256];
        snprintf(reason, sizeof reason, "%s", fdk_last_error());
        fdk__set_error("tiff: the embedded JPEG does not decode (%s)", reason);
    }
    free(joined);
    return ok;
}

/* ------------------------------------------------------------ decode ---- */

/* The decode proper: into an 8-bit picture (img, img16 NULL), or into a
 * picture with 16-bit samples (img16, img NULL) where the 16-bit
 * samples of the file are kept as they are. */
static bool tiff_decode(const uint8_t *p, size_t n, fdk_image *img, fdk_image16 *img16)
{
    if (img) {
        img->pixels = NULL;
        img->w = img->h = 0;
    } else {
        img16->pixels = NULL;
        img16->w = img16->h = 0;
    }
    if (!p || n < 8)
        return fail("not a TIFF image");
    tiff t = { p, n, p[0] == 'M' };
    entry *e = NULL;
    int ne = 0;
    if (!read_ifd(&t, &e, &ne))
        return false;
    bool ok = false;
    uint8_t cmap[3][256] = { { 0 } };
    uint16_t cmap16[3][256] = { { 0 } };
    uint8_t *block = NULL;
    samples s = { 0 };

    uint32_t w, h, v;
    if (!get_one(&t, find(e, ne, 256), &w) || !get_one(&t, find(e, ne, 257), &h) || !w || !h) {
        fail("missing image size");
        goto done;
    }
    if ((uint64_t)w * h > TIFF_MAX_PIXELS) {
        fail("image too large");
        goto done;
    }
    s.w = (int)w;
    s.h = (int)h;
    const entry *bits_e = find(e, ne, 258);
    s.bits = 1; /* the default of the specification */
    if (bits_e) {
        if (!get_one(&t, bits_e, &v))
            goto bad_bits;
        s.bits = (int)v;
        for (uint32_t i = 1; i < bits_e->count; i++) {
            uint32_t other;
            if (!get_uint(&t, bits_e, i, &other) || other != v)
                goto bad_bits;
        }
    }
    if (s.bits != 1 && s.bits != 2 && s.bits != 4 && s.bits != 8 && s.bits != 16)
        goto bad_bits;
    goto bits_ok;
bad_bits:
    fail("unsupported bits per sample");
    goto done;
bits_ok:
    uint32_t compression = 1;
    get_one(&t, find(e, ne, 259), &compression);
    uint32_t photo = 0;
    bool have_photo = get_one(&t, find(e, ne, 262), &photo);
    uint32_t spp = 1;
    get_one(&t, find(e, ne, 277), &spp);
    if (spp < 1 || spp > TIFF_MAX_SAMPLES) {
        fail("unsupported samples per pixel");
        goto done;
    }
    s.spp = (int)spp;
    uint32_t predictor = 1;
    get_one(&t, find(e, ne, 317), &predictor);
    uint32_t planar = 1;
    get_one(&t, find(e, ne, 284), &planar);
    s.planar = planar == 2;
    uint32_t sample_format = 1;
    get_one(&t, find(e, ne, 339), &sample_format);
    const entry *extra = find(e, ne, 338);
    int alpha_sample = -1;
    bool associated = false;
    if (photo == 2 && s.spp > 3 && extra && extra->count >= 1) {
        uint32_t kind = 0;
        get_one(&t, extra, &kind);
        alpha_sample = 3;
        associated = kind != 2;
    } else if ((photo == 0 || photo == 1) && s.spp > 1 && extra && extra->count >= 1) {
        uint32_t kind = 0;
        get_one(&t, extra, &kind);
        alpha_sample = 1;
        associated = kind != 2;
    }
    if (photo == 3) {
        if (!read_cmap(&t, find(e, ne, 320), s.bits, cmap, cmap16)) {
            fail("palette image without a colour map");
            goto done;
        }
    }
    if (!have_photo) {
        fail("missing photometric interpretation");
        goto done;
    }
    if (sample_format != 1) {
        fail("signed or floating point samples are not supported");
        goto done;
    }
    if (predictor != 1 && predictor != 2) {
        fail("unsupported predictor");
        goto done;
    }
    /* the differencing predictor belongs to LZW (and, by extension,
     * deflate); other compressions store plain samples whatever the tag
     * says, as libtiff does */
    if (predictor == 2 && compression != 5 && compression != 8 && compression != 32946)
        predictor = 1;
    if (predictor == 2 && s.bits < 8) {
        fail("differencing predictor with packed samples");
        goto done;
    }
    if (s.bits < 8 && s.spp > 1) {
        fail("packed samples with several samples per pixel");
        goto done;
    }
    if (compression != 7 && (photo == 2 || photo == 5 || photo == 6) && s.spp < (photo == 5 ? 4 : 3)) {
        fail("too few samples for the photometric interpretation");
        goto done;
    }
    if (compression != 7 && photo == 6) {
        const entry *sub = find(e, ne, 530);
        uint32_t sx = 2, sy = 2;
        if (sub) {
            if (!get_uint(&t, sub, 0, &sx) || !get_uint(&t, sub, 1, &sy)) {
                fail("bad YCbCr subsampling");
                goto done;
            }
        }
        if (sx != 1 || sy != 1) {
            fail("subsampled YCbCr is not supported");
            goto done;
        }
        if (s.spp != 3) {
            fail("YCbCr image without three samples");
            goto done;
        }
    }
    if (planar != 1 && planar != 2) {
        fail("bad planar configuration");
        goto done;
    }

    /* the sample buffer */
    size_t bb = s.bits == 16 ? 2 : 1;
    size_t sample_n = (size_t)w * h * (size_t)s.spp * bb;
    s.data = calloc(sample_n ? sample_n : 1, 1);
    if (!s.data) {
        fail("out of memory");
        goto done;
    }

    /* how the blocks are laid out: strips or tiles */
    const entry *offsets = find(e, ne, 273), *counts = find(e, ne, 279);
    const entry *tile_w_e = find(e, ne, 322), *tile_h_e = find(e, ne, 323);
    int block_w = (int)w, block_h_max = (int)h;
    uint32_t rows_per_strip = h;
    get_one(&t, find(e, ne, 278), &rows_per_strip);
    bool tiled = false;
    if (tile_w_e || tile_h_e || find(e, ne, 324) || find(e, ne, 325)) {
        uint32_t tw = 0, th = 0;
        if (!get_one(&t, tile_w_e, &tw) || !get_one(&t, tile_h_e, &th) || !tw || !th ||
            tw % 16 || th % 16 || tw > 1u << 20 || th > 1u << 20 || (uint64_t)tw * th > 1u << 28) {
            fail("bad tile size");
            goto done;
        }
        tiled = true;
        block_w = (int)tw;
        block_h_max = (int)th;
        offsets = find(e, ne, 324);
        counts = find(e, ne, 325);
    }
    if (!offsets) {
        fail("missing strip offsets");
        goto done;
    }
    int planes = s.planar ? s.spp : 1;
    uint64_t per_plane = tiled ? (uint64_t)((w + block_w - 1) / block_w) *
                                     ((h + block_h_max - 1) / block_h_max)
                              : (uint64_t)((h + rows_per_strip - 1) / (rows_per_strip ? rows_per_strip : 1));
    uint64_t blocks = per_plane * planes;
    if (offsets->count < blocks) {
        fail("fewer strips than the image needs");
        goto done;
    }
    /* the bytes a block fills: every row ends on a byte boundary */
    size_t block_row_bytes = (size_t)block_w * (s.planar ? 1 : s.spp) * bb;
    if (s.bits < 8)
        block_row_bytes = ((size_t)block_w * s.bits + 7) / 8;
    size_t max_block_bytes = block_row_bytes * (size_t)block_h_max;
    block = malloc(max_block_bytes ? max_block_bytes : 1);
    if (!block) {
        fail("out of memory");
        goto done;
    }

    /* JPEG-compressed blocks: every strip or tile is a complete JPEG
     * stream; the tables it lacks sit in the JPEGTables tag (a stream of
     * tables between SOI and EOI), which is put in front of it */
    const entry *tables = find(e, ne, 347);
    const unsigned char *tables_data = NULL;
    size_t tables_len = 0;
    if (compression == 7 && tables) {
        if (tables->count < 4 || !in_range(&t, tables->pos, tables->count) ||
            p[tables->pos] != 0xff || p[tables->pos + 1] != 0xd8 ||
            p[tables->pos + tables->count - 2] != 0xff || p[tables->pos + tables->count - 1] != 0xd9) {
            fail("bad JPEG tables");
            goto done;
        }
        tables_data = p + tables->pos;
        tables_len = tables->count - 2; /* without the EOI marker */
    }
    if (img16) {
        img16->pixels = fdk__mem_alloc((size_t)w * h, 4 * sizeof *img16->pixels);
        if (!img16->pixels) {
            fail("out of memory");
            goto done;
        }
        img16->w = (int)w;
        img16->h = (int)h;
    } else {
        img->pixels = fdk__mem_alloc((size_t)w * h, sizeof *img->pixels);
        if (!img->pixels) {
            fail("out of memory");
            goto done;
        }
        img->w = (int)w;
        img->h = (int)h;
    }

    for (uint64_t b = 0; b < blocks; b++) {
        if (!fdk__image_progress((double)b / (double)blocks))
            return fail("decode cancelled");
        int plane = s.planar ? (int)(b / per_plane) : 0;
        uint64_t index = s.planar ? b % per_plane : b;
        int x0 = 0, y0 = 0, bh;
        if (tiled) {
            int across = (int)((w + block_w - 1) / block_w);
            x0 = (int)(index % (uint64_t)across) * block_w;
            y0 = (int)(index / (uint64_t)across) * block_h_max;
            bh = block_h_max;
        } else {
            y0 = (int)(index * rows_per_strip);
            bh = (int)rows_per_strip;
            if (y0 + bh > (int)h)
                bh = (int)h - y0;
        }
        uint32_t off, len = 0;
        if (!get_uint(&t, offsets, (uint32_t)b, &off) || !in_range(&t, off, 0)) {
            fail("strip outside the file");
            goto done;
        }
        if (compression == 7) {
            if (!get_uint(&t, counts, (uint32_t)b, &len) || !in_range(&t, off, len)) {
                fail("strip outside the file");
                goto done;
            }
            fdk_image jpeg;
            if (!decode_jpeg_block(p + off, len, tables_data, tables_len, &jpeg))
                goto done;
            if (jpeg.w != block_w || jpeg.h != bh) {
                fdk_image_free(&jpeg);
                fail("the embedded JPEG differs in size from its directory");
                goto done;
            }
            int cols = x0 + block_w < (int)w ? block_w : (int)w - x0;
            int rows = y0 + bh < (int)h ? bh : (int)h - y0;
            for (int r = 0; r < rows; r++) {
                if (img16) {
                    /* the JPEG's samples are 8 bits: scaled, as any
                     * other 8-bit picture loads at 16 */
                    uint16_t *dst = img16->pixels + ((size_t)(y0 + r) * w + x0) * 4;
                    const fdk_color *src = jpeg.pixels + (size_t)r * block_w;
                    for (int c = 0; c < cols; c++) {
                        dst[4 * c] = (uint16_t)(((src[c] >> 16) & 255) * 257);
                        dst[4 * c + 1] = (uint16_t)(((src[c] >> 8) & 255) * 257);
                        dst[4 * c + 2] = (uint16_t)((src[c] & 255) * 257);
                        dst[4 * c + 3] = (uint16_t)(((src[c] >> 24) & 255) * 257);
                    }
                } else {
                    memcpy(img->pixels + (size_t)(y0 + r) * w + x0, jpeg.pixels + (size_t)r * block_w,
                           (size_t)cols * sizeof *img->pixels);
                }
            }
            fdk_image_free(&jpeg);
            continue;
        }
        if (counts) {
            if (!get_uint(&t, counts, (uint32_t)b, &len))
                len = 0;
        } else if (compression == 1) {
            /* uncompressed strips without byte counts take what they need */
            size_t need = block_row_bytes * (size_t)bh;
            len = need > UINT32_MAX ? UINT32_MAX : (uint32_t)need;
        }
        if (len && !in_range(&t, off, len)) {
            fail("strip outside the file");
            goto done;
        }
        size_t want = block_row_bytes * (size_t)bh;
        memset(block, 0, want);
        size_t got = 0;
        switch (compression) {
        case 1:
            got = len < want ? len : want;
            memcpy(block, p + off, got);
            break;
        case 5:
            got = unpack_lzw(p + off, len, block, want);
            break;
        case 32773:
            got = unpack_bits(p + off, len, block, want);
            break;
        case 8:
        case 32946: {
            unsigned char *raw = NULL;
            size_t raw_n = 0;
            if (fdk__inflate_zlib(p + off, len, &raw, &raw_n)) {
                got = raw_n < want ? raw_n : want;
                memcpy(block, raw, got);
            }
            free(raw);
            break;
        }
        default:
            fail("unsupported compression");
            goto done;
        }
        (void)got;
        put_block(&s, block, x0, y0, block_w, bh, plane);
        if (predictor == 2) {
            int cols = x0 + block_w < s.w ? block_w : s.w - x0;
            int rows = y0 + bh < s.h ? bh : s.h - y0;
            int channels = s.planar ? 1 : s.spp;
            for (int c = 0; c < channels; c++)
                unpredict_plane(&s, s.planar ? plane : c, x0, y0, cols, rows, t.big);
        }
    }

    if (compression != 7) {
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                if (img16)
                    to_pixel16(&s, (int)x, (int)y, (int)photo, alpha_sample, associated, cmap16,
                               t.big, img16->pixels + ((size_t)y * w + x) * 4);
                else
                    img->pixels[(size_t)y * w + x] =
                        to_pixel(&s, (int)x, (int)y, (int)photo, alpha_sample, associated, cmap, t.big);
            }
    }
    ok = true;
done:
    free(block);
    free(s.data);
    free(e);
    return ok;
}

bool fdk__tiff_decode(const uint8_t *p, size_t n, fdk_image *img)
{
    return tiff_decode(p, n, img, NULL);
}

bool fdk__tiff_decode16(const uint8_t *p, size_t n, fdk_image16 *img)
{
    return tiff_decode(p, n, NULL, img);
}

/* The four inks of a CMYK TIFF (photometric 5, no JPEG compression) as
 * C, M, Y, K bytes a pixel, for a CMYK colour profile to convert; the
 * samples of fewer than 16 bits scale as they load at 8. */
bool fdk__tiff_decode_inks(const uint8_t *p, size_t n, int *w, int *h, uint8_t **inks)
{
    tiff t = { p, n, p[0] == 'M' };
    entry *e = NULL;
    int ne = 0;
    uint32_t photo = 0, compression = 1;
    bool cmyk = read_ifd(&t, &e, &ne) && get_one(&t, find(e, ne, 262), &photo) && photo == 5 &&
                get_one(&t, find(e, ne, 259), &compression) && compression != 7;
    free(e);
    if (!cmyk || n < 8)
        return false;
    fdk_image16 img16;
    inks_out = true;
    bool ok = tiff_decode(p, n, NULL, &img16) && img16.pixels;
    inks_out = false;
    if (!ok)
        return false;
    *w = img16.w;
    *h = img16.h;
    *inks = malloc((size_t)img16.w * img16.h * 4);
    if (!*inks) {
        fdk_image16_free(&img16);
        return false;
    }
    for (size_t i = 0; i < (size_t)img16.w * img16.h; i++)
        for (int c = 0; c < 4; c++)
            (*inks)[4 * i + c] = (uint8_t)(img16.pixels[4 * i + c] >> 8);
    fdk_image16_free(&img16);
    return true;
}
