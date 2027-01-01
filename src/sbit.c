/*
 * FDK — embedded bitmap strikes: EBLC (the index), EBDT (the image data)
 * and EBSC (strikes scaled from others). Read as FreeType 2.13 reads them:
 *
 *  - index subtables 1 (32-bit offsets), 2 (one size and big metrics),
 *    3 (16-bit offsets), 4 (sparse: glyph id and 16-bit offset pairs, one
 *    extra pair for the last glyph's end) and 5 (one size and big metrics,
 *    sparse glyph ids);
 *  - image formats 1 (small metrics, byte-aligned rows), 2 (small metrics,
 *    bit-aligned), 5 (bit-aligned, the metrics in the index subtable),
 *    6 and 7 (the same with big metrics), 8 (small metrics, components)
 *    and 9 (big metrics, components); formats 3 and 4 are Apple's and
 *    obsolete;
 *  - 1, 2, 4 or 8 bits per pixel; a set bit is ink at 1 bit, and the
 *    value is the ink at the other depths (0 none, the maximum full);
 *  - a component is drawn with its top left at its offset from the
 *    composite's top left, OR-ed into the composite's box, and a
 *    component outside that box makes the glyph fail (the outline draws);
 *  - format 7 data that has the size of byte-aligned data is read as
 *    format 6 (some fonts of a vendor write it so).
 */
#include "sbit.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ the strikes --- */

int fdk__sbit_strikes(const fdk_sfnt *sf, fdk_sbit_strike *out, int cap)
{
    const uint8_t *loc = sf->eblc;
    if (!loc || !sf->ebdt || sf->eblc_len < 8 || sf->ebdt_len < 4 || cap < 0)
        return 0;
    uint32_t version = fdk__be_u32(loc);
    if ((version & 0xFFFF0000u) != 0x00020000u && (version & 0xFFFF0000u) != 0x00030000u)
        return 0;
    uint32_t count = fdk__be_u32(loc + 4);
    if (count > (sf->eblc_len - 8) / 48)
        return 0;
    int n = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *rec = loc + 8 + i * 48;
        int px = rec[44], py = rec[45], depth = rec[46];
        if (!px || !py || (depth != 1 && depth != 2 && depth != 4 && depth != 8))
            continue;
        if (fdk__be_u16(rec + 40) > fdk__be_u16(rec + 42)) /* no glyph */
            continue;
        if (n < cap) {
            out[n].rec = rec;
            out[n].ppem_x = px;
            out[n].ppem_y = py;
            out[n].depth = depth;
            out[n].scale_x = out[n].scale_y = 1.0;
        }
        n++;
    }
    int base = n;
    /* EBSC version 2: line metrics, then the scaled size and the size of
     * the strike whose bitmaps it scales */
    const uint8_t *sc = sf->ebsc;
    if (!sc || sf->ebsc_len < 8 || fdk__be_u16(sc) != 2)
        return n;
    uint32_t sizes = fdk__be_u32(sc + 4);
    if (sizes > (sf->ebsc_len - 8) / 28)
        return n;
    for (uint32_t i = 0; i < sizes; i++) {
        const uint8_t *rec = sc + 8 + i * 28;
        int px = rec[24], py = rec[25], sub_x = rec[26], sub_y = rec[27];
        if (!px || !py || !sub_x || !sub_y)
            continue;
        int src = -1;
        for (int k = 0; k < base && k < cap; k++)
            if (out[k].ppem_x == sub_x && out[k].ppem_y == sub_y) {
                src = k;
                break;
            }
        if (src < 0)
            continue;
        if (n < cap) {
            out[n] = out[src];
            out[n].ppem_x = px;
            out[n].ppem_y = py;
            out[n].scale_x = (double)px / sub_x;
            out[n].scale_y = (double)py / sub_y;
        }
        n++;
    }
    return n;
}

/* ------------------------------------------------------------ the index --- */

bool fdk__sbit_index(const uint8_t *loc, uint32_t loc_len, const uint8_t *data,
                     uint32_t data_len, const uint8_t *strike, uint32_t gid,
                     uint32_t *iter, fdk_sbit_image *out)
{
    if (!loc || !strike || !data || loc_len < 8 || data_len < 4)
        return false;
    uint32_t array = fdk__be_u32(strike);
    uint32_t tables = fdk__be_u32(strike + 8);
    if (array > loc_len || tables > (loc_len - array) / 8)
        return false;
    for (; *iter < tables; (*iter)++) {
        const uint8_t *entry = loc + array + *iter * 8;
        uint32_t first = fdk__be_u16(entry);
        if (gid < first || gid > fdk__be_u16(entry + 2))
            continue;
        uint32_t off = fdk__be_u32(entry + 4);
        if (off > loc_len - array || loc_len - array - off < 8)
            return false;
        const uint8_t *sub = loc + array + off;
        uint32_t sub_len = loc_len - array - off;
        uint32_t fmt = fdk__be_u16(sub);
        uint32_t base = fdk__be_u32(sub + 4);
        uint32_t start = 0, len = 0;
        bool metrics = false;
        int w = 0, h = 0, bx = 0, by = 0, adv = 0, vbx = 0, vby = 0, vadv = 0;
        uint32_t at = gid - first;
        if (fmt == 1) {
            /* offsetArray: uint32 per glyph and one more past the end */
            if (sub_len < 12 + 4 * at + 4)
                return false;
            start = fdk__be_u32(sub + 8 + 4 * at);
            len = fdk__be_u32(sub + 12 + 4 * at) - start;
        } else if (fmt == 2) {
            /* one size and one set of big metrics for every glyph */
            if (sub_len < 20)
                return false;
            len = fdk__be_u32(sub + 8);
            start = len * at;
            h = sub[12], w = sub[13];
            bx = (int8_t)sub[14], by = (int8_t)sub[15], adv = sub[16];
            vbx = (int8_t)sub[17], vby = (int8_t)sub[18], vadv = sub[19];
            metrics = true;
        } else if (fmt == 3) {
            /* offsetArray: uint16 per glyph and one more */
            if (sub_len < 12 + 2 * at + 2)
                return false;
            start = fdk__be_u16(sub + 8 + 2 * at);
            len = fdk__be_u16(sub + 10 + 2 * at) - start;
        } else if (fmt == 4) {
            /* sparse glyphs: numGlyphs, then (glyph id, 16-bit offset)
             * pairs with one more pair for the last glyph's end */
            uint32_t pairs = fdk__be_u32(sub + 8);
            if (sub_len < 12 || pairs + 1 > (sub_len - 12) / 4)
                return false;
            uint32_t k = 0;
            while (k < pairs && fdk__be_u16(sub + 12 + 4 * k) != gid)
                k++;
            if (k == pairs)
                continue;
            start = fdk__be_u16(sub + 14 + 4 * k);
            len = fdk__be_u16(sub + 14 + 4 * (k + 1)) - start;
        } else if (fmt == 5) {
            /* one size and big metrics, sparse glyph ids */
            uint32_t n = fdk__be_u32(sub + 20);
            if (sub_len < 24 || n > (sub_len - 24) / 2)
                return false;
            len = fdk__be_u32(sub + 8);
            h = sub[12], w = sub[13];
            bx = (int8_t)sub[14], by = (int8_t)sub[15], adv = sub[16];
            vbx = (int8_t)sub[17], vby = (int8_t)sub[18], vadv = sub[19];
            metrics = true;
            uint32_t k = 0;
            while (k < n && fdk__be_u16(sub + 24 + 2 * k) != gid)
                k++;
            if (k == n)
                continue;
            start = len * k;
        } else {
            continue;
        }
        (*iter)++;
        if (len == 0 || base > data_len || start > data_len - base ||
            len > data_len - base - start)
            continue; /* outside the data table: no image here */
        out->index_format = fmt;
        out->image_format = fdk__be_u16(sub + 2);
        out->base = base;
        out->start = start;
        out->len = len;
        out->metrics = metrics;
        out->w = w, out->h = h, out->bx = bx, out->by = by, out->adv = adv;
        out->vb_x = vbx, out->vb_y = vby, out->v_adv = vadv;
        return true;
    }
    return false;
}

/* ------------------------------------------------------------- the images --- */

/* the metrics of an image record */
static bool record_metrics(const uint8_t *rec, uint32_t len, const fdk_sbit_image *im,
                           fdk_sbit_metrics *m)
{
    m->vb_x = m->vb_y = m->v_adv = 0;
    switch (im->image_format) {
    case 1: case 2: case 8: /* small metrics: rows, columns, bearing, advance */
        if (len < 5)
            return false;
        m->h = rec[0], m->w = rec[1];
        m->bx = (int8_t)rec[2], m->by = (int8_t)rec[3], m->adv = rec[4];
        return true;
    case 6: case 7: case 9: /* big metrics: the vertical ones follow */
        if (len < 8)
            return false;
        m->h = rec[0], m->w = rec[1];
        m->bx = (int8_t)rec[2], m->by = (int8_t)rec[3], m->adv = rec[4];
        m->vb_x = (int8_t)rec[5], m->vb_y = (int8_t)rec[6], m->v_adv = rec[7];
        return true;
    case 5: /* the index subtable carries them */
        if (!im->metrics)
            return false;
        m->h = im->h, m->w = im->w, m->bx = im->bx, m->by = im->by, m->adv = im->adv;
        m->vb_x = im->vb_x, m->vb_y = im->vb_y, m->v_adv = im->v_adv;
        return true;
    default:
        return false;
    }
}

/* whether a plain bitmap's data has the bytes its size needs */
static bool plain_fits(uint32_t fmt, uint32_t len, int w, int h, int depth, bool *aligned)
{
    uint32_t head = fmt == 5 ? 0 : (fmt == 6 || fmt == 7) ? 8 : 5;
    long line_bits = (long)w * depth;
    *aligned = fmt == 1 || fmt == 6;
    if (len < head)
        return false;
    if (fmt == 7) {
        /* written byte-aligned though declared bit-aligned: the size tells */
        long bit_size = (line_bits * h + 7) / 8;
        long byte_size = h * ((line_bits + 7) / 8);
        if (bit_size < byte_size && byte_size == (long)(len - head))
            *aligned = true;
    }
    if (*aligned)
        return (long)(len - head) >= h * ((line_bits + 7) / 8);
    return (long)(len - head) >= (line_bits * h + 7) / 8;
}

static bool find_record(const fdk_sfnt *sf, const fdk_sbit_strike *st, uint32_t gid, int level,
                        fdk_sbit_image *im, fdk_sbit_metrics *m);

/* whether a record can be decoded: its pixels have their bytes, or every
 * component is a complete bitmap inside the composite's box */
static bool complete_record(const fdk_sfnt *sf, const fdk_sbit_strike *st, uint32_t gid,
                            const fdk_sbit_image *im, const fdk_sbit_metrics *m, int level)
{
    uint32_t fmt = im->image_format, len = im->len;
    if (fmt != 8 && fmt != 9) {
        if (m->w <= 0 || m->h <= 0)
            return true; /* an empty bitmap */
        bool aligned;
        return plain_fits(fmt, len, m->w, m->h, st->depth, &aligned);
    }
    /* the metrics, (a pad byte for format 8), the count, then a glyph id
     * and two offsets per component */
    uint32_t head = fmt == 8 ? 6 : 8;
    if (level > 32 || len < head + 2)
        return false;
    const uint8_t *rec = sf->ebdt + im->base + im->start;
    uint32_t n = fdk__be_u16(rec + head);
    if (n > (len - head - 2) / 4)
        return false;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *comp = rec + head + 2 + 4 * i;
        uint32_t cgid = fdk__be_u16(comp);
        int x = (int8_t)comp[2], y = (int8_t)comp[3];
        if (cgid == gid)
            return false; /* a glyph made of itself */
        fdk_sbit_image ci;
        fdk_sbit_metrics cm;
        if (!find_record(sf, st, cgid, level + 1, &ci, &cm))
            return false;
        if (cm.w > 0 && cm.h > 0 &&
            (x < 0 || y < 0 || x > m->w - cm.w || y > m->h - cm.h))
            return false;
    }
    return true;
}

/* the first index subtable of the strike that gives the glyph a bitmap
 * of a supported, complete format */
static bool find_record(const fdk_sfnt *sf, const fdk_sbit_strike *st, uint32_t gid, int level,
                        fdk_sbit_image *im, fdk_sbit_metrics *m)
{
    uint32_t iter = 0;
    while (fdk__sbit_index(sf->eblc, sf->eblc_len, sf->ebdt, sf->ebdt_len, st->rec,
                           gid, &iter, im)) {
        if (!record_metrics(sf->ebdt + im->base + im->start, im->len, im, m))
            continue;
        if (complete_record(sf, st, gid, im, m, level))
            return true;
    }
    return false;
}

bool fdk__sbit_metrics(const fdk_sfnt *sf, const fdk_sbit_strike *st, uint32_t gid,
                       fdk_sbit_metrics *out)
{
    fdk_sbit_image im;
    return find_record(sf, st, gid, 0, &im, out);
}

/* a bitmap under construction: depth bits per pixel, every row padded to
 * a byte (the layout FreeType blits into) */
typedef struct {
    uint8_t *bits;
    int w, h, depth, rowbytes;
} sbit_buf;

/* the value of pixel (x + col, y + row) becomes value OR the pixel's */
static void buf_or(sbit_buf *b, int x, int y, int col, int row, int v)
{
    long bit = (long)(y + row) * (b->rowbytes * 8) + (long)(x + col) * b->depth;
    for (int k = 0; k < b->depth; k++)
        if (v & (1 << (b->depth - 1 - k)))
            b->bits[(size_t)(bit + k) >> 3] |= (uint8_t)(0x80u >> ((bit + k) & 7));
}

/* the packed value of a pixel of the buffer */
static int buf_get(const sbit_buf *b, int col, int row)
{
    long bit = (long)row * (b->rowbytes * 8) + (long)col * b->depth;
    int v = 0;
    for (int k = 0; k < b->depth; k++)
        v = v << 1 | ((b->bits[(size_t)(bit + k) >> 3] >> (7 - ((bit + k) & 7))) & 1);
    return v;
}

/* draw the glyph's bitmap (or its components') into dst at (x, y) */
static bool load_into(const fdk_sfnt *sf, const fdk_sbit_strike *st, uint32_t gid,
                      sbit_buf *dst, int x, int y, int level)
{
    if (level > 32)
        return false; /* composites of composites: enough */
    fdk_sbit_image im;
    fdk_sbit_metrics m;
    if (!find_record(sf, st, gid, level, &im, &m))
        return false;
    const uint8_t *rec = sf->ebdt + im.base + im.start;
    uint32_t len = im.len;
    uint32_t fmt = im.image_format;

    if (fmt == 8 || fmt == 9) {
        /* the metrics, (a pad byte for format 8), the count, then a
         * glyph id and two offsets per component */
        uint32_t head = fmt == 8 ? 6 : 8;
        if (len < head + 2)
            return false;
        uint32_t n = fdk__be_u16(rec + head);
        if (n > (len - head - 2) / 4)
            return false;
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t *comp = rec + head + 2 + 4 * i;
            if (!load_into(sf, st, fdk__be_u16(comp), dst, x + (int8_t)comp[2],
                           y + (int8_t)comp[3], level + 1))
                return false;
        }
        return true;
    }

    /* a plain bitmap: it must lie inside the destination */
    if (m.w <= 0 || m.h <= 0)
        return true;
    if (x < 0 || y < 0 || x > dst->w - m.w || y > dst->h - m.h)
        return false;
    uint32_t head = fmt == 5 ? 0 : (fmt == 6 || fmt == 7) ? 8 : 5;
    if (len < head)
        return false;
    int depth = st->depth;
    long line_bits = (long)m.w * depth;
    bool aligned = fmt == 1 || fmt == 6;
    if (fmt == 7) {
        /* written byte-aligned though declared bit-aligned: the size tells */
        long bit_size = (line_bits * m.h + 7) / 8;
        long byte_size = m.h * ((line_bits + 7) / 8);
        if (bit_size < byte_size && byte_size == (long)(len - head))
            aligned = true;
    }
    if (aligned) {
        if ((long)(len - head) < m.h * ((line_bits + 7) / 8))
            return false;
    } else if ((long)(len - head) < (line_bits * m.h + 7) / 8) {
        return false;
    }
    const uint8_t *p = rec + head;
    long stride = aligned ? (line_bits + 7) / 8 * 8 : line_bits; /* bits per row */
    for (int r = 0; r < m.h; r++)
        for (int c = 0; c < m.w; c++) {
            long bit = (long)r * stride + (long)c * depth;
            int v = 0;
            for (int k = 0; k < depth; k++)
                v = v << 1 | ((p[(size_t)(bit + k) >> 3] >> (7 - ((bit + k) & 7))) & 1);
            if (v)
                buf_or(dst, x, y, c, r, v);
        }
    return true;
}

bool fdk__sbit_decode(const fdk_sfnt *sf, const fdk_sbit_strike *st, uint32_t gid,
                      uint8_t **cov, fdk_sbit_metrics *out)
{
    *cov = NULL;
    fdk_sbit_image im;
    if (!find_record(sf, st, gid, 0, &im, out))
        return false;
    if (out->w <= 0 || out->h <= 0)
        return true; /* an empty bitmap */
    int rowbytes = (out->w * st->depth + 7) / 8;
    uint8_t *bits = calloc((size_t)out->h * (size_t)rowbytes, 1);
    if (!bits)
        return false;
    sbit_buf dst = { bits, out->w, out->h, st->depth, rowbytes };
    bool ok = load_into(sf, st, gid, &dst, 0, 0, 0);
    uint8_t *c = NULL;
    if (ok) {
        c = malloc((size_t)out->w * (size_t)out->h);
        if (c) {
            /* the pixel values become coverage: full at the maximum */
            int max = (1 << st->depth) - 1;
            for (int r = 0; r < out->h; r++)
                for (int col = 0; col < out->w; col++)
                    c[(size_t)r * out->w + col] = (uint8_t)(buf_get(&dst, col, r) * 255 / max);
        } else {
            ok = false;
        }
    }
    free(bits);
    if (!ok)
        return false;
    *cov = c;
    return true;
}
