/*
 * image.c — decoded images (fdk.h since Phase 3, now implemented):
 * PNG (own inflate, all colour types and bit depths, interlace), BMP,
 * TGA and binary PPM/PGM in raw C, icon and cursor files over the BMP
 * decoder, with the JPEG, GIF, WebP and TIFF decoders of src/jpeg.c,
 * src/gif.c, src/webp.c and src/tiff.c reached through
 * fdk_image_load, plus the canvas draw calls
 * (straight alpha, source-over; bilinear and area resampling)
 * and the FDK_W_IMAGE widget painting through them. No libpng, no
 * libjpeg, no third-party code anywhere in this file.
 *
 * The inflate implementation is a textbook RFC 1951 decoder:
 * bit reader, fixed and dynamic Huffman blocks, stored blocks. It
 * exists here because a PNG loader is the one place a toolkit cannot
 * avoid decompression, and pulling in zlib for it would betray the
 * one-library rule.
 */
#include "fdk_internal.h"

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- inflate ---
 * RFC 1951. Output buffer grows dynamically; the caller feeds the
 * whole zlib stream (with the 2-byte header and the adler32 tail
 * checked off — PNG verifies CRCs itself).
 */

typedef struct {
    const unsigned char *in;
    size_t in_n, in_pos;
    uint32_t bitbuf;
    int bitcnt;
    unsigned char *out;
    size_t out_n, out_cap;
    bool err;
    bool starved; /* the input ran out (a partial inflate keeps its output) */
} inflate_state;

static int if_bits(inflate_state *s, int n)
{
    while (s->bitcnt < n) {
        if (s->in_pos >= s->in_n) {
            s->err = true;
            s->starved = true;
            return -1;
        }
        s->bitbuf |= (uint32_t)s->in[s->in_pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    int v = (int)(s->bitbuf & ((1u << n) - 1u));
    s->bitbuf >>= n;
    s->bitcnt -= n;
    return v;
}

/* canonical Huffman decoding: counts + symbols, walk the code space */
typedef struct {
    uint16_t count[16];   /* codes of each length */
    uint16_t symbol[288]; /* symbols in canonical order */
} huff_table;

static void huff_build(huff_table *t, const unsigned char *lengths, int n)
{
    memset(t->count, 0, sizeof t->count);
    for (int i = 0; i < n; i++)
        t->count[lengths[i]]++;
    t->count[0] = 0; /* zero-length symbols do not exist */
    uint16_t offs[16];
    offs[1] = 0;
    for (int l = 1; l < 15; l++)
        offs[l + 1] = (uint16_t)(offs[l] + t->count[l]);
    for (int i = 0; i < n; i++)
        if (lengths[i])
            t->symbol[offs[lengths[i]]++] = (uint16_t)i;
}

/* decode one symbol; returns -1 on error */
static int huff_decode(inflate_state *s, const huff_table *t)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        int b = if_bits(s, 1);
        if (b < 0)
            return -1;
        code |= b;
        int count = t->count[len];
        if (code - first < count)
            return t->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    s->err = true;
    return -1;
}

static bool if_push(inflate_state *s, unsigned char c)
{
    if (s->out_n == s->out_cap) {
        size_t cap = s->out_cap
                         ? (s->out_cap > SIZE_MAX / 2
                                ? SIZE_MAX /* doubling wraps: the
                                            * realloc fails below */
                                : s->out_cap * 2)
                         : 4096;
        unsigned char *o = realloc(s->out, cap);
        if (!o) {
            s->err = true;
            return false;
        }
        s->out = o;
        s->out_cap = cap;
    }
    s->out[s->out_n++] = c;
    return true;
}

static bool inflate_block(inflate_state *s, const huff_table *lit,
                          const huff_table *dist)
{
    for (;;) {
        int sym = huff_decode(s, lit);
        if (sym < 0)
            return false;
        if (sym < 256) {
            if (!if_push(s, (unsigned char)sym))
                return false;
            if ((s->out_n & 4095) == 0 && s->in_n && !fdk__image_progress((double)s->in_pos / (double)s->in_n))
                return false;
            continue;
        }
        if (sym == 256)
            return true; /* end of block */
        sym -= 257; /* length code */
        if (sym >= 29)
            goto bad;
        static const unsigned short len_base[29] = {
            3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
            35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
        };
        static const unsigned char len_extra[29] = {
            0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
            3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
        };
        int len = len_base[sym] + (len_extra[sym] ? if_bits(s, len_extra[sym]) : 0);
        if (len < (int)len_base[sym])
            goto bad;
        int dsym = huff_decode(s, dist);
        if (dsym < 0 || dsym >= 30)
            goto bad;
        static const unsigned short dist_base[30] = {
            1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
            257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
            8193, 12289, 16385, 24577
        };
        static const unsigned char dist_extra[30] = {
            0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
            7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
        };
        int d = dist_base[dsym] + (dist_extra[dsym] ? if_bits(s, dist_extra[dsym]) : 0);
        if (d < (int)dist_base[dsym] || d > (int)s->out_n)
            goto bad;
        for (int i = 0; i < len; i++) {
            if (!if_push(s, s->out[s->out_n - (size_t)d]))
                return false;
        }
        continue;
    bad:
        s->err = true;
        return false;
    }
}

/* the length tree of a dynamic block */
static bool read_dynamic_trees(inflate_state *s, huff_table *lit,
                                huff_table *dist)
{
    /* the code-length code order (RFC 1951 3.2.7, verified against the
     * RFC text): 16 17 18 0 8 7 9 6 10 5 11 4 12 3 13 2 14 1 15 */
    static const unsigned char clc_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    int hlit = if_bits(s, 5) + 257;
    int hdist = if_bits(s, 5) + 1;
    int hclen = if_bits(s, 4) + 4;
    if (s->err)
        return false;
    unsigned char clens[19] = { 0 };
    for (int i = 0; i < hclen; i++) {
        int v = if_bits(s, 3);
        if (v < 0)
            return false;
        clens[clc_order[i]] = (unsigned char)v;
    }
    huff_table cl;
    huff_build(&cl, clens, 19);

    unsigned char lens[288 + 32] = { 0 };
    int n = 0;
    while (n < hlit + hdist) {
        int sym = huff_decode(s, &cl);
        if (sym < 0)
            return false;
        if (sym < 16) {
            lens[n++] = (unsigned char)sym;
        } else if (sym == 16) {
            if (n == 0)
                return false;
            unsigned char prev = lens[n - 1];
            int rep = 3 + if_bits(s, 2);
            while (rep-- && n < hlit + hdist)
                lens[n++] = prev;
        } else if (sym == 17) {
            int rep = 3 + if_bits(s, 3);
            while (rep-- && n < hlit + hdist)
                lens[n++] = 0;
        } else { /* 18 */
            int rep = 11 + if_bits(s, 7);
            while (rep-- && n < hlit + hdist)
                lens[n++] = 0;
        }
    }
    huff_build(lit, lens, hlit);
    huff_build(dist, lens + hlit, hdist);
    return !s->err;
}

/* raw DEFLATE decode of in[0..n) into *out (malloc'd), length *out_n */
/* the fixed Huffman trees of deflate (RFC 1951 3.2.6), built once per
 * process however many threads decode at once */
static huff_table fixed_lit, fixed_dist;
static void fixed_trees_build(void)
{
    unsigned char ll[288];
    for (int i = 0; i < 144; i++)
        ll[i] = 8;
    for (int i = 144; i < 256; i++)
        ll[i] = 9;
    for (int i = 256; i < 280; i++)
        ll[i] = 7;
    for (int i = 280; i < 288; i++)
        ll[i] = 8;
    huff_build(&fixed_lit, ll, 288);
    unsigned char dl[30];
    for (int i = 0; i < 30; i++)
        dl[i] = 5;
    huff_build(&fixed_dist, dl, 30);
}

/* `partial`: a stream that runs out of input is not an error — the
 * output decoded so far is kept (for an image fed in pieces) */
static bool inflate_raw_ex(const unsigned char *in, size_t n,
                           unsigned char **out, size_t *out_n, bool partial)
{
    inflate_state s = { 0 };
    s.in = in;
    s.in_n = n;
    for (;;) {
        int final = if_bits(&s, 1);
        int type = if_bits(&s, 2);
        if (final < 0 || s.err)
            goto fail;
        if (type == 0) { /* stored */
            s.bitbuf = 0; /* align to byte */
            s.bitcnt = 0;
            if (s.in_pos + 4 > s.in_n)
                goto fail;
            unsigned len = s.in[s.in_pos] | s.in[s.in_pos + 1] << 8;
            unsigned nlen = s.in[s.in_pos + 2] | s.in[s.in_pos + 3] << 8;
            s.in_pos += 4;
            if (len != (~nlen & 0xFFFF))
                goto fail;
            if (s.in_pos + len > s.in_n) {
                s.starved = true;
                if (partial) { /* the bytes of the block that are here */
                    for (size_t i = s.in_pos; i < s.in_n; i++)
                        if (!if_push(&s, s.in[i]))
                            goto fail;
                }
                goto fail;
            }
            for (unsigned i = 0; i < len; i++)
                if (!if_push(&s, s.in[s.in_pos + i]))
                    goto fail;
            s.in_pos += len;
        } else if (type == 1) { /* fixed trees */
            static fdk_once_flag built = FDK_ONCE_FLAG_INIT;
            FDK_ONCE(&built, fixed_trees_build);
            if (!inflate_block(&s, &fixed_lit, &fixed_dist))
                goto fail;
        } else if (type == 2) { /* dynamic trees */
            huff_table lit, dist;
            if (!read_dynamic_trees(&s, &lit, &dist))
                goto fail;
            if (!inflate_block(&s, &lit, &dist))
                goto fail;
        } else {
            goto fail;
        }
        if (final)
            break;
    }
    *out = s.out;
    *out_n = s.out_n;
    return true;
fail:
    if (partial && s.starved) {
        *out = s.out;
        *out_n = s.out_n;
        return true;
    }
    free(s.out);
    return false;
}

static bool inflate_raw(const unsigned char *in, size_t n,
                        unsigned char **out, size_t *out_n)
{
    return inflate_raw_ex(in, n, out, out_n, false);
}

/* zlib wrapper: 2-byte header + deflate + adler32 (not re-verified:
 * PNG's own CRC32 guards the stream; a mismatch here only means a
 * corrupt file, which the caller's CRC check reports first) */
static bool zlib_inflate(const unsigned char *in, size_t n,
                         unsigned char **out, size_t *out_n)
{
    if (n < 6 || (in[0] & 0x0F) != 8)
        return false; /* not deflate, or bad CMF */
    if (((in[0] << 8) | in[1]) % 31 != 0)
        return false; /* FCHECK */
    if (in[1] & 0x20)
        return false; /* preset dictionary — not used by PNG */
    return inflate_raw(in + 2, n - 6, out, out_n);
}

/* the same for a stream that may not be complete yet (no adler32 tail
 * expected): the bytes decoded so far are kept */
static bool zlib_inflate_partial(const unsigned char *in, size_t n,
                                 unsigned char **out, size_t *out_n)
{
    if (n < 2 || (in[0] & 0x0F) != 8)
        return false;
    if (((in[0] << 8) | in[1]) % 31 != 0)
        return false;
    if (in[1] & 0x20)
        return false;
    return inflate_raw_ex(in + 2, n - 2, out, out_n, true);
}

bool fdk__inflate_zlib(const unsigned char *in, size_t n, unsigned char **out, size_t *out_n)
{
    return zlib_inflate(in, n, out, out_n);
}

/* ------------------------------------------------------------- progress ---
 * The decoders report how far they are through the input or the rows;
 * a hook installed by fdk_image_load_async forwards it to the
 * application. Reports are throttled to a fiftieth of the work. */
static _Thread_local struct {
    fdk_image_progress_hook fn; /* false: stop the decode */
    void *user;
    double last;
    bool stop;
} image_progress;

/* Returns false when the decode must stop (the hook said so: a cancelled
 * or abandoned asynchronous load); the decoders fail with "cancelled". */
bool fdk__image_progress(double fraction)
{
    if (!image_progress.fn)
        return true;
    if (fraction < 0)
        fraction = 0;
    if (fraction > 1)
        fraction = 1;
    if (fraction < 1 && fraction - image_progress.last < 0.02)
        return !image_progress.stop;
    image_progress.last = fraction;
    image_progress.stop = !image_progress.fn(image_progress.user, fraction);
    return !image_progress.stop;
}

void fdk__image_progress_begin(fdk_image_progress_hook fn, void *user)
{
    image_progress.fn = fn;
    image_progress.user = user;
    image_progress.last = 0;
    image_progress.stop = false;
}

void fdk__image_progress_end(void)
{
    image_progress.fn = NULL;
    image_progress.user = NULL;
}

/* ---------------------------------------------------------------- CRC32 ---
 * PNG needs it for every chunk. Table-driven, reflected polynomial. */
static uint32_t crc_table[256];
static fdk_once_flag crc_built = FDK_ONCE_FLAG_INIT;

static void crc_init(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

static uint32_t crc32_buf(const unsigned char *p, size_t n)
{
    FDK_ONCE(&crc_built, crc_init);
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++)
        c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* running (raw-state) CRC for the encoder: c is the un-xored state;
 * finalize with ~c. png_encode.c chunks with type then data. */
uint32_t fdk__png_crc32_update(uint32_t c, const unsigned char *p, size_t n)
{
    FDK_ONCE(&crc_built, crc_init);
    for (size_t i = 0; i < n; i++)
        c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}

/* Paeth predictor (filters) */
static int paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc)
        return a;
    if (pb <= pc)
        return b;
    return c;
}

/* -------------------------------------------------------------- PNG ------ */
#define PNG_SIG "\x89PNG\r\n\x1a\n"

typedef struct {
    unsigned char *data;   /* raw scanlines (filter byte dropped) */
    size_t len;
    int w, h;
    int depth;             /* 1 2 4 8 16 */
    int ctype;             /* 0 gray, 2 rgb, 3 palette, 4 gray+a, 6 rgba */
    int interlace;         /* 0/1 (Adam7) */
    unsigned char pal[256 * 3];
    int pal_n;
    unsigned char trns[256]; /* palette alpha (PLTE tRNS) */
    int trns_n;
    bool has_trns_gray;      /* tRNS for gray/rgb: transparent SAMPLE */
    int trns_samples[6];    /* the sample values that are transparent */
} png_info;

static bool png_chunk(const unsigned char *p, size_t n, size_t *pos,
                      const unsigned char **body, size_t *blen,
                      char type[5], uint32_t *crc_out)
{
    if (*pos + 12 > n)
        return false;
    uint32_t len = (uint32_t)p[*pos] << 24 | (uint32_t)p[*pos + 1] << 16
                   | (uint32_t)p[*pos + 2] << 8 | p[*pos + 3];
    if (*pos + 12 + (size_t)len > n)
        return false;
    memcpy(type, p + *pos + 4, 4);
    type[4] = '\0';
    *body = p + *pos + 8;
    *blen = len;
    *crc_out = (uint32_t)p[*pos + 8 + len] << 24
               | (uint32_t)p[*pos + 9 + len] << 16
               | (uint32_t)p[*pos + 10 + len] << 8
               | p[*pos + 11 + len];
    *pos += 12 + (size_t)len;
    return true;
}

static int png_channels(int ctype)
{
    switch (ctype) {
    case 0: return 1; /* gray */
    case 2: return 3; /* rgb */
    case 3: return 1; /* palette index */
    case 4: return 2; /* gray + alpha */
    case 6: return 4; /* rgba */
    default: return 0;
    }
}

/* bits per pixel of a png row */
static int png_bpp(int ctype, int depth)
{
    return png_channels(ctype) * depth;
}

/* bytes per row (rounded up) */
static size_t png_stride(const png_info *pi)
{
    return ((size_t)png_bpp(pi->ctype, pi->depth) * pi->w + 7) / 8;
}

/* de-filter one scanline in place (bpp = filter unit bytes) */
static void png_defilter(unsigned char *row, const unsigned char *prev,
                         size_t stride, int bpp)
{
    int ft = row[0];
    unsigned char *px = row + 1;
    for (size_t i = 0; i < stride; i++) {
        int a = i >= (size_t)bpp ? px[i - bpp] : 0;
        int b = prev ? prev[i] : 0;
        int c = i >= (size_t)bpp && prev ? prev[i - bpp] : 0;
        switch (ft) {
        case 0: break;                            /* None */
        case 1: px[i] = (unsigned char)(px[i] + a); break;
        case 2: px[i] = (unsigned char)(px[i] + b); break;
        case 3: px[i] = (unsigned char)(px[i] + (a + b) / 2); break;
        case 4: px[i] = (unsigned char)(px[i] + paeth(a, b, c)); break;
        default: break;
        }
    }
}

/* sample extraction: bit depth 1/2/4 are sub-byte */
static int png_sample(const unsigned char *row, size_t idx, int depth)
{
    switch (depth) {
    case 8: return row[idx];
    case 16: return row[idx * 2]; /* high byte; 16-bit becomes 8 */
    case 1: return (row[idx / 8] >> (7 - idx % 8)) & 1;
    case 2: return (row[idx / 4] >> (6 - 2 * (idx % 4))) & 3;
    case 4: return (row[idx / 2] >> (4 - 4 * (idx % 2))) & 15;
    default: return 0;
    }
}

/* IHDR, PLTE and tRNS into the picture's description; false when such
 * a chunk is malformed (other chunks are not this function's business) */
static bool png_describe(png_info *pi, const char *type, const unsigned char *body, size_t blen,
                         bool *saw_ihdr)
{
    if (strcmp(type, "IHDR") == 0) {
        if (blen < 13)
            return false;
        pi->w = (int)((uint32_t)body[0] << 24
                      | (uint32_t)body[1] << 16
                      | (uint32_t)body[2] << 8 | (uint32_t)body[3]);
        pi->h = (int)((uint32_t)body[4] << 24
                      | (uint32_t)body[5] << 16
                      | (uint32_t)body[6] << 8 | (uint32_t)body[7]);
        pi->depth = body[8];
        pi->ctype = body[9];
        pi->interlace = body[12];
        if (pi->w <= 0 || pi->h <= 0 || pi->w > 32768 || pi->h > 32768)
            return false;
        if (!png_channels(pi->ctype))
            return false;
        if (pi->interlace != 0 && pi->interlace != 1)
            return false;
        *saw_ihdr = true;
    } else if (strcmp(type, "PLTE") == 0) {
        if (blen > 256 * 3 || blen % 3)
            return false;
        pi->pal_n = (int)blen / 3;
        memcpy(pi->pal, body, blen);
    } else if (strcmp(type, "tRNS") == 0) {
        if (pi->ctype == 3) {
            if (blen > 256)
                return false;
            memcpy(pi->trns, body, blen);
            pi->trns_n = (int)blen;
        } else if (blen == 2 && pi->ctype == 0) {
            pi->has_trns_gray = true;
            pi->trns_samples[0] = body[0] << 8 | body[1];
        } else if (blen == 6 && pi->ctype == 2) {
            pi->has_trns_gray = true;
            for (int i = 0; i < 3; i++)
                pi->trns_samples[i] = body[i * 2] << 8 | body[i * 2 + 1];
        }
    }
    return true;
}

/* the samples of one pixel of a defiltered scanline (its filter byte
 * dropped), 16 bits each: a 16-bit sample as it is, a smaller one scaled
 * to 16 bits (v * 65535 / (2^depth - 1); for 8 bits v * 257) */
static void png_pixel_samples(const png_info *pi, const unsigned char *row, int x, uint16_t s[4])
{
    int ch = png_channels(pi->ctype);
    unsigned v[4] = { 0, 0, 0, 0 }, scaled[4] = { 0, 0, 0, 0 };
    unsigned factor = pi->depth == 16 ? 0 : 65535u / ((1u << pi->depth) - 1u);
    for (int c = 0; c < ch; c++) {
        size_t idx = (size_t)(x * ch + c);
        if (pi->depth == 16) {
            v[c] = (unsigned)row[idx * 2] << 8 | row[idx * 2 + 1];
            scaled[c] = v[c];
        } else {
            v[c] = (unsigned)png_sample(row, idx, pi->depth);
            scaled[c] = v[c] * factor;
        }
    }
    switch (pi->ctype) {
    case 0:
        s[0] = s[1] = s[2] = (uint16_t)scaled[0];
        s[3] = pi->has_trns_gray && pi->trns_samples[0] == (int)v[0] ? 0 : 65535;
        break;
    case 2:
        s[0] = (uint16_t)scaled[0];
        s[1] = (uint16_t)scaled[1];
        s[2] = (uint16_t)scaled[2];
        s[3] = pi->has_trns_gray && pi->trns_samples[0] == (int)v[0] && pi->trns_samples[1] == (int)v[1] &&
                       pi->trns_samples[2] == (int)v[2]
                   ? 0
                   : 65535;
        break;
    case 3: {
        int idx = (int)v[0];
        if (idx < pi->pal_n) {
            s[0] = (uint16_t)(pi->pal[idx * 3] * 257u);
            s[1] = (uint16_t)(pi->pal[idx * 3 + 1] * 257u);
            s[2] = (uint16_t)(pi->pal[idx * 3 + 2] * 257u);
            s[3] = (uint16_t)(idx < pi->trns_n ? pi->trns[idx] * 257u : 65535u);
        } else {
            s[0] = s[1] = s[2] = 0;
            s[3] = 65535;
        }
        break;
    }
    case 4:
        s[0] = s[1] = s[2] = (uint16_t)scaled[0];
        s[3] = (uint16_t)scaled[1];
        break;
    default:
        s[0] = (uint16_t)scaled[0];
        s[1] = (uint16_t)scaled[1];
        s[2] = (uint16_t)scaled[2];
        s[3] = (uint16_t)scaled[3];
    }
}

/* a defiltered scanline (its filter byte dropped) as 16-bit samples or
 * as ARGB pixels (the high bytes) */
static void png_row_samples(const png_info *pi, const unsigned char *row, uint16_t *samp)
{
    for (int x = 0; x < pi->w; x++)
        png_pixel_samples(pi, row, x, samp + x * 4);
}

static void png_row_pixels(const png_info *pi, const unsigned char *row, uint32_t *dst)
{
    uint16_t s[4];
    for (int x = 0; x < pi->w; x++) {
        png_pixel_samples(pi, row, x, s);
        dst[x] = ((uint32_t)(s[3] >> 8) << 24) | ((uint32_t)(s[0] >> 8) << 16) | ((uint32_t)(s[1] >> 8) << 8) |
                 (uint32_t)(s[2] >> 8);
    }
}

static void png_row_pixels16(const png_info *pi, const unsigned char *row, uint16_t *dst)
{
    png_row_samples(pi, row, dst);
}

static bool png_decode(const unsigned char *p, size_t n, fdk_image *out, fdk_image16 *out16)
{
    png_info pi;
    memset(&pi, 0, sizeof pi);
    if (n < 8 || memcmp(p, PNG_SIG, 8) != 0)
        return false;
    size_t pos = 8;
    unsigned char *idat = NULL, *raw = NULL;
    if (out)
        out->pixels = NULL;
    else
        out16->pixels = NULL;
    size_t idat_n = 0, idat_cap = 0;
    bool saw_ihdr = false, saw_iend = false;
    while (pos < n && !saw_iend) {
        const unsigned char *body;
        size_t blen;
        char type[5];
        uint32_t crc;
        if (!png_chunk(p, n, &pos, &body, &blen, type, &crc))
            goto fail;
        if (crc32_buf(body - 4, blen + 4) != crc)
            goto fail; /* corrupt chunk */
        if (!png_describe(&pi, type, body, blen, &saw_ihdr))
            goto fail;
        if (strcmp(type, "IDAT") == 0) {
            if (!saw_ihdr)
                goto fail;
            if (idat_n + blen > idat_cap) {
                idat_cap = idat_cap ? idat_cap * 2 : 4096;
                while (idat_n + blen > idat_cap) {
                    if (idat_cap > SIZE_MAX / 2) { /* wraps: fail */
                        idat_cap = SIZE_MAX;
                        break;
                    }
                    idat_cap *= 2;
                }
                unsigned char *nd = realloc(idat, idat_cap);
                if (!nd) {
                    goto fail;
                }
                idat = nd;
            }
            memcpy(idat + idat_n, body, blen);
            idat_n += blen;
        } else if (strcmp(type, "IEND") == 0) {
            saw_iend = true;
        }
        /* ancillary chunks skipped */
    }
    if (!saw_ihdr || !idat_n)
        goto fail;

    size_t raw_n = 0;
    if (!zlib_inflate(idat, idat_n, &raw, &raw_n)) {
        goto fail;
    }
    free(idat);
    idat = NULL;

    if (out) {
        out->w = pi.w;
        out->h = pi.h;
        out->pixels = fdk__mem_alloc((size_t)pi.w * (size_t)pi.h, 4);
        if (!out->pixels)
            goto fail;
    } else {
        out16->w = pi.w;
        out16->h = pi.h;
        out16->pixels = fdk__mem_alloc((size_t)pi.w * (size_t)pi.h * 4, 2);
        if (!out16->pixels)
            goto fail;
    }

    if (!pi.interlace) {
        size_t stride = png_stride(&pi);
        if (raw_n < pi.h * (stride + 1)) {
            goto fail;
        }
        for (int y = 0; y < pi.h; y++) {
            unsigned char *row = raw + (size_t)y * (stride + 1);
            png_defilter(row, y ? row - stride : NULL, stride,
                         (png_bpp(pi.ctype, pi.depth) + 7) / 8);
            if (out)
                png_row_pixels(&pi, row + 1, &out->pixels[(size_t)y * pi.w]);
            else
                png_row_pixels16(&pi, row + 1, out16->pixels + (size_t)y * pi.w * 4);
        }
        free(raw);
        return true;
    }

    /* Adam7 interlace: 7 passes, each its own (sub)image of rows */
    static const int xstart[7] = { 0, 4, 0, 2, 0, 1, 0 };
    static const int ystart[7] = { 0, 0, 4, 0, 2, 0, 1 };
    static const int xstep[7] = { 8, 8, 4, 4, 2, 2, 1 };
    static const int ystep[7] = { 8, 8, 8, 4, 4, 2, 2 };
    size_t rpos = 0;
    for (int pass = 0; pass < 7; pass++) {
        int pw = (pi.w - xstart[pass] + xstep[pass] - 1) / xstep[pass];
        int ph = (pi.h - ystart[pass] + ystep[pass] - 1) / ystep[pass];
        if (pw <= 0 || ph <= 0)
            continue;
        size_t stride = ((size_t)png_bpp(pi.ctype, pi.depth) * pw + 7) / 8;
        int bpp = (png_bpp(pi.ctype, pi.depth) + 7) / 8;
        if (rpos + (size_t)ph * (stride + 1) > raw_n)
            goto fail;
        for (int sy = 0; sy < ph; sy++) {
            unsigned char *row = raw + rpos;
            rpos += stride + 1; /* the pass's rows follow back to back */
            png_defilter(row, sy ? row - stride : NULL, stride, bpp);
            int y = ystart[pass] + sy * ystep[pass];
            for (int sx = 0; sx < pw; sx++) {
                int x = xstart[pass] + sx * xstep[pass];
                uint16_t s[4];
                png_pixel_samples(&pi, row + 1, sx, s);
                if (out) {
                    out->pixels[(size_t)y * pi.w + x] = ((uint32_t)(s[3] >> 8) << 24) |
                                                        ((uint32_t)(s[0] >> 8) << 16) |
                                                        ((uint32_t)(s[1] >> 8) << 8) | (uint32_t)(s[2] >> 8);
                } else {
                    memcpy(out16->pixels + ((size_t)y * pi.w + x) * 4, s, sizeof s);
                }
            }
        }
    }
    free(raw);
    return true;

fail:
    free(idat);
    free(raw);
    if (out) {
        free(out->pixels);
        out->pixels = NULL;
    } else {
        free(out16->pixels);
        out16->pixels = NULL;
    }
    return false;
}

bool fdk__png_decode(const unsigned char *p, size_t n, fdk_image *out)
{
    memset(out, 0, sizeof *out);
    return png_decode(p, n, out, NULL);
}

bool fdk__png_decode16(const unsigned char *p, size_t n, fdk_image16 *out)
{
    memset(out, 0, sizeof *out);
    return png_decode(p, n, NULL, out);
}

/* -------------------------------------------------------------- BMP ------ */
/* a channel spread from its mask to eight bits (0 without a mask) */
static uint8_t bitfield(uint32_t v, uint32_t mask)
{
    if (!mask)
        return 0;
    int shift = 0, bits = 0;
    while (shift < 32 && !(mask & (1u << shift)))
        shift++;
    uint32_t m = mask >> shift;
    while (bits < 32 && (m >> bits))
        bits++;
    uint32_t max = bits >= 32 ? UINT32_MAX : (1u << bits) - 1;
    return (uint8_t)(((v & mask) >> shift) * 255u / max);
}

/* little-endian 32-bit field */
static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool bmp_decode(const unsigned char *p, size_t n, fdk_image *out)
{
    if (n < 54 || p[0] != 'B' || p[1] != 'M')
        return false;
    /* every header field is read with the bytes cast to uint32_t
     * first: an unsigned char promoted to int and shifted into the
     * sign bit (p[13] << 24 with p[13] >= 0x80) is undefined, and UBSan
     * rightly rejects it */
    uint32_t off = (uint32_t)p[10] | (uint32_t)p[11] << 8
                 | (uint32_t)p[12] << 16 | (uint32_t)p[13] << 24;
    uint32_t hsz = (uint32_t)p[14] | (uint32_t)p[15] << 8
                 | (uint32_t)p[16] << 16 | (uint32_t)p[17] << 24;
    if (hsz < 40)
        return false; /* BITMAPINFOHEADER onward (no OS/2 heads) */
    int32_t w = (int32_t)((uint32_t)p[18] | (uint32_t)p[19] << 8
                          | (uint32_t)p[20] << 16 | (uint32_t)p[21] << 24);
    int32_t h_raw = (int32_t)((uint32_t)p[22] | (uint32_t)p[23] << 8
                              | (uint32_t)p[24] << 16
                              | (uint32_t)p[25] << 24);
    uint16_t bpp = p[28] | p[29] << 8;
    uint32_t comp = (uint32_t)p[30] | (uint32_t)p[31] << 8
                  | (uint32_t)p[32] << 16 | (uint32_t)p[33] << 24;
    uint32_t ncolors = (uint32_t)p[46] | (uint32_t)p[47] << 8
                     | (uint32_t)p[48] << 16 | (uint32_t)p[49] << 24;
    bool flip = true; /* BMP rows are bottom-up unless negative height */
    if (h_raw < 0) {
        if (h_raw == INT32_MIN) /* -INT32_MIN is UB: reject it */
            return false;
        h_raw = -h_raw;
        flip = false;
    }
    if (w <= 0 || h_raw <= 0 || w > 32768 || h_raw > 32768)
        return false;
    if (comp != 0 && comp != 3)
        return false; /* BI_RGB and BI_BITFIELDS(3->treated raw) only */
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        return false;
    uint32_t pal_off = 14 + hsz;
    unsigned char pal[256 * 4] = { 0 };
    if (bpp <= 8) {
        int cnt = ncolors ? (int)ncolors : (1 << bpp);
        for (int i = 0; i < cnt && i < 256; i++) {
            size_t o = pal_off + (size_t)i * 4;
            if (o + 4 > n)
                break;
            pal[i * 4 + 0] = p[o + 2]; /* BGR(A) -> RGB */
            pal[i * 4 + 1] = p[o + 1];
            pal[i * 4 + 2] = p[o];
            pal[i * 4 + 3] = 255;
        }
    }
    /* BI_BITFIELDS: the channel masks follow a 40-byte header or sit
     * at offset 40 of a longer one (the alpha mask needs 56 bytes) */
    uint32_t rmask = 0, gmask = 0, bmask = 0, amask = 0;
    if (comp == 3 && n >= 66) {
        rmask = le32(p + 54);
        gmask = le32(p + 58);
        bmask = le32(p + 62);
        /* the alpha mask is part of a 56-byte header, or the fourth mask
         * after a 40-byte one when the colour rows start past it */
        if (hsz >= 56 || (hsz == 40 && off == 14 + 40 + 16))
            amask = n >= 70 ? le32(p + 66) : 0;
    }
    /* the row stride: bits per row rounded UP to whole bytes, then
     * padded to 4. The old (w*bpp/8 + 3) & ~3 truncated first and
     * computed 4 where 1-bpp 33px needs 5 — both rows then decoded
     * from the wrong bytes, and the bounds check below used the same
     * too-small stride so it never caught it. */
    size_t stride = ((size_t)w * bpp + 31) / 32 * 4;
    if ((size_t)off + stride * (size_t)h_raw > n)
        return false;
    out->w = w;
    out->h = h_raw;
    out->pixels = fdk__mem_alloc((size_t)w * (size_t)h_raw, 4);
    if (!out->pixels)
        return false;
    for (int32_t y = 0; y < h_raw; y++) {
        int32_t dy = flip ? h_raw - 1 - y : y;
        const unsigned char *row = p + off + (size_t)y * stride;
        for (int32_t x = 0; x < w; x++) {
            uint32_t *dst = &out->pixels[(size_t)dy * w + x];
            if (bpp == 1) {
                int idx = (row[x / 8] >> (7 - x % 8)) & 1;
                *dst = FDK_RGBA(pal[idx * 4], pal[idx * 4 + 1],
                                pal[idx * 4 + 2], 255);
            } else if (bpp == 4) {
                int idx = (row[x / 2] >> (4 - 4 * (x % 2))) & 15;
                *dst = FDK_RGBA(pal[idx * 4], pal[idx * 4 + 1],
                                pal[idx * 4 + 2], 255);
            } else if (bpp == 8) {
                *dst = FDK_RGBA(pal[row[x] * 4], pal[row[x] * 4 + 1],
                                pal[row[x] * 4 + 2], 255);
            } else if (comp == 3) { /* 16 or 32 bits through the masks */
                uint32_t v = (uint32_t)row[x * (bpp / 8)] | (uint32_t)row[x * (bpp / 8) + 1] << 8;
                if (bpp == 32)
                    v |= (uint32_t)row[x * 4 + 2] << 16 | (uint32_t)row[x * 4 + 3] << 24;
                *dst = FDK_RGBA(bitfield(v, rmask), bitfield(v, gmask), bitfield(v, bmask),
                                amask ? bitfield(v, amask) : 255);
            } else if (bpp == 16) {
                uint16_t v = row[x * 2] | row[x * 2 + 1] << 8;
                *dst = FDK_RGBA((v >> 10 & 31) * 8, (v >> 5 & 31) * 8,
                                (v & 31) * 8, 255);
            } else if (bpp == 24) {
                *dst = FDK_RGBA(row[x * 3 + 2], row[x * 3 + 1], row[x * 3], 255);
            } else { /* 32 */
                *dst = FDK_RGBA(row[x * 4 + 2], row[x * 4 + 1], row[x * 4],
                                row[x * 4 + 3]);
            }
        }
    }
    return true;
}

/* -------------------------------------------------------------- ICO ------ */
/* One image of an icon or cursor: a BMP DIB whose height counts the
 * colour rows and the AND mask rows, or a PNG stream. The DIB is put
 * behind a BMP file header with the mask rows left out and decoded by
 * the BMP decoder; the AND mask (1 bit per pixel, 1 = transparent) then
 * supplies the alpha channel of images below 32 bits, and of 32-bit
 * images whose alpha channel is entirely zero. */
static bool ico_image(const unsigned char *dib, size_t size, int w, int h, fdk_image *out)
{
    if (size < 40 || memcmp(dib, PNG_SIG, 8) == 0) {
        /* PNG entries carry their own size */
        if (!fdk__png_decode(dib, size, out))
            return false;
        return out->w <= 256 && out->h <= 256;
    }
    uint32_t hsz = le32(dib);
    if (hsz < 40 || hsz > size)
        return false;
    int32_t dib_w = (int32_t)le32(dib + 4), dib_h = (int32_t)le32(dib + 8);
    unsigned bpp = dib[14] | dib[15] << 8;
    uint32_t comp = le32(dib + 16), ncolors = le32(dib + 32);
    if (dib_w <= 0 || dib_w > 256 || dib_h <= 0 || dib_h > 512 || dib_w != w || dib_h < h)
        return false;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        return false;
    if (comp != 0 && comp != 3)
        return false;
    bool masked = dib_h >= 2 * h; /* the AND mask rows follow the colour rows */
    size_t palette = bpp <= 8 ? (size_t)(ncolors && ncolors <= 256 ? ncolors : 1u << bpp) * 4 : 0;
    size_t masks = 0;
    if (comp == 3 && hsz == 40) {
        /* the masks follow the header: three, or four when an alpha mask
         * (0xff000000) is present */
        masks = 12;
        if (size >= 56 && le32(dib + 52) == 0xff000000u)
            masks = 16;
    }
    size_t xor_stride = ((size_t)w * bpp + 31) / 32 * 4;
    size_t colour = hsz + palette + masks + xor_stride * (size_t)h;
    if (colour > size || (masked && colour + ((size_t)(w + 31) / 32) * 4 * (size_t)h > size))
        return false;
    /* a BMP file: header, the DIB with the mask rows left out of the
     * height, the colour rows */
    size_t file_n = 14 + colour;
    unsigned char *file = malloc(file_n);
    if (!file)
        return false;
    memset(file, 0, 14);
    memcpy(file, "BM", 2);
    uint32_t bits = 14 + (uint32_t)(hsz + palette + masks); /* where the colour rows are */
    for (int i = 0; i < 4; i++)
        file[10 + i] = (unsigned char)(bits >> (8 * i));
    memcpy(file + 14, dib, colour);
    for (int i = 0; i < 4; i++)
        file[14 + 8 + i] = (unsigned char)((uint32_t)h >> (8 * i));
    bool ok = bmp_decode(file, file_n, out);
    free(file);
    if (!ok)
        return false;
    if (!masked)
        return true;
    const unsigned char *and = dib + colour;
    size_t and_stride = ((size_t)w + 31) / 32 * 4;
    bool zero_alpha = bpp == 32;
    if (zero_alpha)
        for (size_t i = 0; i < (size_t)w * h && zero_alpha; i++)
            zero_alpha = out->pixels[i] >> 24 == 0;
    if (bpp == 32 && !zero_alpha)
        return true; /* the alpha channel says it all */
    for (int y = 0; y < h; y++) {
        const unsigned char *row = and + (size_t)(h - 1 - y) * and_stride; /* bottom-up */
        for (int x = 0; x < w; x++) {
            bool transparent = (row[x / 8] >> (7 - x % 8)) & 1;
            uint32_t *px = &out->pixels[(size_t)y * w + x];
            /* the colour stays under a transparent alpha */
            *px = transparent ? *px & 0x00ffffffu : *px | 0xff000000u;
        }
    }
    return true;
}

/* An icon (.ico) or cursor (.cur): a directory of images; the largest
 * one is loaded, preferring PNG and 32-bit entries at equal size. */
static bool ico_decode(const unsigned char *p, size_t n, fdk_image *out)
{
    if (n < 6 || p[0] || p[1])
        return false;
    unsigned type = p[2] | p[3] << 8, count = p[4] | p[5] << 8;
    if ((type != 1 && type != 2) || !count || n < 6 + (size_t)count * 16)
        return false;
    int best = -1;
    long best_area = 0;
    int best_rank = 0;
    for (unsigned i = 0; i < count; i++) {
        const unsigned char *e = p + 6 + i * 16;
        int w = e[0] ? e[0] : 256, h = e[1] ? e[1] : 256;
        unsigned depth = e[6] | e[7] << 8;
        uint32_t size = le32(e + 8), off = le32(e + 12);
        if (!size || off > n || size > n - off)
            continue;
        bool png = size >= 8 && memcmp(p + off, PNG_SIG, 8) == 0;
        /* PNG and 32-bit entries carry alpha; then deeper is better */
        int rank = png ? 3 : depth >= 32 ? 2 : depth >= 24 ? 1 : 0;
        long area = (long)w * h;
        if (best < 0 || area > best_area || (area == best_area && rank > best_rank)) {
            best = (int)i;
            best_area = area;
            best_rank = rank;
        }
    }
    if (best < 0)
        return false;
    /* the chosen image, then the others in size order when it fails */
    for (unsigned pass = 0; pass < count; pass++) {
        const unsigned char *e = p + 6 + (size_t)best * 16;
        int w = e[0] ? e[0] : 256, h = e[1] ? e[1] : 256;
        uint32_t size = le32(e + 8), off = le32(e + 12);
        if (ico_image(p + off, size, w, h, out))
            return true;
        fdk_image_free(out);
        /* the next largest entry */
        best = -1;
        long area = (long)w * h;
        best_area = 0;
        best_rank = -1;
        for (unsigned i = 0; i < count; i++) {
            const unsigned char *c = p + 6 + i * 16;
            int cw = c[0] ? c[0] : 256, ch = c[1] ? c[1] : 256;
            uint32_t csize = le32(c + 8), coff = le32(c + 12);
            long ca = (long)cw * ch;
            if (!csize || coff > n || csize > n - coff || ca > area || (ca == area && i == (unsigned)pass))
                continue;
            unsigned depth = c[6] | c[7] << 8;
            bool png = csize >= 8 && memcmp(p + coff, PNG_SIG, 8) == 0;
            int rank = png ? 3 : depth >= 32 ? 2 : depth >= 24 ? 1 : 0;
            if (ca > best_area || (ca == best_area && rank > best_rank)) {
                best = (int)i;
                best_area = ca;
                best_rank = rank;
            }
        }
        if (best < 0)
            break;
        area = best_area;
    }
    return false;
}

/* -------------------------------------------------------------- TGA ------ */
static bool tga_decode(const unsigned char *p, size_t n, fdk_image *out)
{
    if (n < 18)
        return false;
    int id_len = p[0];
    int ctype = p[1];
    int itype = p[2];
    if (ctype != 0 && ctype != 1 && ctype != 9 && ctype != 10 && ctype != 2
        && ctype != 3 && ctype != 11 && ctype != 32 && ctype != 33)
        return false;
    /* accept truecolor (2/10), grayscale (3/11) and colormap (1/9) */
    if (itype != 2 && itype != 3 && itype != 10 && itype != 11)
        return false;
    int w = p[12] | p[13] << 8;
    int h = p[14] | p[15] << 8;
    int depth = p[16];
    int cmap_type = p[1];
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768)
        return false;
    /* cap total pixels: a 25-byte file could claim 32768x32768 and the
     * RLE expansion below mallocs px_n*ppix (up to 4 GB) before a
     * single byte of pixel data is validated — absurd sizes fail
     * cleanly instead of OOM-ing the app (the non-RLE path is already
     * bounded by the file-size check below) */
    if ((size_t)w * (size_t)h > 256u * 1024 * 1024)
        return false;
    if (depth != 8 && depth != 16 && depth != 24 && depth != 32)
        return false;
    bool rle = itype == 10 || itype == 11;
    bool flip_v = !(p[17] & 0x20); /* origin bottom-left by default */
    bool flip_h = p[17] & 0x10;

    const unsigned char *cmap = NULL;
    int cmap_bpp = 0;
    if (cmap_type == 1 || cmap_type == 9) {
        size_t cmap_off = 18 + (size_t)id_len;
        int cmap_start = p[3] | p[4] << 8;
        int cmap_len = p[5] | p[6] << 8;
        cmap_bpp = p[7];
        (void)cmap_start;
        (void)cmap_len;
        if (cmap_bpp != 24 && cmap_bpp != 32)
            return false;
        cmap = p + cmap_off;
        if (cmap_off + (size_t)cmap_len * (cmap_bpp / 8) > n)
            return false;
    }

    size_t off = 18 + (size_t)id_len;
    size_t px_n = (size_t)w * h;
    /* expand RLE into plain pixels first */
    unsigned char *plain = NULL;
    const unsigned char *pix;
    if (rle) {
        size_t ppix = (size_t)(depth / 8);
        plain = fdk__mem_alloc(px_n, ppix);
        if (!plain)
            goto fail;
        size_t rd = 0, wr = 0;
        while (rd < px_n) {
            if (off >= n) {
                goto fail;
            }
            int hdr = p[off++];
            int cnt = (hdr & 0x7F) + 1;
            if (rd + (size_t)cnt > px_n || off + ppix > n) {
                goto fail;
            }
            if (hdr & 0x80) { /* RLE packet */
                for (int i = 0; i < cnt; i++)
                    memcpy(plain + (wr + i) * ppix, p + off, ppix);
                off += ppix;
            } else { /* raw packet */
                if (off + (size_t)cnt * ppix > n) {
                    goto fail;
                }
                memcpy(plain + wr * ppix, p + off, (size_t)cnt * ppix);
                off += (size_t)cnt * ppix;
            }
            rd += (size_t)cnt;
            wr += (size_t)cnt;
        }
        pix = plain;
    } else {
        pix = p + off;
        if (off + px_n * (size_t)(depth / 8) > n)
            goto fail;
    }

    out->w = w;
    out->h = h;
    out->pixels = fdk__mem_alloc(px_n, 4);
    if (!out->pixels) {
        goto fail;
    }
    size_t ppix = (size_t)(depth / 8);
    for (int y = 0; y < h; y++) {
        if (!fdk__image_progress((double)y / h)) {
            fdk__set_error("image: decode cancelled");
            return false;
        }
        int dy = flip_v ? h - 1 - y : y;
        for (int x = 0; x < w; x++) {
            int dx = flip_h ? w - 1 - x : x;
            const unsigned char *s = pix + ((size_t)y * w + x) * ppix;
            uint32_t *dst = &out->pixels[(size_t)dy * w + dx];
            if (itype == 3 || itype == 11) { /* grayscale */
                if (depth == 8)
                    *dst = FDK_RGBA(s[0], s[0], s[0], 255);
                else /* 16-bit gray scaled? treat as 8+alpha */
                    *dst = FDK_RGBA(s[0], s[0], s[0], s[1]);
            } else if (cmap) {
                int idx = s[0];
                if (cmap_bpp == 24)
                    *dst = FDK_RGBA(cmap[idx * 3 + 2], cmap[idx * 3 + 1],
                                    cmap[idx * 3], 255);
                else
                    *dst = FDK_RGBA(cmap[idx * 4 + 2], cmap[idx * 4 + 1],
                                    cmap[idx * 4], cmap[idx * 4 + 3]);
            } else if (depth == 32) {
                *dst = FDK_RGBA(s[2], s[1], s[0], s[3]);
            } else if (depth == 24) {
                *dst = FDK_RGBA(s[2], s[1], s[0], 255);
            } else { /* 16-bit truecolor: 5-5-5 + 1 flag */
                uint16_t v = s[0] | s[1] << 8;
                if (v & 0x8000)
                    *dst = FDK_RGBA((v >> 10 & 31) * 8, (v >> 5 & 31) * 8,
                                    (v & 31) * 8, 255);
                else
                    *dst = FDK_RGBA((v >> 10 & 31) * 8, (v >> 5 & 31) * 8,
                                    (v & 31) * 8, 255);
            }
        }
    }
    free(plain);
    return true;
fail:
    free(plain);
    return false;
}

/* --------------------------------------------------------- PPM / PGM ----- */
static bool ppm_decode(const unsigned char *p, size_t n, fdk_image *out)
{
    if (n < 2)
        return false;
    bool pgm = p[0] == 'P' && p[1] == '5';
    bool ppm = p[0] == 'P' && p[1] == '6';
    if (!pgm && !ppm)
        return false;
    size_t i = 2;
    int vals[3]; /* w h maxval */
    int nv = 0;
    while (nv < 3 && i < n) {
        while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r'
                         || p[i] == '\n'))
            i++;
        if (i < n && p[i] == '#') { /* comment to end of line */
            while (i < n && p[i] != '\n')
                i++;
            continue;
        }
        int v = 0;
        bool got = false;
        while (i < n && p[i] >= '0' && p[i] <= '9') {
            v = v * 10 + (p[i] - '0');
            i++;
            got = true;
            if (v > 65535)
                return false;
        }
        if (got)
            vals[nv++] = v;
        else if (i < n)
            return false; /* junk where a number belongs */
    }
    if (nv < 3 || i >= n)
        return false;
    int w = vals[0], h = vals[1], maxv = vals[2];
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768 || maxv <= 0 || maxv > 65535)
        return false;
    i++; /* exactly one whitespace after maxval */
    int ch = ppm ? 3 : 1;
    bool wide = maxv > 255;
    size_t need = (size_t)w * h * ch * (wide ? 2 : 1);
    if (i + need > n)
        return false;
    out->w = w;
    out->h = h;
    out->pixels = fdk__mem_alloc((size_t)w * (size_t)h, 4);
    if (!out->pixels)
        return false;
    const unsigned char *d = p + i;
    for (int y = 0; y < h; y++) {
        if (!fdk__image_progress((double)y / h)) {
            fdk__set_error("image: decode cancelled");
            return false;
        }
        for (int x = 0; x < w; x++) {
            uint32_t *dst = &out->pixels[(size_t)y * w + x];
            if (ppm) {
                if (wide) {
                    size_t o = ((size_t)y * w + x) * 6;
                    *dst = FDK_RGBA(d[o] << 8 | d[o + 1], d[o + 2] << 8 | d[o + 3],
                                    d[o + 4] << 8 | d[o + 5], 255);
                } else {
                    size_t o = ((size_t)y * w + x) * 3;
                    *dst = FDK_RGBA(d[o], d[o + 1], d[o + 2], 255);
                }
            } else {
                if (wide) {
                    size_t o = ((size_t)y * w + x) * 2;
                    int g = d[o] << 8 | d[o + 1];
                    *dst = FDK_RGBA(g >> 8, g >> 8, g >> 8, 255);
                } else {
                    int g = d[((size_t)y * w + x)];
                    *dst = FDK_RGBA(g, g, g, 255);
                }
            }
        }
    }
    return true;
}

/* ------------------------------------------------------- public API ------ */

static unsigned char *read_file(const char *path, size_t *n_out)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz <= 0 || sz > (1L << 30)) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    unsigned char *buf = malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *n_out = (size_t)sz;
    return buf;
}

/* a deep copy of a decoded image */
static bool copy_image(const fdk_image *src, fdk_image *dst)
{
    dst->w = src->w;
    dst->h = src->h;
    dst->pixels = NULL;
    if (src->w <= 0 || src->h <= 0 || !src->pixels)
        return src->w >= 0 && src->h >= 0;
    dst->pixels = fdk__mem_alloc((size_t)src->w * src->h, sizeof *dst->pixels);
    if (!dst->pixels)
        return false;
    memcpy(dst->pixels, src->pixels, (size_t)src->w * src->h * sizeof *dst->pixels);
    return true;
}

fdk_anim_image *fdk_anim_image_load(const char *path)
{
    if (!path) {
        fdk__set_error("image: no path");
        return NULL;
    }
    size_t n = 0;
    unsigned char *buf = read_file(path, &n);
    if (!buf) {
        fdk__set_error("image: cannot read %s", path);
        return NULL;
    }
    fdk_anim_image *a;
    if (n >= 12 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WEBP", 4) == 0)
        a = fdk__webp_decode_anim(buf, n);
    else
        a = fdk__gif_decode(buf, n);
    free(buf);
    return a;
}

fdk_anim_image *fdk_anim_image_load_mem(const void *data, size_t size)
{
    if (!data || !size || size > (size_t)(1u << 30)) {
        fdk__set_error("image: %s", data || size ? "the data is too large" : "no data to decode");
        return NULL;
    }
    unsigned char *buf = malloc(size);
    if (!buf) {
        fdk__set_error("image: out of memory for %zu bytes", size);
        return NULL;
    }
    memcpy(buf, data, size);
    fdk_anim_image *a;
    if (size >= 12 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WEBP", 4) == 0)
        a = fdk__webp_decode_anim(buf, size);
    else
        a = fdk__gif_decode(buf, size);
    free(buf);
    if (!a)
        fdk__set_error("image: the memory is not an animated GIF or WebP");
    return a;
}

/* decode a buffer (freed here); path names the file in error messages */
static int image_decode(unsigned char *buf, size_t n, fdk_image *out, const char *path, int flags)
{
    bool ok = false;
    /* a format whose decoder names the damage in its error */
    bool named = false;
    if (n >= 8 && memcmp(buf, PNG_SIG, 8) == 0)
        ok = fdk__png_decode(buf, n, out);
    else if (n >= 3 && buf[0] == 0xff && buf[1] == 0xd8 && buf[2] == 0xff) {
        named = true;
        ok = fdk__jpeg_decode(buf, n, out);
    } else if (n >= 6 && memcmp(buf, "GIF8", 4) == 0) {
        /* the first frame of the animation */
        named = true;
        fdk_anim_image *a = fdk__gif_decode(buf, n);
        if (a) {
            const fdk_image *first = fdk_anim_image_render(a, 0);
            ok = first && copy_image(first, out);
            fdk_anim_image_free(a);
        }
    } else if (n >= 12 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WEBP", 4) == 0) {
        named = true;
        ok = fdk__webp_decode(buf, n, out);
    } else if (n >= 6 && !buf[0] && !buf[1] && !buf[3] && (buf[4] || buf[5]) &&
               (buf[2] == 1 || buf[2] == 2)) /* an icon or cursor directory */
        ok = ico_decode(buf, n, out);
    else if (n >= 4 && (memcmp(buf, "II*\0", 4) == 0 || memcmp(buf, "MM\0*", 4) == 0)) {
        named = true;
        ok = fdk__tiff_decode(buf, n, out);
    } else if (n >= 2 && buf[0] == 'B' && buf[1] == 'M')
        ok = bmp_decode(buf, n, out);
    else if (n >= 2 && (buf[0] == 'P' && (buf[1] == '5' || buf[1] == '6')))
        ok = ppm_decode(buf, n, out);
    else if (n >= 18)
        ok = tga_decode(buf, n, out); /* TGA has no magic; try it last */
    /* upright, as every image viewer shows it: the EXIF orientation of
     * the file turns the pixels; an embedded ICC profile of the common
     * matrix/TRC RGB shape converts them to sRGB, as colour-managed
     * viewers show them (unless asked to keep the profile's samples) */
    int orientation = ok && out->pixels ? fdk__image_orientation(buf, n) : 0;
    size_t profile_len = 0;
    uint8_t *profile = ok && out->pixels && !(flags & FDK_IMAGE_KEEP_PROFILE)
                           ? fdk__image_profile(buf, n, &profile_len)
                           : NULL;
    if (profile && profile_len >= 20 && !memcmp(profile + 16, "CMYK", 4) &&
        n >= 4 && !memcmp(buf, "II", 2)) {
        /* a CMYK TIFF with a CMYK profile: its inks convert through the
         * profile, not by their plain inversion */
        uint8_t *inks = NULL;
        int iw, ih;
        if (fdk__tiff_decode_inks(buf, n, &iw, &ih, &inks)) {
            fdk_image conv;
            memset(&conv, 0, sizeof conv);
            if (fdk__icc_apply_cmyk(profile, profile_len, inks, iw, ih, &conv)) {
                free(out->pixels);
                *out = conv;
            } else {
                fdk_image_free(&conv);
            }
            free(inks);
        }
    } else if (profile) {
        if (fdk__icc_applies(profile, profile_len))
            fdk__icc_apply(profile, profile_len, out);
    }
    free(buf);
    free(profile);
    if (!ok || !out->pixels) {
        if (named) {
            /* the decoder says what is wrong with the file; keep that */
            char reason[256];
            snprintf(reason, sizeof reason, "%s", fdk_last_error());
            fdk__set_error("image: %s: %s", path, reason);
        } else {
            fdk__set_error("image: %s is not a supported/valid image "
                           "(PNG, JPEG, GIF, WebP, TIFF, ICO, BMP, TGA, PPM, PGM)", path);
        }
        fdk_image_free(out);
        return -1;
    }
    if (orientation >= 2 && orientation <= 8 && !fdk__image_orient(out, orientation)) {
        fdk__set_error("image: %s: out of memory to turn the image upright", path);
        fdk_image_free(out);
        return -1;
    }
    fdk__image_progress(1.0); /* the decode is over, whatever the decoder reported */
    return 0;
}

int fdk_image_load(const char *path, fdk_image *out)
{
    if (!path || !out)
        return -1;
    memset(out, 0, sizeof *out);
    size_t n = 0;
    unsigned char *buf = read_file(path, &n);
    if (!buf) {
        fdk__set_error("image: cannot read %s", path);
        return -1;
    }
    return image_decode(buf, n, out, path, 0);
}

int fdk_image_load_ex(const char *path, fdk_image *out, int flags)
{
    if (!path || !out)
        return -1;
    memset(out, 0, sizeof *out);
    size_t n = 0;
    unsigned char *buf = read_file(path, &n);
    if (!buf) {
        fdk__set_error("image: cannot read %s", path);
        return -1;
    }
    return image_decode(buf, n, out, path, flags);
}

int fdk_image_load_mem(const void *data, size_t size, fdk_image *out)
{
    if (!out)
        return -1;
    memset(out, 0, sizeof *out);
    if (!data || !size || size > (size_t)(1u << 30)) { /* the file reader's limit */
        fdk__set_error("image: %s", !data || !size ? "no data to decode" : "the data is too large");
        return -1;
    }
    unsigned char *buf = malloc(size);
    if (!buf) {
        fdk__set_error("image: out of memory for %zu bytes", size);
        return -1;
    }
    memcpy(buf, data, size);
    return image_decode(buf, size, out, "<memory>", 0);
}

int fdk_image_load_mem_ex(const void *data, size_t size, fdk_image *out, int flags)
{
    if (!out)
        return -1;
    memset(out, 0, sizeof *out);
    if (!data || !size || size > (size_t)(1u << 30)) { /* the file reader's limit */
        fdk__set_error("image: %s", !data || !size ? "no data to decode" : "the data is too large");
        return -1;
    }
    unsigned char *buf = malloc(size);
    if (!buf) {
        fdk__set_error("image: out of memory for %zu bytes", size);
        return -1;
    }
    memcpy(buf, data, size);
    return image_decode(buf, size, out, "<memory>", flags);
}

void fdk_image_free(fdk_image *img)
{
    if (img && img->pixels)
        free(img->pixels);
    if (img) {
        img->pixels = NULL;
        img->w = img->h = 0;
    }
}

/* ------------------------------------------------------------- drawing */

typedef struct {
    double lo, hi, coverage;
    int first, end;
} footprint;

/* An interval one source pixel wide gives the two bilinear weights
 * as overlap lengths. A wider interval integrates all covered samples. */
static footprint sample_axis(int pixel, double origin, double extent, int n)
{
    double a = fmax(pixel, origin), b = fmin(pixel+1, origin+extent);
    double lo = fmin(n, fmax(0, (a-origin)/extent*n));
    double hi = fmax(0, fmin(n, (b-origin)/extent*n));
    if (extent >= n) {
        lo = fmin(n-1, fmax(0, (lo+hi-1)*.5));
        hi = fmin(n, lo+1); /* the last texel's neighbour stays inside the row */
    }
    return (footprint){lo,hi,b-a,(int)lo,(int)ceil(hi)};
}

/* the row weights of a footprint: dy[j - y.first] for each of its texels */
static void axis_weights(const footprint *f, double *w)
{
    for (int j = f->first; j < f->end; j++)
        w[j - f->first] = fmin(j+1,f->hi) - fmax(j,f->lo);
}

/* dy: the row weights of y (axis_weights), or NULL to compute them */
static fdk_color filtered(const fdk_image *img, footprint x, footprint y,
                          const double *dy, const double *dxv)
{
    double alpha = 0, red = 0, green = 0, blue = 0;
    for (int j = y.first; j < y.end; j++) {
        double dyj = dy ? dy[j - y.first] : fmin(j+1,y.hi) - fmax(j,y.lo);
        const fdk_color *row = img->pixels + (size_t)j*img->w;
        for (int i = x.first; i < x.end; i++) {
            double dx = dxv ? dxv[i - x.first] : fmin(i+1,x.hi) - fmax(i,x.lo);
            fdk_color c = row[i];
            double weight = dx*dyj*fdk_color_a(c);
            alpha += weight;
            red += weight*fdk_color_r(c);
            green += weight*fdk_color_g(c);
            blue += weight*fdk_color_b(c);
        }
    }
    if (alpha <= 0)
        return 0;
    double area = (x.hi-x.lo)*(y.hi-y.lo);
    unsigned a = (unsigned)(alpha*x.coverage*y.coverage/area+.5);
    return FDK_RGBA((unsigned)(red/alpha+.5), (unsigned)(green/alpha+.5),
                    (unsigned)(blue/alpha+.5), a);
}

void fdk_canvas_draw_image_at(fdk_canvas *cv, const fdk_image *img,
                              double x, double y, double w, double h)
{
    (void)fdk__record_image(cv, img, x, y, w, h);
    if (!cv || !cv->pixels || !img || !img->pixels || img->w <= 0 || img->h <= 0
        || !(w > 0) || !(h > 0) || !isfinite(x) || !isfinite(y)
        || !isfinite(x+w) || !isfinite(y+h))
        return;
    if (!fdk__ctm_identity(cv) && !fdk__shift_doubles(cv, &x, &y)) {
        fdk__xform_image(cv, img, x, y, w, h);
        return;
    }
    double l = fmax(cv->clip_x, floor(x)), t = fmax(cv->clip_y, floor(y));
    double r = fmin(cv->clip_x+cv->clip_w, ceil(x+w));
    double b = fmin(cv->clip_y+cv->clip_h, ceil(y+h));
    if (r <= l || b <= t)
        return;
    bool direct = img->w == w && img->h == h && floor(x) == x && floor(y) == y;
    bool skip = fdk__skips_transparent(cv);
    bool compositing = fdk__compositing(cv); /* once per draw, not per pixel */
    int span = (int)r - (int)l;
    /* the horizontal footprints and their tap weights depend on the
     * column alone: once per draw instead of once per pixel */
    footprint stack_fx[256];
    footprint *fx = span <= 256 ? stack_fx : malloc((size_t)span * sizeof *fx);
    size_t stack_fxo[257];
    size_t *fxo = span <= 256 ? stack_fxo : malloc(((size_t)span + 1) * sizeof *fxo);
    double *fxw = NULL;
    if (!fx || !fxo)
        goto out;
    if (!direct) {
        for (int i = 0; i < span; i++)
            fx[i] = sample_axis((int)l + i, x, w, img->w);
        fxo[0] = 0;
        for (int i = 0; i < span; i++)
            fxo[i + 1] = fxo[i] + (size_t)(fx[i].end - fx[i].first);
        fxw = malloc(fxo[span] ? fxo[span] * sizeof *fxw : 1);
        if (!fxw)
            goto out;
        for (int i = 0; i < span; i++)
            axis_weights(&fx[i], fxw + fxo[i]);
    }
    for (int py = (int)t; py < (int)b; py++) {
        fdk_color *dst = cv->pixels + (size_t)py*(cv->stride/4);
        footprint fy = sample_axis(py,y,h,img->h);
        double dy[64];
        const double *dyv = NULL;
        if (!direct && fy.end - fy.first <= 64 && fy.end - fy.first > 0) {
            axis_weights(&fy, dy);
            dyv = dy;
        }
        for (int px = (int)l; px < (int)r; px++) {
            int column = px - (int)l;
            fdk_color c = direct ? img->pixels[(size_t)(py-y)*img->w+(size_t)(px-x)]
                                 : filtered(img, fx[column], fy, dyv, fxw + fxo[column]);
            if (fdk_color_a(c) == 255 && !compositing && !cv->deep) {
                dst[px] = c; /* the plain blend of an opaque source is the source */
                continue;
            }
            if (fdk_color_a(c) || !skip)
                dst[px] = fdk__composite_pixel(cv, dst[px], c);
        }
    }
    fdk__canvas_damage(cv,(int)l,(int)t,(int)(r-l),(int)(b-t));
out:
    free(fxw);
    if (fx != stack_fx)
        free(fx);
    if (fxo != stack_fxo)
        free(fxo);
}

void fdk_canvas_draw_image_scaled(fdk_canvas *cv, const fdk_image *img,
                                  int x, int y, int w, int h)
{
    fdk_canvas_draw_image_at(cv,img,x,y,w,h);
}

void fdk_canvas_draw_image(fdk_canvas *cv, const fdk_image *img, int x, int y)
{
    if (img)
        fdk_canvas_draw_image_at(cv,img,x,y,img->w,img->h);
}

/* ------------------------------------------------------- 16-bit pictures ---
 * fdk_image16: a picture with 16 bits per channel. A PNG with 16-bit
 * samples decodes at full depth (png_decode's other output); every
 * other picture loads at 8 bits and is scaled (v * 257). The canvas
 * draws them with the 8-bit resampling's footprints, averaging the
 * 16-bit samples (premultiplied) and blending over the canvas pixel in
 * 16-bit arithmetic before the one quantization to 8 bits.
 */

static int image_scale16(const fdk_image *img, fdk_image16 *out)
{
    out->w = img->w;
    out->h = img->h;
    out->pixels = fdk__mem_alloc((size_t)img->w * (size_t)img->h * 4, 2);
    if (!out->pixels)
        return -1;
    size_t n = (size_t)img->w * (size_t)img->h;
    for (size_t i = 0; i < n; i++) {
        uint32_t p = img->pixels[i];
        out->pixels[i * 4 + 0] = (uint16_t)(((p >> 16) & 255) * 257u);
        out->pixels[i * 4 + 1] = (uint16_t)(((p >> 8) & 255) * 257u);
        out->pixels[i * 4 + 2] = (uint16_t)((p & 255) * 257u);
        out->pixels[i * 4 + 3] = (uint16_t)(((p >> 24) & 255) * 257u);
    }
    return 0;
}

static int image_decode16(unsigned char *buf, size_t n, fdk_image16 *out, const char *path)
{
    memset(out, 0, sizeof *out);
    if (n >= 8 && !memcmp(buf, PNG_SIG, 8)) {
        int orientation = fdk__image_orientation(buf, n);
        if (!fdk__png_decode16(buf, n, out)) {
            free(buf);
            fdk__set_error("image: %s is not a supported/valid image (PNG, JPEG, GIF, WebP, TIFF, ICO, BMP, TGA, PPM, PGM)",
                           path);
            return -1;
        }
        free(buf);
        if (orientation >= 2 && orientation <= 8) {
            void *turned;
            int w, h;
            if (!fdk__pixels_orient(out->pixels, out->w, out->h, orientation, 4 * sizeof(uint16_t), &turned, &w, &h)) {
                fdk_image16_free(out);
                fdk__set_error("image: out of memory");
                return -1;
            }
            free(out->pixels);
            out->pixels = turned;
            out->w = w;
            out->h = h;
        }
        return 0;
    }
    if (n >= 8 && (!memcmp(buf, "II\x2a\x00", 4) || !memcmp(buf, "MM\x00\x2a", 4))) {
        /* a TIFF decodes at the depth of its samples: 16-bit samples
         * stay at 16 bits, the others scale as they load at 8 */
        int orientation = fdk__image_orientation(buf, n);
        if (!fdk__tiff_decode16(buf, n, out)) {
            free(buf);
            fdk__set_error("image: %s is not a supported/valid image (PNG, JPEG, GIF, WebP, TIFF, ICO, BMP, TGA, PPM, PGM)",
                           path);
            return -1;
        }
        free(buf);
        if (orientation >= 2 && orientation <= 8) {
            void *turned;
            int w, h;
            if (!fdk__pixels_orient(out->pixels, out->w, out->h, orientation, 4 * sizeof(uint16_t), &turned, &w, &h)) {
                fdk_image16_free(out);
                fdk__set_error("image: out of memory");
                return -1;
            }
            free(out->pixels);
            out->pixels = turned;
            out->w = w;
            out->h = h;
        }
        return 0;
    }
    fdk_image img;
    memset(&img, 0, sizeof img);
    if (image_decode(buf, n, &img, path, 0) != 0)
        return -1;
    int r = image_scale16(&img, out);
    fdk_image_free(&img);
    if (r != 0)
        fdk__set_error("image: out of memory");
    return r;
}

int fdk_image_load16(const char *path, fdk_image16 *out)
{
    if (!path || !out)
        return -1;
    memset(out, 0, sizeof *out);
    size_t n = 0;
    unsigned char *buf = read_file(path, &n);
    if (!buf) {
        fdk__set_error("image: cannot read %s", path);
        return -1;
    }
    return image_decode16(buf, n, out, path);
}

int fdk_image_load_mem16(const void *data, size_t size, fdk_image16 *out)
{
    if (!data || !out)
        return -1;
    memset(out, 0, sizeof *out);
    unsigned char *buf = malloc(size);
    if (!buf) {
        fdk__set_error("image: out of memory");
        return -1;
    }
    memcpy(buf, data, size);
    return image_decode16(buf, size, out, "<memory>");
}

void fdk_image16_free(fdk_image16 *img)
{
    if (!img)
        return;
    free(img->pixels);
    img->pixels = NULL;
    img->w = img->h = 0;
}

int fdk_image16_to_image(const fdk_image16 *img, fdk_image *out)
{
    if (!img || !img->pixels || img->w <= 0 || img->h <= 0 || !out)
        return -1;
    memset(out, 0, sizeof *out);
    out->w = img->w;
    out->h = img->h;
    out->pixels = fdk__mem_alloc((size_t)img->w * (size_t)img->h, 4);
    if (!out->pixels)
        return -1;
    size_t n = (size_t)img->w * (size_t)img->h;
    for (size_t i = 0; i < n; i++) {
        const uint16_t *p = img->pixels + i * 4;
        /* 16 bits to 8: v / 257 rounded (65535 is 255) */
        out->pixels[i] = ((uint32_t)((p[3] + 128) / 257) << 24) | ((uint32_t)((p[0] + 128) / 257) << 16) |
                         ((uint32_t)((p[1] + 128) / 257) << 8) | (uint32_t)((p[2] + 128) / 257);
    }
    return 0;
}

/* the average of the 16-bit samples under a footprint, premultiplied;
 * straight alpha in out (0 when nothing is covered) */
static void filtered16(const fdk_image16 *img, footprint x, footprint y, const double *dy, uint32_t out[4])
{
    double alpha = 0, red = 0, green = 0, blue = 0;
    for (int j = y.first; j < y.end; j++) {
        double dyj = dy ? dy[j - y.first] : fmin(j + 1, y.hi) - fmax(j, y.lo);
        const uint16_t *row = img->pixels + (size_t)j * img->w * 4;
        for (int i = x.first; i < x.end; i++) {
            double dx = fmin(i + 1, x.hi) - fmax(i, x.lo);
            const uint16_t *c = row + i * 4;
            double weight = dx * dyj * c[3];
            alpha += weight;
            red += weight * c[0];
            green += weight * c[1];
            blue += weight * c[2];
        }
    }
    if (alpha <= 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    double area = (x.hi - x.lo) * (y.hi - y.lo);
    out[3] = (uint32_t)(alpha * x.coverage * y.coverage / area + .5);
    out[0] = (uint32_t)(red / alpha + .5);
    out[1] = (uint32_t)(green / alpha + .5);
    out[2] = (uint32_t)(blue / alpha + .5);
}

/* a 16-bit straight-alpha sample over a canvas pixel, in 16-bit
 * arithmetic under the canvas's opacity, quantized once */
static fdk_color composite16(const fdk_canvas *cv, fdk_color dst, const uint32_t s[4])
{
    /* straight source-over: the source and the backdrop weighted by
     * their alphas (premultiplied), the sum divided by the result alpha
     * — over an opaque backdrop that alpha is 1 and the division is the
     * one by 65535; over a translucent one it is not (the colour was
     * left premultiplied there once) */
    uint64_t a = (uint64_t)llround(cv->opacity * 65535.0) * s[3] / 65535;
    uint64_t ia = 65535 - a;
    uint64_t da = (uint64_t)((dst >> 24) & 255) * 257ull;
    uint64_t al = a * 65535 + ia * da; /* the result alpha, times 65535 */
    if (!al)
        return 0;
    unsigned r = (unsigned)(((uint64_t)s[0] * a * 65535 + ((dst >> 16) & 255) * 257ull * ia * da + al / 2) / al);
    unsigned g = (unsigned)(((uint64_t)s[1] * a * 65535 + ((dst >> 8) & 255) * 257ull * ia * da + al / 2) / al);
    unsigned b = (unsigned)(((uint64_t)s[2] * a * 65535 + (dst & 255) * 257ull * ia * da + al / 2) / al);
    unsigned alpha = (unsigned)((al + 32767) / 65535);
    return ((uint32_t)((alpha + 128) / 257) << 24) | ((uint32_t)((r + 128) / 257) << 16) |
           ((uint32_t)((g + 128) / 257) << 8) | (uint32_t)((b + 128) / 257);
}

/* the picture at 8 bits in sRGB from the samples of `from` (sRGB: each
 * sample rounded to v / 257; another space: converted, clipped) */
static int image16_to_image_as(const fdk_image16 *img, fdk_color_space from, fdk_image *out)
{
    if (from == FDK_COLOR_SRGB)
        return fdk_image16_to_image(img, out);
    if (!img || !img->pixels || img->w <= 0 || img->h <= 0)
        return -1;
    size_t n = (size_t)img->w * (size_t)img->h;
    fdk_image conv;
    conv.w = img->w;
    conv.h = img->h;
    conv.pixels = malloc(n * sizeof *conv.pixels);
    if (!conv.pixels) {
        fdk__set_error("image: out of memory");
        return -1;
    }
    for (size_t i = 0; i < n; i++)
        fdk__color_space_to_srgb8(from, img->pixels + 4 * i, &conv.pixels[i]);
    *out = conv;
    return 0;
}

static void draw_image16(fdk_canvas *cv, const fdk_image16 *img, double x, double y,
                         double w, double h, fdk_color_space from);

void fdk_canvas_draw_image16_at(fdk_canvas *cv, const fdk_image16 *img, double x, double y, double w, double h)
{
    draw_image16(cv, img, x, y, w, h, FDK_COLOR_SRGB);
}

static void draw_image16(fdk_canvas *cv, const fdk_image16 *img, double x, double y,
                         double w, double h, fdk_color_space from)
{
    if (!cv || !cv->pixels || !img || !img->pixels || img->w <= 0 || img->h <= 0 || !(w > 0) || !(h > 0) ||
        !isfinite(x) || !isfinite(y) || !isfinite(x + w) || !isfinite(y + h))
        return;
    bool direct16 = fdk__ctm_identity(cv) || fdk__shift_doubles(cv, &x, &y);
    /* a 16-bit canvas composites every operator at 16 bits (the source
     * goes onto the samples themselves, below) */
    bool blend16 = cv->deep || cv->blend == FDK_BLEND_SOURCE_OVER;
    if (!direct16 || !blend16 || cv->rec) {
        /* the 8-bit path: rounded, recorded, transformed or blended */
        fdk_image img8;
        if (image16_to_image_as(img, from, &img8) != 0)
            return;
        fdk_canvas_draw_image_at(cv, &img8, x, y, w, h);
        fdk_image_free(&img8);
        return;
    }
    /* the source samples reach the canvas in its space: a picture of
     * another space is converted per pixel (an sRGB picture on an sRGB
     * canvas, the common case, is not touched) */
    fdk_color_space to = fdk_canvas_get_color_space(cv);
    bool convert = from != to;
    if (!cv->deep)
        to = FDK_COLOR_SRGB, convert = from != FDK_COLOR_SRGB;
    double l = fmax(cv->clip_x, floor(x)), t = fmax(cv->clip_y, floor(y));
    double r = fmin(cv->clip_x + cv->clip_w, ceil(x + w));
    double b = fmin(cv->clip_y + cv->clip_h, ceil(y + h));
    if (r <= l || b <= t)
        return;
    bool direct = img->w == w && img->h == h && floor(x) == x && floor(y) == y;
    bool skip = fdk__skips_transparent(cv);
    int span = (int)r - (int)l;
    footprint stack_fx[256];
    footprint *fx = span <= 256 ? stack_fx : malloc((size_t)span * sizeof *fx);
    if (!fx)
        return;
    if (!direct)
        for (int i = 0; i < span; i++)
            fx[i] = sample_axis((int)l + i, x, w, img->w);
    uint16_t *deep = cv->deep ? cv->deep + (size_t)(int)t * cv->w * 4 : NULL;
    for (int py = (int)t; py < (int)b; py++) {
        fdk_color *dst = cv->pixels + (size_t)py * (cv->stride / 4);
        uint16_t *drow = deep ? deep + (size_t)(py - (int)t) * cv->w * 4 : NULL;
        footprint fy = sample_axis(py, y, h, img->h);
        double dy[64];
        const double *dyv = NULL;
        if (!direct && fy.end - fy.first <= 64 && fy.end - fy.first > 0) {
            axis_weights(&fy, dy);
            dyv = dy;
        }
        for (int px = (int)l; px < (int)r; px++) {
            uint32_t s[4];
            if (direct) {
                const uint16_t *p = img->pixels + ((size_t)(py - (int)y) * img->w + (size_t)(px - (int)x)) * 4;
                s[0] = p[0];
                s[1] = p[1];
                s[2] = p[2];
                s[3] = p[3];
            } else {
                filtered16(img, fx[px - (int)l], fy, dyv, s);
            }
            if (s[3] || !skip) {
                if (convert) {
                    uint16_t c[4], in[4] = { (uint16_t)s[0], (uint16_t)s[1],
                                             (uint16_t)s[2], (uint16_t)s[3] };
                    fdk__color_space_to_space(from, in, to, c);
                    for (int k = 0; k < 4; k++)
                        s[k] = c[k];
                }
                if (drow)
                    fdk__deep_composite16((fdk_blend_mode)cv->blend, cv->opacity,
                                          drow + 4 * px, s[0], s[1], s[2], s[3]);
                else
                    dst[px] = composite16(cv, dst[px], s);
            }
        }
    }
    if (deep)
        fdk__deep_view_dirty(cv, (int)l, (int)t, (int)(r - l), (int)(b - t));
    fdk__canvas_damage(cv, (int)l, (int)t, (int)(r - l), (int)(b - t));
    if (fx != stack_fx)
        free(fx);
}

void fdk_canvas_draw_image16(fdk_canvas *cv, const fdk_image16 *img, int x, int y)
{
    if (img)
        fdk_canvas_draw_image16_at(cv, img, x, y, img->w, img->h);
}

void fdk_canvas_draw_image16_as(fdk_canvas *cv, const fdk_image16 *img, int x, int y,
                                fdk_color_space from)
{
    if (img && from >= 0 && from < FDK_COLOR_COUNT)
        draw_image16(cv, img, x, y, img->w, img->h, from);
}

/* ------------------------------------------------------------- streams ---
 * Incremental decoding: the bytes arrive in pieces and the picture
 * becomes available as far as they allow it. A PNG that is not
 * interlaced decodes its rows as its IDAT bytes arrive: the bytes are
 * inflated again from the start at a growing distance (a quarter again
 * or 16 KiB, whichever is more, since the previous attempt — the
 * inflate is not resumable) and every complete row is defiltered and
 * converted; the rows are a preview in the stored orientation and
 * colours. The complete picture of every format comes from the regular
 * decoder, which applies the orientation and the colour profile: a PNG
 * at its IEND chunk, a JPEG at its EOI marker, a GIF at its trailer, a
 * WebP when its RIFF length is reached, the others when the stream is
 * finished.
 */
struct fdk_image_stream {
    unsigned char *buf;
    size_t n, cap;
    int format; /* 0 unknown, 1 PNG, 2 another */
    bool finished;
    bool complete;
    bool error;
    bool iend;
    png_info pi;
    bool ihdr;
    unsigned char *idat;
    size_t idat_n, idat_cap;
    size_t parsed;    /* the chunks parsed up to here */
    size_t skip;      /* bytes of a chunk's CRC still to pass over */
    size_t idat_left; /* the bytes of the IDAT chunk being taken */
    size_t attempted; /* the IDAT bytes at the last inflate */
    fdk_image image;  /* the preview (its first rows) or the picture */
    int rows;
};

static void stream_fail(fdk_image_stream *st, const char *why)
{
    if (!st->error)
        fdk__set_error("image stream: %s", why);
    st->error = true;
}

static bool stream_append(unsigned char **buf, size_t *n, size_t *cap, const unsigned char *data, size_t size)
{
    if (!size)
        return true;
    if (*n + size > *cap) {
        size_t want = *cap ? *cap : 8192;
        while (want < *n + size)
            want *= 2;
        unsigned char *grown = realloc(*buf, want);
        if (!grown)
            return false;
        *buf = grown;
        *cap = want;
    }
    memcpy(*buf + *n, data, size);
    *n += size;
    return true;
}

/* the complete picture through the regular decoder (which takes its
 * own copy of the bytes) */
static void stream_finish(fdk_image_stream *st)
{
    fdk_image img;
    memset(&img, 0, sizeof img);
    if (!st->n) {
        stream_fail(st, "no bytes to decode");
        return;
    }
    unsigned char *copy = malloc(st->n);
    if (!copy) {
        stream_fail(st, "out of memory");
        return;
    }
    memcpy(copy, st->buf, st->n);
    int r = image_decode(copy, st->n, &img, "<stream>", 0);
    if (r != 0) {
        char why[256];
        snprintf(why, sizeof why, "%s", fdk_last_error());
        stream_fail(st, why);
        return;
    }
    free(st->image.pixels);
    st->image = img;
    st->rows = img.h;
    st->complete = true;
    free(st->idat);
    st->idat = NULL;
    st->idat_n = st->idat_cap = 0;
}

/* the rows that the IDAT bytes received so far decode to */
static void stream_preview(fdk_image_stream *st)
{
    unsigned char *raw = NULL;
    size_t raw_n = 0;
    if (!zlib_inflate_partial(st->idat, st->idat_n, &raw, &raw_n)) {
        free(raw);
        stream_fail(st, "the PNG's image data is malformed");
        return;
    }
    st->attempted = st->idat_n;
    size_t stride = png_stride(&st->pi);
    size_t rows = raw ? raw_n / (stride + 1) : 0;
    if (rows > (size_t)st->pi.h)
        rows = (size_t)st->pi.h;
    if (rows != (size_t)st->image.h || !st->image.pixels) {
        uint32_t *pixels = realloc(st->image.pixels, (size_t)st->pi.w * rows * 4);
        if (!pixels && rows) {
            free(raw);
            stream_fail(st, "out of memory");
            return;
        }
        st->image.pixels = pixels;
        st->image.w = st->pi.w;
        st->image.h = (int)rows;
        st->rows = (int)rows;
    }
    int bpp = (png_bpp(st->pi.ctype, st->pi.depth) + 7) / 8;
    for (size_t y = 0; y < rows; y++) {
        unsigned char *row = raw + y * (stride + 1);
        png_defilter(row, y ? row - stride : NULL, stride, bpp);
        png_row_pixels(&st->pi, row + 1, st->image.pixels + y * (size_t)st->pi.w);
    }
    free(raw);
}

static void stream_png(fdk_image_stream *st)
{
    /* the chunks as they arrive; an IDAT chunk's bytes are taken as they
     * come (a chunk may be as long as the whole picture) */
    for (;;) {
        if (st->skip) { /* the CRC of a chunk whose body was taken */
            size_t pass = st->skip < st->n - st->parsed ? st->skip : st->n - st->parsed;
            st->parsed += pass;
            st->skip -= pass;
            if (st->skip)
                break;
        }
        if (st->idat_left) { /* inside an IDAT chunk */
            size_t take = st->idat_left < st->n - st->parsed ? st->idat_left : st->n - st->parsed;
            if (!stream_append(&st->idat, &st->idat_n, &st->idat_cap, st->buf + st->parsed, take)) {
                stream_fail(st, "out of memory");
                return;
            }
            st->parsed += take;
            st->idat_left -= take;
            if (st->idat_left)
                break;
            st->skip = 4;
            continue;
        }
        if (st->iend || st->parsed + 8 > st->n)
            break;
        uint32_t len = (uint32_t)st->buf[st->parsed] << 24 | (uint32_t)st->buf[st->parsed + 1] << 16 |
                       (uint32_t)st->buf[st->parsed + 2] << 8 | st->buf[st->parsed + 3];
        char type[5];
        memcpy(type, st->buf + st->parsed + 4, 4);
        type[4] = 0;
        if (len > 0x7FFFFFFFu) {
            stream_fail(st, "a chunk longer than 2 GiB");
            return;
        }
        if (!strcmp(type, "IDAT")) {
            if (!st->ihdr) {
                stream_fail(st, "image data before the header");
                return;
            }
            st->parsed += 8;
            st->idat_left = len;
            continue;
        }
        if (st->parsed + 12 + (size_t)len > st->n)
            break; /* the whole chunk first (the other chunks are small) */
        const unsigned char *body = st->buf + st->parsed + 8;
        st->parsed += 12 + (size_t)len;
        if (!strcmp(type, "IHDR") || !strcmp(type, "PLTE") || !strcmp(type, "tRNS")) {
            if (!png_describe(&st->pi, type, body, len, &st->ihdr)) {
                stream_fail(st, "the PNG's header chunks are malformed");
                return;
            }
        } else if (!strcmp(type, "IEND")) {
            st->iend = true;
        }
    }
    if (st->iend) {
        stream_finish(st);
        return;
    }
    if (st->finished) {
        stream_finish(st); /* cut short: the regular decoder says so */
        return;
    }
    if (!st->ihdr || !st->idat_n || st->pi.interlace)
        return;
    size_t step = st->attempted > 49152 ? st->attempted / 4 : 16384;
    if (st->idat_n >= st->attempted + step)
        stream_preview(st);
}

static void stream_detect(fdk_image_stream *st)
{
    if (st->n >= 8 && !memcmp(st->buf, PNG_SIG, 8)) {
        st->format = 1;
        st->parsed = 8; /* past the signature */
    }
    else if (st->n >= 6 && (!memcmp(st->buf, "GIF87a", 6) || !memcmp(st->buf, "GIF89a", 6)))
        st->format = 2;
    else if (st->n >= 2 && st->buf[0] == 0xFF && st->buf[1] == 0xD8)
        st->format = 2;
    else if (st->n >= 12 && (!memcmp(st->buf, "RIFF", 4) || !memcmp(st->buf, "II*\0", 4) ||
                             !memcmp(st->buf, "MM\0*", 4)))
        st->format = 2;
    else if (st->n >= 2 && !memcmp(st->buf, "BM", 2))
        st->format = 2;
    else if (st->finished)
        st->format = 2;
}

static bool stream_complete_bytes(const fdk_image_stream *st)
{
    if (st->format == 2 && st->n >= 2 && st->buf[0] == 0xFF && st->buf[1] == 0xD8)
        return st->buf[st->n - 2] == 0xFF && st->buf[st->n - 1] == 0xD9; /* EOI */
    if (st->format == 2 && st->n >= 6 && !memcmp(st->buf, "GIF", 3))
        return st->n >= 2 && st->buf[st->n - 2] == 0 && st->buf[st->n - 1] == 0x3B; /* trailer */
    if (st->format == 2 && st->n >= 12 && !memcmp(st->buf, "RIFF", 4) && !memcmp(st->buf + 8, "WEBP", 4))
        return st->n >= 8 + ((uint32_t)st->buf[4] | (uint32_t)st->buf[5] << 8 | (uint32_t)st->buf[6] << 16 |
                             (uint32_t)st->buf[7] << 24); /* the RIFF length */
    return false;
}

fdk_image_stream *fdk_image_stream_create(void)
{
    return calloc(1, sizeof(fdk_image_stream));
}

void fdk_image_stream_destroy(fdk_image_stream *stream)
{
    if (!stream)
        return;
    free(stream->buf);
    free(stream->idat);
    free(stream->image.pixels);
    free(stream);
}

static void stream_feed(fdk_image_stream *st)
{
    if (!st->format)
        stream_detect(st);
    if (st->format == 1)
        stream_png(st);
    else if (st->format == 2 && (st->finished || stream_complete_bytes(st)))
        stream_finish(st);
}

bool fdk_image_stream_push(fdk_image_stream *stream, const void *data, size_t size)
{
    if (!stream) {
        fdk__set_error("image stream: no stream");
        return false;
    }
    if (stream->error)
        return false; /* fdk_last_error() keeps the stream's own failure */
    if (stream->complete || stream->finished) {
        fdk__set_error("image stream: %s", stream->complete ? "the picture is complete" : "the stream is finished");
        return false;
    }
    if (!data && size) {
        fdk__set_error("image stream: no bytes");
        return false;
    }
    if (!stream_append(&stream->buf, &stream->n, &stream->cap, data, size)) {
        stream_fail(stream, "out of memory");
        return false;
    }
    stream_feed(stream);
    return !stream->error;
}

bool fdk_image_stream_finish(fdk_image_stream *stream)
{
    if (!stream)
        return false;
    if (stream->error || stream->complete)
        return !stream->error;
    stream->finished = true;
    stream_feed(stream);
    return !stream->error;
}

fdk_stream_status fdk_image_stream_status(const fdk_image_stream *stream)
{
    if (!stream || stream->error)
        return FDK_STREAM_ERROR;
    if (stream->complete)
        return FDK_STREAM_DONE;
    return stream->rows ? FDK_STREAM_ROWS : FDK_STREAM_NEED_DATA;
}

const fdk_image *fdk_image_stream_image(const fdk_image_stream *stream)
{
    return stream && stream->image.pixels ? &stream->image : NULL;
}
