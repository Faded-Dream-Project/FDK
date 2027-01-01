/*
 * FDK — embedded bitmap strikes: the EBLC index, the EBDT image data and
 * the EBSC scaled strikes, read as FreeType reads them (every rasterizer
 * on the desktop draws these bitmaps through FreeType). Shared by
 * font.c (the EBDT glyphs a font draws in place of its outlines) and the
 * colour bitmap path (CBLC/CBDT use the same index subtables).
 * Not installed, not public API.
 */
#ifndef FDK_SBIT_H
#define FDK_SBIT_H

#include "fdk_font.h"

/* A strike: an EBLC bitmapSizeTable, or one of EBSC's scaled strikes (the
 * bitmaps of a strike of another size, drawn larger or smaller). */
typedef struct {
    const uint8_t *rec;       /* the EBLC bitmapSizeTable (48 bytes) */
    int ppem_x, ppem_y;       /* the pixel size the strike serves */
    int depth;                /* bits per pixel: 1, 2, 4 or 8 */
    double scale_x, scale_y;  /* a scaled strike's factors, 1 otherwise */
} fdk_sbit_strike;

/* The strikes of a font — EBLC's, then EBSC's scaled ones — into out (at
 * most cap); how many there are, 0 when the font has none. */
int fdk__sbit_strikes(const fdk_sfnt *sf, fdk_sbit_strike *out, int cap);

/* An image record located through an index subtable. */
typedef struct {
    uint32_t index_format, image_format;
    uint32_t base;   /* the subtable's imageDataOffset */
    uint32_t start;  /* the record's offset from it */
    uint32_t len;    /* its length */
    bool metrics;    /* the index subtable carries the metrics (formats 2 and 5) */
    int w, h, bx, by, adv; /* ... here: big metrics */
    int vb_x, vb_y, v_adv;
} fdk_sbit_image;

/* The next index subtable of a strike that covers gid, from *iter on
 * (*iter starts at 0 and advances; index formats 1 to 5). False when
 * none is left or the index is corrupt. loc/data are the index table
 * (EBLC or CBLC) and the data table (EBDT or CBDT). */
bool fdk__sbit_index(const uint8_t *loc, uint32_t loc_len, const uint8_t *data,
                     uint32_t data_len, const uint8_t *strike, uint32_t gid,
                     uint32_t *iter, fdk_sbit_image *out);

/* The metrics of a glyph's embedded bitmap (pixels of the strike): width,
 * height, the horizontal bearing and advance; the vertical bearing and
 * advance when the strike's records carry them (big metrics), 0
 * otherwise. False when the glyph has no bitmap in the strike. */
typedef struct {
    int w, h, bx, by, adv;
    int vb_x, vb_y, v_adv;
} fdk_sbit_metrics;

bool fdk__sbit_metrics(const fdk_sfnt *sf, const fdk_sbit_strike *st, uint32_t gid,
                       fdk_sbit_metrics *out);

/* Decode a glyph's bitmap into 8-bit coverage values (0..255), w*h bytes
 * row by row from the top, malloc'ed (NULL, with w or h 0, for an empty
 * bitmap); *out gets the metrics. Bit depths 1, 2, 4 and 8; image formats
 * 1, 2, 5, 6, 7, 8 and 9, the last two as components. False when the
 * glyph has no bitmap or the data is corrupt. */
bool fdk__sbit_decode(const fdk_sfnt *sf, const fdk_sbit_strike *st, uint32_t gid,
                      uint8_t **cov, fdk_sbit_metrics *out);

#endif
