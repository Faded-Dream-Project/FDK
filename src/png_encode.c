/*
 * png_encode.c — the PNG ENCODER: straight-ARGB fdk_image data to a
 * PNG byte stream (colour type 6, 8-bit, non-interlaced). The decoder
 * (image.c) has its own inflate; the encoder emits STORED deflate
 * blocks (RFC 1951, BTYPE=00) inside a zlib wrapper — no third-party
 * library, no patent-era machinery, and the output is a valid PNG any
 * decoder (including ours) reads back. The filter heuristic is the
 * classic one: per scanline try None/Sub/Up/Average/Paeth and keep the
 * sum-of-absolute-differences smallest.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* zlib stream: 0x78 0x01 header + stored blocks + adler32 tail. The
 * deflate container caps a stored block at 65535 bytes; a bigger row
 * filter set becomes several blocks. */
#define STORED_MAX 65535

static void put_be32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static uint32_t adler32(const unsigned char *p, size_t n)
{
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; i++) {
        a = (a + p[i]) % 65521;
        b = (b + a) % 65521;
    }
    return b << 16 | a;
}

/* the running CRC the decoder's table computes (image.c exports the
 * raw-state update; finalize by inversion) */
uint32_t fdk__png_crc32_update(uint32_t c, const unsigned char *p, size_t n);

/* ---- scanline filters: x is the byte index inside the row ---- */


static void filter_sub(const unsigned char *src, unsigned char *dst, int n,
                       int bpp)
{
    for (int i = 0; i < n; i++)
        dst[i] = (unsigned char)(src[i]
                                  - (i >= bpp ? src[i - bpp] : 0));
}

static void filter_up(const unsigned char *src, const unsigned char *prev,
                       unsigned char *dst, int n)
{
    for (int i = 0; i < n; i++)
        dst[i] = (unsigned char)(src[i] - prev[i]);
}

static void filter_avg(const unsigned char *src, const unsigned char *prev,
                        unsigned char *dst, int n, int bpp)
{
    for (int i = 0; i < n; i++)
        dst[i] = (unsigned char)(src[i]
                                  - ((i >= bpp ? src[i - bpp] : 0)
                                     + prev[i]) / 2);
}

static void filter_paeth(const unsigned char *src, const unsigned char *prev,
                         unsigned char *dst, int n, int bpp)
{
    for (int i = 0; i < n; i++) {
        int a = i >= bpp ? src[i - bpp] : 0;
        int b = prev[i];
        int c = i >= bpp ? prev[i - bpp] : 0;
        int p = a + b - c;
        int pa = p > a ? p - a : a - p;
        int pb = p > b ? p - b : b - p;
        int pc = p > c ? p - c : c - p;
        int pred = pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
        dst[i] = (unsigned char)(src[i] - pred);
    }
}

static long sum_abs(const unsigned char *p, int n)
{
    long s = 0;
    for (int i = 0; i < n; i++)
        s += p[i] < 128 ? p[i] : 256 - p[i];
    return s;
}

/* the filtered scanlines with the per-row best filter, one byte of
 * filter tag each: the classic heuristic */
static unsigned char *filter_image(const fdk_image *img)
{
    int w = img->w, h = img->h;
    int bpp = 4; /* colour type 6 */
    size_t rowbytes = (size_t)w * 4;
    unsigned char *out = fdk__mem_alloc(rowbytes + 1, (size_t)h);
    if (!out)
        return NULL;
    unsigned char *prev = calloc(rowbytes, 1);
    unsigned char *cur = malloc(rowbytes);
    unsigned char *cand[4]; /* sub, up, avg, paeth candidates */
    for (int k = 0; k < 4; k++)
        cand[k] = malloc(rowbytes);
    if (!prev || !cur || !cand[0] || !cand[1] || !cand[2] || !cand[3]) {
        free(prev);
        free(cur);
        for (int k = 0; k < 4; k++)
            free(cand[k]);
        free(out);
        return NULL;
    }
    for (int y = 0; y < h; y++) {
        /* ARGB byte order per pixel: PNG wants RGBA */
        for (int x = 0; x < w; x++) {
            uint32_t p = img->pixels[(size_t)y * w + x];
            cur[x * 4 + 0] = (unsigned char)(p >> 16);
            cur[x * 4 + 1] = (unsigned char)(p >> 8);
            cur[x * 4 + 2] = (unsigned char)p;
            cur[x * 4 + 3] = (unsigned char)(p >> 24);
        }
        int n = (int)rowbytes;
        filter_sub(cur, cand[0], n, bpp);
        filter_up(cur, prev, cand[1], n);
        filter_avg(cur, prev, cand[2], n, bpp);
        filter_paeth(cur, prev, cand[3], n, bpp);
        int best = 0; /* filter 0: none */
        long best_sum = sum_abs(cur, n);
        for (int k = 0; k < 4; k++) {
            long s = sum_abs(cand[k], n);
            if (s < best_sum) {
                best_sum = s;
                best = k + 1;
            }
        }
        unsigned char *row = out + (size_t)y * (rowbytes + 1);
        row[0] = (unsigned char)best;
        if (best == 0)
            memcpy(row + 1, cur, rowbytes);
        else
            memcpy(row + 1, cand[best - 1], rowbytes);
        memcpy(prev, cur, rowbytes);
    }
    free(prev);
    free(cur);
    for (int k = 0; k < 4; k++)
        free(cand[k]);
    return out;
}

/* zlib-wrap the stored-deflate stream: header + N stored blocks +
 * adler32 of the RAW data */
static unsigned char *zlib_store(const unsigned char *raw, size_t raw_n,
                                  size_t *out_n)
{
    size_t nblocks = raw_n ? (raw_n + STORED_MAX - 1) / STORED_MAX : 1;
    size_t zlen = 2 + nblocks * 5 + raw_n + 4;
    unsigned char *z = malloc(zlen);
    if (!z)
        return NULL;
    size_t o = 0;
    z[o++] = 0x78;
    z[o++] = 0x01;
    size_t off = 0;
    for (size_t b = 0; b < nblocks; b++) {
        size_t take = raw_n - off;
        if (take > STORED_MAX)
            take = STORED_MAX;
        z[o++] = (unsigned char)(b + 1 == nblocks ? 1 : 0); /* BFINAL */
        z[o++] = (unsigned char)(take & 0xFF);
        z[o++] = (unsigned char)(take >> 8);
        z[o++] = (unsigned char)(~take & 0xFF);
        z[o++] = (unsigned char)((~take >> 8) & 0xFF);
        memcpy(z + o, raw + off, take);
        o += take;
        off += take;
    }
    put_be32(z + o, adler32(raw, raw_n));
    o += 4;
    *out_n = o;
    return z;
}

static size_t chunk(unsigned char *dst, const char *type,
                    const unsigned char *data, size_t len)
{
    put_be32(dst, (uint32_t)len);
    memcpy(dst + 4, type, 4);
    if (len)
        memcpy(dst + 8, data, len);
    uint32_t crc = fdk__png_crc32_update(0xFFFFFFFFu,
                                         (const unsigned char *)type, 4);
    if (len)
        crc = fdk__png_crc32_update(crc, data, len);
    put_be32(dst + 8 + len, ~crc);
    return 8 + len + 4;
}

/* PUBLIC: encode a straight-ARGB image as PNG into out (malloc'd);
 * returns the byte count or 0 on failure. */
size_t fdk_png_encode(const fdk_image *img, unsigned char **out)
{
    if (!img || !img->pixels || img->w <= 0 || img->h <= 0 || !out) {
        fdk__set_error("png_encode: empty image");
        return 0;
    }
    *out = NULL;
    unsigned char *filtered = filter_image(img);
    if (!filtered) {
        fdk__set_error("png_encode: out of memory (filters)");
        return 0;
    }
    size_t raw_n = (size_t)img->h * ((size_t)img->w * 4 + 1);
    size_t z_n = 0;
    unsigned char *z = zlib_store(filtered, raw_n, &z_n);
    free(filtered);
    if (!z) {
        fdk__set_error("png_encode: out of memory (zlib)");
        return 0;
    }
    size_t cap = 8 + 25 + 12 + z_n + 12;
    unsigned char *png = malloc(cap);
    if (!png) {
        free(z);
        fdk__set_error("png_encode: out of memory (output)");
        return 0;
    }
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    memcpy(png, sig, 8);
    unsigned char ihdr[13];
    put_be32(ihdr + 0, (uint32_t)img->w);
    put_be32(ihdr + 4, (uint32_t)img->h);
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 6;  /* colour type: RGBA */
    ihdr[10] = 0; /* deflate */
    ihdr[11] = 0; /* adaptive filtering (per-row heuristic used) */
    ihdr[12] = 0; /* no interlace */
    size_t o = 8;
    o += chunk(png + o, "IHDR", ihdr, 13);
    o += chunk(png + o, "IDAT", z, z_n);
    o += chunk(png + o, "IEND", NULL, 0);
    free(z);
    *out = png;
    return o;
}

int fdk_image_save(const fdk_image *img, const char *path)
{
    unsigned char *png = NULL;
    size_t n = fdk_png_encode(img, &png);
    if (!n)
        return -1;
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(png);
        fdk__set_error("image save: cannot open '%s' for writing", path);
        return -1;
    }
    size_t w = fwrite(png, 1, n, f);
    fclose(f);
    free(png);
    if (w != n) {
        fdk__set_error("image save: short write to '%s'", path);
        return -1;
    }
    return 0;
}
