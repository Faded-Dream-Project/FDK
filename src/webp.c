/*
 * FDK — WebP decoder: the RIFF container and the VP8L (lossless) codec;
 * the lossy VP8 frames are decoded by src/vp8.c.
 *
 * A WebP file is a RIFF chunk holding "WEBP": a simple file carries one
 * image chunk ("VP8L" lossless or "VP8 " lossy); an extended file starts
 * with "VP8X" (canvas size and flags) and may then hold an ICC profile,
 * animation ("ANIM" and "ANMF" frames), and for lossy pictures an "ALPH"
 * chunk with the alpha plane.
 *
 * VP8L (RFC 9649 section 7 / the VP8 lossless bitstream) packs bits
 * least significant first. After the signature and the dimensions the
 * stream is a "level 0" image: an optional list of transforms (each
 * with its own recursively coded sub-image), an optional colour cache,
 * the Huffman code groups (an optional entropy image maps each block of
 * pixels to a group), and the pixels as literals and LZ77 references.
 * Every pixel is 32-bit ARGB. The inverse transforms undo the predictor,
 * the cross-colour decorrelator, the subtract-green step and the colour
 * indexing (palette) that made the data compressible.
 *
 * Every count, index and distance is checked against the buffer and the
 * picture; a file that runs out of bits before the picture is complete
 * is refused.
 */
#include "fdk_internal.h"

#include <stdlib.h>
#include <string.h>


#define WEBP_MAX_PIXELS (64u << 20) /* canvas or frame */
#define WEBP_MAX_FRAMES FDK_ANIM_MAX_FRAMES

typedef struct {
    const uint8_t *p, *end;
    uint64_t acc;    /* the next bits, least significant first */
    int nbits;
    int pad;         /* zero bits fed past the end of the data */
    bool eos;        /* bits past the end of the data were consumed */
} br;

static void br_init(br *b, const uint8_t *p, size_t n)
{
    b->p = p;
    b->end = p + n;
    b->acc = 0;
    b->nbits = 0;
    b->pad = 0;
    b->eos = false;
}

/* make at least n bits available (n <= 32); past the end of the data
 * zeros are fed and counted, so that a lookahead may reach past the end
 * without harm */
static void br_fill(br *b, int n)
{
    while (b->nbits < n) {
        unsigned byte = 0;
        if (b->p < b->end)
            byte = *b->p++;
        else
            b->pad += 8;
        b->acc |= (uint64_t)byte << b->nbits;
        b->nbits += 8;
    }
}

/* consume n bits; the reader is flagged only when a consumed bit was
 * one of the zero bits fed past the end */
static unsigned br_read(br *b, int n)
{
    if (n == 0)
        return 0;
    br_fill(b, n);
    unsigned v = (unsigned)(b->acc & ((n == 32) ? 0xffffffffu : ((1u << n) - 1)));
    b->acc >>= n;
    b->nbits -= n;
    if (b->pad > b->nbits)
        b->eos = true;
    return v;
}

/* --------------------------------------------------------------- Huffman */

/* A canonical prefix code over `n` symbols given by code lengths. The
 * stream carries each code most significant bit first (the bits of the
 * stream are read least significant first, so the first bit read is the
 * code's high bit). Codes of up to eight bits are found through a table
 * keyed by the eight bits as they come; longer codes are walked. A code
 * with a single symbol reads no bits at all. */
typedef struct {
    uint16_t lut[256];        /* (length << 12) | symbol, 0 when longer */
    uint16_t first[16], count[16], offset[16];
    uint16_t symbols[2400];
    int nsym;
    bool single;              /* one symbol: zero bits */
    uint16_t the_symbol;
} huff;

static int reverse_bits(unsigned v, int n)
{
    unsigned r = 0;
    for (int i = 0; i < n; i++, v >>= 1)
        r = r << 1 | (v & 1);
    return (int)r;
}

/* build the code; false when the lengths do not form a prefix code */
static bool huff_build(huff *h, const uint8_t *lengths, int n)
{
    memset(h, 0, sizeof *h);
    int len_count[16] = { 0 };
    int total = 0, max_len = 0;
    for (int i = 0; i < n; i++) {
        if (lengths[i] > 15)
            return false;
        len_count[lengths[i]]++;
        if (lengths[i]) {
            total++;
            if (lengths[i] > max_len)
                max_len = lengths[i];
        }
    }
    if (total == 0)
        return false;
    if (total == 1) {
        for (int i = 0; i < n; i++)
            if (lengths[i])
                h->the_symbol = (uint16_t)i;
        h->single = true;
        return true;
    }
    /* the code may leave prefixes unused (incomplete) but must never
     * assign one prefix twice (over-subscribed) */
    int sum = 0;
    for (int l = 1; l <= 15; l++)
        sum += len_count[l] << (15 - l);
    if (sum > 1 << 15)
        return false;
    unsigned code = 0;
    int index = 0;
    for (int l = 1; l <= 15; l++) {
        h->first[l] = (uint16_t)code;
        h->count[l] = (uint16_t)len_count[l];
        h->offset[l] = (uint16_t)index;
        code = (code + len_count[l]) << 1;
        index += len_count[l];
    }
    /* canonical order: shorter codes first, then by symbol number */
    uint16_t next[16];
    for (int l = 1; l <= 15; l++)
        next[l] = h->first[l];
    for (int l = 1; l <= 15; l++) {
        int slot = h->offset[l];
        for (int i = 0; i < n; i++) {
            if (lengths[i] != l)
                continue;
            unsigned c = next[l]++;
            h->symbols[slot++] = (uint16_t)i;
            if (l <= 8) {
                int base = reverse_bits(c, l);
                for (int k = 0; k < (1 << (8 - l)); k++)
                    h->lut[base | k << l] = (uint16_t)(l << 12 | i);
            }
        }
    }
    return true;
}

/* decode one symbol; -1 on an invalid code */
static int huff_decode(huff *h, br *b)
{
    if (h->single)
        return h->the_symbol;
    br_fill(b, 8);
    uint16_t fast = h->lut[b->acc & 0xff];
    if (fast) {
        int len = fast >> 12;
        b->acc >>= len;
        b->nbits -= len;
        if (b->pad > b->nbits)
            b->eos = true;
        return fast & 0xfff;
    }
    unsigned code = 0;
    for (int l = 1; l <= 15; l++) {
        code = code << 1 | br_read(b, 1);
        if (h->count[l] && code >= h->first[l] && code < h->first[l] + h->count[l])
            return h->symbols[h->offset[l] + code - h->first[l]];
    }
    return -1;
}

/* the five codes of a group: green (with lengths and cache codes), red,
 * blue, alpha and distance */
typedef struct {
    huff code[5];
} hgroup;

/* --------------------------------------------------------- the decoder */

enum { T_PREDICTOR = 0, T_CROSS_COLOR = 1, T_SUBTRACT_GREEN = 2, T_COLOR_INDEX = 3 };

typedef struct {
    int type, bits;
    int xsize, ysize;
    uint32_t *data;
} transform;

/* the codes and caches one image stream decodes with */
typedef struct {
    hgroup *groups;           /* the Huffman groups, densely numbered */
    int ngroups;
    uint32_t *hufimg;         /* the entropy image: a group per block */
    int hufxsize, hufbits;
    uint32_t *cache;          /* the colour cache */
    int cache_bits;
} stream;

typedef struct {
    br b;
    int depth;                /* recursion depth of sub-images */
    /* the level-0 transforms, in stream order */
    transform tr[4];
    int ntr;
    unsigned seen;
} vpd;

static void stream_clear(stream *st)
{
    free(st->groups);
    free(st->hufimg);
    free(st->cache);
    memset(st, 0, sizeof *st);
}

static void vpd_free(vpd *d)
{
    for (int i = 0; i < d->ntr; i++)
        free(d->tr[i].data);
    d->ntr = 0;
}

static bool fail(const char *why)
{
    fdk__set_error("webp: %s", why);
    return false;
}

static bool read_huff_code(br *b, huff *h, int alphabet)
{
    uint8_t lengths[2400];
    memset(lengths, 0, sizeof lengths);
    int simple = (int)br_read(b, 1);
    if (simple) {
        /* a simple code: one or two symbols with one-bit codes */
        int two = (int)br_read(b, 1);
        int first_len = (int)br_read(b, 1);
        int symbol = (int)br_read(b, first_len ? 8 : 1);
        if (symbol >= 256)
            return false;
        lengths[symbol] = 1;
        if (two) {
            symbol = (int)br_read(b, 8);
            if (symbol >= alphabet || lengths[symbol])
                return false;
            lengths[symbol] = 1;
        } else if (symbol >= alphabet) {
            return false;
        }
    } else {
        /* the code lengths are themselves Huffman coded */
        static const uint8_t order[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
        uint8_t cl[19] = { 0 };
        int num_codes = (int)br_read(b, 4) + 4;
        for (int i = 0; i < num_codes; i++)
            cl[order[i]] = (uint8_t)br_read(b, 3);
        huff lengths_code;
        if (!huff_build(&lengths_code, cl, 19))
            return false;
        int max_symbol = alphabet;
        if (br_read(b, 1)) {
            int nbits = 2 + 2 * (int)br_read(b, 3);
            max_symbol = 2 + (int)br_read(b, nbits);
            if (max_symbol > alphabet)
                return false;
        }
        int symbol = 0, prev = 8;
        while (symbol < alphabet && max_symbol-- > 0) {
            int len = huff_decode(&lengths_code, b);
            if (len < 0)
                return false;
            if (len < 16) {
                lengths[symbol++] = (uint8_t)len;
                if (len)
                    prev = len;
            } else {
                static const int extra[3] = { 2, 3, 7 }, offset[3] = { 3, 3, 11 };
                int slot = len - 16;
                int repeat = (int)br_read(b, extra[slot]) + offset[slot];
                int value = slot == 0 ? prev : 0;
                if (symbol + repeat > alphabet)
                    return false;
                while (repeat-- > 0)
                    lengths[symbol++] = (uint8_t)value;
            }
        }
    }
    if (b->eos)
        return false;
    return !b->eos && huff_build(h, lengths, alphabet);
}

static bool decode_stream(vpd *d, int xsize, int ysize, bool level0, uint32_t **out);

/* Read the codes of one stream: an optional colour cache, then (at
 * level 0 only) an optional entropy image mapping blocks of pixels to
 * code groups, then the five codes of every group index up to the
 * largest one the entropy image names — indices it never references
 * carry codes too, which are read and dropped. */
static bool read_groups(vpd *d, stream *st, int xsize, int ysize, bool level0)
{
    stream_clear(st);
    br *b = &d->b;
    if (br_read(b, 1)) {
        st->cache_bits = (int)br_read(b, 4);
        if (st->cache_bits < 1 || st->cache_bits > 11)
            return fail("bad colour cache size");
        st->cache = calloc((size_t)1 << st->cache_bits, sizeof *st->cache);
        if (!st->cache)
            return fail("out of memory");
    }
    /* the dense group of every code set that follows, -1 when unused */
    int *map = NULL;
    int count = 1, one = 0;
    map = &one;
    if (level0 && br_read(b, 1)) {
        st->hufbits = 2 + (int)br_read(b, 3);
        st->hufxsize = (xsize + (1 << st->hufbits) - 1) >> st->hufbits;
        int hufysize = (ysize + (1 << st->hufbits) - 1) >> st->hufbits;
        uint32_t *img = NULL;
        if (!decode_stream(d, st->hufxsize, hufysize, false, &img))
            return false;
        int max_index = 0, n = st->hufxsize * hufysize;
        for (int i = 0; i < n; i++) {
            int group = (int)((img[i] >> 8) & 0xffff);
            if (group > max_index)
                max_index = group;
        }
        int *dense = malloc((size_t)(max_index + 1) * sizeof *dense);
        if (!dense) {
            free(img);
            return fail("out of memory");
        }
        for (int i = 0; i <= max_index; i++)
            dense[i] = -1;
        int used = 0;
        for (int i = 0; i < n; i++) {
            int group = (int)((img[i] >> 8) & 0xffff);
            if (dense[group] < 0)
                dense[group] = used++;
            img[i] = (uint32_t)dense[group];
        }
        st->hufimg = img;
        st->ngroups = used;
        map = dense;
        count = max_index + 1;
    } else {
        st->ngroups = 1;
    }
    st->groups = calloc((size_t)st->ngroups, sizeof *st->groups);
    if (!st->groups) {
        if (map != &one)
            free(map);
        return fail("out of memory");
    }
    static const int alphabet[5] = { 280, 256, 256, 256, 40 };
    for (int g = 0; g < count; g++) {
        hgroup codes;
        for (int j = 0; j < 5; j++) {
            int size = alphabet[j] + (j == 0 && st->cache_bits ? 1 << st->cache_bits : 0);
            if (!read_huff_code(b, &codes.code[j], size)) {
                if (map != &one)
                    free(map);
                return fail("bad Huffman code");
            }
        }
        if (map[g] >= 0)
            st->groups[map[g]] = codes;
    }
    if (map != &one)
        free(map);
    return true;
}

static uint32_t add_pixels(uint32_t a, uint32_t b)
{
    uint32_t ag = (a & 0xff00ff00u) + (b & 0xff00ff00u);
    uint32_t rb = (a & 0x00ff00ffu) + (b & 0x00ff00ffu);
    return (ag & 0xff00ff00u) | (rb & 0x00ff00ffu);
}

/* the pixels of one stream: literals, LZ77 references and colour cache
 * lookups, written in raster order */
static bool decode_pixels(vpd *d, stream *st, int xsize, int ysize, uint32_t *data)
{
    br *b = &d->b;
    const int len_limit = 280;
    const int cache_limit = len_limit + (st->cache_bits ? 1 << st->cache_bits : 0);
    uint32_t *last_cached = data;
    size_t n = (size_t)xsize * ysize, pos = 0;
    while (pos < n) {
        int row = (int)(pos / xsize), col = (int)(pos % xsize);
        hgroup *g = &st->groups[0];
        if (st->hufimg)
            g = &st->groups[st->hufimg[(size_t)(row >> st->hufbits) * st->hufxsize + (col >> st->hufbits)]];
        int code = huff_decode(&g->code[0], b);
        if (code < 0)
            return fail("bad Huffman code");
        if (code < 256) {
            uint32_t pixel = (uint32_t)code << 8;
            int red = huff_decode(&g->code[1], b);
            int blue = huff_decode(&g->code[2], b);
            int alpha = huff_decode(&g->code[3], b);
            if (red < 0 || red > 255 || blue < 0 || blue > 255 || alpha < 0 || alpha > 255)
                return fail("bad literal");
            data[pos++] = pixel | (uint32_t)red << 16 | (uint32_t)blue | (uint32_t)alpha << 24;
        } else if (code < len_limit) {
            /* a backward reference */
            int sym = code - 256;
            int length = sym < 4 ? sym + 1 : ((2 + (sym & 1)) << ((sym - 2) >> 1)) +
                                                   (int)br_read(b, (sym - 2) >> 1) + 1;
            int dsym = huff_decode(&g->code[4], b);
            if (dsym < 0 || dsym > 39)
                return fail("bad distance");
            int dist_code = dsym < 4 ? dsym + 1 : ((2 + (dsym & 1)) << ((dsym - 2) >> 1)) +
                                                        (int)br_read(b, (dsym - 2) >> 1) + 1;
            int dist;
            if (dist_code > 120) {
                dist = dist_code - 120;
            } else {
                static const uint8_t plane[120] = {
                    0x18, 0x07, 0x17, 0x19, 0x28, 0x06, 0x27, 0x29, 0x16, 0x1a, 0x26, 0x2a,
                    0x38, 0x05, 0x37, 0x39, 0x15, 0x1b, 0x36, 0x3a, 0x25, 0x2b, 0x48, 0x04,
                    0x47, 0x49, 0x14, 0x1c, 0x35, 0x3b, 0x46, 0x4a, 0x24, 0x2c, 0x58, 0x45,
                    0x4b, 0x34, 0x3c, 0x03, 0x57, 0x59, 0x13, 0x1d, 0x56, 0x5a, 0x23, 0x2d,
                    0x44, 0x4c, 0x55, 0x5b, 0x33, 0x3d, 0x68, 0x02, 0x67, 0x69, 0x12, 0x1e,
                    0x66, 0x6a, 0x22, 0x2e, 0x54, 0x5c, 0x43, 0x4d, 0x65, 0x6b, 0x32, 0x3e,
                    0x78, 0x01, 0x77, 0x79, 0x53, 0x5d, 0x11, 0x1f, 0x64, 0x6c, 0x42, 0x4e,
                    0x76, 0x7a, 0x21, 0x2f, 0x75, 0x7b, 0x31, 0x3f, 0x63, 0x6d, 0x52, 0x5e,
                    0x00, 0x74, 0x7c, 0x41, 0x4f, 0x10, 0x20, 0x62, 0x6e, 0x30, 0x73, 0x7d,
                    0x51, 0x5f, 0x40, 0x72, 0x7e, 0x61, 0x6f, 0x50, 0x71, 0x7f, 0x60, 0x70};
                int pc = plane[dist_code - 1];
                int yoffset = pc >> 4, xoffset = 8 - (pc & 15);
                dist = yoffset * xsize + xoffset;
                if (dist < 1)
                    dist = 1;
            }
            if ((size_t)dist > pos || pos + (size_t)length > n)
                return fail("reference outside the picture");
            for (int i = 0; i < length; i++, pos++)
                data[pos] = data[pos - dist];
        } else if (code < cache_limit) {
            /* a colour cache lookup: the pixels decoded since the last
             * lookup enter the cache first */
            uint32_t hash = 0x1e35a7bdu;
            for (uint32_t *q = last_cached; q < data + pos; q++) {
                uint32_t key = (*q * hash) >> (32 - st->cache_bits);
                st->cache[key] = *q;
            }
            last_cached = data + pos;
            data[pos++] = st->cache[code - len_limit];
        } else {
            return fail("bad symbol");
        }
    }
    if (b->eos)
        return fail("truncated data");
    return true;
}

static uint32_t average2(uint32_t a, uint32_t b)
{
    return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b);
}

static uint32_t average3(uint32_t a, uint32_t b, uint32_t c)
{
    return average2(average2(a, c), b);
}

static uint32_t average4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return average2(average2(a, b), average2(c, d));
}

static int clip255(int v)
{
    if (v < 256) {
        /* negative values wrap: ~v >> 24 gives 0 for them */
        return (int)(((uint32_t)v >> 24) ? 0 : v);
    }
    return 255;
}

static int add_sub_full(int a, int b, int c)
{
    return clip255(a + b - c);
}

static int add_sub_half(int a, int b)
{
    /* the reference truncates the halved difference toward zero */
    return clip255(a + (a - b) / 2);
}

static uint32_t clamped_full(uint32_t c0, uint32_t c1, uint32_t c2)
{
    int a = add_sub_full((int)(c0 >> 24), (int)(c1 >> 24), (int)(c2 >> 24));
    int r = add_sub_full((int)((c0 >> 16) & 0xff), (int)((c1 >> 16) & 0xff), (int)((c2 >> 16) & 0xff));
    int g = add_sub_full((int)((c0 >> 8) & 0xff), (int)((c1 >> 8) & 0xff), (int)((c2 >> 8) & 0xff));
    int b = add_sub_full((int)(c0 & 0xff), (int)(c1 & 0xff), (int)(c2 & 0xff));
    return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

static uint32_t clamped_half(uint32_t c0, uint32_t c1, uint32_t c2)
{
    uint32_t ave = average2(c0, c1);
    int a = add_sub_half((int)(ave >> 24), (int)(c2 >> 24));
    int r = add_sub_half((int)((ave >> 16) & 0xff), (int)((c2 >> 16) & 0xff));
    int g = add_sub_half((int)((ave >> 8) & 0xff), (int)((c2 >> 8) & 0xff));
    int b = add_sub_half((int)(ave & 0xff), (int)(c2 & 0xff));
    return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

static int sub3(int a, int b, int c)
{
    int pb = b - c, pa = a - c;
    int ab = pb < 0 ? -pb : pb, aa = pa < 0 ? -pa : pa;
    return ab - aa;
}

static uint32_t select_pixel(uint32_t a, uint32_t b, uint32_t c)
{
    int pa_minus_pb = sub3((int)(a >> 24), (int)(b >> 24), (int)(c >> 24)) +
                      sub3((int)((a >> 16) & 0xff), (int)((b >> 16) & 0xff), (int)((c >> 16) & 0xff)) +
                      sub3((int)((a >> 8) & 0xff), (int)((b >> 8) & 0xff), (int)((c >> 8) & 0xff)) +
                      sub3((int)(a & 0xff), (int)(b & 0xff), (int)(c & 0xff));
    return pa_minus_pb <= 0 ? a : b;
}

/* the prediction for a pixel from its reconstructed neighbours: `left`
 * is the pixel to its left, `top` the row above (top[0] directly above) */
static uint32_t predict(int mode, uint32_t left, const uint32_t *top)
{
    switch (mode) {
    case 0: return 0xff000000u;
    case 1: return left;
    case 2: return top[0];
    case 3: return top[1];
    case 4: return top[-1];
    case 5: return average3(left, top[0], top[1]);
    case 6: return average2(left, top[-1]);
    case 7: return average2(left, top[0]);
    case 8: return average2(top[-1], top[0]);
    case 9: return average2(top[0], top[1]);
    case 10: return average4(left, top[-1], top[0], top[1]);
    case 11: return select_pixel(top[0], left, top[-1]);
    case 12: return clamped_full(left, top[0], top[-1]);
    default: return clamped_half(left, top[0], top[-1]);
    }
}

static void inverse_predictor(const transform *t, uint32_t *data)
{
    int w = t->xsize;
    int tiles = (w + (1 << t->bits) - 1) >> t->bits;
    /* the first row: black, then left */
    data[0] = add_pixels(data[0], 0xff000000u);
    for (int x = 1; x < w; x++)
        data[x] = add_pixels(data[x], data[x - 1]);
    for (int y = 1; y < t->ysize; y++) {
        uint32_t *row = data + (size_t)y * w;
        const uint32_t *top = row - w;
        const uint32_t *modes = t->data + (size_t)(y >> t->bits) * tiles;
        row[0] = add_pixels(row[0], top[0]); /* mode 2 */
        int x = 1, mi = 0;
        while (x < w) {
            int mode = (int)((modes[mi++] >> 8) & 0xf);
            int end = (x & ~((1 << t->bits) - 1)) + (1 << t->bits);
            if (end > w)
                end = w;
            for (; x < end; x++)
                row[x] = add_pixels(row[x], predict(mode, row[x - 1], top + x));
        }
    }
}

static void inverse_cross_color(const transform *t, uint32_t *data)
{
    int w = t->xsize, tile = 1 << t->bits;
    int tiles = (w + tile - 1) >> t->bits;
    for (int y = 0; y < t->ysize; y++) {
        uint32_t *row = data + (size_t)y * w;
        const uint32_t *codes = t->data + (size_t)(y >> t->bits) * tiles;
        for (int x = 0; x < w; x++) {
            uint32_t code = codes[x >> t->bits];
            int g2r = (int)(code & 0xff), g2b = (int)((code >> 8) & 0xff), r2b = (int)((code >> 16) & 0xff);
            uint32_t argb = row[x];
            int green = (int8_t)(argb >> 8);
            int red = (int)((argb >> 16) & 0xff);
            int blue = (int)(argb & 0xff);
            red += ((int8_t)g2r * green) >> 5;
            red &= 0xff;
            blue += ((int8_t)g2b * green) >> 5;
            blue += ((int8_t)r2b * (int8_t)red) >> 5;
            blue &= 0xff;
            row[x] = (argb & 0xff00ff00u) | (uint32_t)red << 16 | (uint32_t)blue;
        }
    }
}

static void inverse_subtract_green(uint32_t *data, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint32_t argb = data[i];
        uint32_t green = (argb >> 8) & 0xff;
        uint32_t rb = (argb & 0x00ff00ffu) + ((green << 16) | green);
        data[i] = (argb & 0xff00ff00u) | (rb & 0x00ff00ffu);
    }
}

static bool inverse_color_index(const transform *t, uint32_t **pdata, int *pw)
{
    /* the packed pixels hold indices in their red byte: 8 >> bits of
     * them per byte; the palette was expanded to a full power of two */
    int bits = t->bits;
    int bpp = 8 >> bits;
    int w = t->xsize, h = t->ysize;
    int packed_w = (w + (1 << bits) - 1) >> bits;
    uint32_t *out = fdk__mem_alloc((size_t)w * h, sizeof *out);
    if (!out)
        return fail("out of memory");
    for (int y = 0; y < h; y++) {
        const uint32_t *src = *pdata + (size_t)y * packed_w;
        uint32_t *dst = out + (size_t)y * w;
        unsigned packed = 0;
        for (int x = 0; x < w; x++) {
            if (bpp < 8) {
                if ((x & ((1 << bits) - 1)) == 0)
                    packed = (*src++ >> 8) & 0xff;
                *dst++ = t->data[packed & ((1u << bpp) - 1)];
                packed >>= bpp;
            } else {
                *dst++ = t->data[((*src++) >> 8) & 0xff];
            }
        }
    }
    free(*pdata);
    *pdata = out;
    *pw = w;
    return true;
}

/* Decode one image stream: at level 0 the transforms and the codes are
 * read here and the pixels follow in the same stream; a sub-image reads
 * its codes and its pixels and returns them. */
static bool decode_stream(vpd *d, int xsize, int ysize, bool level0, uint32_t **out)
{
    if (++d->depth > 4) {
        d->depth--;
        return fail("sub-images nested too deeply");
    }
    stream st;
    memset(&st, 0, sizeof st);
    br *b = &d->b;
    int pxsize = xsize;
    if (level0) {
        while (br_read(b, 1)) {
            int type = (int)br_read(b, 2);
            if (d->ntr == 4 || (d->seen & (1u << type))) {
                d->depth--;
                return fail("bad transform list");
            }
            transform *t = &d->tr[d->ntr];
            t->type = type;
            t->xsize = pxsize;
            t->ysize = ysize;
            t->data = NULL;
            d->seen |= 1u << type;
            if (type == T_PREDICTOR || type == T_CROSS_COLOR) {
                t->bits = 2 + (int)br_read(b, 3);
                int sx = (t->xsize + (1 << t->bits) - 1) >> t->bits;
                int sy = (t->ysize + (1 << t->bits) - 1) >> t->bits;
                if (!decode_stream(d, sx, sy, false, &t->data)) {
                    d->depth--;
                    return false;
                }
            } else if (type == T_COLOR_INDEX) {
                int colours = (int)br_read(b, 8) + 1;
                int bits = colours > 16 ? 0 : colours > 4 ? 1 : colours > 2 ? 2 : 3;
                t->bits = bits;
                uint32_t *palette = NULL;
                if (!decode_stream(d, colours, 1, false, &palette)) {
                    d->depth--;
                    return false;
                }
                /* the entries are delta coded; the palette grows to a
                 * full power of two with a black tail */
                int final_n = 1 << (8 >> bits);
                uint32_t *expanded = fdk__mem_alloc(final_n, sizeof *expanded);
                if (!expanded) {
                    free(palette);
                    d->depth--;
                    return fail("out of memory");
                }
                const uint8_t *in = (const uint8_t *)palette;
                uint8_t *ex = (uint8_t *)expanded;
                for (int i = 0; i < 4; i++)
                    ex[i] = in[i];
                for (int i = 4; i < 4 * colours; i++)
                    ex[i] = (uint8_t)(in[i] + ex[i - 4]);
                for (int i = 4 * colours; i < 4 * final_n; i++)
                    ex[i] = 0;
                free(palette);
                t->data = expanded;
                pxsize = (t->xsize + (1 << bits) - 1) >> bits;
            } else {
                t->bits = 0;
            }
            d->ntr++;
        }
    }
    if (!read_groups(d, &st, pxsize, ysize, level0)) {
        stream_clear(&st);
        d->depth--;
        return false;
    }
    uint32_t *data = fdk__mem_alloc((size_t)pxsize * ysize, sizeof *data);
    if (!data) {
        stream_clear(&st);
        d->depth--;
        return fail("out of memory");
    }
    bool ok = decode_pixels(d, &st, pxsize, ysize, data);
    stream_clear(&st);
    if (!ok) {
        free(data);
        d->depth--;
        return false;
    }
    if (!level0) {
        *out = data;
        d->depth--;
        return true;
    }
    /* undo the transforms, last first */
    int w = pxsize;
    for (int i = d->ntr - 1; i >= 0; i--) {
        transform *t = &d->tr[i];
        if (t->type == T_COLOR_INDEX) {
            if (!inverse_color_index(t, &data, &w)) {
                free(data);
                d->depth--;
                return false;
            }
        } else if (t->type == T_PREDICTOR) {
            inverse_predictor(t, data);
        } else if (t->type == T_CROSS_COLOR) {
            inverse_cross_color(t, data);
        } else {
            inverse_subtract_green(data, (size_t)w * ysize);
        }
    }
    if (w != xsize) {
        free(data);
        d->depth--;
        return fail("bad colour indexing");
    }
    *out = data;
    d->depth--;
    return true;
}

/* Decode a VP8L chunk into a straight ARGB picture. */
static bool decode_vp8l(const uint8_t *p, size_t n, fdk_image *img, bool *has_alpha)
{
    if (n < 5 || p[0] != 0x2f)
        return fail("not a lossless WebP picture");
    vpd d;
    memset(&d, 0, sizeof d);
    br_init(&d.b, p + 1, n - 1);
    int w = (int)br_read(&d.b, 14) + 1;
    int h = (int)br_read(&d.b, 14) + 1;
    bool alpha_hint = br_read(&d.b, 1) != 0; /* alpha hint */
    if (has_alpha)
        *has_alpha = alpha_hint;
    if (br_read(&d.b, 3) != 0 || d.b.eos)
        return fail("unsupported lossless WebP version");
    if ((uint64_t)w * h > WEBP_MAX_PIXELS)
        return fail("picture too large");
    uint32_t *pixels = NULL;
    bool ok = decode_stream(&d, w, h, true, &pixels);
    vpd_free(&d);
    if (!ok)
        return false;
    img->w = w;
    img->h = h;
    img->pixels = pixels;
    return true;
}

/* --------------------------------------------------------------- container */

typedef struct {
    const uint8_t *data;
    size_t size;
} chunk;

/* the next chunk at *pos; false when the chunk header is damaged */
static bool next_chunk(const uint8_t *p, size_t n, size_t *pos, char *fourcc, chunk *out)
{
    if (*pos + 8 > n)
        return false;
    memcpy(fourcc, p + *pos, 4);
    fourcc[4] = 0;
    size_t size = (size_t)p[*pos + 4] | (size_t)p[*pos + 5] << 8 | (size_t)p[*pos + 6] << 16 |
                  (size_t)p[*pos + 7] << 24;
    *pos += 8;
    if (size > n - *pos)
        return false;
    out->data = p + *pos;
    out->size = size;
    *pos += size + (size & 1); /* chunks are padded to even sizes */
    return true;
}

/* One row of an alpha plane after its horizontal, vertical or gradient
 * filter (RFC 9649 section 7.3): the deltas add to the pixel on their
 * left, the pixel above, or the clipped sum of both minus the top-left
 * corner. `prev` is the restored row above (NULL for the first row). */
static void unfilter_row(int filter, const uint8_t *prev, uint8_t *row, int w)
{
    if (filter == 0)
        return;
    if (filter == 2 && prev) {
        for (int i = 0; i < w; i++)
            row[i] = (uint8_t)(prev[i] + row[i]);
        return;
    }
    if (filter == 3 && prev) {
        int top = prev[0], top_left = top, left = top;
        for (int i = 0; i < w; i++) {
            top = prev[i];
            int g = left + top - top_left;
            left = (row[i] + (g < 0 ? 0 : g > 255 ? 255 : g)) & 0xff;
            top_left = top;
            row[i] = (uint8_t)left;
        }
        return;
    }
    /* horizontal, and the first row of the other two filters */
    int pred = prev ? prev[0] : 0;
    for (int i = 0; i < w; i++) {
        pred = (pred + row[i]) & 0xff;
        row[i] = (uint8_t)pred;
    }
}

/* An ALPH chunk: the alpha plane of a lossy picture. One header byte
 * names the compression (none, or a VP8L image stream without its
 * five-byte header whose green channel carries the alpha), the filter
 * applied to the plane and a level-reduction pre-processing flag (the
 * reduced levels are kept as decoded, as libwebp does without dithering).
 * Returns a plane of w*h bytes. */
static bool decode_alpha(const uint8_t *data, size_t size, int w, int h, uint8_t **out)
{
    *out = NULL;
    if (size <= 1)
        return fail("truncated alpha chunk");
    int method = data[0] & 3, filter = (data[0] >> 2) & 3, prep = (data[0] >> 4) & 3;
    if (method > 1 || filter > 3 || prep > 1 || (data[0] >> 6) != 0)
        return fail("bad alpha header");
    size_t n = (size_t)w * h;
    uint8_t *plane = malloc(n);
    if (!plane)
        return fail("out of memory");
    if (method == 0) {
        if (size - 1 < n) {
            free(plane);
            return fail("truncated alpha chunk");
        }
        memcpy(plane, data + 1, n);
    } else {
        uint32_t *pixels = NULL;
        vpd d;
        memset(&d, 0, sizeof d);
        br_init(&d.b, data + 1, size - 1);
        bool ok = decode_stream(&d, w, h, true, &pixels);
        vpd_free(&d);
        if (!ok) {
            free(plane);
            return false;
        }
        for (size_t i = 0; i < n; i++)
            plane[i] = (uint8_t)(pixels[i] >> 8);
        free(pixels);
    }
    for (int y = 0; y < h; y++)
        unfilter_row(filter, y ? plane + (size_t)(y - 1) * w : NULL, plane + (size_t)y * w, w);
    *out = plane;
    return true;
}

/* A lossy VP8 chunk: the decoder (src/vp8.c) yields 4:2:0 planes that
 * are upsampled into straight ARGB, under the alpha plane when there is
 * one. */
static bool decode_vp8(const uint8_t *data, size_t size, const uint8_t *alpha_data,
                       size_t alpha_size, fdk_image *img)
{
    fdk_vp8_frame frame;
    if (!fdk__vp8_decode(data, size, &frame))
        return false;
    uint8_t *alpha = NULL;
    if (alpha_data && !decode_alpha(alpha_data, alpha_size, frame.w, frame.h, &alpha)) {
        fdk__vp8_frame_free(&frame);
        return false;
    }
    uint32_t *pixels = malloc((size_t)frame.w * frame.h * sizeof *pixels);
    if (!pixels) {
        free(alpha);
        fdk__vp8_frame_free(&frame);
        return fail("out of memory");
    }
    fdk__y420_to_argb(&frame, alpha, pixels);
    free(alpha);
    fdk__vp8_frame_free(&frame);
    img->w = frame.w;
    img->h = frame.h;
    img->pixels = pixels;
    return true;
}

/* one image chunk: VP8L (lossless) or VP8 (lossy, with its alpha chunk) */
static bool decode_image_chunk(const char *fourcc, const uint8_t *data, size_t size,
                               const uint8_t *alpha_data, size_t alpha_size, fdk_image *img,
                               bool *has_alpha)
{
    if (memcmp(fourcc, "VP8L", 4) == 0) {
        if (alpha_data)
            return fail("alpha chunk before a lossless picture");
        return decode_vp8l(data, size, img, has_alpha);
    }
    if (has_alpha)
        *has_alpha = alpha_data != NULL;
    return decode_vp8(data, size, alpha_data, alpha_size, img);
}

/* The image of an animation frame: the payload after the frame's
 * sixteen-byte header holds an optional ALPH chunk, the picture chunk
 * and possibly chunks this decoder does not read. */
static bool decode_frame_image(const uint8_t *data, size_t size, fdk_image *img, bool *has_alpha)
{
    size_t pos = 0;
    const uint8_t *alpha_data = NULL;
    size_t alpha_size = 0;
    while (pos + 8 <= size) {
        chunk c;
        char fourcc[5];
        if (!next_chunk(data, size, &pos, fourcc, &c))
            return fail("truncated chunk");
        if (memcmp(fourcc, "ALPH", 4) == 0) {
            if (alpha_data)
                return fail("two alpha chunks");
            alpha_data = c.data;
            alpha_size = c.size;
            continue;
        }
        if (memcmp(fourcc, "VP8L", 4) == 0 || memcmp(fourcc, "VP8 ", 4) == 0)
            return decode_image_chunk(fourcc, c.data, c.size, alpha_data, alpha_size, img, has_alpha);
    }
    return fail("no image chunk");
}

static unsigned le24(const uint8_t *p)
{
    return (unsigned)p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16;
}

/* An extended file: its canvas, or the animation. The still decoder
 * stops at the first picture; the animation decoder collects every
 * frame. A still picture given to the animation decoder becomes its
 * single frame. */
static bool walk_chunks(const uint8_t *p, size_t n, bool animate, fdk_image *img,
                        fdk_anim_image **anim)
{
    size_t riff_size = (size_t)p[4] | (size_t)p[5] << 8 | (size_t)p[6] << 16 | (size_t)p[7] << 24;
    size_t limit = riff_size + 8 < n ? riff_size + 8 : n;
    size_t pos = 12;
    bool extended = false, animation = false;
    int canvas_w = 0, canvas_h = 0, loop = 0;
    const uint8_t *alpha_data = NULL; /* the ALPH chunk before a lossy picture */
    size_t alpha_size = 0;
    fdk_anim_image *a = NULL;
    bool ok = false;
    while (pos + 8 <= limit) {
        chunk c;
        char fourcc[5];
        if (!next_chunk(p, limit, &pos, fourcc, &c)) {
            fail(pos + 8 <= limit ? "truncated chunk" : "no image chunk");
            goto done;
        }
        if (memcmp(fourcc, "ALPH", 4) == 0) {
            if (alpha_data) {
                fail("two alpha chunks");
                goto done;
            }
            alpha_data = c.data;
            alpha_size = c.size;
            continue;
        }
        if (memcmp(fourcc, "VP8X", 4) == 0) {
            if (extended || pos != 30) {
                fail("misplaced extended header");
                goto done;
            }
            if (c.size < 10) {
                fail("bad extended header");
                goto done;
            }
            extended = true;
            canvas_w = 1 + (int)(c.data[4] | c.data[5] << 8 | c.data[6] << 16);
            canvas_h = 1 + (int)(c.data[7] | c.data[8] << 8 | c.data[9] << 16);
            if ((uint64_t)canvas_w * canvas_h > WEBP_MAX_PIXELS) {
                fail("canvas too large");
                goto done;
            }
            continue;
        }
        if (memcmp(fourcc, "ANIM", 4) == 0) {
            if (!extended || animation) {
                fail("misplaced animation header");
                goto done;
            }
            if (c.size < 6) {
                fail("bad animation header");
                goto done;
            }
            animation = true;
            loop = c.data[4] | c.data[5] << 8;
            continue;
        }
        if (memcmp(fourcc, "ANMF", 4) == 0) {
            if (!animate) {
                /* the caller decodes the animation and shows its first frame */
                fail("no image chunk");
                goto done;
            }
            if (!animation || c.size < 16 + 8) {
                fail(animation ? "truncated frame" : "misplaced frame");
                goto done;
            }
            int x = 2 * (int)le24(c.data), y = 2 * (int)le24(c.data + 3);
            int w = 1 + (int)le24(c.data + 6), h = 1 + (int)le24(c.data + 9);
            int delay = (int)le24(c.data + 12);
            int flags = c.data[15];
            if ((uint64_t)w * h > WEBP_MAX_PIXELS || x + w > canvas_w || y + h > canvas_h) {
                fail("frame outside the canvas");
                goto done;
            }
            fdk_image frame;
            bool alpha = false;
            if (!decode_frame_image(c.data + 16, c.size - 16, &frame, &alpha))
                goto done;
            if (frame.w != w || frame.h != h) {
                fdk_image_free(&frame);
                fail("frame size differs from its header");
                goto done;
            }
            if (!a) {
                a = fdk__anim_new(canvas_w, canvas_h);
                if (!a) {
                    fdk_image_free(&frame);
                    fail("out of memory");
                    goto done;
                }
                fdk__anim_set_loop(a, loop);
            }
            /* bit 0: dispose to background; bit 1: no blending */
            if (!fdk__anim_add_frame(a, x, y, w, h, flags & 1 ? 2 : 1,
                                     flags & 2 ? FDK_ANIM_REPLACE : FDK_ANIM_BLEND, alpha, delay,
                                     frame.pixels)) {
                fail("too many frames");
                goto done;
            }
            continue;
        }
        if (memcmp(fourcc, "VP8L", 4) == 0 || memcmp(fourcc, "VP8 ", 4) == 0) {
            if (animation) {
                fail("picture chunk inside an animation");
                goto done;
            }
            if (!decode_image_chunk(fourcc, c.data, c.size, alpha_data, alpha_size, img, NULL))
                goto done;
            if (extended && (img->w != canvas_w || img->h != canvas_h)) {
                fdk_image_free(img);
                fail("picture and canvas sizes differ");
                goto done;
            }
            if (animate) {
                /* a still picture: one frame covering the canvas */
                a = fdk__anim_new(img->w, img->h);
                uint32_t *pixels = img->pixels;
                img->pixels = NULL;
                if (!a || !fdk__anim_add_frame(a, 0, 0, img->w, img->h, 1, FDK_ANIM_REPLACE, true, 0, pixels)) {
                    fdk_anim_image_free(a);
                    a = NULL;
                    fail("out of memory");
                    goto done;
                }
            }
            ok = true;
            goto done;
        }
        /* ICCP, EXIF and XMP are skipped */
    }
    if (a) {
        ok = true;
        goto done;
    }
    fail("no image chunk");
done:
    if (ok && animate)
        *anim = a;
    else
        fdk_anim_image_free(a);
    return ok;
}

bool fdk__webp_decode(const uint8_t *p, size_t n, fdk_image *img)
{
    img->pixels = NULL;
    img->w = img->h = 0;
    if (!p || n < 12 || memcmp(p, "RIFF", 4) != 0 || memcmp(p + 8, "WEBP", 4) != 0)
        return fail("not a WebP image");
    if (walk_chunks(p, n, false, img, NULL))
        return true;
    /* an animation: the first frame on the canvas */
    fdk_anim_image *a = fdk__webp_decode_anim(p, n);
    if (!a)
        return false;
    const fdk_image *first = fdk_anim_image_render(a, 0);
    size_t count = (size_t)first->w * first->h;
    img->pixels = malloc(count * sizeof *img->pixels);
    if (img->pixels) {
        memcpy(img->pixels, first->pixels, count * sizeof *img->pixels);
        img->w = first->w;
        img->h = first->h;
    }
    fdk_anim_image_free(a);
    return img->pixels ? true : fail("out of memory");
}

fdk_anim_image *fdk__webp_decode_anim(const uint8_t *p, size_t n)
{
    fdk_image img;
    fdk_anim_image *a = NULL;
    if (!p || n < 12 || memcmp(p, "RIFF", 4) != 0 || memcmp(p + 8, "WEBP", 4) != 0) {
        fail("not a WebP image");
        return NULL;
    }
    if (!walk_chunks(p, n, true, &img, &a))
        return NULL;
    return a;
}
