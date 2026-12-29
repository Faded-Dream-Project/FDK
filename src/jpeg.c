/*
 * FDK — JPEG decoder (ISO/IEC 10918-1: baseline, extended sequential
 * and progressive Huffman coding, 8-bit samples).
 *
 * One pass over the markers collects the quantization and Huffman
 * tables. Every scan decodes into a coefficient array that holds one
 * block of 64 int16 per 8x8 cell of every component; a sequential image
 * fills it in a single scan, a progressive image adds refinement scans
 * to the same array. The picture is reconstructed once at the end:
 * dequantization, a separable inverse DCT, level shift, chroma
 * upsampling (the reference decoder's triangle filter for a ratio of
 * two, replication otherwise) and the colour transform (grayscale,
 * YCbCr, RGB, CMYK or YCCK).
 *
 * Every table index, block count and marker length is checked against
 * the buffer and the frame; damaged entropy data decodes as far as the
 * bits go and leaves the rest of the picture neutral.
 */
#include "fdk_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define JPEG_MAX_PIXELS (1u << 30)   /* samples per picture */
#define JPEG_MAX_COEFF (256u << 20)  /* coefficient bytes per picture */

typedef struct {
    int cid;            /* component identifier */
    int h, v;           /* sampling factors 1..4 */
    int tq;             /* quantization table slot */
    int dc_tbl, ac_tbl; /* Huffman table slots of the current scan */
    int dc_pred;
    int bw, bh;         /* blocks across and down */
    int16_t *coef;      /* bw * bh blocks of 64 coefficients */
    uint8_t *plane;     /* bw * 8 by bh * 8 samples, or w by h once upsampled */
    bool full;          /* the plane is at full resolution */
} jcomp;

typedef struct {
    uint8_t bits[17], vals[256];
    int mincode[17], maxcode[17], valptr[17];
    uint16_t lut[256];  /* codes of up to eight bits: (length << 8) | index */
    bool valid;
} jhuff;

typedef struct {
    int w, h, ncomp;
    jcomp comp[4];
    int max_h, max_v, mcu_w, mcu_h;
    int restart_interval;
    bool progressive;
    uint16_t qt[4][64]; /* natural (row-major) order */
    bool qt_valid[4];
    jhuff dc[4], ac[4];
    bool adobe;
    int adobe_transform;
    bool saw_scan;
    /* the current scan */
    int s_comp[4], s_ncomp, s_ss, s_se, s_ah, s_al;
    /* the bit reader over the entropy-coded segment */
    const uint8_t *p, *end;
    uint64_t bits;     /* the `nbits` valid bits sit at the bottom of the word */
    int nbits;
    bool marker;        /* the segment ended at a marker or ran out */
    uint8_t marker_id;  /* the marker's second byte, 0 when out of data */
    bool bad_entropy;   /* the scan's data was invalid: stop the scan */
    bool cancelled;     /* the decode was cancelled: stop at the next progress point */
    bool corrupt;       /* structural damage: reject the picture */
} jdec;

static bool fail(jdec *j, const char *why)
{
    if (!j->corrupt) {
        j->corrupt = true;
        fdk__set_error("jpeg: %s", why);
    }
    return false;
}

static void free_all(jdec *j)
{
    for (int i = 0; i < 4; i++) {
        free(j->comp[i].coef);
        free(j->comp[i].plane);
        j->comp[i].coef = NULL;
        j->comp[i].plane = NULL;
    }
}

/* --------------------------------------------------------- bit reader */

/* load what the segment still holds into the accumulator (right aligned,
 * `nbits` valid bits at the bottom), never padding: FF 00 is a stuffed
 * FF, FF followed by anything else is a marker and ends the segment.
 * Zeros are only shifted in on demand (need_bits), so padding a
 * truncated picture never pushes unread bits out of the word. */
static void fill_bits(jdec *j)
{
    while (j->nbits <= 56 && !j->marker) {
        if (j->p >= j->end) {
            j->marker = true;
            j->marker_id = 0;
            break;
        }
        uint8_t c = *j->p++;
        if (c == 0xff) {
            if (j->p >= j->end) {
                j->marker = true;
                j->marker_id = 0;
                break;
            }
            if (*j->p == 0) {
                j->p++; /* stuffed byte */
            } else {
                j->marker = true;
                j->marker_id = *j->p;
                break;
            }
        }
        j->bits = (j->bits << 8) | c;
        j->nbits += 8;
    }
}

/* make n bits available: past a marker or the end of the data the reader
 * yields zeros so that decoding a truncated picture stays finite */
static void need_bits(jdec *j, int n)
{
    while (j->nbits < n) {
        j->bits <<= 8;
        j->nbits += 8;
    }
}

static int get_bits(jdec *j, int n)
{
    if (n <= 0)
        return 0;
    fill_bits(j);
    need_bits(j, n);
    int v = (int)(j->bits >> (j->nbits - n)) & ((1u << n) - 1);
    j->nbits -= n;
    return v;
}

static int get_bit(jdec *j)
{
    return get_bits(j, 1);
}

/* one Huffman symbol, -1 on an invalid code or a missing table */
static int huff_decode(jdec *j, const jhuff *h)
{
    if (!h->valid) {
        j->bad_entropy = true;
        return -1;
    }
    fill_bits(j);
    need_bits(j, 8);
    int top = (int)(j->bits >> (j->nbits - 8)) & 0xff;
    uint16_t fast = h->lut[top];
    if (fast) {
        int len = fast >> 8;
        j->nbits -= len;
        return h->vals[fast & 0xff];
    }
    /* the first eight bits of the code are already in `top` */
    int l = 8, c = top;
    j->nbits -= 8;
    while (l < 16) {
        c = (c << 1) | get_bit(j);
        l++;
        if (h->maxcode[l] >= 0 && c <= h->maxcode[l])
            return h->vals[h->valptr[l] + c - h->mincode[l]];
    }
    j->bad_entropy = true;
    return -1;
}

/* EXTEND of F.2.2.1: a magnitude in two's complement of `n` bits */
static int extend(int v, int n)
{
    return v < (1 << (n - 1)) ? v - (1 << n) + 1 : v;
}

static const uint8_t zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

/* ------------------------------------------------------------ tables */

static bool read_dqt(jdec *j, const uint8_t *p, size_t n)
{
    size_t pos = 0;
    while (pos < n) {
        int pq = p[pos] >> 4, tq = p[pos] & 15;
        pos++;
        size_t len = pq ? 128 : 64;
        if (pq > 1 || tq > 3 || pos + len > n)
            return fail(j, "bad quantization table");
        for (int i = 0; i < 64; i++, pos += pq ? 2 : 1) {
            unsigned v = pq ? (unsigned)p[pos] << 8 | p[pos + 1] : p[pos];
            if (!v)
                return fail(j, "zero quantizer");
            j->qt[tq][zigzag[i]] = (uint16_t)v;
        }
        j->qt_valid[tq] = true;
    }
    return true;
}

static bool read_dht(jdec *j, const uint8_t *p, size_t n)
{
    size_t pos = 0;
    while (pos < n) {
        if (pos + 17 > n)
            return fail(j, "truncated Huffman table");
        int tc = p[pos] >> 4, th = p[pos] & 15;
        pos++;
        if (tc > 1 || th > 3)
            return fail(j, "bad Huffman table selector");
        jhuff *h = tc ? &j->ac[th] : &j->dc[th];
        memset(h, 0, sizeof *h);
        int count = 0;
        for (int i = 1; i <= 16; i++) {
            h->bits[i] = p[pos++];
            count += h->bits[i];
        }
        if (count > 256 || pos + (size_t)count > n)
            return fail(j, "truncated Huffman table");
        memcpy(h->vals, p + pos, (size_t)count);
        pos += (size_t)count;
        /* the decoding tables of F.2.2.3 */
        int code = 0, k = 0;
        for (int l = 1; l <= 16; l++) {
            h->valptr[l] = k;
            h->mincode[l] = code;
            code += h->bits[l];
            h->maxcode[l] = h->bits[l] ? code - 1 : -1;
            k += h->bits[l];
            code <<= 1;
            if (l <= 8 && h->bits[l]) {
                int start = h->mincode[l] << (8 - l);
                int stop = (h->maxcode[l] + 1) << (8 - l);
                for (int c = start; c < stop; c++)
                    h->lut[c] = (uint16_t)(l << 8 | (h->valptr[l] +
                                                   ((c >> (8 - l)) - h->mincode[l])));
            }
        }
        if (code > 1 << 17)
            return fail(j, "overfull Huffman table");
        h->valid = true;
    }
    return true;
}

static bool read_sof(jdec *j, int marker, const uint8_t *p, size_t n)
{
    if (j->ncomp)
        return fail(j, "more than one frame");
    if (n < 6)
        return fail(j, "truncated frame header");
    int prec = p[0];
    j->h = p[1] << 8 | p[2];
    j->w = p[3] << 8 | p[4];
    j->ncomp = p[5];
    j->progressive = marker == 0xc2;
    if (prec != 8)
        return fail(j, "only 8-bit samples are supported");
    if (j->w <= 0 || j->h <= 0 || j->ncomp <= 0 || j->ncomp > 4)
        return fail(j, "bad frame dimensions");
    if ((uint64_t)j->w * j->h > JPEG_MAX_PIXELS)
        return fail(j, "image is too large");
    if (n < 6 + (size_t)j->ncomp * 3)
        return fail(j, "truncated frame header");
    size_t pos = 6;
    for (int i = 0; i < j->ncomp; i++) {
        jcomp *c = &j->comp[i];
        c->cid = p[pos];
        c->h = p[pos + 1] >> 4;
        c->v = p[pos + 1] & 15;
        c->tq = p[pos + 2];
        pos += 3;
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4 || c->tq > 3)
            return fail(j, "bad sampling factors");
        if (i == 0 || c->h > j->max_h)
            j->max_h = c->h;
        if (i == 0 || c->v > j->max_v)
            j->max_v = c->v;
    }
    return true;
}

static bool read_sos(jdec *j, const uint8_t *p, size_t n)
{
    if (!j->ncomp)
        return fail(j, "scan before frame");
    if (n < 1)
        return fail(j, "truncated scan header");
    int ns = p[0];
    if (ns < 1 || ns > 4 || ns > j->ncomp || n < 1 + (size_t)ns * 2 + 3)
        return fail(j, "bad scan header");
    size_t pos = 1;
    j->s_ncomp = ns;
    for (int i = 0; i < ns; i++) {
        int cid = p[pos], tbl = p[pos + 1];
        pos += 2;
        if ((tbl >> 4) > 3 || (tbl & 15) > 3)
            return fail(j, "bad Huffman table selector");
        int k = 0;
        while (k < j->ncomp && j->comp[k].cid != cid)
            k++;
        if (k == j->ncomp)
            return fail(j, "scan names an unknown component");
        j->comp[k].dc_tbl = tbl >> 4;
        j->comp[k].ac_tbl = tbl & 15;
        j->s_comp[i] = k;
    }
    j->s_ss = p[pos];
    j->s_se = p[pos + 1];
    j->s_ah = p[pos + 2] >> 4;
    j->s_al = p[pos + 2] & 15;
    /* every table the scan decodes with must have been defined */
    bool dc_scan = !j->progressive || j->s_ss == 0;
    bool ac_scan = !j->progressive || j->s_ss != 0;
    for (int i = 0; i < ns; i++) {
        jcomp *c = &j->comp[j->s_comp[i]];
        if (dc_scan && !j->dc[c->dc_tbl].valid)
            return fail(j, "scan uses an undefined DC Huffman table");
        if (ac_scan && !j->ac[c->ac_tbl].valid)
            return fail(j, "scan uses an undefined AC Huffman table");
    }
    if (!j->progressive) {
        if (ns != j->ncomp)
            return fail(j, "a sequential scan must hold every component");
        if (j->s_ss != 0 || j->s_se != 63 || j->s_ah || j->s_al)
            return fail(j, "bad sequential scan parameters");
        if (j->saw_scan)
            return fail(j, "more than one sequential scan");
    } else {
        /* a first scan (Ah 0) shifts by any Al; a refinement scan
         * cannot shift more than the scan it refines */
        if (j->s_ss > 63 || j->s_se > 63 || j->s_ss > j->s_se ||
            j->s_ah > 13 || j->s_al > 13 || (j->s_ah && j->s_al > j->s_ah))
            return fail(j, "bad progressive scan parameters");
        if (j->s_ss == 0) {
            if (j->s_se != 0)
                return fail(j, "a DC scan holds DC coefficients only");
        } else if (ns != 1) {
            return fail(j, "an AC scan holds one component");
        }
    }
    j->saw_scan = true;
    return true;
}

/* ------------------------------------------------------------ scans */

static bool alloc_coeff(jdec *j)
{
    if (j->comp[0].coef)
        return true;
    for (int i = 0; i < j->ncomp; i++) {
        jcomp *c = &j->comp[i];
        size_t n = (size_t)c->bw * c->bh * 64;
        c->coef = fdk__mem_alloc(n, sizeof *c->coef);
        if (!c->coef)
            return fail(j, "out of memory");
        memset(c->coef, 0, n * sizeof *c->coef);
    }
    return true;
}

/* sequential block (F.2.2) */
static void decode_block_seq(jdec *j, jcomp *c, int16_t *blk)
{
    int t = huff_decode(j, &j->dc[c->dc_tbl]);
    if (t < 0)
        return;
    if (t > 15) {
        j->bad_entropy = true;
        return;
    }
    c->dc_pred += t ? extend(get_bits(j, t), t) : 0;
    blk[0] = (int16_t)c->dc_pred;
    int k = 1;
    while (k < 64) {
        int rs = huff_decode(j, &j->ac[c->ac_tbl]);
        if (rs < 0)
            return;
        int r = rs >> 4, s = rs & 15;
        if (s == 0) {
            if (r == 15) {
                k += 16; /* ZRL */
                continue;
            }
            break; /* EOB */
        }
        k += r;
        if (k > 63) {
            j->bad_entropy = true;
            return;
        }
        blk[zigzag[k++]] = (int16_t)extend(get_bits(j, s), s);
    }
}

/* progressive DC block (G.1.2.1) */
static void decode_block_dc(jdec *j, jcomp *c, int16_t *blk)
{
    if (j->s_ah == 0) {
        int t = huff_decode(j, &j->dc[c->dc_tbl]);
        if (t < 0)
            return;
        if (t > 15) {
            j->bad_entropy = true;
            return;
        }
        c->dc_pred += t ? extend(get_bits(j, t), t) : 0;
        blk[0] = (int16_t)(c->dc_pred * (1 << j->s_al));
    } else if (get_bit(j)) {
        /* the correction bit is bit Al of the two's complement value,
         * which the first scan (an algebraic shift) left clear: setting
         * it raises a negative value too (-16 becomes -14) */
        blk[0] |= (int16_t)(1 << j->s_al);
    }
}

/* progressive AC block (G.1.2.2 first scan, G.1.2.3 refinement) */
static void decode_block_ac(jdec *j, jcomp *c, int16_t *blk, int *eob_run)
{
    if (j->s_ah == 0) {
        if (*eob_run > 0) {
            (*eob_run)--;
            return;
        }
        int k = j->s_ss;
        while (k <= j->s_se) {
            int rs = huff_decode(j, &j->ac[c->ac_tbl]);
            if (rs < 0)
                return;
            int r = rs >> 4, s = rs & 15;
            if (s == 0) {
                if (r == 15) {
                    k += 16;
                    continue;
                }
                /* the run counts this block too: the following
                 * eob_run blocks are skipped entirely */
                *eob_run = 1 << r;
                if (r)
                    *eob_run += get_bits(j, r);
                (*eob_run)--;
                break;
            }
            k += r;
            if (k > j->s_se) {
                j->bad_entropy = true;
                return;
            }
            blk[zigzag[k++]] = (int16_t)(extend(get_bits(j, s), s) * (1 << j->s_al));
        }
        return;
    }
    /* refinement (G.1.2.3): every coefficient that is nonzero gets a
     * correction bit, read even when the bit being refined is already
     * set; a new coefficient's magnitude is that bit and its sign is
     * the next bit; the run in the symbol counts zeros only */
    int p1 = 1 << j->s_al;
    int k = j->s_ss;
    if (*eob_run == 0) {
        while (k <= j->s_se) {
            int rs = huff_decode(j, &j->ac[c->ac_tbl]);
            if (rs < 0)
                return;
            int r = rs >> 4, s = rs & 15;
            int val = 0;
            if (s) {
                if (s != 1) {
                    j->bad_entropy = true;
                    return;
                }
                val = get_bit(j) ? p1 : -p1;
            } else {
                if (r != 15) {
                    *eob_run = 1 << r;
                    if (r)
                        *eob_run += get_bits(j, r);
                    break;
                }
                /* ZRL: skip sixteen zeros, correcting the nonzeros */
            }
            /* advance over r zeros and as many nonzeros as it takes to
             * find them; a new coefficient lands on the r-th zero */
            while (k <= j->s_se) {
                int16_t *z = &blk[zigzag[k]];
                if (*z) {
                    if (get_bit(j) && !(*z & p1))
                        *z = (int16_t)(*z + (*z < 0 ? -p1 : p1));
                } else {
                    if (r == 0)
                        break;
                    r--;
                }
                k++;
            }
            if (s && k <= j->s_se)
                blk[zigzag[k]] = (int16_t)val;
            k++;
        }
    }
    if (*eob_run > 0) {
        /* the rest of the band: correct every nonzero coefficient */
        for (; k <= j->s_se; k++) {
            int16_t *z = &blk[zigzag[k]];
            if (*z && get_bit(j) && !(*z & p1))
                *z = (int16_t)(*z + (*z < 0 ? -p1 : p1));
        }
        (*eob_run)--;
    }
}

/* consume a restart marker: resync the reader on the next RSTn */
static bool restart(jdec *j)
{
    j->bits = 0;
    j->nbits = 0;
    if (!j->marker) {
        /* the reader stopped short of the marker: find it */
        while (j->p + 1 < j->end) {
            if (j->p[0] == 0xff && j->p[1] != 0) {
                j->marker = true;
                j->marker_id = j->p[1];
                j->p++; /* the FF is consumed, the id byte is next */
                break;
            }
            j->p++;
        }
        if (!j->marker) {
            j->marker = true;
            j->marker_id = 0;
            j->p = j->end;
        }
    }
    if (j->marker_id >= 0xd0 && j->marker_id <= 0xd7) {
        j->p++; /* the marker id */
        j->marker = false;
        return true;
    }
    return false; /* a real marker or the end: the scan is over */
}

static void decode_scan(jdec *j)
{
    int eob_run = 0;
    jcomp *one = &j->comp[j->s_comp[0]];
    if (j->progressive && j->s_ss != 0) {
        /* an AC scan is never interleaved: one block per MCU */
        int blocks = one->bw * one->bh;
        for (int b = 0; b < blocks; b++) {
            if ((b % one->bw) == 0 && !fdk__image_progress((double)b / blocks)) {
                j->cancelled = true;
                return;
            }
            if (j->restart_interval && b && b % j->restart_interval == 0) {
                if (!restart(j))
                    break;
                eob_run = 0;
            }
            decode_block_ac(j, one, one->coef + (size_t)b * 64, &eob_run);
            if (j->bad_entropy)
                return;
        }
        return;
    }
    int16_t scratch[64];
    if (j->s_ncomp == 1) {
        /* a single-component DC or sequential scan: the component's
         * blocks in raster order, one per MCU */
        int blocks = one->bw * one->bh;
        for (int b = 0; b < blocks; b++) {
            if (j->restart_interval && b && b % j->restart_interval == 0) {
                if (!restart(j))
                    break;
                one->dc_pred = 0;
            }
            int16_t *blk = one->coef + (size_t)b * 64;
            if (!j->progressive)
                decode_block_seq(j, one, blk);
            else
                decode_block_dc(j, one, blk);
            if (j->bad_entropy)
                return;
        }
        return;
    }
    /* an interleaved scan walks the MCUs */
    int mcus = j->mcu_w * j->mcu_h;
    for (int m = 0; m < mcus; m++) {
        if ((m % j->mcu_w) == 0 && !fdk__image_progress((double)m / mcus)) {
            j->cancelled = true;
            return;
        }
        if (j->restart_interval && m && m % j->restart_interval == 0) {
            if (!restart(j))
                break;
            for (int i = 0; i < 4; i++)
                j->comp[i].dc_pred = 0;
        }
        int mx = m % j->mcu_w, my = m / j->mcu_w;
        for (int i = 0; i < j->s_ncomp; i++) {
            jcomp *c = &j->comp[j->s_comp[i]];
            for (int v = 0; v < c->v; v++)
                for (int h = 0; h < c->h; h++) {
                    int x = mx * c->h + h, y = my * c->v + v;
                    int16_t *blk = scratch;
                    if (x < c->bw && y < c->bh)
                        blk = c->coef + ((size_t)y * c->bw + x) * 64;
                    if (!j->progressive)
                        decode_block_seq(j, c, blk);
                    else
                        decode_block_dc(j, c, blk);
                    if (j->bad_entropy)
                        return;
                }
        }
    }
}

/* ------------------------------------------------------- reconstruction */

/* C(u) cos((2x+1) u pi / 16): the inverse DCT basis, built once per
 * process however many threads decode at once */
static float idct_t[8][8];
static fdk_once_flag idct_ready = FDK_ONCE_FLAG_INIT;
static void idct_build(void)
{
    for (int uu = 0; uu < 8; uu++)
        for (int xx = 0; xx < 8; xx++)
            idct_t[uu][xx] = (float)((uu ? 1.0 : 0.70710678118654752) *
                                     cos((2 * xx + 1) * uu * 0.19634954084936207));
}

static float idct_basis(int u, int x)
{
    FDK_ONCE(&idct_ready, idct_build);
    return idct_t[u][x];
}

/* dequantize, invert and level-shift one block into the plane; the
 * plane is padded to whole blocks so every sample lands inside */
static void reconstruct_block(jdec *j, const jcomp *c, const int16_t *coef,
                              int bx, int by)
{
    int pw = c->bw * 8;
    const uint16_t *qt = j->qt[c->tq];
    float q[64], tmp[64];
    for (int i = 0; i < 64; i++)
        q[i] = (float)(coef[i] * (int)qt[i]);
    for (int x = 0; x < 8; x++)
        for (int v = 0; v < 8; v++) {
            float s = 0;
            for (int u = 0; u < 8; u++)
                s += q[v * 8 + u] * idct_basis(u, x);
            tmp[v * 8 + x] = s;
        }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            float s = 0;
            for (int v = 0; v < 8; v++)
                s += tmp[v * 8 + x] * idct_basis(v, y);
            int val = (int)lroundf(0.25f * s) + 128;
            if (val < 0)
                val = 0;
            if (val > 255)
                val = 255;
            c->plane[(size_t)(by * 8 + y) * pw + bx * 8 + x] = (uint8_t)val;
        }
}

/* chroma upsampling. A subsampled component is brought to full
 * resolution with the triangle filter the reference decoder applies to
 * a ratio of two: three quarters of the nearest sample and one quarter
 * of the sample beyond it, in each subsampled dimension, with the
 * rounding bias alternating between columns and the edge rows and
 * columns repeated. Other ratios replicate samples. */
static void put_sample(uint8_t *row, int w, int x, int v)
{
    if (x < w)
        row[x] = (uint8_t)v;
}

static bool upsample(jdec *j, jcomp *c)
{
    int cw = (j->w * c->h + j->max_h - 1) / j->max_h; /* real sample columns */
    int ch = (j->h * c->v + j->max_v - 1) / j->max_v; /* real sample rows */
    int pw = c->bw * 8;
    bool h2 = j->max_h == 2 * c->h && cw > 1;
    bool v2 = h2 && j->max_v == 2 * c->v && ch > 1;
    uint8_t *out = fdk__mem_alloc((size_t)j->w * j->h, 1);
    int *col = h2 ? fdk__mem_alloc((size_t)cw, sizeof *col) : NULL;
    if (!out || (h2 && !col)) {
        free(out);
        free(col);
        return fail(j, "out of memory");
    }
    for (int y = 0; y < j->h; y++) {
        uint8_t *row = out + (size_t)y * j->w;
        int sy = y * c->v / j->max_v;
        const uint8_t *near = c->plane + (size_t)sy * pw;
        if (!h2) {
            for (int x = 0; x < j->w; x++)
                row[x] = near[x * c->h / j->max_h];
            continue;
        }
        if (!v2) {
            /* 4:2:2: the column sums are the samples themselves */
            for (int x = 0; x < cw; x++)
                col[x] = near[x];
        } else {
            /* 4:2:0: three quarters of this row and one quarter of the
             * next row in the direction of the output row */
            int ty = (y & 1) ? sy + 1 : sy - 1;
            if (ty < 0 || ty >= ch)
                ty = sy;
            const uint8_t *adj = c->plane + (size_t)ty * pw;
            for (int x = 0; x < cw; x++)
                col[x] = near[x] * 3 + adj[x];
        }
        /* the horizontal pass: the even column leans on the column to its
         * left, the odd one on the column to its right */
        int w2 = j->w;
        if (v2) {
            put_sample(row, w2, 0, (col[0] * 4 + 8) >> 4);
            put_sample(row, w2, 1, (col[0] * 3 + col[1] + 7) >> 4);
            for (int x = 1; x + 1 < cw; x++) {
                put_sample(row, w2, 2 * x, (col[x] * 3 + col[x - 1] + 8) >> 4);
                put_sample(row, w2, 2 * x + 1, (col[x] * 3 + col[x + 1] + 7) >> 4);
            }
            put_sample(row, w2, 2 * cw - 2, (col[cw - 1] * 3 + col[cw - 2] + 8) >> 4);
            put_sample(row, w2, 2 * cw - 1, (col[cw - 1] * 4 + 7) >> 4);
        } else {
            put_sample(row, w2, 0, col[0]);
            put_sample(row, w2, 1, (col[0] * 3 + col[1] + 2) >> 2);
            for (int x = 1; x + 1 < cw; x++) {
                put_sample(row, w2, 2 * x, (col[x] * 3 + col[x - 1] + 1) >> 2);
                put_sample(row, w2, 2 * x + 1, (col[x] * 3 + col[x + 1] + 2) >> 2);
            }
            put_sample(row, w2, 2 * cw - 2, (col[cw - 1] * 3 + col[cw - 2] + 1) >> 2);
            put_sample(row, w2, 2 * cw - 1, col[cw - 1]);
        }
    }
    free(col);
    free(c->plane);
    c->plane = out;
    c->full = true;
    return true;
}
static bool reconstruct(jdec *j)
{
    for (int i = 0; i < j->ncomp; i++) {
        jcomp *c = &j->comp[i];
        if (!j->qt_valid[c->tq])
            return fail(j, "component uses an undefined quantization table");
        c->plane = fdk__mem_alloc((size_t)c->bw * 8 * c->bh * 8, 1);
        if (!c->plane)
            return fail(j, "out of memory");
        for (int by = 0; by < c->bh; by++)
            for (int bx = 0; bx < c->bw; bx++)
                reconstruct_block(j, c, c->coef + ((size_t)by * c->bw + bx) * 64,
                                  bx, by);
        if (c->h < j->max_h || c->v < j->max_v)
            if (!upsample(j, c))
                return false;
    }
    return true;
}



/* the component sample under full-resolution pixel (x, y): the
 * component grid is h/max_h of the picture, so samples replicate */
static uint8_t sample(const jdec *j, const jcomp *c, int x, int y)
{
    if (c->full)
        return c->plane[(size_t)y * j->w + x];
    int pw = c->bw * 8;
    int cx = x * c->h / j->max_h, cy = y * c->v / j->max_v;
    if (cx >= pw)
        cx = pw - 1;
    int ph = c->bh * 8;
    if (cy >= ph)
        cy = ph - 1;
    return c->plane[(size_t)cy * pw + cx];
}

static uint8_t clamp8(int v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* YCbCr to RGB with the JFIF matrix in 16.16 fixed point */
static void ycc_to_rgb(int y, int cb, int cr, uint8_t *rgb)
{
    cb -= 128;
    cr -= 128;
    rgb[0] = clamp8((y * 65536 + 91881 * cr + 32768) >> 16);
    rgb[1] = clamp8((y * 65536 - 22554 * cb - 46802 * cr + 32768) >> 16);
    rgb[2] = clamp8((y * 65536 + 116130 * cb + 32768) >> 16);
}

static bool convert(jdec *j, fdk_image *out)
{
    size_t n = (size_t)j->w * j->h;
    out->pixels = fdk__mem_alloc(n, sizeof *out->pixels);
    if (!out->pixels)
        return fail(j, "out of memory");
    out->w = j->w;
    out->h = j->h;
    /* three components with R, G, B identifiers are RGB; otherwise
     * YCbCr (the JFIF default) unless Adobe says the transform is off */
    bool rgb_ids = j->ncomp >= 3 && j->comp[0].cid == 'R' && j->comp[1].cid == 'G' &&
                   j->comp[2].cid == 'B';
    bool is_rgb = j->ncomp == 3 && (rgb_ids || (j->adobe && j->adobe_transform == 0));
    bool is_ycck = j->ncomp == 4 && j->adobe && j->adobe_transform == 2;
    for (int y = 0; y < j->h; y++)
        for (int x = 0; x < j->w; x++) {
            int s[4];
            for (int i = 0; i < j->ncomp; i++)
                s[i] = sample(j, &j->comp[i], x, y);
            uint8_t r, g, b;
            if (j->ncomp == 1) {
                r = g = b = (uint8_t)s[0];
            } else if (j->ncomp == 3) {
                if (is_rgb) {
                    r = (uint8_t)s[0];
                    g = (uint8_t)s[1];
                    b = (uint8_t)s[2];
                } else {
                    uint8_t rgb[3];
                    ycc_to_rgb(s[0], s[1], s[2], rgb);
                    r = rgb[0];
                    g = rgb[1];
                    b = rgb[2];
                }
            } else {
                /* four components: Adobe inverted CMYK, or YCCK */
                int k = s[3];
                if (is_ycck) {
                    uint8_t rgb[3];
                    ycc_to_rgb(s[0], s[1], s[2], rgb);
                    r = (uint8_t)(rgb[0] * k / 255);
                    g = (uint8_t)(rgb[1] * k / 255);
                    b = (uint8_t)(rgb[2] * k / 255);
                } else {
                    r = (uint8_t)(s[0] * k / 255);
                    g = (uint8_t)(s[1] * k / 255);
                    b = (uint8_t)(s[2] * k / 255);
                }
            }
            out->pixels[(size_t)y * j->w + x] = FDK_RGB(r, g, b);
        }
    return true;
}

/* ------------------------------------------------------------- driver */

bool fdk__jpeg_decode(const uint8_t *p, size_t n, fdk_image *out)
{
    out->pixels = NULL;
    out->w = out->h = 0;
    if (!p || n < 4 || p[0] != 0xff || p[1] != 0xd8) {
        fdk__set_error("jpeg: not a JPEG image");
        return false;
    }
    jdec *j = calloc(1, sizeof *j);
    if (!j) {
        fdk__set_error("jpeg: out of memory");
        return false;
    }
    bool ok = true;
    size_t pos = 2;
    while (ok) {
        /* the next marker */
        while (pos + 1 < n && p[pos] != 0xff)
            pos++;
        if (pos + 1 >= n)
            break;
        uint8_t m = p[pos + 1];
        if (m == 0xff) {
            pos++;
            continue;
        }
        pos += 2;
        if (m == 0x00)
            continue;
        if (m == 0xd8)
            continue;
        if (m == 0xd9)
            break;
        if (m == 0x01 || (m >= 0xd0 && m <= 0xd7))
            continue;
        if (m == 0xdc) /* DNL: the height in the frame is final */
            continue;
        if (pos + 2 > n) {
            ok = fail(j, "truncated marker");
            break;
        }
        size_t len = (size_t)p[pos] << 8 | p[pos + 1];
        if (len < 2 || pos + len > n) {
            ok = fail(j, "marker length exceeds the image");
            break;
        }
        const uint8_t *body = p + pos + 2;
        size_t body_len = len - 2;
        pos += len;
        switch (m) {
        case 0xc0:
        case 0xc1:
        case 0xc2:
            ok = read_sof(j, m, body, body_len);
            if (ok) {
                j->mcu_w = (j->w + j->max_h * 8 - 1) / (j->max_h * 8);
                j->mcu_h = (j->h + j->max_v * 8 - 1) / (j->max_v * 8);
                /* a component's blocks cover the picture; the blocks an
                 * interleaved MCU adds past that are padding, decoded
                 * but never stored */
                for (int i = 0; i < j->ncomp; i++) {
                    j->comp[i].bw = (j->w * j->comp[i].h + j->max_h * 8 - 1) / (j->max_h * 8);
                    j->comp[i].bh = (j->h * j->comp[i].v + j->max_v * 8 - 1) / (j->max_v * 8);
                }
                uint64_t blocks = 0;
                for (int i = 0; i < j->ncomp; i++)
                    blocks += (uint64_t)j->comp[i].bw * j->comp[i].bh;
                if (blocks * 64 * sizeof(int16_t) > JPEG_MAX_COEFF)
                    ok = fail(j, "image needs too much memory to decode");
            }
            break;
        case 0xc3: case 0xc5: case 0xc6: case 0xc7:
        case 0xc9: case 0xca: case 0xcb: case 0xcd: case 0xce: case 0xcf:
            ok = fail(j, "unsupported JPEG process (lossless or arithmetic "
                         "coding)");
            break;
        case 0xdb:
            ok = read_dqt(j, body, body_len);
            break;
        case 0xc4:
            ok = read_dht(j, body, body_len);
            break;
        case 0xdd:
            if (body_len < 2)
                ok = fail(j, "truncated restart interval");
            else
                j->restart_interval = body[0] << 8 | body[1];
            break;
        case 0xda:
            ok = read_sos(j, body, body_len) && alloc_coeff(j);
            if (ok) {
                /* the entropy-coded segment ends at the first marker
                 * that is neither stuffed nor a restart marker */
                size_t stop = n;
                for (size_t i = pos; i + 1 < n; i++)
                    if (p[i] == 0xff && p[i + 1] && !(p[i + 1] >= 0xd0 && p[i + 1] <= 0xd7)) {
                        stop = i;
                        break;
                    }
                j->p = p + pos;
                j->end = p + stop;
                j->bits = 0;
                j->nbits = 0;
                j->marker = false;
                j->bad_entropy = false;
                decode_scan(j);
                if (j->cancelled)
                    return fail(j, "decode cancelled");
                /* continue at the marker that ended the scan: the FF is
                 * the byte before the reader's position, which sits on
                 * the marker id (or ran out of data at the segment end) */
                pos = j->marker && j->marker_id ? (size_t)(j->p - p) - 1 : stop;
                if (pos > n)
                    pos = n;
            }
            break;
        case 0xee:
            if (body_len >= 12 && memcmp(body, "Adobe", 5) == 0) {
                j->adobe = true;
                j->adobe_transform = body[11];
            }
            break;
        default:
            break; /* APPn, COM and the rest are skipped */
        }
    }
    if (ok && !j->saw_scan)
        ok = fail(j, "no scan before the end of the image");
    if (ok)
        ok = reconstruct(j) && convert(j, out);
    if (!ok)
        fdk_image_free(out);
    free_all(j);
    free(j);
    return ok;
}
